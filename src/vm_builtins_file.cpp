// VM builtins: files, directories, CSV and paths.

#include "vm_internal.h"
#include <cstring>
#include <cerrno>
#include <cmath>
#include "jdb_path.h"
#include "jdb_calendar.h"
#include <ctime>
#if defined(_WIN32) && !defined(JDB_LEAN)
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
#endif
#if defined(_WIN32)
#include <winioctl.h>
#include <cwchar>
#endif
#if !defined(_WIN32)
#include <sys/stat.h>
#include <utime.h>
#if !defined(JDB_MCU)
#include <sys/statvfs.h>
#endif
#if defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__GLIBC__)
#include <malloc.h>
#endif
#endif

// A directory opens and reads as nothing where open(2) accepts one, so a
// reader has to ask instead of answering an empty file.
static bool path_is_directory(const std::string& p) { return jdb_path::is_dir(p); }

#if defined(_WIN32)
// What a symbolic link or junction names, read from the entry itself without
// following it. kind tells a link from an entry that is no link and from one
// that could not be read; relative is set only for a symbolic link that
// carries SYMLINK_FLAG_RELATIVE (a junction always names an absolute path).
struct LinkTarget {
    enum Kind { NOT_LINK, LINK, UNREADABLE } kind = UNREADABLE;
    std::wstring target;
    bool relative = false;
    bool junction = false;
};

static LinkTarget link_target(const std::wstring& path) {
    LinkTarget out;
    HANDLE h = CreateFileW(path.c_str(), 0,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    alignas(8) static thread_local unsigned char buf[MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
    DWORD got = 0;
    BOOL ok = DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, nullptr, 0, buf, sizeof(buf), &got, nullptr);
    DWORD why = ok ? 0 : GetLastError();
    CloseHandle(h);
    if (!ok) {
        if (why == ERROR_NOT_A_REPARSE_POINT) out.kind = LinkTarget::NOT_LINK;
        return out;
    }
    // Header: tag (4), data length (2), reserved (2); then the substitute
    // name's offset and length (2 each), the print name's (2 each), and for
    // a symbolic link 4 bytes of flags before the names.
    if (got < 8) return out;
    DWORD tag;
    std::memcpy(&tag, buf, sizeof(tag));
    size_t names;
    if (tag == IO_REPARSE_TAG_SYMLINK) names = 20;
    else if (tag == IO_REPARSE_TAG_MOUNT_POINT) names = 16;
    else { out.kind = LinkTarget::NOT_LINK; return out; }
    if (names > got) return out;
    unsigned short off, len;
    std::memcpy(&off, buf + 8, sizeof(off));
    std::memcpy(&len, buf + 10, sizeof(len));
    if ((size_t)off + len > got - names || len == 0) return out;
    out.junction = (tag == IO_REPARSE_TAG_MOUNT_POINT);
    if (tag == IO_REPARSE_TAG_SYMLINK) {
        ULONG flags;
        std::memcpy(&flags, buf + 16, sizeof(flags));
        out.relative = (flags & 0x1) != 0;  // SYMLINK_FLAG_RELATIVE
    }
    out.target.assign(len / sizeof(wchar_t), L'\0');
    std::memcpy(&out.target[0], buf + names + off, out.target.size() * sizeof(wchar_t));
    out.kind = LinkTarget::LINK;
    return out;
}

static std::wstring full_path_of(const std::wstring& p) {
    DWORD need = GetFullPathNameW(p.c_str(), 0, nullptr, nullptr);
    if (need == 0) return L"";
    std::wstring out(need, L'\0');
    DWORD got = GetFullPathNameW(p.c_str(), need, &out[0], nullptr);
    if (got == 0 || got >= need) return L"";
    out.resize(got);
    return out;
}

// The components of a path below its root, with . dropped and .. taken
// back, split at either slash; nothing on disk is asked.
static std::vector<std::wstring> path_parts(const std::wstring& rest) {
    std::vector<std::wstring> parts;
    size_t from = 0;
    while (from <= rest.size()) {
        size_t to = rest.find_first_of(L"\\/", from);
        if (to == std::wstring::npos) to = rest.size();
        std::wstring part = rest.substr(from, to - from);
        if (part == L"..") { if (!parts.empty()) parts.pop_back(); }
        else if (!part.empty() && part != L".") parts.push_back(part);
        from = to + 1;
    }
    return parts;
}

enum class PathPlace { LOCAL, REMOTE, UNKNOWN };

// Where a path leads: onto another machine (a share such as \\host\share,
// \??\UNC\host\share, \Device\Mup\..., or a drive mapped to one), onto this
// one, or somewhere that cannot be told. Every directory on the way and the
// entry itself are looked at from the root down, through \\?\ so that no
// name is rewritten and no length limit applies; a symbolic link among them
// is replaced by its target, which is looked at the same way, and a
// junction has its target looked at by itself. The links are read, never
// followed, so nothing here contacts another host. A name that does not
// exist ends the walk on this machine; one that cannot be read, a link that
// cannot be read, a root of another form and a chain longer than 32 links
// cannot be told.
static PathPlace path_place(std::wstring p, int hops) {
    for (;;) {
        if (hops > 32) return PathPlace::UNKNOWN;
        for (auto& ch : p) if (ch == L'/') ch = L'\\';
        auto begins = [&](const wchar_t* pre, size_t at) {
            size_t n = wcslen(pre);
            return p.size() >= at + n && _wcsnicmp(p.c_str() + at, pre, n) == 0;
        };
        size_t at = 0;
        if (begins(L"\\??\\", 0) || begins(L"\\\\?\\", 0) || begins(L"\\\\.\\", 0)) at = 4;
        else if (begins(L"\\GLOBAL??\\", 0)) at = 10;
        if (begins(L"UNC\\", at) || begins(L"\\\\", at) || begins(L"\\Device\\Mup\\", at))
            return PathPlace::REMOTE;
        if (at) p.erase(0, at);
        // The root: a drive (C:\) or a volume without a letter (Volume{guid}\).
        std::wstring root;
        if (p.size() >= 2 && p[1] == L':') {
            root = p.substr(0, 2) + L"\\";
            p.erase(0, 2);
        } else if (begins(L"Volume{", 0)) {
            size_t end = p.find(L'\\');
            root = (end == std::wstring::npos ? p : p.substr(0, end)) + L"\\";
            p.erase(0, end == std::wstring::npos ? p.size() : end);
        } else {
            return PathPlace::UNKNOWN;
        }
        std::wstring api_root = (root[1] == L':') ? root : L"\\\\?\\" + root;
        if (GetDriveTypeW(api_root.c_str()) == DRIVE_REMOTE) return PathPlace::REMOTE;
        std::vector<std::wstring> parts = path_parts(p);
        std::wstring here = root;
        bool replaced = false;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i > 0) here += L"\\";
            here += parts[i];
            std::wstring api = L"\\\\?\\" + here;
            DWORD attrs = GetFileAttributesW(api.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES) {
                DWORD why = GetLastError();
                return (why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND)
                    ? PathPlace::LOCAL : PathPlace::UNKNOWN;
            }
            if (!(attrs & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            LinkTarget link = link_target(api);
            if (link.kind == LinkTarget::UNREADABLE) return PathPlace::UNKNOWN;
            if (link.kind == LinkTarget::NOT_LINK) continue;
            const std::wstring& target = link.target;
            // A junction stays in the path as opened: what lies below it, and
            // a relative link there, is reached through its name, so only its
            // target is looked at, by itself.
            if (link.junction) {
                PathPlace behind = path_place(target, hops + 1);
                if (behind != PathPlace::LOCAL) return behind;
                continue;
            }
            std::wstring after;
            for (size_t j = i + 1; j < parts.size(); ++j) after += L"\\" + parts[j];
            if (!link.relative) {
                p = target + after;
            } else if (target[0] == L'\\' || target[0] == L'/') {
                p = root.substr(0, root.size() - 1) + target + after;
            } else {
                size_t slash = here.find_last_of(L'\\');
                p = here.substr(0, slash) + L"\\" + target + after;
            }
            ++hops;
            replaced = true;
            break;
        }
        if (!replaced) return PathPlace::LOCAL;
    }
}

// Whether the extended listing may follow a listed link. On this machine:
// when everything it leads through stays here. In a directory that lies on
// another machine, which the caller asked to contact: only a junction, which
// that server resolves itself; a symbolic link there is not followed. A
// link that leads elsewhere, or whose place cannot be told, keeps its own
// data: following it would contact that host, with the user's credentials,
// from a plain listing.
static bool link_may_be_followed(const std::string& path) {
    int n = MultiByteToWideChar(CP_ACP, 0, path.c_str(), -1, nullptr, 0);
    if (n <= 0) return false;
    std::wstring wide(n, L'\0');
    MultiByteToWideChar(CP_ACP, 0, path.c_str(), -1, &wide[0], n);
    wide.resize(n - 1);
    std::wstring full = full_path_of(wide);
    if (full.empty()) return false;
    size_t slash = full.find_last_of(L"\\/");
    if (slash != std::wstring::npos &&
        path_place(full.substr(0, slash + 1), 0) == PathPlace::REMOTE) {
        std::wstring api;
        if (full.rfind(L"\\\\?\\", 0) == 0 || full.rfind(L"\\\\.\\", 0) == 0) api = full;
        else if (full.rfind(L"\\\\", 0) == 0) api = L"\\\\?\\UNC\\" + full.substr(2);
        else api = L"\\\\?\\" + full;
        LinkTarget link = link_target(api);
        return link.kind == LinkTarget::NOT_LINK ||
               (link.kind == LinkTarget::LINK && link.junction);
    }
    return path_place(full, 0) == PathPlace::LOCAL;
}
#endif

// The current directory, however long: the buffer is sized by asking first.
static std::string current_dir() {
#if defined(_WIN32)
    DWORD need = GetCurrentDirectoryA(0, nullptr);
    if (need == 0) return std::string();
    std::string s(need, '\0');
    DWORD got = GetCurrentDirectoryA(need, &s[0]);
    s.resize(got < need ? got : 0);
    return s;
#else
    std::vector<char> buf(4096);
    while (!getcwd(buf.data(), buf.size())) {
        if (errno != ERANGE || buf.size() > (1u << 20)) return std::string();
        buf.resize(buf.size() * 2);
    }
    return std::string(buf.data());
#endif
}

// Skips a UTF-8 byte order mark at the start of a stream.
static void skip_utf8_bom(std::istream& f) {
    char b[3] = { 0, 0, 0 };
    f.read(b, 3);
    if (f.gcount() == 3 && (unsigned char)b[0] == 0xEF &&
        (unsigned char)b[1] == 0xBB && (unsigned char)b[2] == 0xBF) return;
    f.clear();
    f.seekg(0);
}

// One CSV record as in RFC 4180: a field that starts with a quote runs to
// the closing quote, may hold the delimiter and line breaks, and writes a
// quote as "". Outside quotes the CR of a CR+LF is not data. Answers false
// at the end of the stream.
static bool read_csv_record(std::istream& f, const std::string& delim,
                            std::vector<std::string>& cells) {
    cells.clear();
    std::string line;
    if (!std::getline(f, line)) return false;
    const std::string sep = delim.empty() ? std::string(",") : delim;
    std::string cell;
    bool in_quotes = false;
    bool at_start = true;
    size_t i = 0;
    while (true) {
        if (i >= line.size()) {
            if (!in_quotes) break;
            if (!std::getline(f, line)) break;
            cell += '\n';
            i = 0;
            continue;
        }
        char c = line[i];
        if (in_quotes) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') { cell += '"'; i += 2; }
                else { in_quotes = false; i++; }
            } else {
                cell += c;
                i++;
            }
        } else if (c == '\r' && i + 1 == line.size()) {
            i++;
        } else if (at_start && c == '"') {
            in_quotes = true;
            at_start = false;
            i++;
        } else if (line.compare(i, sep.size(), sep) == 0) {
            cells.push_back(cell);
            cell.clear();
            at_start = true;
            i += sep.size();
        } else {
            cell += c;
            at_start = false;
            i++;
        }
    }
    cells.push_back(cell);
    return true;
}

void VM::register_file_builtins() {
    // ── File I/O ─────────────────────────────────────────────

    register_native("TXTREADER$", 1, 2, [](const std::vector<Value>& args) -> Value {
        std::string fname = args[0].as_string()->data;
        std::string encoding = (args.size() >= 2) ? args[1].as_string()->data : std::string();
        if (path_is_directory(fname))
            throw std::runtime_error("Cannot open file: " + fname + " is a directory");
        std::ifstream f(fname, std::ios::binary);
        if (!f) throw std::runtime_error("Cannot open file: " + fname);
        std::ostringstream ss;
        ss << f.rdbuf();
        return Value::make_string(jdb_enc::decode_to_utf8(ss.str(), encoding));
    });

    register_native("TXTENCODING$", 1, 1, [](const std::vector<Value>& args) -> Value {
        std::string fname = args[0].as_string()->data;
        if (path_is_directory(fname))
            throw std::runtime_error("Cannot open file: " + fname + " is a directory");
        std::ifstream f(fname, std::ios::binary);
        if (!f) throw std::runtime_error("Cannot open file: " + fname);
        std::ostringstream ss;
        ss << f.rdbuf();
        return Value::make_string(jdb_enc::detect_encoding(ss.str()));
    });

    register_native("TXTWRITER", 2, 4, [](const std::vector<Value>& args) -> Value {
        std::string fname = args[0].as_string()->data;
        std::string content = args[1].as_string()->data;
        bool append = (args.size() >= 3) ? args[2].to_bool() : false;
        std::string encoding = (args.size() >= 4) ? args[3].as_string()->data : std::string();
        std::string out = jdb_enc::encode_from_utf8(content, encoding,
                                                    !append || !jdb_enc::file_has_bytes(fname));
        // Binary mode to match native jdb_txtwriter - avoids \r\n translation
        // so FILE.SIZE returns the same byte count in both runtimes.
        std::ios::openmode mode = std::ios::out | std::ios::binary |
                                   (append ? std::ios::app : std::ios::trunc);
        std::ofstream f(fname, mode);
        if (!f) throw std::runtime_error("Cannot write file: " + fname);
        f.write(out.data(), out.size());
        f.close();
        if (!f) throw std::runtime_error("Cannot write file: " + fname);
        return Value::make_none();
    });

    register_native("BINREADER$", 1, -1, [](const std::vector<Value>& args) -> Value {
        std::string fname = args[0].as_string()->data;
        if (path_is_directory(fname))
            throw std::runtime_error("Cannot open file: " + fname + " is a directory");
        std::ifstream f(fname, std::ios::binary | std::ios::ate);
        if (!f) throw std::runtime_error("Cannot open file: " + fname);
        size_t sz = f.tellg();
        f.seekg(0);
        std::string data(sz, '\0');
        f.read(&data[0], sz);
        return Value::make_string(data);
    });

    register_native("BINWRITER", 2, 2, [](const std::vector<Value>& args) -> Value {
        std::string fname = args[0].as_string()->data;
        std::string data = args[1].as_string()->data;
        std::ofstream f(fname, std::ios::binary);
        if (!f) throw std::runtime_error("Cannot write file: " + fname);
        f.write(data.c_str(), data.size());
        f.close();
        if (!f) throw std::runtime_error("Cannot write file: " + fname);
        return Value::make_none();
    });

    // Text extraction from PDF files (uncompressed, FlateDecode, ASCIIHex/85
    // streams). Encrypted PDFs and image-only pages yield what is decodable.
    // Simple PDFs carry WinAnsi (cp1252) string bytes, so a non-UTF-8 extract
    // is re-decoded as cp1252 to keep umlauts intact.
    register_native("PDF.TEXT$", 1, -1, [](const std::vector<Value>& args) -> Value {
        std::string fname = args[0].as_string()->data;
        if (path_is_directory(fname))
            throw std::runtime_error("Cannot open file: " + fname + " is a directory");
        std::ifstream probe(fname, std::ios::binary);
        if (!probe) throw std::runtime_error("Cannot open file: " + fname);
        probe.close();
        std::string txt = pdf_extract::extract_text(fname);
        auto valid_utf8 = [](const std::string& s) {
            size_t i = 0;
            while (i < s.size()) {
                unsigned char c = s[i];
                size_t need;
                if (c < 0x80) need = 0;
                else if ((c >> 5) == 0x6) need = 1;
                else if ((c >> 4) == 0xE) need = 2;
                else if ((c >> 3) == 0x1E) need = 3;
                else return false;
                if (need > 0 && i + need >= s.size()) return false;
                for (size_t k = 1; k <= need; k++)
                    if ((static_cast<unsigned char>(s[i + k]) >> 6) != 0x2) return false;
                i += need + 1;
            }
            return true;
        };
        if (!valid_utf8(txt)) txt = jdb_enc::decode_to_utf8(txt, "cp1252");
        std::string clean;
        clean.reserve(txt.size());
        for (unsigned char c : txt) {
            if (c >= 0x20 || c == '\n' || c == '\t') clean += static_cast<char>(c);
        }
        return Value::make_string(clean);
    });

    // "YYYY-MM-DD[ HH:MM:SS]", "YYYY-MM-DDTHH:MM:SS" or "DD.MM.YYYY" →
    // local epoch. Two-digit years are rejected as ambiguous.
    auto parse_csv_date = [](const std::string& s, double& out_epoch) -> bool {
        int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
        int m = std::sscanf(s.c_str(), "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &se);
        if (m < 3) m = std::sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se);
        if (m < 3) {
            h = mi = se = 0;
            m = std::sscanf(s.c_str(), "%d.%d.%d", &d, &mo, &y);
            if (m < 3) return false;
        }
        if (y < 100 || mo < 1 || mo > 12 || d < 1 || d > 31) return false;
        std::tm tm = {};
        tm.tm_year = y - 1900; tm.tm_mon = mo - 1; tm.tm_mday = d;
        tm.tm_hour = h; tm.tm_min = mi; tm.tm_sec = se; tm.tm_isdst = -1;
        std::time_t t = std::mktime(&tm);
        if (t == (std::time_t)-1) {
            // Outside the CRT's range (pre-1970 on Windows) - UTC civil epoch.
            out_epoch = (double)(jdb_cal::days_from_civil(y, mo, d) * 86400 +
                                 h * 3600 + mi * 60 + se);
            return true;
        }
        out_epoch = static_cast<double>(t);
        return true;
    };

    // std::stod, except that a subnormal result is returned. Throws on no
    // number, on overflow and on a value that underflows to zero.
    auto parse_csv_double = [](const std::string& cell, size_t* used) -> double {
        char* end = nullptr;
        errno = 0;
        double d = std::strtod(cell.c_str(), &end);
        if (end == cell.c_str()) throw std::invalid_argument(cell);
        if (errno == ERANGE && (d == 0.0 || std::isinf(d))) throw std::out_of_range(cell);
        *used = (size_t)(end - cell.c_str());
        return d;
    };

    // One CSV cell → Value, honoring a per-column target type. Type names
    // follow the AS declaration types: AUTO (infer int → double → string),
    // STRING, INTEGER, DOUBLE, DATE, BOOLEAN.
    auto csv_cell_value = [parse_csv_date, parse_csv_double](const std::string& raw, const std::string& want) -> Value {
        if (want == "STRING") return Value::make_string(raw);
        // A number column reads the cell without the blanks around it, as
        // inference does.
        std::string cell = raw;
        if (want == "INTEGER" || want == "DOUBLE") {
            size_t from = raw.find_first_not_of(" \t");
            size_t to = raw.find_last_not_of(" \t");
            cell = (from == std::string::npos) ? std::string() : raw.substr(from, to - from + 1);
        }
        if (want == "INTEGER") {
            // A cell that is no number reads as 0. nan and inf are no numbers
            // here; of all the spellings strtod takes only theirs hold an n.
            char* end = nullptr;
            double d = std::strtod(cell.c_str(), &end);
            if (end == cell.c_str() || (size_t)(end - cell.c_str()) != cell.size() ||
                cell.find_first_of("nN") != std::string::npos)
                return Value::make_i64(0);
            // A whole number keeps all 64 bits, with or without a fraction
            // after it; other spellings go through double. A number beyond
            // the 64-bit range, 1e400 included, throws std::out_of_range for
            // the caller, which knows the cell's place.
            try {
                size_t np;
                int64_t iv = std::stoll(cell, &np);
                if (np == cell.size()) return Value::make_i64(iv);
                if (cell[np] == '.' && cell.find_first_not_of("0123456789", np + 1) == std::string::npos)
                    return Value::make_i64(iv);
            } catch (const std::out_of_range&) {
                // Digits beyond 64 bits; with an exponent the value may still fit.
                if (cell.find_first_of("eE") == std::string::npos) throw;
            } catch (...) {}
            if (d >= 9223372036854775808.0 || d < -9223372036854775808.0)
                throw std::out_of_range(cell);
            return Value::make_i64((int64_t)d);
        }
        if (want == "DOUBLE") {
            try {
                size_t np;
                double d = parse_csv_double(cell, &np);
                if (np == cell.size()) return Value::make_f64(d);
            } catch (...) {}
            return Value::make_f64(0.0);
        }
        if (want == "DATE") {
            double ep;
            if (parse_csv_date(cell, ep)) return Value::make_date(ep);
            return Value::make_date(0);
        }
        if (want == "BOOLEAN") {
            std::string lo = cell;
            for (auto& c : lo) c = (char)std::tolower((unsigned char)c);
            return Value::make_bool(lo == "1" || lo == "true" || lo == "yes");
        }
        // AUTO / unknown type name: infer. A number may stand between blanks
        // (spaces and tabs) and is written in decimal: digits, a sign, a
        // point and an exponent. Hexadecimal, nan and inf hold other
        // characters and stay text, as does every cell that is no number,
        // with its blanks.
        size_t from = cell.find_first_not_of(" \t");
        size_t to = cell.find_last_not_of(" \t");
        const std::string num = (from == std::string::npos) ? std::string() : cell.substr(from, to - from + 1);
        if (num.find_first_not_of("0123456789+-.eE") == std::string::npos) {
            try {
                size_t np;
                int64_t iv = std::stoll(num, &np);
                if (np == num.size()) return Value::make_i64(iv);
                double dv = parse_csv_double(num, &np);
                if (np == num.size()) return Value::make_f64(dv);
            } catch (...) {}
        }
        return Value::make_string(cell);
    };

    register_native("CSVREADER", 1, -1, [csv_cell_value](const std::vector<Value>& args) -> Value {
        std::string fname = args[0].as_string()->data;
        std::string delim = (args.size() >= 2) ? args[1].as_string()->data : ",";
        bool has_header = (args.size() >= 3) ? args[2].to_bool() : false;
        // Optional per-column target types; columns beyond the list infer.
        std::vector<std::string> col_types;
        if (args.size() >= 4 && args[3].type == ValueType::ARRAY) {
            for (auto& t : args[3].as_array()->elements) {
                std::string u = t.to_string();
                for (auto& c : u) c = (char)std::toupper((unsigned char)c);
                col_types.push_back(u);
            }
        }
        if (path_is_directory(fname))
            throw std::runtime_error("Cannot open file: " + fname + " is a directory");
        std::ifstream f(fname, std::ios::binary);
        if (!f) throw std::runtime_error("Cannot open file: " + fname);
        skip_utf8_bom(f);
        Value result = Value::make_array();
        std::vector<std::string> cells;
        bool first = true;
        static const std::string kAuto = "AUTO";
        // Records read so far, the header among them: the row a cell is named by.
        size_t record = 0;
        while (read_csv_record(f, delim, cells)) {
            record++;
            if (first && has_header) { first = false; continue; }
            first = false;
            Value row = Value::make_array();
            for (size_t col = 0; col < cells.size(); col++) {
                const std::string& want = (col < col_types.size()) ? col_types[col] : kAuto;
                try {
                    row.as_array()->elements.push_back(csv_cell_value(cells[col], want));
                } catch (const std::out_of_range&) {
                    throw std::runtime_error("row " + std::to_string(record) + ", column " +
                        std::to_string(col + 1) + ": " + cells[col] + " is outside the INTEGER range");
                }
            }
            result.as_array()->elements.push_back(std::move(row));
        }
        return result;
    });

    // Header row as a string array (CSVREADER discards it on skip).
    register_native("CSVHEADER", 1, -1, [](const std::vector<Value>& args) -> Value {
        std::string fname = args[0].as_string()->data;
        std::string delim = (args.size() >= 2) ? args[1].as_string()->data : ",";
        if (path_is_directory(fname))
            throw std::runtime_error("Cannot open file: " + fname + " is a directory");
        std::ifstream f(fname, std::ios::binary);
        if (!f) throw std::runtime_error("Cannot open file: " + fname);
        skip_utf8_bom(f);
        Value r = Value::make_array();
        std::vector<std::string> cells;
        if (!read_csv_record(f, delim, cells)) return r;
        for (auto& cell : cells) r.as_array()->elements.push_back(Value::make_string(cell));
        return r;
    });

    register_native("CSVWRITER", [](const std::vector<Value>& args) -> Value {
        std::string fname = args[0].as_string()->data;
        auto* data = args[1].as_array();
        std::string delim = (args.size() >= 3) ? args[2].as_string()->data : ",";
        // Significant digits for a non-integer number; 0 is the 6 of to_string.
        int digits = (args.size() >= 5) ? (int)args[4].to_int() : 0;
        if (digits < 0) digits = 0;
        if (digits > 17) digits = 17;
        // Binary, so the line breaks inside a field reach the file unchanged.
        std::ofstream f(fname, std::ios::binary);
        if (!f) throw std::runtime_error("Cannot write file: " + fname);
#if defined(_WIN32)
        const char* eol = "\r\n";
#else
        const char* eol = "\n";
#endif
        // A text field quoted as RFC 4180 asks when it holds the delimiter,
        // a quote or a line break; a quote inside becomes "".
        auto field = [&delim](const std::string& s) {
            if (s.find(delim) == std::string::npos && s.find_first_of("\"\r\n") == std::string::npos)
                return s;
            std::string q = "\"";
            for (char c : s) { if (c == '"') q += '"'; q += c; }
            return q + "\"";
        };
        auto number = [digits](const Value& v) {
            bool fractional = v.type == ValueType::FLOAT64 || v.type == ValueType::FLOAT32 ||
                              v.type == ValueType::FLOAT16;
            if (digits == 0 || !fractional) return v.to_string();
            char buf[40];
            snprintf(buf, sizeof buf, "%.*g", digits, v.to_double());
            return std::string(buf);
        };
        // Optional header array
        if (args.size() >= 4 && args[3].type == ValueType::ARRAY) {
            auto* hdr = args[3].as_array();
            for (size_t i = 0; i < hdr->elements.size(); i++) {
                if (i > 0) f << delim;
                f << field(hdr->elements[i].to_string());
            }
            f << eol;
        }
        // Data rows
        for (auto& row : data->elements) {
            if (row.type == ValueType::ARRAY) {
                for (size_t i = 0; i < row.as_array()->elements.size(); i++) {
                    if (i > 0) f << delim;
                    auto& cell = row.as_array()->elements[i];
                    if (cell.type == ValueType::STRING) {
                        f << field(cell.as_string()->data);
                    } else {
                        f << number(cell);
                    }
                }
            } else {
                f << number(row);
            }
            f << eol;
        }
        f.close();
        if (!f) throw std::runtime_error("Cannot write file: " + fname);
        return Value::make_none();
    });

    // ── Filesystem ────────────────────────────────────────────

    register_native("DIR$", [](const std::vector<Value>& args) -> Value {
        std::string pattern = (args.size() >= 1) ? args[0].as_string()->data : "*";
        bool extended = (args.size() >= 2) ? args[1].to_bool() : false;
        Value result = Value::make_array();
#if defined(_WIN32)
        // A name that is a directory lists that directory, the same as it
        // does on the other platforms. Without this the call answers with
        // the directory's own entry, which is a different question than
        // the one anybody asks.
        if (!pattern.empty() && pattern.find_first_of("*?") == std::string::npos) {
            DWORD at = GetFileAttributesA(pattern.c_str());
            if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY)) {
                char last = pattern[pattern.size() - 1];
                if (last != '\\' && last != '/') pattern += "\\";
                pattern += "*";
            }
        }
        // The directory part of the pattern, separator included: with a name
        // from the listing it is the path of that entry.
        std::string dir_prefix;
        size_t dir_cut = pattern.find_last_of("\\/:");
        if (dir_cut != std::string::npos) dir_prefix = pattern.substr(0, dir_cut + 1);
        WIN32_FIND_DATAA fd;
        HANDLE hFind = FindFirstFileA(pattern.c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                std::string name(fd.cFileName);
                if (name == "." || name == "..") continue;
                if (!extended) {
                    result.as_array()->elements.push_back(Value::make_string(name));
                } else {
                    Value row = Value::make_array();
                    row.as_array()->elements.push_back(Value::make_string(name));
                    int64_t size = ((int64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
                    DWORD attrs = fd.dwFileAttributes;
                    FILETIME changed = fd.ftLastWriteTime;
                    // The listing answers for a link itself. Opening the name
                    // follows the link, so the row takes size, date and
                    // attributes from the target; a link whose target is gone,
                    // lies on another machine or cannot be told keeps its own
                    // and is a LINK, also when it was made for a directory.
                    bool own_data = false;
                    if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) && !link_may_be_followed(dir_prefix + name)) {
                        own_data = true;
                    } else if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
                        HANDLE target = CreateFileA((dir_prefix + name).c_str(), 0,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                        if (target != INVALID_HANDLE_VALUE) {
                            BY_HANDLE_FILE_INFORMATION info;
                            if (GetFileInformationByHandle(target, &info)) {
                                size = ((int64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
                                changed = info.ftLastWriteTime;
                                attrs = info.dwFileAttributes | FILE_ATTRIBUTE_REPARSE_POINT;
                            }
                            CloseHandle(target);
                        } else {
                            DWORD why = GetLastError();
                            own_data = why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND;
                        }
                    }
                    row.as_array()->elements.push_back(Value::make_i64(size));
                    std::string type = own_data ? "LINK" :
                                       (attrs & FILE_ATTRIBUTE_DIRECTORY) ? "DIR" :
                                       (attrs & FILE_ATTRIBUTE_REPARSE_POINT) ? "LINK" : "FILE";
                    row.as_array()->elements.push_back(Value::make_string(type));
                    SYSTEMTIME utc, st; FileTimeToSystemTime(&changed, &utc);
                    SystemTimeToTzSpecificLocalTime(nullptr, &utc, &st);
                    char dt[32]; snprintf(dt, sizeof(dt), "%04d-%02d-%02d %02d:%02d:%02d",
                        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
                    row.as_array()->elements.push_back(Value::make_string(dt));
                    std::string attr;
                    if (attrs & FILE_ATTRIBUTE_READONLY) attr += "R";
                    if (!(attrs & FILE_ATTRIBUTE_READONLY)) attr += "W";
                    if (attrs & FILE_ATTRIBUTE_HIDDEN) attr += "H";
                    row.as_array()->elements.push_back(Value::make_string(attr));
                    result.as_array()->elements.push_back(std::move(row));
                }
            } while (FindNextFileA(hFind, &fd));
            FindClose(hFind);
        }
#else
        // POSIX: opendir + readdir + stat, lstat to spot links. Pattern-matching uses fnmatch on
        // the basename. If the pattern has no slash and no glob chars, treat
        // it as a directory listing of the cwd.
#ifdef ESP32
        // IDF builds FATFS with FF_FS_RPATH 0, so there is no working
        // directory to be relative to and a bare listing starts at the
        // root. Everywhere else "." is the cwd, as it should be.
        std::string dir_part = "/", base_pat = pattern;
#else
        std::string dir_part = ".", base_pat = pattern;
#endif
        // A name that is a directory lists that directory. Splitting it at
        // the last slash instead would look for a file called "sd" in the
        // root, find nothing, and report an empty listing - which reads as
        // "the directory is empty" rather than "you meant something else".
        struct stat dst;
        if (!pattern.empty() && pattern.find_first_of("*?") == std::string::npos &&
            stat(pattern.c_str(), &dst) == 0 && S_ISDIR(dst.st_mode)) {
            dir_part = pattern;
            base_pat = "*";
        } else {
            size_t sl = pattern.find_last_of('/');
            if (sl != std::string::npos) {
                // a leading slash alone names the root directory
                dir_part = pattern.substr(0, sl == 0 ? 1 : sl);
                base_pat = pattern.substr(sl + 1);
            }
            if (base_pat.empty()) base_pat = "*";
        }
        DIR* d = opendir(dir_part.c_str());
        if (d) {
            struct dirent* de;
            while ((de = readdir(d))) {
                std::string name = de->d_name;
                if (name == "." || name == "..") continue;
                if (fnmatch(base_pat.c_str(), name.c_str(), 0) != 0) continue;
                if (!extended) {
                    result.as_array()->elements.push_back(Value::make_string(name));
                } else {
                    Value row = Value::make_array();
                    row.as_array()->elements.push_back(Value::make_string(name));
                    std::string full = dir_part + "/" + name;
                    struct stat st; int64_t size = 0;
                    std::string type = "FILE", attr = "W";
                    char dt[32] = "";
                    // stat answers for the target, lstat for the entry itself:
                    // a link takes size, date and attributes from its target.
                    bool known = stat(full.c_str(), &st) == 0;
                    if (known) {
                        if (S_ISDIR(st.st_mode)) type = "DIR";
#ifndef JDB_MCU
                        struct stat lst;
                        if (type != "DIR" && lstat(full.c_str(), &lst) == 0 && S_ISLNK(lst.st_mode))
                            type = "LINK";
#endif
                    }
#ifndef JDB_MCU
                    // A link whose target is gone has only itself to answer for.
                    else if (lstat(full.c_str(), &st) == 0 && S_ISLNK(st.st_mode)) {
                        known = true;
                        type = "LINK";
                    }
#endif
                    if (known) {
                        size = (int64_t)st.st_size;
                        if ((st.st_mode & S_IWUSR) == 0) attr = "R";
                        struct tm tmbuf{};
                        struct tm* tmv = jdb_cal::local_tm(st.st_mtime, tmbuf) ? &tmbuf : nullptr;
                        if (tmv) snprintf(dt, sizeof(dt), "%04d-%02d-%02d %02d:%02d:%02d",
                            tmv->tm_year + 1900, tmv->tm_mon + 1, tmv->tm_mday,
                            tmv->tm_hour, tmv->tm_min, tmv->tm_sec);
                    }
                    row.as_array()->elements.push_back(Value::make_i64(size));
                    row.as_array()->elements.push_back(Value::make_string(type));
                    row.as_array()->elements.push_back(Value::make_string(dt));
                    row.as_array()->elements.push_back(Value::make_string(attr));
                    result.as_array()->elements.push_back(std::move(row));
                }
            }
            closedir(d);
        }
#endif
        return result;
    });

    register_native("DIR", [this](const std::vector<Value>& args) -> Value {
        std::string pattern = (args.size() >= 1) ? args[0].as_string()->data : "*";
        Value files = call_function("DIR$", {Value::make_string(pattern), Value::make_bool(true)});
        auto* arr = files.as_array();
        for (auto& row : arr->elements) {
            if (row.type != ValueType::ARRAY) continue;
            auto* r = row.as_array();
            std::string type = (r->elements.size() > 2) ? r->elements[2].to_string() : "";
            std::string name = r->elements[0].to_string();
            std::string size_s = (r->elements.size() > 1) ? r->elements[1].to_string() : "";
            std::string date_s = (r->elements.size() > 3) ? r->elements[3].to_string() : "";
#ifdef JDB_MCU
            // The board has no clock worth printing and forty columns to
            // spend: name, a tab, the size.
            if (type == "DIR") {
                emit(name + "\t<DIR>\n");
            } else {
                emit(name + "\t" + size_s + "\n");
            }
#else
            if (type == "DIR") {
                emit(date_s + "    <DIR>          " + name + "\n");
            } else {
                char buf[16]; snprintf(buf, sizeof(buf), "%12s", size_s.c_str());
                emit(date_s + " " + std::string(buf) + " " + name + "\n");
            }
#endif
        }
        emit("  " + std::to_string(arr->elements.size()) + " item(s)\n");
        return Value::make_none();
    });

    register_native("CD", 0, 1, [](const std::vector<Value>& args) -> Value {
        if (args.empty()) {
            // CD without args: just return current dir (no print in script mode)
            return Value::make_string(current_dir());
        }
        std::string path = TextArg(args[0]).get();
        if (path.empty()) {
            throw jdError(ErrCode::RUNTIME_ERROR, "CD: empty path");
        }
#if defined(_WIN32)
        if (!SetCurrentDirectoryA(path.c_str()))
            throw jdError(ErrCode::FILE_NOT_FOUND, "Cannot change to directory: " + path);
        return Value::make_string(current_dir());
#else
        if (chdir(path.c_str()) != 0)
            throw jdError(ErrCode::FILE_NOT_FOUND, "Cannot change to directory: " + path);
        return Value::make_string(current_dir());
#endif
    });

    register_native("PWD", 0, 0, [](const std::vector<Value>& args) -> Value {
        (void)args;
        return Value::make_string(current_dir());
    });

    // MKDIR creates every missing parent too, like mkdir -p.
    register_native("MKDIR", [](const std::vector<Value>& args) -> Value {
        std::string path = args[0].as_string()->data;
        std::string part;
        for (size_t i = 0; i <= path.size(); i++) {
            bool sep = i == path.size() || path[i] == '/' || path[i] == '\\';
            if (sep && !part.empty() && !(part.size() == 2 && part[1] == ':')) {
#if defined(_WIN32)
                CreateDirectoryA(part.c_str(), NULL);
#else
                mkdir(part.c_str(), 0755);
#endif
            }
            if (i < path.size()) part += path[i];
        }
        struct stat st;
        if (stat(path.c_str(), &st) != 0 || !(st.st_mode & S_IFDIR))
            throw std::runtime_error("Cannot create directory: " + path);
        return Value::make_none();
    });

    register_native("RMDIR", [](const std::vector<Value>& args) -> Value {
        std::string path = args[0].as_string()->data;
#if defined(_WIN32)
        if (!RemoveDirectoryA(path.c_str()))
            throw std::runtime_error("Cannot remove directory: " + path);
#else
        if (rmdir(path.c_str()) != 0)
            throw std::runtime_error("Cannot remove directory: " + path);
#endif
        return Value::make_none();
    });

    register_native("KILL", [](const std::vector<Value>& args) -> Value {
        auto kill_one = [](const std::string& path) {
            std::string why = jdb_path::remove_file(path);
            if (!why.empty())
                throw std::runtime_error("Cannot delete " + path + ": " + why);
        };
        if (args[0].type == ValueType::ARRAY) {
            for (auto& f : args[0].as_array()->elements) kill_one(f.to_string());
        } else {
            kill_one(args[0].as_string()->data);
        }
        return Value::make_none();
    });

#ifndef JDB_LEAN
    // FILE.MOVE / FILE.COPY: a target that is an existing directory takes the
    // source's file name; an existing target file is replaced only with
    // overwrite. Both answer TRUE and raise on any failure.
    struct FileTransfer {
        static bool is_dir(const std::string& p) {
#if defined(_WIN32)
            DWORD attr = GetFileAttributesA(p.c_str());
            return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
#else
            struct stat st;
            return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
        }
        static bool exists(const std::string& p) {
#if defined(_WIN32)
            return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES;
#else
            struct stat st;
            return stat(p.c_str(), &st) == 0;
#endif
        }
        static std::string target(const std::string& src, const std::string& dst) {
            if (!is_dir(dst)) return dst;
            size_t cut = src.find_last_of("/\\");
            std::string name = (cut == std::string::npos) ? src : src.substr(cut + 1);
            if (!dst.empty() && (dst.back() == '/' || dst.back() == '\\')) return dst + name;
            return dst + "/" + name;
        }
        static std::string last_error() {
#if defined(_WIN32)
            DWORD code = GetLastError();
            char buf[256] = {0};
            DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                     nullptr, code, 0, buf, sizeof(buf), nullptr);
            while (n > 0 && (buf[n - 1] == '\r' || buf[n - 1] == '\n' || buf[n - 1] == '.')) buf[--n] = 0;
            return n ? std::string(buf) : ("error " + std::to_string(code));
#else
            return std::strerror(errno);
#endif
        }
        static void copy_bytes(const std::string& src, const std::string& dst) {
            std::ifstream in(src, std::ios::binary);
            if (!in) throw std::runtime_error("Cannot open: " + src);
            std::ofstream out(dst, std::ios::binary | std::ios::trunc);
            if (!out) throw std::runtime_error("Cannot write: " + dst);
            char buf[65536];
            while (in.read(buf, sizeof(buf)) || in.gcount() > 0)
                out.write(buf, in.gcount());
            if (in.bad()) throw std::runtime_error("Cannot read: " + src);
            out.flush();
            if (!out) throw std::runtime_error("Cannot write: " + dst);
        }
        static void run(const std::vector<Value>& args, bool move) {
            const char* what = move ? "FILE.MOVE" : "FILE.COPY";
            std::string src = TextArg(args[0]).get();
            std::string dst = target(src, TextArg(args[1]).get());
            bool overwrite = args.size() >= 3 && args[2].to_bool();
            if (!exists(src)) throw std::runtime_error(std::string(what) + ": no such file: " + src);
            if (!move && is_dir(src)) throw std::runtime_error(std::string(what) + ": is a directory: " + src);
            if (exists(dst) && !overwrite)
                throw std::runtime_error(std::string(what) + ": target exists: " + dst);
#if defined(_WIN32)
            BOOL ok = move
                ? MoveFileExA(src.c_str(), dst.c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH |
                                                        (overwrite ? MOVEFILE_REPLACE_EXISTING : 0))
                : CopyFileA(src.c_str(), dst.c_str(), overwrite ? FALSE : TRUE);
            if (!ok) throw std::runtime_error(std::string(what) + ": " + src + " -> " + dst + ": " + last_error());
#else
            if (move) {
                if (std::rename(src.c_str(), dst.c_str()) == 0) return;
                if (errno != EXDEV)
                    throw std::runtime_error(std::string(what) + ": " + src + " -> " + dst + ": " + last_error());
                if (is_dir(src)) throw std::runtime_error(std::string(what) + ": cannot move a directory across file systems: " + src);
            }
            // Writing the target would truncate the source if both are one file.
            struct stat from, to;
            if (stat(src.c_str(), &from) == 0 && stat(dst.c_str(), &to) == 0 &&
                from.st_dev == to.st_dev && from.st_ino == to.st_ino)
                throw std::runtime_error(std::string(what) + ": source and target are the same file: " + src + " -> " + dst);
            copy_bytes(src, dst);
            struct stat st;
            if (stat(src.c_str(), &st) == 0) {
                chmod(dst.c_str(), st.st_mode & 07777);
                struct utimbuf times;
                times.actime = st.st_atime;
                times.modtime = st.st_mtime;
                utime(dst.c_str(), &times);
            }
            if (move && std::remove(src.c_str()) != 0)
                throw std::runtime_error(std::string(what) + ": copied but cannot delete " + src + ": " + last_error());
#endif
        }
    };

    register_native("FILE.MOVE", 2, 3, [](const std::vector<Value>& args) -> Value {
        FileTransfer::run(args, true);
        return Value::make_bool(true);
    });

    register_native("FILE.COPY", 2, 3, [](const std::vector<Value>& args) -> Value {
        FileTransfer::run(args, false);
        return Value::make_bool(true);
    });

    // FILE.RECYCLE(path$) -> boolean: the file or folder goes to the recycle
    // bin (the trash), from where it can be put back; FALSE when it is not
    // there or cannot be moved.
    register_native("FILE.RECYCLE", 1, 1, [](const std::vector<Value>& args) -> Value {
        if (args[0].type != ValueType::STRING) return Value::make_bool(false);
        std::string p = args[0].as_string()->data;
        if (p.empty()) return Value::make_bool(false);
#if defined(_WIN32)
        int wn = MultiByteToWideChar(CP_UTF8, 0, p.c_str(), -1, nullptr, 0);
        std::wstring w(wn > 0 ? wn : 1, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, p.c_str(), -1, &w[0], wn);
        // By its UTF-8 name, and never a pattern: SHFileOperation would
        // read * and ? as wildcards.
        if (w.find_first_of(L"*?") != std::wstring::npos ||
            GetFileAttributesW(w.c_str()) == INVALID_FILE_ATTRIBUTES)
            return Value::make_bool(false);
        DWORD fn = GetFullPathNameW(w.c_str(), 0, nullptr, nullptr);
        if (fn == 0) return Value::make_bool(false);
        std::wstring full(fn + 1, L'\0');       // the list ends in two NULs
        GetFullPathNameW(w.c_str(), fn, &full[0], nullptr);
        SHFILEOPSTRUCTW op = {};
        op.wFunc = FO_DELETE;
        op.pFrom = full.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
        return Value::make_bool(SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted &&
                                GetFileAttributesW(w.c_str()) == INVALID_FILE_ATTRIBUTES);
#elif defined(JDB_MCU)
        return Value::make_bool(false);
#else
        if (!jdb_path::exists(p)) return Value::make_bool(false);
        const char* home = getenv("HOME");
        if (!home || !*home) return Value::make_bool(false);
        std::string abs = p;
        if (abs[0] != '/') abs = current_dir() + "/" + abs;
        std::string name = jdb_path::basename(abs);
#if defined(__APPLE__)
        std::string bin = std::string(home) + "/.Trash";
#else
        const char* xdg = getenv("XDG_DATA_HOME");
        std::string bin = (xdg && *xdg ? std::string(xdg) : std::string(home) + "/.local/share") + "/Trash";
        mkdir((bin.substr(0, bin.size() - 6)).c_str(), 0700);
        mkdir(bin.c_str(), 0700);
        mkdir((bin + "/files").c_str(), 0700);
        mkdir((bin + "/info").c_str(), 0700);
        bin += "/files";
#endif
        // A name already in the bin gets a number, as file managers do.
        std::string target = bin + "/" + name;
        for (int n = 2; jdb_path::exists(target) && n < 10000; n++)
            target = bin + "/" + name + "." + std::to_string(n);
        std::string stored = jdb_path::basename(target);
#if !defined(__APPLE__)
        std::string info = bin.substr(0, bin.size() - 6) + "/info/" + stored + ".trashinfo";
        std::string url;
        for (unsigned char c : abs) {
            if (isalnum(c) || strchr("/-_.~", c)) url += (char)c;
            else { char hex[4]; snprintf(hex, sizeof hex, "%%%02X", c); url += hex; }
        }
        time_t now = time(nullptr);
        struct tm tmv;
        localtime_r(&now, &tmv);
        char when[32];
        strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", &tmv);
        FILE* f = fopen(info.c_str(), "wx");
        if (!f) return Value::make_bool(false);
        fprintf(f, "[Trash Info]\nPath=%s\nDeletionDate=%s\n", url.c_str(), when);
        fclose(f);
        if (rename(abs.c_str(), target.c_str()) != 0) {
            remove(info.c_str());
            return Value::make_bool(false);
        }
        return Value::make_bool(true);
#else
        return Value::make_bool(rename(abs.c_str(), target.c_str()) == 0);
#endif
#endif
    });
#endif

    // ── Path Functions ───────────────────────────────────────

#ifndef JDB_LEAN
    register_native("PATH.JOIN$", [](const std::vector<Value>& args) -> Value {
        std::vector<std::string> parts;
        for (const Value& a : args) parts.push_back(TextArg(a).get());
        return Value::make_string(jdb_path::join(parts));
    });

    register_native("PATH.BASENAME$", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_string(jdb_path::basename(args[0].as_string()->data));
    });

    register_native("PATH.EXT$", 1, -1, [](const std::vector<Value>& args) -> Value {
        return Value::make_string(jdb_path::ext(args[0].as_string()->data));
    });

    register_native("PATH.DIRNAME$", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_string(jdb_path::dirname(args[0].as_string()->data));
    });

    register_native("PATH.NORMALIZE$", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_string(jdb_path::normalize(args[0].as_string()->data));
    });

    register_native("PATH.ISABS", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(jdb_path::is_abs(args[0].as_string()->data));
    });

    // The same place, named from the root. A relative path is read against
    // the current directory; . and .. are resolved either way, and the file
    // does not have to exist.
    register_native("PATH.ABS$", 1, 1, [](const std::vector<Value>& args) -> Value {
        std::string p = args[0].as_string()->data;
#if defined(_WIN32)
        if (p.empty()) p = ".";
        char buf[MAX_PATH * 2];
        DWORD n = GetFullPathNameA(p.c_str(), sizeof(buf), buf, nullptr);
        if (n == 0 || n >= sizeof(buf))
            throw jdError(ErrCode::RUNTIME_ERROR,
                "PATH.ABS$: cannot resolve \"" + p + "\"");
        return Value::make_string(buf);
#else
        std::string joined;
        if (!p.empty() && p[0] == '/') {
            joined = p;
        } else {
            char buf[4096];
            if (!getcwd(buf, sizeof(buf)))
                throw jdError(ErrCode::RUNTIME_ERROR, "PATH.ABS$: cannot read the current directory");
            joined = std::string(buf);
            if (!p.empty() && p != ".") { joined += "/"; joined += p; }
        }
        std::vector<std::string> parts;
        for (size_t i = 0; i < joined.size();) {
            size_t j = joined.find('/', i);
            if (j == std::string::npos) j = joined.size();
            std::string seg = joined.substr(i, j - i);
            if (seg == "..") { if (!parts.empty()) parts.pop_back(); }
            else if (!seg.empty() && seg != ".") parts.push_back(seg);
            i = j + 1;
        }
        std::string abs;
        for (const std::string& seg : parts) { abs += "/"; abs += seg; }
        return Value::make_string(abs.empty() ? std::string("/") : abs);
#endif
    });
#endif

    // ── File metadata ───────────────────────────────────────────
    register_native("FILE.EXISTS", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(jdb_path::exists(args[0].as_string()->data));
    });

    register_native("FILE.SIZE", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(jdb_path::size(args[0].as_string()->data));
    });

    register_native("FILE.ISDIR", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(jdb_path::is_dir(args[0].as_string()->data));
    });

    register_native("FILE.STAT", 1, 1, [](const std::vector<Value>& args) -> Value {
        std::string p = args[0].as_string()->data;
        Value m = Value::make_object();
        auto* o = m.as_object();
#if defined(_WIN32)
        WIN32_FILE_ATTRIBUTE_DATA fad;
        if (!GetFileAttributesExA(p.c_str(), GetFileExInfoStandard, &fad)) {
            o->set("exists", Value::make_bool(false));
            return m;
        }
        bool is_dir = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        int64_t sz = is_dir ? 0 : (((int64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow);
        o->set("exists", Value::make_bool(true));
        o->set("size", Value::make_i64(sz));
        o->set("is_dir", Value::make_bool(is_dir));
        o->set("readonly", Value::make_bool((fad.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0));
        o->set("hidden", Value::make_bool((fad.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0));
        SYSTEMTIME utc, st; FileTimeToSystemTime(&fad.ftLastWriteTime, &utc);
        SystemTimeToTzSpecificLocalTime(nullptr, &utc, &st);
        char dt[32]; snprintf(dt, sizeof(dt), "%04d-%02d-%02d %02d:%02d:%02d",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        o->set("mtime", Value::make_string(dt));
#else
        struct stat st;
        if (stat(p.c_str(), &st) != 0) {
            o->set("exists", Value::make_bool(false));
            return m;
        }
        o->set("exists", Value::make_bool(true));
        o->set("size", Value::make_i64((int64_t)st.st_size));
        o->set("is_dir", Value::make_bool(S_ISDIR(st.st_mode)));
        o->set("readonly", Value::make_bool((st.st_mode & S_IWUSR) == 0));
        o->set("hidden", Value::make_bool(false));
        char dt[32]; struct tm tmbuf{};
        struct tm* tmv = jdb_cal::local_tm(st.st_mtime, tmbuf) ? &tmbuf : nullptr;
        if (tmv) {
            snprintf(dt, sizeof(dt), "%04d-%02d-%02d %02d:%02d:%02d",
                tmv->tm_year + 1900, tmv->tm_mon + 1, tmv->tm_mday,
                tmv->tm_hour, tmv->tm_min, tmv->tm_sec);
            o->set("mtime", Value::make_string(dt));
        }
#endif
        return m;
    });

#ifndef JDB_LEAN
    // Writes the modification time FILE.STAT reads back. A string is read the
    // way CDATE reads one, so local time; a number is epoch seconds.
    register_native("FILE.SET_MTIME", 2, 2, [this](const std::vector<Value>& args) -> Value {
        std::string p = TextArg(args[0]).get();
        double epoch = 0.0;
        if (args[1].type == ValueType::STRING) {
            const NativeEntry* cd = native_find("CDATE");
            if (!cd) throw std::runtime_error("FILE.SET_MTIME: no date parser in this build");
            std::vector<Value> one{ args[1] };
            epoch = cd->fn(one).to_double();
        } else {
            epoch = args[1].to_double();
        }
#if defined(_WIN32)
        HANDLE h = CreateFileA(p.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            throw std::runtime_error("FILE.SET_MTIME: cannot open " + p + ": " + FileTransfer::last_error());
        // FILETIME counts 100 ns ticks from 1601-01-01, epoch counts seconds
        // from 1970-01-01.
        long long ticks = (long long)((epoch + 11644473600.0) * 10000000.0);
        FILETIME ft;
        ft.dwLowDateTime = (DWORD)(ticks & 0xFFFFFFFF);
        ft.dwHighDateTime = (DWORD)(ticks >> 32);
        BOOL ok = SetFileTime(h, nullptr, nullptr, &ft);
        std::string why = ok ? std::string() : FileTransfer::last_error();
        CloseHandle(h);
        if (!ok) throw std::runtime_error("FILE.SET_MTIME: " + p + ": " + why);
#else
        struct stat st;
        if (stat(p.c_str(), &st) != 0)
            throw std::runtime_error("FILE.SET_MTIME: cannot read " + p + ": " + FileTransfer::last_error());
        struct utimbuf times;
        times.actime = st.st_atime;
        times.modtime = (time_t)epoch;
        if (utime(p.c_str(), &times) != 0)
            throw std::runtime_error("FILE.SET_MTIME: " + p + ": " + FileTransfer::last_error());
#endif
        return Value::make_bool(true);
    });

#ifndef JDB_MCU
    // Free space on the volume a path lies on. Without a path, the working
    // directory's volume.
    struct DiskSpace {
        // Bytes available to this user, and the volume's size.
        static bool read(const std::string& path, uint64_t& avail, uint64_t& total) {
            std::string p = path.empty() ? std::string(".") : path;
#if defined(_WIN32)
            ULARGE_INTEGER free_bytes, total_bytes;
            if (!GetDiskFreeSpaceExA(p.c_str(), &free_bytes, &total_bytes, nullptr)) return false;
            avail = free_bytes.QuadPart;
            total = total_bytes.QuadPart;
            return true;
#else
            struct statvfs vfs;
            if (statvfs(p.c_str(), &vfs) != 0) return false;
            avail = (uint64_t)vfs.f_bavail * (uint64_t)vfs.f_frsize;
            total = (uint64_t)vfs.f_blocks * (uint64_t)vfs.f_frsize;
            return true;
#endif
        }
    };

    register_native("SYS.FREEDISK", 0, 1, [](const std::vector<Value>& args) -> Value {
        std::string p = args.empty() ? std::string() : TextArg(args[0]).get();
        uint64_t avail = 0, total = 0;
        if (!DiskSpace::read(p, avail, total))
            throw std::runtime_error("SYS.FREEDISK: cannot read the volume of \"" +
                (p.empty() ? std::string(".") : p) + "\": " + FileTransfer::last_error());
        return Value::make_i64((int64_t)avail);
    });

    register_native("SYS.DF", 0, 1, [](const std::vector<Value>& args) -> Value {
        std::string p = args.empty() ? std::string() : TextArg(args[0]).get();
        uint64_t avail = 0, total = 0;
        if (!DiskSpace::read(p, avail, total))
            throw std::runtime_error("SYS.DF: cannot read the volume of \"" +
                (p.empty() ? std::string(".") : p) + "\": " + FileTransfer::last_error());
        char buf[96];
        snprintf(buf, sizeof(buf), "%llu free of %llu bytes",
                 (unsigned long long)avail, (unsigned long long)total);
        return Value::make_string(buf);
    });

    // Bytes the C heap holds for the process right now: what both backends,
    // the bridge DLL and the libraries allocated and have not freed. A leak
    // test reads it after N and after 3N passes of the same work.
    register_native("SYS.HEAP", 0, 0, [](const std::vector<Value>&) -> Value {
        int64_t in_use = -1;
#if defined(_WIN32)
        HANDLE heap = GetProcessHeap();
        PROCESS_HEAP_ENTRY entry;
        entry.lpData = nullptr;
        uint64_t sum = 0;
        if (HeapLock(heap)) {
            while (HeapWalk(heap, &entry))
                if (entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) sum += entry.cbData;
            HeapUnlock(heap);
            in_use = (int64_t)sum;
        }
#elif defined(__APPLE__)
        malloc_statistics_t st;
        malloc_zone_statistics(nullptr, &st);
        in_use = (int64_t)st.size_in_use;
#elif defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
        struct mallinfo2 mi = mallinfo2();
        in_use = (int64_t)(mi.uordblks + mi.hblkhd);
#endif
        if (in_use < 0)
            throw std::runtime_error("SYS.HEAP: this platform cannot report its heap");
        return Value::make_i64(in_use);
    });
#endif
#endif
}
