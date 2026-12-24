#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <chrono>
#include <algorithm>
#include <set>
#include <unordered_set>
#include <functional>
#include <mutex>
#include <filesystem>
#include "lexer.h"
#include "parser.h"
#include "compiler.h"
#include "undeclared_check.h"
#include "builtin_sigs.h"
#include "pcode.h"
#include "vm.h"
#include "console.h"
#include "editor.h"
#include "errors.h"
#include "natives_list.h"
#include "jdb_module_path.h"
#include <cstdio>
#include <cctype>

// A builtin the native compiler has to guess the answer's kind of: the table
// records no kind for it and the compiler has no answer of its own. Shared by
// --lint, which lists these, and by -c, which prints them.
static bool unrecorded_return_kind(const std::string& name) {
    const BuiltinSig* sig = builtin_sig(name);
    return sig != nullptr && sig->ret == BuiltinRet::Unknown &&
           (sig->flags & BF_COMPILER_HANDLES) == 0;
}

// Every old name the program and its modules used (jdb_aliases.h), and
// every handler named by a string where a funcref belongs.
static std::vector<AliasUse> all_alias_uses(const Lexer& lexer, const Parser& parser,
                                            const std::vector<StmtPtr>& ast) {
    std::vector<AliasUse> uses = lexer.alias_uses();
    uses.insert(uses.end(), parser.module_alias_uses.begin(), parser.module_alias_uses.end());
    for (auto& h : find_string_handlers(ast)) {
        bool call_form = h.name.rfind("CALL ", 0) == 0;
        std::string name = call_form ? h.name.substr(5) : h.name;
        std::string up = name;
        std::transform(up.begin(), up.end(), up.begin(), ::toupper);
        uses.push_back({ h.file, h.line, call_form ? h.name : "\"" + name + "\"", up + "@" });
    }
    return uses;
}

static std::string alias_warning(const AliasUse& u, const std::string& main_file) {
    std::string where = u.file.empty() ? main_file : u.file;
    std::string head = "warning at " + (where.empty() ? std::string("line ") : where + ":") +
                       std::to_string(u.line) + ": ";
    if (!u.old_name.empty() && u.old_name[0] == '"')
        return head + u.old_name + " names a handler by a string, use " + u.new_name + ".";
    return head + u.old_name + " is an old name, use " + u.new_name + ".";
}

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <conio.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <unistd.h>
#include <termios.h>
#else
#include <unistd.h>
#include <termios.h>
#endif

// One key from the console, without echo and without waiting for Return.
static int wait_key() {
#if defined(_WIN32)
    int c = _getch();
    if (c == 0 || c == 224) _getch();
    return c;
#else
    struct termios saved, raw;
    if (tcgetattr(STDIN_FILENO, &saved) != 0) return getchar();
    raw = saved;
    raw.c_lflag &= ~(ICANON | ECHO);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    unsigned char ch = 0;
    int got = (int)read(STDIN_FILENO, &ch, 1);
    tcsetattr(STDIN_FILENO, TCSANOW, &saved);
    return got == 1 ? ch : 27;
#endif
}

#if defined(_WIN32) && defined(LLVM_CODEGEN)
#include <vector>
// Parse a PE file's import directory and return the names of the DLLs it
// statically imports (e.g. "SDL3.dll"). Best-effort: returns empty on any
// malformed/unreadable input. Used by the `-c` path to copy a compiled
// .exe's runtime DLL closure next to it so it runs outside build/.
static std::vector<std::string> pe_imported_dlls(const std::filesystem::path& file) {
    std::vector<std::string> out;
    std::ifstream f(file, std::ios::binary);
    if (!f) return out;
    std::vector<char> buf((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());
    if (buf.size() < sizeof(IMAGE_DOS_HEADER)) return out;
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(buf.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return out;
    if (dos->e_lfanew < 0 ||
        (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > buf.size()) return out;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(buf.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return out;
    if (nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return out;  // x64 only
    auto& imp = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (imp.VirtualAddress == 0 || imp.Size == 0) return out;

    // Map an RVA to a raw-file offset via the section table.
    auto* sec = IMAGE_FIRST_SECTION(nt);
    int nsec = nt->FileHeader.NumberOfSections;
    auto rva_to_off = [&](DWORD rva) -> long long {
        for (int i = 0; i < nsec; i++) {
            DWORD va = sec[i].VirtualAddress;
            DWORD sz = sec[i].SizeOfRawData;
            if (rva >= va && rva < va + sz)
                return (long long)sec[i].PointerToRawData + (rva - va);
        }
        return -1;
    };
    long long imp_off = rva_to_off(imp.VirtualAddress);
    if (imp_off < 0) return out;
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(buf.data() + imp_off);
         (char*)(d + 1) <= buf.data() + buf.size(); d++) {
        if (d->Name == 0) break;
        long long noff = rva_to_off(d->Name);
        if (noff < 0 || (size_t)noff >= buf.size()) break;
        const char* nm = buf.data() + noff;
        size_t maxlen = buf.size() - (size_t)noff, l = 0;
        while (l < maxlen && nm[l]) l++;
        if (l > 0 && l < maxlen) out.emplace_back(nm, l);
    }
    return out;
}
#endif

#ifdef COM
#include "com.h"
#include <objbase.h>
#endif
#include "http.h"
#ifdef NET
#include "net.h"
#include "node.h"
#endif
#ifdef USE_SERIAL
#include "serial.h"
#endif
#ifdef GFX
#include "graphics.h"
#endif
#ifdef OPENGL
#include "opengl.h"
#include "scene.h"
#include "scene_physics.h"
#include "scene_tape.h"
#endif
#ifdef IMGUI
#include "gui.h"
#endif
#ifdef TUI
#include "tui.h"
#endif
#ifdef FORMS
#include "forms.h"
#endif
#include "sound.h"
#include "audio_fx.h"
#include "midi.h"
#include "audio_io.h"
#include "dap.h"
#include "ffi.h"
#include "ai.h"
#include "numerics.h"
#ifdef SQLITE
#include "sql.h"
#endif
#ifdef JDB_USE_UIA
#include "uia.h"
#endif
#include "pybridge.h"
#include "llm.h"
#include "version.h"
#ifdef LLVM_CODEGEN
#include "llvm_codegen.h"
#endif
#ifdef MCPSERVER
#include "mcp_stdio.h"
#endif
#ifdef FTXUI
#include "repl_ftxui.h"
#endif

#ifdef LLM
// llm.cpp's ensure_backend() references this embed-API global to locate ggml
// backend DLLs in a non-standard directory (the Godot embed case). In the
// standalone EXE the backends auto-register from DLLs beside the binary, so an
// empty value is correct; only jdb_embed_api.cpp (compiled into jdbrt.dll)
// actually sets it. Defined here so the LLM-enabled EXE links.
std::string g_jdb_embed_dll_dir;
#endif

// ── Reference AST dump ──────────────────────────────────────
//
// Prints the parse tree in a canonical form so a parser written in jdBasic can
// be compared against this one. Kinds and types are printed as their enum
// values rather than names, the same choice --dump-tokens makes: the other
// side reads the numbering out of the headers, so nothing has to be kept in
// step by hand. Only fields that differ from their default are printed, which
// keeps the output readable and still surfaces a disagreement either way.

static std::string ast_escape(const std::string& s) {
    std::string v;
    for (char c : s) {
        if (c == '\\')      v += "\\\\";
        else if (c == '\n') v += "\\n";
        else if (c == '\t') v += "\\t";
        else if (c == '\r') v += "\\r";
        else if (c == ' ')  v += "\\s";
        else if (c == ')')  v += "\\)";
        else                v += c;
    }
    return v;
}

static std::string ast_num(double d) {
    char buf[40];
    snprintf(buf, sizeof(buf), "%.17g", d);
    return buf;
}

static void dump_expr(const Expr* e, int ind);
static void dump_stmt(const Stmt* s, int ind);

static void dump_pad(int ind) { for (int i = 0; i < ind; i++) std::cout << "  "; }

static void dump_expr(const Expr* e, int ind) {
    if (!e) return;
    dump_pad(ind);
    std::cout << "(e" << (int)e->kind << " l" << e->line;
    if (e->int_val)        std::cout << " i=" << e->int_val;
    if (e->float_val != 0) std::cout << " f=" << ast_num(e->float_val);
    if (!e->str_val.empty())   std::cout << " s=" << ast_escape(e->str_val);
    if (e->bool_val)           std::cout << " b=1";
    if (e->is_funcref_lit)     std::cout << " fr=1";
    if (e->kind == ExprKind::BINARY || e->kind == ExprKind::UNARY)
        std::cout << " op=" << (int)e->op;
    if (!e->func_name.empty()) std::cout << " fn=" << ast_escape(e->func_name);
    for (auto& k : e->map_keys)        std::cout << " k=" << ast_escape(k);
    for (auto& p : e->lambda_params)   std::cout << " lp=" << ast_escape(p);
    for (auto& c : e->lambda_captures) std::cout << " lc=" << ast_escape(c);
    std::cout << "\n";
    dump_expr(e->left.get(), ind + 1);
    dump_expr(e->right.get(), ind + 1);
    for (auto& a : e->args) dump_expr(a.get(), ind + 1);
    dump_pad(ind);
    std::cout << ")\n";
}

static void dump_stmt(const Stmt* s, int ind) {
    if (!s) return;
    dump_pad(ind);
    std::cout << "(s" << (int)s->kind << " l" << s->line;
    if (!s->var_name.empty())  std::cout << " v=" << ast_escape(s->var_name);
    if (s->var_type != VarType::NONE)  std::cout << " vt=" << (int)s->var_type;
    if (s->elem_type != VarType::NONE) std::cout << " et=" << (int)s->elem_type;
    if (s->is_const)  std::cout << " const=1";
    if (s->is_static) std::cout << " static=1";
    if (!s->label.empty())     std::cout << " lbl=" << ast_escape(s->label);
    if (!s->func_name.empty()) std::cout << " fn=" << ast_escape(s->func_name);
    if (s->return_type != VarType::NONE) std::cout << " rt=" << (int)s->return_type;
    if (s->is_async_func) std::cout << " async=1";
    if (s->cond_at_top)   std::cout << " top=1";
    if (!s->is_while)     std::cout << " until=1";
    if (!s->print_newline) std::cout << " nonl=1";
    for (int sep : s->print_seps)        std::cout << " sep=" << sep;
    for (auto& p : s->params())            std::cout << " p=" << ast_escape(p.name)
                                                   << ":" << (int)p.type;
    for (auto& d : s->destruct_vars())     std::cout << " dv=" << ast_escape(d);
    for (auto& m : s->enum_members())      std::cout << " em=" << ast_escape(m.first)
                                                   << ":" << m.second;
    for (auto& m : s->type_members())      std::cout << " tm=" << ast_escape(m.name)
                                                   << ":" << (int)m.type;
    std::cout << "\n";

    dump_expr(s->expr.get(), ind + 1);
    dump_expr(s->loop_cond.get(), ind + 1);
    dump_expr(s->end_expr.get(), ind + 1);
    dump_expr(s->step_expr.get(), ind + 1);
    for (auto& e : s->print_exprs) dump_expr(e.get(), ind + 1);
    for (auto& e : s->index_chain) dump_expr(e.get(), ind + 1);
    for (auto& e : s->ctor_args())   dump_expr(e.get(), ind + 1);

    for (auto& br : s->branches) {
        dump_pad(ind + 1);
        std::cout << "(branch\n";
        dump_expr(br.condition.get(), ind + 2);
        for (auto& cl : br.case_labels) {
            dump_expr(cl.first.get(), ind + 2);
            dump_expr(cl.second.get(), ind + 2);
        }
        for (auto& b : br.body) dump_stmt(b.get(), ind + 2);
        dump_pad(ind + 1);
        std::cout << ")\n";
    }
    for (auto& b : s->body)         dump_stmt(b.get(), ind + 1);
    for (auto& b : s->catch_body())   dump_stmt(b.get(), ind + 1);
    for (auto& b : s->finally_body()) dump_stmt(b.get(), ind + 1);

    dump_pad(ind);
    std::cout << ")\n";
}

static std::string read_file(const std::string& path) {
    std::ifstream file(path);
    if (!file.is_open()) {
        throw std::runtime_error("Cannot open file: " + path);
    }
    std::stringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

void run_on_vm(VM& vm, const std::string& source, bool later_definition_wins = false);
static void setup_dynamic_code(VM& vm);
// The REPL's program buffer came from a restored workspace, which replays
// every input of a session: a FUNC defined again there replaces the earlier.
static bool g_buffer_from_workspace = false;

// Module file reader: tries modulename.jdb in base_dir, then cwd
// Directory of main source file. Non-static so other TUs (graphics.cpp)
// can extern-link it to resolve relative asset paths against the script
// dir instead of CWD.
std::string g_base_dir;

// The folder of a program file, where its IMPORTs are looked for first.
static std::string base_dir_of(const std::string& filename) {
    size_t sep = filename.find_last_of("/\\");
    return (sep != std::string::npos) ? filename.substr(0, sep) : ".";
}

static Parser::FileReader make_module_reader() {
    return [](const std::string& module_name) -> std::pair<std::string, std::string> {
        // Project-local first (script dir, then a `modules/` subdir of it, then
        // the working directory), installed locations last. No walk-up, so a
        // sibling project's module can never be picked up by accident.
        std::vector<std::string> candidates =
            jdb_modpath::candidates(module_name, g_base_dir);

        for (auto& cand : candidates) {
            std::ifstream f(cand);
            if (f.is_open()) {
                std::stringstream ss;
                ss << f.rdbuf();
                // Resolve to absolute path for debugger file matching
                char abs_buf[4096];
#ifdef _WIN32
                DWORD len = GetFullPathNameA(cand.c_str(), sizeof(abs_buf), abs_buf, nullptr);
                std::string resolved = (len > 0 && len < sizeof(abs_buf)) ? std::string(abs_buf) : cand;
#else
                std::string resolved = realpath(cand.c_str(), abs_buf) ? std::string(abs_buf) : cand;
#endif
                return {ss.str(), resolved};
            }
        }
        return {"", ""}; // not found
    };
}

void setup_parser_modules(Parser& parser, const std::string& source_file = "") {
    parser.file_reader = make_module_reader();
    parser.current_source_file = source_file;
}
static void set_os_args(VM& vm, int argc, char* argv[]);
static int g_argc = 0;
static char** g_argv = nullptr;

// Help system (forward declaration for use in setup_dynamic_code)
static std::unordered_map<std::string, std::string> g_help_topics;
static void load_help_file();

// The help file is read once, by the first HELP call on any thread: an
// ASYNC FUNC and the program may ask at the same time.
static void ensure_help_loaded() {
    static std::once_flag once;
    std::call_once(once, load_help_file);
}

// A fresh VM for a program the command line names: dynamic code and the
// program's OS.ARGS.
static void setup_program_vm(VM& vm) {
    setup_dynamic_code(vm);
    set_os_args(vm, g_argc, g_argv);
}

// Runs the program loaded on vm to its end and returns the exit code that
// END asked for (0 without END n).
static int run_loaded_program(VM& vm) {
#ifdef GFX
    // An error that ends the program stops the audio thread and the window
    // too, before the process tears down what that thread still reads.
    try {
#endif
    vm.run();
#ifdef GFX
    // CLAUDE_LIVE pause loop: a `STOP` statement returns from vm.run()
    // without exiting the program. In MCP mode an external host calls
    // jdb_resume; in standalone CLI mode there is no host, so we
    // pump SDL events to keep the game window alive and wait for the
    // user to press Space / Enter / F7 to resume (or Esc / close to
    // quit). vm.resume() may STOP again - loop until it terminates
    // naturally (HALT) or the user quits.
    while (vm.is_paused() && gfx_is_active()) {
        if (!gfx_console_pause_wait()) break;
        vm.resume();
    }
    } catch (...) {
        sound_shutdown();
        gfx_shutdown();
        throw;
    }
    sound_shutdown();
    gfx_shutdown();
#endif
    return vm.exit_code;
}

// Run source with a fresh VM (for file execution)
static int run_source(const std::string& source, bool show_timing) {
    auto t0 = std::chrono::high_resolution_clock::now();

    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    auto t1 = std::chrono::high_resolution_clock::now();

    Parser parser(std::move(tokens));
    setup_parser_modules(parser);
    auto ast = parser.parse();
    auto t2 = std::chrono::high_resolution_clock::now();

    Compiler compiler;
    compiler.compile(ast);
    auto t3 = std::chrono::high_resolution_clock::now();

    VM vm;
    setup_program_vm(vm);
    // The script's own TYPEs must outlive its main chunk: an EXECUTE inside it
    // compiles separately and would not otherwise know them.
    for (const auto& t : compiler.types()) vm.known_types.insert(t);
    vm.dim_globals.insert(compiler.declared_globals().begin(), compiler.declared_globals().end());
    vm.load(compiler.main_chunk(), compiler.functions());
    const int exit_code = run_loaded_program(vm);
    auto t4 = std::chrono::high_resolution_clock::now();

    if (show_timing) {
        auto lex_ms  = std::chrono::duration<double, std::milli>(t1 - t0).count();
        auto parse_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
        auto comp_ms = std::chrono::duration<double, std::milli>(t3 - t2).count();
        auto exec_ms = std::chrono::duration<double, std::milli>(t4 - t3).count();
        auto total_ms = std::chrono::duration<double, std::milli>(t4 - t0).count();
        std::cerr << "\n--- Timing ---\n";
        std::cerr << "Lexer:    " << lex_ms  << " ms\n";
        std::cerr << "Parser:   " << parse_ms << " ms\n";
        std::cerr << "Compiler: " << comp_ms << " ms\n";
        std::cerr << "VM:       " << exec_ms << " ms\n";
        std::cerr << "Total:    " << total_ms << " ms\n";
    }
    return exit_code;
}

// An already-compiled program: read the chunk. No lexer, no parser, no
// compiler. The chunk has to outlive the run, so it is held here rather
// than by the caller.
static bool read_pcode_file(const std::string& path, Chunk*& chunk,
                            std::vector<FuncProto>*& funcs, std::string& err) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) { err = "Cannot open file: " + path; return false; }
    static std::vector<std::unique_ptr<Chunk>> kept;
    static std::vector<std::unique_ptr<std::vector<FuncProto>>> kept_funcs;
    kept.push_back(std::make_unique<Chunk>());
    kept_funcs.push_back(std::make_unique<std::vector<FuncProto>>());
    if (!pcode_read(in, *kept.back(), *kept_funcs.back(), err)) return false;
    chunk = kept.back().get();
    funcs = kept_funcs.back().get();
    return true;
}

// Runs a p-code file on an existing VM (keeps state).
bool run_pcode_file(VM& vm, const std::string& path, std::string& err) {
    Chunk* chunk = nullptr;
    std::vector<FuncProto>* funcs = nullptr;
    if (!read_pcode_file(path, chunk, funcs, err)) return false;
    vm.run_code(*chunk, *funcs);
    return true;
}

// Runs a p-code file the command line names on a fresh VM, the way
// run_source runs a source file: same OS.ARGS, same exit code. The VM
// registers its builtins before the file is read: the file's builtin list
// is resolved against them, and only then is the code verified.
static int run_pcode_program(const std::string& path) {
    VM vm;
    setup_program_vm(vm);
    Chunk* chunk = nullptr;
    std::vector<FuncProto>* funcs = nullptr;
    std::string err;
    if (!read_pcode_file(path, chunk, funcs, err)) {
        std::cerr << "Error: " << err << std::endl;
        return 1;
    }
    vm.load(*chunk, *funcs);
    return run_loaded_program(vm);
}

// Run source on an existing VM (keeps state)
void run_on_vm(VM& vm, const std::string& source, bool later_definition_wins) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    setup_parser_modules(parser);  // enable IMPORT in REPL/EXECUTE/EVAL
    parser.predeclared_types = vm.known_types;
    parser.later_definition_wins = later_definition_wins;
    auto ast = parser.parse();
    Compiler compiler;
    compiler.seed_types(vm.known_types);
    compiler.seed_globals(vm.get_global_names());
    compiler.seed_declared_globals(vm.dim_globals);
    compiler.compile(ast);
    // Publish back, so the next REPL line or EXECUTE still knows this chunk's
    // TYPEs and DIMs. Each chunk compiles on its own; the VM outlives them.
    for (const auto& t : compiler.types()) vm.known_types.insert(t);
    vm.dim_globals.insert(compiler.declared_globals().begin(), compiler.declared_globals().end());
    vm.run_code(compiler.main_chunk(), compiler.functions());
}

// Recompile source against an existing VM WITHOUT running anything -
// just merges the new function definitions into vm.owned_funcs. Same-name
// FUNC/SUB overwrites are how live-coding picks up edits: the next CALL
// dispatches through func_map to the new body. The main chunk is
// dropped on the floor (the running script holds the OLD main chunk
// in its stopped frames; recompiling its top-level statements would not
// retroactively change the running loop). For live-coding workflows,
// keep iterables in SUBs/FUNCs.
//
// Returns "added=N updated=M" on success, throws on parse/compile error.
std::string recompile_on_vm(VM& vm, const std::string& source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    parser.predeclared_types = vm.known_types;
    setup_parser_modules(parser);
    auto ast = parser.parse();
    Compiler compiler;
    compiler.seed_types(vm.known_types);
    compiler.seed_globals(vm.get_global_names());
    compiler.seed_declared_globals(vm.dim_globals);
    compiler.compile(ast);
    for (const auto& t : compiler.types()) vm.known_types.insert(t);
    auto& fns = compiler.functions();
    auto [added, updated] = vm.merge_funcs(fns);
    return "added=" + std::to_string(added) + " updated=" + std::to_string(updated);
}

static void setup_dynamic_code(VM& vm) {
    vm.setup_builtins = setup_dynamic_code;

    // EXECUTE: compile and run a string of code
    vm.on_execute = [](VM& v, const std::string& code) {
        run_on_vm(v, code + "\n");
    };

    // JDB.CHECK$ - Lex + Parse only. No compile, no run, no VM mutation.
    // Returns "" on success or the error message on failure.
    vm.on_check = [](VM& v, const std::string& code) -> std::string {
        try {
            std::string code_nl = code + "\n";
            Lexer lexer(code_nl);
            auto tokens = lexer.tokenize();
            Parser parser(std::move(tokens));
            setup_parser_modules(parser);
            parser.predeclared_types = v.known_types;
            auto ast = parser.parse();
            std::string out;
            for (auto& u : all_alias_uses(lexer, parser, ast))
                out += "\n" + alias_warning(u, "");
            return out.empty() ? "" : "ok" + out;
        } catch (const std::exception& e) {
            return e.what();
        }
    };

    // VARS - list global variables. Available in both console and script
    // modes (the MCP server in mcp/server.jdb relies on it). Filters out
    // names starting with __ which are language internals.
    vm.register_native("VARS", [&vm](const std::vector<Value>& args) -> Value {
        (void)args;
        auto& names = vm.get_global_names();
        auto& globals = vm.get_globals();
        if (names.empty()) { vm.emit("No variables defined.\n"); }
        else {
            for (auto& [name, slot] : names)
                if (slot < globals.size() && name.substr(0,2) != "__")
                    vm.emit("  " + name + " = " + globals[slot].to_string() + "\n");
        }
        return Value::make_none();
    });

    // FUNCS - list user-defined FUNC / SUB / ASYNC FUNC, one per line, with
    // the parameter signature. Companion to VARS - the MCP server's
    // jdb_funcs tool captures this output and filters out boot-time
    // helpers, leaving just what the user has defined in this session.
    vm.register_native("FUNCS", [&vm](const std::vector<Value>& args) -> Value {
        (void)args;
        const auto& funcs = vm.get_funcs();
        if (funcs.empty()) { vm.emit("No functions defined.\n"); return Value::make_none(); }
        for (const auto& f : funcs) {
            if (f.name.empty()) continue;  // a replaced version a frame still runs
            if (f.name.size() >= 2 && f.name[0] == '_' && f.name[1] == '_') continue;
            std::string kind = f.is_sub ? "SUB" : (f.is_async ? "ASYNC FUNC" : "FUNC");
            std::string sig = "(";
            for (size_t i = 0; i < f.param_names.size(); i++) {
                if (i > 0) sig += ", ";
                sig += f.param_names[i];
            }
            sig += ")";
            vm.emit("  " + f.name + sig + "  " + kind + "\n");
        }
        return Value::make_none();
    });

    // EVAL: compile "PRINT expr" but intercept the PRINT to capture the value
    // Simpler: compile the expression, wrap in a tiny program that stores result
    vm.on_eval = [](VM& v, const std::string& expr) -> Value {
        std::string code = "LET __EVAL_RESULT__ = " + expr + "\n";
        Lexer lexer(code);
        auto tokens = lexer.tokenize();
        Parser parser(std::move(tokens));
        setup_parser_modules(parser);
        parser.predeclared_types = v.known_types;
        auto ast = parser.parse();
        Compiler compiler;
        compiler.seed_globals(v.get_global_names());
        compiler.compile(ast);
        v.run_code(compiler.main_chunk(), compiler.functions());
        // Read the result from the global
        auto& names = v.get_global_names();
        auto& globals = v.get_globals();
        auto it = names.find("__EVAL_RESULT__");
        if (it != names.end() && it->second < globals.size())
            return globals[it->second];
        return Value::make_none();
    };
    // A builtin registered between ++ and -- of thread_bound_depth belongs to
    // the program's thread (a window, the console screen, a device, a COM
    // apartment, the Python interpreter); an ASYNC FUNC refuses it.
#ifdef COM
    ++vm.thread_bound_depth;
    register_com_builtins(vm);
    --vm.thread_bound_depth;
#endif
#ifdef HTTP
    register_http_builtins(vm);
#elif defined(__EMSCRIPTEN__)
    register_wasm_net(vm);
#endif
#ifdef NET
    register_net_builtins(vm);
#endif
#ifdef USE_SERIAL
    register_serial_builtins(vm);
#endif
    ++vm.thread_bound_depth;
#ifdef GFX
    register_graphics_builtins(vm);
#endif
#ifdef OPENGL
    register_opengl_builtins(vm);
    register_scene_builtins(vm);
    register_tape_builtins(vm);
#ifdef JOLT
    register_physics_builtins(vm);
#endif
#endif
#ifdef IMGUI
    register_gui_builtins(vm);
#endif
#ifdef TUI
    register_tui_natives(vm);
#endif
#ifdef FORMS
    register_forms_builtins(vm);
#endif
    register_sound_builtins(vm);
    register_audiofx_builtins(vm);
    register_midi_builtins(vm);
    register_audioio_builtins(vm);
    --vm.thread_bound_depth;
    register_ffi_builtins(vm);
    register_ai_builtins(vm);
    register_numerics_builtins(vm);
#ifdef SQLITE
    register_sql_builtins(vm);
#endif
#ifdef JDB_USE_UIA
    register_uia_builtins(vm);
#endif
    ++vm.thread_bound_depth;
    register_python_builtins(vm);
    --vm.thread_bound_depth;
    register_llm_builtins(vm);

    // HELP (available in both file and console mode)
    vm.register_native("HELP", [&vm](const std::vector<Value>& args) -> Value {
        ensure_help_loaded();
        if (args.empty() || args[0].type == ValueType::NONE ||
            (args[0].type == ValueType::STRING && args[0].as_string()->data.empty())) {
            std::vector<std::string> sorted;
            for (auto& [k, v] : g_help_topics) sorted.push_back(k);
            std::sort(sorted.begin(), sorted.end());
            int col = 0;
            for (auto& t : sorted) {
                char buf[20]; snprintf(buf, sizeof(buf), "%-18s", t.c_str());
                vm.emit(buf);
                if (++col % 4 == 0) vm.emit("\n");
            }
            if (col % 4 != 0) vm.emit("\n");
            vm.emit(std::to_string(sorted.size()) + " topics. Type HELP \"topic\" for details.\n");
        } else {
            std::string topic = args[0].as_string()->data;
            std::transform(topic.begin(), topic.end(), topic.begin(), ::toupper);
            auto it = g_help_topics.find(topic);
            if (it != g_help_topics.end()) {
                vm.emit("[" + topic + "]\n");
                vm.emit(it->second);
            } else {
                vm.emit("No help for: " + topic + "\n");
            }
        }
        return Value::make_none();
    });
    vm.register_native("HELP$", [](const std::vector<Value>& args) -> Value {
        (void)args;
        ensure_help_loaded();
        Value r = Value::make_array();
        for (auto& [k, v] : g_help_topics)
            r.as_array()->elements.push_back(Value::make_string(k));
        return r;
    });
}

static void register_os_args(VM& vm, const std::vector<std::string>& words) {
    Value args_arr = Value::make_array();
    for (const auto& w : words)
        args_arr.as_array()->elements.push_back(Value::make_string(w));
    vm.register_native("OS.ARGS", [args_arr](const std::vector<Value>& a) -> Value {
        (void)a; return args_arr;
    });
}

static void set_os_args(VM& vm, int argc, char* argv[]) {
    // OS.ARGS exposes everything after the exe name. The exe path itself
    // is dropped - scripts only care about flags + filename + their own
    // args. This matches old jdBasic and lets cowsay.jdb's `Args[0] =
    // "--verbose"` check work as expected.
    std::vector<std::string> words;
    for (int i = 1; i < argc; i++) words.push_back(argv[i]);
    register_os_args(vm, words);
    // An ASYNC FUNC sees the same OS.ARGS, in an array of its own.
    auto base = vm.setup_builtins;
    vm.setup_builtins = [base, words](VM& task_vm) {
        if (base) base(task_vm);
        register_os_args(task_vm, words);
    };
}

// ── Workspace save/load ──────────────────────────────────────
//
// Format: JSON `.jsws` files matching the legacy jdBasic shape:
//   { "source_code": ["line", ...], "variables": { "NAME": value, ... } }
//
// 2-D / N-D arrays are wrapped as `{ "__type__": "array", "shape": [...], "data": [...] }`
// so SHAPE survives a save/load round-trip. Scalars, strings, booleans, maps and
// UDT instances serialize as their natural JSON counterparts.
//
// Old plain-text `.jdws` files are still readable as a fallback - back-compat
// for workspaces saved before the JSON refactor on 2026-05-07.

// Default predicate: skip dunder, dotted, well-known built-in constants and
// empty/NONE values. Callers (e.g. the MCP server) can pass a tighter filter
// via the optional `extra_filter` callback to also drop boot-set vars.
static bool ws_default_user_filter(const std::string& name) {
    if (name.size() >= 2 && name[0] == '_' && name[1] == '_') return false;
    if (name.find('.') != std::string::npos) return false;
    static const std::unordered_set<std::string> builtins = {
        "MATH.PI", "MATH.E", "PWD", "TRUE", "FALSE", "NULL", "NONE",
        "VBCRLF", "VBNEWLINE", "VBTAB"
    };
    if (builtins.count(name)) return false;
    return true;
}

// In this jdBasic build, ARRAYs are nested (a 2-D array is an array of arrays)
// rather than flat-with-shape, so JSON.STRINGIFY$ already round-trips them
// faithfully - no `__type__`/`shape`/`data` wrapping is needed. The legacy
// jdBasic on disk had wrapping; the loader below tolerates both shapes.

// Reverse-direction helper: if v is a legacy `{__type__:"array", data:[...]}`
// envelope from an old `.jsws`, unwrap it back to a plain ARRAY. Pass-through
// otherwise. (Old shape info is dropped since current ArrayObj has no shape.)
static Value ws_unwrap_from_load(const Value& v) {
    if (v.type != ValueType::OBJECT || !v.as_object()) return v;
    Value* type_field = v.as_object()->get("__type__");
    if (!type_field || type_field->type != ValueType::STRING ||
        type_field->as_string()->data != "array") return v;

    Value* data_field = v.as_object()->get("data");
    if (!data_field || data_field->type != ValueType::ARRAY) return v;

    Value arr = Value::make_array();
    for (auto& el : data_field->as_array()->elements) {
        arr.as_array()->elements.push_back(ws_unwrap_from_load(el));
    }
    return arr;
}

// Non-static so the MCP-stdio server can expose them as `jdb_savews` /
// `jdb_loadws` tools - same persistence the REPL has, callable over MCP.
// `extra_filter` defaults to nullptr; the MCP wrapper passes a stricter
// boot-set filter so VM-internal globals stay out of the file.
void save_workspace(VM& vm, const std::string& program_buffer, const std::string& name,
                    std::function<bool(const std::string&)> extra_filter = nullptr) {
    std::string filename = name + ".jsws";

    // Build the workspace as a jdBasic Object so we can hand it to JSON.STRINGIFY$.
    Value ws = Value::make_object();

    // 1. source_code: program buffer split into lines
    Value src_arr = Value::make_array();
    {
        std::stringstream ss(program_buffer);
        std::string line;
        while (std::getline(ss, line)) {
            // Strip trailing CR if the buffer happens to be CRLF.
            if (!line.empty() && line.back() == '\r') line.pop_back();
            src_arr.as_array()->elements.push_back(Value::make_string(line));
        }
    }
    ws.as_object()->set("source_code", std::move(src_arr));

    // 2. variables: filtered map of user-set globals, with arrays wrapped.
    Value vars_obj = Value::make_object();
    auto& names = vm.get_global_names();
    auto& globals = vm.get_globals();
    for (auto& [vname, slot] : names) {
        if (slot >= globals.size()) continue;
        if (!ws_default_user_filter(vname)) continue;
        if (extra_filter && !extra_filter(vname)) continue;
        auto& val = globals[slot];
        // Skip empty strings and NONE - they're either stale resets or untouched defaults.
        if (val.type == ValueType::STRING && val.as_string() && val.as_string()->data.empty()) continue;
        if (val.type == ValueType::NONE) continue;
        vars_obj.as_object()->set(vname, val);
    }
    ws.as_object()->set("variables", std::move(vars_obj));

    // 3. Stringify and write.
    Value out_str = vm.call_function("JSON.STRINGIFY$", { ws });
    if (out_str.type != ValueType::STRING) {
        std::cerr << "Error: failed to stringify workspace" << std::endl;
        return;
    }

    std::ofstream out(filename);
    if (!out.is_open()) {
        std::cerr << "Error: Cannot write to " << filename << std::endl;
        return;
    }
    out << out_str.as_string()->data;
    out.close();

    vm.emit("Workspace saved: " + filename + "\n");
}

// Old-format loader, preserved so workspaces saved before the JSON refactor
// (2026-05-07) keep loading. Returns true on success, false if the file is
// missing or unparseable.
static bool load_workspace_legacy(VM& vm, std::string& program_buffer,
                                   const std::string& filename) {
    std::ifstream in(filename);
    if (!in.is_open()) return false;

    vm.reset();
    program_buffer.clear();

    std::string line;
    enum Section { NONE, VARS, PROGRAM } section = NONE;

    while (std::getline(in, line)) {
        if (line == "[VARIABLES]") { section = VARS; continue; }
        if (line == "[PROGRAM]") { section = PROGRAM; continue; }
        if (section == VARS && !line.empty()) {
            size_t t1 = line.find('\t');
            size_t t2 = line.find('\t', t1 + 1);
            if (t1 != std::string::npos && t2 != std::string::npos) {
                std::string vname = line.substr(0, t1);
                int type_id = std::stoi(line.substr(t1 + 1, t2 - t1 - 1));
                std::string val_str = line.substr(t2 + 1);
                ValueType vt = static_cast<ValueType>(type_id);
                Value val;
                switch (vt) {
                    case ValueType::BOOLEAN:
                        val = Value::make_bool(val_str == "TRUE");
                        break;
                    case ValueType::BYTE:
                    case ValueType::INT16:
                    case ValueType::INT32:
                    case ValueType::INT64:
                        try { val = Value::make_i64(std::stoll(val_str)); } catch (...) { val = Value::make_i64(0); }
                        break;
                    case ValueType::FLOAT16:
                    case ValueType::FLOAT32:
                    case ValueType::FLOAT64:
                        try { val = Value::make_f64(std::stod(val_str)); } catch (...) { val = Value::make_f64(0); }
                        break;
                    case ValueType::STRING:
                        val = Value::make_string(val_str);
                        break;
                    default:
                        val = Value::make_string(val_str);
                        break;
                }
                vm.set_global(vname, std::move(val));
            }
        } else if (section == PROGRAM) {
            program_buffer += line + "\n";
        }
    }
    in.close();
    return true;
}

void load_workspace(VM& vm, std::string& program_buffer, const std::string& name) {
    std::string filename = name + ".jsws";
    std::ifstream in(filename);
    if (!in.is_open()) {
        // Fall back to the legacy plain-text format.
        std::string legacy = name + ".jdws";
        if (load_workspace_legacy(vm, program_buffer, legacy)) {
            // Re-compile + emit reused at the bottom of this function - but the
            // legacy loader has already reset and populated state, so we just
            // continue into the recompile path below.
            filename = legacy;
        } else {
            std::cerr << "Error: Cannot open " << filename << " or " << legacy << std::endl;
            return;
        }
    } else {
        // New JSON format.
        std::stringstream buf;
        buf << in.rdbuf();
        in.close();
        std::string json_str = buf.str();

        Value parsed;
        try {
            parsed = vm.call_function("JSON.PARSE$", { Value::make_string(json_str) });
        } catch (const std::exception& e) {
            std::cerr << "Error: invalid workspace JSON in " << filename << ": " << e.what() << std::endl;
            return;
        }
        if (parsed.type != ValueType::OBJECT || !parsed.as_object()) {
            std::cerr << "Error: invalid workspace JSON in " << filename << std::endl;
            return;
        }

        vm.reset();
        program_buffer.clear();

        // 1. source_code
        Value* src = parsed.as_object()->get("source_code");
        if (src && src->type == ValueType::ARRAY) {
            for (auto& line_v : src->as_array()->elements) {
                program_buffer += line_v.to_string() + "\n";
            }
        }

        // 2. variables (unwrap arrays back to ARRAY values)
        Value* vars = parsed.as_object()->get("variables");
        if (vars && vars->type == ValueType::OBJECT) {
            for (auto& pair : vars->as_object()->fields) {
                Value unwrapped = ws_unwrap_from_load(pair.second);
                vm.set_global(pair.first, std::move(unwrapped));
            }
        }
    }

    // Re-compile and register functions from program buffer (shared between
    // both load paths).
    if (!program_buffer.empty()) {
        try {
            Lexer lexer(program_buffer);
            auto tokens = lexer.tokenize();
            Parser parser(std::move(tokens));
            setup_parser_modules(parser);
            parser.later_definition_wins = true;
            g_buffer_from_workspace = true;
            auto ast = parser.parse();
            Compiler compiler;
            compiler.compile(ast);
            auto& funcs = compiler.functions();
            Chunk empty;
            empty.emit(OpCode::HALT, 0);
            vm.run_code(empty, funcs);
        } catch (...) {
            // Ignore errors in function restoration.
        }
    }

    vm.emit("Workspace loaded: " + filename + "\n");
}

// ── Console executor ─────────────────────────────────────────

// Helper: strip quotes from argument
static std::string strip_quotes(const std::string& s) {
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
        return s.substr(1, s.size() - 2);
    return s;
}

// Helper: extract arg after command keyword
static std::string cmd_arg(const std::string& cmd) {
    size_t p = cmd.find_first_of(" \t");
    if (p == std::string::npos) return "";
    size_t s = cmd.find_first_not_of(" \t", p);
    if (s == std::string::npos) return "";
    return strip_quotes(cmd.substr(s));
}

// ── Help system ──────────────────────────────────────────────

// Directory of the running executable, so help.txt (shipped next to the exe)
// is found regardless of the current working directory.
static std::string jdb_exe_dir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, buf, (int)n, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return "";
    std::string path((size_t)len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, buf, (int)n, &path[0], len, nullptr, nullptr);
    auto pos = path.find_last_of("\\/");
    return (pos == std::string::npos) ? "" : path.substr(0, pos);
#elif defined(__APPLE__)
    char buf[4096]; uint32_t sz = sizeof(buf);
    if (_NSGetExecutablePath(buf, &sz) != 0) return "";
    std::string path(buf);
    auto pos = path.find_last_of('/');
    return (pos == std::string::npos) ? "" : path.substr(0, pos);
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf));
    if (n <= 0) return "";
    std::string path(buf, (size_t)n);
    auto pos = path.find_last_of('/');
    return (pos == std::string::npos) ? "" : path.substr(0, pos);
#endif
}

static void load_help_file() {
    // Look next to the executable first (help.txt ships there), then the cwd,
    // then a dev fallback.
    std::vector<std::string> paths;
    std::string ed = jdb_exe_dir();
    if (!ed.empty()) paths.push_back(ed + "/help.txt");
    paths.push_back("help.txt");
    paths.push_back("D:\\usr\\dev\\cc\\help.txt");
    for (auto& p : paths) {
        std::ifstream f(p);
        if (!f) continue;
        std::string line, topic, body;
        while (std::getline(f, line)) {
            if (line.size() >= 3 && line[0] == '[' && line.back() == ']') {
                if (!topic.empty()) g_help_topics[topic] = body;
                topic = line.substr(1, line.size() - 2);
                body.clear();
            } else {
                body += line + "\n";
            }
        }
        if (!topic.empty()) g_help_topics[topic] = body;
        break;
    }
}

// ── Register console commands as native functions ────────────

static std::string* g_program_buffer_ptr = nullptr;
// Last filename a console LOAD/RUN <file> brought in. The editor (EDIT
// without an explicit filename) defaults to this so Ctrl+S writes back
// to the same file instead of prompting again.
static std::string g_loaded_filename;

// ansi_color: legacy console gets coloured LIST output via VT escapes;
// FTXUI's outbox renders Elements directly and would print raw escape
// bytes, so the FTXUI caller passes false.
static void register_console_builtins(VM& vm, bool ansi_color) {
    auto& pbuf = g_program_buffer_ptr;

    // LOAD
    vm.register_native("LOAD", 1, 1, [&pbuf, &vm](const std::vector<Value>& args) -> Value {
        if (args[0].type != ValueType::STRING)
            throw std::runtime_error("LOAD: filename must be a string");
        std::string filename = args[0].as_string()->data;
        if (filename.empty())
            throw std::runtime_error("LOAD: filename is empty");
        if (filename.find('.') == std::string::npos) filename += ".jdb";
        std::ifstream f(filename);
        if (!f) throw std::runtime_error("Cannot open: " + filename);
        std::ostringstream ss; ss << f.rdbuf();
        if (pbuf) *pbuf = ss.str();
        g_loaded_filename = filename;
        g_base_dir = base_dir_of(filename);
        int lines = (int)std::count(pbuf->begin(), pbuf->end(), '\n') + 1;
        vm.emit("Loaded: " + filename + " (" + std::to_string(lines) + " lines)\n");
        return Value::make_none();
    });

    // SAVE
    vm.register_native("SAVE", 1, 1, [&pbuf, &vm](const std::vector<Value>& args) -> Value {
        if (args[0].type != ValueType::STRING)
            throw std::runtime_error("SAVE: filename must be a string");
        std::string filename = args[0].as_string()->data;
        if (filename.empty())
            throw std::runtime_error("SAVE: filename is empty");
        if (filename.find('.') == std::string::npos) filename += ".jdb";
        if (!pbuf || pbuf->empty()) throw std::runtime_error("No program to save");
        std::ofstream out(filename);
        if (!out) throw std::runtime_error("Cannot write: " + filename);
        out << *pbuf;
        vm.emit("Saved: " + filename + "\n");
        return Value::make_none();
    });

    // LIST - syntax-highlighted listing.  ANSI escapes are emitted only
    // when the output goes straight to the terminal (legacy console with
    // VT mode on).  When vm.on_output is bound - FTXUI outbox, MCP
    // response, OUTPUT.CAPTURE_BEGIN - we fall back to plain text so
    // those consumers don't see raw escape bytes.
    vm.register_native("LIST", [&pbuf, &vm, ansi_color](const std::vector<Value>& args) -> Value {
        (void)args;
        if (!pbuf || pbuf->empty()) { vm.emit("No program loaded.\n"); return Value::make_none(); }

        const bool color = ansi_color;
        auto& kw = keywords();
        auto& nv = native_names();
        auto upcase = [](std::string s) {
            std::transform(s.begin(), s.end(), s.begin(), ::toupper);
            return s;
        };
        auto wrap = [&](const std::string& s, const char* code) -> std::string {
            if (!color) return s;
            return std::string("\x1b[") + code + "m" + s + "\x1b[0m";
        };

        std::istringstream ss(*pbuf);
        std::string line;
        int ln = 1;
        while (std::getline(ss, line)) {
            char gutter[16];
            std::snprintf(gutter, sizeof(gutter), "%4d", ln);
            // U+2502 (│) in UTF-8 = E2 94 82.  main.cpp sets CP_UTF8 on
            // the Windows console, so this renders cleanly there too.
            std::string out = wrap(std::string(gutter) + " " + (color ? "\xe2\x94\x82" : "|") + " ", "90");

            size_t i = 0;
            while (i < line.size()) {
                unsigned char c = (unsigned char)line[i];
                if (c == '"') {
                    size_t st = i++;
                    while (i < line.size() && line[i] != '"') ++i;
                    if (i < line.size()) ++i;
                    out += wrap(line.substr(st, i - st), "33");
                } else if (c == '\'') {
                    out += wrap(line.substr(i), "32");
                    break;
                } else if (std::isdigit(c)) {
                    size_t st = i;
                    while (i < line.size() && (std::isdigit((unsigned char)line[i]) || line[i] == '.')) ++i;
                    out += wrap(line.substr(st, i - st), "93");
                } else if (std::isalpha(c) || c == '_') {
                    size_t st = i;
                    while (i < line.size() && (std::isalnum((unsigned char)line[i]) || line[i] == '_' || line[i] == '$')) ++i;
                    std::string word = line.substr(st, i - st);
                    std::string up = upcase(word);
                    if (kw.find(up) != kw.end())      out += wrap(word, "95");
                    else if (nv.find(up) != nv.end()) out += wrap(word, "96");
                    else                              out += wrap(word, "96");
                } else {
                    out += line[i];
                    ++i;
                }
            }
            out += "\n";
            vm.emit(out);
            ++ln;
        }
        return Value::make_none();
    });

    // HELP is registered in setup_dynamic_code (available in both modes)
    // VARS is registered in setup_dynamic_code (so MCP server can use it)
    // HELP$ is registered in setup_dynamic_code
}

// ── Console executor (simplified) ────────────────────────────

// Exported (non-static) so the FTXUI REPL can dispatch the same way the
// legacy Console does - gives the new path LOAD / SAVE / RUN / NEW
// commands for free without re-implementing the table.
// Set by LINT when the program does not parse or compile; --lint exits 1 then.
static bool g_lint_failed = false;

void console_execute(const std::string& cmd, VM& vm, std::string& program_buffer) {
    g_program_buffer_ptr = &program_buffer;

    // REPL shorthand: a line that starts with ? is a PRINT. Program code
    // never passes through here, so ? stays unknown in source files.
    size_t lead = cmd.find_first_not_of(" \t");
    if (lead != std::string::npos && cmd[lead] == '?') {
        console_execute("PRINT " + cmd.substr(lead + 1), vm, program_buffer);
        return;
    }
    std::string upper = cmd;
    std::transform(upper.begin(), upper.end(), upper.begin(), ::toupper);

    size_t fs = upper.find_first_not_of(" \t");
    std::string cmd_upper = (fs != std::string::npos) ? upper.substr(fs) : "";

    // ── File commands (need raw string args, not expression parsing) ──
    // Bare `load` / `save` with no argument: print usage instead of letting
    // it fall through to expression parsing (where it would invoke LOAD()
    // with no args and rely on arity-check throwing).
    if (cmd_upper == "LOAD") {
        vm.emit("Usage: LOAD <filename>\n");
        return;
    }
    if (cmd_upper == "SAVE") {
        vm.emit("Usage: SAVE <filename>\n");
        return;
    }
    if (cmd_upper.substr(0, 5) == "LOAD " && cmd_upper != "LOAD") {
        std::string filename = cmd_arg(cmd);
        if (filename.find('.') == std::string::npos) filename += ".jdb";
        try {
            std::ifstream f(filename);
            if (!f) throw std::runtime_error("Cannot open: " + filename);
            std::ostringstream ss; ss << f.rdbuf();
            program_buffer = ss.str();
            g_buffer_from_workspace = false;
            g_loaded_filename = filename;
            g_base_dir = base_dir_of(filename);
            int lines = (int)std::count(program_buffer.begin(), program_buffer.end(), '\n') + 1;
            vm.emit("Loaded: " + filename + " (" + std::to_string(lines) + " lines)\n");
        } catch (const std::exception& e) { print_error(ErrCode::FILE_NOT_FOUND, e.what()); }
        return;
    }
    if (cmd_upper.substr(0, 5) == "SAVE " && cmd_upper != "SAVE") {
        std::string filename = cmd_arg(cmd);
        if (filename.find('.') == std::string::npos) filename += ".jdb";
        if (program_buffer.empty()) { vm.emit("No program to save.\n"); return; }
        std::ofstream out(filename);
        if (!out) { print_error(ErrCode::FILE_WRITE_ERROR, "Cannot write: " + filename); return; }
        out << program_buffer;
        vm.emit("Saved: " + filename + "\n");
        return;
    }

    // ── Filesystem commands (raw string args) ─────────────────
    if (cmd_upper.substr(0, 3) == "CD " && cmd_upper != "CD") {
        try { vm.call_function("CD", {Value::make_string(cmd_arg(cmd))}); }
        catch (const std::exception& e) { print_error(ErrCode::RUNTIME_ERROR, e.what()); }
        return;
    }
    if (cmd_upper.substr(0, 6) == "MKDIR ") {
        try { vm.call_function("MKDIR", {Value::make_string(cmd_arg(cmd))}); }
        catch (const std::exception& e) { print_error(ErrCode::RUNTIME_ERROR, e.what()); }
        return;
    }
    if (cmd_upper.substr(0, 5) == "KILL ") {
        try { vm.call_function("KILL", {Value::make_string(cmd_arg(cmd))}); }
        catch (const std::exception& e) { print_error(ErrCode::RUNTIME_ERROR, e.what()); }
        return;
    }
    if (cmd_upper.substr(0, 4) == "DIR " || cmd_upper == "DIR") {
        std::string pattern = (cmd_upper.size() > 4) ? cmd_arg(cmd) : "*";
        try { vm.call_function("DIR", {Value::make_string(pattern)}); }
        catch (const std::exception& e) { print_error(ErrCode::RUNTIME_ERROR, e.what()); }
        return;
    }

    // ── Workspace persistence ────────────────────────────────
    if (cmd_upper.substr(0, 7) == "SAVEWS ") {
        save_workspace(vm, program_buffer, cmd_arg(cmd)); return;
    }
    if (cmd_upper.substr(0, 7) == "LOADWS ") {
        load_workspace(vm, program_buffer, cmd_arg(cmd)); return;
    }

    // ── RUN ──────────────────────────────────────────────────
    if (cmd_upper.substr(0, 4) == "RUN " && cmd_upper != "RUN") {
        std::string filename = cmd_arg(cmd);
        if (filename.find('.') == std::string::npos) filename += ".jdb";
        // The file's IMPORTs are found beside it; the loaded program keeps its own folder.
        const std::string loaded_base_dir = g_base_dir;
        g_base_dir = base_dir_of(filename);
        try {
            if (pcode_is_file(filename)) {
                std::string err;
                if (!run_pcode_file(vm, filename, err))
                    std::cerr << "Error: " << err << std::endl;
            } else {
                run_on_vm(vm, read_file(filename));
            }
        }
        catch (const std::exception& e) { std::cerr << "Error: " << e.what() << std::endl; }
        g_base_dir = loaded_base_dir;
        // The script may have called END - clear the halt flag so the
        // REPL accepts further commands.
        vm.is_halted = false;
        return;
    }
    if (cmd_upper == "RUN") {
        if (!program_buffer.empty()) {
            try { run_on_vm(vm, program_buffer, g_buffer_from_workspace); }
            catch (const std::exception& e) { std::cerr << "Error: " << e.what() << std::endl; }
            // If the script hit a STOP, return immediately so the REPL
            // prompt comes back. Console::run pumps SDL events from the
            // main thread (see gfx_pump_events) so the window stays
            // alive while the user types RESUME.
            vm.is_halted = false;
        } else { vm.emit("No program loaded.\n"); }
        return;
    }

    // ── COMPILE (compile only, no run) ───────────────────────
    if (cmd_upper == "COMPILE") {
        if (program_buffer.empty()) { vm.emit("No program to compile.\n"); return; }
        try {
            Lexer lexer(program_buffer);
            auto tokens = lexer.tokenize();
            Parser parser(std::move(tokens));
            setup_parser_modules(parser);
            parser.later_definition_wins = g_buffer_from_workspace;
            auto ast = parser.parse();
            Compiler compiler;
            compiler.compile(ast);
            // Merge functions into VM without executing main code
            Chunk empty; empty.emit(OpCode::HALT, 0);
            auto& funcs = compiler.functions();
            vm.run_code(empty, funcs);
            vm.emit("Compiled OK. " + std::to_string(funcs.size()) + " function(s) registered.\n");
        } catch (const std::exception& e) { std::cerr << "Compile error: " << e.what() << std::endl; }
        return;
    }

    // LIST is now a native function

    // ── NEW (clear source + functions, keep globals) ─────────
    if (cmd_upper == "NEW") {
        program_buffer.clear();
        g_buffer_from_workspace = false;
        vm.emit("Program cleared.\n");
        return;
    }

    // ── CLEARWS (clear everything) ───────────────────────────
    // LIST_RECUR as console command
    if (cmd_upper == "LIST_RECUR") {
        try { run_on_vm(vm, "LIST_RECUR()\n"); } catch (...) {}
        return;
    }

    if (cmd_upper == "CLEARWS") {
        program_buffer.clear();
        g_buffer_from_workspace = false;
        vm.reset();
#ifdef GFX
        gfx_shutdown();
#endif
        vm.emit("Workspace cleared (source + variables + functions).\n");
        return;
    }

    // ── RESUME ───────────────────────────────────────────────
    // If a RUN-worker is currently parked in the gfx_console_pause_wait
    // loop (script hit STOP, GFX window kept alive), just signal it
    // and let it call vm.resume() itself - that worker owns the SDL
    // window on Windows and resuming from a different thread would
    // race the renderer. Fall back to direct vm.resume() for the
    // non-GFX or no-worker case.
    if (cmd_upper == "RESUME") {
#ifdef GFX
        if (vm.is_paused() && gfx_is_active()) {
            extern void gfx_signal_resume();
            gfx_signal_resume();
            return;
        }
#endif
        try {
            if (!vm.resume()) vm.emit("Nothing to resume.\n");
        } catch (const std::exception& e) {
            std::cerr << "\033[91mResume error:\033[0m " << e.what() << std::endl;
        }
        return;
    }

    // ── TRON / TROFF ─────────────────────────────────────────
    if (cmd_upper == "TRON") { vm.trace_enabled = true; vm.emit("Trace ON\n"); return; }
    if (cmd_upper == "TROFF") { vm.trace_enabled = false; vm.emit("Trace OFF\n"); return; }

    // ── PWD (bare command prints, PWD() in code returns silently) ─
    if (cmd_upper == "PWD") {
        try { run_on_vm(vm, "PRINT PWD()\n"); } catch (...) {}
        return;
    }

    // ── CD (bare command in console: change dir and print) ───
    if (cmd_upper.substr(0, 3) == "CD " || cmd_upper == "CD") {
        std::string arg;
        if (cmd.length() > 3) {
            arg = cmd.substr(3);
            // Trim
            while (!arg.empty() && (arg.front() == ' ' || arg.front() == '"')) arg.erase(0, 1);
            while (!arg.empty() && (arg.back() == ' ' || arg.back() == '"')) arg.pop_back();
        }
        try {
            if (arg.empty()) {
                run_on_vm(vm, "PRINT CD()\n");
            } else {
                // Escape backslashes for the BASIC string literal
                std::string esc;
                for (char c : arg) { if (c == '\\') esc += "\\\\"; else esc += c; }
                run_on_vm(vm, "PRINT CD(\"" + esc + "\")\n");
            }
        } catch (const std::exception& e) {
            std::cerr << "CD error: " << e.what() << std::endl;
        }
        return;
    }

    // CLS is now a native function

    // ── DUMP ─────────────────────────────────────────────────
    if (cmd_upper == "DUMP" || cmd_upper.substr(0, 5) == "DUMP ") {
        std::string arg = cmd_arg(cmd);
        std::string arg_upper = arg;
        std::transform(arg_upper.begin(), arg_upper.end(), arg_upper.begin(), ::toupper);

        if (arg_upper == "REACT") {
            auto& bindings = vm.reactive_bindings;
            if (bindings.empty()) { vm.emit("No reactive bindings.\n"); }
            else {
                vm.emit("--- Reactive Graph (" + std::to_string(bindings.size()) + " bindings) ---\n");
                for (auto& [name, b] : bindings) {
                    std::string line = "  " + name + " -> " + b.formula + "  [deps: ";
                    for (size_t i = 0; i < b.dependencies.size(); i++) {
                        if (i > 0) line += ", ";
                        line += b.dependencies[i];
                    }
                    line += "]\n";
                    vm.emit(line);
                }
            }
            return;
        }
        if (arg_upper == "GLOBAL" || arg_upper == "VARS") {
            auto& names = vm.get_global_names();
            auto& globals = vm.get_globals();
            vm.emit("--- Global Variables (" + std::to_string(names.size()) + ") ---\n");
            for (auto& [name, slot] : names) {
                if (slot < globals.size() && name.substr(0,2) != "__")
                    vm.emit("  " + name + " = " + globals[slot].to_string() + "\n");
            }
        } else if (arg_upper == "STACK") {
            vm.emit("--- Call Stack ---\n");
            vm.emit("  (not in active execution)\n");
        } else {
            // Dump bytecode hex
            if (program_buffer.empty()) { vm.emit("No program compiled.\n"); return; }
            try {
                Lexer lexer(program_buffer);
                auto tokens = lexer.tokenize();
                Parser parser(std::move(tokens));
                setup_parser_modules(parser);
                parser.later_definition_wins = g_buffer_from_workspace;
                auto ast = parser.parse();
                Compiler compiler;
                compiler.compile(ast);

                auto hex_dump = [&vm](const std::string& label, const std::vector<uint8_t>& code) {
                    vm.emit("Dumping p_code for '" + label + "' (" + std::to_string(code.size()) + " bytes):\n");
                    for (size_t i = 0; i < code.size(); i += 16) {
                        char buf[128];
                        int pos = snprintf(buf, sizeof(buf), "0x%04X : ", (unsigned)i);
                        for (size_t j = 0; j < 16; j++) {
                            if (i + j < code.size()) pos += snprintf(buf + pos, sizeof(buf) - pos, "%02X ", code[i + j]);
                            else pos += snprintf(buf + pos, sizeof(buf) - pos, "   ");
                        }
                        pos += snprintf(buf + pos, sizeof(buf) - pos, ": ");
                        for (size_t j = 0; j < 16 && i + j < code.size(); j++) {
                            uint8_t c = code[i + j];
                            buf[pos++] = (c >= 32 && c < 127) ? c : '.';
                        }
                        buf[pos++] = '\n'; buf[pos] = '\0';
                        vm.emit(buf);
                    }
                };

                hex_dump("main program", compiler.main_chunk().code);
                for (auto& f : compiler.functions()) {
                    vm.emit("\n");
                    hex_dump(f.name + " (" + std::to_string(f.arity) + " params)", f.chunk.code);
                }
            } catch (const std::exception& e) { std::cerr << "Error: " << e.what() << std::endl; }
        }
        return;
    }

    // ── PRETTY ───────────────────────────────────────────────
    if (cmd_upper.substr(0, 6) == "PRETTY") {
        if (program_buffer.empty()) { vm.emit("No program loaded.\n"); return; }
        bool preview = (cmd_upper.find("PREVIEW") != std::string::npos);
        bool vb_style = (cmd_upper.find("VB") != std::string::npos);

        // Re-case identifier runs that match a known keyword. Strings and
        // line comments (' ... or REM ...) are passed through verbatim.
        auto recase = [&](const std::string& src) -> std::string {
            const auto& kw = keywords();
            std::string out;
            out.reserve(src.size());
            size_t i = 0;
            while (i < src.size()) {
                char c = src[i];
                if (c == '"') {
                    out += c; i++;
                    while (i < src.size() && src[i] != '"') { out += src[i]; i++; }
                    if (i < src.size()) { out += src[i]; i++; }
                    continue;
                }
                if (c == '\'') {
                    while (i < src.size()) { out += src[i]; i++; }
                    continue;
                }
                if (std::isalpha((unsigned char)c) || c == '_') {
                    size_t start = i;
                    while (i < src.size() &&
                           (std::isalnum((unsigned char)src[i]) || src[i] == '_'))
                        i++;
                    std::string word = src.substr(start, i - start);
                    std::string upper = word;
                    std::transform(upper.begin(), upper.end(), upper.begin(), ::toupper);
                    // REM starts a comment - pass it through cased, then dump
                    // the rest of the line verbatim.
                    if (upper == "REM") {
                        out += vb_style ? std::string("Rem") : upper;
                        while (i < src.size()) { out += src[i]; i++; }
                        continue;
                    }
                    if (kw.count(upper)) {
                        if (vb_style) {
                            std::string vb = upper;
                            for (size_t k = 1; k < vb.size(); k++)
                                vb[k] = (char)std::tolower((unsigned char)vb[k]);
                            out += vb;
                        } else {
                            out += upper;
                        }
                    } else {
                        out += word;
                    }
                    continue;
                }
                out += c;
                i++;
            }
            return out;
        };

        std::istringstream ss(program_buffer);
        std::string line;
        std::string result;
        int indent = 0;
        std::string tab = "    ";

        // The lines of a TEXT block stay as they are; ENDTEXT keeps its indentation, which belongs to the text.
        bool in_text = false;
        const auto first_words = [](const std::string& l) {
            std::istringstream words(l.substr(0, l.find('\'')));
            std::string first, second, third;
            words >> first >> second >> third;
            std::transform(first.begin(), first.end(), first.begin(), ::toupper);
            if (first == "ENDTEXT" && second.empty()) return 2;
            return first == "TEXT" && third.empty() && Lexer::names_text_block(second) ? 1 : 0;
        };
        while (std::getline(ss, line)) {
            const int words = first_words(line);
            if (in_text) {
                result += line + "\n";
                if (words == 2) in_text = false;
                continue;
            }
            in_text = words == 1;
            // Trim
            size_t s = line.find_first_not_of(" \t");
            std::string trimmed = (s != std::string::npos) ? line.substr(s) : "";
            std::string upper_trimmed = trimmed;
            std::transform(upper_trimmed.begin(), upper_trimmed.end(), upper_trimmed.begin(), ::toupper);

            // Decrease indent for closing keywords
            if (upper_trimmed.substr(0,4) == "END " || upper_trimmed.substr(0,7) == "ENDFUNC" ||
                upper_trimmed.substr(0,6) == "ENDSUB" || upper_trimmed.substr(0,5) == "ENDIF" ||
                upper_trimmed.substr(0,7) == "ENDTYPE" || upper_trimmed.substr(0,9) == "ENDSWITCH" ||
                upper_trimmed.substr(0,6) == "ENDTRY" || upper_trimmed.substr(0,7) == "ENDENUM" ||
                upper_trimmed.substr(0,4) == "NEXT" || upper_trimmed.substr(0,4) == "LOOP" ||
                upper_trimmed.substr(0,4) == "WEND" ||
                upper_trimmed.substr(0,5) == "CATCH" || upper_trimmed.substr(0,7) == "FINALLY" ||
                upper_trimmed.substr(0,6) == "ELSEIF" || upper_trimmed.substr(0,4) == "ELSE" ||
                upper_trimmed.substr(0,7) == "DEFAULT" || upper_trimmed.substr(0,4) == "CASE")
                if (indent > 0) indent--;

            // Apply indent + recase keywords
            std::string indented;
            for (int i = 0; i < indent; i++) indented += tab;
            indented += recase(trimmed);

            result += indented + "\n";

            // Increase indent for opening keywords
            if (upper_trimmed.substr(0,3) == "IF " || upper_trimmed.substr(0,4) == "SUB " ||
                upper_trimmed.substr(0,9) == "FUNCTION " || upper_trimmed.substr(0,5) == "FUNC " ||
                upper_trimmed.substr(0,4) == "FOR " || upper_trimmed.substr(0,3) == "DO " ||
                upper_trimmed == "DO" || upper_trimmed.substr(0,6) == "WHILE " ||
                upper_trimmed.substr(0,5) == "TYPE " ||
                upper_trimmed.substr(0,7) == "SWITCH " || upper_trimmed.substr(0,5) == "ENUM " ||
                upper_trimmed == "TRY" || upper_trimmed.substr(0,5) == "CATCH" ||
                upper_trimmed.substr(0,7) == "FINALLY" || upper_trimmed.substr(0,6) == "ELSEIF" ||
                upper_trimmed == "ELSE" || upper_trimmed.substr(0,4) == "CASE" ||
                upper_trimmed == "DEFAULT")
                indent++;
        }

        if (preview) {
            vm.emit(result);
        } else {
            program_buffer = result;
            vm.emit("Source formatted.\n");
        }
        return;
    }

    // ── LINT ─────────────────────────────────────────────────
    if (cmd_upper == "LINT") {
        if (program_buffer.empty()) { vm.emit("No program loaded.\n"); return; }
        try {
            Lexer lexer(program_buffer);
            auto tokens = lexer.tokenize();
            Parser parser(std::move(tokens));
            setup_parser_modules(parser);
            auto ast = parser.parse();

            // Interpreter bytecode compile-check: catches semantic errors the
            // parse misses (undefined GOTO labels, STATIC/DIM misuse, DIM
            // shadowing a parameter, TYPE constructor args without SUB INIT,
            // ...). Uses a fresh parse so the AST above stays intact for the
            // undeclared-reference walk. A throw lands in the outer catch and
            // is reported as a "LINT error:". No native codegen, no .exe.
            {
                Lexer l2(program_buffer);
                auto t2 = l2.tokenize();
                Parser p2(t2);
                setup_parser_modules(p2);
                auto ast2 = p2.parse();
                Compiler check_compiler;
                check_compiler.enforce_explicit = false;
                check_compiler.compile(ast2);
            }

            // Per-file OPTION state mirrors the LLVM codegen pre-pass -
            // EXPLICIT/STRICT are file-scoped, so an imported loose module
            // stays lintable against a strict main file.
            std::set<std::string> explicit_files, strict_files;
            for (auto& s : ast) {
                if (s && s->kind == StmtKind::OPTION_STMT && s->expr &&
                    s->expr->kind == ExprKind::LITERAL_STRING) {
                    std::string opt = s->expr->str_val;
                    std::transform(opt.begin(), opt.end(), opt.begin(), ::toupper);
                    if (opt == "EXPLICIT")        explicit_files.insert(s->source_file());
                    else if (opt == "STRICT")     strict_files.insert(s->source_file());
                    else if (opt == "EXPLICITOFF" || opt == "NOEXPLICIT")
                                                  explicit_files.erase(s->source_file());
                    else if (opt == "NOSTRICT" || opt == "STRICTOFF")
                                                  strict_files.erase(s->source_file());
                }
            }

            // Names read or assigned without a declaration anywhere; LINT
            // always lists them, OPTION "EXPLICIT" makes the compiler refuse them.
            std::vector<std::string> defined_funcs;
            std::vector<std::string> undeclared;
            // A finding inside an IMPORTed module is not the program's to
            // fix: it is listed apart, with its file, and not counted.
            std::vector<std::string> in_modules;
            auto file_of = [](const std::string& f) {
                return std::filesystem::path(f).filename().string();
            };
            auto sort_in = [&](std::vector<std::string>& own, const UndeclaredRef& u,
                               const std::string& kind) {
                if (u.file.empty())
                    own.push_back(u.name + " (line " + std::to_string(u.line) + ")");
                else
                    in_modules.push_back(u.name + " (" + file_of(u.file) + ":" +
                                         std::to_string(u.line) + ", " + kind + ")");
            };
            {
                auto natives = vm.native_names();
                std::set<std::string> native_set(natives.begin(), natives.end());
                auto is_builtin = [&](const std::string& n) { return native_set.count(n) > 0; };
                for (auto& u : find_undeclared(ast, is_builtin, &defined_funcs))
                    sort_in(undeclared, u, "undeclared");
            }
            // Variables that carry a builtin's name. The signature table is
            // the declared set of builtins, which is wider than whatever this
            // build happened to register.
            std::vector<std::string> shadows;
            for (auto& s : find_builtin_shadows(ast, [](const std::string& n) {
                    std::string up = n;
                    std::transform(up.begin(), up.end(), up.begin(), ::toupper);
                    return builtin_sig(up) != nullptr;
                }))
                sort_in(shadows, s, "a builtin's name");

            std::vector<std::string> old_names;
            for (auto& u : all_alias_uses(lexer, parser, ast))
                old_names.push_back(u.old_name + " -> " + u.new_name + " (" +
                    (u.file.empty() ? std::string() : u.file + ":") + "line " +
                    std::to_string(u.line) + ")");

            // Builtins whose answer the compiler has to guess the kind of.
            std::vector<std::string> unforeseeable;
            for (auto& u : find_unforeseeable_results(ast, unrecorded_return_kind))
                sort_in(unforeseeable, u, "a kind read as a number");

            // Loops in a FUNC or SUB that count with a global the top level
            // DIMs when compiled; interpreted such a counter is the FUNC's own.
            std::vector<std::string> loop_globals;
            {
                std::unordered_set<std::string> dimmed;
                std::function<void(const Stmt&)> top = [&](const Stmt& s) {
                    if (s.kind == StmtKind::FUNCTION || s.kind == StmtKind::SUB ||
                        s.kind == StmtKind::TYPE_DECL) return;
                    if (s.kind == StmtKind::DIM && !s.var_name.empty()) dimmed.insert(s.var_name);
                    for (auto& br : s.branches) for (auto& b : br.body) if (b) top(*b);
                    for (auto& b : s.body) if (b) top(*b);
                    for (auto& c : s.catch_body()) if (c) top(*c);
                    for (auto& f : s.finally_body()) if (f) top(*f);
                };
                for (auto& s : ast) if (s) top(*s);
                for (auto& fn : ast) {
                    if (!fn || (fn->kind != StmtKind::FUNCTION && fn->kind != StmtKind::SUB)) continue;
                    std::unordered_set<std::string> own;
                    for (auto& p : fn->params()) own.insert(p.name);
                    std::function<void(const Stmt&)> dims = [&](const Stmt& s) {
                        if (s.kind == StmtKind::DIM && !s.var_name.empty()) own.insert(s.var_name);
                        for (auto& br : s.branches) for (auto& b : br.body) if (b) dims(*b);
                        for (auto& b : s.body) if (b) dims(*b);
                        for (auto& c : s.catch_body()) if (c) dims(*c);
                        for (auto& f : s.finally_body()) if (f) dims(*f);
                    };
                    for (auto& b : fn->body) if (b) dims(*b);
                    std::function<void(const Stmt&)> loops = [&](const Stmt& s) {
                        if (s.kind == StmtKind::FOR_LOOP || s.kind == StmtKind::FOR_EACH) {
                            std::vector<std::string> vars{ s.var_name };
                            if (s.kind == StmtKind::FOR_EACH && !s.label.empty()) vars.push_back(s.label);
                            for (auto& v : vars)
                                if (!v.empty() && dimmed.count(v) && !own.count(v))
                                    loop_globals.push_back((s.source_file().empty() ? std::string() : s.source_file() + ":") +
                                        "line " + std::to_string(s.line) + ": " +
                                        (s.kind == StmtKind::FOR_EACH ? "FOR EACH " : "FOR ") + v +
                                        " in " + fn->func_name + " counts with the global " + v);
                        }
                        for (auto& br : s.branches) for (auto& b : br.body) if (b) loops(*b);
                        for (auto& b : s.body) if (b) loops(*b);
                        for (auto& c : s.catch_body()) if (c) loops(*c);
                        for (auto& f : s.finally_body()) if (f) loops(*f);
                    };
                    for (auto& b : fn->body) if (b) loops(*b);
                }
            }

            vm.emit("LINT: Parsed OK.\n");
            vm.emit("  " + std::to_string(ast.size()) + " top-level statements\n");
            vm.emit("  " + std::to_string(defined_funcs.size()) + " function/sub definitions\n");

            if (!explicit_files.empty() || !strict_files.empty()) {
                vm.emit("  OPTION flags active:\n");
                std::set<std::string> all_files = explicit_files;
                for (auto& f : strict_files) all_files.insert(f);
                for (auto& f : all_files) {
                    std::string modes;
                    if (explicit_files.count(f)) modes += "EXPLICIT ";
                    if (strict_files.count(f))   modes += "STRICT";
                    vm.emit("    " + (f.empty() ? std::string("(main)") : f) + ": " + modes + "\n");
                }
            } else {
                vm.emit("  No OPTION EXPLICIT or STRICT detected.\n");
            }

            int warnings = 0;
            if (!undeclared.empty()) {
                warnings += (int)undeclared.size();
                vm.emit("  Undeclared refs: " + std::to_string(undeclared.size()) + "\n");
                int shown = 0;
                for (auto& u : undeclared) {
                    if (++shown > 10) {
                        vm.emit("    ... (+" + std::to_string(undeclared.size() - 10) + " more)\n");
                        break;
                    }
                    vm.emit("    " + u + "\n");
                }
            }
            if (!shadows.empty()) {
                warnings += (int)shadows.size();
                vm.emit("  Names a builtin already carries: " +
                        std::to_string(shadows.size()) + "\n");
                int shown = 0;
                for (auto& s : shadows) {
                    if (++shown > 10) {
                        vm.emit("    ... (+" + std::to_string(shadows.size() - 10) +
                                " more)\n");
                        break;
                    }
                    vm.emit("    " + s + "\n");
                }
            }
            if (!unforeseeable.empty()) {
                warnings += (int)unforeseeable.size();
                vm.emit("  Answers a kind the compiled form reads as a number: " +
                        std::to_string(unforeseeable.size()) + "\n");
                int shown = 0;
                for (auto& u : unforeseeable) {
                    if (++shown > 10) {
                        vm.emit("    ... (+" + std::to_string(unforeseeable.size() - 10) +
                                " more)\n");
                        break;
                    }
                    vm.emit("    " + u + "\n");
                }
            }
            if (!loop_globals.empty()) {
                warnings += (int)loop_globals.size();
                vm.emit("  Loops in a FUNC that count with a global when compiled (-c): " +
                        std::to_string(loop_globals.size()) + "\n");
                int shown = 0;
                for (auto& l : loop_globals) {
                    if (++shown > 10) {
                        vm.emit("    ... (+" + std::to_string(loop_globals.size() - 10) +
                                " more)\n");
                        break;
                    }
                    vm.emit("    " + l + "\n");
                }
            }
            if (!old_names.empty()) {
                warnings += (int)old_names.size();
                vm.emit("  Old names, still accepted: " + std::to_string(old_names.size()) + "\n");
                for (auto& o : old_names) vm.emit("    " + o + "\n");
            }
            if (!in_modules.empty()) {
                vm.emit("  In imported modules, not counted: " +
                        std::to_string(in_modules.size()) + "\n");
                int shown = 0;
                for (auto& m : in_modules) {
                    if (++shown > 10) {
                        vm.emit("    ... (+" + std::to_string(in_modules.size() - 10) +
                                " more)\n");
                        break;
                    }
                    vm.emit("    " + m + "\n");
                }
            }
            if (warnings == 0) vm.emit("  No warnings.\n");
            else vm.emit("  Total warnings: " + std::to_string(warnings) + "\n");
        } catch (const std::exception& e) {
            std::cerr << "LINT error: " << e.what() << std::endl;
            g_lint_failed = true;
        }
        return;
    }

    // ── EDIT ─────────────────────────────────────────────────
    if (cmd_upper == "EDIT" || cmd_upper.substr(0, 5) == "EDIT ") {
        std::string edit_file;
        if (cmd_upper.size() > 5) {
            edit_file = cmd_arg(cmd);
            if (edit_file.find('.') == std::string::npos) edit_file += ".jdb";
        }
        std::vector<std::string> lines;
        if (!edit_file.empty()) {
            std::ifstream in(edit_file);
            if (in.is_open()) { std::string l; while (std::getline(in, l)) lines.push_back(l); }
        } else if (!program_buffer.empty()) {
            std::istringstream ss(program_buffer);
            std::string l; while (std::getline(ss, l)) lines.push_back(l);
        }
        if (lines.empty()) lines.push_back("");
        // Default the editor's filename to the last LOAD'd file so Ctrl+S
        // writes back to it instead of prompting.
        std::string editor_filename = !edit_file.empty() ? edit_file : g_loaded_filename;
        int goto_line = 0;
        for (;;) {
            Editor editor(lines, editor_filename, goto_line);
            editor.run();
            editor_filename = editor.file();
            std::string new_buf;
            for (size_t i = 0; i < lines.size(); i++) {
                new_buf += lines[i];
                if (i + 1 < lines.size()) new_buf += "\n";
            }
            program_buffer = new_buf;
            if (!editor.wants_run() && !editor.wants_run_return()) break;
            // F5: compile + run the buffer, no save. Ctrl-R: the editor has
            // saved; run, then any key reopens it on the error line.
            int err_line = 0;
            try { run_on_vm(vm, program_buffer, g_buffer_from_workspace); }
            catch (const jdError& e) { print_error(e.code, e.what(), e.line, e.file); err_line = e.line; }
            catch (const std::exception& e) {
                print_error(ErrCode::RUNTIME_ERROR, e.what());
            }
            vm.is_halted = false;
            if (!editor.wants_run_return()) break;
            std::cout << "\n-- stopped/done: any key returns to the editor, ESC to the prompt --" << std::flush;
            int k = wait_key();
            std::cout << "\n";
            if (k == 27) break;
            goto_line = err_line;
        }
        return;
    }

    // VARS is now a native function
    // HELP is now a native function with help.txt parsing

    // ── Direct jdBasic execution on persistent VM ────────────
    try {
        run_on_vm(vm, cmd + "\n");
        vm.is_halted = false;
    } catch (const jdError& e) {
        print_error(e.code, e.what(), e.line, e.file);
    } catch (const std::runtime_error& e) {
        std::string msg = e.what();
        // Classify common errors
        if (msg.find("Parse error") != std::string::npos)
            print_error(ErrCode::SYNTAX_ERROR, msg);
        else if (msg.find("Undefined function") != std::string::npos)
            print_error(ErrCode::UNDEFINED_FUNCTION, msg);
        else
            print_error(ErrCode::RUNTIME_ERROR, msg);
    } catch (const std::exception& e) {
        print_error(ErrCode::RUNTIME_ERROR, e.what());
    }
}

#ifndef __EMSCRIPTEN__
int main(int argc, char* argv[]) {
    g_argc = argc; g_argv = argv;
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    // Enable ANSI escape interpretation up front. Console::enable_raw_mode
    // also sets this, but that runs after main() prints the splash banner -
    // on legacy conhost (cmd.exe on a fresh Windows install) the user used
    // to see the literal "[2J[H" prefix. No-op when stdout is redirected
    // (GetConsoleMode fails) or when VT is already on.
    {
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD outMode = 0;
        if (GetConsoleMode(hOut, &outMode)) {
            SetConsoleMode(hOut, outMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
        }
    }
#endif
#ifdef COM
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
#endif

    if (argc < 2) {
        // Clear screen and show banner
        std::cout << "\033[2J\033[H";
        std::cout << jdbasic_banner() << std::endl;

        Console console;
        Console* pCon = &console;

        // Setup all workspace VMs
        console.for_each_vm([&](VM& vm) {
            setup_dynamic_code(vm);
            register_console_builtins(vm, /*ansi_color=*/true);
            set_os_args(vm, argc, argv);

            // RECUR task natives
            vm.register_native("RECUR", 2, 2, [pCon](const std::vector<Value>& args) -> Value {
                if (args[1].type != ValueType::STRING)
                    throw std::runtime_error("RECUR: code must be a string");
                int interval = (int)args[0].to_int();
                std::string code = args[1].as_string()->data;
                int id = pCon->add_recur_task(interval, code);
                return Value::make_i64(id);
            });
            vm.register_native("CLEAR_RECUR", 1, 1, [pCon](const std::vector<Value>& args) -> Value {
                pCon->clear_recur_task((int)args[0].to_int());
                return Value::make_none();
            });
            vm.register_native("LIST_RECUR", [pCon](const std::vector<Value>& args) -> Value {
                (void)args;
                pCon->list_recur_tasks();
                return Value::make_none();
            });

            // on_tick: process RECUR tasks during program execution
            vm.on_tick = [pCon]() {
                pCon->process_recur_tasks();
                if (!pCon->pending_executions.empty()) {
                    std::vector<std::string> to_run;
                    { std::lock_guard<std::mutex> lock(pCon->recur_mutex);
                      to_run.swap(pCon->pending_executions); }
                    for (auto& code : to_run) {
                        try { run_on_vm(pCon->active_vm(), code + "\n"); } catch (...) {}
                    }
                }
            };
        });

        console.set_executor(console_execute);
        console.run();
        return 0;
    }

    // Parse flags first. Stop at the FIRST non-flag argument - that's the
    // script filename. Anything after the filename is passed through to
    // OS.ARGS verbatim, so `jdbasic cowsay.jdb --foo bar` makes both
    // "--foo" and "bar" reachable from the script.
    std::string filename;
    bool timing = false;
    int debug_port = 0;
    bool compile_native = false;
    bool emit_ir_only = false;
    bool kernel_target = false;
    bool lint_mode = false;
    bool pcode_mode = false;
    bool pretty_mode = false;
    bool dump_tokens = false;
    bool dump_ast = false;
    bool pretty_vb   = false;
    bool mcp_mode = false;
    bool ftxui_mode = false;
    std::string repl_script;
    std::string mcp_tools_dir;
    bool mcp_tools_only = false;
    std::string compile_output;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--help" || a == "-h" || a == "-?") {
            std::cout <<
              "jdBasic v" JDBASIC_VERSION " (Build " JDBASIC_BUILD_NUM ", " JDBASIC_BUILD_DATE ")\n"
              "Features: " << jdbasic_features() << "   OS: " << jdbasic_os() << "\n"
              "\n"
              "USAGE\n"
              "  jdbasic                        Start interactive REPL / workspace\n"
              "  jdbasic <file.jdb> [args...]   Run a script in the interpreter\n"
              "  jdbasic -c <file.jdb>          Compile to a native .exe (LLVM)\n"
              "  jdbasic --lint <file.jdb>      Static analysis only (no execution)\n"
              "  jdbasic --mcp                  Run as MCP server over stdio (requires MCPSERVER build)\n"
              "  jdbasic --repl-script <file>   Feed the lines of <file> (- for stdin) to the REPL and exit\n"
              "  jdbasic --ftxui                Start the FTXUI REPL (4 workspaces, side-panel, palette,\n"
              "                                 `edit [file]` invokes the legacy editor in place)\n"
              "  jdbasic -d [port] <file.jdb>   Run under the DAP debugger (default 4711)\n"
              "\n"
              "FLAGS\n"
              "  -h, --help, -?           Show this help and exit\n"
              "  -V, --version            Show version info and exit\n"
              "  -t, --time               Print execution timing after the script\n"
              "  -d, --debug [port]       Start the DAP debug server on <port> (default 4711)\n"
              "  -c, --compile            Compile the script to native code (requires NATIVEC)\n"
              "  -o, --output <file>      Write the compiled .exe to <file> (default: script name)\n"
              "      --lint               Parse + typecheck only, do not run\n"
              "      --pcode              Compile to p-code (<file>.jdpb beside the source, or -o), do not run\n"
              "      --dump-tokens        Print the token stream, one token per line\n"
              "      --nodes              List the Node Bus nodes on this machine and exit\n"
              "      --pretty             Reformat source to stdout (UPPER keywords)\n"
              "      --pretty-vb          Reformat source to stdout (VB-style Pascal-cased keywords)\n"
              "      --mcp                Speak the Model Context Protocol on stdio\n"
              "      --tools <dir>        With --mcp: also offer the tool files in <dir>\n"
              "      --tools-only <dir>   With --mcp: offer only the tool files in <dir>,\n"
              "                            none of the built-in jdb_* tools\n"
              "      --repl-script <file> Run the REPL on the lines of <file>, or of stdin for -:\n"
              "                            each line is echoed behind the prompt and executed\n"
              "                            as if typed (LOAD, RUN, CD, statements); no terminal needed\n"
              "      --ftxui              Start the modern terminal REPL (F1-F4 workspaces,\n"
              "                            Ctrl+B side-panel, Ctrl+P command palette)\n"
              "      --emit-ir            Emit LLVM IR to stdout instead of an .exe\n"
              "      --trace              Compile with codegen trace logging on\n"
              "      --target=kernel      Emit a freestanding ELF object instead of an\n"
              "                            .exe, for a bare-metal image (requires KERNEL)\n"
              "\n"
              "EXAMPLES\n"
              "  jdbasic my_script.jdb arg1 arg2        # interpret, args visible via OS.ARGS\n"
              "  jdbasic -c my_script.jdb               # → my_script.exe + jdbrt.dll runtime\n"
              "  jdbasic -c -o build/app.exe app.jdb    # named output\n"
              "  jdbasic --lint module.jdb              # CI-friendly syntax check\n"
              "  jdbasic --ftxui                        # FTXUI REPL, opt-in\n"
              "  jdbasic -d 5678 my_script.jdb          # wait for DAP attach on :5678\n"
              "\n"
              "NOTES\n"
              "  -c copies the runtime DLL closure (jdbrt.dll + SDL3*/openssl) next to the\n"
              "  produced .exe, so it runs from any directory. LLM features (llama/ggml/cuda)\n"
              "  load on demand: keep build/ on PATH or copy those DLLs for AI .exes.\n"
              "  Everything after the script filename is passed through to the script via OS.ARGS.\n"
              "  Run without arguments to drop into the interactive workspace (see HELP inside).\n";
            return 0;
        }
        if (a == "--nodes") {
#ifdef NET
            std::cout << node_bus_report();
#else
            std::cout << "built without NET: no Node Bus\n";
#endif
            return 0;
        }
        if (a == "--version" || a == "-V") {
            std::cout << "jdBasic v" JDBASIC_VERSION " (Build " JDBASIC_BUILD_NUM ", " JDBASIC_BUILD_DATE ")\n"
                      << "Features: " << jdbasic_features() << "\n"
                      << "OS:       " << jdbasic_os() << "\n";
            return 0;
        }
        if (a == "--dump-symbols") {
            // Authoritative symbol list for editor tooling (autocomplete).
            // One "<kind> <NAME>" per line: keywords from the lexer, functions
            // from the live native registry (dotted names are namespaced
            // methods), constants from the const registry. Single source of
            // truth, so completions never drift from the runtime.
            VM vm;
            setup_dynamic_code(vm);
            for (auto& kv : keywords()) std::cout << "keyword " << kv.first << "\n";
            for (auto& name : vm.native_names()) std::cout << "func " << name << "\n";
            for (auto& name : vm.const_names()) std::cout << "const " << name << "\n";
            return 0;
        }
        if (a == "--dump-help") {
            // Per-symbol help for editor hover + signature help. One line each:
            // NAME<TAB>SYNTAX<TAB>DESCRIPTION, parsed from help.txt's topics.
            ensure_help_loaded();
            auto trim = [](std::string s) {
                size_t a2 = s.find_first_not_of(" \t\r\n");
                size_t b2 = s.find_last_not_of(" \t\r\n");
                return (a2 == std::string::npos) ? std::string() : s.substr(a2, b2 - a2 + 1);
            };
            for (auto& kv : g_help_topics) {
                std::string syntax, desc;
                std::istringstream ss(kv.second);
                std::string line;
                while (std::getline(ss, line)) {
                    if (line.rfind("Syntax:", 0) == 0) syntax = trim(line.substr(7));
                    else if (line.rfind("Description:", 0) == 0) desc = trim(line.substr(12));
                }
                std::cout << kv.first << "\t" << syntax << "\t" << desc << "\n";
            }
            return 0;
        }
        if (a == "--time" || a == "-t") { timing = true; continue; }
        if (a == "--verbose" || a == "-v") { /* old-style flag, ignore */ continue; }
        if (a == "--debug" || a == "-d") {
            debug_port = 4711;
            if (i + 1 < argc) {
                try { int p = std::stoi(argv[i + 1]); debug_port = p; i++; } catch (...) {}
            }
            continue;
        }
        if (a == "--compile" || a == "-c") { compile_native = true; continue; }
        if (a == "--lint") { lint_mode = true; continue; }
        // Compile to p-code and stop, writing beside the source the way
        // -c writes an exe. The board reads what this produces without a
        // lexer, a parser or a compiler in the way.
        if (a == "--pcode") { pcode_mode = true; continue; }
        if (a == "--dump-tokens") { dump_tokens = true; continue; }
        if (a == "--dump-ast") { dump_ast = true; continue; }
        if (a == "--pretty") { pretty_mode = true; continue; }
        if (a == "--pretty-vb") { pretty_mode = true; pretty_vb = true; continue; }
        if (a == "--mcp") { mcp_mode = true; continue; }
        if (a == "--ftxui") { ftxui_mode = true; continue; }
        if (a == "--repl-script" && i + 1 < argc) { repl_script = argv[++i]; continue; }
        if (a == "--tools" && i + 1 < argc) {
            mcp_tools_dir = argv[++i];
            continue;
        }
        if (a == "--tools-only" && i + 1 < argc) {
            mcp_tools_dir = argv[++i];
            mcp_tools_only = true;
            continue;
        }
        if (a == "--emit-ir") { emit_ir_only = true; continue; }
        if (a == "--target=kernel") {
#ifdef KERNEL
            kernel_target = true; compile_native = true; continue;
#else
            std::cerr << "--target=kernel needs a build with the KERNEL "
                         "feature flag." << std::endl;
            return 1;
#endif
        }
        if (a == "--trace") { compile_native = true; /* set debug_log below */ continue; }
        if ((a == "-o" || a == "--output") && i + 1 < argc) { compile_output = argv[++i]; continue; }
        filename = a;
        break;
    }

    // ── MCP server mode (stdio) - no filename required ──────────
    if (mcp_mode) {
#ifdef MCPSERVER
        VM vm;
        setup_dynamic_code(vm);
        return run_mcp_stdio(vm, mcp_tools_dir, mcp_tools_only);
#else
        std::cerr << "MCP server mode not available (build with MCPSERVER=1)." << std::endl;
        return 1;
#endif
    }

    // The REPL without a terminal: every line of a file, or of stdin for "-",
    // goes through the console executor as if typed, echoed behind the prompt.
    // EXIT or QUIT ends it; the exit code is 1 if the file cannot be read.
    if (!repl_script.empty()) {
        std::ifstream script_file;
        if (repl_script != "-") {
            script_file.open(repl_script);
            if (!script_file.is_open()) {
                std::cerr << "Cannot open file: " << repl_script << std::endl;
                return 1;
            }
        }
        std::istream& typed = (repl_script == "-") ? std::cin : script_file;
        VM vm;
        setup_dynamic_code(vm);
        register_console_builtins(vm, /*ansi_color=*/false);
        set_os_args(vm, 1, argv);
        std::string program_buffer;
        std::string line;
        while (std::getline(typed, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t first = line.find_first_not_of(" \t");
            if (first == std::string::npos) continue;
            line = line.substr(first, line.find_last_not_of(" \t") - first + 1);
            std::cout << "WS1> " << line << std::endl;
            std::string upper = line;
            std::transform(upper.begin(), upper.end(), upper.begin(), ::toupper);
            if (upper == "EXIT" || upper == "QUIT") break;
            console_execute(line, vm, program_buffer);
            std::cout.flush();
            std::cerr.flush();
        }
        return 0;
    }

    // ── FTXUI REPL - coexists with the legacy console; opt-in via --ftxui ──
    if (ftxui_mode) {
#ifdef FTXUI
        // Build 4 workspaces, each with its own VM pre-registered the
        // same way the legacy console does. The REPL adopts ownership.
        std::vector<std::unique_ptr<VM>> vms;
        for (int i = 0; i < 4; i++) {
            auto vm = std::make_unique<VM>();
            setup_dynamic_code(*vm);
            register_console_builtins(*vm, /*ansi_color=*/false);
            set_os_args(*vm, argc, argv);
            vms.push_back(std::move(vm));
        }
        return run_repl_ftxui(std::move(vms));
#else
        std::cerr << "FTXUI REPL not available (build with FTXUI=1)." << std::endl;
        return 1;
#endif
    }

    if (filename.empty()) {
        std::cerr << "Error: no input file specified. Run `jdbasic --help` for usage." << std::endl;
        return 1;
    }

    // ── P-CODE (compile to a chunk on disk, no execution) ───────
    if (pcode_mode) {
        {
            size_t sep = filename.find_last_of("/\\");
            g_base_dir = (sep != std::string::npos) ? filename.substr(0, sep) : ".";
        }
        std::string program_buffer;
        try { program_buffer = read_file(filename); }
        catch (const std::exception& e) {
            std::cerr << "Error: " << e.what() << std::endl;
            return 1;
        }
        std::string pcode_out = compile_output;
        if (pcode_out.empty()) {
            size_t dot = filename.find_last_of('.');
            size_t sep = filename.find_last_of("/\\");
            bool has_ext = dot != std::string::npos
                && (sep == std::string::npos || dot > sep);
            pcode_out = (has_ext ? filename.substr(0, dot) : filename) + ".jdpb";
        }
        try {
            Lexer lexer(program_buffer);
            auto tokens = lexer.tokenize();
            Parser parser(std::move(tokens));
            // IMPORT resolves as in a source run: the modules are parsed into
            // the program and compiled into the same chunks.
            setup_parser_modules(parser);
            auto ast = parser.parse();
            Compiler c;
            c.compile(ast);
            std::ofstream out(pcode_out, std::ios::binary | std::ios::trunc);
            if (!out.is_open()) {
                std::cerr << "Error: cannot write " << pcode_out << std::endl;
                return 1;
            }
            std::string err;
            if (!pcode_write(out, c.main_chunk(), c.functions(), err)) {
                std::cerr << "Error: " << err << std::endl;
                return 1;
            }
            out.close();
            std::cout << "Wrote " << pcode_out << std::endl;
            return 0;
        } catch (const std::exception& e) {
            std::cerr << "Error: " << e.what() << std::endl;
            return 1;
        }
    }

    // ── LINT (static analysis only, no execution) ───────────────
    if (lint_mode) {
        {
            size_t sep = filename.find_last_of("/\\");
            g_base_dir = (sep != std::string::npos) ? filename.substr(0, sep) : ".";
        }
        std::string program_buffer;
        try { program_buffer = read_file(filename); }
        catch (const std::exception& e) {
            std::cerr << "Error: " << e.what() << std::endl;
            return 1;
        }
        VM vm;
        setup_dynamic_code(vm);
        console_execute("LINT", vm, program_buffer);
        return g_lint_failed ? 1 : 0;
    }

    // ── PRETTY (reformat source, print to stdout, no execution) ──
    // Reference token stream, for differential testing against a lexer written
    // in jdBasic. One token per line: type, line, col, then the raw text with
    // the whitespace escaped so a string literal stays on its own line. The
    // type is the TokenType enum value; the other side keeps its own table and
    // a disagreement is exactly what the test is looking for.
    if (dump_tokens) {
        std::string program_buffer;
        try { program_buffer = read_file(filename); }
        catch (const std::exception& e) {
            std::cerr << "Error: " << e.what() << std::endl;
            return 1;
        }
        try {
            Lexer lexer(program_buffer);
            for (const auto& t : lexer.tokenize()) {
                std::string v;
                for (char c : t.value) {
                    if (c == '\\')      v += "\\\\";
                    else if (c == '\n') v += "\\n";
                    else if (c == '\t') v += "\\t";
                    else if (c == '\r') v += "\\r";
                    else                v += c;
                }
                std::cout << (int)t.type << "\t" << t.line << "\t"
                          << t.col << "\t" << v << "\n";
            }
        } catch (const std::exception& e) {
            std::cerr << "Lex error: " << e.what() << std::endl;
            return 1;
        }
        return 0;
    }

    if (dump_ast) {
        {
            size_t sep = filename.find_last_of("/\\");
            g_base_dir = (sep != std::string::npos) ? filename.substr(0, sep) : ".";
        }
        std::string program_buffer;
        try { program_buffer = read_file(filename); }
        catch (const std::exception& e) {
            std::cerr << "Error: " << e.what() << std::endl;
            return 1;
        }
        try {
            Lexer lexer(program_buffer);
            Parser parser(lexer.tokenize());
            setup_parser_modules(parser, filename);
            for (auto& st : parser.parse()) dump_stmt(st.get(), 0);
        } catch (const std::exception& e) {
            std::cerr << "Parse error: " << e.what() << std::endl;
            return 1;
        }
        return 0;
    }

    if (pretty_mode) {
        std::string program_buffer;
        try { program_buffer = read_file(filename); }
        catch (const std::exception& e) {
            std::cerr << "Error: " << e.what() << std::endl;
            return 1;
        }
        VM vm;
        setup_dynamic_code(vm);
        // PRETTY PREVIEW writes the formatted source to vm.emit (stdout)
        // without mutating any persistent buffer - perfect for piping.
        console_execute(pretty_vb ? "PRETTY PREVIEW STYLE VB" : "PRETTY PREVIEW", vm, program_buffer);
        return 0;
    }

    // ── Native compilation (LLVM) ────────────────────────────────
    if (compile_native || emit_ir_only) {
#ifdef LLVM_CODEGEN
        // Progress markers and a try/catch around every step, so a throw in
        // the parser, IMPORT resolution, the LLVM-C.dll loader or codegen
        // says where it happened instead of exiting silently. std::cerr is
        // unbuffered and each marker is flushed, so an abort() inside LLVM
        // still leaves a trail.
        auto mark = [](const char* msg) {
            std::cerr << "[jdbasic -c] " << msg << std::endl;
            std::cerr.flush();
        };

        mark(("Compiling: " + filename).c_str());

        // Set base dir for IMPORT module resolution
        {
            size_t sep = filename.find_last_of("/\\");
            g_base_dir = (sep != std::string::npos) ? filename.substr(0, sep) : ".";
        }
        std::string source;
        try { source = read_file(filename); }
        catch (const std::exception& e) {
            std::cerr << "Read error: " << e.what() << std::endl;
            return 1;
        }

        std::vector<StmtPtr> ast;
        std::unordered_set<std::string> imported_modules;
        try {
            mark("Lexing...");
            Lexer lexer(source);
            auto tokens = lexer.tokenize();
            mark("Parsing...");
            Parser parser(std::move(tokens));
            setup_parser_modules(parser);
            // -c is STRICT + EXPLICIT: a module that writes an undeclared
            // name of the importing program is an error here.
            parser.strict_module_writes = true;
            ast = parser.parse();
            imported_modules = parser.imported_modules;
            for (auto& u : all_alias_uses(lexer, parser, ast))
                std::cerr << alias_warning(u, filename) << std::endl;
        } catch (const jdError& e) {
            std::cerr << "Parse error";
            if (e.line > 0) std::cerr << " at line " << e.line;
            std::cerr << ": " << e.what() << std::endl;
            return 1;
        } catch (const std::exception& e) {
            std::cerr << "Parse error: " << e.what() << std::endl;
            return 1;
        } catch (...) {
            std::cerr << "Parse error: unknown exception during parse." << std::endl;
            return 1;
        }

        // Builtins whose answer's kind the compiler has to pick without being
        // told. It picks a number, which is right often enough to be the
        // dangerous choice, so say so and name the line.
        for (auto& u : find_unforeseeable_results(ast, unrecorded_return_kind)) {
            std::cerr << "warning at " << (u.file.empty() ? filename : u.file)
                      << ":" << u.line << ": " << u.name
                      << " answers a kind that is only known when it runs,"
                      << " and the compiled form reads it as a number."
                      << " Convert the result, or test it with TYPEOF."
                      << std::endl;
        }

        // A name declared AS STRING is a text, and a text has no [index].
        {
            auto text_reads = find_text_index_reads(ast);
            for (auto& u : text_reads) {
                std::cerr << "error at ";
                if (!u.file.empty()) std::cerr << u.file << ":";
                std::cerr << u.line << ": " << u.name << " is declared AS STRING and a text"
                          << " has no [index]; use MID$(" << u.name << ", index, 1) to read"
                          << " one character" << std::endl;
            }
            if (!text_reads.empty()) {
                std::cerr << text_reads.size() << " error(s). Compilation aborted." << std::endl;
                return 1;
            }
        }

        if (compile_output.empty()) {
            compile_output =
                std::filesystem::path(filename).replace_extension(".exe").string();
        }
        {
            std::filesystem::path out_parent = std::filesystem::path(compile_output).parent_path();
            std::error_code ec;
            if (!out_parent.empty() && !std::filesystem::exists(out_parent, ec)) {
                std::filesystem::create_directories(out_parent, ec);
                if (ec) {
                    std::cerr << "Error: cannot create output directory "
                              << out_parent.string() << ": " << ec.message() << std::endl;
                    return 1;
                }
            }
        }

        try {
            mark("Initializing LLVM codegen...");
            LLVMCodegen codegen;
            codegen.imported_modules = std::move(imported_modules);
            {
                VM probe;
                for (auto& n : probe.native_names()) {
                    std::string up = n;
                    for (auto& c : up) c = (char)toupper((unsigned char)c);
                    codegen.known_natives.insert(up);
                    if (auto* ne = probe.native_find(n))
                        if (ne->min_args > 0) codegen.known_native_min[up] = ne->min_args;
                }
            }

            // Check if --trace was used
            for (int j = 1; j < argc; j++) {
                if (std::string(argv[j]) == "--trace") { codegen.debug_log = true; break; }
            }

#ifdef KERNEL
            codegen.kernel_target = kernel_target;
#endif

            if (emit_ir_only) {
                mark("Emitting IR...");
                codegen.emit_ir(ast);
                return 0;
            }

            mark("Generating + linking...");
            if (!codegen.compile(ast, compile_output, filename)) {
                if (codegen.error_msg.find('\n') != std::string::npos)
                    std::cerr << codegen.error_msg << std::endl;
                else
                    std::cerr << "Compilation failed: " << codegen.error_msg << std::endl;
                return 1;
            }
        } catch (const jdError& e) {
            std::cerr << "Codegen error";
            if (e.line > 0) std::cerr << " at line " << e.line;
            std::cerr << ": " << e.what() << std::endl;
            return 1;
        } catch (const std::exception& e) {
            std::cerr << "Codegen error: " << e.what() << std::endl;
            return 1;
        } catch (...) {
            std::cerr << "Codegen error: unknown exception "
                         "(likely an LLVM-C.dll load failure or VC++ "
                         "runtime mismatch, check that vcruntime140.dll, "
                         "msvcp140.dll, and LLVM-C.dll are next to "
                         "jdBasic.exe)." << std::endl;
            return 1;
        }
        // Auto-copy the produced .exe's runtime DLL closure next to it so it
        // runs from anywhere, not just build/. The .exe statically imports
        // jdbrt.dll, which in turn statically imports SDL3*/openssl; Windows
        // resolves those relative to the EXE dir, not jdbrt.dll's dir, so
        // without this the .exe exits 127 outside build/. We walk jdbrt.dll's
        // PE import closure and copy every dependency that lives beside the
        // compiler - this is exactly SDL3*/libssl/libcrypto (~19 MB), and
        // naturally excludes LLVM-C.dll (compiler-only, not a runtime dep) and
        // the giant on-demand LLM DLLs (ggml/cuda/llama, LoadLibrary'd lazily).
        // A kernel object has no DLL closure and no host to run on.
        if (!kernel_target) try {
            // The compiler's own folder, from the OS: argv[0] is what the
            // caller typed (a bare name found on PATH, or a path a WSL shell
            // gave in its own form).
            std::string own_dir = jdb_exe_dir();
            std::string self = argv[0];
            size_t s_sep = self.find_last_of("/\\");
            std::filesystem::path self_dir = !own_dir.empty()
                ? std::filesystem::u8path(own_dir)
                : std::filesystem::path((s_sep != std::string::npos) ? self.substr(0, s_sep) : ".");
            size_t o_sep = compile_output.find_last_of("/\\");
            std::filesystem::path out_dir = (o_sep != std::string::npos)
                ? compile_output.substr(0, o_sep) : ".";

            auto copy_beside = [&](const std::string& name) -> bool {
                std::filesystem::path src = self_dir / name;
                std::filesystem::path dst = out_dir / name;
                std::error_code ec;
                if (!std::filesystem::exists(src, ec)) return false;  // system DLL / absent
                if (std::filesystem::exists(dst, ec) &&
                    std::filesystem::equivalent(src, dst, ec)) return true;  // same dir
                std::filesystem::copy_file(src, dst,
                    std::filesystem::copy_options::overwrite_existing, ec);
                return true;
            };

#ifdef _WIN32
            // BFS over jdbrt.dll's static import closure. Only DLLs that exist
            // beside the compiler are followed; system DLLs (USER32, KERNEL32,
            // …) aren't present there, so they're skipped automatically.
            // POSIX has no PE closure to walk - the produced binary finds
            // libjdbrt.so via rpath / LD_LIBRARY_PATH instead.
            std::unordered_set<std::string> seen;
            std::vector<std::string> queue = { "jdbrt.dll" };
            while (!queue.empty()) {
                std::string name = queue.back(); queue.pop_back();
                std::string key = name;
                std::transform(key.begin(), key.end(), key.begin(), ::tolower);
                if (!seen.insert(key).second) continue;
                if (!copy_beside(name)) continue;  // not a sibling DLL - don't recurse
                for (auto& dep : pe_imported_dlls(self_dir / name))
                    queue.push_back(dep);
            }
#endif

            // Bundled default font (used by SCREEN auto-load so demos don't
            // need SETFONT boilerplate).
            copy_beside("jdbasic_default.ttf");
        } catch (...) { /* best-effort - do not fail the compile */ }
        std::cout << "Compiled: " << compile_output << std::endl;
        return 0;
#else
        std::cerr << "This jdBasic has no native compiler - the build was made without the NATIVEC flag." << std::endl;
        return 1;
#endif
    }

    // ── Debug mode ──────────────────────────────────────────────
    // Set base directory for module imports
    {
        size_t sep = filename.find_last_of("/\\");
        g_base_dir = (sep != std::string::npos) ? filename.substr(0, sep) : ".";
    }

    // Resolve filename to absolute path for debugger source mapping
    std::string abs_filename = filename;
    {
        char abs_buf[4096];
#ifdef _WIN32
        DWORD len = GetFullPathNameA(filename.c_str(), sizeof(abs_buf), abs_buf, nullptr);
        if (len > 0 && len < sizeof(abs_buf)) abs_filename = std::string(abs_buf);
#else
        if (realpath(filename.c_str(), abs_buf)) abs_filename = std::string(abs_buf);
#endif
    }

    if (debug_port > 0) {
        VM vm;
        setup_dynamic_code(vm);
        set_os_args(vm, argc, argv);

        // Set up debug info
        vm.debug = std::make_unique<DebugInfo>();
        vm.debug->program_path = filename;
        vm.debug->state = DebugState::PAUSED;

        DAPHandler dap(vm);
        vm.debug->dap = &dap;
        dap.program_path = filename;

        // REPL callback for the Debug Console. The Console must both evaluate
        // expressions (`counter`, `x + 1` -> show the value) and execute
        // statements (`PRINT ...`, `FOR ...`, assignments). A bare expression
        // compiles fine as a statement (the parser reads it as a call) and only
        // fails at run time, so "statement-first" can't tell the two apart.
        // Instead: an assignment (`x = 42`) runs as a statement; anything else
        // is tried as an expression first and falls back to a statement only
        // when it won't compile as one (PRINT/FOR/...). Each input runs once.
        dap.on_repl_eval = [](VM& v, const std::string& code) -> std::string {
            std::string src = code;
            while (!src.empty() && (src.front() == ' ' || src.front() == '\t')) src.erase(0, 1);
            while (!src.empty() && (src.back() == ' ' || src.back() == '\t' ||
                                    src.back() == '\r' || src.back() == '\n')) src.pop_back();
            if (src.empty()) return "";

            // Redirect program output into a buffer for the duration of the
            // eval so PRINT lands in the Debug Console, then restore.
            auto prev_output = v.on_output;
            std::string captured;
            v.on_output = [&captured](const std::string& s) { captured += s; };
            struct OutGuard {
                VM& v; std::function<void(const std::string&)> prev;
                ~OutGuard() { v.on_output = prev; }
            } out_guard{v, prev_output};

            auto trim_tail = [](std::string& s) {
                while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            };

            // Detect a plain assignment: a single lvalue chain followed by a
            // top-level '=' that isn't part of ==, <=, >=, <> or !=. A leading
            // keyword (FOR k =, LET x =, DIM a =) leaves a top-level space in
            // the LHS and is rejected, so those route to the statement path.
            auto is_assignment = [](const std::string& s) -> bool {
                int depth = 0; bool in_str = false;
                for (size_t i = 0; i < s.size(); i++) {
                    char c = s[i];
                    if (in_str) { if (c == '"') in_str = false; continue; }
                    if (c == '"') { in_str = true; continue; }
                    if (c == '(' || c == '[') { depth++; continue; }
                    if (c == ')' || c == ']') { if (depth > 0) depth--; continue; }
                    if (depth != 0) continue;
                    if (c == ':') return false;  // multi-statement
                    if (c == '=') {
                        char prev = (i > 0) ? s[i - 1] : 0;
                        char next = (i + 1 < s.size()) ? s[i + 1] : 0;
                        if (prev == '=' || prev == '<' || prev == '>' ||
                            prev == '!' || next == '=') continue;  // comparison
                        std::string lhs = s.substr(0, i);
                        size_t a = 0, b = lhs.size();
                        while (a < b && std::isspace((unsigned char)lhs[a])) a++;
                        while (b > a && std::isspace((unsigned char)lhs[b - 1])) b--;
                        lhs = lhs.substr(a, b - a);
                        if (lhs.empty() ||
                            !(std::isalpha((unsigned char)lhs[0]) || lhs[0] == '_'))
                            return false;
                        int d2 = 0;
                        for (char d : lhs) {
                            if (d == '(' || d == '[') d2++;
                            else if (d == ')' || d == ']') { if (d2 > 0) d2--; }
                            else if (std::isspace((unsigned char)d) && d2 == 0)
                                return false;  // keyword prefix, not an lvalue
                        }
                        return true;
                    }
                }
                return false;
            };

            // Run the input as a statement chunk; surface captured output.
            auto run_statement = [&]() -> std::string {
                Compiler c;
                try {
                    std::string src_nl = src + "\n";
                    Lexer lexer(src_nl);
                    auto tokens = lexer.tokenize();
                    Parser parser(std::move(tokens));
                    setup_parser_modules(parser);
                    auto ast = parser.parse();
                    c.compile(ast);
                } catch (const std::exception& e) {
                    return std::string("Error: ") + e.what();
                }
                try {
                    v.run_code(c.main_chunk(), c.functions());
                } catch (const std::exception& e) {
                    std::string body = captured;
                    body += std::string("Error: ") + e.what();
                    return body;
                }
                trim_tail(captured);
                return captured.empty() ? std::string("Ready.") : captured;
            };

            if (is_assignment(src)) return run_statement();

            // Try as an expression. If it won't compile as one (PRINT, FOR, ...)
            // run it as a statement instead.
            Compiler ec;
            try {
                std::string src_nl = "LET __REPL_RESULT__ = " + src + "\n";
                Lexer lexer(src_nl);
                auto tokens = lexer.tokenize();
                Parser parser(std::move(tokens));
                setup_parser_modules(parser);
                auto ast = parser.parse();
                ec.compile(ast);
            } catch (...) {
                return run_statement();
            }
            try {
                v.run_code(ec.main_chunk(), ec.functions());
                auto& names = v.get_global_names();
                auto& globals = v.get_globals();
                auto it = names.find("__REPL_RESULT__");
                std::string val = (it != names.end() && it->second < globals.size())
                    ? globals[it->second].to_string() : std::string("NONE");
                trim_tail(captured);
                return captured.empty() ? val : (captured + "\n" + val);
            } catch (const std::exception& e) {
                return std::string("Error: ") + e.what();
            }
        };

        // Persistent storage for compiled programs: the running VM frames hold
        // pointers into a Compiler's chunk data, so every compile (initial +
        // each save-triggered recompile) must outlive the session.
        auto compiler_store = std::make_shared<std::vector<std::unique_ptr<Compiler>>>();

        // Recompile callback: re-read the file on save, hot-swap the running
        // main chunk for the freshly compiled one, merge updated function
        // bodies, and reposition execution to `line`.
        dap.on_recompile = [compiler_store, abs_filename](VM& v, const std::string& path, int line) -> bool {
            try {
                std::string source = read_file(path);
                Lexer lexer(source);
                auto tokens = lexer.tokenize();
                Parser parser(std::move(tokens));
                setup_parser_modules(parser, abs_filename);
                auto ast = parser.parse();
                auto comp = std::make_unique<Compiler>();
                comp->compile(ast, abs_filename);
                bool ok = v.debug_reload_main(comp->main_chunk(), comp->functions(),
                                              line > 0 ? line : 1);
                compiler_store->push_back(std::move(comp));  // keep chunk alive
                return ok;
            } catch (const std::exception& e) {
                if (v.debug && v.debug->dap)
                    v.debug->dap->send_output_message(
                        std::string("Recompile failed: ") + e.what() + "\n");
                return false;
            }
        };

        // Start DAP server
        dap.start(debug_port);

        // Wait for client to send "start"
        {
            std::unique_lock<std::mutex> lock(vm.debug->launch_mtx);
            vm.debug->launch_cv.wait(lock, [&] { return vm.debug->launch_ready; });
        }

        // Compile the program. The compiler must stay alive (the VM references
        // its chunk data), so it lives in compiler_store alongside every later
        // recompile.
        bool ok = false;
        try {
            std::string source = read_file(filename);
            Lexer lexer(source);
            auto tokens = lexer.tokenize();
            Parser parser(std::move(tokens));
            setup_parser_modules(parser, abs_filename);
            auto ast = parser.parse();
            auto compiler = std::make_unique<Compiler>();
            compiler->compile(ast, abs_filename);
            vm.load(compiler->main_chunk(), compiler->functions());
            compiler_store->push_back(std::move(compiler));
            ok = true;
        } catch (const std::exception& e) {
            dap.send_output_message(std::string("Compilation error: ") + e.what() + "\n");
        }

        // Signal compilation result to DAP thread
        {
            std::lock_guard<std::mutex> lock(vm.debug->launch_mtx);
            vm.debug->launch_success = ok;
        }
        vm.debug->launch_cv.notify_one();

        if (ok) {
            try {
                vm.run();
            } catch (const jdError& e) {
                // Ship the message first so exceptionInfoRequest (sent by the
                // client after the stopped event) has the details ready.
                dap.send_exception_message(e.what());
                const std::string err_file = vm.debug_current_file();
                dap.send_stopped_message("exception", e.line, err_file.empty() ? filename : err_file);
                dap.send_output_message(std::string("Runtime error: ") + e.what() + "\n");
                std::cerr << "\033[91mRuntime error:\033[0m " << e.what();
                if (e.line > 0) std::cerr << " at line " << e.line;
                std::cerr << std::endl;
                vm.debug->state = DebugState::PAUSED;
                vm.debug->pause(); // Let user inspect state
            } catch (const std::exception& e) {
                dap.send_output_message(std::string("Runtime error: ") + e.what() + "\n");
                dap.send_program_ended_message();
                std::cerr << "\033[91mRuntime error:\033[0m " << e.what() << std::endl;
            }
        } else {
            std::cerr << "\033[91mCompilation failed.\033[0m See debug output for details." << std::endl;
        }

#ifdef GFX
        gfx_shutdown();
#endif
        dap.stop();
        std::cerr << std::endl;
#ifdef _WIN32
        system("pause");
#else
        std::cerr << "Press Enter to exit..." << std::endl;
        std::cin.get();
#endif
        return ok ? 0 : 1;
    }

    // ── Normal file execution ───────────────────────────────────
    try {
        if (pcode_is_file(filename)) return run_pcode_program(filename);
        std::string source = read_file(filename);
        return run_source(source, timing);
    } catch (const jdError& e) {
        print_error(e.code, e.what(), e.line, e.file);
        return 1;
    } catch (const std::exception& e) {
        print_error(ErrCode::RUNTIME_ERROR, e.what());
        return 1;
    }

    return 0;
}
#else  // __EMSCRIPTEN__ - browser entry for the WASM IDE

#include <emscripten.h>
#include <streambuf>

#include "wasm_host.h"

// Ship raw stdout bytes straight to the page terminal. The page decodes them
// (UTF-8 where it is valid, Latin-1 for any other byte), so CHR$ high bytes
// and runes split over two writes both arrive. It also flushes immediately,
// so PRINT without a trailing newline (e.g. a prompt) shows up right away.
// ptr is passed as a plain number (uintptr_t), NOT const char*, so EM_JS does
// not try to UTF8-stringify it - we want the raw bytes.
EM_JS(void, jdb_term_write_bytes, (uintptr_t ptr, int len), {
    if (Module.jdbTermWrite) Module.jdbTermWrite(HEAPU8.slice(ptr, ptr + len));
});
static char g_term_last = '\n';   // the last byte the terminal got
struct TermBuf : std::streambuf {
    int overflow(int c) override {
        if (c != EOF) { char ch = (char)c; xsputn(&ch, 1); }
        return c;
    }
    std::streamsize xsputn(const char* s, std::streamsize n) override {
        if (n > 0) {
            g_term_last = s[n - 1];
            jdb_term_write_bytes((uintptr_t)s, (int)n);
        }
        return n;
    }
};

// Hands an error of a run to the page, which marks the line in the editor.
// line is 0 when it is not known; file is empty for the program itself.
EM_JS(void, jdb_report_error, (const char* message, int line, const char* file), {
    if (Module.jdbOnError) Module.jdbOnError(UTF8ToString(message), line, UTF8ToString(file));
});

// The page asked for the stop: one line that says where the program was, on a
// row of its own, with the colors and the cursor as at the start.
void wasm_print_break(const std::string& text) {
    std::cout << (g_term_last == '\n' ? "" : "\r\n")
              << "\033[0m\033[?25h" << text << "\r\n";
    std::cout.flush();
}

// The lexer, the parser and the compiler name the line in their text only:
// "Line 4: ..." or "... at line 4 ...", for a module with "name.jdb: " before
// it. 0 when there is none.
static int line_in_message(const std::string& msg) {
    size_t at = msg.find(": Line ");
    if (msg.compare(0, 5, "Line ") == 0) at = 5;
    else if (at != std::string::npos) at += 7;
    else {
        at = msg.find("at line ");
        if (at == std::string::npos) return 0;
        at += 8;
    }
    int line = 0;
    while (at < msg.size() && std::isdigit((unsigned char)msg[at]) && line < 10000000)
        line = line * 10 + (msg[at++] - '0');
    return line;
}

// One persistent VM for the whole page session, so state (vars, FUNCs, the
// SQLite handle, ...) survives across run / REPL calls - like the desktop REPL.
static VM* g_wasm_vm = nullptr;

// True while a run is on the stack, also while it has given the thread away.
static bool g_wasm_running = false;

// The VM jdb_abandon left as it was; what it opened is still there.
static VM* g_wasm_left = nullptr;

static void wasm_init_vm() {
    if (g_wasm_vm || g_wasm_left) {
        // What the program left open or playing outlives the VM otherwise.
#ifdef GFX
        sound_shutdown();
        extern void gfx_drop_events();
        gfx_drop_events();
#endif
#ifdef SQLITE
        extern void sql_close_all();
        sql_close_all();
#endif
#ifdef OPENGL
        extern void tape_reset(VM* who);
        tape_reset(g_wasm_vm ? g_wasm_vm : g_wasm_left);
#endif
        delete g_wasm_vm;
        g_wasm_vm = nullptr;
        g_wasm_left = nullptr;
    }
    g_wasm_vm = new VM();
    setup_dynamic_code(*g_wasm_vm);
    register_console_builtins(*g_wasm_vm, /*ansi_color=*/true);
    static char arg0[] = "jdbasic";
    static char* argv0[] = { arg0, nullptr };
    set_os_args(*g_wasm_vm, 1, argv0);
}

extern "C" {

// Run a chunk of jdBasic source on the persistent VM. Output goes to stdout,
// which Emscripten routes to Module.print -> xterm. Errors print in red.
// fresh: start with a new VM, without the variables, functions, TYPEs and
// open resources of the run before.
EMSCRIPTEN_KEEPALIVE
void jdb_run(const char* src, int fresh) {
    if (g_wasm_running) return;
    g_wasm_running = true;
    g_wasm_break = false;
    if (fresh || !g_wasm_vm) wasm_init_vm();
    try {
        run_on_vm(*g_wasm_vm, std::string(src ? src : ""));
    } catch (const jdError& e) {
        // A builtin that was in the middle of its work when the stop came may
        // fail on what it gets back; that is no error of the program.
        if (!g_wasm_break) {
            std::cout << "\033[31mError #" << (int)e.code << ": " << e.what();
            if (e.line > 0) {
                std::cout << " at line " << e.line;
                if (!e.file.empty()) std::cout << " of " << e.file;
            }
            std::cout << "\033[0m\r\n";
            std::cout.flush();
            jdb_report_error(e.what(), e.line > 0 ? e.line : line_in_message(e.what()), e.file.c_str());
        }
    } catch (const std::exception& e) {
        if (!g_wasm_break) {
            std::cout << "\033[31mError: " << e.what() << "\033[0m\r\n";
            std::cout.flush();
            jdb_report_error(e.what(), line_in_message(e.what()), "");
        }
    }
#ifdef GFX
    if (g_wasm_break) sound_shutdown();
#endif
#ifdef OPENGL
    opengl_shutdown();
#endif
    g_wasm_break = false;
    g_wasm_running = false;
#ifdef GFX
    // Close the graphics window/canvas when the program ends (a no-op if the
    // program never called SCREEN). Fires Module.onScreenClose on the page.
    gfx_shutdown();
#endif
}

// Syntax-highlighted listing with line-number gutter, identical to the
// console LIST native (main.cpp's register_console_builtins) so the browser
// REPL matches the desktop output. Uses "|" instead of U+2502 because the page
// terminal decodes bytes as Latin-1 (for CHR$), which would split a UTF-8 box
// glyph into garbage.
EMSCRIPTEN_KEEPALIVE
void jdb_list(const char* src) {
    if (!src || !*src) { std::cout << "No program loaded.\n"; std::cout.flush(); return; }
    auto& kw = keywords();
    auto& nv = native_names();
    auto upcase = [](std::string s) { std::transform(s.begin(), s.end(), s.begin(), ::toupper); return s; };
    auto wrap = [](const std::string& s, const char* code) -> std::string {
        return std::string("\x1b[") + code + "m" + s + "\x1b[0m";
    };
    std::istringstream ss(src);
    std::string line;
    std::string acc;
    int ln = 1;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        char gutter[16];
        std::snprintf(gutter, sizeof(gutter), "%4d", ln);
        std::string out = wrap(std::string(gutter) + " | ", "90");
        size_t i = 0;
        while (i < line.size()) {
            unsigned char c = (unsigned char)line[i];
            if (c == '"') {
                size_t st = i++;
                while (i < line.size() && line[i] != '"') ++i;
                if (i < line.size()) ++i;
                out += wrap(line.substr(st, i - st), "33");
            } else if (c == '\'') {
                out += wrap(line.substr(i), "32");
                break;
            } else if (std::isdigit(c)) {
                size_t st = i;
                while (i < line.size() && (std::isdigit((unsigned char)line[i]) || line[i] == '.')) ++i;
                out += wrap(line.substr(st, i - st), "93");
            } else if (std::isalpha(c) || c == '_') {
                size_t st = i;
                while (i < line.size() && (std::isalnum((unsigned char)line[i]) || line[i] == '_' || line[i] == '$')) ++i;
                std::string word = line.substr(st, i - st);
                std::string up = upcase(word);
                if (kw.find(up) != kw.end())      out += wrap(word, "95");
                else if (nv.find(up) != nv.end()) out += wrap(word, "96");
                else                              out += wrap(word, "96");
            } else {
                out += line[i];
                ++i;
            }
        }
        out += "\n";
        acc += out;
        ++ln;
    }
    std::cout << acc;
    std::cout.flush();
}

// Reads and compiles a program without running it. Answers "" when it is
// fine, else line, file (empty for the program itself) and message, each on
// a line of its own. Modules it imports are read from the current folder.
EMSCRIPTEN_KEEPALIVE
const char* jdb_check(const char* src) {
    static std::string answer;
    answer.clear();
    if (g_wasm_running) return answer.c_str();
    auto problem = [](int line, const std::string& file, const std::string& msg) {
        answer = std::to_string(line > 0 ? line : line_in_message(msg)) + "\n" + file + "\n" + msg;
    };
    try {
        const std::string code = std::string(src ? src : "") + "\n";
        Lexer lexer(code);
        auto tokens = lexer.tokenize();
        Parser parser(std::move(tokens));
        setup_parser_modules(parser);
        auto ast = parser.parse();
        Compiler compiler;
        compiler.compile(ast);
    } catch (const jdError& e) {
        problem(e.line, e.file, e.what());
    } catch (const std::exception& e) {
        problem(0, "", e.what());
    }
    return answer.c_str();
}

// The page calls this when jdb_run ended by a JavaScript error and not by its
// own return. The VM stands in the middle of an opcode, so it is left as it
// is and the next run gets a new one.
EMSCRIPTEN_KEEPALIVE
void jdb_abandon() {
    if (g_wasm_vm) g_wasm_left = g_wasm_vm;
    g_wasm_vm = nullptr;
    g_wasm_running = false;
    g_wasm_break = false;
}

// Drop all state and start fresh.
EMSCRIPTEN_KEEPALIVE
void jdb_reset() {
    if (g_wasm_running) return;
    wasm_init_vm();
    std::cout << "Ready.\r\n";
    std::cout.flush();
}

}  // extern "C"

int main() {
    static TermBuf term_buf;
    std::cout.rdbuf(&term_buf);   // PRINT / cout -> raw bytes -> xterm
    std::cerr.rdbuf(&term_buf);
    wasm_init_vm();
    std::cout << jdbasic_banner() << "\r\n";
    std::cout.flush();
    // Tell the page the runtime is ready to accept jdb_run calls.
    EM_ASM({ if (typeof Module !== 'undefined' && Module.onJdbReady) Module.onJdbReady(); });
    return 0;  // EXIT_RUNTIME=0 keeps the module alive for exported calls
}
#endif  // __EMSCRIPTEN__
