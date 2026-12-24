// VM builtins: environment, OS.* (child processes in os_spawn.h), EXECUTE/EVAL, reactive bindings and internal hooks.

// The parser's headers come before vm_internal.h, whose system headers
// define macros that collide with token names.
#ifndef JDB_LEAN
#include "lexer.h"
#include "parser.h"
#endif
#include "jdb_aliases.h"
#include "vm_internal.h"
#include "os_spawn.h"
#include "image_meta.h"
#include <algorithm>
#include <atomic>
#include <climits>
#include <fstream>
#include <mutex>
#include <thread>
#if !defined(_WIN32)
#include <sys/wait.h>
#endif
#if defined(__APPLE__)
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif

// Set by the MCP stdio server: OS.EXEC children then read NUL instead of
// the server's stdin, which carries the JSON-RPC stream.
bool g_exec_stdin_null = false;

#if defined(_WIN32)
// The output of a console program as UTF-8: text that is valid UTF-8 stays
// as it is, anything else is read in the OEM codepage that Windows console
// tools such as schtasks write.
static std::string console_text_to_utf8(const std::string& s) {
    size_t i = 0;
    bool valid = true;
    while (i < s.size() && valid) {
        unsigned char c = s[i];
        size_t need = c < 0x80 ? 0 : (c >> 5) == 0x6 ? 1 : (c >> 4) == 0xE ? 2 : (c >> 3) == 0x1E ? 3 : 9;
        if (need == 9 || (need > 0 && i + need >= s.size())) { valid = false; break; }
        for (size_t k = 1; k <= need; k++)
            if (((unsigned char)s[i + k] >> 6) != 0x2) { valid = false; break; }
        i += need + 1;
    }
    if (valid) return s;
    // The system locale's OEM codepage; CP_OEMCP is UTF-8 under our manifest.
    DWORD oem = 0;
    if (GetLocaleInfoW(LOCALE_SYSTEM_DEFAULT, LOCALE_IDEFAULTCODEPAGE | LOCALE_RETURN_NUMBER,
                       reinterpret_cast<LPWSTR>(&oem), sizeof(oem) / sizeof(WCHAR)) == 0 || oem == 0)
        oem = 850;
    int wlen = MultiByteToWideChar(oem, 0, s.data(), (int)s.size(), nullptr, 0);
    if (wlen <= 0) return s;
    std::wstring w(wlen, L'\0');
    MultiByteToWideChar(oem, 0, s.data(), (int)s.size(), &w[0], wlen);
    int ulen = WideCharToMultiByte(CP_UTF8, 0, w.data(), wlen, nullptr, 0, nullptr, nullptr);
    std::string out(ulen, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), wlen, &out[0], ulen, nullptr, nullptr);
    return out;
}
#endif

#ifndef JDB_LEAN
// Idle and total CPU time of the whole machine, in the platform's own units
static bool cpu_times(uint64_t& idle, uint64_t& total) {
#if defined(_WIN32)
    FILETIME fi, fk, fu;
    if (!GetSystemTimes(&fi, &fk, &fu)) return false;
    auto u64 = [](const FILETIME& f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; };
    idle = u64(fi);
    total = u64(fk) + u64(fu);   // kernel time includes the idle time
    return true;
#elif defined(__APPLE__)
    host_cpu_load_info_data_t info;
    mach_msg_type_number_t n = HOST_CPU_LOAD_INFO_COUNT;
    if (host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO, (host_info_t)&info, &n) != KERN_SUCCESS)
        return false;
    idle = info.cpu_ticks[CPU_STATE_IDLE];
    total = 0;
    for (int i = 0; i < CPU_STATE_MAX; i++) total += info.cpu_ticks[i];
    return true;
#elif defined(__linux__)
    std::ifstream f("/proc/stat");
    std::string cpu;
    uint64_t v[8] = {0};
    if (!(f >> cpu) || cpu != "cpu") return false;
    for (int i = 0; i < 8; i++) f >> v[i];   // user nice system idle iowait irq softirq steal
    idle = v[3] + v[4];
    total = 0;
    for (int i = 0; i < 8; i++) total += v[i];
    return true;
#else
    (void)idle; (void)total;
    return false;
#endif
}

// Physical memory: all of it, and what programs could still have without
// the system swapping
static bool memory_bytes(uint64_t& total, uint64_t& avail) {
#if defined(_WIN32)
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms)) return false;
    total = ms.ullTotalPhys;
    avail = ms.ullAvailPhys;
    return true;
#elif defined(__APPLE__)
    uint64_t mem = 0;
    size_t len = sizeof(mem);
    if (sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) != 0) return false;
    vm_statistics64_data_t vs;
    mach_msg_type_number_t n = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&vs, &n) != KERN_SUCCESS)
        return false;
    total = mem;
    avail = ((uint64_t)vs.free_count + vs.inactive_count + vs.purgeable_count) * (uint64_t)vm_kernel_page_size;
    return true;
#elif defined(__linux__)
    std::ifstream f("/proc/meminfo");
    std::string key, unit;
    uint64_t kb = 0;
    bool got_total = false, got_avail = false;
    while (f >> key >> kb >> unit) {
        if (key == "MemTotal:") { total = kb * 1024; got_total = true; }
        else if (key == "MemAvailable:") { avail = kb * 1024; got_avail = true; }
        if (got_total && got_avail) return true;
    }
    return false;
#else
    (void)total; (void)avail;
    return false;
#endif
}
#endif

#ifndef JDB_LEAN
namespace {

// JDB.NAMES: the names a snippet reads, writes and defines, from its parse
// tree. The top level is walked in the order of the text, so a name counts
// as read when a statement reads it before any statement has written it.
struct SnippetNames {
    const VM& vm;
    const std::unordered_set<std::string>& modules;
    std::vector<std::string> reads, writes, funcs;
    std::unordered_set<std::string> read_set, write_set, func_set;
    std::unordered_set<std::string> defined;      // FUNCs and SUBs of the snippet
    std::unordered_set<std::string> top_writes;   // every name its top level writes
    std::unordered_set<std::string> written;      // written so far, in text order

    static std::string upper(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), ::toupper);
        return s;
    }

    // The name a reference stands for: a builtin called, a built-in
    // constant or a module member is none; of any other dotted name the part
    // before the dot. A variable may carry a builtin's name (FAC, MID).
    std::string name_of(const std::string& raw, bool called = false) const {
        if (raw.empty()) return "";
        std::string u = upper(raw);
        if (builtin_has(u, BF_CONST)) return "";
        if (u.find('.') != std::string::npos ? vm.is_native(u) : called && vm.is_native(u)) return "";
        size_t dot = u.find('.');
        if (dot == std::string::npos) return u;
        std::string head = u.substr(0, dot);
        if (head.empty() || modules.count(head) || modules.count(raw.substr(0, dot))) return "";
        return head;
    }

    static void add(std::vector<std::string>& list, std::unordered_set<std::string>& seen,
                    const std::string& n) {
        if (!n.empty() && seen.insert(n).second) list.push_back(n);
    }

    void write(const std::string& raw) {
        std::string n = name_of(raw);
        if (n.empty()) return;
        add(writes, write_set, n);
        written.insert(n);
    }

    // locals is null at the top level, a body's own names inside one
    void read(const std::string& raw, const std::unordered_set<std::string>* locals,
              bool called = false) {
        std::string n = name_of(raw, called);
        if (n.empty()) return;
        if (locals) {
            if (locals->count(n) || top_writes.count(n) || defined.count(n)) return;
        } else {
            if (written.count(n) || defined.count(n)) return;
        }
        add(reads, read_set, n);
    }

    void expr(const Expr* e, const std::unordered_set<std::string>* locals) {
        if (!e) return;
        switch (e->kind) {
        case ExprKind::VARIABLE:
            read(e->str_val, locals);
            return;
        case ExprKind::LITERAL_STRING:
            if (e->is_funcref_lit) read(e->str_val, locals);
            return;
        case ExprKind::CALL:
            read(e->func_name, locals, true);
            break;
        case ExprKind::LAMBDA_EXPR: {
            for (auto& c : e->lambda_captures) read(c, locals);
            std::unordered_set<std::string> inner;
            if (locals) inner = *locals;
            for (auto& p : e->lambda_params) inner.insert(upper(p));
            // A lambda's free names are read when the lambda runs, as in a body.
            expr(e->right.get(), &inner);
            for (auto& a : e->args) expr(a.get(), &inner);
            return;
        }
        default:
            break;
        }
        expr(e->left.get(), locals);
        expr(e->right.get(), locals);
        for (auto& a : e->args) expr(a.get(), locals);
    }

    // The names a FUNC or SUB declares for itself: parameters, DIMs, FOR
    // variables, at any depth of its body.
    static void collect_locals(const Stmt& s, std::unordered_set<std::string>& own) {
        if ((s.kind == StmtKind::DIM || s.kind == StmtKind::FOR_LOOP || s.kind == StmtKind::FOR_EACH) &&
            !s.var_name.empty())
            own.insert(upper(s.var_name));
        if (s.kind == StmtKind::FOR_EACH && !s.label.empty()) own.insert(upper(s.label));
        for (auto& n : s.destruct_vars()) own.insert(upper(n));
        for (auto& b : s.body) if (b) collect_locals(*b, own);
        for (auto& br : s.branches) for (auto& b : br.body) if (b) collect_locals(*b, own);
        for (auto& c : s.catch_body()) if (c) collect_locals(*c, own);
        for (auto& f : s.finally_body()) if (f) collect_locals(*f, own);
    }

    void stmts(const std::vector<StmtPtr>& list, const std::unordered_set<std::string>* locals) {
        for (auto& s : list) if (s) stmt(*s, locals);
    }

    void stmt(const Stmt& s, const std::unordered_set<std::string>* locals) {
        switch (s.kind) {
        case StmtKind::FUNCTION: case StmtKind::SUB: {
            std::unordered_set<std::string> own;
            for (auto& p : s.params()) own.insert(upper(p.name));
            for (auto& b : s.body) if (b) collect_locals(*b, own);
            for (auto& p : s.params()) expr(p.default_value.get(), &own);
            stmts(s.body, &own);
            return;
        }
        case StmtKind::TYPE_DECL:
            return;
        case StmtKind::LET: case StmtKind::ASSIGN: case StmtKind::DIM:
            expr(s.expr.get(), locals);
            for (auto& a : s.ctor_args()) expr(a.get(), locals);
            if (!locals) write(s.var_name);
            return;
        case StmtKind::INDEX_ASSIGN:
            for (auto& i : s.index_chain) expr(i.get(), locals);
            for (auto& p : s.print_exprs) expr(p.get(), locals);
            expr(s.expr.get(), locals);
            if (!locals) write(s.var_name);
            else read(s.var_name, locals);
            return;
        case StmtKind::DESTRUCTURE:
            expr(s.expr.get(), locals);
            if (!locals) for (auto& n : s.destruct_vars()) write(n);
            return;
        case StmtKind::FOR_LOOP:
            expr(s.expr.get(), locals);
            expr(s.end_expr.get(), locals);
            expr(s.step_expr.get(), locals);
            if (!locals) write(s.var_name);
            stmts(s.body, locals);
            return;
        case StmtKind::FOR_EACH:
            expr(s.expr.get(), locals);
            if (!locals) {
                if (!s.label.empty()) write(s.label);
                write(s.var_name);
            }
            stmts(s.body, locals);
            return;
        default:
            break;
        }
        expr(s.expr.get(), locals);
        for (auto& p : s.print_exprs) expr(p.get(), locals);
        for (auto& i : s.index_chain) expr(i.get(), locals);
        for (auto& a : s.ctor_args()) expr(a.get(), locals);
        expr(s.loop_cond.get(), locals);
        expr(s.end_expr.get(), locals);
        expr(s.step_expr.get(), locals);
        for (auto& br : s.branches) {
            expr(br.condition.get(), locals);
            for (auto& lab : br.case_labels) {
                expr(lab.first.get(), locals);
                expr(lab.second.get(), locals);
            }
            stmts(br.body, locals);
        }
        stmts(s.body, locals);
        stmts(s.catch_body(), locals);
        stmts(s.finally_body(), locals);
    }

    // Before the ordered walk: what the snippet defines, and every name its
    // top level writes, which a body then does not read from elsewhere.
    void prepass(const std::vector<StmtPtr>& list) {
        for (auto& s : list) {
            if (!s) continue;
            if (s->kind == StmtKind::FUNCTION || s->kind == StmtKind::SUB) {
                std::string n = upper(s->func_name);
                defined.insert(n);
                add(funcs, func_set, n);
                continue;
            }
            if (s->kind == StmtKind::TYPE_DECL) continue;
            auto top = [&](const std::string& raw) {
                std::string n = name_of(raw);
                if (!n.empty()) top_writes.insert(n);
            };
            switch (s->kind) {
            case StmtKind::LET: case StmtKind::ASSIGN: case StmtKind::DIM:
            case StmtKind::INDEX_ASSIGN: case StmtKind::FOR_LOOP:
                top(s->var_name);
                break;
            case StmtKind::FOR_EACH:
                top(s->var_name);
                if (!s->label.empty()) top(s->label);
                break;
            case StmtKind::DESTRUCTURE:
                for (auto& n : s->destruct_vars()) top(n);
                break;
            default:
                break;
            }
            prepass(s->body);
            for (auto& br : s->branches) prepass(br.body);
            prepass(s->catch_body());
            prepass(s->finally_body());
        }
    }
};

}  // namespace
#endif

void VM::register_system_builtins() {
    // ── System / Environment ─────────────────────────────────

    register_native("GETENV$", 1, -1, [](const std::vector<Value>& args) -> Value {
        const char* val = std::getenv(args[0].as_string()->data.c_str());
        return Value::make_string(val ? val : "");
    });

    register_native("SETENV", 1, 2, [](const std::vector<Value>& args) -> Value {
        std::string name = args[0].as_string()->data;
        std::string val = (args.size() >= 2) ? args[1].as_string()->data : "";
#if defined(_WIN32)
        // SetEnvironmentVariableA with NULL deletes; _putenv_s with "" on
        // Windows updates the CRT view so subsequent getenv sees it.
        _putenv_s(name.c_str(), val.c_str());
        SetEnvironmentVariableA(name.c_str(), val.empty() ? NULL : val.c_str());
#else
        if (!val.empty()) setenv(name.c_str(), val.c_str(), 1);
        else unsetenv(name.c_str());
#endif
        return Value::make_none();
    });

    register_native("MKTEMP$", 0, 1, [](const std::vector<Value>& args) -> Value {
        // Returns a unique path in the system temp dir; the file is NOT
        // created. Caller is free to open it however they want.
        std::string prefix = (args.size() >= 1) ? args[0].as_string()->data : "jdb";
#if defined(_WIN32)
        char tmp[MAX_PATH];
        DWORD len = GetTempPathA(MAX_PATH, tmp);
        if (len == 0) tmp[0] = '\0';
        char name[MAX_PATH];
        // A nonzero number makes GetTempFileNameA only build the name, so
        // no file is made. The number counts up within the process, so
        // two calls never answer the same path; a name another process
        // holds is skipped.
        static std::atomic<unsigned> next{(unsigned)(GetTickCount() ^ (GetCurrentProcessId() << 7))};
        for (int tries = 0; tries < 65536; tries++) {
            UINT unique = next.fetch_add(1) & 0xFFFF;
            if (unique == 0) continue;
            if (!GetTempFileNameA(tmp, prefix.c_str(), unique, name)) break;
            if (GetFileAttributesA(name) == INVALID_FILE_ATTRIBUTES) return Value::make_string(name);
        }
        return Value::make_string("");
#else
        const char* tmp = getenv("TMPDIR");
        if (!tmp) tmp = "/tmp";
        std::string tmpl = std::string(tmp) + "/" + prefix + "XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end()); buf.push_back('\0');
        int fd = mkstemp(buf.data());
        if (fd < 0) return Value::make_string("");
        close(fd); unlink(buf.data());
        return Value::make_string(buf.data());
#endif
    });

    register_native("SETLOCALE", 1, -1, [](const std::vector<Value>& args) -> Value {
        std::string loc_name = args[0].as_string()->data;
        // Windows accepts bare names ("de_DE"); glibc on Linux/macOS
        // requires an encoding suffix and the user-facing name often
        // doesn't carry one. Fall through .UTF-8 / .utf8 if the bare
        // name failed and no encoding was already specified.
        const char* set = std::setlocale(LC_ALL, loc_name.c_str());
        std::string applied = loc_name;
        if (!set && loc_name.find('.') == std::string::npos) {
            applied = loc_name + ".UTF-8";
            set = std::setlocale(LC_ALL, applied.c_str());
            if (!set) {
                applied = loc_name + ".utf8";
                set = std::setlocale(LC_ALL, applied.c_str());
            }
        }
        // Numbers keep reading with a point: VAL, CSV, JSON and source text
        // parse through strtod, which follows LC_NUMERIC. The locale's own
        // punctuation reaches the output through g_jd_punct below.
        std::setlocale(LC_NUMERIC, "C");
        try {
            g_jd_locale = std::locale(applied.c_str());
            g_jd_punct = jdb_num::punct_of(g_jd_locale);
            std::cout.imbue(g_jd_locale);
        } catch (const std::runtime_error&) {
            // If the C++ locale fails, keep the previous one
        }
        return Value::make_none();
    });

    register_native("OPTION", [](const std::vector<Value>& args) -> Value {
        if (args.empty()) return Value::make_none();
        std::string opt = args[0].as_string()->data;
        std::transform(opt.begin(), opt.end(), opt.begin(), ::toupper);
        if (opt == "NOCOLOR" || opt == "PLAINTEXT") g_color_errors = false;
        else if (opt == "COLOR") g_color_errors = true;
        else if (opt == "NOAUTOIDENT" || opt == "NOAUTOINDENT") {
            extern bool g_editor_autoindent;
            g_editor_autoindent = false;
        }
        else if (opt == "AUTOIDENT" || opt == "AUTOINDENT") {
            extern bool g_editor_autoindent;
            g_editor_autoindent = true;
        }
        return Value::make_none();
    });

    // ── OS Functions ──────────────────────────────────────────

    auto getos_fn = [](const std::vector<Value>& args) -> Value {
        (void)args;
#if defined(__EMSCRIPTEN__)
        return Value::make_string("WEB");
#elif defined(_WIN32)
        return Value::make_string("WINDOWS");
#elif defined(__APPLE__)
        return Value::make_string("MACOS");
#elif defined(FRUITJAM)
        return Value::make_string("FRUITJAM");
#elif defined(PICOCALC)
        return Value::make_string("PICOCALC");
#elif defined(ESP32)
        return Value::make_string("ESP32");
#elif defined(JDB_MCU)
        return Value::make_string("PICO");
#else
        return Value::make_string("LINUX");
#endif
    };
    register_native("OS.GETOS", getos_fn);
    register_native("OS.GETOS$", getos_fn);

    register_native("OS.ARGS", 0, -1, [](const std::vector<Value>& args) -> Value {
        (void)args;
        // Populated by main() via set_global
        return Value::make_array(); // fallback; main sets the real value
    });

#ifndef JDB_LEAN
    register_native("OS.EXEC", 1, -1, [](const std::vector<Value>& args) -> Value {
        std::string cmd = args[0].as_string()->data;
        // A program path or an argument holding spaces is quoted, unless the
        // caller quoted it already; a command line such as "git status" is
        // not a file and stays as it is.
        auto quoted = [](const std::string& s) {
            if (s.find(' ') == std::string::npos || (!s.empty() && s.front() == '"')) return s;
            return "\"" + s + "\"";
        };
        if (cmd.find(' ') != std::string::npos && std::ifstream(cmd).good())
            cmd = quoted(cmd);
        std::string output;
        int exit_code = -1;
        // With an argument array the program runs without a shell, so no
        // argument can be read as an operator (&, |, >, ;, $ ...).
        if (args.size() >= 2 && args[1].type == ValueType::ARRAY) {
#if defined(_WIN32)
            // MSVCRT command line quoting: backslashes before a quote are
            // doubled and the quote escaped, the whole argument quoted.
            auto argv_quote = [](const std::string& s, bool always) {
                if (!always && !s.empty() && s.find_first_of(" \t\n\v\"") == std::string::npos) return s;
                std::string out = "\"";
                size_t slashes = 0;
                for (char c : s) {
                    if (c == '\\') { slashes++; continue; }
                    if (c == '"') out.append(slashes * 2 + 1, '\\');
                    else out.append(slashes, '\\');
                    slashes = 0;
                    out.push_back(c);
                }
                out.append(slashes * 2, '\\');
                out.push_back('"');
                return out;
            };
            std::string line = cmd;
            std::string all_quoted = cmd;
            bool batch_safe = true;
            for (auto& a : args[1].as_array()->elements) {
                std::string s = a.to_string();
                line += " " + argv_quote(s, false);
                all_quoted += " " + argv_quote(s, true);
                if (s.find_first_of("%\"\r\n") != std::string::npos) batch_safe = false;
            }
            std::string low = cmd;
            std::transform(low.begin(), low.end(), low.begin(), ::tolower);
            while (!low.empty() && low.back() == '"') low.pop_back();
            bool is_batch = low.size() > 4 && (low.compare(low.size() - 4, 4, ".bat") == 0 || low.compare(low.size() - 4, 4, ".cmd") == 0);
            // The arguments are read; an HTTP handler may run while the program
            // waits for the child (the child may well send it the request).
            ExecYield wait(g_active_vm ? &g_active_vm->exec_lock : nullptr);
            SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
            HANDLE rd = nullptr, wr = nullptr;
            if (!CreatePipe(&rd, &wr, &sa, 0)) throw std::runtime_error("OS.EXEC: cannot create a pipe");
            SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
            STARTUPINFOA si = {};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdOutput = wr;
            si.hStdError = wr;
            HANDLE null_in = INVALID_HANDLE_VALUE;
            if (g_exec_stdin_null)
                null_in = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
            if (null_in == INVALID_HANDLE_VALUE) null_in = nullptr;
            si.hStdInput = g_exec_stdin_null ? null_in : GetStdHandle(STD_INPUT_HANDLE);
            // Only this child's own pipe (and an inheritable stdin) is handed
            // down: a child another thread starts meanwhile must not inherit
            // the write end too, or this read waits for that child as well.
            HANDLE inherit[2];
            DWORD ninherit = 0;
            inherit[ninherit++] = wr;
            DWORD in_flags = 0;
            if (si.hStdInput && si.hStdInput != INVALID_HANDLE_VALUE &&
                GetHandleInformation(si.hStdInput, &in_flags) && (in_flags & HANDLE_FLAG_INHERIT))
                inherit[ninherit++] = si.hStdInput;
            SIZE_T attr_size = 0;
            InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
            std::vector<char> attr_buf(attr_size);
            auto attrs = (LPPROC_THREAD_ATTRIBUTE_LIST)attr_buf.data();
            bool have_list = attr_size > 0 &&
                InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size) &&
                UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                          inherit, ninherit * sizeof(HANDLE), nullptr, nullptr);
            STARTUPINFOEXA six = {};
            six.StartupInfo = si;
            six.StartupInfo.cb = sizeof(six);
            six.lpAttributeList = have_list ? attrs : nullptr;
            LPSTARTUPINFOA start_info = have_list ? &six.StartupInfo : &si;
            DWORD create_flags = CREATE_NO_WINDOW | (have_list ? EXTENDED_STARTUPINFO_PRESENT : 0);
            PROCESS_INFORMATION pi = {};
            BOOL ok = FALSE;
            if (!is_batch) {
                std::vector<char> buf_line(line.begin(), line.end());
                buf_line.push_back('\0');
                ok = CreateProcessA(nullptr, buf_line.data(), nullptr, nullptr, TRUE, create_flags, nullptr, nullptr, start_info, &pi);
            }
            if (!ok && (is_batch || GetLastError() == ERROR_FILE_NOT_FOUND)) {
                // A batch file (.cmd, .bat, or a name such as npm that is no
                // .exe) runs under cmd, which reads % and " even inside
                // quotes; every argument is quoted and those characters are
                // refused.
                if (!batch_safe) {
                    if (have_list) DeleteProcThreadAttributeList(attrs);
                    CloseHandle(wr);
                    if (null_in) CloseHandle(null_in);
                    CloseHandle(rd);
                    throw std::runtime_error("OS.EXEC: an argument with % or a double quote cannot be passed to the batch file " + cmd + " safely");
                }
                std::string via_cmd = "cmd /d /s /c \"" + all_quoted + "\"";
                std::vector<char> buf_cmd(via_cmd.begin(), via_cmd.end());
                buf_cmd.push_back('\0');
                ok = CreateProcessA(nullptr, buf_cmd.data(), nullptr, nullptr, TRUE, create_flags, nullptr, nullptr, start_info, &pi);
            }
            if (have_list) DeleteProcThreadAttributeList(attrs);
            CloseHandle(wr);
            if (null_in) CloseHandle(null_in);
            if (ok) {
                char buf[4096];
                DWORD got = 0;
                while (ReadFile(rd, buf, sizeof(buf), &got, nullptr) && got > 0) output.append(buf, got);
                WaitForSingleObject(pi.hProcess, INFINITE);
                DWORD code = 0;
                GetExitCodeProcess(pi.hProcess, &code);
                exit_code = (int)code;
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
            } else {
                output = "cannot start " + cmd;
            }
            CloseHandle(rd);
            Value result = Value::make_object();
            result.as_object()->lower_keys = true;
            result.as_object()->set("output", Value::make_string(console_text_to_utf8(output)));
            result.as_object()->set("exit_code", Value::make_i64(exit_code));
            return result;
#else
            auto sh_quote = [](const std::string& s) {
                std::string out = "'";
                for (char c : s) {
                    if (c == '\'') out += "'\\''";
                    else out.push_back(c);
                }
                return out + "'";
            };
            for (auto& a : args[1].as_array()->elements) cmd += " " + sh_quote(a.to_string());
#endif
        }
#if defined(_WIN32)
        // The outer quotes are what cmd /c strips, so quotes inside survive.
        cmd = "cmd /c \"" + cmd + " 2>&1" + (g_exec_stdin_null ? " <NUL" : "") + "\"";
#else
        cmd = (g_exec_stdin_null ? "exec </dev/null; " : "") + cmd + " 2>&1";
#endif
        // An HTTP handler may run while the program waits for the child.
        ExecYield wait(g_active_vm ? &g_active_vm->exec_lock : nullptr);
#if defined(_WIN32)
        FILE* pipe = _popen(cmd.c_str(), "r");
#else
        FILE* pipe = popen(cmd.c_str(), "r");
#endif
        if (pipe) {
            // fread, not fgets: binary output keeps its NUL bytes.
            char buf[4096];
            size_t got;
            while ((got = fread(buf, 1, sizeof(buf), pipe)) > 0) output.append(buf, got);
#if defined(_WIN32)
            exit_code = _pclose(pipe);
#else
            // pclose answers the wait status: the exit code is inside it, and
            // a signal becomes 128 + its number as in a shell.
            int status = pclose(pipe);
            if (status == -1) exit_code = -1;
            else if (WIFEXITED(status)) exit_code = WEXITSTATUS(status);
            else if (WIFSIGNALED(status)) exit_code = 128 + WTERMSIG(status);
            else exit_code = status;
#endif
        }
        Value result = Value::make_object();
        result.as_object()->lower_keys = true;
#if defined(_WIN32)
        output = console_text_to_utf8(output);
#endif
        result.as_object()->set("output", Value::make_string(output));
        result.as_object()->set("exit_code", Value::make_i64(exit_code));
        return result;
    });
#endif

#if !defined(JDB_LEAN) && !defined(__EMSCRIPTEN__)
    // OS.SPAWN(command$, [args_array$], [options]) -> pid. Starts and returns
    // at once. With an argument array (even an empty one) the program runs
    // without a shell; without one, command$ is a line for cmd / sh.
    register_native("OS.SPAWN", 1, 3, [](const std::vector<Value>& args) -> Value {
        if (args[0].type != ValueType::STRING || args[0].as_string()->data.empty())
            throw std::runtime_error("OS.SPAWN: expects a program or command line");
        std::vector<std::string> argv{args[0].as_string()->data};
        bool use_shell = true;
        if (args.size() >= 2 && args[1].type == ValueType::ARRAY) {
            use_shell = false;
            for (auto& a : args[1].as_array()->elements) argv.push_back(a.to_string());
        } else if (args.size() >= 2 && args[1].type != ValueType::NONE) {
            throw std::runtime_error("OS.SPAWN: the arguments must be an array of strings");
        }
        os_spawn::Options opts;
        if (args.size() >= 3 && args[2].type == ValueType::OBJECT) {
            for (auto& f : args[2].as_object()->fields) {
                std::string key = f.first;
                for (char& c : key) c = (char)std::toupper((unsigned char)c);
                if (key == "CWD") opts.cwd = f.second.to_string();
                else if (key == "OUTPUT") opts.output = f.second.to_string();
                else if (key == "HIDDEN") opts.hidden = f.second.to_bool();
                else if (key == "ENV") {
                    if (f.second.type != ValueType::OBJECT)
                        throw std::runtime_error("OS.SPAWN: ENV must be a map of names to values");
                    for (auto& e : f.second.as_object()->fields)
                        opts.env.emplace_back(e.first, e.second.to_string());
                } else {
                    throw std::runtime_error("OS.SPAWN: unknown option " + f.first + " (CWD, ENV, OUTPUT, HIDDEN)");
                }
            }
        } else if (args.size() >= 3 && args[2].type != ValueType::NONE) {
            throw std::runtime_error("OS.SPAWN: the options must be a map");
        }
        return Value::make_i64(os_spawn::start(argv, use_shell, opts));
    });

    // OS.WAIT(pid, [timeout_ms]) -> exit code, or NONE when the child still
    // runs after timeout_ms. Only for processes OS.SPAWN started.
    register_native("OS.WAIT", 1, 2, [](const std::vector<Value>& args) -> Value {
        int64_t pid = args[0].to_int();
        ExecYield wait(g_active_vm ? &g_active_vm->exec_lock : nullptr);
        int64_t timeout_ms = args.size() >= 2 ? args[1].to_int() : -1;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms < 0 ? 0 : timeout_ms);
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(os_spawn::table_mutex());
                auto it = os_spawn::table().find(pid);
                if (it == os_spawn::table().end())
                    throw std::runtime_error("OS.WAIT: process " + std::to_string(pid) + " was not started by OS.SPAWN");
                if (os_spawn::poll_locked(pid, it->second, 0)) return Value::make_i64(it->second.exit_code);
            }
            if (timeout_ms >= 0 && std::chrono::steady_clock::now() >= deadline) return Value::make_none();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });

    // OS.ALIVE(pid) -> BOOLEAN, for any process.
    register_native("OS.ALIVE", 1, 1, [](const std::vector<Value>& args) -> Value {
        int64_t pid = args[0].to_int();
        {
            std::lock_guard<std::mutex> lock(os_spawn::table_mutex());
            auto it = os_spawn::table().find(pid);
            if (it != os_spawn::table().end())
                return Value::make_bool(!os_spawn::poll_locked(pid, it->second, 0));
        }
        if (pid <= 0) return Value::make_bool(false);
#if defined(_WIN32)
        HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
        if (!h) return Value::make_bool(GetLastError() == ERROR_ACCESS_DENIED);
        bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
        CloseHandle(h);
        return Value::make_bool(alive);
#else
        return Value::make_bool(kill((pid_t)pid, 0) == 0 || errno == EPERM);
#endif
    });

    // OS.KILL(pid) -> BOOLEAN. Ends the process at once (TerminateProcess,
    // SIGKILL); FALSE when it was gone or may not be ended.
    register_native("OS.KILL", 1, 1, [](const std::vector<Value>& args) -> Value {
        int64_t pid = args[0].to_int();
        if (pid <= 0 || pid == os_spawn::self_pid()) return Value::make_bool(false);
#if defined(_WIN32)
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, (DWORD)pid);
        if (!h) return Value::make_bool(false);
        bool ok = TerminateProcess(h, 137) != 0;
        CloseHandle(h);
        return Value::make_bool(ok);
#else
        return Value::make_bool(kill((pid_t)pid, SIGKILL) == 0);
#endif
    });

    register_native("OS.PID", 0, 0, [](const std::vector<Value>&) -> Value {
        return Value::make_i64(os_spawn::self_pid());
    });

    register_native("OS.SELF$", 0, 0, [](const std::vector<Value>&) -> Value {
        return Value::make_string(os_spawn::self_path());
    });
#endif

#ifndef JDB_LEAN
    register_native("OS.HOSTNAME$", 0, -1, [](const std::vector<Value>& args) -> Value {
        (void)args;
        char buf[256] = {};
#if defined(_WIN32)
        DWORD sz = sizeof(buf);
        GetComputerNameA(buf, &sz);
#else
        gethostname(buf, sizeof(buf));
#endif
        return Value::make_string(buf);
    });
#endif

#ifndef JDB_LEAN
    register_native("OS.IP$", 0, -1, [](const std::vector<Value>& args) -> Value {
        (void)args;
        std::string ip = "127.0.0.1";
#if defined(_WIN32)
        ULONG buf_size = 15000;
        PIP_ADAPTER_ADDRESSES pAddresses = (PIP_ADAPTER_ADDRESSES)malloc(buf_size);
        if (pAddresses) {
            DWORD ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, NULL, pAddresses, &buf_size);
            if (ret == ERROR_BUFFER_OVERFLOW) {
                free(pAddresses);
                pAddresses = (PIP_ADAPTER_ADDRESSES)malloc(buf_size);
                if (pAddresses) ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, NULL, pAddresses, &buf_size);
            }
            if (ret == NO_ERROR) {
                for (auto pAddr = pAddresses; pAddr; pAddr = pAddr->Next) {
                    // Skip loopback and down interfaces
                    if (pAddr->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
                    if (pAddr->OperStatus != IfOperStatusUp) continue;
                    for (auto pUni = pAddr->FirstUnicastAddress; pUni; pUni = pUni->Next) {
                        auto sa = (struct sockaddr_in*)pUni->Address.lpSockaddr;
                        char buf[INET_ADDRSTRLEN];
                        inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf));
                        std::string candidate(buf);
                        if (candidate != "127.0.0.1" && candidate.substr(0,4) != "169.") {
                            ip = candidate;
                            goto found;
                        }
                    }
                }
                found:;
            }
            free(pAddresses);
        }
#endif
        return Value::make_string(ip);
    });
#endif

    register_native("OS.FEATURE", 1, 1, [](const std::vector<Value>& args) -> Value {
        // Reports whether the running binary advertises a given build feature.
        // Used by tests/programs that need to skip work the current backend
        // doesn't support - e.g. `IF NOT OS.FEATURE("NATIVEC") THEN ...`.
        if (args.empty() || args[0].type != ValueType::STRING)
            return Value::make_bool(false);
        std::string name = args[0].as_string()->data;
        for (auto& c : name) c = (char)std::toupper((unsigned char)c);

        // Interpreter never reports NATIVEC. INTERPRETER is its inverse.
        if (name == "NATIVEC")     return Value::make_bool(false);
        if (name == "INTERPRETER") return Value::make_bool(true);

        // Optional build flags - true iff this jdBasic.exe was built with them.
        bool on = false;
#ifdef COM
        if (name == "COM") on = true;
#endif
#ifdef HTTP
        if (name == "HTTP") on = true;
#endif
#ifdef NET
        if (name == "NET") on = true;
#endif
#ifdef USE_SERIAL
        if (name == "SERIAL") on = true;
#endif
#ifdef GFX
        if (name == "GFX") on = true;
#endif
#ifdef IMGUI
        if (name == "IMGUI") on = true;
#endif
#ifdef LLM
        if (name == "LLM") on = true;
#endif
#ifdef ONNX
        if (name == "ONNX") on = true;
#endif
#ifdef SQLITE
        if (name == "SQLITE") on = true;
#endif
#ifdef JDB_USE_UIA
        if (name == "UIA") on = true;
#endif
#ifdef PYTHON
        if (name == "PYTHON") on = true;
#endif
#ifdef FORMS
        if (name == "FORMS") on = true;
#endif
#ifdef OPENGL
        if (name == "OPENGL") on = true;
#endif
#if defined(OPENGL) && defined(JOLT)
        if (name == "JOLT") on = true;
#endif
#if defined(OPENGL) && defined(MESHOPT)
        if (name == "MESHOPT") on = true;
#endif
#ifdef MINIAUDIO
        if (name == "MINIAUDIO") on = true;
#endif
#if defined(GFX) || defined(SOUND_DSP)
        if (name == "SOUND") on = true;  // the SOUND.* synth and sequencer
#endif
#ifdef FX
        if (name == "FX") on = true;
#endif
#ifdef MIDI
        if (name == "MIDI") on = true;
#endif
#ifdef MCPSERVER
        if (name == "MCPSERVER") on = true;  // --mcp speaks over stdio
#endif
#ifdef LLVM_CODEGEN
        if (name == "LLVMC") on = true;  // compiler available (--compile)
#endif
        return Value::make_bool(on);
    });

#ifndef JDB_LEAN
    register_native("OS.SCREENSHOT", 1, 3, [](const std::vector<Value>& args) -> Value {
        // OS.SCREENSHOT(path$ [, mode$] [, caption$]) -> int rc (0 = ok).
        //   mode$    : "screen" (default) | "window" (frame) | "client" (content)
        //   caption$ : optional FindWindow title; empty => foreground window
        // The image format (.png / .jpg / .bmp / .tif / .gif) is taken from the
        // path's extension. Windows-only; returns -100 on other platforms.
        if (args.empty() || args[0].type != ValueType::STRING)
            return Value::make_i64(-1);
        std::string path = args[0].as_string()->data;
        std::string mode = (args.size() >= 2 && args[1].type == ValueType::STRING)
                           ? args[1].as_string()->data : std::string();
        std::string cap  = (args.size() >= 3 && args[2].type == ValueType::STRING)
                           ? args[2].as_string()->data : std::string();
        int rc = jdb_screencap(path.c_str(),
                               mode.empty() ? nullptr : mode.c_str(),
                               cap.empty()  ? nullptr : cap.c_str());
        return Value::make_i64(rc);
    });

    // IMAGE.CONVERT(src$, dst$) -> int rc (0 = ok); format from dst$'s extension.
    register_native("IMAGE.CONVERT", 2, 2, [](const std::vector<Value>& args) -> Value {
        if (args[0].type != ValueType::STRING) return Value::make_i64(-6);
        if (args[1].type != ValueType::STRING) return Value::make_i64(-1);
        return Value::make_i64(jdb_imgconvert(args[0].as_string()->data.c_str(),
                                              args[1].as_string()->data.c_str()));
    });

    auto int_arg = [](const Value& v, int64_t& out) {
        if (!is_numeric(v.type)) return false;
        double d = v.to_double();
        if (!(d > -2147483648.0 && d < 2147483648.0)) return false;
        out = (int64_t)d;
        return true;
    };
    auto clamp_int = [](int64_t v) { return (int)std::max<int64_t>(INT_MIN, std::min<int64_t>(INT_MAX, v)); };

    // IMAGE.CROP(src$, dst$, x, y, w, h) -> int rc
    register_native("IMAGE.CROP", 6, 6, [=](const std::vector<Value>& args) -> Value {
        if (args[0].type != ValueType::STRING) return Value::make_i64(-6);
        if (args[1].type != ValueType::STRING) return Value::make_i64(-1);
        int64_t r[4];
        for (int i = 0; i < 4; i++) if (!int_arg(args[2 + i], r[i])) return Value::make_i64(-2);
        return Value::make_i64(jdb_imgcrop(args[0].as_string()->data.c_str(), args[1].as_string()->data.c_str(),
                                           clamp_int(r[0]), clamp_int(r[1]), clamp_int(r[2]), clamp_int(r[3])));
    });

    // IMAGE.RESIZE(src$, dst$, w, h) -> int rc
    register_native("IMAGE.RESIZE", 4, 4, [=](const std::vector<Value>& args) -> Value {
        if (args[0].type != ValueType::STRING) return Value::make_i64(-6);
        if (args[1].type != ValueType::STRING) return Value::make_i64(-1);
        int64_t w, h;
        if (!int_arg(args[2], w) || !int_arg(args[3], h)) return Value::make_i64(-2);
        return Value::make_i64(jdb_imgresize(args[0].as_string()->data.c_str(), args[1].as_string()->data.c_str(),
                                             clamp_int(w), clamp_int(h)));
    });

    // IMAGE.ROTATE(src$, dst$, degrees) -> int rc. A JPEG written as a JPEG
    // is turned by its EXIF orientation alone, so it loses nothing; any
    // other picture is written turned (Windows).
    register_native("IMAGE.ROTATE", 3, 3, [=](const std::vector<Value>& args) -> Value {
        if (args[0].type != ValueType::STRING) return Value::make_i64(-6);
        if (args[1].type != ValueType::STRING) return Value::make_i64(-1);
        int64_t deg;
        if (!int_arg(args[2], deg) || deg % 90 != 0) return Value::make_i64(-2);
        int quarters = (int)(((deg / 90) % 4 + 4) % 4);
        std::string src = args[0].as_string()->data, dst = args[1].as_string()->data;
        std::string ext = dst.size() >= 5 ? dst.substr(dst.size() - 5) : dst;
        for (auto& c : ext) c = (char)tolower((unsigned char)c);
        bool jpeg_out = ext.size() >= 4 && (ext.substr(ext.size() - 4) == ".jpg" || ext == ".jpeg");
        jdb_image::Bytes file, out;
        jdb_image::Meta meta;
        if (jpeg_out && jdb_image::read_file(src, file) && jdb_image::read_meta(file, meta) &&
            meta.format == "jpeg") {
            int rc = jdb_image::rotate_jpeg(file, quarters, out);
            if (rc != 0) return Value::make_i64(rc);
            return Value::make_i64(jdb_image::write_file(dst, out) ? 0 : -1);
        }
        return Value::make_i64(jdb_imgrotate(src.c_str(), dst.c_str(), quarters));
    });

    // IMAGE.SIZE(src$) -> [width, height] as displayed, [0, 0] when unreadable
    register_native("IMAGE.SIZE", 1, 1, [](const std::vector<Value>& args) -> Value {
        int w = 0, h = 0;
        jdb_image::Bytes file;
        if (args[0].type == ValueType::STRING && jdb_image::read_file(args[0].as_string()->data, file))
            jdb_image::display_size(file, w, h);
        Value r = Value::make_array();
        r.as_array()->elements.push_back(Value::make_i64(w));
        r.as_array()->elements.push_back(Value::make_i64(h));
        return r;
    });

    // IMAGE.META(src$) -> map; empty for a missing file or another format
    register_native("IMAGE.META", 1, 1, [](const std::vector<Value>& args) -> Value {
        Value m = Value::make_object();
        auto* o = m.as_object();
        jdb_image::Bytes file;
        jdb_image::Meta meta;
        if (args[0].type != ValueType::STRING || !jdb_image::read_file(args[0].as_string()->data, file) ||
            !jdb_image::read_meta(file, meta))
            return m;
        o->set("format", Value::make_string(meta.format));
        if (meta.orientation) o->set("orientation", Value::make_i64(meta.orientation));
        for (auto& t : meta.texts) o->set(t.first, Value::make_string(t.second));
        if (meta.has_gps) {
            o->set("gps_latitude", Value::make_f64(meta.latitude));
            o->set("gps_longitude", Value::make_f64(meta.longitude));
        }
        if (meta.has_altitude) o->set("gps_altitude", Value::make_f64(meta.altitude));
        if (!meta.xmp.empty()) o->set("xmp", Value::make_string(meta.xmp));
        if (meta.iptc) o->set("iptc", Value::make_bool(true));
        if (meta.has_comment) o->set("comment", Value::make_string(meta.comment));
        if (!meta.png_text.empty()) {
            Value t = Value::make_object();
            for (auto& kv : meta.png_text) t.as_object()->set(kv.first, Value::make_string(kv.second));
            o->set("text", t);
        }
        return m;
    });

    // IMAGE.STRIP(src$, dst$ [, what$]) -> int rc
    register_native("IMAGE.STRIP", 2, 3, [](const std::vector<Value>& args) -> Value {
        if (args[0].type != ValueType::STRING) return Value::make_i64(-6);
        if (args[1].type != ValueType::STRING) return Value::make_i64(-1);
        std::string what = "all";
        if (args.size() > 2) {
            if (args[2].type != ValueType::STRING) return Value::make_i64(-3);
            what = args[2].as_string()->data;
            for (auto& c : what) c = (char)tolower((unsigned char)c);
        }
        if (what != "all" && what != "gps") return Value::make_i64(-3);
        jdb_image::Bytes file, out;
        if (!jdb_image::read_file(args[0].as_string()->data, file)) return Value::make_i64(-6);
        int rc = jdb_image::strip(file, what, out);
        if (rc != 0) return Value::make_i64(rc);
        return Value::make_i64(jdb_image::write_file(args[1].as_string()->data, out) ? 0 : -1);
    });

    // IMAGE.SETMETA(src$, dst$, fields) -> int rc
    register_native("IMAGE.SETMETA", 3, 3, [](const std::vector<Value>& args) -> Value {
        if (args[0].type != ValueType::STRING) return Value::make_i64(-6);
        if (args[1].type != ValueType::STRING) return Value::make_i64(-1);
        bool not_map = args[2].type != ValueType::OBJECT || !args[2].as_object();
#ifdef COM
        if (args[2].is_com()) not_map = true;
#endif
        if (not_map) return Value::make_i64(-3);
        jdb_image::Fields fields;
        for (auto& kv : args[2].as_object()->fields) {
            if (kv.second.type != ValueType::STRING) return Value::make_i64(-3);
            std::string name = kv.first;
            for (auto& c : name) c = (char)tolower((unsigned char)c);
            fields.push_back({ name, kv.second.as_string()->data });
        }
        jdb_image::Bytes file, out;
        if (!jdb_image::read_file(args[0].as_string()->data, file)) return Value::make_i64(-6);
        int rc = jdb_image::set_meta(file, fields, out);
        if (rc != 0) return Value::make_i64(rc);
        return Value::make_i64(jdb_image::write_file(args[1].as_string()->data, out) ? 0 : -1);
    });
#endif

#ifndef JDB_LEAN
    // The load between two readings of the system's CPU time counters: since
    // the previous call, or over a tenth of a second for the first one.
    register_native("OS.LOAD", 0, 0, [](const std::vector<Value>&) -> Value {
        static std::mutex mu;
        static uint64_t prev_idle = 0, prev_total = 0;
        static bool have_prev = false;
        std::lock_guard<std::mutex> lock(mu);
        uint64_t idle = 0, total = 0;
        if (!cpu_times(idle, total)) return Value::make_f64(0.0);
        if (!have_prev) {
            prev_idle = idle;
            prev_total = total;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (!cpu_times(idle, total)) return Value::make_f64(0.0);
        }
        uint64_t d_total = total - prev_total;
        uint64_t d_idle = idle - prev_idle;
        prev_idle = idle;
        prev_total = total;
        have_prev = true;
        if (d_total == 0) return Value::make_f64(0.0);
        double load = 100.0 * (double)(d_total - std::min(d_idle, d_total)) / (double)d_total;
        return Value::make_f64(load);
    });

    register_native("SYS.MEMORY", 0, 0, [](const std::vector<Value>&) -> Value {
        uint64_t total = 0, avail = 0;
        if (!memory_bytes(total, avail))
            throw std::runtime_error("SYS.MEMORY: this platform cannot report its memory");
        Value m = Value::make_object();
        m.as_object()->lower_keys = true;
        m.as_object()->set("total", Value::make_i64((int64_t)total));
        m.as_object()->set("free", Value::make_i64((int64_t)avail));
        return m;
    });
#endif

    // ── Reactive system ───────────────────────────────────────

    register_native("REACT_BIND", 4, 4, [this](const std::vector<Value>& args) -> Value {
        std::string var = args[0].as_string()->data;
        std::string formula = args[1].as_string()->data;
        std::string func = args[2].as_string()->data;
        std::vector<std::string> deps;
        if (args[3].type == ValueType::ARRAY)
            for (auto& d : args[3].as_array()->elements)
                deps.push_back(d.as_string()->data);
        bind_reactive(var, formula, func, deps);
        return Value::make_none();
    });

    register_native("UNREACT", 1, -1, [this](const std::vector<Value>& args) -> Value {
        std::string name = args[0].as_string()->data;
        if (name == "ALL" || name == "*") {
            reactive_bindings.clear();
        } else {
            reactive_bindings.erase(name);
        }
        return Value::make_none();
    });

    register_native("TRON", 0, 0, [this](const std::vector<Value>& args) -> Value {
        (void)args;
        trace_enabled = true;
        emit("Trace ON\n");
        return Value::make_none();
    });

    register_native("TROFF", 0, 0, [this](const std::vector<Value>& args) -> Value {
        (void)args;
        trace_enabled = false;
        emit("Trace OFF\n");
        return Value::make_none();
    });

    register_native("DUMP", 0, 1, [this](const std::vector<Value>& args) -> Value {
        std::string what = args.empty() ? std::string("GLOBAL") : TextArg(args[0]).get();
        std::transform(what.begin(), what.end(), what.begin(), ::toupper);

        if (what == "REACT") {
            if (reactive_bindings.empty()) {
                emit("No reactive bindings.\n");
            } else {
                emit("--- Reactive Graph (" + std::to_string(reactive_bindings.size()) + " bindings) ---\n");
                for (auto& [name, b] : reactive_bindings) {
                    std::string line = "  " + name + " -> " + b.formula + "  [deps: ";
                    for (size_t i = 0; i < b.dependencies.size(); i++) {
                        if (i > 0) line += ", ";
                        line += b.dependencies[i];
                    }
                    line += "]\n";
                    emit(line);
                }
            }
        } else if (what == "STACK") {
            emit("--- Call Stack (" + std::to_string(frames.size()) + " frames) ---\n");
            for (size_t i = 0; i < frames.size(); i++) {
                int line = 0;
                if (frames[i].chunk && frames[i].ip > 0)
                    line = frames[i].chunk->line_at(frames[i].ip - 1);
                emit("  #" + std::to_string(i) + " line " + std::to_string(line) + "\n");
            }
        } else if (what == "FUNCS" || what == "FUNCTIONS") {
            emit("--- Functions (" + std::to_string(owned_funcs.size()) + ") ---\n");
            for (auto& f : owned_funcs)
                if (!f.name.empty()) emit("  " + f.name + " (" + std::to_string(f.arity) + " params)\n");
        } else { // GLOBAL or VARS (default)
            emit("--- Global Variables (" + std::to_string(global_names.size()) + ") ---\n");
            for (auto& [name, slot] : global_names) {
                if (slot < globals.size() && name.substr(0, 2) != "__")
                    emit("  " + name + " = " + globals[slot].to_string() + "\n");
            }
        }
        return Value::make_none();
    });

    // ── Dynamic code ─────────────────────────────────────────

    register_native("EXECUTE", 1, -1, [this](const std::vector<Value>& args) -> Value {
        std::string code = args[0].as_string()->data;
        if (on_execute) on_execute(*this, code);
        return Value::make_none();
    });

    register_native("EVAL", 1, -1, [this](const std::vector<Value>& args) -> Value {
        std::string expr_str = args[0].as_string()->data;
        if (on_eval) return on_eval(*this, expr_str);
        return Value::make_none();
    });

    // JDB.CHECK$(code) - Lex + Parse only. Returns "" if the code is
    // syntactically valid, or the error message otherwise. No execution
    // happens, no globals or functions get registered. Useful for the
    // MCP jdb_check tool: validate a snippet before EXECUTE'ing it on
    // the persistent VM.
#ifndef JDB_LEAN
    register_native("JDB.CHECK$", 1, 1, [this](const std::vector<Value>& args) -> Value {
        std::string code = args[0].as_string()->data;
        if (on_check) return Value::make_string(on_check(*this, code));
        return Value::make_string("JDB.CHECK$ unavailable: host did not register on_check");
    });

    // JDB.NAMES(code) - the names a snippet reads, writes and defines, from
    // its parse tree; nothing runs. A parse error raises.
    register_native("JDB.NAMES", 1, 1, [this](const std::vector<Value>& args) -> Value {
        std::string code = (args[0].type == ValueType::STRING && args[0].as_string())
                               ? args[0].as_string()->data : TextArg(args[0]).get();
        code += "\n";
        Lexer lexer(code);
        auto tokens = lexer.tokenize();
        Parser parser(std::move(tokens));
        parser.predeclared_types = known_types;
        auto ast = parser.parse();
        SnippetNames names{ *this, parser.imported_modules };
        names.prepass(ast);
        names.stmts(ast, nullptr);
        auto as_array = [](const std::vector<std::string>& list) {
            Value arr = Value::make_array();
            for (auto& n : list) arr.as_array()->elements.push_back(Value::make_string(n));
            return arr;
        };
        Value out = Value::make_object();
        out.as_object()->set("reads", as_array(names.reads));
        out.as_object()->set("writes", as_array(names.writes));
        out.as_object()->set("funcs", as_array(names.funcs));
        return out;
    });
#endif

    // JDB.ALIASES() - the old names that still resolve, each mapped to its
    // new name. tools/jdb-fix.jdb rewrites source files from it.
    register_native("JDB.ALIASES", 0, 0, [](const std::vector<Value>&) -> Value {
        Value m = Value::make_object();
        for (const NameAlias& a : kNameAliases)
            m.as_object()->set(a.old_name, Value::make_string(a.new_name));
        return m;
    });

    // JDB.GLOBAL_GET(name$) - read a single global by (case-insensitive)
    // name. Returns NONE if the name is unknown. Companion to set_global.
    // Used by the MCP jdb_save_state tool to capture a value-copy of each
    // user variable before an experimental snippet runs.
    register_native("JDB.GLOBAL_GET", 1, 1, [this](const std::vector<Value>& args) -> Value {
        std::string nm = args[0].as_string()->data;
        for (auto& c : nm) c = (char)std::toupper((unsigned char)c);
        auto it = global_names.find(nm);
        if (it == global_names.end() || it->second >= globals.size())
            return Value::make_none();
        return globals[it->second];
    });

    // JDB.GLOBAL_SET(name$, value) - write a single global by name.
    // Allocates the slot if the name is new. Companion to GLOBAL_GET;
    // jdb_restore_state writes saved values back into place via this.
    register_native("JDB.GLOBAL_SET", 2, 2, [this](const std::vector<Value>& args) -> Value {
        std::string nm = args[0].as_string()->data;
        for (auto& c : nm) c = (char)std::toupper((unsigned char)c);
        set_global(nm, args[1]);
        return Value::make_none();
    });

    // ── Pipe apply (internal: calls funcref with value) ─────
    // An array argument is walked cell by cell; the closure of a
    // LAMBDA USE(...) is one value wherever it stands: in the function's
    // place, as the piped value, or as a cell of either.
    struct PipeShape : VmShape {
        static bool is_row(const Value& a, int64_t i) {
            const Value& c = a.as_array()->elements[(size_t)i];
            return c.type == ValueType::ARRAY && !c.as_array()->is_closure;
        }
    };
    extra_no_vectorize.insert("__PIPE_APPLY");
    register_native("__PIPE_APPLY", 2, 2, [this](const std::vector<Value>& args) -> Value {
        auto walked = [](const Value& v) { return v.type == ValueType::ARRAY && !v.as_array()->is_closure; };
        const Value& fn = args[0];
        const Value& piped = args[1];
        if (!walked(fn) && !walked(piped)) return call_funcref(fn, {piped});
        std::vector<jdb_shape::Branch<PipeShape>> ops;
        ops.push_back(walked(fn) ? jdb_shape::Branch<PipeShape>{ true, fn, Value() }
                                 : jdb_shape::Branch<PipeShape>{ false, Value(), fn });
        ops.push_back(walked(piped) ? jdb_shape::Branch<PipeShape>{ true, piped, Value() }
                                    : jdb_shape::Branch<PipeShape>{ false, Value(), piped });
        return jdb_shape::zip<PipeShape>(ops, [this](const std::vector<Value>& cells) {
            return call_funcref(cells[0], {cells[1]});
        });
    });

    // ── Event system ─────────────────────────────────────────

    register_native("__EVENT_ON", 2, 2, [this](const std::vector<Value>& args) -> Value {
        std::string event_name = args[0].as_string()->data;
        std::string handler = args[1].as_string()->data;
        event_on(event_name, handler);
        return Value::make_none();
    });

    // RAISEEVENT hands its data as one array literal (see the parser).
    register_native("__EVENT_RAISE", 2, 2, [this](const std::vector<Value>& args) -> Value {
        std::string event_name = args[0].as_string()->data;
        if (args[1].type != ValueType::ARRAY)
            throw std::runtime_error("__EVENT_RAISE: the event data must be an array");
        event_raise(event_name, args[1].as_array()->elements);
        return Value::make_none();
    });
}
