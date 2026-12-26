// jdb_runtime.cpp - C runtime for jdBasic native-compiled executables.
// These functions are called by LLVM-generated code.
// Compiled separately into jdb_runtime.obj and linked into generated .exe files.

#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <chrono>
#include <string>
#include <regex>
#include "jdb_shape.h"
#include "jdb_lower_keys.h"
#include <Eigen/Dense>
#include "jdb_calendar.h"
#include "jdb_format.h"
#include "jdb_number.h"
#include "jdb_text.h"
#include "jdb_path.h"
#include "jdb_regex.h"
#include <clocale>
#include <algorithm>
#include <vector>
#include <atomic>
#include <thread>
#include <mutex>
#include <string_view>
#include <unordered_set>
#include <new>
#include <stdexcept>

#include "jdb_tags.h"
#include "jdb_encoding.h"
#include "jdb_crypto.h"
#include "jdb_sleep.h"

#ifdef _WIN32
#include <windows.h>
#include <io.h>
#else
#include <sys/stat.h>
#include <fcntl.h>
#include <cerrno>
#include <unistd.h>
// POSIX has strdup; MSVC provides the underscore-prefixed _strdup. Map one
// to the other so the call sites don't need a forest of #ifdefs.
#define _strdup strdup
#endif

// Keeping a cold helper out of its caller is spelled differently by the
// two compilers.
#ifdef _MSC_VER
#define JDB_NOINLINE __declspec(noinline)
#else
#define JDB_NOINLINE __attribute__((noinline))
#endif

static auto g_start_time = std::chrono::steady_clock::now();

// Forward declare JdbArray for use in C++ functions
struct JdbArray;
extern "C" JdbArray* jdb_array_new(int64_t size);

// The VM bridge of a compiled program (jdb_runtime_set_handle). A VM handle
// stored into an array or a map cell is made persistent there, so the sweep
// at the end of a loop pass does not take the value from under the cell.
static void* g_jdrt_handle = nullptr;
extern "C" int64_t jdrt_promote_handle(void* rt, int64_t h);
extern "C" int32_t jdrt_val_kind(void* rt, int64_t h);
extern "C" int32_t jdrt_val_is_cell_array(void* rt, int64_t h);
extern "C" double jdrt_val_to_f64(void* rt, int64_t handle);
extern "C" int64_t jdrt_val_truth(void* rt, int64_t handle);
extern "C" int32_t jdrt_val_num_tag(void* rt, int64_t handle);
extern "C" const char* jdrt_val_to_str(void* rt, int64_t handle);
extern "C" void jdrt_str_free(char* s);
extern "C" void* jdrt_handle_to_hof_array(void* rt, int64_t h);
extern "C" void* jdrt_handle_to_container(void* rt, int64_t h, int32_t mode);
extern "C" void jdrt_free_hof_array(void* rt, void* p);
static inline double keep_vm_handle(double val, int32_t tag) {
    if (tag != JD_TAG_VM_HANDLE || !g_jdrt_handle) return val;
    union { double d; int64_t i; } u; u.d = val;
    u.i = jdrt_promote_handle(g_jdrt_handle, u.i);
    return u.d;
}

extern "C" void jdb_err_set(const char* msg, int64_t code);

// Memory the runtime's own bookkeeping cannot do without - the header of an
// array, the table of a map or of the counts - is gone: nothing can go on.
static void jdb_fatal_oom() {
    fputs("Out of memory", stderr);
    fputc(10, stderr);
    exit(7);
}

// Compiled code has no unwind tables, so no exception may leave an entry it
// calls. jdb_guard runs body and turns whatever it throws into the
// program's runtime error, answering fail() instead.
static void jdb_report_exception() {
    try {
        throw;
    } catch (const std::bad_alloc&) {
        jdb_err_set("Out of memory", 99);
    } catch (const std::length_error&) {
        jdb_err_set("Out of memory", 99);
    } catch (const std::exception& e) {
        jdb_err_set(e.what(), 1);
    } catch (...) {
        jdb_err_set("Internal error in the runtime", 1);
    }
}

// How many guards are open on this thread: inside one an allocation that
// fails may throw, outside it must not.
static thread_local int g_guard_depth = 0;
struct GuardDepth {
    GuardDepth() { g_guard_depth++; }
    ~GuardDepth() { g_guard_depth--; }
};
// A call from the runtime into compiled code: nothing in there may throw,
// guard or no guard around the call, so the depth is 0 while it runs.
struct CompiledCall {
    int saved;
    CompiledCall() : saved(g_guard_depth) { g_guard_depth = 0; }
    ~CompiledCall() { g_guard_depth = saved; }
};

// Set while the runtime calls a compiled callback (SELECT, FILTER, REDUCE
// and the rest), which is always a lambda or a FUNC wrapper: it takes the
// mark on entry, hands its answer back as it is, and a call it makes from
// its body sees no mark. Compiled code calling one gets a text of its own
// for the caller to drop.
static thread_local bool g_runtime_call = false;

// How many arguments the caller of a compiled callback passed, -1 when it
// did not say (then every parameter of the callee was passed). A FUNC
// wrapper reads it on entry to give the left-out parameters their
// defaults; taking the runtime mark clears it, so a call the callee's body
// makes never reads its caller's count.
static thread_local int32_t g_call_argc = -1;

extern "C" void jdb_set_call_argc(int32_t n) { g_call_argc = n; }

extern "C" int32_t jdb_take_call_argc(void) {
    int32_t n = g_call_argc;
    g_call_argc = -1;
    return n;
}

extern "C" int32_t jdb_take_runtime_call(void) {
    bool was = g_runtime_call;
    g_runtime_call = false;
    g_call_argc = -1;
    return was ? 1 : 0;
}

// The kinds of the arguments a runtime loop hands to a compiled FUNC through
// its f64 wrapper, by position, for the one call about to be made. The
// wrapper takes them as it starts, and every call from here empties them
// when it returns, so no later call reads them.
static thread_local int32_t g_arg_tags[2] = { -1, -1 };
static inline void set_arg_tags(int32_t first, int32_t second = -1) {
    g_arg_tags[0] = first;
    g_arg_tags[1] = second;
}

extern "C" int32_t jdb_take_arg_tag(int32_t idx) {
    if (idx < 0 || idx > 1) return JD_TAG_F64;
    int32_t t = g_arg_tags[idx];
    g_arg_tags[idx] = -1;
    return t < 0 ? JD_TAG_F64 : t;
}

template <class Fn, class... A>
static double call_compiled(Fn fn, A... args) {
    CompiledCall open;
    struct ArgTagsSpent { ~ArgTagsSpent() { set_arg_tags(-1); } } spent;
    g_runtime_call = true;
    g_call_argc = (int32_t)sizeof...(A);
    double r = fn(args...);
    g_runtime_call = false;
    g_call_argc = -1;
    return r;
}

template <class F, class G>
static auto jdb_guard(F&& body, G&& fail) -> decltype(body()) {
    try {
        GuardDepth open;
        return body();
    } catch (...) {
        jdb_report_exception();
    }
    return fail();
}

template <class F>
static void jdb_guard_void(F&& body) {
    try {
        GuardDepth open;
        body();
    } catch (...) {
        jdb_report_exception();
    }
}

extern "C" {

static inline JdbArray* decode_inner(double val);
static inline double encode_inner(JdbArray* arr);
static void flatten_into(JdbArray* arr, std::vector<double>& out, std::vector<int8_t>* tags = nullptr);

// ── I/O ─────────────────────────────────────────────────────

// The punctuation SETLOCALE chose for numbers, the C locale's at first.
static jdb_num::Punct g_punct;

void jdb_print_int(int64_t val) {
    char buf[64];
    jdb_num::format_int(buf, sizeof(buf), val, g_punct);
    fputs(buf, stdout);
}

// A number as PRINT and STR$ write it (jdb_num::format_double).
static int jdb_format_double(char* out, int cap, double val) {
    return jdb_num::format_double(out, cap, val, g_punct);
}

void jdb_print_double(double val) {
    char buf[512];
    jdb_format_double(buf, sizeof(buf), val);
    fputs(buf, stdout);
}

// The byte length of a string registered as binary, -1 for one that is not;
// resolved against jdbrt.dll, declared once more below.
#ifdef _WIN32
__declspec(dllimport)
#endif
int64_t jdrt_strlen(const char* s);

// Every byte of the string, a NUL inside it included.
void jdb_print_str(const char* val) {
    if (!val) return;
    int64_t n = jdrt_strlen(val);
    if (n < 0) n = (int64_t)strlen(val);
    if (n > 0) fwrite(val, 1, (size_t)n, stdout);
}

void jdb_print_bool(int64_t val) {
    printf("%s", val ? "TRUE" : "FALSE");
}

void jdb_print_nl() {
    printf("\n");
    fflush(stdout);
}

// Trace logging: writes to stderr with immediate flush so we can find crash sites.
void jdb_trace(const char* file, int64_t line) {
    if (file && *file)
        fprintf(stderr, "[TRACE] %s:%lld\n", file, (long long)line);
    else
        fprintf(stderr, "[TRACE] line %lld\n", (long long)line);
    fflush(stderr);
}

void jdb_print_space() {
    printf(" ");
}

// ── Output capture ──────────────────────────────────────────
// OUTPUT.CAPTURE_BEGIN routes stdout into a temporary file until the
// matching OUTPUT.CAPTURE_END$ hands the text back. Captures nest.
void jdb_err_set(const char* msg, int64_t code);

struct JdbCapture { int saved_fd; FILE* file; std::string path; };
static std::vector<JdbCapture> g_captures;

// The VM of EXECUTE and EVAL lives in jdbrt.dll and prints through a C
// runtime of its own; while a capture is open the bridge writes what it
// prints into this program's stdout, so the capture holds it.
extern "C"
#ifdef _WIN32
__declspec(dllimport)
#endif
void jdrt_set_host_capture(int depth);
static void capture_depth_changed() {
    jdrt_set_host_capture((int)g_captures.size());
}

static char* capture_text(FILE* f) {
    fflush(f);
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    if (n < 0) n = 0;
    fseek(f, 0, SEEK_SET);
    char* out = (char*)malloc((size_t)n + 1);
    size_t got = n ? fread(out, 1, (size_t)n, f) : 0;
    out[got] = '\0';
    fseek(f, 0, SEEK_END);
    return out;
}

// A capture that cannot start raises, so a later END$ never takes the text
// of an outer capture.
static void capture_failed() {
    jdb_err_set("OUTPUT.CAPTURE_BEGIN: the capture file cannot be created", 1);
}

void jdb_output_capture_begin() {
    jdb_guard_void([&] {
        fflush(stdout);
        JdbCapture c;
    #ifdef _WIN32
        g_captures.reserve(g_captures.size() + 1);
        // GetTempFileNameA creates the file under a name no other process
        // holds, so two programs capturing at once never share a file.
        char dir[MAX_PATH + 1];
        char name[MAX_PATH + 1];
        DWORD dir_len = GetTempPathA(sizeof(dir), dir);
        if (dir_len == 0 || dir_len > sizeof(dir) - 1) { capture_failed(); return; }
        if (GetTempFileNameA(dir, "jdc", 0, name) == 0) { capture_failed(); return; }
        c.path = name;
        c.file = fopen(c.path.c_str(), "w+b");
        if (!c.file) { remove(name); capture_failed(); return; }
        c.saved_fd = _dup(_fileno(stdout));
        _dup2(_fileno(c.file), _fileno(stdout));
    #else
        g_captures.reserve(g_captures.size() + 1);
        c.file = tmpfile();
        if (!c.file) { capture_failed(); return; }
        c.saved_fd = dup(fileno(stdout));
        dup2(fileno(c.file), fileno(stdout));
    #endif
        g_captures.push_back(std::move(c));
        capture_depth_changed();
    });
}

char* jdb_output_capture_end() {
    return jdb_guard([&]() -> char* {
        fflush(stdout);
        if (g_captures.empty()) {
            jdb_err_set("OUTPUT.CAPTURE_END$: no capture is active", 1);
            return _strdup("");
        }
        JdbCapture c = g_captures.back();
        g_captures.pop_back();
        capture_depth_changed();
    #ifdef _WIN32
        _dup2(c.saved_fd, _fileno(stdout));
        _close(c.saved_fd);
    #else
        dup2(c.saved_fd, fileno(stdout));
        close(c.saved_fd);
    #endif
        char* text = capture_text(c.file);
        fclose(c.file);
        if (!c.path.empty()) remove(c.path.c_str());
        return text;
    }, [] { return _strdup(""); });
}

char* jdb_output_capture_peek() {
    return jdb_guard([&]() -> char* {
        fflush(stdout);
        if (g_captures.empty()) {
            jdb_err_set("OUTPUT.CAPTURE_PEEK$: no capture is active", 1);
            return _strdup("");
        }
        return capture_text(g_captures.back().file);
    }, [] { return _strdup(""); });
}

// ── Exception state (THROW/TRY/CATCH) ───────────────────────
// Generated code branches to its catch-block on throw; we only
// store the message/code here so ERRMSG$/ERR can read them in
// the CATCH body.

// Per thread: an ASYNC worker's THROW and CATCH never reach the error
// checks of another thread.
static thread_local char    g_err_msg[512] = "";
static thread_local int64_t g_err_code     = 0;
// Shadow copies of the last error. The per-statement err check needs
// g_err_code to go to zero on catch entry or it would keep re-tripping;
// ERR / ERRMSG$ still return the caught values, also in an outer catch body
// after a nested TRY has ended. Reads fall back to these shadows.
static thread_local char    g_last_msg[512] = "";
static thread_local int64_t g_last_code     = 0;
// The line the error happened on, which is the first check to see it. The
// checks of the callers above it see the same error as it travels out, and
// they must not overwrite the line with their own.
static thread_local int64_t g_err_line      = 0;
static thread_local int64_t g_last_line     = 0;

void jdb_err_set_line(int64_t line) {
    if (g_err_line == 0 && line > 0) {
        g_err_line = line;
        g_last_line = line;
    }
}

int64_t jdb_err_line() {
    return g_err_line ? g_err_line : g_last_line;
}

// The call stack as the interpreter reports it, which is the line and
// nothing else - even from inside nested calls it answers "line N".
char* jdb_err_stack() {
    char buf[32];
    int64_t line = jdb_err_line();
    if (line <= 0) return _strdup("");
    snprintf(buf, sizeof buf, "line %lld", (long long)line);
    return _strdup(buf);
}

void jdb_err_set(const char* msg, int64_t code) {
    if (msg) {
        strncpy(g_err_msg, msg, sizeof(g_err_msg) - 1);
        g_err_msg[sizeof(g_err_msg) - 1] = '\0';
        strncpy(g_last_msg, msg, sizeof(g_last_msg) - 1);
        g_last_msg[sizeof(g_last_msg) - 1] = '\0';
    } else {
        g_err_msg[0] = '\0';
        g_last_msg[0] = '\0';
    }
    g_err_code = code;
    g_last_code = code;
    // A new error gets a fresh line: the next check to see it records one.
    g_err_line = 0;
}

// Ends the pending error. The shadows stay for the reads.
void jdb_err_clear() {
    g_err_msg[0] = '\0';
    g_err_code = 0;
    g_err_line = 0;
}

const char* jdb_err_msg() {
    const char* src = g_err_msg[0] ? g_err_msg : g_last_msg;
    return _strdup(src);
}

// Raw err_code - used by the per-stmt propagation check in codegen,
// which MUST read only the live value or it would loop forever on a
// caught error (the shadow would keep it non-zero after soft-clear).
int64_t jdb_err_code() {
    return g_err_code;
}

// User-visible ERR: 1 once an error was raised, as the interpreter sets it
// in every CATCH; the error's own code (the shadow keeps it after the
// soft-clear) stays internal, for the pass-on and the uncaught report.
int64_t jdb_err_code_visible() {
    return (g_err_code || g_last_code) ? 1 : 0;
}

// Called when a THROW escapes all TRY handlers - mirrors the
// interpreter's unhandled exception behavior.
// `END <code>`: the program asked for this exit status, from wherever it
// stands. Matches the interpreter, which halts the whole run rather than
// returning from the enclosing FUNC.
// The window and the audio device close before exit() runs the atexit
// handlers, which would reach a graphics driver that is already gone.
#ifdef _WIN32
__declspec(dllimport)
#endif
void jdrt_close_devices(void);

static void close_devices() {
    jdrt_close_devices();
}

// A program that ends inside OUTPUT.CAPTURE_BEGIN gets its stdout back and
// leaves no capture file behind.
static void abandon_captures() {
    fflush(stdout);
    if (!g_captures.empty()) jdrt_set_host_capture(0);
    while (!g_captures.empty()) {
        JdbCapture c = g_captures.back();
        g_captures.pop_back();
#ifdef _WIN32
        _dup2(c.saved_fd, _fileno(stdout));
        _close(c.saved_fd);
#else
        dup2(c.saved_fd, fileno(stdout));
        close(c.saved_fd);
#endif
        fclose(c.file);
        if (!c.path.empty()) remove(c.path.c_str());
    }
}

void jdb_end_program(int64_t code) {
    abandon_captures();
    fflush(stdout);
    fflush(stderr);
    close_devices();
    exit((int)code);
}

void jdb_throw_uncaught() {
    abandon_captures();
    fprintf(stderr, "Unhandled exception: %s\n", g_err_msg);
    fflush(stderr);
    close_devices();
    exit(1);
}

// Recursion guard - each user FUNC/SUB bumps a thread-local depth
// counter at entry and decrements it on normal return. Hitting the
// limit sets the error state and returns 1 so the codegen branch can
// propagate out instead of letting the OS stack overflow kill the exe.
static thread_local int64_t g_rec_depth = 0;
// 511 nested user calls below the main program, as the interpreter's
// 512-frame call stack allows.
static const int64_t JDB_MAX_RECURSION = 511;

int32_t jdb_recursion_enter() {
    if (g_rec_depth >= JDB_MAX_RECURSION) {
        jdb_err_set("Stack overflow: recursion too deep", 1);
        return 1;
    }
    g_rec_depth++;
    return 0;
}

// Soft clear used by a native catch block on entry: zeroes only the
// error code so the per-statement propagation check inside the catch
// body doesn't re-trip, while leaving g_err_msg intact so ERRMSG$ can
// still return the caught message. err_clear runs when the catch body
// finishes.
void jdb_err_code_clear() {
    g_err_code = 0;
}

// TRY ... FINALLY without CATCH: the catch block keeps the caught error in
// the caller's frame (a 512-byte message buffer, its code and its line)
// while FINALLY runs, whose own TRY blocks may set and clear errors of
// their own; afterwards it is set again as it was raised.
void jdb_err_hold(char* msg, int64_t* code, int64_t* line) {
    const char* src = g_err_msg[0] ? g_err_msg : g_last_msg;
    strncpy(msg, src, sizeof(g_err_msg) - 1);
    msg[sizeof(g_err_msg) - 1] = '\0';
    *code = g_err_code ? g_err_code : g_last_code;
    *line = g_err_line ? g_err_line : g_last_line;
}

// The pending error of this thread, handed over and cleared: the code is
// the answer (0 when none is pending) and the message goes into msg. The
// thread of an ASYNC FUNC calls it after the function has returned.
int64_t jdb_err_take(char* msg, int64_t cap) {
    int64_t code = g_err_code;
    if (msg && cap > 0) {
        strncpy(msg, code ? g_err_msg : "", (size_t)cap - 1);
        msg[cap - 1] = '\0';
    }
    jdb_err_clear();
    return code;
}

void jdb_err_pass_on(const char* msg, int64_t code, int64_t line) {
    jdb_err_set(msg, code);
    g_err_line = line;
    g_last_line = line;
}

void jdb_recursion_leave() {
    if (g_rec_depth > 0) g_rec_depth--;
}

// After a caught error the counter may be stale because the unwind
// path skipped the paired leaves. The catch block resets to the depth
// the caller was at so later recursion can run to the full limit.
void jdb_recursion_reset_to(int64_t depth) {
    if (depth >= 0) g_rec_depth = depth;
}

int64_t jdb_recursion_depth() {
    return g_rec_depth;
}

// OS.FEATURE for the native-compiled runtime. Mirrors the VM-side
// function: returns 1 for capabilities the current binary advertises.
// Optional build-time features (HTTP, GFX, IMGUI, ...) reflect the
// macros passed when compiling this DLL via build_rt.bat.
int64_t jdb_os_feature(const char* name) {
    if (!name) return 0;
    char up[64]; size_t n = strlen(name);
    if (n >= sizeof(up)) n = sizeof(up) - 1;
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        up[i] = (c >= 'a' && c <= 'z') ? char(c - 'a' + 'A') : c;
    }
    up[n] = '\0';
    if (strcmp(up, "NATIVEC")     == 0) return 1;
    if (strcmp(up, "INTERPRETER") == 0) return 0;
    if (strcmp(up, "LLVMC")       == 0) return 1;
#ifdef HTTP
    if (strcmp(up, "HTTP")        == 0) return 1;
#endif
#ifdef NET
    if (strcmp(up, "NET")         == 0) return 1;
#endif
#ifdef COM
    if (strcmp(up, "COM")         == 0) return 1;
#endif
#ifdef GFX
    if (strcmp(up, "GFX")         == 0) return 1;
#endif
#ifdef IMGUI
    if (strcmp(up, "IMGUI")       == 0) return 1;
#endif
#ifdef USE_SERIAL
    if (strcmp(up, "SERIAL")      == 0) return 1;
#endif
#ifdef LLM
    if (strcmp(up, "LLM")         == 0) return 1;
#endif
#ifdef ONNX
    if (strcmp(up, "ONNX")        == 0) return 1;
#endif
#ifdef SQLITE
    if (strcmp(up, "SQLITE")      == 0) return 1;
#endif
#ifdef JDB_USE_UIA
    if (strcmp(up, "UIA")         == 0) return 1;
#endif
#ifdef PYTHON
    if (strcmp(up, "PYTHON")      == 0) return 1;
#endif
#ifdef FORMS
    if (strcmp(up, "FORMS")       == 0) return 1;
#endif
#ifdef OPENGL
    if (strcmp(up, "OPENGL")      == 0) return 1;
#endif
#if defined(OPENGL) && defined(JOLT)
    if (strcmp(up, "JOLT")        == 0) return 1;
#endif
#if defined(OPENGL) && defined(MESHOPT)
    if (strcmp(up, "MESHOPT")     == 0) return 1;
#endif
#ifdef MINIAUDIO
    if (strcmp(up, "MINIAUDIO")   == 0) return 1;
#endif
#if defined(GFX) || defined(SOUND_DSP)
    if (strcmp(up, "SOUND")       == 0) return 1;
#endif
#ifdef FX
    if (strcmp(up, "FX")          == 0) return 1;
#endif
#ifdef MIDI
    if (strcmp(up, "MIDI")        == 0) return 1;
#endif
#ifdef MCPSERVER
    if (strcmp(up, "MCPSERVER")   == 0) return 1;
#endif
    return 0;
}

// ── String operations ───────────────────────────────────────

// Forward decl: resolved against jdbrt.dll at link time.
// Returns the true byte length of binary strings (with embedded nulls),
// or -1 if the string isn't registered as binary (then use strlen).
#ifdef _WIN32
__declspec(dllimport)
#endif
int64_t jdrt_strlen(const char* s);

#ifdef _WIN32
__declspec(dllimport)
#endif
void jdrt_register_binary(const char* s, int64_t n);

#ifdef _WIN32
__declspec(dllimport)
#endif
void jdrt_forget_binary(const char* s);

// Honours the binary-length registry so buffers carrying embedded 0x00
// (CHR$(0), BINREADER$ / PACK$ content and anything sliced out of them)
// report their real size instead of stopping at the first NUL.
static inline int64_t jdb_str_blen(const char* s) {
    if (!s) return 0;
    int64_t blen = jdrt_strlen(s);
    if (blen >= 0) return blen;
    return (int64_t)strlen(s);
}

char* jdb_str_concat(const char* a, const char* b) {
    int64_t la = jdb_str_blen(a), lb = jdb_str_blen(b);
    char* r = (char*)malloc((size_t)(la + lb + 1));
    if (la) memcpy(r, a, (size_t)la);
    if (lb) memcpy(r + la, b, (size_t)lb);
    r[la + lb] = '\0';
    // Carry the length forward when the result holds an interior NUL, so the
    // next concat, LEN or BINWRITER sees all of it rather than the strlen
    // prefix. This is what lets a RIFF header be built with CHR$(0).
    if (la + lb != (int64_t)strlen(r)) jdrt_register_binary(r, la + lb);
    return r;
}

// _strdup for values that may carry an interior NUL: copies the registered
// byte length and re-registers the copy, so the duplicate reports the same
// LEN as the original instead of the strlen prefix.
static char* jdb_str_dup_binary(const char* s) {
    if (!s) return _strdup("");
    int64_t n = jdb_str_blen(s);
    char* r = (char*)malloc((size_t)n + 1);
    if (n) memcpy(r, s, (size_t)n);
    r[n] = '\0';
    if (n != (int64_t)strlen(r)) jdrt_register_binary(r, n);
    return r;
}

// A string on its way into jdb_text, with the registered byte length of a
// buffer that holds a NUL.
static inline jdb_text::View text_in(const char* s) {
    return jdb_text::View(s, s ? (size_t)jdb_str_blen(s) : 0);
}

// A string jdb_text answered, copied into a buffer of this runtime's own,
// registered with its length when it holds a NUL.
static char* text_out(const std::string& s) {
    char* r = (char*)malloc(s.size() + 1);
    if (!s.empty()) memcpy(r, s.data(), s.size());
    r[s.size()] = '\0';
    if (s.size() != strlen(r)) jdrt_register_binary(r, (int64_t)s.size());
    return r;
}

// ── String ownership ────────────────────────────────────────
//
// Codegen owns a runtime string in exactly two places: a variable slot it
// has proved is written only by plain assignment, and an expression
// temporary it has just produced and is about to consume. Both hand the
// buffer here when they are done with it. Everything else keeps the older
// behaviour of never freeing, so a pointer this file did not allocate can
// never reach jdb_str_drop.

static void trc_forget_dropped(const char* s);

static void trc_note_owned_copy(const char* s);

char* jdb_str_own(const char* s) {
    trc_note_owned_copy(s);
    return jdb_str_dup_binary(s);
}

void jdb_str_drop(char* s) {
    if (!s) return;
    trc_forget_dropped(s);
    jdrt_forget_binary(s);
    free(s);
}

// SETLOCALE: the process locale except for number parsing, as in the
// interpreter, and the punctuation PRINT and STR$ use. A bare name is tried
// with the .UTF-8 and .utf8 suffixes glibc wants.
void jdb_setlocale(const char* name) {
    jdb_guard_void([&] {
        std::string loc = name ? name : "C";
        const char* set = setlocale(LC_ALL, loc.c_str());
        if (!set && loc.find('.') == std::string::npos) {
            if (setlocale(LC_ALL, (loc + ".UTF-8").c_str())) loc += ".UTF-8";
            else if (setlocale(LC_ALL, (loc + ".utf8").c_str())) loc += ".utf8";
        }
        // Numbers keep reading with a point: VAL, CSV and JSON parse through
        // strtod, which follows LC_NUMERIC; the output takes the locale's
        // punctuation from g_punct.
        setlocale(LC_NUMERIC, "C");
        try { g_punct = jdb_num::punct_of(std::locale(loc.c_str())); } catch (...) {}
    });
}

char* jdb_int_to_str(int64_t val) {
    char buf[64];
    jdb_num::format_int(buf, sizeof(buf), val, g_punct);
    return _strdup(buf);
}

char* jdb_double_to_str(double val) {
    char buf[512];
    jdb_format_double(buf, sizeof(buf), val);
    return _strdup(buf);
}

// ── Math builtins ───────────────────────────────────────────

double jdb_abs(double x)       { return fabs(x); }
double jdb_sqr(double x)       { return sqrt(x); }
double jdb_sin(double x)       { return sin(x); }
double jdb_radians(double x)   { return x * (3.14159265358979323846 / 180.0); }
double jdb_degrees(double x)   { return x * (180.0 / 3.14159265358979323846); }
double jdb_cos(double x)       { return cos(x); }
double jdb_tan(double x)       { return tan(x); }
double jdb_asin(double x)      { return asin(x); }
double jdb_acos(double x)      { return acos(x); }
double jdb_atan(double x)      { return atan(x); }
double jdb_log(double x)       { return log(x); }
double jdb_log10(double x)     { return log10(x); }
double jdb_exp(double x)       { return exp(x); }
double jdb_floor(double x)     { return floor(x); }
double jdb_ceil(double x)      { return ceil(x); }
double jdb_pow(double x, double y) { return pow(x, y); }
int64_t jdb_int(double x)      { return (int64_t)x; }
double jdb_val(const char* s)   { return jdb_num::parse_prefix(s); }
double jdb_rnd(double ignored)  { (void)ignored; return jdb_random::next_unit(); }
double jdb_random2(double lo, double hi) { return lo + jdb_random::next_unit() * (hi - lo); }

// Extended math
double jdb_sinh(double x)      { return sinh(x); }
double jdb_cosh(double x)      { return cosh(x); }
double jdb_tanh(double x)      { return tanh(x); }
double jdb_atan2(double y, double x) { return atan2(y, x); }
double jdb_round(double x)     { return round(x); }
double jdb_round_p(double x, double places) { return jdb_num::round_places(x, places); }
double jdb_trunc(double x)     { return trunc(x); }
double jdb_sign(double x)      { return (double)jdb_num::sign(x); }
int64_t jdb_sign_i(double x)   { return jdb_num::sign(x); }
double jdb_clamp(double x, double lo, double hi) { return jdb_num::clamp(x, lo, hi); }
double jdb_fac(double n)       { return jdb_num::fac((int64_t)n); }
double jdb_fmod(double x, double y) { return fmod(x, y); }
double jdb_min2(double a, double b) { return a < b ? a : b; }
double jdb_max2(double a, double b) { return a > b ? a : b; }
double jdb_pi() { return 3.14159265358979323846; }
double jdb_e()  { return 2.71828182845904523536; }

// ── System ──────────────────────────────────────────────────

double jdb_tick() {
    auto now = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(now - g_start_time).count();
}

#ifdef _WIN32
__declspec(dllimport)
#endif
int jdrt_exec_yield_begin(void);
#ifdef _WIN32
__declspec(dllimport)
#endif
void jdrt_exec_yield_end(int depth);

// SLEEP: an HTTP handler may run while the program sleeps (exec_lock.h).
void jdb_sleep(int64_t ms) {
    if (ms <= 0) return;
    int held = jdrt_exec_yield_begin();
    jdb_sleep_ms(ms);
    jdrt_exec_yield_end(held);
}

// The C generator follows the seed too, for the particles, sound noise and
// camera shake that draw from it.
void jdb_randomseed(int64_t seed) {
    jdb_random::seed(seed);
    srand((unsigned int)seed);
}

// ── Arrays ──────────────────────────────────────────────────

struct JdbArray {
    double* data;
    int64_t length;
    int32_t flags;       // bit 0: elements are nested array ptrs (2D+)
                         // bit 1: elements are string ptrs
                         // bit 2: elements are bool (TRUE/FALSE rendering)
                         // bit 3: per-element tags array present (elem_tags)
                         // bit 4: elements are Unix-epoch dates (formatted)
    int8_t* elem_tags;   // optional per-element JdTag (NULL when not used).
                         // Allocated only by jdb_array_append_tagged so the
                         // common no-tags case stays cheap.
    int64_t capacity;    // slots allocated in data (and elem_tags when
                         // present); jdb_array_push grows in place up to it.
    JdbArray* parent;    // the matrix a row belongs to while no count knows
                         // the row (JDB_ARR_IMPLICIT_ROW); the array itself
                         // for a matrix holding such rows; null otherwise.
};

// Set on an array once a container written into one of its cells belongs to
// it (jdb_rc_adopt); a cell written over then lets go of what it held.
static const int32_t JDB_ARR_OWNS_CHILDREN = 1 << 12;
// The rows of a fresh matrix are its alone and stay out of the counts: such
// a row carries JDB_ARR_IMPLICIT_ROW and its matrix in `parent`, the matrix
// points `parent` at itself, and it frees them with itself. A row that is
// handed out (a cell read, a POP, a higher-order call's element, another
// array taking it) is entered into the counts first, owned by its matrix.
// The matrix's mark lives in `parent` and not in its flags, since many
// builders copy flags from a source array whose rows they share.
static const int32_t JDB_ARR_IMPLICIT_ROW = 1 << 13;
static inline bool rc_holds_rows(const JdbArray* a) { return a->parent == a; }
// Marks a row met once already during one rc_register_children pass.
static const int32_t JDB_ARR_ROW_SEEN = 1 << 15;
static void rc_cell_out(JdbArray* arr, int64_t idx);
static void rc_implicit_overwrite(JdbArray* arr, int64_t idx);
static void rc_disown_cell(const void* holder, double old);

// JDB_GUESS_REPORT: each place that decides a kind without a tag counts how
// often it did, and the counts go to stderr when the program ends.
enum GuessSite { GS_CLASSIFY_SCAN, GS_VAL_PTR, GS_CELL_INSTANCE, GS_COUNT };
static const char* const g_guess_names[GS_COUNT] = {
    "classify_elem: cell found by equal bits", "val_ptr: memory probe",
    "cell: instance found among the live ones, not by its tag" };
static std::atomic<long long> g_guess_counts[GS_COUNT];
static void guess_report(void) {
    for (int i = 0; i < GS_COUNT; i++) {
        long long c = g_guess_counts[i].load();
        if (c) fprintf(stderr, "GUESS %lld %s\n", c, g_guess_names[i]);
    }
}
static bool guess_on(void) {
    static const bool on = [] {
        bool v = getenv("JDB_GUESS_REPORT") != nullptr;
        if (v) atexit(guess_report);
        return v;
    }();
    return on;
}
static inline void guess_note(GuessSite s) {
    if (guess_on()) g_guess_counts[s].fetch_add(1, std::memory_order_relaxed);
}

// ── Cell kinds ──
// What one cell holds. An array with per-cell tags (bit 3) says so per cell;
// otherwise the array-wide bits describe every cell: bit 1 strings, bit 0
// rows, none of them numbers. Every writer keeps them so.
static inline bool arr_tagged(const JdbArray* a) { return (a->flags & 8) && a->elem_tags; }
static inline bool bits_look_ptr(double d) {
    union { double d; uint64_t u; } u; u.d = d;
    return u.u != 0 && u.u < (1ULL << 47);
}
static inline int cell_kind(const JdbArray* a, int64_t i) {
    if (arr_tagged(a)) return a->elem_tags[i];
    if (a->flags & 2) return JD_TAG_STR;
    if (a->flags & 1) return JD_TAG_ARR;
    return JD_TAG_F64;
}
static inline bool kind_is_num(int k) {
    return k == JD_TAG_F64 || k == JD_TAG_I64 || k == JD_TAG_BOOL || k == JD_TAG_DATE;
}
static inline bool cell_is_arr(const JdbArray* a, int64_t i) { return cell_kind(a, i) == JD_TAG_ARR; }
static inline bool cell_is_text(const JdbArray* a, int64_t i) { return cell_kind(a, i) == JD_TAG_STR; }
static inline bool cell_is_num(const JdbArray* a, int64_t i) { return kind_is_num(cell_kind(a, i)); }
// Every cell is a number: no rows, no strings, no per-cell tags.
static inline bool arr_all_num(const JdbArray* a) { return !(a->flags & 3) && !arr_tagged(a); }
// Every cell is a row: an untagged matrix.
static inline bool arr_all_rows(const JdbArray* a) { return (a->flags & 3) == 1 && !arr_tagged(a); }
static JdbArray* settle_kinds(JdbArray* r);

// Gives an array per-cell tags, as many as it has room for, the cells it has
// taking the kinds its flags gave them. False when there is no memory.
static bool ensure_tags(JdbArray* r) {
    if (arr_tagged(r)) return true;
    int64_t cap = r->capacity > r->length ? r->capacity : r->length;
    if (cap < 1) cap = 1;
    int8_t* tags = (int8_t*)malloc((size_t)cap);
    if (!tags) return false;
    memset(tags, JD_TAG_F64, (size_t)cap);
    for (int64_t j = 0; j < r->length; j++) tags[j] = (int8_t)cell_kind(r, j);
    free(r->elem_tags);
    r->elem_tags = tags;
    r->flags |= 8;
    return true;
}

// Writes cell i together with its kind, so cells of different kinds read
// back one by one.
static void put_kind(JdbArray* r, int64_t i, double v, int tag) {
    if (!ensure_tags(r)) { r->data[i] = 0.0; return; }
    if (tag == JD_TAG_STR || tag == JD_TAG_ARR || tag == JD_TAG_NATIVE_MAP || tag == JD_TAG_OBJ) r->flags |= 1;
    if (tag == JD_TAG_STR) r->flags |= 2;
    r->elem_tags[i] = (int8_t)tag;
    r->data[i] = v;
}

// ── Whole numbers past 2^53 ──
// A cell holds a number as a double, except a whole number the double cannot
// hold exactly: that cell carries the I64 kind and the integer's 64 bits.
// Which one is decided by the value when it is written.
static inline bool int_exact_as_double(int64_t v) {
    uint64_t m = v < 0 ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
    if (m <= (1ULL << 53)) return true;
    while (!(m & 1)) m >>= 1;
    return m < (1ULL << 53);
}
static inline int64_t cell_bits(const JdbArray* a, int64_t i) {
    union { double d; int64_t i; } u; u.d = a->data[i];
    return u.i;
}
static inline bool cell_is_int(const JdbArray* a, int64_t i) {
    return arr_tagged(a) && a->elem_tags[i] == JD_TAG_I64;
}
// The number a cell holds, as a double.
static inline double cell_num(const JdbArray* a, int64_t i) {
    return cell_is_int(a, i) ? (double)cell_bits(a, i) : a->data[i];
}
// The slot value of a whole number: its double, or its bits for an I64 cell.
static inline double int_slot(int64_t v, int32_t* tag) {
    if (int_exact_as_double(v)) { *tag = JD_TAG_F64; return (double)v; }
    *tag = JD_TAG_I64;
    union { double d; int64_t i; } u; u.i = v;
    return u.d;
}
// A kind handed in with a double: an integer there is already the double of
// its value, so the cell is an f64 one.
static inline int32_t double_cell_kind(int32_t tag) {
    return tag == JD_TAG_I64 ? JD_TAG_F64 : tag;
}
void jdb_array_set_int(JdbArray* arr, int64_t idx, int64_t v);
// The text of a number cell: an I64 cell's integer, any other its double.
static inline void cell_num_text(char* buf, int cap, const JdbArray* a, int64_t i) {
    if (cell_is_int(a, i)) snprintf(buf, (size_t)cap, "%lld", (long long)cell_bits(a, i));
    else jdb_format_double(buf, cap, a->data[i]);
}

// A flat array whose cells are all numbers, some kept as whole numbers by
// their bits. view() is the same cells without their tags, for the fast
// paths that read a double per cell; the cells listed in ints hold bits
// there, and their answers are computed again from their numbers.
struct NumView {
    JdbArray shallow{};
    std::vector<int64_t> ints;
    bool active = false;
    explicit NumView(const JdbArray* a) {
        if (!a || !arr_tagged(a) || a->length == 0) return;
        const int8_t* t = a->elem_tags;
        const uint64_t all_f64 = 0x0101010101010101ULL * (uint8_t)JD_TAG_F64;
        int64_t i = 0;
        for (; i < a->length; i++) {
            if ((i & 7) == 0 && i + 8 <= a->length) {
                uint64_t w;
                memcpy(&w, t + i, 8);
                if (w == all_f64) { i += 7; continue; }
            }
            if (t[i] == JD_TAG_F64) continue;
            if (t[i] != JD_TAG_I64) { ints.clear(); return; }
            ints.push_back(i);
        }
        if (ints.empty()) return;
        shallow = *a;
        shallow.flags &= ~(1 | 2 | 4 | 8 | 16);
        shallow.elem_tags = nullptr;
        active = true;
    }
    JdbArray* view(JdbArray* a) { return active ? &shallow : a; }
    NumView(const NumView&) = delete;
    NumView& operator=(const NumView&) = delete;
};

// A string POP copied out of an array that owns its cells: the original,
// now past the end, is not reached by the array's own release.
static void rc_drop_popped_text(const void* arr, const char* s);
// A string cell about to be written over, in an array that owns its texts.
static void rc_drop_cell_text(JdbArray* arr, int64_t idx);
static bool trc_on();
static char* trc_into_cell(const JdbArray* arr, const char* s, int handed);
static bool trc_release(const char* s);
static void trc_retain_cells(JdbArray* a);
static void trc_retain_pushed(JdbArray* a, double bits);

int32_t jdb_array_classify_elem(JdbArray* arr, double d);
struct JdbMap;
char* jdb_map_str(JdbMap* m);
char* jdb_udt_text(struct JdbObject* obj);
char* jdb_cvdate_num(double epoch_secs);

JdbArray* jdb_array_new(int64_t size) {
    if (size < 0) size = 0;
    auto* arr = (JdbArray*)malloc(sizeof(JdbArray));
    if (!arr) jdb_fatal_oom();
    // Cells that do not fit: inside a builtin's guard this throws, so the
    // builtin raises an error TRY can catch and never writes the cells it
    // asked for through a null buffer. Called straight from compiled code
    // (DIM a(N)) it raises the error and answers an empty array.
    arr->data = (double*)calloc(size > 0 ? (size_t)size : 1, sizeof(double));
    if (!arr->data) {
        if (g_guard_depth > 0) {
            free(arr);
            throw std::bad_alloc();
        }
        jdb_err_set("Out of memory", 99);
        size = 0;
        arr->data = (double*)calloc(1, sizeof(double));
        if (!arr->data) jdb_fatal_oom();
    }
    arr->length = size;
    arr->flags = 0;
    arr->elem_tags = nullptr;
    arr->capacity = size;
    arr->parent = nullptr;
    return arr;
}

static void array_free_shallow(JdbArray* a);

// An array filled_level made and nothing else holds yet, with all its levels.
static void free_filled(JdbArray* a) {
    if (a->flags & 1)
        for (int64_t i = 0; i < a->length; i++) free_filled(decode_inner(a->data[i]));
    array_free_shallow(a);
}

// rows x cols, every cell fill, built in one piece.
JdbArray* jdb_array_new_2d(int64_t rows, int64_t cols, double fill) {
    return jdb_guard([&]() -> JdbArray* {
        if (rows < 0) rows = 0;
        if (cols < 0) cols = 0;
        JdbArray* outer = jdb_array_new(rows);
        outer->flags |= 1;
        int64_t made = 0;
        try {
            for (; made < rows; made++) {
                JdbArray* row = jdb_array_new(cols);
                if (fill != 0.0)
                    for (int64_t c = 0; c < cols; c++) row->data[c] = fill;
                outer->data[made] = encode_inner(row);
            }
        } catch (...) {
            // The rows made so far and the outer array belong to nobody yet.
            for (int64_t r = 0; r < made; r++) array_free_shallow(decode_inner(outer->data[r]));
            array_free_shallow(outer);
            throw;
        }
        return outer;
    }, [] { return jdb_array_new(0); });
}

// One level per entry of dims from level on, every leaf fill. A level that
// cannot be built frees what it holds and passes the exception on.
static JdbArray* filled_level(const std::vector<int64_t>& dims, size_t level, double fill) {
    int64_t n = dims[level] > 0 ? dims[level] : 0;
    JdbArray* r = jdb_array_new(n);
    if (level + 1 == dims.size()) {
        if (fill != 0.0)
            for (int64_t i = 0; i < n; i++) r->data[i] = fill;
        return r;
    }
    r->flags |= 1;
    int64_t made = 0;
    try {
        for (; made < n; made++)
            r->data[made] = encode_inner(filled_level(dims, level + 1, fill));
    } catch (...) {
        r->length = made;
        free_filled(r);
        throw;
    }
    return r;
}

// ZEROS / ONES. The argument comes with its kind: an array is the shape and
// is only read, a number is the length of a flat array.
JdbArray* jdb_filled(int64_t bits, int32_t tag, double fill) {
    return jdb_guard([&]() -> JdbArray* {
        union { int64_t i; double d; } u; u.i = bits;
        std::vector<int64_t> dims;
        auto read_shape = [&](const JdbArray* s) {
            for (int64_t i = 0; i < s->length; i++) {
                union { double d; int64_t i; } c; c.d = s->data[i];
                int k = cell_kind(s, i);
                if (k == JD_TAG_VM_HANDLE && g_jdrt_handle)
                    dims.push_back((int64_t)jdrt_val_to_f64(g_jdrt_handle, c.i));
                else
                    dims.push_back(kind_is_num(k) ? (int64_t)c.d : 0);
            }
        };
        if (tag == JD_TAG_ARR) {
            const JdbArray* s = (const JdbArray*)(intptr_t)bits;
            if (!s) return jdb_array_new(0);
            read_shape(s);
        } else if (tag == JD_TAG_VM_HANDLE && g_jdrt_handle) {
            if (jdrt_val_kind(g_jdrt_handle, bits) == 4) {
                void* s = jdrt_handle_to_hof_array(g_jdrt_handle, bits);
                if (!s) return jdb_array_new(0);
                read_shape((const JdbArray*)s);
                jdrt_free_hof_array(g_jdrt_handle, s);
            } else {
                dims.push_back((int64_t)jdrt_val_to_f64(g_jdrt_handle, bits));
            }
        } else if (tag == JD_TAG_NATIVE_MAP) {
            dims.push_back(0);
        } else if (tag == JD_TAG_STR) {
            const char* s = (const char*)(intptr_t)bits;
            dims.push_back(s ? (int64_t)strtod(s, nullptr) : 0);
        } else if (tag == JD_TAG_I64 || tag == JD_TAG_BOOL) {
            dims.push_back(bits);
        } else {
            dims.push_back(tag == JD_TAG_NONE ? 0 : (int64_t)u.d);
        }
        if (dims.empty()) return jdb_array_new(0);
        return filled_level(dims, 0, fill);
    }, [] { return jdb_array_new(0); });
}

// Appends in place, so every holder of the array sees the new element;
// this is what PUSH means. The value carries its JdTag.
JdbArray* jdb_array_push(JdbArray* arr, double val, int32_t tag) {
    if (!arr) arr = jdb_array_new(0);
    int64_t need = arr->length + 1;
    if (need > arr->capacity) {
        int64_t grown = arr->capacity * 2;
        if (grown < 8) grown = 8;
        if (grown < need) grown = need;
        double* data = (double*)realloc(arr->data, (size_t)grown * sizeof(double));
        if (!data) { jdb_err_set("Out of memory", 99); return arr; }
        arr->data = data;
        if (arr->elem_tags) {
            int8_t* tags = (int8_t*)realloc(arr->elem_tags, (size_t)grown);
            if (!tags) { jdb_err_set("Out of memory", 99); return arr; }
            arr->elem_tags = tags;
        }
        arr->capacity = grown;
    }
    if (!arr->elem_tags) {
        // The cells already there keep the kind the array-wide flags gave
        // them, spelled out per cell now that the array carries tags.
        int8_t* tags = (int8_t*)malloc((size_t)arr->capacity);
        if (!tags) { jdb_err_set("Out of memory", 99); return arr; }
        arr->elem_tags = tags;
        memset(arr->elem_tags, 0, (size_t)arr->capacity);
        for (int64_t i = 0; i < arr->length; i++)
            arr->elem_tags[i] = (int8_t)jdb_array_classify_elem(arr, arr->data[i]);
        arr->flags |= 8;
    }
    arr->data[arr->length] = keep_vm_handle(val, tag);
    arr->elem_tags[arr->length] = (int8_t)tag;
    if (tag == JD_TAG_STR) trc_retain_pushed(arr, val);
    // The array-wide kind bits (string, nested, bool) stay set while every
    // cell is of that kind and are dropped by the first cell that is not,
    // so the readers that only look at the flags stay right for the
    // homogeneous arrays they were written for.
    auto keep_kind = [&](int32_t bit, bool cell_is) {
        if (cell_is) { if (arr->length == 0 || (arr->flags & bit)) arr->flags |= bit; }
        else arr->flags &= ~bit;
    };
    keep_kind(2, tag == JD_TAG_STR);
    keep_kind(1, tag == JD_TAG_ARR || tag == JD_TAG_STR);
    keep_kind(4, tag == JD_TAG_BOOL);
    arr->length = need;
    return arr;
}

static JdbArray* rc_cell_row(const JdbArray* arr, int64_t idx);

// The cell's row when it surely is one: a row its matrix holds outside the
// counts, or an array the counts know. The pointer bit alone may also mark
// a UDT object, whose memory is read here only where a JdbArray keeps flags
// and parent.
// The UDT instances alive now, so a cell the pointer bit marks can be told
// from a row without reading its memory.
static std::mutex g_udt_live_mu;
static std::unordered_set<const void*>* g_udt_live = nullptr;
static void udt_live_add(const void* p) {
    std::lock_guard<std::mutex> lk(g_udt_live_mu);
    if (!g_udt_live) g_udt_live = new std::unordered_set<const void*>();
    g_udt_live->insert(p);
}
static void udt_live_remove(const void* p) {
    std::lock_guard<std::mutex> lk(g_udt_live_mu);
    if (g_udt_live) g_udt_live->erase(p);
}
static bool udt_is_live(const void* p) {
    std::lock_guard<std::mutex> lk(g_udt_live_mu);
    return g_udt_live && g_udt_live->count(p) > 0;
}
// Whether a value is a live TYPE instance. A cell, a map field and a
// runtime-tagged value say what they are by their tag; a value the compiler
// types as an array or a map has no such tag. Either is an instance only
// while it is among the live ones.
static inline bool is_instance(int64_t bits, int32_t tag) {
    if (!bits) return false;
    return (tag == JD_TAG_OBJ || tag == JD_TAG_ARR || tag == JD_TAG_NATIVE_MAP) &&
           udt_is_live((const void*)(intptr_t)bits);
}
// The text of a TYPE instance, when p is a live one.
static bool udt_text(const void* p, std::string& out);
static void instance_text(const void* p, std::string& out);

// p is the value of a LAMBDA USE(...), not a plain function pointer.
static bool closure_is_live(const void* p);

// The counts know k as an array (asked on the thread that owns them only).
static bool rc_knows_array(uintptr_t k);
static JdbArray* known_row(const JdbArray* arr, int64_t idx) {
    JdbArray* row = rc_cell_row(arr, idx);
    if (!row) return nullptr;
    if (udt_is_live(row)) { guess_note(GS_CELL_INSTANCE); return nullptr; }
    if (rc_knows_array((uintptr_t)row)) return row;
    // A cell written as an array carries that tag of its own.
    if (arr_tagged(arr) && arr->elem_tags[idx] == JD_TAG_ARR) return row;
    if ((row->flags & JDB_ARR_IMPLICIT_ROW) && row->parent == arr) return row;
    return nullptr;
}

// A number written over a row fills the row, at every depth, as the
// interpreter broadcasts a scalar into a matrix row.
static void fill_row(JdbArray* row, double val, int depth) {
    if (!row || !row->data || depth > 64) return;
    bool rows_left = false;
    for (int64_t i = 0; i < row->length; i++) {
        if (JdbArray* sub = known_row(row, i)) {
            fill_row(sub, val, depth + 1);
            rows_left = true;
            continue;
        }
        rc_drop_cell_text(row, i);
        if (row->flags & JDB_ARR_OWNS_CHILDREN) rc_disown_cell(row, row->data[i]);
        row->data[i] = val;
        if (arr_tagged(row)) row->elem_tags[i] = (int8_t)JD_TAG_F64;
    }
    row->flags &= ~(2 | 4);
    if (!rows_left) row->flags &= ~1;
}

// The numbers of src written over the leaves of row in order, src starting
// over when it runs out, as the interpreter writes a vector into a matrix
// row of another shape.
static void fill_row_cyclic(JdbArray* row, const JdbArray* src, int64_t& pos, int depth) {
    if (!row || !row->data || depth > 64) return;
    bool rows_left = false;
    for (int64_t i = 0; i < row->length; i++) {
        if (JdbArray* sub = known_row(row, i)) {
            fill_row_cyclic(sub, src, pos, depth + 1);
            rows_left = true;
            continue;
        }
        rc_drop_cell_text(row, i);
        if (row->flags & JDB_ARR_OWNS_CHILDREN) rc_disown_cell(row, row->data[i]);
        row->data[i] = src->data[pos % src->length];
        pos++;
        if (arr_tagged(row)) row->elem_tags[i] = (int8_t)JD_TAG_F64;
    }
    row->flags &= ~(2 | 4);
    if (!rows_left) row->flags &= ~1;
}

static bool row_has_rows(const JdbArray* row) {
    for (int64_t i = 0; i < row->length; i++)
        if (cell_is_arr(row, i)) return true;
    return false;
}

// A write into a cell that holds a row, where the interpreter keeps the
// row's shape: a number fills it, and a flat vector of numbers is laid over
// a cell whose row holds rows. Any other array replaces the cell, whatever
// the lengths. FALSE leaves the write to the caller.
static bool write_into_row(JdbArray* arr, int64_t idx, double d, int32_t tag) {
    JdbArray* row = known_row(arr, idx);
    if (!row) return false;
    if (tag == JD_TAG_F64 || tag == JD_TAG_I64 || tag == JD_TAG_BOOL) {
        fill_row(row, d, 0);
        return true;
    }
    if (tag != JD_TAG_ARR) return false;
    union { double d; int64_t i; } u; u.d = d;
    const JdbArray* src = (const JdbArray*)(intptr_t)u.i;
    if (!src || src == row || src->length <= 0 || !src->data || !arr_all_num(src)) return false;
    if (!row_has_rows(row)) return false;
    int64_t pos = 0;
    fill_row_cyclic(row, src, pos, 0);
    return true;
}

// A cell written the value it already holds: the cell keeps its count, so
// the adopt the compiled store makes right after is skipped once.
static thread_local const JdbArray* g_kept_arr = nullptr;
static thread_local int64_t g_kept_idx = -1;
static inline bool cell_kept(JdbArray* arr, int64_t idx) {
    // Only a container cell is adopted after the store.
    int kind = cell_kind(arr, idx);
    bool container = kind == JD_TAG_ARR || kind == JD_TAG_NATIVE_MAP;
    if (!container) return true;
    g_kept_arr = arr;
    g_kept_idx = idx;
    return true;
}

void jdb_array_set(JdbArray* arr, int64_t idx, double val) {
    g_kept_arr = nullptr;
    if (arr && idx >= 0 && idx < arr->length) {
        // A row written back into the cell it was read from stays as it is;
        // letting the cell's row out first would free the value being stored.
        if (memcmp(&arr->data[idx], &val, sizeof val) == 0 && cell_kept(arr, idx)) return;
        if (write_into_row(arr, idx, val, JD_TAG_F64)) return;
        rc_drop_cell_text(arr, idx);
        if (rc_holds_rows(arr)) rc_implicit_overwrite(arr, idx);
        if (arr->flags & JDB_ARR_OWNS_CHILDREN) rc_disown_cell(arr, arr->data[idx]);
        // A number in a cell of a text array or an array of rows: the cell says
        // so, or a reader that goes by the array-wide bits takes it for a
        // pointer.
        if (arr_tagged(arr) || (arr->flags & 3)) put_kind(arr, idx, val, JD_TAG_F64);
        else arr->data[idx] = val;
        return;
    }
    // As in the interpreter, a write outside the array is an error.
    std::string msg = "Array index out of bounds: " + std::to_string(idx);
    jdb_err_set(msg.c_str(), 13);
}

// On a thread of an ASYNC FUNC, the error of a statement that belongs to the
// program's thread; NULL on the program's thread (vm_bridge.cpp).
#ifdef _WIN32
__declspec(dllimport)
#endif
const char* jdrt_task_refusal(const char* name);

// One line from standard input for INPUT, without its line ending. stdin
// belongs to the program's thread: in an ASYNC FUNC INPUT raises instead.
char* jdb_input_line(void) {
    if (const char* refusal = jdrt_task_refusal("INPUT")) {
        jdb_err_set(refusal, 1);
        return _strdup("");
    }
    fflush(stdout);
    char buf[4096];
    if (!fgets(buf, sizeof buf, stdin)) return _strdup("");
    size_t n = strlen(buf);
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
    return _strdup(buf);
}

// The cold half of every bounds check, kept out of the getters so their
// hot path stays a compare and a load.
static JDB_NOINLINE void jdb_index_out_of_bounds(int64_t idx) {
    char msg[64];
    snprintf(msg, sizeof msg, "Array index out of bounds: %lld", (long long)idx);
    jdb_err_set(msg, 13);
}

double jdb_array_get(JdbArray* arr, int64_t idx) {
    if (idx >= 0 && idx < arr->length) {
        if (arr->flags & (1 | 8)) {
            if (arr_tagged(arr)) {
                int8_t t = arr->elem_tags[idx];
                if (t == JD_TAG_I64) return (double)cell_bits(arr, idx);
                if (t == JD_TAG_F64) return arr->data[idx];
            }
            rc_cell_out(arr, idx);
        }
        return arr->data[idx];
    }
    jdb_index_out_of_bounds(idx);
    return 0.0;
}

// Fancy/vector indexing: arr[indices] returns a new array with the
// elements of arr at the positions given by indices (each position
// is interpreted as an int64). Preserves arr's flag bits so nested-
// pointer arrays stay flagged on the gathered result.
// Rows of positions nested deeper than this are refused: positions may come
// from parsed data, and each level is a native stack frame.
static const int kGatherMaxDepth = 256;

static JdbArray* gather_at(JdbArray* arr, JdbArray* idx, int depth) {
    if (!arr || !idx) return jdb_array_new(0);
    auto* r = jdb_array_new(idx->length);
    bool tagged = arr_tagged(arr);
    r->flags = arr->flags & (1 | 2 | 4 | 16);
    for (int64_t i = 0; i < idx->length; i++) {
        int pk = cell_kind(idx, i);
        // A row of positions gathers a row, so the answer keeps the
        // shape of the positions, as in the interpreter.
        if (pk == JD_TAG_ARR) {
            if (depth >= kGatherMaxDepth) {
                jdb_err_set("Positions nested too deep", 99);
                return r;
            }
            union { double d; intptr_t p; } u;
            u.d = idx->data[i];
            JdbArray* row = gather_at(arr, (JdbArray*)u.p, depth + 1);
            union { double d; intptr_t p; } w;
            w.p = (intptr_t)row;
            put_kind(r, i, w.d, JD_TAG_ARR);
            // An error below ends the whole gather, so rows that lead back to
            // themselves stop at the depth limit instead of fanning out.
            if (jdb_err_code() != 0) return r;
            continue;
        }
        {
            // Indices arrive as plain f64s (IOTA, INT(...), arithmetic
            // results); double to int64 conversion is the right read here.
            // A text, a map or a VM value counts as 0, as the interpreter
            // reads it, and its bits are never taken for a number.
            int64_t k = !kind_is_num(pk) ? 0 : cell_is_int(idx, i) ? cell_bits(idx, i) : (int64_t)idx->data[i];
            bool in = k >= 0 && k < arr->length;
            // A position outside the array is the interpreter's error; the
            // cell stays 0 so the answer is still a whole array.
            if (!in) jdb_index_out_of_bounds(k);
            double v = in ? arr->data[k] : 0.0;
            if (tagged) put_kind(r, i, v, in ? arr->elem_tags[k] : JD_TAG_F64);
            else if (arr_tagged(r)) put_kind(r, i, v, in ? cell_kind(arr, k) : JD_TAG_F64);
            else r->data[i] = v;
        }
    }
    return r;
}

JdbArray* jdb_array_gather(JdbArray* arr, JdbArray* idx) {
    return jdb_guard([&]() -> JdbArray* { return gather_at(arr, idx, 0); },
                     [] { return jdb_array_new(0); });
}

// The gather of a base whose kind only the running program knows: an array.
// Any other value, a number among them, has no positions; that is the
// interpreter's error, and the answer is empty.
JdbArray* jdb_array_gather_tagged(int64_t base, int32_t base_tag, JdbArray* idx) {
    if (base_tag == JD_TAG_ARR)
        return jdb_array_gather((JdbArray*)(intptr_t)base, idx);
    char msg[160];
    if (base_tag == JD_TAG_I64) {
        snprintf(msg, sizeof msg, "Cannot index into %lld", (long long)base);
    } else if (base_tag == JD_TAG_F64) {
        double d;
        memcpy(&d, &base, sizeof d);
        char num[64];
        jdb_format_double(num, sizeof num, d);
        snprintf(msg, sizeof msg, "Cannot index into %s", num);
    } else {
        snprintf(msg, sizeof msg, "Cannot index into this type");
    }
    jdb_err_set(msg, 99);
    return jdb_array_new(0);
}

int64_t jdb_array_len(JdbArray* arr) {
    return arr ? arr->length : 0;
}

JdbArray* jdb_iota(int64_t n) {
    return jdb_guard([&]() -> JdbArray* {
        auto* arr = jdb_array_new(n);
        for (int64_t i = 0; i < n; i++)
            arr->data[i] = (double)(i + 1);  // IOTA starts at 1
        return arr;
    }, [] { return jdb_array_new(0); });
}

// IOTA(n, start, step) - n elements starting at `start` stepping by `step`.
JdbArray* jdb_iota3(double n, double start, double step) {
    return jdb_guard([&]() -> JdbArray* {
        int64_t cnt = (int64_t)n;
        if (cnt < 0) cnt = 0;
        auto* arr = jdb_array_new(cnt);
        for (int64_t i = 0; i < cnt; i++)
            arr->data[i] = start + step * (double)i;
        return arr;
    }, [] { return jdb_array_new(0); });
}

// POP: remove last element, return its value (numeric as double, string as ptr
// via union). Caller knows the type via array flags. Returns 0 on empty.
double jdb_array_pop(JdbArray* arr) {
    if (!arr || arr->length == 0) return 0.0;
    int k = cell_kind(arr, arr->length - 1);
    if (arr->flags & (1 | 8)) rc_cell_out(arr, arr->length - 1);
    double v = arr->data[arr->length - 1];
    arr->length--;
    // The array no longer holds a container it gave away; the taker counts it.
    if (k == JD_TAG_ARR || k == JD_TAG_NATIVE_MAP) rc_disown_cell(arr, v);
    return v;
}

char* jdb_str(double val);
char* jdb_str_bool(int64_t val);
int32_t jdb_variant_refuse(void* rt, int64_t bits, int32_t tag, int32_t fits, const char* word);
int64_t jdb_str_cmp(const char* a, const char* b);

// POP returning a string-typed element (array flags indicate string storage).
char* jdb_array_pop_str(JdbArray* arr) {
    if (!arr || arr->length == 0) return _strdup("");
    int k = cell_kind(arr, arr->length - 1);
    if (k != JD_TAG_STR) {
        // A row or a map taken this way is no longer held by the array.
        if (!kind_is_num(k)) rc_cell_out(arr, arr->length - 1);
        double v = arr->data[arr->length - 1];
        arr->length--;
        if (!kind_is_num(k)) rc_disown_cell(arr, v);
        return kind_is_num(k) ? jdb_str(v) : _strdup("");
    }
    union { double d; int64_t i; } u;
    u.d = arr->data[arr->length - 1];
    arr->length--;
    const char* s = (const char*)(intptr_t)u.i;
    char* copy = jdb_str_dup_binary(s);
    rc_drop_popped_text(arr, s);
    return copy;
}

// POP that says what it took. The last cell may be a number, a string, a
// nested array or a date, and only the cell knows: a number handed back as a
// string is dereferenced as a pointer by the first reader.
int64_t jdb_array_pop_tagged(JdbArray* arr, int32_t* out_tag) {
    if (out_tag) *out_tag = JD_TAG_NONE;
    if (!arr || arr->length == 0) return 0;
    if (arr->flags & (1 | 8)) rc_cell_out(arr, arr->length - 1);
    int64_t idx = arr->length - 1;
    int32_t tag = JD_TAG_F64;
    if (arr->elem_tags && (arr->flags & 8)) tag = (int32_t)arr->elem_tags[idx];
    else tag = jdb_array_classify_elem(arr, arr->data[idx]);
    union { double d; int64_t i; } u;
    u.d = arr->data[idx];
    int64_t bits = u.i;
    if (tag == JD_TAG_STR) {
        char* copy = jdb_str_dup_binary((const char*)(intptr_t)u.i);
        rc_drop_popped_text(arr, (const char*)(intptr_t)u.i);
        bits = (int64_t)(intptr_t)copy;
    } else if (tag == JD_TAG_BOOL || (tag == JD_TAG_I64 && !cell_is_int(arr, idx))) {
        bits = (int64_t)arr->data[idx];
    }
    arr->length--;
    if (tag == JD_TAG_ARR || tag == JD_TAG_NATIVE_MAP) rc_disown_cell(arr, arr->data[idx]);
    if (out_tag) *out_tag = tag;
    return bits;
}

// Statistics walk leaves, not cells: on a matrix the top-level cells are
// inner-array pointers, and summing those bits as numbers is meaningless.
double jdb_mean(JdbArray* arr) {
    return jdb_guard([&]() -> double {
        if (!arr || arr->length == 0) return 0.0;
        std::vector<double> flat;
        flatten_into(arr, flat);
        if (flat.empty()) return 0.0;
        double sum = 0.0;
        for (double d : flat) sum += d;
        return sum / (double)flat.size();
    }, [] { return 0.0; });
}

double jdb_stdev(JdbArray* arr) {
    return jdb_guard([&]() -> double {
        if (!arr || arr->length <= 1) return 0.0;
        std::vector<double> flat;
        flatten_into(arr, flat);
        if (flat.size() < 2) return 0.0;
        double avg = 0.0;
        for (double d : flat) avg += d;
        avg /= (double)flat.size();
        double sum_sq = 0.0;
        for (double d : flat) { double x = d - avg; sum_sq += x * x; }
        return sqrt(sum_sq / (double)flat.size());  // population stdev (matches VM)
    }, [] { return 0.0; });
}

// ── Array operations ────────────────────────────────────────

static inline const char* decode_str(double val);

// A fold over the leaves of an array, depth first. op: 0 sum, 1 product,
// 2 min, 3 max, 4 any, 5 all. A string or another non-number leaf counts as
// 0, except that ANY and ALL take a non-empty string as true.
struct LeafFold { int op; double acc; bool seen; };

static inline bool fold_one(LeafFold& f, double x) {
    switch (f.op) {
        case 0: f.acc += x; break;
        case 1: f.acc *= x; break;
        case 2: if (!f.seen || x < f.acc) f.acc = x; break;
        case 3: if (!f.seen || x > f.acc) f.acc = x; break;
        case 4: if (x != 0.0) { f.acc = 1.0; f.seen = true; return false; } break;
        case 5: if (x == 0.0) { f.acc = 0.0; f.seen = true; return false; } break;
    }
    f.seen = true;
    return true;
}

static bool fold_leaves(JdbArray* a, LeafFold& f) {
    if (!a) return true;
    if (arr_all_num(a)) {
        for (int64_t i = 0; i < a->length; i++)
            if (!fold_one(f, a->data[i])) return false;
        return true;
    }
    for (int64_t i = 0; i < a->length; i++) {
        int k = cell_kind(a, i);
        double x = 0.0;
        if (k == JD_TAG_ARR) {
            if (!fold_leaves(decode_inner(a->data[i]), f)) return false;
            continue;
        }
        if (kind_is_num(k)) x = cell_num(a, i);
        else if (k == JD_TAG_STR && f.op >= 4) {
            const char* s = decode_str(a->data[i]);
            x = (s && *s) ? 1.0 : 0.0;
        }
        if (!fold_one(f, x)) return false;
    }
    return true;
}

static double fold_array(JdbArray* a, int op, double init) {
    LeafFold f{ op, init, false };
    fold_leaves(a, f);
    return f.acc;
}

double jdb_array_sum(JdbArray* arr) { return fold_array(arr, 0, 0.0); }

// Reduce a matrix along one axis. dim 0 walks down the rows and yields one
// value per column; dim 1 walks across each row. Mirrors reduce_along_axis
// in the interpreter; the op codes match JdbReduceOp there.
//   0 sum  1 min  2 max  3 product  4 mean
//   5 median  6 variance  7 stdev  8 any  9 all
static void shape_error(int64_t n, int64_t m);

// The answer of a shape algorithm, rows included, with its uniform arrays
// back on their array-wide bits; every row of the answer is its own.
static JdbArray* settle_shape(JdbArray* r) {
    if (!r) return r;
    if (arr_tagged(r)) {
        for (int64_t i = 0; i < r->length; i++)
            if (r->elem_tags[i] == JD_TAG_ARR) settle_shape(decode_inner(r->data[i]));
        if (r->length == 0) {
            free(r->elem_tags);
            r->elem_tags = nullptr;
            r->flags &= ~8;
            return r;
        }
    } else if (arr_all_rows(r)) {
        for (int64_t i = 0; i < r->length; i++) settle_shape(decode_inner(r->data[i]));
    }
    return settle_kinds(r);
}

// The native array model for the shape algorithms of jdb_shape.h: a cell is
// a double, a row an array pointer punned into one.
struct RtShape {
    using Arr = JdbArray*;
    using Val = double;
    static int64_t len(JdbArray* a) { return a ? a->length : 0; }
    static bool is_row(JdbArray* a, int64_t i) { return a && ::cell_is_arr(a, i); }
    static JdbArray* row(JdbArray* a, int64_t i) { return decode_inner(a->data[i]); }
    static double num(JdbArray* a, int64_t i) { return ::cell_is_num(a, i) ? cell_num(a, i) : 0.0; }
    static double cell(JdbArray* a, int64_t i) { return cell_is_int(a, i) ? (double)cell_bits(a, i) : a->data[i]; }
    // A fresh answer keeps a tag per cell and every writer sets it, so a row
    // beside numbers is told by its tag; settle_shape gives a uniform answer
    // its array-wide bits back. Without memory for the tags the writers set
    // the array-wide bits.
    static JdbArray* make(int64_t n) { JdbArray* r = jdb_array_new(n); ensure_tags(r); return r; }
    static void put(JdbArray* a, int64_t i, double d) {
        a->data[i] = d;
        if (arr_tagged(a)) a->elem_tags[i] = JD_TAG_F64;
    }
    static void put_num(JdbArray* a, int64_t i, double d) { put(a, i, d); }
    static void put_bool(JdbArray* a, int64_t i, bool b) {
        a->data[i] = b ? 1.0 : 0.0;
        if (arr_tagged(a)) a->elem_tags[i] = JD_TAG_BOOL; else a->flags |= 4;
    }
    static void put_row(JdbArray* a, int64_t i, JdbArray* r) {
        a->data[i] = encode_inner(r);
        if (arr_tagged(a)) tag_cell(a, i, JD_TAG_ARR); else a->flags |= 1;
    }
    // A tagged array keeps bit 0 when some cell is a pointer and bit 1 when
    // some cell is a text, as put_kind does.
    static void tag_cell(JdbArray* a, int64_t i, int kind) {
        a->elem_tags[i] = (int8_t)kind;
        if (kind == JD_TAG_STR || kind == JD_TAG_ARR || kind == JD_TAG_NATIVE_MAP || kind == JD_TAG_OBJ) a->flags |= 1;
        if (kind == JD_TAG_STR) a->flags |= 2;
    }
    // A number written where a cell moved away: in an array of strings the
    // cells become tagged one by one so the number reads as a number.
    static void put_fill(JdbArray* a, int64_t i, double d) {
        if ((a->flags & 2) && !arr_tagged(a)) {
            if (!ensure_tags(a)) { a->data[i] = 0.0; return; }
            a->flags &= ~2;
        }
        if (a->elem_tags) a->elem_tags[i] = JD_TAG_F64;
        a->data[i] = d;
    }
    // Whether cell i holds a row, by the per-cell tags or the array's flags.
    static bool cell_is_row(JdbArray* a, int64_t i) { return ::cell_is_arr(a, i); }
    // A copy of the array down to its leaves, sharing no row with the source;
    // string cells are shared, since an array handed to a builtin never frees
    // its own strings.
    static bool same(JdbArray* a, JdbArray* b) { return a == b; }
    static JdbArray* clone(JdbArray* a) {
        return settle_shape(jdb_shape::take<RtShape>(a, jdb_shape::span_indices(len(a), 0, len(a))));
    }
    // A cell with the tag it carries, when the source keeps tags per cell; a
    // row cell is a clone of the row, so the answer outlives its source.
    // A number of an untagged array whose bits say truth values is one.
    static void copy_cell(JdbArray* out, int64_t k, JdbArray* a, int64_t i) {
        int kind = cell_kind(a, i);
        if (kind == JD_TAG_F64 && !arr_tagged(a) && (a->flags & 4)) kind = JD_TAG_BOOL;
        out->data[k] = kind == JD_TAG_ARR ? encode_inner(clone(decode_inner(a->data[i]))) : a->data[i];
        if (arr_tagged(out)) tag_cell(out, k, kind);
    }
    // What the source says about all its cells: strings, rows, truth values,
    // dates, and room for per-cell tags when it keeps them. An answer that
    // keeps tags of its own takes only the date bit; its cells say the rest.
    static void carry_flags(JdbArray* out, JdbArray* a) {
        if (arr_tagged(out)) { out->flags = 8 | (a->flags & 16); return; }
        out->flags = a->flags;
        if ((a->flags & 8) && a->elem_tags) {
            out->elem_tags = (int8_t*)malloc((size_t)(out->length > 0 ? out->length : 1));
        } else {
            out->flags &= ~8;
        }
    }
    static void drop(JdbArray* a) { if (a) { free(a->data); free(a->elem_tags); free(a); } }
    static void shape_error(int64_t n, int64_t m) { ::shape_error(n, m); }
};

// A builtin that needs a matrix (or a cube) refuses an array whose rows
// differ in length: the error is set and TRUE answered.
static bool refuse_ragged(JdbArray* a, const char* fn) {
    if (!a) return false;
    std::string why = jdb_shape::not_rectangle<RtShape>(a, fn);
    if (why.empty()) return false;
    jdb_err_set(why.c_str(), 11);
    return true;
}

// A reducer along one axis of an n-dimensional array; the axis must exist
// and the rows at every depth must be of one length.
JdbArray* jdb_array_reduce_axis(JdbArray* arr, int64_t dim, int32_t op) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr || arr->length == 0 || !(arr->flags & 1)) return jdb_array_new(0);
        int d = jdb_shape::depth<RtShape>(arr);
        if (dim < 0 || dim >= d) {
            char msg[96];
            snprintf(msg, sizeof msg, "axis %lld is outside a %d-D array", (long long)dim, d);
            jdb_err_set(msg, 11);
            return jdb_array_new(0);
        }
        static const char* const names[] = { "SUM", "MIN", "MAX", "PRODUCT", "MEAN",
                                             "MEDIAN", "VARIANCE", "STDEV", "ANY", "ALL" };
        if (refuse_ragged(arr, (op >= 0 && op <= 9) ? names[op] : "SUM")) return jdb_array_new(0);
        auto reduce_lane = [&](const std::vector<double>& v) -> double {
            if (v.empty()) return 0.0;
            switch (op) {
                case 1: { double m = v[0]; for (double d : v) if (d < m) m = d; return m; }
                case 2: { double m = v[0]; for (double d : v) if (d > m) m = d; return m; }
                case 3: { double s = 1.0; for (double d : v) s *= d; return s; }
                case 8: { for (double d : v) if (d != 0.0) return 1.0; return 0.0; }
                case 9: { for (double d : v) if (d == 0.0) return 0.0; return 1.0; }
                case 5: {
                    std::vector<double> s = v;
                    std::sort(s.begin(), s.end());
                    size_t n = s.size();
                    return (n % 2) ? s[n/2] : (s[n/2-1] + s[n/2]) / 2.0;
                }
                default: break;
            }
            double sum = 0.0;
            for (double d : v) sum += d;
            if (op == 0) return sum;
            double mean = sum / (double)v.size();
            if (op == 4) return mean;
            if (v.size() < 2) return 0.0;
            double ss = 0.0;
            for (double d : v) { double x = d - mean; ss += x * x; }
            double var = ss / (double)v.size();
            return (op == 7) ? sqrt(var) : var;
        };
        return settle_shape(jdb_shape::reduce_axis<RtShape>(arr, (int)dim, reduce_lane, op == 8 || op == 9).a);
    }, [] { return jdb_array_new(0); });
}

double jdb_array_product(JdbArray* arr) { return fold_array(arr, 1, 1.0); }
double jdb_array_min(JdbArray* arr) { return fold_array(arr, 2, 0.0); }
double jdb_array_max(JdbArray* arr) { return fold_array(arr, 3, 0.0); }

// SUM, MIN and MAX for a reader that wants a whole number: exact while every
// leaf is a whole number and a sum does not overflow, else the double answer
// cut to a whole number. A double answer outside -2^63 <= d < 2^63, or NaN,
// raises "Integer overflow", as its store into a whole-number slot does.
static inline int64_t whole_cut(double d) {
    if (!(d >= -9223372036854775808.0 && d < 9223372036854775808.0)) {
        jdb_err_set("Integer overflow", 1);
        return 0;
    }
    return (int64_t)d;
}
static bool walk_whole_leaves(const JdbArray* a, const std::function<void(int64_t)>& f, int depth = 0) {
    if (!a) return true;
    if (depth > 256) return false;
    for (int64_t i = 0; i < a->length; i++) {
        int k = cell_kind(a, i);
        if (k == JD_TAG_ARR) {
            if (!walk_whole_leaves(decode_inner(a->data[i]), f, depth + 1)) return false;
            continue;
        }
        if (cell_is_int(a, i)) { f(cell_bits(a, i)); continue; }
        if (!kind_is_num(k)) return false;
        double d = a->data[i];
        if (std::trunc(d) != d || d < -9223372036854775808.0 || d >= 9223372036854775808.0) return false;
        f((int64_t)d);
    }
    return true;
}
int64_t jdb_array_sum_int(JdbArray* arr) {
    int64_t s = 0;
    bool overflow = false;
    bool whole = walk_whole_leaves(arr, [&](int64_t v) {
        uint64_t u = (uint64_t)s + (uint64_t)v;
        int64_t r = (int64_t)u;
        if (((s ^ r) & (v ^ r)) < 0) overflow = true;
        s = r;
    });
    return whole && !overflow ? s : whole_cut(jdb_array_sum(arr));
}
// A leaf by its exact value: a whole-number cell keeps its bits, every other
// number is its double, a leaf that is no number counts as 0.
struct ExactLeaf { bool is_int; int64_t i; double d; };
// -1, 0 or 1 for a whole number against a double, 2 when the double is NaN.
static int cmp_int_double(int64_t i, double d) {
    if (d != d) return 2;
    if (d >= 9223372036854775808.0) return -1;
    if (d < -9223372036854775808.0) return 1;
    double t = std::trunc(d);
    int64_t ti = (int64_t)t;
    if (i != ti) return i < ti ? -1 : 1;
    return d > t ? -1 : d < t ? 1 : 0;
}
static bool exact_less(const ExactLeaf& x, const ExactLeaf& y) {
    if (x.is_int && y.is_int) return x.i < y.i;
    if (!x.is_int && !y.is_int) return x.d < y.d;
    if (x.is_int) return cmp_int_double(x.i, y.d) == -1;
    return cmp_int_double(y.i, x.d) == 1;
}
static void walk_exact_leaves(JdbArray* a, const std::function<void(const ExactLeaf&)>& f) {
    if (!a) return;
    for (int64_t i = 0; i < a->length; i++) {
        int k = cell_kind(a, i);
        if (k == JD_TAG_ARR) { walk_exact_leaves(decode_inner(a->data[i]), f); continue; }
        if (cell_is_int(a, i)) f(ExactLeaf{ true, cell_bits(a, i), 0.0 });
        else f(ExactLeaf{ false, 0, kind_is_num(k) ? cell_num(a, i) : 0.0 });
    }
}
static int64_t whole_extreme(JdbArray* arr, bool largest) {
    bool seen = false;
    int64_t m = 0;
    bool whole = walk_whole_leaves(arr, [&](int64_t v) {
        if (!seen || (largest ? v > m : v < m)) { m = v; seen = true; }
    });
    if (whole) return m;
    // A leaf with a fraction or outside the range: the extreme by exact value;
    // a whole-number cell answers itself, a double is cut.
    ExactLeaf best{ false, 0, 0.0 };
    seen = false;
    walk_exact_leaves(arr, [&](const ExactLeaf& x) {
        if (!seen || (largest ? exact_less(best, x) : exact_less(x, best))) { best = x; seen = true; }
    });
    return best.is_int ? best.i : whole_cut(best.d);
}
int64_t jdb_array_min_int(JdbArray* arr) { return whole_extreme(arr, false); }
int64_t jdb_array_max_int(JdbArray* arr) { return whole_extreme(arr, true); }
int64_t jdb_array_any(JdbArray* arr) { return fold_array(arr, 4, 0.0) != 0.0; }

// Dot product on flat double buffers, past the bridge's
// jdbarray_to_value conversion, which allocates 2*N Values before the
// loop starts. At 4M elements that is 7 ms here against 91 ms through
// the conversion.
double jdb_array_dot(JdbArray* a, JdbArray* b) {
    if (!a || !b) return 0.0;
    for (const JdbArray* v : { a, b })
        if (!arr_all_num(v))
            for (int64_t i = 0; i < v->length; i++)
                if (cell_kind(v, i) == JD_TAG_ARR || cell_kind(v, i) == JD_TAG_NATIVE_MAP) {
                    jdb_err_set("DOT takes two vectors of numbers; an argument holds an array or a map", 11);
                    return 0.0;
                }
    int64_t n = a->length < b->length ? a->length : b->length;
    double s = 0.0;
    if (arr_all_num(a) && arr_all_num(b)) {
        for (int64_t i = 0; i < n; i++) s += a->data[i] * b->data[i];
        return s;
    }
    for (int64_t i = 0; i < n; i++)
        if (cell_is_num(a, i) && cell_is_num(b, i)) s += cell_num(a, i) * cell_num(b, i);
    return s;
}

int64_t jdb_array_all(JdbArray* arr) { return fold_array(arr, 5, 1.0) != 0.0; }

struct RtShape;
JdbArray* jdb_array_reverse(JdbArray* arr);

// Whether cell i holds a string, by the per-cell tags or the array's flag.
static bool rt_cell_is_str(JdbArray* arr, int64_t i) {
    if ((arr->flags & 8) && arr->elem_tags) return arr->elem_tags[i] == JD_TAG_STR;
    return (arr->flags & 2) != 0;
}

static const char* rt_cell_str(JdbArray* arr, int64_t i) {
    union { double d; int64_t b; } u; u.d = arr->data[i];
    const char* p = (const char*)(intptr_t)u.b;
    return p ? p : "";
}

// Orders indices by the cells they name: strings by content, numbers by
// value, a string after every number. Used by SORT and GRADE.
// n < d exactly, for a whole number and a double.
static bool int_below_double(int64_t n, double d) {
    if (d != d) return false;
    if (d >= 9223372036854775808.0) return true;
    if (d < -9223372036854775808.0) return false;
    double t = std::trunc(d);
    int64_t ti = (int64_t)t;
    return n < ti || (n == ti && d > t);
}
// Two number cells in order, an I64 cell by its exact integer.
static bool num_cell_less(const JdbArray* a, int64_t i, int64_t j) {
    bool ii = cell_is_int(a, i), ij = cell_is_int(a, j);
    if (!ii && !ij) return a->data[i] < a->data[j];
    if (ii && ij) return cell_bits(a, i) < cell_bits(a, j);
    if (ii) return int_below_double(cell_bits(a, i), a->data[j]);
    int64_t n = cell_bits(a, j);
    double d = a->data[i];
    return d == d && !int_below_double(n, d) && !(std::trunc(d) == d && d >= -9223372036854775808.0 &&
                                                  d < 9223372036854775808.0 && (int64_t)d == n);
}

// The number a cell orders by: its value, or 0 for a cell that holds no
// number and no text (a row, a map, NONE).
static double order_num(const JdbArray* a, int64_t i) {
    return cell_is_num(a, i) ? cell_num(a, i) : 0.0;
}
static bool order_num_less(const JdbArray* a, int64_t i, int64_t j) {
    if (cell_is_num(a, i) && cell_is_num(a, j)) return num_cell_less(a, i, j);
    return order_num(a, i) < order_num(a, j);
}

static void jdb_order_indices(JdbArray* arr, std::vector<int64_t>& idx) {
    // A VM value (a text a channel handed over) is read once, as the text or
    // number it holds, and ordered as one.
    bool has_vm = false;
    if ((arr->flags & 8) && arr->elem_tags && g_jdrt_handle)
        for (int64_t i = 0; i < arr->length && !has_vm; i++)
            has_vm = arr->elem_tags[i] == JD_TAG_VM_HANDLE;
    if (has_vm) {
        std::vector<int8_t> is_str((size_t)arr->length, 0);
        std::vector<std::string> text((size_t)arr->length);
        std::vector<double> num((size_t)arr->length, 0.0);
        for (int64_t i = 0; i < arr->length; i++) {
            if (arr->elem_tags[i] == JD_TAG_VM_HANDLE) {
                union { double d; int64_t b; } u; u.d = arr->data[i];
                if (jdrt_val_kind(g_jdrt_handle, u.b) == 3) {
                    const char* s = jdrt_val_to_str(g_jdrt_handle, u.b);
                    text[(size_t)i] = s ? s : "";
                    if (s) jdrt_str_free((char*)s);
                    is_str[(size_t)i] = 1;
                } else {
                    num[(size_t)i] = jdrt_val_to_f64(g_jdrt_handle, u.b);
                }
            } else if (rt_cell_is_str(arr, i)) {
                text[(size_t)i] = rt_cell_str(arr, i);
                is_str[(size_t)i] = 1;
            } else {
                num[(size_t)i] = order_num(arr, i);
            }
        }
        idx = jdb_shape::order(arr->length, [&](int64_t a, int64_t b) {
            bool sa = is_str[(size_t)a] != 0, sb = is_str[(size_t)b] != 0;
            if (sa && sb) return text[(size_t)a] < text[(size_t)b];
            if (sa != sb) return !sa;
            return num[(size_t)a] < num[(size_t)b];
        });
        return;
    }
    if (!arr_tagged(arr)) {
        // Rows only: every cell orders as 0, so the order stays.
        if (arr_all_rows(arr)) {
            idx.resize((size_t)arr->length);
            for (int64_t i = 0; i < arr->length; i++) idx[(size_t)i] = i;
            return;
        }
        idx = jdb_shape::order(arr->length, [&](int64_t a, int64_t b) {
            bool sa = rt_cell_is_str(arr, a), sb = rt_cell_is_str(arr, b);
            if (sa && sb) return strcmp(rt_cell_str(arr, a), rt_cell_str(arr, b)) < 0;
            if (sa != sb) return !sa;
            return arr->data[a] < arr->data[b];
        });
        return;
    }
    // Rounding to a double keeps the order, so two cells whose doubles
    // differ are in the order of their doubles; only equal ones are asked
    // for their exact numbers.
    NumView nv(arr);
    if (nv.active) {
        std::vector<double> approx(arr->data, arr->data + arr->length);
        for (int64_t p : nv.ints) approx[(size_t)p] = cell_num(arr, p);
        idx = jdb_shape::order(arr->length, [&](int64_t a, int64_t b) {
            if (approx[a] != approx[b]) return approx[a] < approx[b];
            return num_cell_less(arr, a, b);
        });
        return;
    }
    idx = jdb_shape::order(arr->length, [&](int64_t a, int64_t b) {
        bool sa = rt_cell_is_str(arr, a), sb = rt_cell_is_str(arr, b);
        if (sa && sb) return strcmp(rt_cell_str(arr, a), rt_cell_str(arr, b)) < 0;
        if (sa != sb) return !sa;
        return order_num_less(arr, a, b);
    });
}

// The tag of a cell of an array that keeps none per cell: its array-wide
// flags name the kind of every cell.
static int8_t jdb_tag_from_flags(int32_t flags) {
    if (flags & 2) return JD_TAG_STR;
    if (flags & 1) return JD_TAG_ARR;
    if (flags & 4) return JD_TAG_BOOL;
    if (flags & 16) return JD_TAG_DATE;
    return JD_TAG_F64;
}

JdbArray* jdb_array_append(JdbArray* arr, double val) {
    return jdb_guard([&]() -> JdbArray* {
        int64_t newlen = arr ? arr->length + 1 : 1;
        auto* r = jdb_array_new(newlen);
        if (arr) memcpy(r->data, arr->data, arr->length * sizeof(double));
        r->data[newlen - 1] = val;
        // The new cell is a number. After cells of another kind every cell
        // carries its own tag; an empty array's bits say nothing.
        if (arr && arr->length > 0) {
            if (arr_tagged(arr)) {
                r->flags = arr->flags & ~4;
                r->elem_tags = (int8_t*)malloc(newlen);
                memcpy(r->elem_tags, arr->elem_tags, arr->length);
                r->elem_tags[newlen - 1] = (int8_t)JD_TAG_F64;
            } else if (arr->flags & (7 | 16)) {
                r->elem_tags = (int8_t*)malloc(newlen);
                memset(r->elem_tags, jdb_tag_from_flags(arr->flags), (size_t)arr->length);
                r->elem_tags[newlen - 1] = (int8_t)JD_TAG_F64;
                r->flags = (arr->flags & 3) | 8;
            } else {
                r->flags = arr->flags;
            }
        }
        return r;
    }, [] { return jdb_array_new(0); });
}

// Append a value carrying its own JdTag. Allocates the per-element tags
// array on first tagged append and sets the JD_ARR_FLAG_TAGGED bit.
// Used by ARRAY_LITERAL codegen when an element is RUNTIME-tagged
// (e.g. `[m{"name"}, m{"age"}, m{"email"}]` from map-of-mixed-types) -
// without per-cell tags the consumer can't tell strings from numbers.
// Writes a cell together with the kind it holds, so an array whose
// cells are of different kinds can be read back one cell at a time.
// `handed` is what the compiled write says about a text: JDB_TEXT_HANDED,
// the text was made for this write and the cell takes it as it is;
// JDB_TEXT_LASTING, it is a literal of the program, which nothing frees;
// JDB_TEXT_LENT, it is someone else's, and the cell takes its own copy.
enum { JDB_TEXT_LENT = 0, JDB_TEXT_HANDED = 1, JDB_TEXT_LASTING = 2 };
static void array_set_tagged(JdbArray* arr, int64_t idx, double val, int32_t tag, int32_t handed);
static bool rc_owns_texts(uintptr_t k);
static bool rc_on_owner();

// Whether a cell of arr stores its own copy of a text. A literal is kept
// as it is where no cell text is ever freed: in an array that does not own
// its texts, written on the thread the counts belong to.
static bool cell_copies_text(const JdbArray* arr, int32_t handed) {
    if (handed == JDB_TEXT_HANDED) return false;
    if (handed == JDB_TEXT_LASTING) return !rc_on_owner() || rc_owns_texts((uintptr_t)arr);
    return true;
}

void jdb_array_set_tagged(JdbArray* arr, int64_t idx, double val, int32_t tag) {
    array_set_tagged(arr, idx, val, tag, JDB_TEXT_LENT);
}

void jdb_array_set_tagged_handed(JdbArray* arr, int64_t idx, double val, int32_t tag, int32_t handed) {
    array_set_tagged(arr, idx, val, tag, handed);
}

static void array_set_tagged(JdbArray* arr, int64_t idx, double val, int32_t tag, int32_t handed) {
    g_kept_arr = nullptr;
    if (!arr || idx < 0 || idx >= arr->length) {
        jdb_index_out_of_bounds(idx);
        return;
    }
    if (tag == JD_TAG_ARR && cell_is_arr(arr, idx) &&
        memcmp(&arr->data[idx], &val, sizeof val) == 0 && cell_kept(arr, idx)) return;
    if (write_into_row(arr, idx, val, tag)) return;
    if (!ensure_tags(arr)) return;
    if (tag == JD_TAG_STR || tag == JD_TAG_ARR || tag == JD_TAG_NATIVE_MAP || tag == JD_TAG_OBJ)
        arr->flags |= 1;
    if (rc_holds_rows(arr)) rc_implicit_overwrite(arr, idx);
    if (tag == JD_TAG_STR && trc_on()) {
        union { double d; int64_t i; } u; u.d = val;
        u.i = (int64_t)(intptr_t)trc_into_cell(arr, (const char*)(intptr_t)u.i, handed);
        val = u.d;
    } else if (tag == JD_TAG_STR && cell_copies_text(arr, handed)) {
        union { double d; int64_t i; } u; u.d = val;
        u.i = (int64_t)(intptr_t)jdb_str_dup_binary((const char*)(intptr_t)u.i);
        val = u.d;
    }
    rc_drop_cell_text(arr, idx);
    if (tag == JD_TAG_STR) arr->flags |= 2;
    if (arr->flags & JDB_ARR_OWNS_CHILDREN) rc_disown_cell(arr, arr->data[idx]);
    arr->data[idx] = keep_vm_handle(val, tag);
    arr->elem_tags[idx] = (int8_t)tag;
}

void jdrt_tagged_arr_set(void* rt, int64_t val_bits, int32_t val_tag,
                         int64_t idx, int64_t bits, int32_t tag);
void jdrt_tagged_arr_push(void* rt, int64_t h, int64_t bits, int32_t tag);

static int rc_kind_of(uintptr_t k);

void jdb_map_set_tagged(JdbMap* m, const char* key, double val, int32_t tag);
void jdb_map_set_bits(JdbMap* m, const char* key, int64_t bits, int32_t tag);

// A key written on a value whose kind only the running program knows, other
// than a VM value: a native map takes it; anything else, a number among
// them, has no keys, as in the interpreter.
void jdb_tagged_key_set(int64_t base, int32_t base_tag, const char* key, int64_t bits, int32_t tag) {
    if (base_tag != JD_TAG_NATIVE_MAP || !base) {
        jdb_err_set("Cannot index-assign into this type", 99);
        return;
    }
    jdb_map_set_bits((JdbMap*)(intptr_t)base, key, bits, tag);
}

int64_t jdb_array_len(JdbArray* arr);
int64_t jdb_map_count(JdbMap* m);

// An index into a value the compiler knows is a number: the interpreter's
// error, and no container.
void* jdb_index_number(double shown) {
    char text[64];
    jdb_num::format_double(text, sizeof(text), shown, g_punct);
    std::string msg = std::string("Cannot index into ") + text;
    jdb_err_set(msg.c_str(), 99);
    return nullptr;
}

// The instance a value the program types as a TYPE names: an instance the
// runtime made, or the interpreter's error for anything else.
void* jdb_udt_base(int64_t bits, double shown) {
    if (bits && udt_is_live((const void*)(intptr_t)bits)) return (void*)(intptr_t)bits;
    return jdb_index_number(shown);
}

// 1 when the cell stores a VM value by its own per-cell tag, else 0. An
// array without per-cell tags says nothing about a cell, and the bits of a
// cell are never taken as evidence.
int32_t jdb_array_cell_is_vm(JdbArray* arr, int64_t idx) {
    if (!arr || idx < 0 || idx >= arr->length || !arr_tagged(arr)) return 0;
    return arr->elem_tags[idx] == JD_TAG_VM_HANDLE ? 1 : 0;
}

// 1 when a write through cell idx of arr goes by the cell's own tag to the
// tagged chain: the cell stores a VM value, or a native map, which takes a
// number as its key text rather than as a position. Else 0, as above.
int32_t jdb_array_cell_takes_chain(JdbArray* arr, int64_t idx) {
    if (!arr || idx < 0 || idx >= arr->length || !arr_tagged(arr)) return 0;
    int t = arr->elem_tags[idx];
    return t == JD_TAG_VM_HANDLE || t == JD_TAG_NATIVE_MAP ? 1 : 0;
}

// The row cell idx of arr holds, by the cell's kind, ahead of an index into
// it; shown is the cell read as a number. A cell that holds no row raises the
// interpreter's error and answers null.
void* jdb_array_cell_row(JdbArray* arr, int64_t idx, double shown) {
    if (arr && idx >= 0 && idx < arr->length && cell_kind(arr, idx) == JD_TAG_ARR)
        return decode_inner(arr->data[idx]);
    if (arr && idx >= 0 && idx < arr->length && kind_is_num(cell_kind(arr, idx))) {
        char text[64];
        jdb_num::format_double(text, sizeof(text), shown, g_punct);
        std::string msg = std::string("Cannot index into ") + text;
        jdb_err_set(msg.c_str(), 99);
    } else {
        jdb_err_set("Cannot index into this type", 99);
    }
    return nullptr;
}

// The map cell idx of arr holds, by the cell's kind, ahead of a key read on
// it; shown is the cell read as a number. A number or a row raises the
// interpreter's error; NONE answers null, which the key read takes as no map.
void* jdb_array_cell_map(JdbArray* arr, int64_t idx, double shown) {
    if (!arr || idx < 0 || idx >= arr->length) return nullptr;
    int kind = cell_kind(arr, idx);
    if (kind == JD_TAG_NATIVE_MAP) {
        union { double d; uintptr_t u; } p; p.d = arr->data[idx];
        return (void*)p.u;
    }
    if (kind == JD_TAG_NONE) return nullptr;
    if (kind_is_num(kind)) {
        char text[64];
        jdb_num::format_double(text, sizeof(text), shown, g_punct);
        std::string msg = std::string("Cannot index into ") + text;
        jdb_err_set(msg.c_str(), 99);
    } else {
        jdb_err_set("Cannot index into this type", 99);
    }
    return nullptr;
}

// A key written on an f64 slot: the slot holds a number, which has no keys;
// that raises the interpreter's error and answers null.
void* jdb_slot_map_for_write(double slot) {
    (void)slot;
    jdb_err_set("Cannot index-assign into this type", 99);
    return nullptr;
}

static bool tagged_arr_put(int64_t base, int32_t base_tag, int64_t idx, int64_t bits, int32_t tag,
                           bool scatter, int32_t handed);

// A position written on a value whose kind only the running program knows.
// A native array takes the cell with its kind; a map or a VM value goes to
// the bridge; a value without cells is an error, as in the interpreter.
// A native array stores its own copy of a text.
void jdb_tagged_arr_set(int64_t base, int32_t base_tag, int64_t idx, int64_t bits, int32_t tag) {
    tagged_arr_put(base, base_tag, idx, bits, tag, false, JDB_TEXT_LENT);
}

// As jdb_tagged_arr_set, with what the compiled write says about a text
// (see array_set_tagged). Answers 1 when a cell took a handed text as it is;
// on 0 the text is still the caller's to let go of: a map or a VM value
// copied it, or the write was refused.
int32_t jdb_tagged_arr_set_handed(int64_t base, int32_t base_tag, int64_t idx, int64_t bits,
                                  int32_t tag, int32_t handed) {
    return tagged_arr_put(base, base_tag, idx, bits, tag, false, handed) ? 1 : 0;
}

// The write of jdb_tagged_arr_set. A scatter replaces each cell outright, as
// the interpreter does: a number over a row does not fill the row, the array
// lets go of what the cell held, and a number into an array of plain
// numbers stays without per-cell tags.
// Answers whether a cell took a handed text as it is.
static bool tagged_arr_put(int64_t base, int32_t base_tag, int64_t idx, int64_t bits, int32_t tag,
                           bool scatter, int32_t handed) {
    g_kept_arr = nullptr;
    if (base_tag == JD_TAG_ARR) {
        JdbArray* arr = (JdbArray*)(intptr_t)base;
        if (!arr) return false;
        if (idx < 0 || idx >= arr->length) { jdb_index_out_of_bounds(idx); return false; }
        // A whole number the double cannot hold keeps its bits in an I64 cell.
        bool int_bits = tag == JD_TAG_I64 && !int_exact_as_double(bits) && !known_row(arr, idx);
        double d;
        if (int_bits) memcpy(&d, &bits, sizeof d);
        else if (tag == JD_TAG_I64 || tag == JD_TAG_BOOL) d = (double)bits;
        else memcpy(&d, &bits, sizeof d);
        // Without memory for the tags the cell keeps the double of the number.
        if (int_bits && !ensure_tags(arr)) { int_bits = false; d = (double)bits; }
        // A value written back into the cell it was read from stays as it is.
        if (int_bits ? cell_is_int(arr, idx) && cell_bits(arr, idx) == bits
                     : tag != JD_TAG_STR && memcmp(&arr->data[idx], &d, sizeof d) == 0 && cell_kept(arr, idx))
            return false;
        if (!scatter && write_into_row(arr, idx, d, tag)) return false;
        // The cell takes a text as a plain cell write does: a handed one as it
        // is, any other as its own copy. A scatter is never handed a text: its
        // texts are the cells of another array or one text written to several
        // cells, and no cell may share them.
        bool kept = tag == JD_TAG_STR && handed == JDB_TEXT_HANDED;
        if (tag == JD_TAG_STR && trc_on()) {
            char* t = trc_into_cell(arr, (const char*)(intptr_t)bits, handed);
            memcpy(&d, &t, sizeof d);
        } else if (tag == JD_TAG_STR && cell_copies_text(arr, handed)) {
            char* copy = jdb_str_dup_binary((const char*)(intptr_t)bits);
            memcpy(&d, &copy, sizeof d);
        }
        // The text the cell held goes, a row of the array is let out; the
        // counts of a container in the cell are the caller's, as they were
        // when this write went through the bridge, except in a scatter.
        rc_drop_cell_text(arr, idx);
        if (rc_holds_rows(arr)) rc_implicit_overwrite(arr, idx);
        if (scatter && (arr->flags & JDB_ARR_OWNS_CHILDREN)) rc_disown_cell(arr, arr->data[idx]);
        if (scatter && !int_bits && (tag == JD_TAG_F64 || tag == JD_TAG_I64) && arr_all_num(arr)) {
            arr->data[idx] = d;
            return false;
        }
        arr->data[idx] = keep_vm_handle(d, tag);
        if (!ensure_tags(arr)) return kept;
        int32_t kind = int_bits ? JD_TAG_I64 : tag == JD_TAG_I64 ? JD_TAG_F64 : tag;
        if (kind == JD_TAG_STR || kind == JD_TAG_ARR || kind == JD_TAG_NATIVE_MAP || kind == JD_TAG_OBJ) arr->flags |= 1;
        if (kind == JD_TAG_STR) arr->flags |= 2;
        arr->elem_tags[idx] = (int8_t)kind;
        return kept;
    }
    if (base_tag == JD_TAG_NATIVE_MAP || base_tag == JD_TAG_VM_HANDLE) {
        if (g_jdrt_handle) jdrt_tagged_arr_set(g_jdrt_handle, base, base_tag, idx, bits, tag);
        return false;
    }
    if (base_tag == JD_TAG_NONE) return false;
    jdb_err_set("Cannot index-assign into this type", 11);
    return false;
}

// PUSH on an array whose kind only the running program knows: a VM array
// grows inside the VM and keeps its handle, any other goes to
// jdb_array_push. Answers what the holder of the array keeps.
JdbArray* jdb_array_push_int(JdbArray* arr, int64_t v);
JdbArray* jdb_tagged_arr_push(int64_t base, int32_t base_tag, double val, int32_t tag) {
    int64_t bits;
    memcpy(&bits, &val, 8);
    if (base_tag == JD_TAG_VM_HANDLE) {
        if (g_jdrt_handle) jdrt_tagged_arr_push(g_jdrt_handle, base, bits, tag);
        return (JdbArray*)(intptr_t)base;
    }
    if (base_tag != JD_TAG_ARR) {
        jdb_err_set("PUSH: the first argument must be an array", 11);
        return (JdbArray*)(intptr_t)base;
    }
    if (tag == JD_TAG_I64) return jdb_array_push_int((JdbArray*)(intptr_t)base, bits);
    return jdb_array_push((JdbArray*)(intptr_t)base, val, tag);
}

extern "C" void jdrt_obj_set_tagged(void* rt, int64_t h, const char* key, int64_t bits, int32_t tag);
extern "C" void jdb_rc_adopt_cell(int64_t parent_bits, int64_t idx, int64_t child_bits);
extern "C" void jdb_rc_adopt(int64_t parent_bits, int64_t child_bits);
extern "C" void jdb_array_drop_unstored(JdbArray* arr, int64_t idx, JdbArray* lit);
extern "C" void jdb_rc_pin(int64_t bits);

// A position from a number: one outside the int64 range (or NaN) is -1,
// which the bounds check refuses.
static int64_t key_position(double d) {
    if (!(d >= -9.0e18 && d <= 9.0e18)) return -1;
    return (int64_t)d;
}

// A key known only when the line runs: true with `key` set for a text,
// false with `idx` set for a number.
static bool decode_key(int64_t key_bits, int32_t key_tag, std::string& key, int64_t& idx) {
    if (key_tag == JD_TAG_VM_HANDLE && g_jdrt_handle) {
        if (jdrt_val_kind(g_jdrt_handle, key_bits) == 3) {
            const char* s = jdrt_val_to_str(g_jdrt_handle, key_bits);
            key = s ? s : "";
            if (s) jdrt_str_free((char*)s);
            return true;
        }
        idx = key_position(jdrt_val_to_f64(g_jdrt_handle, key_bits));
    } else if (key_tag == JD_TAG_STR) {
        const char* s = (const char*)(intptr_t)key_bits;
        key = s ? s : "";
        return true;
    } else if (key_tag == JD_TAG_I64 || key_tag == JD_TAG_BOOL) {
        idx = key_bits;
    } else {
        double d; memcpy(&d, &key_bits, sizeof d);
        idx = key_position(d);
    }
    return false;
}

extern "C" void jdb_rc_adopt_cell_read(int64_t parent_bits, int64_t idx, int64_t child_bits);

// base[positions] = value, as the interpreter scatters: each position of the
// array `pos` gets the value, or for an array value its cells in turn,
// starting over when the positions outnumber them. Positions are read by
// their cells' kinds, as a gather reads them; each cell written keeps the
// kind of what it holds. An array value is not stored itself, only its
// cells, which a container counts as cells read out of it.
static void scatter_set(int64_t base, int32_t base_tag, JdbArray* pos, int64_t bits, int32_t tag,
                        int32_t adopt, int32_t literal) {
    JdbArray* vals = tag == JD_TAG_ARR ? (JdbArray*)(intptr_t)bits : nullptr;
    int64_t npos = pos ? pos->length : 0;
    int64_t nvals = vals ? vals->length : 0;
    if (tag == JD_TAG_ARR && nvals == 0 && npos > 0) {
        jdb_err_set("scatter: no values to write", 13);
        npos = 0;
    }
    for (int64_t k = 0; k < npos; k++) {
        int pk = cell_kind(pos, k);
        int64_t p = !kind_is_num(pk) ? 0 : cell_is_int(pos, k) ? cell_bits(pos, k) : key_position(pos->data[k]);
        if (base_tag == JD_TAG_ARR) {
            JdbArray* arr = (JdbArray*)(intptr_t)base;
            if (!arr) break;
            if (p < 0 || p >= arr->length) {
                std::string msg = "scatter: index " + std::to_string(p) + " out of bounds";
                jdb_err_set(msg.c_str(), 13);
                break;
            }
        }
        int64_t cbits = bits;
        int32_t ctag = tag;
        if (vals) {
            int64_t j = k % nvals;
            int ck = cell_kind(vals, j);
            if (ck == JD_TAG_BOOL) {
                cbits = vals->data[j] != 0.0 ? 1 : 0;
                ctag = JD_TAG_BOOL;
            } else {
                // An I64 cell holds the integer's bits, any other a double
                // or a pointer.
                cbits = cell_bits(vals, j);
                ctag = ck;
            }
        }
        tagged_arr_put(base, base_tag, p, cbits, ctag, true, JDB_TEXT_LENT);
        if (jdb_err_code()) break;
        if (ctag == JD_TAG_ARR || ctag == JD_TAG_NATIVE_MAP) {
            if (base_tag != JD_TAG_ARR) {
                if (vals || adopt) jdb_rc_pin(cbits);
            } else if (vals) {
                jdb_rc_adopt_cell_read(base, p, cbits);
            } else if (adopt) {
                jdb_rc_adopt_cell(base, p, cbits);
            }
        }
    }
    if (literal && vals && base_tag == JD_TAG_ARR)
        jdb_array_drop_unstored((JdbArray*)(intptr_t)base, -1, vals);
}

// base{key} = value where neither the base nor the key has a kind the
// compiler knows: a number is a position, a text (or a VM value holding
// one) a key, as the interpreter decides it when the line runs. With
// `adopt` a container value is counted by where it went, as the fixed
// paths count it: by the cell at a position, by a native map, and held for
// good by a VM object; `literal` is an array literal, which a position
// that lays it over a row lets go of.
void jdb_tagged_any_set(int64_t base, int32_t base_tag, int64_t key_bits, int32_t key_tag,
                        int64_t bits, int32_t tag, int32_t adopt, int32_t literal) {
    if (key_tag == JD_TAG_ARR) {
        scatter_set(base, base_tag, (JdbArray*)(intptr_t)key_bits, bits, tag, adopt, literal);
        return;
    }
    std::string key;
    int64_t idx = -1;
    bool text = decode_key(key_bits, key_tag, key, idx);
    bool container = tag == JD_TAG_ARR || tag == JD_TAG_NATIVE_MAP;
    // A fractional number on a VM map is the key spelled as that number.
    if (!text && key_tag == JD_TAG_F64 && base_tag == JD_TAG_VM_HANDLE && g_jdrt_handle &&
        jdrt_val_kind(g_jdrt_handle, base) == 5) {
        double d; memcpy(&d, &key_bits, sizeof d);
        if (d != (double)idx) {
            char num[64];
            jdb_num::format_double(num, sizeof(num), d, g_punct);
            key = num;
            text = true;
        }
    }
    if (!text) {
        jdb_tagged_arr_set(base, base_tag, idx, bits, tag);
        if (jdb_err_code()) return;
        bool native_arr = base_tag == JD_TAG_ARR;
        if (literal && native_arr && tag == JD_TAG_ARR)
            jdb_array_drop_unstored((JdbArray*)(intptr_t)base, idx, (JdbArray*)(intptr_t)bits);
        if (adopt && container) {
            if (native_arr) jdb_rc_adopt_cell(base, idx, bits);
            else jdb_rc_pin(bits);
        }
        return;
    }
    if (base_tag == JD_TAG_VM_HANDLE) {
        if (g_jdrt_handle) jdrt_obj_set_tagged(g_jdrt_handle, base, key.c_str(), bits, tag);
        if (adopt && container) jdb_rc_pin(bits);
        return;
    }
    jdb_tagged_key_set(base, base_tag, key.c_str(), bits, tag);
    if (adopt && container && !jdb_err_code()) jdb_rc_adopt(base, bits);
}

extern "C" int32_t jdrt_step_write(void* rt, int64_t h, const char* key, int64_t idx,
                                   int32_t leaf, int64_t* out);
extern "C" void jdrt_release_value(void* rt, int64_t h);
extern "C" void jdb_rc_adopt_cell_read(int64_t parent_bits, int64_t idx, int64_t child_bits);
void* jdb_map_get_obj(JdbMap* m, const char* key);
void* jdb_array_step_write(JdbArray* arr, int64_t idx);
static int64_t map_origin_of(const JdbMap* m);
static int64_t map_find_key(const JdbMap* m, const char* key, int32_t* tag, int64_t* bits);

// One step of a chain: (base, base_tag) becomes the container under the key.
// A VM value answers with a new handle, noted in `temps`; a cell of a
// native array steps on with the kind the array gives it.
static bool chain_step(int64_t& base, int32_t& base_tag, int64_t key_bits, int32_t key_tag,
                       std::vector<int64_t>& temps) {
    std::string key;
    int64_t idx = -1;
    bool text = decode_key(key_bits, key_tag, key, idx);
    if (base_tag == JD_TAG_VM_HANDLE && g_jdrt_handle) {
        int64_t child = 0;
        int32_t why = jdrt_step_write(g_jdrt_handle, base, text ? key.c_str() : nullptr,
                                      idx, 0, &child);
        if (why == 2) { jdb_err_set(("Multi-index: out of bounds " + std::to_string(idx)).c_str(), 13); return false; }
        if (why) { jdb_err_set("Multi-index assignment: leaf is not array or object", 99); return false; }
        temps.push_back(child);
        base = child;
        return true;
    }
    if (base_tag == JD_TAG_NATIVE_MAP && base) {
        if (!text) key = std::to_string(idx);
        int32_t t = JD_TAG_NONE;
        int64_t child = 0;
        if (map_find_key((JdbMap*)(intptr_t)base, key.c_str(), &t, &child) < 0) {
            jdb_err_set("Multi-index assignment: leaf is not array or object", 99);
            return false;
        }
        if (t != JD_TAG_ARR && t != JD_TAG_NATIVE_MAP && t != JD_TAG_VM_HANDLE) {
            jdb_map_get_obj((JdbMap*)(intptr_t)base, key.c_str());  // raises
            return false;
        }
        base = child;
        base_tag = t;
        return true;
    }
    if (base_tag == JD_TAG_ARR && base && !text) {
        JdbArray* arr = (JdbArray*)(intptr_t)base;
        if (idx >= 0 && idx < arr->length && (arr->flags & 8) && arr->elem_tags &&
            arr->elem_tags[idx] == JD_TAG_VM_HANDLE) {
            memcpy(&base, &arr->data[idx], sizeof base);
            base_tag = JD_TAG_VM_HANDLE;
            return true;
        }
        void* child = jdb_array_step_write(arr, idx);
        if (!child) return false;
        base = (int64_t)(intptr_t)child;
        base_tag = cell_kind(arr, idx);
        return true;
    }
    jdb_err_set("Cannot index-assign into this type", 99);
    return false;
}

// The whole chain from one root. Answers 1 when the container it ends in
// keeps its own copy of a text value.
static int32_t chain_write(int64_t base, int32_t base_tag, const int64_t* key_bits,
                           const int32_t* key_tags, int32_t n, int64_t bits, int32_t tag,
                           int32_t adopt, int32_t literal, int32_t cell_read) {
    std::vector<int64_t> temps;
    bool ok = true;
    for (int32_t i = 0; ok && i + 1 < n; i++)
        ok = chain_step(base, base_tag, key_bits[i], key_tags[i], temps);
    int32_t copied = 0;
    if (ok) {
        std::string key;
        int64_t idx = -1;
        bool text = decode_key(key_bits[n - 1], key_tags[n - 1], key, idx);
        if (base_tag == JD_TAG_VM_HANDLE && g_jdrt_handle) {
            int64_t none = 0;
            int32_t why = jdrt_step_write(g_jdrt_handle, base, text ? key.c_str() : nullptr,
                                          idx, 1, &none);
            if (why == 2) jdb_err_set(("Multi-index: out of bounds " + std::to_string(idx)).c_str(), 13);
            else if (why) jdb_err_set("Multi-index assignment: leaf is not array or object", 99);
            ok = why == 0;
        }
        if (ok) {
            jdb_tagged_any_set(base, base_tag, key_bits[n - 1], key_tags[n - 1],
                               bits, tag, adopt, literal);
            bool native_arr = base_tag == JD_TAG_ARR;
            copied = !jdb_err_code() && (!native_arr || tag == JD_TAG_STR);
            // A row read out of a matrix is held by the cell it goes to as well.
            if (!jdb_err_code() && native_arr && !adopt && cell_read && tag == JD_TAG_ARR)
                jdb_rc_adopt_cell_read(base, idx, bits);
        }
    }
    for (int64_t h : temps) jdrt_release_value(g_jdrt_handle, h);
    return copied;
}

// base{k1}[k2]...{kn} = value where a key's kind is known only when the line
// runs. A map parameter that is a copy of a VM map writes the caller's map too.
int32_t jdb_tagged_chain_set(int64_t base, int32_t base_tag, const int64_t* key_bits,
                             const int32_t* key_tags, int32_t n, int64_t bits, int32_t tag,
                             int32_t adopt, int32_t literal, int32_t cell_read) {
    if (base_tag == JD_TAG_NATIVE_MAP && base) {
        int64_t origin = map_origin_of((JdbMap*)(intptr_t)base);
        if (origin) {
            chain_write(origin, JD_TAG_VM_HANDLE, key_bits, key_tags, n, bits, tag, 0, 0, 0);
            if (jdb_err_code()) return 0;
        }
    }
    return chain_write(base, base_tag, key_bits, key_tags, n, bits, tag, adopt, literal, cell_read);
}

JdbArray* jdb_array_append_tagged(JdbArray* arr, double val, int32_t tag) {
    return jdb_guard([&]() -> JdbArray* {
        // A number held in a VM value is stored as the number, so the
        // array's own builtins (MEAN, MIN, SORT) read it.
        if (tag == JD_TAG_VM_HANDLE && g_jdrt_handle) {
            union { double d; int64_t i; } u; u.d = val;
            int32_t kind = jdrt_val_kind(g_jdrt_handle, u.i);
            if (kind == 2 || kind == 1) {
                val = jdrt_val_to_f64(g_jdrt_handle, u.i);
                tag = kind == 2 ? jdrt_val_num_tag(g_jdrt_handle, u.i) : JD_TAG_BOOL;
            }
        }
        int64_t newlen = arr ? arr->length + 1 : 1;
        auto* r = jdb_array_new(newlen);
        if (arr) memcpy(r->data, arr->data, arr->length * sizeof(double));
        r->data[newlen - 1] = keep_vm_handle(val, tag);
        int32_t base_flags = arr ? arr->flags : 0;
        r->flags = base_flags | 8;  // bit 3: tagged elements present
        r->elem_tags = (int8_t*)malloc(newlen);
        if (arr && arr->elem_tags)
            memcpy(r->elem_tags, arr->elem_tags, arr->length);
        else if (arr)
            for (int64_t i = 0; i < arr->length; i++)
                r->elem_tags[i] = jdb_tag_from_flags(arr->flags);
        r->elem_tags[newlen - 1] = (int8_t)tag;
        auto keep_kind = [&](int32_t bit, bool cell_is) {
            if (cell_is) { if (newlen == 1 || (base_flags & bit)) r->flags |= bit; else r->flags &= ~bit; }
            else r->flags &= ~bit;
        };
        keep_kind(2, tag == JD_TAG_STR);
        keep_kind(1, tag == JD_TAG_ARR || tag == JD_TAG_STR);
        keep_kind(4, tag == JD_TAG_BOOL);
        return r;
    }, [] { return jdb_array_new(0); });
}

// An array literal is built one cell at a time; each step's array belongs
// to nobody but the next step, which frees it.
static void array_free_shallow(JdbArray* a) {
    if (!a) return;
    free(a->data);
    free(a->elem_tags);
    free(a);
}

// Room for one more cell in a literal's array, doubled as it grows, so a
// literal of n cells copies O(n) cells rather than O(n*n).
static void lit_room(JdbArray* a) {
    if (a->length < a->capacity) return;
    int64_t grown = a->capacity < 8 ? 8 : a->capacity * 2;
    double* data = (double*)realloc(a->data, (size_t)grown * sizeof(double));
    if (!data) throw std::bad_alloc();
    a->data = data;
    if (a->elem_tags) {
        int8_t* tags = (int8_t*)realloc(a->elem_tags, (size_t)grown);
        if (!tags) throw std::bad_alloc();
        a->elem_tags = tags;
    }
    a->capacity = grown;
}

// The array is the literal's own until it is done, so it grows in place; the
// cells and flags come out as jdb_array_append and _append_tagged make them.
JdbArray* jdb_array_lit_append(JdbArray* arr, double val) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_append(nullptr, val);
        lit_room(arr);
        arr->data[arr->length] = val;
        if (arr->elem_tags) arr->elem_tags[arr->length] = (int8_t)JD_TAG_F64;
        arr->length++;
        return arr;
    }, [] { return jdb_array_new(0); });
}

JdbArray* jdb_array_lit_append_tagged(JdbArray* arr, double val, int32_t tag) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_append_tagged(nullptr, val, tag);
        int32_t base_flags = arr->flags;
        if (!arr->elem_tags) {
            int64_t cap = arr->capacity > arr->length ? arr->capacity : arr->length;
            int8_t* tags = (int8_t*)malloc((size_t)(cap > 0 ? cap : 1));
            if (!tags) throw std::bad_alloc();
            for (int64_t i = 0; i < arr->length; i++)
                tags[i] = jdb_tag_from_flags(arr->flags);
            arr->elem_tags = tags;
        }
        lit_room(arr);
        arr->data[arr->length] = keep_vm_handle(val, tag);
        arr->elem_tags[arr->length] = (int8_t)tag;
        arr->flags = base_flags | 8;
        bool first = arr->length == 0;
        auto keep_kind = [&](int32_t bit, bool cell_is) {
            if (cell_is) { if (first || (base_flags & bit)) arr->flags |= bit; else arr->flags &= ~bit; }
            else arr->flags &= ~bit;
        };
        keep_kind(2, tag == JD_TAG_STR);
        keep_kind(1, tag == JD_TAG_ARR || tag == JD_TAG_STR);
        keep_kind(4, tag == JD_TAG_BOOL);
        arr->length++;
        return arr;
    }, [] { return jdb_array_new(0); });
}

// Whole numbers into cells. One the double holds exactly goes in as a number,
// the way the double paths put it; any other is written through the same path
// and its cell then says I64, so the cell holds the integer's 64 bits.
static inline void mark_int_cell(JdbArray* a, int64_t i) {
    if (a && i >= 0 && i < a->length && arr_tagged(a)) a->elem_tags[i] = (int8_t)JD_TAG_I64;
}

JdbArray* jdb_array_lit_append_int(JdbArray* arr, int64_t v) {
    int32_t tag;
    double slot = int_slot(v, &tag);
    if (tag == JD_TAG_F64) return jdb_array_lit_append(arr, slot);
    JdbArray* r = jdb_array_lit_append_tagged(arr, slot, JD_TAG_F64);
    if (r) mark_int_cell(r, r->length - 1);
    return r;
}

JdbArray* jdb_array_push_int(JdbArray* arr, int64_t v) {
    int32_t tag;
    double slot = int_slot(v, &tag);
    int64_t before = arr ? arr->length : 0;
    JdbArray* r = jdb_array_push(arr, slot, JD_TAG_F64);
    if (r && tag == JD_TAG_I64 && r->length == before + 1) mark_int_cell(r, r->length - 1);
    return r;
}

JdbArray* jdb_array_append_int(JdbArray* arr, int64_t v) {
    int32_t tag;
    double slot = int_slot(v, &tag);
    if (tag == JD_TAG_F64) return jdb_array_append(arr, slot);
    JdbArray* r = jdb_array_append_tagged(arr, slot, JD_TAG_F64);
    if (r) mark_int_cell(r, r->length - 1);
    return r;
}

void jdb_array_set_int(JdbArray* arr, int64_t idx, int64_t v) {
    int32_t tag;
    double slot = int_slot(v, &tag);
    // A number written over a row fills the row with its double.
    if (tag == JD_TAG_F64 || !arr || idx < 0 || idx >= arr->length || known_row(arr, idx)) {
        jdb_array_set(arr, idx, (double)v);
        return;
    }
    jdb_array_set_tagged(arr, idx, slot, JD_TAG_F64);
    mark_int_cell(arr, idx);
}

// The whole number a cell holds: an I64 cell's bits, any other number cut
// toward zero as a double is; a number cell outside the range raises
// "Integer overflow".
int64_t jdb_array_get_int(JdbArray* arr, int64_t idx) {
    if (arr && idx >= 0 && idx < arr->length && cell_is_int(arr, idx)) {
        return cell_bits(arr, idx);
    }
    if (arr && idx >= 0 && idx < arr->length && cell_is_num(arr, idx))
        return whole_cut(jdb_array_get(arr, idx));
    return (int64_t)jdb_array_get(arr, idx);
}

// Read element + its per-cell JdTag. If no tags array, falls back to the
// existing classifier so callers always get a sensible tag.
double jdb_array_get_tagged(JdbArray* arr, int64_t idx, int32_t* out_tag) {
    if (!arr || idx < 0 || idx >= arr->length) {
        if (out_tag) *out_tag = JD_TAG_NONE;
        jdb_index_out_of_bounds(idx);
        return 0.0;
    }
    if (arr->flags & (1 | 8)) rc_cell_out(arr, idx);
    double v = arr->data[idx];
    if (out_tag) {
        if (arr->elem_tags && (arr->flags & 8)) {
            *out_tag = (int32_t)arr->elem_tags[idx];
        } else {
            // Fall back to flag-based / heuristic classifier.
            *out_tag = jdb_array_classify_elem(arr, v);
        }
        // A bool cell holds a real double, an I64 cell the integer's bits;
        // the caller reads the returned bits as the integer its tag names.
        if (*out_tag == JD_TAG_BOOL || (*out_tag == JD_TAG_I64 && !cell_is_int(arr, idx))) {
            int64_t iv = (int64_t)v;
            memcpy(&v, &iv, sizeof v);
        }
    }
    return v;
}

JdbArray* jdb_array_append_arr(JdbArray* a, JdbArray* b) {
    // A TYPE instance travels as a pointer like an array but is one value:
    // it becomes one cell holding the instance.
    if (b && udt_is_live(b)) {
        double d;
        int64_t bits = (int64_t)(intptr_t)b;
        memcpy(&d, &bits, sizeof d);
        return jdb_array_append_tagged(a, d, JD_TAG_OBJ);
    }
    // So is a closure that arrives where an array is expected: its pointer
    // becomes one cell.
    if (b && closure_is_live(b)) {
        double d;
        int64_t bits = (int64_t)(intptr_t)b;
        memcpy(&d, &bits, sizeof d);
        return jdb_array_append_tagged(a, d, JD_TAG_FUNCREF);
    }
    return jdb_guard([&]() -> JdbArray* {
        int64_t alen = a ? a->length : 0;
        int64_t blen = b ? b->length : 0;
        auto* r = jdb_array_new(alen + blen);
        if (a) memcpy(r->data,        a->data, alen * sizeof(double));
        if (b) memcpy(r->data + alen, b->data, blen * sizeof(double));
        // Propagate the per-element-type flags. Either input being a string-
        // array (or nested-array) marks the merged result the same way, so
        // PRINT / INDEX paths that consult the runtime flag still see strings.
        // An empty side holds no cell, so its bits name no kind.
        int32_t fa = alen > 0 ? a->flags : 0;
        int32_t fb = blen > 0 ? b->flags : 0;
        r->flags |= (fa | fb) & 7;
        // The date bit stays only when every cell is a date.
        r->flags |= (alen == 0 ? fb : blen == 0 ? fa : fa & fb) & 16;
        // When either side carries per-cell tags, or the two sides hold
        // different kinds, every cell of the result gets its own tag.
        bool tagged = ((fa & 8) && a && a->elem_tags) || ((fb & 8) && b && b->elem_tags) ||
                      (alen > 0 && blen > 0 && (fa & (7 | 16)) != (fb & (7 | 16)));
        if (tagged) {
            r->elem_tags = (int8_t*)malloc((size_t)(alen + blen > 0 ? alen + blen : 1));
            for (int64_t i = 0; i < alen; i++)
                r->elem_tags[i] = (a->elem_tags && (fa & 8)) ? a->elem_tags[i]
                                                            : (int8_t)jdb_array_classify_elem(a, a->data[i]);
            for (int64_t i = 0; i < blen; i++)
                r->elem_tags[alen + i] = (b->elem_tags && (fb & 8)) ? b->elem_tags[i]
                                                                   : (int8_t)jdb_array_classify_elem(b, b->data[i]);
            r->flags |= 8;
        }
        return r;
    }, [] { return jdb_array_new(0); });
}

// FILLV: bulk in-place fill of an array, rows recursed; a string cell
// becomes the number too, a map or a handle stays as it is. Returns the
// same array for chaining.
JdbArray* jdb_array_fillv(JdbArray* arr, double val) {
    if (!arr) return nullptr;
    if (arr_all_num(arr)) {
        if (arr->length > 0) std::fill_n(arr->data, arr->length, val);
        return arr;
    }
    for (int64_t i = 0; i < arr->length; i++) {
        int k = cell_kind(arr, i);
        if (k == JD_TAG_ARR) {
            jdb_array_fillv(decode_inner(arr->data[i]), val);
        } else if (kind_is_num(k)) {
            arr->data[i] = val;
        } else if (k == JD_TAG_STR) {
            rc_drop_cell_text(arr, i);
            put_kind(arr, i, val, JD_TAG_F64);
        }
    }
    settle_kinds(arr);
    return arr;
}

// COPYV helper: walk the number and string cells of dst and assign
// cyclically from the flat src vector; a string cell becomes the number,
// as in FILLV.
static void copyv_assign(JdbArray* arr, const std::vector<double>& src, size_t& si) {
    if (!arr) return;
    bool plain = arr_all_num(arr);
    bool texts_replaced = false;
    for (int64_t i = 0; i < arr->length; i++) {
        int k = plain ? JD_TAG_F64 : cell_kind(arr, i);
        if (k == JD_TAG_ARR) {
            copyv_assign(decode_inner(arr->data[i]), src, si);
        } else if (kind_is_num(k)) {
            arr->data[i] = src[si % src.size()];
            si++;
        } else if (k == JD_TAG_STR) {
            rc_drop_cell_text(arr, i);
            put_kind(arr, i, src[si % src.size()], JD_TAG_F64);
            si++;
            texts_replaced = true;
        }
    }
    if (texts_replaced) settle_kinds(arr);
}

// COPYV: bulk in-place copy from src into dst with cyclic broadcast if
// shapes differ. Memcpy fast-path when both are flat numbers with matching
// lengths; otherwise the number leaves of src fill the number cells of dst.
// Never throws on size mismatch - broadcasts/truncates/cycles instead.
JdbArray* jdb_array_copyv(JdbArray* dst, JdbArray* src) {
    if (!dst) return nullptr;
    if (!src) return dst;
    if (arr_all_num(dst) && arr_all_num(src) &&
        dst->length == src->length && dst->length > 0) {
        std::memcpy(dst->data, src->data, dst->length * sizeof(double));
        return dst;
    }
    try {
        std::vector<double> src_flat;
        flatten_into(src, src_flat);
        if (src_flat.empty()) return dst;
        size_t si = 0;
        copyv_assign(dst, src_flat, si);
    } catch (...) {
        jdb_err_set("COPYV: out of memory", 1);
    }
    return dst;
}

int64_t jdb_array_count(JdbArray* arr, double val) {
    if (!arr) return 0;
    int64_t c = 0;
    bool plain = arr_all_num(arr);
    for (int64_t i = 0; i < arr->length; i++)
        if ((plain ? arr->data[i] : cell_num(arr, i)) == val && (plain || cell_is_num(arr, i))) c++;
    return c;
}

// COUNT of a text: the cells whose text, or a number's as PRINT writes
// it, equals the needle.
int64_t jdb_array_count_str(JdbArray* arr, const char* needle) {
    if (!arr) return 0;
    if (!needle) needle = "";
    bool plain = arr_all_num(arr);
    int64_t c = 0;
    char buf[512];
    for (int64_t i = 0; i < arr->length; i++) {
        union { double d; int64_t i; } u; u.d = arr->data[i];
        const char* s;
        if (!plain && cell_is_text(arr, i)) s = (const char*)(intptr_t)u.i;
        else if (plain || cell_is_num(arr, i)) { jdb_format_double(buf, sizeof(buf), u.d); s = buf; }
        else continue;
        if (jdb_str_cmp(s ? s : "", needle) == 0) c++;
    }
    return c;
}

int64_t jdb_array_indexof(JdbArray* arr, double val) {
    if (!arr) return -1;
    bool plain = arr_all_num(arr);
    for (int64_t i = 0; i < arr->length; i++)
        if ((plain ? arr->data[i] : cell_num(arr, i)) == val && (plain || cell_is_num(arr, i))) return i;
    return -1;
}

// INDEXOF over a string array: the cells are pointers, so the match is by
// content. Comparing the punned bits only ever found a needle that happened
// to be the same interned literal.
int64_t jdb_array_indexof_str(JdbArray* arr, const char* needle) {
    if (!arr || !needle) return -1;
    for (int64_t i = 0; i < arr->length; i++) {
        union { double d; int64_t i; } u; u.d = arr->data[i];
        if (!cell_is_text(arr, i)) continue;
        const char* s = (const char*)(intptr_t)u.i;
        if (s && jdb_str_cmp(s, needle) == 0) return i;
    }
    return -1;
}

// IN operator on arrays: returns 1 if needle is a member, else 0.
int64_t jdb_array_has_str(JdbArray* arr, const char* needle) {
    if (!arr || !needle) return 0;
    for (int64_t i = 0; i < arr->length; i++) {
        union { double d; int64_t i; } u; u.d = arr->data[i];
        if (!cell_is_text(arr, i)) continue;
        const char* s = (const char*)(intptr_t)u.i;
        if (s && jdb_str_cmp(s, needle) == 0) return 1;
    }
    return 0;
}

int64_t jdb_array_has_num(JdbArray* arr, double val) {
    if (!arr) return 0;
    for (int64_t i = 0; i < arr->length; i++) if (arr->data[i] == val) return 1;
    return 0;
}

// Forward declaration - actual definition follows below.
extern "C" JdbArray* jdb_array_unique_str(JdbArray* arr);

static bool cell_equality_key(JdbArray* a, int64_t i, std::string& key);

// UNIQUE: the first of every group of equal cells, strings by content and
// numbers by value, whether the array says string per cell or as a whole.
JdbArray* jdb_array_unique(JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        // The first cell of every group of equal ones, in order.
        std::unordered_set<std::string> seen;
        std::vector<int64_t> kept;
        std::string key;
        for (int64_t i = 0; i < arr->length; i++)
            if (!cell_equality_key(arr, i, key) || seen.insert(key).second) kept.push_back(i);
        return settle_shape(jdb_shape::take<RtShape>(arr, kept));
    }, [] { return jdb_array_new(0); });
}

JdbArray* jdb_array_unique_str(JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        return jdb_array_unique(arr);
    }, [] { return jdb_array_new(0); });
}

// CUMSUM and CUMPROD run along the cells, into the rows of a nested array.
JdbArray* jdb_array_cumsum(JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        return settle_shape(jdb_shape::cumulate<RtShape>(arr, 0.0, [](const double& acc, const double& x) { return acc + x; }));
    }, [] { return jdb_array_new(0); });
}

JdbArray* jdb_array_cumprod(JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        return settle_shape(jdb_shape::cumulate<RtShape>(arr, 1.0, [](const double& acc, const double& x) { return acc * x; }));
    }, [] { return jdb_array_new(0); });
}

// TAKE and DROP: the first or last n cells, or all but them, by
// jdb_shape::take over take_count and drop_count.
JdbArray* jdb_array_take(JdbArray* arr, int64_t n) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        return settle_shape(jdb_shape::take<RtShape>(arr, jdb_shape::take_count(arr->length, n)));
    }, [] { return jdb_array_new(0); });
}

// (n, arr) parameter order to match the interpreter's TAKE(n, arr).
JdbArray* jdb_take_n(int64_t n, JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        return jdb_array_take(arr, n);
    }, [] { return jdb_array_new(0); });
}

JdbArray* jdb_array_drop(JdbArray* arr, int64_t n) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        return settle_shape(jdb_shape::take<RtShape>(arr, jdb_shape::drop_count(arr->length, n)));
    }, [] { return jdb_array_new(0); });
}

JdbArray* jdb_drop_n(int64_t n, JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        return jdb_array_drop(arr, n);
    }, [] { return jdb_array_new(0); });
}

// The entries of the shift vector; more of them than the array has axes is
// an error.
static bool rt_shift_vector(const char* fn, JdbArray* arr, JdbArray* shifts, std::vector<int64_t>& out) {
    out.clear();
    if (shifts) for (int64_t i = 0; i < shifts->length; i++) out.push_back((int64_t)shifts->data[i]);
    int rank = jdb_shape::depth<RtShape>(arr);
    if ((int)out.size() > rank) {
        char msg[96];
        snprintf(msg, sizeof msg, "%s got %d shifts for an array of rank %d", fn, (int)out.size(), rank);
        jdb_err_set(msg, 11);
        return false;
    }
    return true;
}

// ROTATE and SHIFT move the cells along one axis per entry of the shift
// vector, by jdb_shape::move_axes; the answer is always a fresh array.
JdbArray* jdb_array_rotate(JdbArray* arr, JdbArray* shifts) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        std::vector<int64_t> k;
        if (!rt_shift_vector("ROTATE", arr, shifts, k)) return jdb_array_new(0);
        JdbArray* r = jdb_shape::move_axes<RtShape>(arr, k, 0, true, 0.0);
        return r == arr ? RtShape::clone(arr) : settle_shape(r);
    }, [] { return jdb_array_new(0); });
}

JdbArray* jdb_array_shift(JdbArray* arr, JdbArray* shifts, double fill) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        std::vector<int64_t> k;
        if (!rt_shift_vector("SHIFT", arr, shifts, k)) return jdb_array_new(0);
        if (jdb_shape::moves_rows(jdb_shape::depth<RtShape>(arr), k) && refuse_ragged(arr, "SHIFT"))
            return jdb_array_new(0);
        JdbArray* r = jdb_shape::move_axes<RtShape>(arr, k, 0, false, fill);
        return r == arr ? RtShape::clone(arr) : settle_shape(r);
    }, [] { return jdb_array_new(0); });
}

// SLICE(matrix, axis, index): a row or a column of a matrix; a flat array,
// an axis other than 0 or 1 and an index outside the matrix are errors.
JdbArray* jdb_array_slice(JdbArray* arr, int64_t dim, int64_t idx) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        int64_t rows = arr->length;
        int64_t cols = (rows > 0 && RtShape::is_row(arr, 0)) ? RtShape::len(RtShape::row(arr, 0)) : 0;
        char msg[128];
        if (cols == 0) {
            jdb_err_set("SLICE: argument 1 is a flat array, a matrix is expected", 11);
            return jdb_array_new(0);
        }
        if (dim != 0 && dim != 1) {
            snprintf(msg, sizeof msg, "SLICE: the axis is 0 for a row or 1 for a column, got %lld", (long long)dim);
            jdb_err_set(msg, 11);
            return jdb_array_new(0);
        }
        int64_t extent = dim == 0 ? rows : cols;
        if (idx < 0 || idx >= extent) {
            snprintf(msg, sizeof msg, "SLICE: index %lld is outside 0 to %lld", (long long)idx, (long long)(extent - 1));
            jdb_err_set(msg, 13);
            return jdb_array_new(0);
        }
        if (dim == 0)
            return RtShape::is_row(arr, idx) ? RtShape::clone(RtShape::row(arr, idx)) : jdb_array_new(0);
        for (int64_t ro = 0; ro < rows; ro++) {
            JdbArray* row = RtShape::is_row(arr, ro) ? RtShape::row(arr, ro) : nullptr;
            if (!row || idx >= row->length) {
                snprintf(msg, sizeof msg, "SLICE: row %lld has no column %lld", (long long)ro, (long long)idx);
                jdb_err_set(msg, 13);
                return jdb_array_new(0);
            }
        }
        return settle_shape(jdb_shape::column<RtShape>(arr, idx));
    }, [] { return jdb_array_new(0); });
}

// SLICE(matrix, axis, start, count): a band of rows, or of columns out of
// every row.
JdbArray* jdb_array_slice_band(JdbArray* arr, int64_t dim, int64_t start, int64_t count) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        if (dim == 0) return settle_shape(jdb_shape::take<RtShape>(arr, jdb_shape::span_indices(arr->length, start, count)));
        if (dim != 1) {
            char msg[96];
            snprintf(msg, sizeof msg, "SLICE: the axis is 0 for rows or 1 for columns, got %lld", (long long)dim);
            jdb_err_set(msg, 11);
            return jdb_array_new(0);
        }
        for (int64_t i = 0; i < arr->length; i++) {
            if (!RtShape::is_row(arr, i)) {
                jdb_err_set("SLICE: argument 1 is a flat array, a matrix is expected", 11);
                return jdb_array_new(0);
            }
        }
        JdbArray* out = jdb_array_new(arr->length);
        for (int64_t i = 0; i < arr->length; i++) {
            JdbArray* row = RtShape::row(arr, i);
            RtShape::put_row(out, i, settle_shape(jdb_shape::take<RtShape>(row, jdb_shape::span_indices(row->length, start, count))));
        }
        return out;
    }, [] { return jdb_array_new(0); });
}

static bool rt_cell_is_str(JdbArray* arr, int64_t i);
static const char* rt_cell_str(JdbArray* arr, int64_t i);

// What two cells are equal by, as UNIQUE compares them: a string by
// its text, anything else by its value, -0 as 0. A NaN equals nothing, so it
// has no key (false).
static bool cell_equality_key(JdbArray* a, int64_t i, std::string& key) {
    key.clear();
    if (rt_cell_is_str(a, i)) {
        key += 's';
        key += rt_cell_str(a, i);
        return true;
    }
    double d = a->data[i];
    if (d != d) return false;
    if (d == 0.0) d = 0.0;
    key += 'n';
    key.append((const char*)&d, sizeof d);
    return true;
}

static void jdb_value_text(std::string& out, double val, int32_t tag);
static std::string cell_text(double v, int k);
static bool untagged_dates(const JdbArray* a);

// A cell's string form: a text as it is, anything else as PRINT writes it.
static std::string cell_string_form(JdbArray* a, int64_t i) {
    int kind = cell_kind(a, i);
    if (kind == JD_TAG_F64 && !arr_tagged(a) && (a->flags & 4)) kind = JD_TAG_BOOL;
    if (kind == JD_TAG_F64 && untagged_dates(a)) kind = JD_TAG_DATE;
    if (kind == JD_TAG_STR) return cell_text(a->data[i], kind);
    std::string out;
    if (kind == JD_TAG_F64 || kind == JD_TAG_I64) {
        char num[512];
        cell_num_text(num, (int)sizeof num, a, i);
        out = num;
    } else {
        jdb_value_text(out, a->data[i], kind);
    }
    return out;
}

// DIFF(a, b): the cells of a whose string form no cell of b has.
JdbArray* jdb_array_diff(JdbArray* a, JdbArray* b) {
    return jdb_guard([&]() -> JdbArray* {
        if (!a) return jdb_array_new(0);
        std::unordered_set<std::string> in_b;
        if (b) for (int64_t j = 0; j < b->length; j++) in_b.insert(cell_string_form(b, j));
        std::vector<int64_t> kept = jdb_shape::select_indices(a->length, [&](int64_t i) {
            return !in_b.count(cell_string_form(a, i));
        });
        return settle_shape(jdb_shape::take<RtShape>(a, kept));
    }, [] { return jdb_array_new(0); });
}

// Forward-declared; defined later alongside the arithmetic helpers.
static inline JdbArray* decode_inner(double val);

// Every leaf of an array, depth first. With `tags`, a leaf keeps its cell
// and its kind; without, a leaf that is no number counts as 0.
static void flatten_into(JdbArray* arr, std::vector<double>& out, std::vector<int8_t>* tags) {
    if (!arr) return;
    if (arr_all_num(arr)) {
        out.insert(out.end(), arr->data, arr->data + arr->length);
        if (tags) tags->insert(tags->end(), (size_t)arr->length, (int8_t)JD_TAG_F64);
        return;
    }
    for (int64_t i = 0; i < arr->length; i++) {
        int k = cell_kind(arr, i);
        if (k == JD_TAG_ARR) {
            flatten_into(decode_inner(arr->data[i]), out, tags);
        } else if (tags) {
            out.push_back(arr->data[i]);
            tags->push_back((int8_t)k);
        } else {
            out.push_back(kind_is_num(k) ? cell_num(arr, i) : 0.0);
        }
    }
}

JdbArray* jdb_array_flatten(JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        // No row anywhere: the cells are the leaves already.
        if (!arr_tagged(arr) && !arr_all_rows(arr)) {
            auto* r = jdb_array_new(arr->length);
            memcpy(r->data, arr->data, arr->length * sizeof(double));
            r->flags = arr->flags & (2 | 4 | 16);
            if (r->flags & 2) r->flags |= 1;
            return r;
        }
        try {
            std::vector<double> flat;
            std::vector<int8_t> kinds;
            flatten_into(arr, flat, &kinds);
            auto* r = jdb_array_new((int64_t)flat.size());
            if (!flat.empty()) memcpy(r->data, flat.data(), flat.size() * sizeof(double));
            bool all_num = true, all_str = true;
            for (int8_t k : kinds) {
                all_num = all_num && kind_is_num(k) && k != JD_TAG_I64;
                all_str = all_str && k == JD_TAG_STR;
            }
            if (all_num) {
                r->flags = arr->flags & (4 | 16);
            } else if (all_str) {
                r->flags = 3;
            } else {
                for (size_t i = 0; i < kinds.size(); i++)
                    put_kind(r, (int64_t)i, flat[i], kinds[i]);
            }
            return r;
        } catch (...) {
            jdb_err_set("FLATTEN: out of memory", 1);
            return jdb_array_new(0);
        }
    }, [] { return jdb_array_new(0); });
}

// INSERT$ on an array: insert one cell at pos, clamped to [0, length].
// The tag travels with the value so a ragged result stays readable.
JdbArray* jdb_array_insert(JdbArray* arr, double val, int64_t pos, int32_t tag) {
    return jdb_guard([&]() -> JdbArray* {
        int64_t oldlen = arr ? arr->length : 0;
        if (pos < 0) pos = 0;
        if (pos > oldlen) pos = oldlen;
        auto* r = jdb_array_new(oldlen + 1);
        if (arr && pos > 0) memcpy(r->data, arr->data, pos * sizeof(double));
        r->data[pos] = keep_vm_handle(val, tag);
        if (arr && pos < oldlen)
            memcpy(r->data + pos + 1, arr->data + pos, (oldlen - pos) * sizeof(double));

        // The new cell fits the array-wide kind of an untagged source, or every
        // cell keeps its own tag.
        int src_kind = !arr || oldlen == 0 ? -1
                     : arr_tagged(arr) ? -2
                     : arr_all_num(arr) ? JD_TAG_F64
                     : (arr->flags & 2) ? JD_TAG_STR
                     : arr_all_rows(arr) ? JD_TAG_ARR : -2;
        int new_kind = kind_is_num(tag) ? JD_TAG_F64 : tag;
        if (src_kind == -1 && (new_kind == JD_TAG_F64 || new_kind == JD_TAG_STR || new_kind == JD_TAG_ARR)) {
            r->flags = new_kind == JD_TAG_STR ? 3 : new_kind == JD_TAG_ARR ? 1 : 0;
        } else if (src_kind == new_kind) {
            r->flags = arr->flags & (1 | 2 | 4 | 16);
        } else {
            r->flags = arr ? arr->flags & (4 | 16) : 0;
            for (int64_t i = 0; i < pos; i++) put_kind(r, i, r->data[i], cell_kind(arr, i));
            put_kind(r, pos, r->data[pos], tag);
            for (int64_t i = pos; i < oldlen; i++) put_kind(r, i + 1, r->data[i + 1], cell_kind(arr, i));
        }
        return r;
    }, [] { return jdb_array_new(0); });
}

JdbArray* jdb_array_shuffle(JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        auto* r = jdb_array_new(arr->length);
        memcpy(r->data, arr->data, arr->length * sizeof(double));
        bool tagged = arr_tagged(arr);
        if (tagged) {
            r->elem_tags = (int8_t*)malloc((size_t)(arr->length > 0 ? arr->length : 1));
            if (r->elem_tags) memcpy(r->elem_tags, arr->elem_tags, (size_t)arr->length);
            else tagged = false;
        }
        for (int64_t i = r->length - 1; i > 0; i--) {
            int64_t j = jdb_shape::random_below(i + 1);
            double tmp = r->data[i]; r->data[i] = r->data[j]; r->data[j] = tmp;
            if (tagged) { int8_t t = r->elem_tags[i]; r->elem_tags[i] = r->elem_tags[j]; r->elem_tags[j] = t; }
        }
        r->flags = arr->flags & (1 | 2 | 4 | 16 | (tagged ? 8 : 0));
        return r;
    }, [] { return jdb_array_new(0); });
}

double jdb_array_median(JdbArray* arr) {
    return jdb_guard([&]() -> double {
        if (!arr || arr->length == 0) return 0.0;
        std::vector<double> flat;
        flatten_into(arr, flat);
        if (flat.empty()) return 0.0;
        std::sort(flat.begin(), flat.end());
        size_t n = flat.size();
        return (n % 2) ? flat[n/2] : (flat[n/2-1] + flat[n/2]) / 2.0;
    }, [] { return 0.0; });
}

double jdb_array_variance(JdbArray* arr) {
    return jdb_guard([&]() -> double {
        if (!arr || arr->length == 0) return 0.0;
        std::vector<double> flat;
        flatten_into(arr, flat);
        if (flat.size() < 2) return 0.0;
        double avg = 0.0;
        for (double d : flat) avg += d;
        avg /= (double)flat.size();
        double ss = 0.0;
        for (double d : flat) { double x = d - avg; ss += x * x; }
        return ss / (double)flat.size();
    }, [] { return 0.0; });
}

double jdb_stdev(JdbArray* arr);
double jdb_array_product(JdbArray* arr);
int64_t jdb_array_any(JdbArray* arr);
int64_t jdb_array_all(JdbArray* arr);

// A reducer of one value that comes with its kind. An array is reduced. Any
// other value is the one leaf the interpreter folds: a number counts as
// itself, and a text, a map, NONE or a function as 0; ANY and ALL ask
// whether the value is true, which a number that is not 0 and a text that
// is not empty are. SUM of a map raises. Truth is answered as 1 or 0.
//   op: 0 sum  1 product  2 mean  3 median  4 variance  5 stdev  6 any  7 all
//       8 min  9 max
double jdb_reduce_tagged(int64_t bits, int32_t tag, int32_t op) {
    auto of_array = [op](JdbArray* a) -> double {
        switch (op) {
            case 0: return jdb_array_sum(a);
            case 1: return jdb_array_product(a);
            case 2: return jdb_mean(a);
            case 3: return jdb_array_median(a);
            case 4: return jdb_array_variance(a);
            case 5: return jdb_stdev(a);
            case 6: return jdb_array_any(a) ? 1.0 : 0.0;
            case 8: return jdb_array_min(a);
            case 9: return jdb_array_max(a);
            default: return jdb_array_all(a) ? 1.0 : 0.0;
        }
    };
    auto of_leaf = [op](double x, bool truth) -> double {
        if (op == 6 || op == 7) return truth ? 1.0 : 0.0;
        if (op == 4 || op == 5) return 0.0;
        return x;
    };
    auto of_map = [&]() -> double {
        if (op == 0)
            jdb_err_set("SUM takes an array, not a map; SUM(MAP.VALUES(m)) adds the values of a map", 15);
        return 0.0;
    };
    union { int64_t i; double d; } u; u.i = bits;
    switch (tag) {
        case JD_TAG_ARR:
            return of_array((JdbArray*)(intptr_t)bits);
        case JD_TAG_I64:
        case JD_TAG_BOOL:
            return of_leaf((double)bits, bits != 0);
        case JD_TAG_F64:
        case JD_TAG_DATE:
            return of_leaf(u.d, u.d != 0.0);
        case JD_TAG_STR: {
            const char* s = (const char*)(intptr_t)bits;
            return of_leaf(0.0, s && *s);
        }
        case JD_TAG_NATIVE_MAP:
            return of_map();
        case JD_TAG_VM_HANDLE: {
            if (!g_jdrt_handle) return of_leaf(0.0, false);
            int32_t kind = jdrt_val_kind(g_jdrt_handle, bits);
            if (kind == 4) {
                void* a = jdrt_handle_to_hof_array(g_jdrt_handle, bits);
                double r = of_array((JdbArray*)a);
                if (a) jdrt_free_hof_array(g_jdrt_handle, a);
                return r;
            }
            if (kind == 5) return of_map();
            return of_leaf(jdrt_val_to_f64(g_jdrt_handle, bits),
                           jdrt_val_truth(g_jdrt_handle, bits) != 0);
        }
        default:
            return of_leaf(0.0, false);
    }
}

JdbArray* jdb_linspace(double start, double stop, int64_t n) {
    return jdb_guard([&]() -> JdbArray* {
        if (n <= 0) return jdb_array_new(0);
        auto* r = jdb_array_new(n);
        if (n == 1) { r->data[0] = start; return r; }
        double step = (stop - start) / (n - 1);
        for (int64_t i = 0; i < n; i++) r->data[i] = start + i * step;
        return r;
    }, [] { return jdb_array_new(0); });
}

JdbArray* jdb_zeros(int64_t n) { return jdb_array_new(n); }

JdbArray* jdb_ones(int64_t n) {
    return jdb_guard([&]() -> JdbArray* {
        auto* r = jdb_array_new(n);
        for (int64_t i = 0; i < n; i++) r->data[i] = 1.0;
        return r;
    }, [] { return jdb_array_new(0); });
}

// start up to but not including stop; a step of 0 means 1 or -1 by the
// direction, as the interpreter's default does.
JdbArray* jdb_range(int64_t start, int64_t stop, int64_t step) {
    return jdb_guard([&]() -> JdbArray* {
        if (step == 0) step = start <= stop ? 1 : -1;
        int64_t span = step > 0 ? stop - start : start - stop;
        int64_t mag = step > 0 ? step : -step;
        if (span <= 0) return jdb_array_new(0);
        int64_t n = (span + mag - 1) / mag;
        auto* r = jdb_array_new(n);
        for (int64_t i = 0; i < n; i++) r->data[i] = (double)(start + i * step);
        return r;
    }, [] { return jdb_array_new(0); });
}

JdbArray* jdb_grade(JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        std::vector<int64_t> idx;
        jdb_order_indices(arr, idx);
        auto* r = jdb_array_new(arr->length);
        for (int64_t i = 0; i < arr->length; i++) r->data[i] = (double)idx[(size_t)i];
        return r;
    }, [] { return jdb_array_new(0); });
}

// SORT's order of an array that holds texts beside numbers: as texts when
// the first cell is a text, a number read as the text it prints as, and by
// number otherwise, a text counting as 0. Answers false for every other
// array, where SORT orders as GRADE does.
static bool sort_mixed_order(JdbArray* arr, std::vector<int64_t>& idx) {
    if (!arr_tagged(arr) || arr->length < 2 ||
        !memchr(arr->elem_tags, JD_TAG_STR, (size_t)arr->length)) return false;
    bool texts = false, nums = false;
    for (int64_t i = 0; i < arr->length; i++) {
        int k = arr->elem_tags[i];
        if (k == JD_TAG_STR) texts = true;
        else if (k == JD_TAG_F64 || k == JD_TAG_I64) nums = true;
        else return false;
    }
    if (!texts || !nums) return false;
    if (arr->elem_tags[0] == JD_TAG_STR) {
        std::vector<std::string> text((size_t)arr->length);
        for (int64_t i = 0; i < arr->length; i++) {
            if (arr->elem_tags[i] == JD_TAG_STR) { text[(size_t)i] = rt_cell_str(arr, i); continue; }
            char buf[512];
            cell_num_text(buf, (int)sizeof buf, arr, i);
            text[(size_t)i] = buf;
        }
        idx = jdb_shape::order(arr->length, [&](int64_t a, int64_t b) {
            return text[(size_t)a] < text[(size_t)b];
        });
    } else {
        idx = jdb_shape::order(arr->length, [&](int64_t a, int64_t b) {
            return order_num_less(arr, a, b);
        });
    }
    return true;
}

// SORT: the cells in the order sort_mixed_order or jdb_order_indices puts them.
JdbArray* jdb_array_sort(JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        std::vector<int64_t> idx;
        if (!sort_mixed_order(arr, idx)) jdb_order_indices(arr, idx);
        return settle_shape(jdb_shape::take<RtShape>(arr, idx));
    }, [] { return jdb_array_new(0); });
}

// SORT(array, descending): the ascending order, reversed when descending.
JdbArray* jdb_array_sort_dir(JdbArray* arr, double descending) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        std::vector<int64_t> idx;
        if (!sort_mixed_order(arr, idx)) jdb_order_indices(arr, idx);
        if (descending != 0.0) std::reverse(idx.begin(), idx.end());
        return settle_shape(jdb_shape::take<RtShape>(arr, idx));
    }, [] { return jdb_array_new(0); });
}

// REVERSE: the cells from the last to the first.
JdbArray* jdb_array_reverse(JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        std::vector<int64_t> idx((size_t)arr->length);
        for (int64_t i = 0; i < arr->length; i++) idx[(size_t)i] = arr->length - 1 - i;
        return settle_shape(jdb_shape::take<RtShape>(arr, idx));
    }, [] { return jdb_array_new(0); });
}

// ── Array Arithmetic (element-wise, recursive for 2D+) ──
// Uses flags bit 0 to know if elements are nested array pointers.
// Mirrors the interpreter's array_arithmetic: recurse on nested arrays,
// scalar_binop on leaf elements. Supports broadcasting.

static inline JdbArray* decode_inner(double val) {
    union { double d; int64_t i; } u; u.d = val;
    return (JdbArray*)(intptr_t)u.i;
}
static inline double encode_inner(JdbArray* arr) {
    union { int64_t i; double d; } u; u.i = (int64_t)(intptr_t)arr;
    return u.d;
}
// String cells in a string array are char* pointers punned into the double.
static inline const char* decode_str(double val) {
    union { double d; int64_t i; } u; u.d = val;
    return (const char*)(intptr_t)u.i;
}
static inline double encode_str(const char* s) {
    union { int64_t i; double d; } u; u.i = (int64_t)(intptr_t)s;
    return u.d;
}
static inline char* str_concat2(const char* a, const char* b) {
    if (!a) a = ""; if (!b) b = "";
    size_t la = strlen(a), lb = strlen(b);
    char* r = (char*)malloc(la + lb + 1);
    memcpy(r, a, la); memcpy(r + la, b, lb); r[la + lb] = '\0';
    return r;
}
// Binary-safe 3-way string compare (defined below, next to jdb_str_eq).
int64_t jdb_str_cmp(const char* a, const char* b);

// A double as an int64 for the integer operators: NaN is 0 and a value
// outside the range is the nearest end of it, where a plain cast is undefined.
static inline int64_t to_i64(double d) {
    if (d != d) return 0;
    if (d >= 9223372036854775807.0) return INT64_MAX;
    if (d <= -9223372036854775808.0) return INT64_MIN;
    return (int64_t)d;
}

// A finite divisor with a fraction: the quotient is truncated, not the divisor.
static inline bool frac_divisor(double b) {
    return std::isfinite(b) && b != std::trunc(b);
}

// A cell product; two whole factors give a whole number, so a zero is 0, not -0.
static inline double cell_mul(double a, double b) {
    double p = a * b;
    if (p == 0.0 && a == std::trunc(a) && b == std::trunc(b)) return 0.0;
    return p;
}

static inline double scalar_op(double a, double b, int op) {
    switch (op) {
        case 0: return a + b;
        case 1: return a - b;
        case 2: return cell_mul(a, b);
        case 3: return b != 0 ? a / b : 0;
        // Bitwise / shift - coerce both sides through int64. Native arrays
        // store doubles, so for elementwise BAND/SHL we round-trip via
        // i64. Safe up to 2^53 magnitudes; that covers Subset-Sum-style
        // bitmask use (N up to ~50) without precision loss.
        case 4: return (double)(to_i64(a) & to_i64(b));   // BAND
        case 5: return (double)(to_i64(a) | to_i64(b));   // BOR
        case 6: return (double)(to_i64(a) ^ to_i64(b));   // BXOR
        case 7: {  // SHL; a count outside 0..63 shifts everything out
            return (double)jdb_num::shift_left(to_i64(a), to_i64(b));
        }
        case 8: {  // SHR (arith); past 63 only the sign is left
            return (double)jdb_num::shift_right(to_i64(a), to_i64(b));
        }
        case 9: { // MOD - integer modulo (matches interp's MOD on doubles)
            if (frac_divisor(b) || (std::isfinite(a) && a != std::trunc(a))) return b != 0 ? std::fmod(a, b) : 0;
            int64_t bi = to_i64(b);
            if (bi == 0) return 0;
            return (double)jdb_num::int_mod(to_i64(a), bi);
        }
        case 10: return std::pow(a, b);
        case 11: { // integer division, truncating toward zero
            if (frac_divisor(b)) return (double)to_i64(a / b);
            int64_t bi = to_i64(b);
            if (bi == 0) return 0;
            int64_t ai = to_i64(a);
            // A cell is a double: the smallest integer by -1 answers 2^63.
            if (ai == INT64_MIN && bi == -1) return 9223372036854775808.0;
            return (double)jdb_num::int_div(ai, bi);
        }
        default: return 0;
    }
}
static inline double scalar_cmp(double a, double b, int op) {
    switch (op) {
        case 0: return a == b ? 1.0 : 0.0;
        case 1: return a != b ? 1.0 : 0.0;
        case 2: return (a && b) ? 1.0 : 0.0;
        case 3: return (a || b) ? 1.0 : 0.0;
        case 4: return a <  b ? 1.0 : 0.0;
        case 5: return a <= b ? 1.0 : 0.0;
        case 6: return a >  b ? 1.0 : 0.0;
        case 7: return a >= b ? 1.0 : 0.0;
        default: return 0;
    }
}

// Nested: bit 0 set without the string bit, so the cells are rows.
static inline bool arr_nested(const JdbArray* a) { return a && (a->flags & 1) && !(a->flags & 2); }

static void shape_error(int64_t n, int64_t m) {
    char msg[96];
    snprintf(msg, sizeof msg, "shapes differ: %lld and %lld", (long long)n, (long long)m);
    jdb_err_set(msg, 11);
}

}  // extern "C": the band helpers and element-wise fast paths below are C++

static unsigned mat_workers(double work) {
    static const unsigned cores = (std::max)(1u, std::thread::hardware_concurrency());
    if (work < 2.0e6) return 1;
    return (unsigned)std::min<double>(cores, (std::max)(1.0, work / 1.0e6));
}

// Runs body(lo, hi) over [0, n) in up to `workers` bands at once.
template <class F>
static void mat_bands(int64_t n, unsigned workers, F body) {
    if (workers <= 1 || n < 2) { body(0, n); return; }
    if ((int64_t)workers > n) workers = (unsigned)n;
    // A band that throws, or a thread that cannot start, is reported once
    // every started thread is back.
    std::atomic<bool> failed{ false };
    std::vector<std::thread> pool;
    int64_t step = (n + workers - 1) / workers;
    int64_t done_to = step;
    for (unsigned w = 1; w < workers; w++) {
        int64_t lo = w * step, hi = (std::min)(n, lo + step);
        if (lo >= hi) break;
        try {
            pool.emplace_back([=, &failed] {
                // A band's allocation that fails throws, as on the thread
                // that started the bands.
                GuardDepth open;
                try { body(lo, hi); } catch (...) { failed = true; }
            });
            done_to = hi;
        } catch (...) {
            break;
        }
    }
    try {
        GuardDepth open;
        body(0, (std::min)(n, step));
        if (done_to < n) body(done_to, n);
    } catch (...) {
        failed = true;
    }
    for (auto& t : pool) t.join();
    if (failed) throw std::bad_alloc();
}

// ── Element-wise work on arrays of numbers ──────────────────
// A matrix here is rows that each are a flat array of numbers, all of one
// width. Such operands skip the generic shape walk: each answer row is
// computed in one loop, and a big answer is cut into row bands, one per core.
static unsigned ew_workers(int64_t cells) {
    static const unsigned cores = (std::max)(1u, std::thread::hardware_concurrency());
    if (cells < 100000) return 1;
    return (unsigned)(std::min<int64_t>)(cores, cells / 50000);
}

static inline bool ew_flat_numbers(const JdbArray* v) {
    return v && !(v->flags & (1 | 2)) && !((v->flags & 8) && v->elem_tags);
}

// The width of a matrix of numbers, or -1 for anything else.
static int64_t ew_matrix_width(const JdbArray* a) {
    if (!a || a->length == 0 || !arr_nested(a) || ((a->flags & 8) && a->elem_tags)) return -1;
    int64_t w = -1;
    for (int64_t i = 0; i < a->length; i++) {
        const JdbArray* r = decode_inner(a->data[i]);
        if (!ew_flat_numbers(r)) return -1;
        if (w < 0) w = r->length;
        else if (r->length != w) return -1;
    }
    return w;
}

static inline const double* ew_row(const JdbArray* a, int64_t i) {
    return decode_inner(a->data[i])->data;
}

// out[i] = x[i*xs] OP y[i*ys]; a stride of 0 repeats one value.
static void ew_kernel(const double* x, int64_t xs, const double* y, int64_t ys,
                      double* out, int64_t n, int op, bool cmp) {
    if (cmp) {
        for (int64_t i = 0; i < n; i++) out[i] = scalar_cmp(x[i * xs], y[i * ys], op);
        return;
    }
    switch (op) {
        case 0: for (int64_t i = 0; i < n; i++) out[i] = x[i * xs] + y[i * ys]; return;
        case 1: for (int64_t i = 0; i < n; i++) out[i] = x[i * xs] - y[i * ys]; return;
        case 2: for (int64_t i = 0; i < n; i++) out[i] = cell_mul(x[i * xs], y[i * ys]); return;
        default: for (int64_t i = 0; i < n; i++) out[i] = scalar_op(x[i * xs], y[i * ys], op); return;
    }
}

// n answer rows of width w, row i filled by fill(i, cells). nullptr when a
// band failed: the generic path then answers, and no exception reaches the
// compiled program.
template <class F>
static JdbArray* ew_rows(int64_t n, int64_t w, bool as_bool, F fill) {
    JdbArray* out = jdb_array_new(n);
    out->flags |= 1;
    try {
        mat_bands(n, ew_workers(n * w), [&](int64_t lo, int64_t hi) {
            for (int64_t i = lo; i < hi; i++) {
                JdbArray* row = jdb_array_new(w);
                if (as_bool) row->flags |= 4;
                fill(i, row->data);
                out->data[i] = encode_inner(row);
            }
        });
    } catch (...) {
        for (int64_t i = 0; i < n; i++) {
            if (JdbArray* row = decode_inner(out->data[i])) {
                free(row->data);
                free(row);
            }
        }
        free(out->data);
        free(out);
        return nullptr;
    }
    return out;
}

// A flat answer of n cells, filled band by band by fill(lo, hi, cells);
// nullptr when a band failed.
template <class F>
static JdbArray* ew_flat(int64_t n, bool as_bool, F fill) {
    JdbArray* out = jdb_array_new(n);
    if (as_bool) out->flags |= 4;
    try {
        mat_bands(n, ew_workers(n), [&](int64_t lo, int64_t hi) { fill(lo, hi, out->data); });
    } catch (...) {
        free(out->data);
        free(out);
        return nullptr;
    }
    return out;
}

// Two arrays of numbers by the shape rule of jdb_shape::pair: two matrices
// of one shape, a matrix and a flat array as wide as its rows, or two flat
// arrays of one length. nullptr for anything else.
static JdbArray* ew_pair(JdbArray* a, JdbArray* b, int op, bool cmp) {
    int64_t wa = ew_matrix_width(a);
    if (wa >= 0) {
        int64_t n = a->length;
        if (arr_nested(b)) {
            if (b->length != n || ew_matrix_width(b) != wa) return nullptr;
            return ew_rows(n, wa, cmp, [&](int64_t i, double* o) {
                ew_kernel(ew_row(a, i), 1, ew_row(b, i), 1, o, wa, op, cmp);
            });
        }
        if (!ew_flat_numbers(b) || b->length != wa) return nullptr;
        return ew_rows(n, wa, cmp, [&](int64_t i, double* o) {
            ew_kernel(ew_row(a, i), 1, b->data, 1, o, wa, op, cmp);
        });
    }
    if (!ew_flat_numbers(a)) return nullptr;
    if (arr_nested(b)) {
        int64_t wb = ew_matrix_width(b);
        if (wb < 0 || a->length != wb) return nullptr;
        return ew_rows(b->length, wb, cmp, [&](int64_t i, double* o) {
            ew_kernel(a->data, 1, ew_row(b, i), 1, o, wb, op, cmp);
        });
    }
    if (!ew_flat_numbers(b) || a->length != b->length) return nullptr;
    return ew_flat(a->length, cmp, [&](int64_t lo, int64_t hi, double* o) {
        ew_kernel(a->data + lo, 1, b->data + lo, 1, o + lo, hi - lo, op, cmp);
    });
}

// An array of numbers and one number; nullptr for any other array.
static JdbArray* ew_spread(JdbArray* a, double s, int op, bool scalar_left, bool cmp) {
    auto run = [&](const double* x, double* o, int64_t n) {
        if (scalar_left) ew_kernel(&s, 0, x, 1, o, n, op, cmp);
        else ew_kernel(x, 1, &s, 0, o, n, op, cmp);
    };
    int64_t w = ew_matrix_width(a);
    if (w >= 0)
        return ew_rows(a->length, w, cmp, [&](int64_t i, double* o) { run(ew_row(a, i), o, w); });
    if (!ew_flat_numbers(a)) return nullptr;
    return ew_flat(a->length, cmp, [&](int64_t lo, int64_t hi, double* o) {
        run(a->data + lo, o + lo, hi - lo);
    });
}

// A pure function of one number over an array of numbers; nullptr for any
// other array.
template <class F>
static JdbArray* ew_apply(JdbArray* a, F fn) {
    int64_t w = ew_matrix_width(a);
    if (w >= 0) {
        return ew_rows(a->length, w, false, [&](int64_t i, double* o) {
            const double* x = ew_row(a, i);
            for (int64_t j = 0; j < w; j++) o[j] = fn(x[j]);
        });
    }
    if (!ew_flat_numbers(a)) return nullptr;
    return ew_flat(a->length, false, [&](int64_t lo, int64_t hi, double* o) {
        for (int64_t j = lo; j < hi; j++) o[j] = fn(a->data[j]);
    });
}

// RESHAPE of an array of numbers into rows: the cells are read straight from
// the source, in order and again from the start. nullptr for anything else.
static JdbArray* ew_reshape(JdbArray* src, const std::vector<int64_t>& dims) {
    if (dims.size() != 2) return nullptr;
    const double* cells = nullptr;
    int64_t n = 0;
    std::vector<double> joined;
    if (ew_flat_numbers(src)) {
        cells = src->data;
        n = src->length;
    } else {
        int64_t w = ew_matrix_width(src);
        if (w < 0) return nullptr;
        n = src->length * w;
        try { joined.resize((size_t)n); } catch (...) { return nullptr; }
        for (int64_t i = 0; i < src->length && w > 0; i++)
            memcpy(joined.data() + i * w, ew_row(src, i), (size_t)w * sizeof(double));
        cells = joined.data();
    }
    if (n == 0) return nullptr;
    int64_t rows = (std::max)((int64_t)0, dims[0]), cols = (std::max)((int64_t)0, dims[1]);
    return ew_rows(rows, cols, false, [&](int64_t i, double* o) {
        int64_t k = (i % n) * (cols % n) % n;
        for (int64_t j = 0; j < cols; j++) {
            o[j] = cells[k];
            if (++k == n) k = 0;
        }
    });
}

extern "C" {

// ── Cells of mixed kinds ──
// The fallbacks below meet arrays whose cells are not all numbers: rows
// recurse, numbers compute, and a string cell is answered as the
// interpreter answers it: + joins the texts, * by a number repeats the
// string, a comparison orders the texts. Anything else on a string, a map
// or a handle gives 0.
struct KindedCell { double v; int k; };

static int mirror_cmp(int op) {
    switch (op) {
        case 4: return 6;
        case 5: return 7;
        case 6: return 4;
        case 7: return 5;
        default: return op;
    }
}

static std::string cell_text(double v, int k) {
    if (k == JD_TAG_STR) {
        jdb_text::View s = text_in(decode_str(v));
        return std::string(s.p ? s.p : "", s.n);
    }
    char buf[512];
    jdb_format_double(buf, (int)sizeof buf, v);
    return buf;
}

static double cmp_result(int64_t c, int op) {
    switch (op) {
        case 0: return c == 0;
        case 1: return c != 0;
        case 4: return c < 0;
        case 5: return c <= 0;
        case 6: return c > 0;
        case 7: return c >= 0;
        default: return 0.0;
    }
}

static KindedCell cell_op(double va, int ka, double vb, int kb, int op, bool cmp) {
    bool na = kind_is_num(ka), nb = kind_is_num(kb);
    if (na && nb) {
        if (cmp) return { scalar_cmp(va, vb, op), JD_TAG_BOOL };
        return { scalar_op(va, vb, op), JD_TAG_F64 };
    }
    bool sa = ka == JD_TAG_STR, sb = kb == JD_TAG_STR;
    if ((sa || na) && (sb || nb)) {
        try {
            if (cmp) {
                std::string ta = cell_text(va, ka), tb = cell_text(vb, kb);
                return { cmp_result(ta.compare(tb), op), JD_TAG_BOOL };
            }
            if (op == 0)
                return { encode_str(text_out(cell_text(va, ka) + cell_text(vb, kb))), JD_TAG_STR };
            if (op == 2 && sa != sb) {
                double n = sa ? vb : va;
                jdb_text::View s = text_in(decode_str(sa ? va : vb));
                return { encode_str(text_out(jdb_text::repeat(s, (int64_t)n))), JD_TAG_STR };
            }
        } catch (...) {
            jdb_err_set("out of memory for a string this size", 1);
        }
    }
    return { 0.0, cmp ? JD_TAG_BOOL : JD_TAG_F64 };
}

// Once every cell of an answer is built: one kind throughout goes back to
// the array-wide bits, so the answer reads like any other array of it.
static JdbArray* settle_kinds(JdbArray* r) {
    if (!arr_tagged(r) || r->length == 0) return r;
    int k0 = r->elem_tags[0];
    for (int64_t i = 1; i < r->length; i++)
        if (r->elem_tags[i] != k0) return r;
    int32_t bits = k0 == JD_TAG_F64 ? 0 : k0 == JD_TAG_BOOL ? 4
                 : k0 == JD_TAG_ARR ? 1 : k0 == JD_TAG_STR ? 3 : -1;
    if (bits < 0) return r;
    free(r->elem_tags);
    r->elem_tags = nullptr;
    r->flags = (r->flags & ~(1 | 2 | 4 | 8)) | bits;
    return r;
}

// Some cell holds neither a number nor a row: a string, a map, a handle.
static bool arr_has_text(const JdbArray* a) {
    if (!arr_tagged(a)) return (a->flags & 2) != 0;
    for (int64_t i = 0; i < a->length; i++)
        if (a->elem_tags[i] != JD_TAG_ARR && !kind_is_num(a->elem_tags[i])) return true;
    return false;
}

static JdbArray* arr_scalar_op(JdbArray* a, double s, int op, bool scalar_left);
static JdbArray* arr_cmp_scalar(JdbArray* a, double s, int op);
static JdbArray* arr_pair(JdbArray* a, JdbArray* b, int op, bool cmp);

// A number against every cell of an array that is not all numbers.
static JdbArray* mixed_scalar(JdbArray* a, double s, int op, bool cmp, bool scalar_left) {
    auto* r = jdb_array_new(a->length);
    for (int64_t i = 0; i < a->length; i++) {
        int k = cell_kind(a, i);
        if (k == JD_TAG_ARR) {
            JdbArray* row = decode_inner(a->data[i]);
            JdbArray* sub = cmp ? arr_cmp_scalar(row, s, scalar_left ? mirror_cmp(op) : op)
                                : arr_scalar_op(row, s, op, scalar_left);
            put_kind(r, i, encode_inner(sub), JD_TAG_ARR);
            continue;
        }
        double v = kind_is_num(k) ? cell_num(a, i) : a->data[i];
        if (k == JD_TAG_I64) k = JD_TAG_F64;
        KindedCell c = scalar_left ? cell_op(s, JD_TAG_F64, v, k, op, cmp)
                                   : cell_op(v, k, s, JD_TAG_F64, op, cmp);
        put_kind(r, i, c.v, c.k);
    }
    return settle_kinds(r);
}

// Two arrays of one length, cell by cell, when either is not all numbers.
static JdbArray* mixed_pair(JdbArray* a, JdbArray* b, int op, bool cmp) {
    if (a->length != b->length) { shape_error(a->length, b->length); return jdb_array_new(0); }
    auto* r = jdb_array_new(a->length);
    for (int64_t i = 0; i < a->length; i++) {
        int ka = cell_kind(a, i), kb = cell_kind(b, i);
        double va = kind_is_num(ka) ? cell_num(a, i) : a->data[i];
        double vb = kind_is_num(kb) ? cell_num(b, i) : b->data[i];
        JdbArray* sub = nullptr;
        if (ka == JD_TAG_ARR && kb == JD_TAG_ARR)
            sub = arr_pair(decode_inner(va), decode_inner(vb), op, cmp);
        else if (ka == JD_TAG_ARR && kind_is_num(kb))
            sub = cmp ? arr_cmp_scalar(decode_inner(va), vb, op)
                      : arr_scalar_op(decode_inner(va), vb, op, false);
        else if (kb == JD_TAG_ARR && kind_is_num(ka))
            sub = cmp ? arr_cmp_scalar(decode_inner(vb), va, mirror_cmp(op))
                      : arr_scalar_op(decode_inner(vb), va, op, true);
        if (sub) { put_kind(r, i, encode_inner(sub), JD_TAG_ARR); continue; }
        KindedCell c = (ka == JD_TAG_ARR || kb == JD_TAG_ARR)
            ? KindedCell{ 0.0, cmp ? JD_TAG_BOOL : JD_TAG_F64 }
            : cell_op(va, ka, vb, kb, op, cmp);
        put_kind(r, i, c.v, c.k);
    }
    return settle_kinds(r);
}

// Unary math on an array that is not all numbers: rows recurse, a cell that
// is no number gives 0.
static JdbArray* mixed_unary(JdbArray* a, double (*fn)(double), JdbArray* (*self)(JdbArray*)) {
    auto* r = jdb_array_new(a->length);
    for (int64_t i = 0; i < a->length; i++) {
        int k = cell_kind(a, i);
        if (k == JD_TAG_ARR) put_kind(r, i, encode_inner(self(decode_inner(a->data[i]))), JD_TAG_ARR);
        else put_kind(r, i, kind_is_num(k) ? fn(cell_num(a, i)) : 0.0, JD_TAG_F64);
    }
    return settle_kinds(r);
}

// Unary math with the scalar function baked in, so the compiler inlines it
// into the loop. Arrays of numbers go through ew_apply; a matrix recurses
// its rows, and anything else goes cell by cell.
#define JDB_ARRAY_FF(NAME, SCALAR_FN)                                    \
    static double jdb_ff_##NAME(double x) { return SCALAR_FN(x); }      \
    JdbArray* jdb_array_##NAME(JdbArray* arr) {                          \
        return jdb_guard([&]() -> JdbArray* {                            \
            if (!arr) return jdb_array_new(0);                           \
            if (JdbArray* fast = ew_apply(arr, [](double x) { return SCALAR_FN(x); })) \
                return fast;                                             \
            if (!arr_all_num(arr))                                       \
                return mixed_unary(arr, jdb_ff_##NAME, jdb_array_##NAME); \
            auto* r = jdb_array_new(arr->length);                        \
            for (int64_t i = 0; i < arr->length; i++)                    \
                r->data[i] = SCALAR_FN(arr->data[i]);                    \
            return r;                                                    \
        }, [] { return jdb_array_new(0); });                             \
    }

JDB_ARRAY_FF(sin,   sin)
JDB_ARRAY_FF(cos,   cos)
JDB_ARRAY_FF(tan,   tan)
JDB_ARRAY_FF(asin,  asin)
JDB_ARRAY_FF(acos,  acos)
JDB_ARRAY_FF(atan,  atan)
JDB_ARRAY_FF(sinh,  sinh)
JDB_ARRAY_FF(cosh,  cosh)
JDB_ARRAY_FF(tanh,  tanh)
JDB_ARRAY_FF(exp,   exp)
JDB_ARRAY_FF(log,   log)
JDB_ARRAY_FF(log10, log10)
JDB_ARRAY_FF(sqr,   sqrt)        // SQR is sqrt in jdBasic
JDB_ARRAY_FF(abs,   fabs)
JDB_ARRAY_FF(floor, floor)
JDB_ARRAY_FF(ceil,  ceil)
JDB_ARRAY_FF(round, round)
JDB_ARRAY_FF(trunc, trunc)

// arr OP scalar (recursive for nested arrays, broadcasts scalar to all leaves)
// ── Whole numbers past 2^53 under an operator ──
// A number as the operators see it: whole when it is an I64 cell or a
// double holding a whole number in the int64 range, else its double.
struct ExactNum {
    bool whole;
    int64_t i;
    double d;
};
static inline ExactNum exact_of_double(double d) {
    bool whole = std::trunc(d) == d && d >= -9223372036854775808.0 && d < 9223372036854775808.0;
    return { whole, whole ? (int64_t)d : 0, d };
}
static inline ExactNum exact_of_cell(const JdbArray* a, int64_t i) {
    if (cell_is_int(a, i)) {
        int64_t v = cell_bits(a, i);
        return { true, v, (double)v };
    }
    return exact_of_double(a->data[i]);
}

// op over two whole numbers as the interpreter computes it: +, - and * stay
// whole unless they overflow, MOD, integer division, the bit operators and
// the shifts always do. FALSE when the answer is a double.
static bool whole_op(int64_t x, int64_t y, int op, int64_t* out) {
    switch (op) {
        case 0: { uint64_t u = (uint64_t)x + (uint64_t)y; *out = (int64_t)u; return ((x ^ *out) & (y ^ *out)) >= 0; }
        case 1: { uint64_t u = (uint64_t)x - (uint64_t)y; *out = (int64_t)u; return ((x ^ y) & (x ^ *out)) >= 0; }
        case 2: {
            *out = (int64_t)((uint64_t)x * (uint64_t)y);
            return x == -1 ? y != INT64_MIN : (x == 0 || *out / x == y);
        }
        case 4: *out = x & y; return true;
        case 5: *out = x | y; return true;
        case 6: *out = x ^ y; return true;
        case 7: *out = jdb_num::shift_left(x, y); return true;
        case 8: *out = jdb_num::shift_right(x, y); return true;
        case 9: if (y == 0) return false; *out = jdb_num::int_mod(x, y); return true;
        case 11: if (y == 0 || (x == INT64_MIN && y == -1)) return false; *out = jdb_num::int_div(x, y); return true;
        default: return false;
    }
}

// x against y by their exact values: -1, 0, 1, or 2 when a NaN leaves them
// unordered.
static int exact_cmp3(const ExactNum& x, const ExactNum& y) {
    if (x.whole && y.whole) return x.i < y.i ? -1 : x.i > y.i ? 1 : 0;
    if (!x.whole && !y.whole) {
        if (x.d != x.d || y.d != y.d) return 2;
        return x.d < y.d ? -1 : x.d > y.d ? 1 : 0;
    }
    const ExactNum& w = x.whole ? x : y;
    double d = x.whole ? y.d : x.d;
    if (d != d) return 2;
    int c = int_below_double(w.i, d) ? -1
          : (std::trunc(d) == d && d >= -9223372036854775808.0 && d < 9223372036854775808.0 && (int64_t)d == w.i) ? 0 : 1;
    return x.whole ? c : -c;
}

static double exact_cmp(const ExactNum& x, const ExactNum& y, int op) {
    if (op == 2 || op == 3) return scalar_cmp(x.d, y.d, op);
    int c = exact_cmp3(x, y);
    switch (op) {
        case 0: return c == 0;
        case 1: return c != 0;
        case 4: return c == -1;
        case 5: return c == -1 || c == 0;
        case 6: return c == 1;
        case 7: return c == 1 || c == 0;
        default: return 0.0;
    }
}

// Cell p of an answer r: the whole number v, as a double when one holds it
// exactly, else as an I64 cell.
static void put_whole(JdbArray* r, int64_t p, int64_t v) {
    if (int_exact_as_double(v) || !ensure_tags(r)) {
        r->data[p] = (double)v;
        if (arr_tagged(r)) r->elem_tags[p] = JD_TAG_F64;
        return;
    }
    memcpy(&r->data[p], &v, sizeof v);
    r->elem_tags[p] = JD_TAG_I64;
}

// Cell p of an arithmetic answer from x op y, exact where both are whole.
static void put_exact_op(JdbArray* r, int64_t p, const ExactNum& x, const ExactNum& y, int op) {
    int64_t v;
    if (x.whole && y.whole && whole_op(x.i, y.i, op, &v)) { put_whole(r, p, v); return; }
    r->data[p] = scalar_op(x.d, y.d, op);
    if (arr_tagged(r)) r->elem_tags[p] = JD_TAG_F64;
}

static JdbArray* arr_scalar_op(JdbArray* a, double s, int op, bool scalar_left) {
    if (!a) return jdb_array_new(0);
    NumView nv(a);
    if (nv.active) {
        JdbArray* r = arr_scalar_op(nv.view(a), s, op, scalar_left);
        for (int64_t p : nv.ints) {
            if (p >= r->length) break;
            ExactNum x = exact_of_cell(a, p), y = exact_of_double(s);
            if (scalar_left) put_exact_op(r, p, y, x, op);
            else put_exact_op(r, p, x, y, op);
        }
        return r;
    }
    if (JdbArray* fast = ew_spread(a, s, op, scalar_left, false)) return fast;
    if (!arr_all_num(a)) return mixed_scalar(a, s, op, false, scalar_left);
    auto* r = jdb_array_new(a->length);
    for (int64_t i = 0; i < a->length; i++) {
        double av = a->data[i];
        r->data[i] = scalar_left ? scalar_op(s, av, op) : scalar_op(av, s, op);
    }
    return r;
}

// The result of a comparison is a truth value per element; the flag is what
// makes PRINT say TRUE/FALSE and TYPEOF say BOOLEAN while the stored 0/1
// still adds and multiplies.
extern "C" void jdb_array_set_bool_elems(JdbArray* arr);
// arr CMP scalar (recursive)
static JdbArray* arr_cmp_scalar(JdbArray* a, double s, int op) {
    if (!a) return jdb_array_new(0);
    NumView nv(a);
    if (nv.active) {
        JdbArray* r = arr_cmp_scalar(nv.view(a), s, op);
        for (int64_t p : nv.ints)
            if (p < r->length) r->data[p] = exact_cmp(exact_of_cell(a, p), exact_of_double(s), op);
        return r;
    }
    if (JdbArray* fast = ew_spread(a, s, op, false, true)) return fast;
    if (!arr_all_num(a)) return mixed_scalar(a, s, op, true, false);
    auto* r = jdb_array_new(a->length);
    for (int64_t i = 0; i < a->length; i++)
        r->data[i] = scalar_cmp(a->data[i], s, op);
    jdb_array_set_bool_elems(r);
    return r;
}

// Every array of numbers below a renders as TRUE/FALSE.
static void mark_bool_leaves(JdbArray* a) {
    if (!a) return;
    if (arr_all_num(a)) { jdb_array_set_bool_elems(a); return; }
    for (int64_t i = 0; i < a->length; i++)
        if (cell_is_arr(a, i)) mark_bool_leaves(decode_inner(a->data[i]));
}

// Two arrays under an operator, by the shape rule of jdb_shape::pair, which
// the VM shares. Arithmetic or comparison, by cmp; an array with strings or
// cells of several kinds goes cell by cell.
static JdbArray* arr_pair(JdbArray* a, JdbArray* b, int op, bool cmp) {
    if (!a || !b) return jdb_array_new(0);
    NumView na(a), nb(b);
    if (na.active || nb.active) {
        auto pair_at = [&](JdbArray* r, int64_t p) {
            if (p >= r->length) return;
            ExactNum x = exact_of_cell(a, p), y = exact_of_cell(b, p);
            if (cmp) r->data[p] = exact_cmp(x, y, op);
            else put_exact_op(r, p, x, y, op);
        };
        bool nums_a = na.active || arr_all_num(a), nums_b = nb.active || arr_all_num(b);
        if (nums_a && nums_b && !arr_nested(a) && !arr_nested(b) && a->length == b->length) {
            JdbArray* r = arr_pair(na.view(a), nb.view(b), op, cmp);
            for (int64_t p : na.ints) pair_at(r, p);
            for (int64_t p : nb.ints) pair_at(r, p);
            return r;
        }
        // Against rows the cells are read once into plain doubles.
        auto plain = [](JdbArray* x) {
            JdbArray* t = jdb_array_new(x->length);
            for (int64_t i = 0; i < x->length; i++) t->data[i] = cell_num(x, i);
            return t;
        };
        struct Temp {
            JdbArray* p = nullptr;
            ~Temp() { if (p) { free(p->data); free(p); } }
        } ta, tb;
        if (na.active) ta.p = plain(a);
        if (nb.active) tb.p = plain(b);
        return arr_pair(ta.p ? ta.p : a, tb.p ? tb.p : b, op, cmp);
    }
    if (arr_has_text(a) || arr_has_text(b)) return mixed_pair(a, b, op, cmp);
    if (JdbArray* fast = ew_pair(a, b, op, cmp)) return fast;
    jdb_shape::Op<RtShape> fn = cmp
        ? jdb_shape::Op<RtShape>([op](const double& x, const double& y) { return scalar_cmp(x, y, op); })
        : jdb_shape::Op<RtShape>([op](const double& x, const double& y) { return scalar_op(x, y, op); });
    JdbArray* r = settle_shape(jdb_shape::pair<RtShape>(a, b, fn));
    if (cmp) mark_bool_leaves(r);
    return r;
}

// Some number cell of a, at any depth, is 0.
static bool arr_has_zero(const JdbArray* a) {
    if (!a) return false;
    for (int64_t i = 0; i < a->length; i++) {
        int k = cell_kind(a, i);
        if (k == JD_TAG_ARR) { if (arr_has_zero(decode_inner(a->data[i]))) return true; }
        else if (kind_is_num(k) && a->data[i] == 0.0) return true;
    }
    return false;
}

// Frees an answer nobody holds yet, rows included.
static void arr_discard(JdbArray* a) {
    if (!a) return;
    for (int64_t i = 0; i < a->length; i++)
        if (cell_kind(a, i) == JD_TAG_ARR) arr_discard(decode_inner(a->data[i]));
    array_free_shallow(a);
}

// Some cell of a, at any depth, is not a row.
static bool arr_has_cell(const JdbArray* a) {
    if (!a) return false;
    for (int64_t i = 0; i < a->length; i++)
        if (cell_kind(a, i) != JD_TAG_ARR || arr_has_cell(decode_inner(a->data[i]))) return true;
    return false;
}

// op: 0=add,1=sub,2=mul,3=div
JdbArray* jdb_array_binop(JdbArray* a, JdbArray* b, int32_t op) {
    return jdb_guard([&]() -> JdbArray* {
        if ((op == 9 || op == 11) && arr_has_zero(b)) {
            jdb_err_set("Division by zero", 12);
            return jdb_array_new(0);
        }
        JdbArray* r = arr_pair(a, b, op, false);
        // The answer tells whether any divisor was used: a shape error and
        // empty operands leave it without a cell.
        if (op == 3 && arr_has_zero(b)) {
            if (!arr_has_cell(r)) return r;
            arr_discard(r);
            jdb_err_set("Division by zero", 12);
            return jdb_array_new(0);
        }
        return r;
    }, [] { return jdb_array_new(0); });
}
JdbArray* jdb_array_scalar_op(JdbArray* a, double s, int32_t op, int32_t scalar_left) {
    return jdb_guard([&]() -> JdbArray* {
        if ((op == 3 || op == 9 || op == 11) && (scalar_left ? arr_has_zero(a) : s == 0.0 && arr_has_cell(a))) {
            jdb_err_set("Division by zero", 12);
            return jdb_array_new(0);
        }
        return arr_scalar_op(a, s, op, scalar_left != 0);
    }, [] { return jdb_array_new(0); });
}
JdbArray* jdb_array_cmp_scalar(JdbArray* a, double s, int32_t op) {
    return jdb_guard([&]() -> JdbArray* {
        return arr_cmp_scalar(a, s, op);
    }, [] { return jdb_array_new(0); });
}
JdbArray* jdb_array_cmp_arr(JdbArray* a, JdbArray* b, int32_t op) {
    return jdb_guard([&]() -> JdbArray* {
        return arr_pair(a, b, op, true);
    }, [] { return jdb_array_new(0); });
}

// Forward declaration - actual definition is jdb_array_set_bool_elems
// further down. Used by the string-cmp helper below.
extern "C" void jdb_array_set_bool_elems(JdbArray* arr);

// String-array vs string-scalar comparison. Each cell of `a` carries an
// i8* string pointer in punned-f64 bits (the codegen side already tracks
// these arrays via string_array_vars and dispatches here when the rhs is
// a JD_TAG_STR). op: 0 = ==, 1 = <>, 4 = <, 5 = <=, 6 = >, 7 = >=
// (scalar_cmp's op enum). Returns a fresh boolean-tagged array.
JdbArray* jdb_array_cmp_scalar_str(JdbArray* a, const char* s, int32_t op) {
    return jdb_guard([&]() -> JdbArray* {
        if (!a) return jdb_array_new(0);
        auto* r = jdb_array_new(a->length);
        jdb_array_set_bool_elems(r);
        const char* sval = s ? s : "";
        bool all_text = (op & 256) != 0;
        op &= 255;
        for (int64_t i = 0; i < a->length; i++) {
            union { double d; intptr_t p; int64_t b; } u; u.d = a->data[i];
            // A cell that holds no text equals no text and orders before it.
            int64_t c = -1;
            if (all_text || rt_cell_is_str(a, i)) {
                const char* cell = (const char*)u.p;
                c = jdb_str_cmp(cell ? cell : "", sval);
            } else if ((a->flags & 8) && a->elem_tags && a->elem_tags[i] == JD_TAG_VM_HANDLE &&
                       g_jdrt_handle && jdrt_val_kind(g_jdrt_handle, u.b) == 3) {
                const char* vt = jdrt_val_to_str(g_jdrt_handle, u.b);
                c = jdb_str_cmp(vt ? vt : "", sval);
                if (vt) jdrt_str_free((char*)vt);
            }
            bool result;
            switch (op) {
                case 0:  result = (c == 0); break;
                case 1:  result = (c != 0); break;
                case 4:  result = (c <  0); break;
                case 5:  result = (c <= 0); break;
                case 6:  result = (c >  0); break;
                case 7:  result = (c >= 0); break;
                default: result = false;
            }
            r->data[i] = result ? 1.0 : 0.0;
        }
        return r;
    }, [] { return jdb_array_new(0); });
}

// Mark array as containing nested array pointers (2D+)
void jdb_array_set_nested(JdbArray* arr) {
    if (arr) arr->flags |= 1;
}

// Mark array as containing string elements (ptr + bit 1 so print/cmp know)
void jdb_array_set_string_elems(JdbArray* arr) {
    if (arr) arr->flags |= 3;  // bit 0 (ptr) + bit 1 (string)
}

// Mark array as containing boolean elements so print emits TRUE/FALSE
// instead of 1/0. The data slots stay plain f64 0/1 - only printing
// changes.
void jdb_array_set_bool_elems(JdbArray* arr) {
    if (arr) arr->flags |= 4;  // bit 2 (bool)
}

// Bit 4: every cell is epoch seconds that are a date. The bridge sets the
// same bit for an array of dates coming out of the VM.
void jdb_array_set_date_elems(JdbArray* arr) {
    if (arr) arr->flags |= 16;
}

// The kind of a cell of an array, given the cell's value. An array with
// per-cell tags answers the tag of the cell with these bits, a value that is
// no cell of it reads as a number; otherwise the array-wide bits name the
// kind of every cell.
int32_t jdb_array_classify_elem(JdbArray* arr, double d) {
    if (!arr) return JD_TAG_F64;
    if ((arr->flags & 8) != 0 && arr->elem_tags != nullptr) {
        // The caller passes a copy of the cell, not its index.
        guess_note(GS_CLASSIFY_SCAN);
        for (int64_t i = 0; i < arr->length; i++) {
            if (arr->data[i] == d) return (int32_t)arr->elem_tags[i];
        }
        return JD_TAG_F64;
    }
    // Every cell is a date, so a plain number out of one is still a date.
    if ((arr->flags & 16) != 0) return JD_TAG_DATE;
    // Every cell is a truth value, so a plain 0/1 out of one is boolean.
    if ((arr->flags & 4) != 0) return JD_TAG_BOOL;
    if ((arr->flags & 2) != 0) return JD_TAG_STR;
    if ((arr->flags & 1) != 0) return JD_TAG_ARR;
    return JD_TAG_F64;
}

// String * int → repeat: "-" * 5 → "-----"
char* jdb_str_repeat(const char* s, int64_t n) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::repeat(text_in(s), n));
    }, [] { return _strdup(""); });
}

// Unary `-"abc"` answers ["a", "b", "c"], one string per UTF-8 character,
// as an array flagged nested and string with per-cell STR tags, so the
// tagged INDEX getter and the bridge marshaller read the cells as strings.
JdbArray* jdb_str_to_chars(const char* s) {
    return jdb_guard([&]() -> JdbArray* {
        if (!s) return jdb_array_new(0);
        std::vector<std::string> parts;
        jdb_text::chars(text_in(s), [&](std::string c) { parts.push_back(std::move(c)); });
        int64_t n = (int64_t)parts.size();
        JdbArray* arr = jdb_array_new(n);
        for (int64_t i = 0; i < n; i++) {
            union { int64_t iv; double d; } u; u.iv = (int64_t)(intptr_t)text_out(parts[(size_t)i]);
            arr->data[i] = u.d;
        }
        arr->flags |= 3;
        if (n > 0) {
            arr->elem_tags = (int8_t*)malloc((size_t)n);
            for (int64_t i = 0; i < n; i++) arr->elem_tags[i] = (int8_t)JD_TAG_STR;
            arr->flags |= 8;
        }
        return arr;
    }, [] { return jdb_array_new(0); });
}

// ── Maps / Objects (string-keyed) ──────────────────────────────
// Keys in insertion order; a map of 16 keys or more finds them through a
// hash index built on the first lookup that needs it.
// Layout: { count, capacity, char** keys, double* values, int32* tags,
// index } - vm_bridge.cpp mirrors it as JdbMapFwd.
// Tag values follow JdTag enum (jdb_tags.h): F64, STR, ARR, NATIVE_MAP.

struct JdbMap {
    int64_t count;
    int64_t capacity;
    char** keys;
    double* values;
    int32_t* tags;
    void* index;     // MapIndex*, or null while none is built
    int32_t lower_keys;  // made by a builtin; see jdb_lower_keys.h
    int64_t vm_origin;   // the VM map this one was copied from for a parameter, or 0
};

JdbMap* jdb_map_new() {
    auto* m = (JdbMap*)malloc(sizeof(JdbMap));
    if (!m) jdb_fatal_oom();
    m->count = 0;
    m->capacity = 0;
    m->keys = nullptr;
    m->values = nullptr;
    m->tags = nullptr;
    m->index = nullptr;
    m->lower_keys = 0;
    m->vm_origin = 0;
    return m;
}

// ── Event System (ON / RAISEEVENT) ──────────────────────────
// Handlers have signature void (*)(JdbArray*). RAISEEVENT packs
// the supplied scalar arg into a fresh one-element string array
// and invokes the registered handler synchronously.

}  // close extern "C" so we can use std::unordered_map below

#include <unordered_map>

typedef void (*JdbEventHandler)(JdbArray*);
static std::unordered_map<std::string, JdbEventHandler> g_event_handlers;

extern "C" {

// What an event hands its handler goes to the counts, so the next drain
// frees it unless the handler kept it.
void* jdb_rc_new(void* p, int32_t kind);
void jdb_rc_own_cells(int64_t bits);
void jdb_rc_adopt(int64_t parent_bits, int64_t child_bits);

void jdb_event_on(const char* name, void* handler) {
    jdb_guard_void([&] {
        if (!name || !handler) return;
        g_event_handlers[name] = (JdbEventHandler)handler;
    });
}

void jdb_event_raise_str(const char* name, const char* arg) {
    jdb_guard_void([&] {
        if (!name) return;
        auto it = g_event_handlers.find(name);
        if (it == g_event_handlers.end() || !it->second) return;
        auto* arr = jdb_array_new(1);
        arr->flags |= 3;  // string-flag
        union { double d; int64_t i; } u;
        u.i = (int64_t)(intptr_t)_strdup(arg ? arg : "");
        arr->data[0] = u.d;
        jdb_rc_new(arr, JD_TAG_ARR);
        jdb_rc_own_cells((int64_t)(intptr_t)arr);
        { CompiledCall open; it->second(arr); }
    });
}

// The handler receives the array RAISEEVENT built from its data; the
// caller registered it with the counts.
void jdb_event_raise_arr(const char* name, JdbArray* data) {
    jdb_guard_void([&] {
        if (!name || !data) return;
        auto it = g_event_handlers.find(name);
        if (it == g_event_handlers.end() || !it->second) return;
        { CompiledCall open; it->second(data); }
    });
}

// Forward decls - definitions are further down the file.
JdbMap* jdb_map_new();
void jdb_map_set_f64(JdbMap* m, const char* key, double val);
void jdb_map_set_str(JdbMap* m, const char* key, const char* val);
void jdb_map_set_tagged(JdbMap* m, const char* key, double val, int32_t tag);
JdbArray* jdb_split(const char* src, const char* delim);

// ── SDL event-handler trampoline (native mode) ──────────────────
//
// In native mode the bridge in jdbrt.dll holds the event_handlers map
// (set up via __EVENT_ON), but the handler bodies live as LLVM-IR in
// the .exe. The bridge can't reach them with vm.call_function.
//
// Instead, the .exe registers user handlers in this trampoline and
// installs jdrt_dispatch_event as the bridge's user_event_dispatch.
// When an SDL event fires, the bridge marshals the info-Map fields
// into (args, tags, nargs) and the trampoline rebuilds the
// JdbArray + JdbMap that the LLVM-compiled handler expects.
//
// Schema mirrors VM::event_poll (vm.cpp):
//   KEYDOWN/KEYUP: scancode (i64), keycode (i64), key (str), repeat (i64)
//   MOUSEDOWN/UP : button (i64), x (i64), y (i64)
//   MOUSEMOVE    : x (i64), y (i64)
//   QUIT         : (no payload)

typedef void (*JdbEventFn)(JdbArray*);

static JdbEventFn g_h_keydown   = nullptr;
static JdbEventFn g_h_keyup     = nullptr;
static JdbEventFn g_h_quit      = nullptr;
static JdbEventFn g_h_mousedown = nullptr;
static JdbEventFn g_h_mouseup   = nullptr;
static JdbEventFn g_h_mousemove = nullptr;

// Handlers for every other event name (forms controls, custom events).
// These arrive on a keyed wire format - see the generic branch in
// jdrt_dispatch_event.
static std::unordered_map<std::string, JdbEventFn> g_h_custom;

void jdrt_register_event_handler(const char* name, void* fn) {
    if (!name || !fn) return;
    if (strcmp(name, "KEYDOWN") == 0)        g_h_keydown   = (JdbEventFn)fn;
    else if (strcmp(name, "KEYUP") == 0)     g_h_keyup     = (JdbEventFn)fn;
    else if (strcmp(name, "QUIT") == 0)      g_h_quit      = (JdbEventFn)fn;
    else if (strcmp(name, "MOUSEDOWN") == 0) g_h_mousedown = (JdbEventFn)fn;
    else if (strcmp(name, "MOUSEUP") == 0)   g_h_mouseup   = (JdbEventFn)fn;
    else if (strcmp(name, "MOUSEMOVE") == 0) g_h_mousemove = (JdbEventFn)fn;
    else                                     g_h_custom[name] = (JdbEventFn)fn;
}

static const char* event_arg_str(const int64_t* args, int i, int nargs) {
    if (i < 0 || i >= nargs) return "";
    const char* s = (const char*)(intptr_t)args[i];
    return s ? s : "";
}

// Wrap a JdbMap* in a length-1 JdbArray, encoding the pointer the same
// way the LLVM-codegen ARRAY_LITERAL with a Map element does.
static JdbArray* wrap_map_in_array(JdbMap* m) {
    auto* a = jdb_array_new(1);
    union { double d; intptr_t p; } u;
    u.p = (intptr_t)m;
    a->data[0] = u.d;
    a->flags |= 1;  // bit 0 = ptr/nested element
    // The cell is a map, and the pointer bit alone does not say so: a reader
    // takes it for a nested array, which is what TYPEOF answered where the
    // interpreter says OBJECT.
    a->elem_tags = (int8_t*)malloc(1);
    a->elem_tags[0] = (int8_t)JD_TAG_NATIVE_MAP;
    a->flags |= 8;
    return a;
}

// A handler may answer by writing into the info map it was handed. On this
// side of the bridge that map is a copy, so after the handler returns the
// fields travel back to the object the raiser still holds.
void jdrt_event_writeback(void* map);

static void call_event_handler(JdbEventFn fn, JdbMap* m) {
    jdb_rc_new(m, JD_TAG_NATIVE_MAP);
    // A container among the fields (a list the bridge sent) belongs to the
    // map, so it goes when the map does.
    for (int64_t i = 0; i < m->count; i++) {
        int32_t t = m->tags[i];
        if (t != JD_TAG_ARR && t != JD_TAG_NATIVE_MAP) continue;
        union { double d; int64_t i; } u; u.d = m->values[i];
        jdb_rc_new((void*)(intptr_t)u.i, t);
        jdb_rc_adopt((int64_t)(intptr_t)m, u.i);
    }
    auto* a = (JdbArray*)jdb_rc_new(wrap_map_in_array(m), JD_TAG_ARR);
    jdb_rc_adopt((int64_t)(intptr_t)a, (int64_t)(intptr_t)m);
    { CompiledCall open; fn(a); }
    jdrt_event_writeback(m);
}

void jdrt_dispatch_event(const char* event_name,
                         const int64_t* args, const int32_t* tags, int nargs) {
    // The six SDL events have fixed positional schemas and ignore tags;
    // the generic branch at the bottom reads the keyed format via tags.
    if (!event_name) return;

    if (strcmp(event_name, "QUIT") == 0) {
        if (!g_h_quit) return;
        auto* a = jdb_array_new(0);
        jdb_rc_new(a, JD_TAG_ARR);
        CompiledCall open;
        g_h_quit(a);
        return;
    }

    if (strcmp(event_name, "KEYDOWN") == 0 || strcmp(event_name, "KEYUP") == 0) {
        JdbEventFn fn = (event_name[3] == 'D') ? g_h_keydown : g_h_keyup;
        if (!fn) return;
        JdbMap* m = jdb_map_new();
        if (nargs >= 1) jdb_map_set_f64(m, "scancode", (double)args[0]);
        if (nargs >= 2) jdb_map_set_f64(m, "keycode",  (double)args[1]);
        if (nargs >= 3) jdb_map_set_str(m, "key",      event_arg_str(args, 2, nargs));
        if (nargs >= 4) jdb_map_set_f64(m, "repeat",   (double)args[3]);
        call_event_handler(fn, m);
        return;
    }

    if (strcmp(event_name, "MOUSEDOWN") == 0 || strcmp(event_name, "MOUSEUP") == 0) {
        JdbEventFn fn = (event_name[5] == 'D') ? g_h_mousedown : g_h_mouseup;
        if (!fn) return;
        JdbMap* m = jdb_map_new();
        if (nargs >= 1) jdb_map_set_f64(m, "button", (double)args[0]);
        if (nargs >= 2) jdb_map_set_f64(m, "x",      (double)args[1]);
        if (nargs >= 3) jdb_map_set_f64(m, "y",      (double)args[2]);
        call_event_handler(fn, m);
        return;
    }

    if (strcmp(event_name, "MOUSEMOVE") == 0) {
        if (!g_h_mousemove) return;
        JdbMap* m = jdb_map_new();
        if (nargs >= 1) jdb_map_set_f64(m, "x", (double)args[0]);
        if (nargs >= 2) jdb_map_set_f64(m, "y", (double)args[1]);
        call_event_handler(g_h_mousemove, m);
        return;
    }

    // Every other event arrives keyed: (key STR, value) pairs, built by
    // the bridge for any name outside the six SDL schemas. Rebuild the
    // info map generically and hand it to the registered handler; no
    // handler means the event was bound speculatively - drop it.
    auto cit = g_h_custom.find(event_name);
    if (cit == g_h_custom.end() || !cit->second) return;
    JdbMap* m = jdb_map_new();
    for (int i = 0; i + 1 < nargs; i += 2) {
        const char* key = event_arg_str(args, i, nargs);
        if (!key || !key[0]) continue;
        int32_t vtag = tags ? tags[i + 1] : JD_TAG_I64;
        if (vtag == JD_TAG_STR) {
            jdb_map_set_str(m, key, event_arg_str(args, i + 1, nargs));
        } else if (vtag == JD_TAG_ARR) {
            // a string array, joined by the unit separator on the bridge side
            const char* joined = event_arg_str(args, i + 1, nargs);
            JdbArray* arr = joined[0] ? jdb_split(joined, "\x1f") : jdb_array_new(0);
            union { double d; intptr_t p; } u;
            u.p = (intptr_t)arr;
            jdb_map_set_tagged(m, key, u.d, JD_TAG_ARR);
        } else if (vtag == JD_TAG_F64) {
            double d;
            memcpy(&d, &args[i + 1], sizeof(double));
            jdb_map_set_f64(m, key, d);
        } else {  // I64 / BOOL wire as integer
            jdb_map_set_f64(m, key, (double)args[i + 1]);
        }
    }
    call_event_handler(cit->second, m);
}

static void map_grow(JdbMap* m) {
    int64_t newcap = m->capacity ? m->capacity * 2 : 8;
    char** keys = (char**)realloc(m->keys, newcap * sizeof(char*));
    if (keys) m->keys = keys;
    double* values = keys ? (double*)realloc(m->values, newcap * sizeof(double)) : nullptr;
    if (values) m->values = values;
    int32_t* tags = values ? (int32_t*)realloc(m->tags, newcap * sizeof(int32_t)) : nullptr;
    if (!tags) jdb_fatal_oom();
    m->tags = tags;
    m->capacity = newcap;
}

static bool rc_on_owner();

// The positions of a big map's keys. It covers the first `covered` keys, so
// keys appended since (the bridge appends without it) join on the next
// lookup; a removed key drops it, since the keys after it move.
struct MapIndex {
    std::unordered_map<std::string_view, int64_t> at;
    int64_t covered = 0;
};

static void map_index_drop(JdbMap* m) {
    delete (MapIndex*)m->index;
    m->index = nullptr;
}

static int64_t map_find_linear(JdbMap* m, const char* key) {
    for (int64_t i = 0; i < m->count; i++) {
        if (m->keys[i] && strcmp(m->keys[i], key) == 0) return i;
    }
    return -1;
}

static int64_t map_find_exact(JdbMap* m, const char* key);

static int64_t map_find(JdbMap* m, const char* key) {
    int64_t at = map_find_exact(m, key);
    if (at >= 0 || !m || !key || !m->lower_keys) return at;
    std::string lower = jdb_lowered_key(key);
    if (lower.empty()) return -1;
    at = map_find_exact(m, lower.c_str());
    if (at >= 0) jdb_warn_upper_key(key, lower);
    return at;
}

static int64_t map_find_exact(JdbMap* m, const char* key) {
    if (!m || !key) return -1;
    // The index is built and read on the thread the counts belong to only;
    // another thread (a compiled HTTP handler) scans.
    if (m->count < 16 || !rc_on_owner()) return map_find_linear(m, key);
    try {
        auto* ix = (MapIndex*)m->index;
        if (!ix) m->index = ix = new MapIndex;
        if (ix->covered > m->count) { ix->at.clear(); ix->covered = 0; }
        for (; ix->covered < m->count; ix->covered++)
            if (const char* k = m->keys[ix->covered]) ix->at.emplace(k, ix->covered);
        auto it = ix->at.find(std::string_view(key));
        return it == ix->at.end() ? -1 : it->second;
    } catch (...) {
        map_index_drop(m);
        return map_find_linear(m, key);
    }
}

// A map owns the copy of every string it stores (the getters hand out
// copies too), so the string a key held is released once the key is
// written over.
static void map_drop_cell_str(int32_t tag, double bits) {
    if (tag != JD_TAG_STR) return;
    union { double d; int64_t i; } u; u.d = bits;
    jdb_str_drop((char*)(intptr_t)u.i);
}

// A key written over or removed: the string it held goes, and a container
// it held loses this map as a holder.
static void map_let_go(JdbMap* m, int32_t tag, double bits) {
    if (tag == JD_TAG_ARR || tag == JD_TAG_NATIVE_MAP) rc_disown_cell(m, bits);
    else map_drop_cell_str(tag, bits);
}

void jdb_map_set_f64(JdbMap* m, const char* key, double val) {
    if (!m || !key) return;
    int64_t idx = map_find(m, key);
    int32_t old_tag = JD_TAG_NONE;
    double old_bits = 0;
    if (idx < 0) {
        if (m->count == m->capacity) map_grow(m);
        idx = m->count++;
        m->keys[idx] = _strdup(key);
    } else {
        old_tag = m->tags[idx];
        old_bits = m->values[idx];
    }
    m->values[idx] = val;
    m->tags[idx] = JD_TAG_F64;
    map_let_go(m, old_tag, old_bits);
}

void jdb_map_set_str(JdbMap* m, const char* key, const char* val) {
    if (!m || !key) return;
    int64_t idx = map_find(m, key);
    int32_t old_tag = JD_TAG_NONE;
    double old_bits = 0;
    if (idx < 0) {
        if (m->count == m->capacity) map_grow(m);
        idx = m->count++;
        m->keys[idx] = _strdup(key);
    } else {
        old_tag = m->tags[idx];
        old_bits = m->values[idx];
    }
    union { int64_t i; double d; } u; u.i = (int64_t)(intptr_t)jdb_str_dup_binary(val);
    m->values[idx] = u.d;
    m->tags[idx] = JD_TAG_STR;
    map_let_go(m, old_tag, old_bits);
}

static void map_put_cell(JdbMap* m, const char* key, double val, int32_t tag);

// A whole number is held as its 64 bits, every other number as the double.
static inline double map_cell_int(int64_t v) { double d; memcpy(&d, &v, sizeof d); return d; }
static inline int64_t map_cell_bits(double cell) { int64_t i; memcpy(&i, &cell, sizeof i); return i; }
static inline double map_cell_num(double cell, int32_t tag) {
    return tag == JD_TAG_I64 ? (double)map_cell_bits(cell) : cell;
}

// `val` is the number itself for INT64 and BOOL, the value's bits otherwise.
void jdb_map_set_tagged(JdbMap* m, const char* key, double val, int32_t tag) {
    if (tag == JD_TAG_I64) val = map_cell_int((int64_t)val);
    map_put_cell(m, key, val, tag);
}

void jdb_map_set_int(JdbMap* m, const char* key, int64_t val) {
    map_put_cell(m, key, map_cell_int(val), JD_TAG_I64);
}

// A value whose kind only the running program knows: `bits` is the number
// itself for INT64 and BOOL, the value's bits otherwise.
void jdb_map_set_bits(JdbMap* m, const char* key, int64_t bits, int32_t tag) {
    if (tag == JD_TAG_I64) { jdb_map_set_int(m, key, bits); return; }
    double d;
    if (tag == JD_TAG_BOOL) d = (double)bits;
    else memcpy(&d, &bits, sizeof d);
    jdb_map_set_tagged(m, key, d, tag);
}

// Store an already-punned f64 value with an explicit tag. Used when the
// setter knows the value is actually a map/array ptr punned as f64 - the
// default f64 setter would stomp the tag back to F64 and lose the
// type identity needed by the tagged getter.
//
// For tag=STR, `val` holds a punned char* (pointer bits). We strdup the
// referenced string so the map owns its copy (matches jdb_map_set_str).
static void map_put_cell(JdbMap* m, const char* key, double val, int32_t tag) {
    if (!m || !key) return;
    int64_t idx = map_find(m, key);
    int32_t old_tag = JD_TAG_NONE;
    double old_bits = 0;
    if (idx < 0) {
        if (m->count == m->capacity) map_grow(m);
        idx = m->count++;
        m->keys[idx] = _strdup(key);
    } else {
        old_tag = m->tags[idx];
        old_bits = m->values[idx];
    }
    if (tag == JD_TAG_STR) {
        union { double d; int64_t i; } u; u.d = val;
        const char* s = (const char*)(intptr_t)u.i;
        union { int64_t i; double d; } out; out.i = (int64_t)(intptr_t)jdb_str_dup_binary(s);
        m->values[idx] = out.d;
    } else {
        m->values[idx] = keep_vm_handle(val, tag);
    }
    m->tags[idx] = tag;
    map_let_go(m, old_tag, old_bits);
}

double jdb_map_get_f64(JdbMap* m, const char* key) {
    int64_t idx = map_find(m, key);
    if (idx < 0) return 0;
    // String value: caller asked for an f64, so we refuse rather than
    // pun the pointer bits. Use jdb_map_get_str when the field is a string.
    if (m->tags[idx] == JD_TAG_STR) {
        return 0;
    }
    return map_cell_num(m->values[idx], m->tags[idx]);
}

// A field holding a whole number with all its 64 bits: answers 1 and writes
// it to out, or answers 0 for any other kind.
int32_t jdb_map_get_whole(JdbMap* m, const char* key, int64_t* out) {
    int64_t idx = map_find(m, key);
    if (idx < 0 || m->tags[idx] != JD_TAG_I64) return 0;
    union { double d; int64_t i; } u; u.d = m->values[idx];
    *out = u.i;
    return 1;
}

char* jdb_map_get_str(JdbMap* m, const char* key) {
    int64_t idx = map_find(m, key);
    // An absent key reads as NONE, which prints as its name.
    if (idx < 0) return _strdup("NONE");
    if (m->tags[idx] == JD_TAG_STR) {
        union { double d; int64_t i; } u; u.d = m->values[idx];
        const char* s = (const char*)(intptr_t)u.i;
        return jdb_str_dup_binary(s);
    }
    // A truth value reads back as TRUE/FALSE, matching how it prints.
    if (m->tags[idx] == JD_TAG_BOOL)
        return _strdup(m->values[idx] != 0.0 ? "TRUE" : "FALSE");
    // A date reads back as its local ISO timestamp, matching how it prints.
    if (m->tags[idx] == JD_TAG_DATE) return jdb_cvdate_num(m->values[idx]);
    if (m->tags[idx] == JD_TAG_I64) return jdb_int_to_str(map_cell_bits(m->values[idx]));
    char buf[400];
    jdb_format_double(buf, (int)sizeof(buf), m->values[idx]);
    return _strdup(buf);
}

static char* interned_word(const char* w);

// A text slot never holds NONE, so the kind of a text is STRING.
char* jdb_typeof_str(const char*) {
    return interned_word("STRING");
}

char* jdb_bool_to_str(int64_t v) {
    return _strdup(v ? "TRUE" : "FALSE");
}

int64_t jdb_map_has(JdbMap* m, const char* key) {
    return map_find(m, key) >= 0 ? 1 : 0;
}

// ISNONE of m{key}: the key is missing or holds NONE (a JSON null that
// came over from the VM).
int64_t jdb_map_is_none(JdbMap* m, const char* key) {
    if (!m || !key) return 1;
    int64_t idx = map_find(m, key);
    return (idx < 0 || m->tags[idx] == JD_TAG_NONE) ? 1 : 0;
}

// Removes one key; answers whether it was there.
int64_t jdb_map_delete(JdbMap* m, const char* key) {
    if (!m || !key) return 0;
    int64_t idx = map_find(m, key);
    if (idx < 0) return 0;
    map_index_drop(m);
    free(m->keys[idx]);
    map_let_go(m, m->tags[idx], m->values[idx]);
    for (int64_t i = idx + 1; i < m->count; i++) {
        m->keys[i - 1] = m->keys[i];
        m->values[i - 1] = m->values[i];
        m->tags[i - 1] = m->tags[i];
    }
    m->count--;
    return 1;
}

// ── MAP.CLEAR / MAP.MERGE ────────────────────────────────────
// The arguments arrive as (bits, tag): a native map, a VM value, or an f64
// slot carrying the pointer bits of a map.

extern "C" void jdrt_call_typed_void(void* rt, const char* name,
                                     const int64_t* args, const int32_t* tags, int nargs);
extern "C" int64_t jdrt_map_to_handle(void* rt, void* map);
extern "C" void* jdrt_handle_to_map(void* rt, int64_t h);

// A map parameter handed a VM map works on a native copy. The copy keeps the
// handle, so MAP.MERGE and MAP.CLEAR reach the caller's map too.
void jdb_map_set_origin(JdbMap* m, int64_t h) {
    if (m) m->vm_origin = h;
}

static bool map_has_origin(const JdbMap* m) {
    return m->vm_origin && g_jdrt_handle &&
           jdrt_val_kind(g_jdrt_handle, m->vm_origin) == 5;  // an object
}

static int64_t map_origin_of(const JdbMap* m) {
    return map_has_origin(m) ? m->vm_origin : 0;
}

static void vm_map_merge(int64_t dst, int64_t src, int32_t src_kind) {
    if (src_kind == JD_TAG_NATIVE_MAP)
        src = jdrt_map_to_handle(g_jdrt_handle, (void*)(intptr_t)src);
    const int64_t args[] = { dst, src };
    const int32_t tags[] = { JD_TAG_VM_HANDLE, JD_TAG_VM_HANDLE };
    jdrt_call_typed_void(g_jdrt_handle, "MAP.MERGE", args, tags, 2);
}

static void vm_map_clear(int64_t map) {
    const int32_t tags[] = { JD_TAG_VM_HANDLE };
    jdrt_call_typed_void(g_jdrt_handle, "MAP.CLEAR", &map, tags, 1);
}

// NATIVE_MAP or VM_HANDLE for what can be used as a map, NONE for the rest.
static int32_t map_arg_kind(int64_t bits, int32_t tag) {
    if (tag == JD_TAG_VM_HANDLE) return g_jdrt_handle ? JD_TAG_VM_HANDLE : JD_TAG_NONE;
    if ((uint64_t)bits < 4096 || (uint64_t)bits >= (1ULL << 47) ||
        udt_is_live((const void*)(intptr_t)bits))
        return JD_TAG_NONE;
    if (tag == JD_TAG_NATIVE_MAP) return JD_TAG_NATIVE_MAP;
    if ((tag == JD_TAG_I64 || tag == JD_TAG_ARR) &&
        rc_kind_of((uintptr_t)bits) == JD_TAG_NATIVE_MAP)
        return JD_TAG_NATIVE_MAP;
    return JD_TAG_NONE;
}

// Every key of src goes into dst. dst takes its own copy of a string and
// counts for a container it now shares with src.
static void map_copy_cells(JdbMap* dst, const JdbMap* src) {
    for (int64_t i = 0; i < src->count; i++) {
        const char* key = src->keys[i];
        if (!key) continue;
        int32_t tag = src->tags[i];
        double val = src->values[i];
        bool container = tag == JD_TAG_ARR || tag == JD_TAG_NATIVE_MAP;
        int64_t at = map_find(dst, key);
        // The cell that holds this very value already counts for it.
        if (at >= 0 && tag != JD_TAG_STR && dst->tags[at] == tag &&
            memcmp(&dst->values[at], &val, sizeof val) == 0)
            continue;
        map_put_cell(dst, key, val, tag);
        if (container) {
            union { double d; int64_t i; } u; u.d = val;
            jdb_rc_adopt((int64_t)(intptr_t)dst, u.i);
        }
    }
}

// Merges a VM map into a native one through a native copy of it. The
// containers of the copy go to the counts and to dst; the rest is freed.
static void map_merge_from_vm(JdbMap* dst, int64_t h) {
    JdbMap* copy = (JdbMap*)jdrt_handle_to_map(g_jdrt_handle, h);
    if (!copy) return;
    for (int64_t i = 0; i < copy->count; i++)
        if (copy->tags[i] == JD_TAG_ARR || copy->tags[i] == JD_TAG_NATIVE_MAP) {
            union { double d; int64_t i; } u; u.d = copy->values[i];
            jdb_rc_new((void*)(intptr_t)u.i, copy->tags[i]);
        }
    map_copy_cells(dst, copy);
    for (int64_t i = 0; i < copy->count; i++) {
        free(copy->keys[i]);
        if (copy->tags[i] == JD_TAG_STR) {
            union { double d; int64_t i; } u; u.d = copy->values[i];
            jdrt_str_free((char*)(intptr_t)u.i);
        }
    }
    free(copy->keys);
    free(copy->values);
    free(copy->tags);
    free(copy);
}

void jdb_map_merge(int64_t dst, int32_t dst_tag, int64_t src, int32_t src_tag) {
    jdb_guard_void([&] {
        int32_t dk = map_arg_kind(dst, dst_tag);
        int32_t sk = map_arg_kind(src, src_tag);
        if (dk == JD_TAG_NONE) {
            jdb_err_set("MAP.MERGE: the first argument must be a map", 1);
            return;
        }
        if (sk == JD_TAG_NONE) {
            jdb_err_set("MAP.MERGE: the second argument must be a map", 1);
            return;
        }
        if (dk == JD_TAG_VM_HANDLE) {
            vm_map_merge(dst, src, sk);
            return;
        }
        JdbMap* m = (JdbMap*)(intptr_t)dst;
        if (map_has_origin(m)) vm_map_merge(m->vm_origin, src, sk);
        if (sk == JD_TAG_VM_HANDLE) map_merge_from_vm(m, src);
        else if (src != dst) map_copy_cells(m, (const JdbMap*)(intptr_t)src);
    });
}

void jdb_map_clear(int64_t map, int32_t tag) {
    jdb_guard_void([&] {
        int32_t kind = map_arg_kind(map, tag);
        if (kind == JD_TAG_NONE) {
            jdb_err_set("MAP.CLEAR: the argument must be a map", 1);
            return;
        }
        if (kind == JD_TAG_VM_HANDLE) {
            vm_map_clear(map);
            return;
        }
        JdbMap* m = (JdbMap*)(intptr_t)map;
        if (map_has_origin(m)) vm_map_clear(m->vm_origin);
        map_index_drop(m);
        for (int64_t i = 0; i < m->count; i++) {
            free(m->keys[i]);
            map_let_go(m, m->tags[i], m->values[i]);
        }
        m->count = 0;
    });
}

// Frees a map the program owns outright, with its keys, its strings and the
// maps nested in it. Arrays and VM handles in its cells are not followed:
// the codegen only hands over maps that hold none.
static void rc_forget(const void* p);
void jdb_map_free_tree(JdbMap* m) {
    if (!m) return;
    rc_forget(m);
    for (int64_t i = 0; i < m->count; i++) {
        free(m->keys[i]);
        map_drop_cell_str(m->tags[i], m->values[i]);
        if (m->tags[i] == JD_TAG_NATIVE_MAP) {
            union { double d; int64_t i; } u; u.d = m->values[i];
            jdb_map_free_tree((JdbMap*)(intptr_t)u.i);
        }
    }
    map_index_drop(m);
    free(m->keys);
    free(m->values);
    free(m->tags);
    free(m);
}

// ── Reference counts for arrays and maps ─────────────────────
//
// A container the compiled code made (a literal, an array the bridge built)
// is registered here with a count of zero and put in the pool. A variable
// that stores it counts one; overwriting the variable, or the end of the
// FUNC that owns it, takes one away. At the end of a loop pass the pool
// frees what was made inside the pass and nobody counts. A container that
// went into a cell, a closure or a builtin that keeps its arguments is
// pinned and never freed, since those holders do not count.
//
// Only pointers in the registry are ever freed, so a slot whose bits are a
// number, a VM handle or a container this file did not register is passed
// over. A count that reaches zero from a global slot waits for the end of a
// pass of a loop in the main program, where no expression is half done; one
// from a local slot is freed at the end of the current pass.
//
// Everything here runs on the thread that first used it. A callback the VM
// runs on another thread counts nothing and frees nothing.

namespace {

struct RcEntry {
    uintptr_t key;       // 0 = empty, 1 = deleted
    uint64_t gen;
    int32_t rc;
    uint8_t kind;        // JD_TAG_ARR or JD_TAG_NATIVE_MAP
    uint8_t pinned;
    uint8_t owns_cells;  // an array whose string cells nobody else points at
    uint8_t lend;        // a FUNC's answer: how its receiver may take the texts
    uintptr_t owner;     // the array whose cell holds it and counts for it
    uint64_t owner_gen;
};

struct RcPoolItem { uintptr_t key; uint64_t gen; };

struct RcState {
    RcEntry* slots = nullptr;
    size_t cap = 0;      // power of two
    size_t used = 0;     // live + deleted
    size_t live = 0;
    uint64_t next_gen = 1;
    std::vector<RcPoolItem> pool;
    std::vector<RcPoolItem> zombies;
    // Holders beyond the owner: a container in cells of several holders, or
    // in several cells of one, counts once per cell. Keyed by the container,
    // each item a holder and its generation.
    std::unordered_map<uintptr_t, std::vector<RcPoolItem>> extra;
    std::vector<char*> str_later;  // strings global slots let go of inside a FUNC or SUB
    std::vector<void*> udt_later;  // UDT instances a frame let go of, freed like str_later
    int func_depth = 0;  // FUNC frames on the stack; a SUB chain from the main program is depth 0
    bool init = false;
    bool off = false;
    std::thread::id owner{};
};

}

static RcState g_rc;

// A call of a compiled handler on a server's thread (jdb_rc_guest_enter)
// counts as the main thread's own: the program holds the exec lock while it
// runs and lets a handler in only while it waits, so the two never touch
// the counts at once.
static bool g_rc_guests = false;
static thread_local bool g_rc_guest = false;
static int g_rc_guest_depth = 0;
// Containers registered from this generation on were made by the guest
// call; the main thread, waiting in the middle of what it does, may still
// hold an older one it does not count, so a guest frees only its own.
static uint64_t g_rc_guest_gen = 0;
// The main program waits in HTTP.SERVER.WAIT at its own level, where a guest
// may free what the program let go of.
static bool g_rc_parked = false;
// The main program stands at a statement that handed control to the runtime
// (RAISEEVENT, a call by name, an event pump) with no frame open: the
// statement set this itself, and it is taken back while a handler runs.
static bool g_rc_stmt_parked = false;

// Whether a guest call may free this container or text now.
static inline bool rc_guest_may_free(uint64_t gen) {
    return !g_rc_guest || g_rc_parked || gen >= g_rc_guest_gen;
}

static inline std::thread::id rc_this_thread() { return std::this_thread::get_id(); }

static inline size_t rc_hash(uintptr_t k) {
    k ^= k >> 33; k *= 0xff51afd7ed558ccdULL; k ^= k >> 33;
    return (size_t)k;
}

static uint64_t g_rc_finds = 0;  // registry lookups, for JDB_RC_STATS

// A program compiled with JDB_RC_RULE counts every container by one rule:
// each slot or cell that holds it owns one count, and it goes at zero. A
// pin is then a count nobody gives back, tallied for JDB_RC_STATS.
static bool g_rc_rule = false;
static uint64_t g_rc_rule_pins = 0;
extern "C" void jdb_rc_set_rule(void) { g_rc_rule = true; }

// JDB_RC_TRACE=1: every change of a count, with the container and the count
// after it, on stderr.
static int g_rc_trace = -1;
static void rc_trace(const char* what, uintptr_t k, int rc) {
    if (g_rc_trace < 0) g_rc_trace = std::getenv("JDB_RC_TRACE") != nullptr;
    if (g_rc_trace) fprintf(stderr, "RC %-8s %p %d\n", what, (void*)k, rc);
}

static void rc_keep(RcEntry* e) {
    if (!g_rc_rule) { e->pinned = 1; return; }
    e->rc++;
    g_rc_rule_pins++;
}

// JDB_RC_STATS=1: what the counts still hold when the program ends, to
// tell a container kept for good (pinned) from one nobody released.
static void rc_debug_stats() {
    size_t pinned = 0, live = 0, zero = 0;
    for (size_t i = 0; i < g_rc.cap; i++) {
        RcEntry& e = g_rc.slots[i];
        if (e.key < 2) continue;
        live++;
        if (e.pinned) pinned++;
        if (e.rc == 0) zero++;
    }
    fprintf(stderr, "RCSTATS live=%zu pinned=%zu rc0=%zu pool=%zu zombies=%zu extra=%zu finds=%llu rule_pins=%llu\n",
            live, pinned, zero, g_rc.pool.size(), g_rc.zombies.size(), g_rc.extra.size(),
            (unsigned long long)g_rc_finds, (unsigned long long)g_rc_rule_pins);
}

static bool rc_ready() {
    if (!g_rc.init) {
        g_rc.init = true;
        g_rc.off = std::getenv("JDB_RC_OFF") != nullptr;
        g_rc.owner = rc_this_thread();
        if (std::getenv("JDB_RC_STATS")) atexit(rc_debug_stats);
    }
    return !g_rc.off && (g_rc.owner == rc_this_thread() || g_rc_guest);
}

// The thread the counts belong to, whether they are kept or not (JDB_RC_OFF),
// or a guest call of it. Bookkeeping any other thread would do - a callback
// outside a guest call - is left out: what it lets go of stays, which can
// leak but never frees under the main thread.
static bool rc_on_owner() {
    rc_ready();
    return g_rc.owner == rc_this_thread() || g_rc_guest;
}

static RcEntry* rc_find(uintptr_t k) {
    g_rc_finds++;
    if (!g_rc.cap || k < 2) return nullptr;
    size_t mask = g_rc.cap - 1;
    for (size_t i = rc_hash(k) & mask;; i = (i + 1) & mask) {
        RcEntry& e = g_rc.slots[i];
        if (e.key == k) return &e;
        if (e.key == 0) return nullptr;
    }
}

// The kind the counts know a container by (JD_TAG_ARR or JD_TAG_NATIVE_MAP),
// or -1 when they do not know it.
static int rc_kind_of(uintptr_t k) {
    RcEntry* e = rc_find(k);
    return e ? (int)e->kind : -1;
}

static bool rc_knows_array(uintptr_t k) {
    return g_rc.cap && rc_ready() && rc_kind_of(k) == JD_TAG_ARR;
}

// Whether an array the counts know owns the texts in its cells.
static bool rc_owns_texts(uintptr_t k) {
    RcEntry* e = rc_find(k);
    return e && e->kind == JD_TAG_ARR && e->owns_cells;
}

static void rc_rehash(size_t cap) {
    RcEntry* old = g_rc.slots;
    size_t old_cap = g_rc.cap;
    g_rc.slots = (RcEntry*)calloc(cap, sizeof(RcEntry));
    if (!g_rc.slots) jdb_fatal_oom();
    g_rc.cap = cap;
    g_rc.used = g_rc.live;
    size_t mask = cap - 1;
    for (size_t j = 0; j < old_cap; j++) {
        if (old[j].key < 2) continue;
        size_t i = rc_hash(old[j].key) & mask;
        while (g_rc.slots[i].key != 0) i = (i + 1) & mask;
        g_rc.slots[i] = old[j];
    }
    free(old);
}

static RcEntry* rc_insert(uintptr_t k) {
    if ((g_rc.used + 1) * 2 > g_rc.cap)
        rc_rehash(g_rc.cap ? (g_rc.live * 4 > g_rc.cap ? g_rc.cap * 2 : g_rc.cap) : 1024);
    size_t mask = g_rc.cap - 1;
    RcEntry* tomb = nullptr;
    for (size_t i = rc_hash(k) & mask;; i = (i + 1) & mask) {
        RcEntry& e = g_rc.slots[i];
        if (e.key == 1 && !tomb) tomb = &e;
        if (e.key == 0) {
            RcEntry* at = tomb ? tomb : &e;
            if (!tomb) g_rc.used++;
            at->key = k;
            at->lend = 0;
            g_rc.live++;
            return at;
        }
    }
}

// JDB_RC_POISON=1 overwrites what is freed, so a holder the counts missed
// reads garbage at once instead of the old values that freed memory keeps.
static bool rc_poison() {
    static int on = -1;
    if (on < 0) on = std::getenv("JDB_RC_POISON") ? 1 : 0;
    return on == 1;
}


// ── Text counts (programs compiled with JDB_TEXT_RC) ─────────────────────────────
//
// A text written into an array cell through the runtime's cell setters is
// entered here with the number of cells that hold it; the cell lets go of
// it when it is written over, popped or freed with its array, and the text
// goes at zero. The cell's tag has said STR before this table is asked: it
// only counts, and a text it does not know is left as before. The entries
// are RcEntry like the containers', in a table of their own, so a lookup of
// a container never meets a text.
struct TrcTable {
    RcEntry* slots = nullptr;
    size_t cap = 0, used = 0, live = 0;
};
static TrcTable g_trc;
static uint64_t g_trc_entered = 0, g_trc_freed = 0, g_trc_foreign = 0;
// Texts entered by a cell of an array the container counts do not know,
// how many of those cells let go again, and how many such counts an array
// took along when the counts came to know it.
static uint64_t g_trc_outside = 0, g_trc_outside_gone = 0, g_trc_outside_kept = 0;
// Copies made where a text passes from one regime to the other: a text the
// table does not know copied for a counted cell, and a counted text copied
// for an owner that frees with jdb_str_drop.
static uint64_t g_trc_cross_in = 0, g_trc_cross_out = 0;
// Texts the compiled program entered as made for a holder, and counted
// texts freed by a loop pass while a frame was open.
static uint64_t g_trc_made = 0, g_trc_framed = 0;

static void trc_debug_stats() {
    fprintf(stderr, "TEXTRC live=%zu entered=%llu freed=%llu foreign_drops=%llu crossings=%llu\n", g_trc.live,
            (unsigned long long)g_trc_entered, (unsigned long long)g_trc_freed,
            (unsigned long long)g_trc_foreign,
            (unsigned long long)(g_trc_cross_in + g_trc_cross_out));
    fprintf(stderr, "TEXTRC_ENTRY made=%llu into_counts=%llu out_of_counts=%llu freed_in_frame=%llu\n",
            (unsigned long long)g_trc_made, (unsigned long long)g_trc_cross_in,
            (unsigned long long)g_trc_cross_out, (unsigned long long)g_trc_framed);
    fprintf(stderr, "TEXTRC_OUTSIDE entered=%llu let_go=%llu taken_along=%llu\n",
            (unsigned long long)g_trc_outside, (unsigned long long)g_trc_outside_gone,
            (unsigned long long)g_trc_outside_kept);
}

// Turned on by a program compiled with JDB_TEXT_RC, whose text slots count
// what they hold: without them a counted text would be freed under a slot.
static bool g_trc_enabled = false;

// The program calls this before anything else, on its main thread, which
// is thereby the thread the counts belong to.
extern "C" void jdb_text_rc_enable(void) {
    if (g_trc_enabled) return;
    g_trc_enabled = true;
    rc_ready();
    if (std::getenv("JDB_RC_STATS")) atexit(trc_debug_stats);
}

static bool trc_wanted() {
    return g_trc_enabled;
}

static bool trc_on() {
    return trc_wanted() && rc_ready() && rc_on_owner();
}

static RcEntry* trc_find(uintptr_t k) {
    if (!g_trc.cap || k < 2) return nullptr;
    size_t mask = g_trc.cap - 1;
    for (size_t i = rc_hash(k) & mask;; i = (i + 1) & mask) {
        RcEntry& e = g_trc.slots[i];
        if (e.key == k) return &e;
        if (e.key == 0) return nullptr;
    }
}

static void trc_rehash(size_t cap) {
    RcEntry* old = g_trc.slots;
    size_t old_cap = g_trc.cap;
    g_trc.slots = (RcEntry*)calloc(cap, sizeof(RcEntry));
    if (!g_trc.slots) jdb_fatal_oom();
    g_trc.cap = cap;
    g_trc.used = g_trc.live;
    size_t mask = cap - 1;
    for (size_t j = 0; j < old_cap; j++) {
        if (old[j].key < 2) continue;
        size_t i = rc_hash(old[j].key) & mask;
        while (g_trc.slots[i].key != 0) i = (i + 1) & mask;
        g_trc.slots[i] = old[j];
    }
    free(old);
}

[[noreturn]] static void trc_broken(const char* what, const void* p) {
    fprintf(stderr, "TEXT_RC: %s %p\n", what, p);
    fflush(stderr);
    std::abort();
}

// Enters a text one cell holds. A live entry at the same address means a
// text was freed without its count; a container there means the address is
// taken by something that is no text.
static RcEntry* trc_enter(char* s) {
    uintptr_t k = (uintptr_t)s;
    if (trc_find(k)) trc_broken("text entered over a live entry", s);
    if (g_rc.cap && rc_find(k)) trc_broken("text entered over a container", s);
    if ((g_trc.used + 1) * 2 > g_trc.cap)
        trc_rehash(g_trc.cap ? (g_trc.live * 4 > g_trc.cap ? g_trc.cap * 2 : g_trc.cap) : 1024);
    size_t mask = g_trc.cap - 1;
    RcEntry* tomb = nullptr;
    for (size_t i = rc_hash(k) & mask;; i = (i + 1) & mask) {
        RcEntry& e = g_trc.slots[i];
        if (e.key == 1 && !tomb) tomb = &e;
        if (e.key == 0) {
            RcEntry* at = tomb ? tomb : &e;
            if (!tomb) g_trc.used++;
            *at = RcEntry{};
            at->key = k;
            at->gen = g_rc.next_gen++;
            at->rc = 1;
            at->kind = JD_TAG_STR;
            g_trc.live++;
            g_trc_entered++;
            return at;
        }
    }
}

static void trc_remove(RcEntry* e) {
    e->key = 1;
    g_trc.live--;
}

// Whether the container counts know this array. One they know holds one
// count of every counted text in its cells and gives each back when the
// cell is written over or the array is freed.
static inline bool trc_array_counted(const void* arr) {
    return g_rc.cap && rc_find((uintptr_t)arr) != nullptr;
}

// The text a cell setter stores: the caller's own text when it is handed,
// else a copy, entered with a count of one. In an array the container
// counts do not know, the entry names the array as the holder of that one
// count (`owner`), so the cell can give it back when it is written over.
static char* trc_into_cell(const JdbArray* arr, const char* s, int handed) {
    bool mine = handed == JDB_TEXT_HANDED && s;
    // A lent text the table does not know belongs to an owner outside the
    // counts: the copy is where it crosses over. A literal has no owner.
    if (!mine && handed == JDB_TEXT_LENT && s && !trc_find((uintptr_t)s)) g_trc_cross_in++;
    char* t = mine ? (char*)s : jdb_str_dup_binary(s);
    RcEntry* e = trc_enter(t);
    if (!trc_array_counted(arr)) {
        e->owner = (uintptr_t)arr;
        g_trc_outside++;
    }
    return t;
}

// One more cell holds a counted text (an array made over another's cells).
static void trc_retain(const char* s) {
    if (RcEntry* e = trc_find((uintptr_t)s)) e->rc++;
}

// A cell lets go of a text. Answers false for a text the table does not
// know, which the caller treats as before.
static bool trc_release(const char* s) {
    RcEntry* e = trc_find((uintptr_t)s);
    if (!e) return false;
    if (--e->rc > 0) return true;
    uint64_t gen = e->gen;
    trc_remove(e);
    g_trc_freed++;
    if (!rc_guest_may_free(gen)) { g_rc.str_later.push_back((char*)s); return true; }
    if (rc_poison()) { if (*s) ((char*)s)[0] = '\x7f'; }
    else jdb_str_drop((char*)s);
    return true;
}

// The text cells of an array the bridge built: each is a copy made for its
// cell alone and is entered with a count of one. A text the table knows
// already is left as it is.
static void trc_enter_cells(JdbArray* a) {
    for (int64_t i = 0; i < a->length; i++) {
        bool str = a->elem_tags ? a->elem_tags[i] == JD_TAG_STR : (a->flags & 2) != 0;
        if (!str) continue;
        union { double d; int64_t i; } u; u.d = a->data[i];
        char* s = (char*)(intptr_t)u.i;
        if (s && !trc_find((uintptr_t)s)) trc_enter(s);
    }
}

// Every text cell of an array that is entered here counts once more: an
// array the counts know holds one count of each counted text in its cells,
// whichever way the cell got it (a builtin's copy of another array's cells,
// a literal over a cell's text), since freeing the array lets go of each.
// A count one of the array's own cells entered while the container counts
// did not know the array is that cell's already: it is not counted again,
// and with `counted_now` (the counts come to know the array) it becomes one
// of the counts the array holds like any other.
static void trc_count_cells(JdbArray* a, bool counted_now) {
    if (!g_trc.live || !a || !a->data || !trc_on()) return;
    for (int64_t i = 0; i < a->length; i++) {
        bool str = a->elem_tags ? a->elem_tags[i] == JD_TAG_STR : (a->flags & 2) != 0;
        if (!str) continue;
        union { double d; int64_t i; } u; u.d = a->data[i];
        RcEntry* e = trc_find((uintptr_t)u.i);
        if (!e) continue;
        if (e->owner == (uintptr_t)a) {
            if (counted_now) { e->owner = 0; g_trc_outside_kept++; }
            continue;
        }
        e->rc++;
    }
}

static void trc_retain_cells(JdbArray* a) { trc_count_cells(a, true); }

// An array the container counts do not know is kept for good with the
// counted texts in it.
static void trc_pin_cells(JdbArray* a) { trc_count_cells(a, false); }

// A text PUSH puts into a cell counts once more. In an array the container
// counts do not know, the entry names the array as the holder of that
// count when it names none yet, so POP or a write over the cell gives it
// back; a count it cannot name stays.
static void trc_retain_pushed(JdbArray* a, double bits) {
    if (!g_trc.live || !trc_on()) return;
    union { double d; int64_t i; } u; u.d = bits;
    RcEntry* e = trc_find((uintptr_t)u.i);
    if (!e) return;
    e->rc++;
    if (!e->owner && !trc_array_counted(a)) {
        e->owner = (uintptr_t)a;
        g_trc_outside++;
    }
}

// A text slot lets go of a counted text. The count may reach zero while the
// value is still on its way somewhere (a FUNC's answer read out of a local),
// so it goes only at the next drain with no FUNC frame open, if nothing has
// counted it again by then.
static std::vector<RcPoolItem> g_trc_zero;

static void trc_release_later(const char* s) {
    RcEntry* e = trc_find((uintptr_t)s);
    if (!e || e->rc <= 0) return;
    if (--e->rc == 0) g_trc_zero.push_back({ e->key, e->gen });
}

// A cell written over or popped lets go of its text the way a slot does:
// the text read out of the cell may still be on its way (a FUNC's answer,
// an operand of the expression that made the call), so it goes at the
// next drain with no FUNC frame open. Answers false for a text the table
// does not know.
static bool trc_cell_let_go(const char* s) {
    if (!trc_find((uintptr_t)s)) return false;
    trc_release_later(s);
    return true;
}

// An array the container counts do not know is freed: the counts its own
// cells entered go with it. A text the array merely points at is left.
static void trc_cells_gone(JdbArray* a) {
    if (!g_trc.live || !a || !a->data || !trc_on()) return;
    for (int64_t i = 0; i < a->length; i++) {
        bool str = a->elem_tags ? a->elem_tags[i] == JD_TAG_STR : (a->flags & 2) != 0;
        if (!str) continue;
        union { double d; int64_t i; } u; u.d = a->data[i];
        RcEntry* e = trc_find((uintptr_t)u.i);
        if (!e || e->owner != (uintptr_t)a) continue;
        e->owner = 0;
        g_trc_outside_gone++;
        trc_release_later((const char*)e->key);
    }
}

// The text of a let-go entry goes, unless a guest call may not free it yet.
static void trc_free_entry(RcEntry* e) {
    char* s = (char*)e->key;
    uint64_t gen = e->gen;
    trc_remove(e);
    g_trc_freed++;
    if (!rc_guest_may_free(gen)) { g_rc.str_later.push_back(s); return; }
    if (rc_poison()) { if (*s) s[0] = '\x7f'; }
    else jdb_str_drop(s);
}

// A text the compiled program made and handed to a holder that no slot
// with a shadow owns. With `count` 0 a holder that counts takes it next
// (the store of a counted slot, an array the counts come to know) and the
// text is entered with no count yet; with 1 the statement that made it
// holds the one count and lets go of it itself (an argument, for the
// length of the call). `is_text` is what the value's tag said.
extern "C" void jdb_text_made(int64_t bits, int32_t is_text, int32_t count) {
    if (!is_text || (uint64_t)bits < 2 || !trc_on() || !rc_on_owner()) return;
    RcEntry* e = trc_enter((char*)(intptr_t)bits);
    e->rc = count ? 1 : 0;
    g_trc_made++;
}

// The start of a loop inside a FUNC or SUB: what the counts have entered so
// far and how long the list of let-go texts is.
extern "C" void jdb_text_rc_mark(int64_t* mark) {
    mark[0] = trc_on() ? (int64_t)g_rc.next_gen : -1;
    mark[1] = mark[0] < 0 ? 0 : (int64_t)g_trc_zero.size();
}

// The end of a pass of that loop while a frame is open. A text entered
// since the loop began that no holder counts any more goes now: a caller
// half way through an expression holds only texts that were there before
// this frame began, and the answer of a RETURN leaves the loop without
// coming here. A text entered earlier waits for a drain with no frame open,
// and moves below the mark so this loop does not look at it again.
extern "C" void jdb_text_rc_drain(int64_t* mark) {
    if (mark[0] < 0 || g_rc.func_depth == 0 || g_trc_zero.empty() || !trc_on() || !rc_on_owner()) return;
    size_t from = (size_t)mark[1];
    if (from >= g_trc_zero.size()) { mark[1] = (int64_t)g_trc_zero.size(); return; }
    size_t keep = from;
    for (size_t i = from; i < g_trc_zero.size(); i++) {
        RcPoolItem it = g_trc_zero[i];
        if (it.gen < (uint64_t)mark[0]) { g_trc_zero[keep++] = it; continue; }
        RcEntry* e = trc_find(it.key);
        if (!e || e->gen != it.gen || e->rc != 0) continue;
        if (!rc_guest_may_free(it.gen)) { g_trc_zero[keep++] = it; continue; }
        trc_free_entry(e);
        g_trc_framed++;
    }
    g_trc_zero.resize(keep);
    mark[1] = (int64_t)keep;
}

static void trc_sweep_zero() {
    for (auto& it : g_trc_zero) {
        RcEntry* e = trc_find(it.key);
        if (!e || e->gen != it.gen || e->rc != 0) continue;
        char* s = (char*)e->key;
        uint64_t gen = e->gen;
        trc_remove(e);
        g_trc_freed++;
        if (!rc_guest_may_free(gen)) { g_rc.str_later.push_back(s); continue; }
        if (rc_poison()) { if (*s) s[0] = '\x7f'; }
        else jdb_str_drop(s);
    }
    g_trc_zero.clear();
    // What a long FUNC let go of waited here until now: the list and the
    // table give the room back once little of it is still in use.
    if (g_trc_zero.capacity() > 4096) std::vector<RcPoolItem>().swap(g_trc_zero);
    if (g_trc.cap > 4096 && g_trc.live * 16 < g_trc.cap) {
        size_t cap = 1024;
        while (cap < g_trc.live * 4) cap *= 2;
        trc_rehash(cap);
    }
}

// A store into a slot the program declares as a text: the slot counts the
// text it now holds and lets go of the one it held.
extern "C" void jdb_text_slot_store(int64_t new_bits, int64_t old_bits) {
    if (!g_trc.live || new_bits == old_bits || !trc_on()) return;
    trc_retain((const char*)(intptr_t)new_bits);
    trc_release_later((const char*)(intptr_t)old_bits);
}

// The same for a slot whose kind travels in a tag beside it: only a value
// whose tag says STR is a text.
extern "C" void jdb_text_slot_store_tagged(int64_t new_bits, int32_t new_tag,
                                           int64_t old_bits, int32_t old_tag) {
    if (!g_trc.live || !trc_on()) return;
    bool new_text = new_tag == JD_TAG_STR, old_text = old_tag == JD_TAG_STR;
    if (new_text && old_text && new_bits == old_bits) return;
    if (new_text) trc_retain((const char*)(intptr_t)new_bits);
    if (old_text) trc_release_later((const char*)(intptr_t)old_bits);
}

extern "C" void jdb_text_slot_leave_tagged(int64_t old_bits, int32_t old_tag) {
    if (!g_trc.live || !trc_on() || old_tag != JD_TAG_STR) return;
    trc_release_later((const char*)(intptr_t)old_bits);
}

// A local text slot at the end of its FUNC or SUB.
extern "C" void jdb_text_slot_leave(int64_t old_bits) {
    if (!g_trc.live || !trc_on()) return;
    trc_release_later((const char*)(intptr_t)old_bits);
}

// jdb_str_own of a counted text: the copy belongs to an owner outside the
// counts, which is where the text crosses over.
static void trc_note_owned_copy(const char* s) {
    if (!g_trc.live || !s || !rc_on_owner()) return;
    if (trc_find((uintptr_t)s)) g_trc_cross_out++;
}

// jdb_str_drop of a text the table still counts: a holder the counts do not
// see freed it. The entry goes so the address can be used again; the number
// shows in JDB_RC_STATS.
static void trc_forget_dropped(const char* s) {
    if (!g_trc.live || !rc_on_owner()) return;
    RcEntry* e = trc_find((uintptr_t)s);
    if (!e) return;
    // JDB_TEXT_RC_ABORT=1 at run time ends the program here, for tests.
    static int stop = -1;
    if (stop < 0) stop = std::getenv("JDB_TEXT_RC_ABORT") ? 1 : 0;
    if (stop == 1) trc_broken("a counted text reached jdb_str_drop", s);
    trc_remove(e);
    g_trc_foreign++;
}
// The arrays the last IIF over an array condition built (jdb_array_iif): its
// answer and the rows it made. A row of an arm that IIF put into the answer
// is not among them, and one that is freed leaves.
static thread_local std::unordered_set<const void*> g_iif_built;
// The answer itself, and the generation the counts gave it when it was
// entered; an array entered later at the same address is not that answer.
static thread_local const void* g_iif_answer = nullptr;
static thread_local uint64_t g_iif_answer_gen = 0;

static void rc_remove(RcEntry* e);
static void rc_free_container(uintptr_t k, uint8_t kind, bool owns_cells, uint64_t gen);
static JdbArray* rc_cell_row(const JdbArray* arr, int64_t idx);
static void rc_free_implicit_row(JdbArray* row);

// One cell of holder lets go of c: the owner's, else one of the holders
// beyond it. FALSE when holder does not count for c.
static bool rc_let_go(RcEntry* c, uintptr_t holder, uint64_t holder_gen) {
    if (g_rc_rule) return true;
    if (c->owner == holder && c->owner_gen == holder_gen) {
        c->owner = 0;
        return true;
    }
    auto it = g_rc.extra.find(c->key);
    if (it == g_rc.extra.end()) return false;
    auto& v = it->second;
    for (size_t i = 0; i < v.size(); i++) {
        if (v[i].key != holder || v[i].gen != holder_gen) continue;
        v[i] = v.back();
        v.pop_back();
        if (v.empty()) g_rc.extra.erase(it);
        return true;
    }
    return false;
}

// A cell of a holder that is going: the container in it loses that holder
// and goes with it unless something else counts it.
static void rc_release_child(uintptr_t holder, uint64_t holder_gen, double bits) {
    union { double d; int64_t i; } u; u.d = bits;
    RcEntry* c = rc_find((uintptr_t)u.i);
    if (!c || !rc_let_go(c, holder, holder_gen)) return;
    rc_trace("cellgo", c->key, c->rc - 1);
    if (--c->rc > 0 || c->pinned) return;
    if (!rc_guest_may_free(c->gen)) {
        g_rc.zombies.push_back({ c->key, c->gen });
        return;
    }
    uintptr_t ck = c->key;
    uint8_t ckind = c->kind;
    bool cowns = c->owns_cells != 0;
    uint64_t cgen = c->gen;
    rc_remove(c);
    rc_free_container(ck, ckind, cowns, cgen);
}

static void rc_free_container(uintptr_t k, uint8_t kind, bool owns_cells, uint64_t gen) {
    rc_trace("free", k, 0);
    if (!g_iif_built.empty()) g_iif_built.erase((const void*)k);
    if ((const void*)k == g_iif_answer) g_iif_answer = nullptr;
    if (kind == JD_TAG_ARR) {
        JdbArray* a = (JdbArray*)k;
        // Its rows outside the counts are nobody else's.
        if (rc_holds_rows(a) && a->data) {
            for (int64_t i = 0; i < a->length; i++) {
                JdbArray* row = rc_cell_row(a, i);
                if (row && (row->flags & JDB_ARR_IMPLICIT_ROW) && row->parent == a)
                    rc_free_implicit_row(row);
            }
        }
        // The containers its cells own go with it unless something else
        // counts them too.
        if ((a->flags & JDB_ARR_OWNS_CHILDREN) && a->data)
            for (int64_t i = 0; i < a->length; i++) rc_release_child(k, gen, a->data[i]);
        if ((owns_cells || g_trc.live) && a->data) {
            for (int64_t i = 0; i < a->length; i++) {
                bool str = a->elem_tags ? a->elem_tags[i] == JD_TAG_STR : (a->flags & 2) != 0;
                if (!str) continue;
                union { double d; int64_t i; } u; u.d = a->data[i];
                char* s = (char*)(intptr_t)u.i;
                if (!s) continue;
                if (trc_release(s) || !owns_cells) continue;
                if (rc_poison()) { if (*s) s[0] = '\x7f'; }
                else jdb_str_drop(s);
            }
        }
        if (rc_poison()) {
            if (a->data) memset(a->data, 0xDD, (size_t)a->capacity * sizeof(double));
            a->length = 0x7DDDDDDD;
            a->data = nullptr;
            return;
        }
        free(a->data);
        free(a->elem_tags);
        free(a);
    } else {
        JdbMap* m = (JdbMap*)k;
        for (int64_t i = 0; i < m->count; i++)
            if (m->tags[i] == JD_TAG_ARR || m->tags[i] == JD_TAG_NATIVE_MAP)
                rc_release_child(k, gen, m->values[i]);
        if (rc_poison()) {
            for (int64_t i = 0; i < m->count; i++) {
                m->values[i] = 0;
                if (m->keys[i]) m->keys[i][0] = '\x7f';
            }
            map_index_drop(m);
            m->count = 0;
            return;
        }
        for (int64_t i = 0; i < m->count; i++) {
            free(m->keys[i]);
            map_drop_cell_str(m->tags[i], m->values[i]);
        }
        map_index_drop(m);
        free(m->keys);
        free(m->values);
        free(m->tags);
        free(m);
    }
}

static void rc_remove(RcEntry* e) {
    if (!g_rc.extra.empty()) g_rc.extra.erase(e->key);
    e->key = 1;
    g_rc.live--;
}

// Forgets a container that is freed by other means.
static void rc_forget(const void* p) {
    if (!g_rc.cap) return;
    if (RcEntry* e = rc_find((uintptr_t)p)) rc_remove(e);
}

// The rows of a matrix the runtime built (arithmetic, ZEROS of a shape, a
// result the bridge marshalled) are its alone: each one that no entry knows
// yet is registered with the matrix as its owner, so it goes when the
// matrix goes. A row that is registered already is somebody else's and is
// left as it is. Only a caller that knows the cells are rows asks for this:
// the pointer bit alone also marks an array of UDT objects.
// A row its matrix still holds outside the counts, entered now: the matrix
// owns it, as if it had been registered with the matrix. A row whose matrix
// the counts do not know (freed by other means) stays as it is.
static RcEntry* rc_materialize(JdbArray* row) {
    if (!(row->flags & JDB_ARR_IMPLICIT_ROW) || !row->parent) return rc_find((uintptr_t)row);
    JdbArray* p = row->parent;
    RcEntry* pe = rc_find((uintptr_t)p);
    if (!pe) return nullptr;
    uint64_t pgen = pe->gen;
    row->flags &= ~JDB_ARR_IMPLICIT_ROW;
    row->parent = nullptr;
    RcEntry* c = rc_insert((uintptr_t)row);
    c->gen = g_rc.next_gen++;
    c->rc = 1;
    c->kind = JD_TAG_ARR;
    c->pinned = 0;
    c->owns_cells = 0;
    c->owner = (uintptr_t)p;
    c->owner_gen = pgen;
    p->flags |= JDB_ARR_OWNS_CHILDREN;
    trc_retain_cells(row);
    return c;
}

// The array cell at idx as a row pointer, or null when the cell holds no
// array. A cell the flags call a pointer may hold a UDT object, whose memory
// is read only where a JdbArray keeps flags and parent.
static JdbArray* rc_cell_row(const JdbArray* arr, int64_t idx) {
    if (!arr || idx < 0 || idx >= arr->length || !arr->data) return nullptr;
    if (!cell_is_arr(arr, idx)) return nullptr;
    union { double d; int64_t i; } u; u.d = arr->data[idx];
    return (uintptr_t)u.i < 2 ? nullptr : (JdbArray*)(intptr_t)u.i;
}

// An implicit row that is about to leave its matrix as a value. Its parent
// must be an array the counts know that holds implicit rows, which the bits
// of a UDT object read as a row would not name.
static void rc_row_out(JdbArray* row) {
    if (!row || !(row->flags & JDB_ARR_IMPLICIT_ROW) || !row->parent) return;
    if (!g_rc.cap || !rc_ready()) return;
    RcEntry* pe = rc_find((uintptr_t)row->parent);
    if (!pe || pe->kind != JD_TAG_ARR || !rc_holds_rows(row->parent)) return;
    rc_materialize(row);
}

static void rc_cell_out(JdbArray* arr, int64_t idx) {
    if (!g_rc.cap) return;
    rc_row_out(rc_cell_row(arr, idx));
}

// The program read a cell through the bridge, and the bridge called it an
// array: the bits are a native array (or a UDT object) it now holds.
extern "C" void jdb_rc_cell_out(int64_t row_bits) {
    if (!g_rc.cap || (uint64_t)row_bits < 2) return;
    rc_row_out((JdbArray*)(intptr_t)row_bits);
}

static void rc_free_implicit_row(JdbArray* row) {
    if (!g_iif_built.empty()) g_iif_built.erase(row);
    trc_cells_gone(row);
    row->flags &= ~JDB_ARR_IMPLICIT_ROW;
    row->parent = nullptr;
    if (rc_poison()) {
        if (row->data) memset(row->data, 0xDD, (size_t)row->capacity * sizeof(double));
        row->length = 0x7DDDDDDD;
        row->data = nullptr;
        return;
    }
    free(row->data);
    free(row->elem_tags);
    free(row);
}

// The cell idx of arr is written over: an implicit row it held is entered
// into the counts as arr's, so letting go of the cell sends it to the pool
// like any counted row, and a value still in flight keeps it until the drain.
static void rc_implicit_overwrite(JdbArray* arr, int64_t idx) {
    if (!rc_holds_rows(arr) || !rc_on_owner()) return;
    JdbArray* row = rc_cell_row(arr, idx);
    if (!row || !(row->flags & JDB_ARR_IMPLICIT_ROW) || row->parent != arr) return;
    if (!rc_materialize(row)) rc_free_implicit_row(row);
}

// One more holder for c, an array: the owner when c has none, else one of
// the holders beyond it.
static void rc_hold(RcEntry* c, uintptr_t holder, uint64_t holder_gen) {
    if (c->pinned || c->key == holder) return;
    c->rc++;
    if (g_rc_rule) {
        ((JdbArray*)holder)->flags |= JDB_ARR_OWNS_CHILDREN;
        rc_trace("hold", c->key, c->rc);
        return;
    }
    if (c->owner) {
        g_rc.extra[c->key].push_back({ holder, holder_gen });
    } else {
        c->owner = holder;
        c->owner_gen = holder_gen;
    }
    ((JdbArray*)holder)->flags |= JDB_ARR_OWNS_CHILDREN;
}

static void rc_register_children(uintptr_t parent_key, uint64_t parent_gen) {
    JdbArray* a = (JdbArray*)parent_key;
    if (!a->data || (!arr_tagged(a) && !arr_all_rows(a))) return;
    bool any = false;
    bool seen_any = false;
    for (int64_t i = 0; i < a->length; i++) {
        // A map the counts know, in a cell of a new array (a builtin's copy
        // of another array's cells), counts this array as a holder too, so
        // the array it came from cannot free it under this one.
        if (cell_kind(a, i) == JD_TAG_NATIVE_MAP) {
            union { double d; int64_t i; } um; um.d = a->data[i];
            if ((uintptr_t)um.i >= 2)
                if (RcEntry* held = rc_find((uintptr_t)um.i)) {
                    rc_hold(held, parent_key, parent_gen);
                    any = true;
                }
            continue;
        }
        if (!cell_is_arr(a, i)) continue;
        union { double d; int64_t i; } u; u.d = a->data[i];
        uintptr_t ck = (uintptr_t)u.i;
        if (ck < 2) continue;
        if (RcEntry* held = rc_find(ck)) {
            rc_hold(held, parent_key, parent_gen);
            continue;
        }
        JdbArray* row = (JdbArray*)ck;
        if (row->flags & JDB_ARR_ROW_SEEN) {
            // One row in two cells: it is counted, as it was before rows
            // stayed outside the counts, so the matrix frees it once.
            rc_materialize(row);
            row->flags &= ~JDB_ARR_ROW_SEEN;
            continue;
        }
        if (row->flags & JDB_ARR_IMPLICIT_ROW) {
            // A row of another matrix stays that matrix's and is held by
            // this one too; one of this matrix is already counted as such.
            if (row->parent != a) {
                rc_row_out(row);
                if (RcEntry* held = rc_find(ck)) rc_hold(held, parent_key, parent_gen);
            }
            if (row->flags & JDB_ARR_IMPLICIT_ROW) {
                row->parent = a;
                row->flags |= JDB_ARR_ROW_SEEN;
                a->parent = a;
                seen_any = true;
            }
            continue;
        }
        if (!g_rc_rule && !(row->flags & (1 | 8))) {
            // A row of numbers belongs to this matrix without an entry; under
            // the rule every row is counted like any other cell.
            row->flags |= JDB_ARR_IMPLICIT_ROW | JDB_ARR_ROW_SEEN;
            row->parent = a;
            a->parent = a;
            seen_any = true;
            continue;
        }
        RcEntry* c = rc_insert(ck);
        c->gen = g_rc.next_gen++;
        c->rc = 1;
        c->kind = JD_TAG_ARR;
        c->pinned = 0;
        c->owns_cells = 0;
        c->owner = parent_key;
        c->owner_gen = parent_gen;
        trc_retain_cells(row);
        any = true;
        rc_register_children(ck, c->gen);
    }
    if (any) a->flags |= JDB_ARR_OWNS_CHILDREN;
    if (seen_any) {
        for (int64_t i = 0; i < a->length; i++)
            if (JdbArray* row = rc_cell_row(a, i))
                if (row->flags & JDB_ARR_ROW_SEEN) row->flags &= ~JDB_ARR_ROW_SEEN;
    }
}

extern "C" void* jdb_rc_new(void* p, int32_t kind) {
    if (!p || !rc_ready()) return p;
    uintptr_t k = (uintptr_t)p;
    // A row its matrix holds outside the counts is no fresh container: it
    // is entered as its matrix's.
    if (kind == JD_TAG_ARR && (((JdbArray*)p)->flags & JDB_ARR_IMPLICIT_ROW)) rc_row_out((JdbArray*)p);
    if (rc_find(k)) return p;
    if (g_trc.live && trc_find(k)) trc_broken("container born over a counted text", p);
    RcEntry* e = rc_insert(k);
    uint64_t gen = g_rc.next_gen++;
    e->gen = gen;
    e->rc = 0;
    e->kind = (uint8_t)kind;
    e->pinned = 0;
    e->owns_cells = 0;
    e->owner = 0;
    e->owner_gen = 0;
    if (p == g_iif_answer && !g_iif_answer_gen) g_iif_answer_gen = gen;
    g_rc.pool.push_back({ k, gen });
    if (kind == JD_TAG_ARR) trc_retain_cells((JdbArray*)p);
    return p;
}

// A fresh array over another array's cells (APPEND's copy, SORT, INSERT):
// it shares the other array's maps and rows and counts as a holder of each,
// so the other array letting go of one, or writing over its cell, does not
// free it under this one. A row the other array holds outside the counts
// is entered as that array's first.
extern "C" void* jdb_rc_new_flat(void* p) {
    if (!p || !rc_ready()) return p;
    bool fresh = !rc_find((uintptr_t)p) && !(((JdbArray*)p)->flags & JDB_ARR_IMPLICIT_ROW);
    jdb_rc_new(p, JD_TAG_ARR);
    if (!fresh) return p;
    RcEntry* e = rc_find((uintptr_t)p);
    JdbArray* a = (JdbArray*)p;
    if (!e || !a->data || (!arr_tagged(a) && !arr_all_rows(a))) return p;
    // Entering a row below can move every entry of the registry, so the
    // array's key and generation are read here and e is not used after.
    const uintptr_t key = e->key;
    const uint64_t gen = e->gen;
    for (int64_t i = 0; i < a->length; i++) {
        if (cell_kind(a, i) == JD_TAG_NATIVE_MAP) {
            union { double d; int64_t i; } u; u.d = a->data[i];
            if ((uintptr_t)u.i < 2) continue;
            if (RcEntry* held = rc_find((uintptr_t)u.i)) rc_hold(held, key, gen);
            continue;
        }
        JdbArray* row = rc_cell_row(a, i);
        if (!row) continue;
        if (udt_is_live(row)) { guess_note(GS_CELL_INSTANCE); continue; }
        if ((row->flags & JDB_ARR_IMPLICIT_ROW) && row->parent != a) rc_row_out(row);
        if (RcEntry* held = rc_find((uintptr_t)row)) rc_hold(held, key, gen);
    }
    return p;
}

// A map the bridge built from a VM value, with the maps nested in it: each
// is counted, and a nested one as held by the map it sits in, so freeing
// the outer map frees them all unless something else counts one of them.
extern "C" void* jdb_rc_new_map_tree(void* p) {
    if (!p || !rc_ready() || rc_find((uintptr_t)p)) return p;
    jdb_rc_new(p, JD_TAG_NATIVE_MAP);
    std::vector<JdbMap*> todo{ (JdbMap*)p };
    while (!todo.empty()) {
        JdbMap* m = todo.back();
        todo.pop_back();
        for (int64_t i = 0; i < m->count; i++) {
            if (m->tags[i] != JD_TAG_NATIVE_MAP) continue;
            union { double d; int64_t i; } u; u.d = m->values[i];
            if ((uintptr_t)u.i < 4096 || rc_find((uintptr_t)u.i)) continue;
            jdb_rc_new((void*)(intptr_t)u.i, JD_TAG_NATIVE_MAP);
            jdb_rc_adopt((int64_t)(intptr_t)m, u.i);
            todo.push_back((JdbMap*)(intptr_t)u.i);
        }
    }
    return p;
}

// A container the bridge built from a whole VM tree (an array or a map
// stored into a variable declared AS ARRAY or AS MAP): it and every array
// and map nested in it are counted, each nested one as held by the
// container it sits in, so freeing the outer one frees them all unless
// something else counts one of them.
extern "C" void* jdb_rc_new_tree(void* p, int32_t kind) {
    if (!p || !rc_ready() || rc_find((uintptr_t)p)) return p;
    jdb_rc_new(p, kind);
    std::vector<std::pair<void*, int32_t>> todo{ { p, kind } };
    auto visit = [&](void* parent, double cell, int32_t child_kind) {
        union { double d; int64_t i; } u; u.d = cell;
        if ((uintptr_t)u.i < 4096 || rc_find((uintptr_t)u.i)) return;
        jdb_rc_new((void*)(intptr_t)u.i, child_kind);
        jdb_rc_adopt((int64_t)(intptr_t)parent, u.i);
        todo.push_back({ (void*)(intptr_t)u.i, child_kind });
    };
    while (!todo.empty()) {
        auto [c, k] = todo.back();
        todo.pop_back();
        if (k == JD_TAG_NATIVE_MAP) {
            JdbMap* m = (JdbMap*)c;
            for (int64_t i = 0; i < m->count; i++)
                if (m->tags[i] == JD_TAG_NATIVE_MAP || m->tags[i] == JD_TAG_ARR)
                    visit(m, m->values[i], m->tags[i]);
            continue;
        }
        JdbArray* a = (JdbArray*)c;
        if (a->data && trc_on()) trc_enter_cells(a);
        if (!a->data || (!arr_tagged(a) && !arr_all_rows(a))) continue;
        for (int64_t i = 0; i < a->length; i++) {
            int ck = cell_kind(a, i);
            if (ck == JD_TAG_NATIVE_MAP || ck == JD_TAG_ARR) visit(a, a->data[i], ck);
        }
    }
    return p;
}

// An argument for a compiled FUNC's parameter AS ARRAY that came through
// a call by reference, by the kind its tag says: a VM array is rebuilt as a
// native tree, a native array is taken as it is, and any other kind holds
// no array, so the FUNC gets an empty one of its own. With counted set the
// array the call made is counted, so what the FUNC does not keep goes.
extern "C" void* jdb_cfn_arg_array(int64_t bits, int32_t tag, int32_t counted) {
    if (tag == JD_TAG_ARR) return (void*)(intptr_t)bits;
    if (tag == JD_TAG_VM_HANDLE && g_jdrt_handle) {
        void* built = jdrt_handle_to_container(g_jdrt_handle, bits, 0);
        return counted ? jdb_rc_new_tree(built, JD_TAG_ARR) : built;
    }
    void* empty = jdb_array_new(0);
    return counted ? jdb_rc_new(empty, JD_TAG_ARR) : empty;
}

// The same for a parameter AS MAP: a VM map is rebuilt as a native map, a
// native map is taken as it is, any other kind gives an empty map.
extern "C" void* jdb_cfn_arg_map(int64_t bits, int32_t tag, int32_t counted) {
    if (tag == JD_TAG_NATIVE_MAP) return (void*)(intptr_t)bits;
    if (tag == JD_TAG_VM_HANDLE && g_jdrt_handle) {
        void* built = jdrt_handle_to_map(g_jdrt_handle, bits);
        return counted ? jdb_rc_new_map_tree(built) : built;
    }
    void* empty = jdb_map_new();
    return counted ? jdb_rc_new(empty, JD_TAG_NATIVE_MAP) : empty;
}

// A fresh array that escapes uncounted (into a builtin that keeps it, a
// cell of a holder that counts nothing): it is never freed, so the maps and
// rows it shares with another array are kept for good as well, instead of
// going when that array lets go of them; so are the counted texts in it.
extern "C" void jdb_rc_pin_cells(void* p) {
    if (!p || !g_rc.cap || !rc_ready()) return;
    JdbArray* a = (JdbArray*)p;
    if (!rc_find((uintptr_t)p)) trc_pin_cells(a);
    if (!a->data || (!arr_tagged(a) && !arr_all_rows(a))) return;
    for (int64_t i = 0; i < a->length; i++) {
        if (cell_kind(a, i) == JD_TAG_NATIVE_MAP) {
            union { double d; int64_t i; } u; u.d = a->data[i];
            if ((uintptr_t)u.i < 2) continue;
            if (RcEntry* held = rc_find((uintptr_t)u.i)) rc_keep(held);
            continue;
        }
        JdbArray* row = rc_cell_row(a, i);
        if (!row) continue;
        if (udt_is_live(row)) { guess_note(GS_CELL_INSTANCE); continue; }
        if ((row->flags & JDB_ARR_IMPLICIT_ROW) && row->parent != a) rc_row_out(row);
        if (RcEntry* held = rc_find((uintptr_t)row)) rc_keep(held);
    }
}

// A fresh matrix: the array and the rows it owns.
extern "C" void* jdb_rc_new_rows(void* p) {
    if (!p || !rc_ready()) return p;
    // An array the counts know already holds its rows already.
    bool fresh = !rc_find((uintptr_t)p) && !(((JdbArray*)p)->flags & JDB_ARR_IMPLICIT_ROW);
    jdb_rc_new(p, JD_TAG_ARR);
    if (!fresh) return p;
    if (RcEntry* e = rc_find((uintptr_t)p)) rc_register_children(e->key, e->gen);
    return p;
}

// A container written into a cell of an array or a map: the cell counts
// for it next to the variables that hold it, and lets go of it when it is
// written over or the holder goes. The first such cell makes its holder
// the owner; every further one, of the same holder or another, is kept with
// the holders beyond it. A cell of a holder the registry does not know, or
// of the container itself, keeps it for good.
extern "C" void jdb_rc_adopt(int64_t parent_bits, int64_t child_bits) {
    if (!g_rc.cap || !rc_ready()) return;
    RcEntry* c = rc_find((uintptr_t)child_bits);
    if (!c) return;
    RcEntry* p = rc_find((uintptr_t)parent_bits);
    if (g_rc_rule) {
        if (p == c) return;
        if (!p) { rc_keep(c); rc_trace("keep", c->key, c->rc); return; }
        c->rc++;
        if (p->kind == JD_TAG_ARR) ((JdbArray*)p->key)->flags |= JDB_ARR_OWNS_CHILDREN;
        rc_trace("adopt", c->key, c->rc);
        return;
    }
    if (!p || p == c || c->pinned) {
        c->pinned = 1;
        return;
    }
    c->rc++;
    if (c->owner) {
        g_rc.extra[c->key].push_back({ p->key, p->gen });
    } else {
        c->owner = p->key;
        c->owner_gen = p->gen;
    }
    if (p->kind == JD_TAG_ARR) ((JdbArray*)p->key)->flags |= JDB_ARR_OWNS_CHILDREN;
}

// jdb_rc_adopt for a child written into cell idx of an array, unless the
// write laid it over a row there instead of storing it.
extern "C" void jdb_rc_adopt_cell(int64_t parent_bits, int64_t idx, int64_t child_bits) {
    // The marker a same-value store left is for this adopt only.
    bool kept = g_kept_arr == (const JdbArray*)(intptr_t)parent_bits && g_kept_idx == idx;
    g_kept_arr = nullptr;
    if (kept) return;
    if (rc_kind_of((uintptr_t)parent_bits) == JD_TAG_ARR) {
        JdbArray* arr = (JdbArray*)(intptr_t)parent_bits;
        if (idx < 0 || idx >= arr->length || !arr->data) return;
        union { double d; int64_t i; } u; u.d = arr->data[idx];
        if (u.i != child_bits) return;
    }
    jdb_rc_adopt(parent_bits, child_bits);
}

// jdb_rc_adopt_cell for a value read out of a cell: the new cell counts it
// only when a container counts it already, as a matrix does for a row it
// handed out. A container some cell holds without counting stays as it is.
extern "C" void jdb_rc_adopt_cell_read(int64_t parent_bits, int64_t idx, int64_t child_bits) {
    if (!g_rc.cap || !rc_ready()) return;
    if (g_rc_rule) {
        jdb_rc_adopt_cell(parent_bits, idx, child_bits);
        return;
    }
    RcEntry* c = rc_find((uintptr_t)child_bits);
    if (!c || c->pinned || (!c->owner && !g_rc.extra.count(c->key))) {
        g_kept_arr = nullptr;
        return;
    }
    jdb_rc_adopt_cell(parent_bits, idx, child_bits);
}

// An array literal written into a cell that kept its row's shape instead
// (write_into_row) was read and is held by nothing: it goes now. One the
// cell stored, uncounted, of numbers, in a matrix that holds its rows
// outside the counts, becomes one of those rows, so writing over the cell
// or freeing the matrix frees it.
extern "C" void jdb_array_drop_unstored(JdbArray* arr, int64_t idx, JdbArray* lit) {
    if (!lit || !rc_on_owner() || rc_kind_of((uintptr_t)arr) != JD_TAG_ARR) return;
    bool stored = false;
    if (arr && idx >= 0 && idx < arr->length && arr->data) {
        union { double d; int64_t i; } u; u.d = arr->data[idx];
        stored = (JdbArray*)(intptr_t)u.i == lit;
    }
    if (stored) {
        if (!g_rc_rule && rc_holds_rows(arr) && !rc_find((uintptr_t)lit) &&
            !(lit->flags & (1 | 8 | JDB_ARR_IMPLICIT_ROW)) && cell_kind(arr, idx) == JD_TAG_ARR) {
            lit->flags |= JDB_ARR_IMPLICIT_ROW;
            lit->parent = arr;
        }
        return;
    }
    if (g_rc.cap && rc_ready() && rc_find((uintptr_t)lit)) return;
    if (!arr_all_num(lit)) return;
    free(lit->data);
    free(lit->elem_tags);
    free(lit);
}

static void rc_drop_cell_text(JdbArray* arr, int64_t idx) {
    bool text =(arr->flags & 8) && arr->elem_tags ? arr->elem_tags[idx] == JD_TAG_STR
                                                   : (arr->flags & 2) != 0;
    if (!text) return;
    union { double d; int64_t i; } u; u.d = arr->data[idx];
    rc_drop_popped_text(arr, (const char*)(intptr_t)u.i);
}

static void rc_drop_popped_text(const void* arr, const char* s) {
    if (!s || !rc_ready() || !rc_on_owner()) return;
    RcEntry* e = g_rc.cap ? rc_find((uintptr_t)arr) : nullptr;
    // An array the counts know holds a count of every counted text in its
    // cells. A cell of any other holds the one its own write entered, which
    // the entry says by naming the array; a text it merely points at may be
    // shared with a holder that counts it and stays.
    if (g_trc.live) {
        if (RcEntry* t = trc_find((uintptr_t)s)) {
            if (e && e->kind == JD_TAG_ARR) {
                trc_release_later(s);
            } else if (t->owner == (uintptr_t)arr) {
                t->owner = 0;
                g_trc_outside_gone++;
                trc_release_later(s);
            }
            return;
        }
    }
    if (!e || e->kind != JD_TAG_ARR || !e->owns_cells) return;
    if (!rc_guest_may_free(e->gen)) {
        g_rc.str_later.push_back((char*)s);
        return;
    }
    if (rc_poison()) { if (*s) ((char*)s)[0] = '\x7f'; }
    else jdb_str_drop((char*)s);
}

static void rc_disown_cell(const void* holder, double old) {
    if (!g_rc.cap || !rc_ready()) return;
    union { double d; int64_t i; } u; u.d = old;
    RcEntry* c = rc_find((uintptr_t)u.i);
    if (!c) return;
    RcEntry* p = rc_find((uintptr_t)holder);
    if (!p || !rc_let_go(c, p->key, p->gen)) return;
    if (--c->rc == 0 && !c->pinned) g_rc.pool.push_back({ c->key, c->gen });
}

// The strings in an array the bridge built are copies made for it alone; a
// variable whose cells are only ever read hands them to the array.
// OUTER's table and the rows it made for it own their texts. Only the
// table's own cells are rows it made; what a row holds in turn may be an
// array the function handed back, whose texts are someone else's.
static void rc_own_rows(RcEntry* e) {
    e->owns_cells = 1;
    JdbArray* a = (JdbArray*)e->key;
    if (!a->data) return;
    for (int64_t i = 0; i < a->length; i++) {
        JdbArray* row = rc_cell_row(a, i);
        if (!row) continue;
        if (RcEntry* c = rc_find((uintptr_t)row))
            if (c->kind == JD_TAG_ARR && c->owner == e->key && c->owner_gen == e->gen) c->owns_cells = 1;
    }
}

extern "C" void jdb_rc_own_row_cells(int64_t bits) {
    if (!g_rc.cap || !rc_ready()) return;
    if (RcEntry* e = rc_find((uintptr_t)bits)) if (e->kind == JD_TAG_ARR) rc_own_rows(e);
}

extern "C" void jdb_rc_own_cells(int64_t bits) {
    if (!g_rc.cap || !rc_ready()) return;
    if (RcEntry* e = rc_find((uintptr_t)bits)) if (e->kind == JD_TAG_ARR) e->owns_cells = 1;
}

// A container the bridge built from a VM tree (jdb_rc_new_tree) going into
// a variable whose cells are only ever read: every text in it is a copy the
// bridge made for it alone, so it and each array or map it alone holds own
// their texts.
extern "C" void jdb_rc_own_tree_cells(int64_t bits) {
    if (!g_rc.cap || !rc_ready()) return;
    RcEntry* root = rc_find((uintptr_t)bits);
    if (!root || root->rc > 1 || root->pinned) return;
    std::vector<RcEntry*> todo{ root };
    while (!todo.empty()) {
        RcEntry* e = todo.back();
        todo.pop_back();
        if (e->kind == JD_TAG_ARR) e->owns_cells = 1;
        auto visit = [&](double cell) {
            union { double d; int64_t i; } u; u.d = cell;
            if ((uintptr_t)u.i < 4096) return;
            RcEntry* c = rc_find((uintptr_t)u.i);
            if (c && c->owner == e->key && c->owner_gen == e->gen && c->rc == 1 && !c->pinned)
                todo.push_back(c);
        };
        if (e->kind == JD_TAG_NATIVE_MAP) {
            JdbMap* m = (JdbMap*)e->key;
            for (int64_t i = 0; i < m->count; i++)
                if (m->tags[i] == JD_TAG_NATIVE_MAP || m->tags[i] == JD_TAG_ARR) visit(m->values[i]);
            continue;
        }
        JdbArray* a = (JdbArray*)e->key;
        if (!a->data || (!arr_tagged(a) && !arr_all_rows(a))) continue;
        for (int64_t i = 0; i < a->length; i++) {
            int ck = cell_kind(a, i);
            if (ck == JD_TAG_NATIVE_MAP || ck == JD_TAG_ARR) visit(a->data[i]);
        }
    }
}

static void rc_own_built(RcEntry* e) {
    e->owns_cells = 1;
    JdbArray* a = (JdbArray*)e->key;
    if (!a->data) return;
    for (int64_t i = 0; i < a->length; i++) {
        JdbArray* row = rc_cell_row(a, i);
        if (!row || !g_iif_built.count(row)) continue;
        if (RcEntry* c = rc_find((uintptr_t)row))
            if (c->kind == JD_TAG_ARR && c->owner == e->key && c->owner_gen == e->gen) rc_own_built(c);
    }
}

// The answer of IIF going into a variable that alone reaches it, or to a
// reader that only reads it: it and the rows IIF made for it own the texts
// IIF copied into them. An answer something holds already is left as it is.
extern "C" void jdb_rc_own_iif_cells(int64_t bits) {
    if (g_rc.cap && rc_ready() && g_iif_answer && (const void*)(intptr_t)bits == g_iif_answer)
        if (RcEntry* e = rc_find((uintptr_t)bits))
            if (e->kind == JD_TAG_ARR && e->gen == g_iif_answer_gen && e->rc == 0 &&
                !e->owner && !e->pinned) rc_own_built(e);
    g_iif_built.clear();
    g_iif_answer = nullptr;
}

// An array whose texts are another array's (TAKE, FILTER, SORT answer
// cells of their argument) going into a variable whose array owns its
// texts: each text cell gets the array's own copy, so it owns them all.
extern "C" void jdb_rc_take_cells(int64_t bits) {
    if (!g_rc.cap || !rc_ready()) return;
    RcEntry* e = rc_find((uintptr_t)bits);
    if (!e || e->kind != JD_TAG_ARR || e->owns_cells) return;
    JdbArray* a = (JdbArray*)(intptr_t)bits;
    if (a->data) {
        for (int64_t i = 0; i < a->length; i++) {
            bool str = a->elem_tags ? a->elem_tags[i] == JD_TAG_STR : (a->flags & 2) != 0;
            if (!str) continue;
            union { double d; int64_t i; } u; u.d = a->data[i];
            const char* s = (const char*)(intptr_t)u.i;
            if (!s) continue;
            u.i = (int64_t)(intptr_t)jdb_str_own(s);
            a->data[i] = u.d;
            trc_cell_let_go(s);
        }
    }
    e->owns_cells = 1;
}

// As jdb_rc_take_cells, for an answer one of whose cells holds `handed`, a
// text made for the call that built it: once every text cell is the array's
// own copy, the text goes. An array that takes no copies keeps it.
extern "C" void jdb_rc_take_cells_handed(int64_t bits, char* handed) {
    if (!handed) { jdb_rc_take_cells(bits); return; }
    if (!g_rc.cap || !rc_ready()) return;
    RcEntry* e = rc_find((uintptr_t)bits);
    if (!e || e->kind != JD_TAG_ARR || e->owns_cells) return;
    jdb_rc_take_cells(bits);
    jdb_str_drop(handed);
}

// A RETURN says how the receiver of its array may take the texts in it:
// 1 they were made for it, 2 they are another array's and are copied, 3 as 1
// with the rows of a table, 4 as 1 for a whole tree. 0 takes none.
extern "C" void jdb_rc_lend_texts(int64_t bits, int32_t how) {
    if (!g_rc.cap || !rc_ready()) return;
    if (RcEntry* e = rc_find((uintptr_t)bits)) e->lend = (uint8_t)how;
}

// The call site of a FUNC whose receiver only reads the cells takes them,
// once, while nothing holds the answer yet.
extern "C" void jdb_rc_claim_texts(int64_t bits) {
    if (!g_rc.cap || !rc_ready()) return;
    RcEntry* e = rc_find((uintptr_t)bits);
    if (!e || e->kind != JD_TAG_ARR || !e->lend) return;
    int how = e->lend;
    e->lend = 0;
    if (e->rc != 0 || e->owner || e->pinned || g_rc.extra.count(e->key)) return;
    if (how == 1) jdb_rc_own_cells(bits);
    else if (how == 2) jdb_rc_take_cells(bits);
    else if (how == 3) jdb_rc_own_row_cells(bits);
    else jdb_rc_own_tree_cells(bits);
}

extern "C" void jdb_rc_pin(int64_t bits) {
    if (!g_rc.cap || !rc_ready()) return;
    if (RcEntry* e = rc_find((uintptr_t)bits)) rc_keep(e);
}

extern "C" void jdb_rc_retain(int64_t bits) {
    if (!g_rc.cap || !rc_ready()) return;
    if (RcEntry* e = rc_find((uintptr_t)bits)) { e->rc++; rc_trace("retain", e->key, e->rc); }
}

extern "C" void jdb_rc_release(int64_t bits, int32_t global) {
    if (!g_rc.cap || !rc_ready()) return;
    RcEntry* e = rc_find((uintptr_t)bits);
    if (!e || e->rc <= 0) return;
    rc_trace("release", e->key, e->rc - 1);
    if (--e->rc == 0 && !e->pinned)
        (global ? g_rc.zombies : g_rc.pool).push_back({ e->key, e->gen });
}

// The store of a slot: the new value counts before the old one stops
// counting, so `a = a` keeps what a holds.
extern "C" void jdb_rc_assign(int64_t old_bits, int64_t new_bits, int32_t global) {
    if (old_bits == new_bits) return;
    jdb_rc_retain(new_bits);
    jdb_rc_release(old_bits, global);
}

extern "C" int64_t jdb_rc_mark(void) {
    return (int64_t)g_rc.pool.size();
}

static void rc_sweep(std::vector<RcPoolItem>& list, size_t from) {
    std::vector<RcPoolItem> older;
    for (size_t i = from; i < list.size(); i++) {
        RcEntry* e = rc_find(list[i].key);
        if (!e || e->gen != list[i].gen || e->rc != 0 || e->pinned) continue;
        if (!rc_guest_may_free(e->gen)) {
            older.push_back(list[i]);
            continue;
        }
        uint8_t kind = e->kind;
        bool owns = e->owns_cells != 0;
        rc_remove(e);
        rc_free_container(list[i].key, kind, owns, list[i].gen);
    }
    list.resize(from);
    for (auto& it : older) g_rc.zombies.push_back(it);
}

// Zombies whose container is gone already, freed by a pool sweep after a
// slot let go of it, leave the list so it stays as short as what is live.
static void rc_compact_zombies() {
    auto& z = g_rc.zombies;
    size_t keep = 0;
    for (size_t i = 0; i < z.size(); i++) {
        RcEntry* e = rc_find(z[i].key);
        if (e && e->gen == z[i].gen) z[keep++] = z[i];
    }
    z.resize(keep);
}

extern "C" void jdb_udt_free(struct JdbObject* obj);

static void rc_drop_later_strings() {
    for (char* s : g_rc.str_later) {
        if (rc_poison()) { if (*s) s[0] = (char)0x7f; }
        else jdb_str_drop(s);
    }
    g_rc.str_later.clear();
    for (void* o : g_rc.udt_later) jdb_udt_free((struct JdbObject*)o);
    g_rc.udt_later.clear();
}

// Frames on the stack: one for every FUNC, and one for a SUB that was not
// called by a call statement or as the handler of a parked statement. While
// none is open no caller holds a container half way through an expression,
// and what a global or a parameter let go of may be freed.
extern "C" void jdb_rc_func_enter(void) { if (rc_on_owner()) g_rc.func_depth++; }
extern "C" void jdb_rc_func_leave(void) { if (rc_on_owner() && g_rc.func_depth > 0) g_rc.func_depth--; }

// The end of a loop pass: frees what the pass made or let go of and nobody
// counts. The containers global slots and parameters let go of go too once
// no FUNC frame is open; under one they wait, and only their dead entries
// are dropped.
extern "C" void jdb_rc_drain(int64_t mark, int32_t main_level) {
    if (!rc_on_owner()) return;
    // An IIF answer is owned within the statement that made it or not at all.
    g_iif_answer = nullptr;
    g_iif_built.clear();
    // A raise that left a FUNC skipped its leave; the main program is depth 0.
    if (main_level) g_rc.func_depth = 0;
    if (g_rc.func_depth == 0 && (!g_rc.str_later.empty() || !g_rc.udt_later.empty()))
        rc_drop_later_strings();
    if (g_rc.func_depth == 0 && !g_trc_zero.empty()) trc_sweep_zero();
    size_t from = mark < 0 ? 0 : (size_t)mark;
    if (from >= g_rc.pool.size() && g_rc.zombies.empty()) return;
    if (!g_rc.cap || !rc_ready()) return;
    if (from < g_rc.pool.size()) rc_sweep(g_rc.pool, from);
    if (g_rc.zombies.empty()) return;
    if (g_rc.func_depth == 0) rc_sweep(g_rc.zombies, 0);
    else rc_compact_zombies();
}

// Whether the array is held by exactly one counted holder and by nothing
// the counts do not see, so `x = APPEND(x, v)` may grow it where it is:
// nobody else can tell the difference. Every store into a slot counts and
// every read that may escape pins, which is what freeing at a count of zero
// relies on as well.
extern "C" int32_t jdb_rc_sole_array(int64_t bits) {
    if (!g_rc.cap || !rc_ready() || bits == 0) return 0;
    RcEntry* e = rc_find((uintptr_t)bits);
    if (!e || e->kind != JD_TAG_ARR || e->rc != 1 || e->pinned) return 0;
    if (!rc_guest_may_free(e->gen)) return 0;
    if (g_rc.extra.count((uintptr_t)bits)) return 0;
    const JdbArray* a = (const JdbArray*)(intptr_t)bits;
    if (a->flags & JDB_ARR_IMPLICIT_ROW) return 0;
    if (rc_holds_rows(a)) return 0;
    if ((const void*)a == g_iif_answer || g_iif_built.count((const void*)a)) return 0;
    return 1;
}

// A compiled program whose handlers run on another thread while it waits
// (HTTP.SERVER, NODE.SERVE) and that has no ASYNC FUNC says so at its start.
extern "C" void jdb_rc_allow_guests(void) {
    rc_ready();
    g_rc_guests = true;
}

// A compiled handler called on a thread other than the main one. It counts
// like a FUNC frame: what globals let go of waits for the main program,
// and when the call is over, what it made and nobody holds is freed.
// Answers the mark for jdb_rc_guest_leave, or -1 when the call is not a
// guest (the main thread itself, or a program that did not allow it).
extern "C" int64_t jdb_rc_guest_enter(void) {
    if (!g_rc_guests || g_rc_guest || !g_rc.init || g_rc.off || g_rc.owner == rc_this_thread())
        return -1;
    g_rc_guest = true;
    g_rc_guest_depth = g_rc.func_depth;
    g_rc_guest_gen = g_rc.next_gen;
    g_rc.func_depth++;
    return (int64_t)g_rc.pool.size();
}

// A raise inside the handler skips the leaves of the FUNCs it was in, so
// the depth goes back to what it was, not one less than it is. When the
// program waits at a statement of its own, nothing of it is half done, and
// what the call let go of goes as at a drain of the main program.
extern "C" void jdb_rc_guest_leave(int64_t mark) {
    if (mark < 0 || !g_rc_guest) return;
    g_iif_answer = nullptr;
    g_iif_built.clear();
    if (g_rc.cap && (size_t)mark < g_rc.pool.size()) rc_sweep(g_rc.pool, (size_t)mark);
    g_rc.func_depth = g_rc_guest_depth;
    if (g_rc_parked && g_rc.func_depth == 0) {
        if (!g_rc.str_later.empty() || !g_rc.udt_later.empty()) rc_drop_later_strings();
        if (g_rc.cap && !g_rc.zombies.empty()) rc_sweep(g_rc.zombies, 0);
    }
    g_rc_guest = false;
}

// The program parks in HTTP.SERVER.WAIT and comes back from it; between the
// two, at the main program's level, it holds nothing a guest could free.
extern "C" void jdb_rc_park(int32_t on) {
    if (!rc_on_owner()) return;
    g_rc_parked = on != 0 && g_rc.func_depth == 0;
}

// Whether this is the thread the counts belong to, a guest call left out.
static inline bool rc_on_main() {
    return g_rc.init && g_rc.owner == rc_this_thread() && !g_rc_guest;
}

// A call statement that hands control to the runtime says so around the
// call, after its arguments are computed: with no frame open the program
// holds nothing half way through an expression while the runtime calls its
// handlers. Inside a frame the statement does not park.
extern "C" void jdb_rc_stmt_park(int32_t on) {
    rc_ready();
    if (!rc_on_main()) return;
    g_rc_stmt_parked = on != 0 && g_rc.func_depth == 0;
}

// The entry of a function the runtime calls for the program (an event
// handler, a function called by name). It takes the park mark, so nothing
// the handler does runs as parked, and answers what jdb_rc_handler_leave
// needs: bit 0 when the program was parked, bit 1 when it was parked with
// no frame open, which is when a SUB handler runs without a frame of its own.
extern "C" int32_t jdb_rc_handler_enter(void) {
    if (!rc_on_main() || !g_rc_stmt_parked) return 0;
    g_rc_stmt_parked = false;
    return g_rc.func_depth == 0 ? 3 : 1;
}

// The handler is back and the program is parked as before. A handler that
// ran with no frame open leaves none: a raise inside it skipped the leaves
// of the frames it was in.
extern "C" void jdb_rc_handler_leave(int32_t was) {
    if (was == 0 || !rc_on_main()) return;
    if (was & 2) g_rc.func_depth = 0;
    g_rc_stmt_parked = true;
}

// A string a global slot let go of inside a FUNC or SUB: a caller may be
// half way through an expression over it, so it waits for a drain with no
// FUNC frame open.
extern "C" void jdb_str_drop_later(char* s) {
    if (!s || !rc_on_owner()) return;
    g_rc.str_later.push_back(s);
}

// A field read out of the instance may still be on its way to the caller,
// so the instance goes at the next drain outside every FUNC.
extern "C" void jdb_udt_free_later(void* obj) {
    if (obj && rc_on_owner()) g_rc.udt_later.push_back(obj);
}

// Number of keys in a map.
int64_t jdb_map_count(JdbMap* m) {
    return m ? m->count : 0;
}

// The keys of a map as a new array of texts, in the order they were set.
JdbArray* jdb_map_keys(JdbMap* m) {
    auto* arr = jdb_array_new(m ? m->count : 0);
    // A failed allocation answers an empty array and has set the error.
    for (int64_t i = 0; i < arr->length; i++) {
        intptr_t ptr = (intptr_t)_strdup(m->keys[i] ? m->keys[i] : "");
        if (!ptr) jdb_fatal_oom();
        memcpy(&arr->data[i], &ptr, sizeof(double));
    }
    arr->flags |= 3;
    return arr;
}

// Used by the codegen for nested-map / array-typed fields. The caller is
// responsible for knowing the real type - the map itself doesn't expose
// per-field tags through this entry point.
// The pointer behind a key that holds a container. A key that is not
// there answers null and nothing else; a key that holds a scalar is the
// interpreter's error, since there is nothing to read into.
// The cell under a key as it is stored; -1 when the map has no such key.
static int64_t map_find_key(const JdbMap* m, const char* key, int32_t* tag, int64_t* bits) {
    int64_t at = map_find((JdbMap*)m, key);
    if (at < 0) return -1;
    *tag = m->tags[at];
    memcpy(bits, &m->values[at], sizeof *bits);
    return at;
}

void* jdb_map_get_obj(JdbMap* m, const char* key) {
    int64_t idx = map_find(m, key);
    if (idx < 0) return nullptr;
    union { double d; int64_t i; } u; u.d = m->values[idx];
    int32_t t = m->tags[idx];
    if (t == JD_TAG_ARR || t == JD_TAG_NATIVE_MAP) return (void*)(intptr_t)u.i;
    char msg[128];
    if (t == JD_TAG_STR) {
        const char* s = (const char*)(intptr_t)u.i;
        snprintf(msg, sizeof msg, "Cannot index into %s", s ? s : "");
    } else if (t == JD_TAG_BOOL) {
        snprintf(msg, sizeof msg, "Cannot index into %s", u.d != 0.0 ? "TRUE" : "FALSE");
    } else {
        char num[512];
        jdb_format_double(num, sizeof num, map_cell_num(u.d, t));
        snprintf(msg, sizeof msg, "Cannot index into %s", num);
    }
    jdb_err_set(msg, 99);
    return nullptr;
}

// A message for the statement that finds nothing pending yet; an error
// already raised further in keeps its own words.
void jdb_err_set_if_clear(const char* msg, int64_t code) {
    if (g_err_code) return;
    jdb_err_set(msg, code);
}

// The same read for a step of an assignment chain. A missing entry is not a
// NONE to carry on with here: there is nothing to write into, which is what
// the interpreter says too.
void* jdb_map_get_obj_for_write(JdbMap* m, const char* key) {
    if (m && map_find(m, key) < 0) {
        jdb_err_set("Multi-index assignment: leaf is not array or object", 99);
        return nullptr;
    }
    return jdb_map_get_obj(m, key);
}

// 1 when a write through key of m goes by the value's own tag to the tagged
// chain: the value is a native map, which takes a number as its key text, or
// a VM value. Else 0.
int32_t jdb_map_value_takes_chain(JdbMap* m, const char* key) {
    int32_t t = JD_TAG_NONE;
    int64_t bits = 0;
    if (!m || !key || map_find_key(m, key, &t, &bits) < 0) return 0;
    return t == JD_TAG_NATIVE_MAP || t == JD_TAG_VM_HANDLE ? 1 : 0;
}

// The tag of the cell a step of an assignment chain lands on: the cell under
// a text key of a native map, or at a position of a native array, with the
// container's kind as the step before read it. NONE when the container is
// neither, the key does not fit it, or there is no such cell.
int32_t jdb_chain_cell_tag(void* c, int32_t kind, int64_t key, int32_t key_is_text) {
    if (!c) return JD_TAG_NONE;
    if (kind == JD_TAG_NATIVE_MAP && key_is_text) {
        int32_t t = JD_TAG_NONE;
        int64_t bits = 0;
        const char* k = (const char*)(intptr_t)key;
        if (!k || map_find_key((JdbMap*)c, k, &t, &bits) < 0) return JD_TAG_NONE;
        return t;
    }
    if (kind == JD_TAG_ARR && !key_is_text) {
        JdbArray* arr = (JdbArray*)c;
        if (key < 0 || key >= arr->length) return JD_TAG_NONE;
        return cell_kind(arr, key);
    }
    return JD_TAG_NONE;
}

// Forward decl - the unified dispatcher that picks between this and
// jdrt_obj_get_tagged based on val_tag.
int32_t jdb_tagged_get(int64_t val_bits, int32_t val_tag, const char* key, int64_t* out_val);

// Tag-aware counterpart of jdb_map_get_* - returns (tag, bits) so the
// caller can handle numbers, strings, and pointer-punned sub-maps/arrays
// without knowing the field's type in advance.
int32_t jdb_map_get_tagged(JdbMap* m, const char* key, int64_t* out_val) {
    *out_val = 0;
    int64_t idx = map_find(m, key);
    // A key that is not there is absent, and absent is not the integer
    // zero. Reporting I64 here is what made TYPEOF answer INT64 on a
    // missing key while the interpreter answered NONE.
    if (idx < 0) return JD_TAG_NONE;
    union { double d; int64_t i; } u;
    u.d = m->values[idx];
    int32_t t = m->tags[idx];
    if (t == JD_TAG_STR) {
        const char* s = (const char*)(intptr_t)u.i;
        *out_val = (int64_t)(intptr_t)jdb_str_dup_binary(s);
        return JD_TAG_STR;
    }
    // Convention: out_val carries the natural i64 representation for the
    // tag. STR/ARR/MAP/VMH = ptr-or-handle bits. F64 = f64-bit-pun. I64/
    // BOOL = real int. Codegen expects val to be a real int when tag=I64.
    if (t == JD_TAG_I64) {
        *out_val = u.i;
        return t;
    }
    if (t == JD_TAG_BOOL) {
        *out_val = (int64_t)u.d;  // stored as f64; convert back to int
        return t;
    }
    // A stored absent value is absent when it is read back, the way a
    // missing key is.
    if (t == JD_TAG_NONE) return JD_TAG_NONE;
    *out_val = u.i;
    // A date is epoch seconds like any f64, but it has to keep saying so or
    // the read renders the number.
    return (t == JD_TAG_ARR || t == JD_TAG_NATIVE_MAP || t == JD_TAG_VM_HANDLE ||
            t == JD_TAG_DATE || t == JD_TAG_OBJ) ? t : JD_TAG_F64;
}

// String - String → remove all occurrences: "abcabc" - "bc" → "aa"
char* jdb_str_sub(const char* a, const char* b) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::remove_all(text_in(a), text_in(b)));
    }, [] { return _strdup(""); });
}

// BASIC string slicing via `/`. `from_left` picks the side:
//   n / "str"  → first n chars  (from_left = 1)
//   "str" / n  → last  n chars  (from_left = 0)
// Byte-based, mirroring the interpreter's substr semantics exactly.
// jdb_str_slice is defined below, next to jdb_str_blen, so it can be
// binary-safe (honour embedded NULs and register the result length).

// ── Generic native vectorization ──────────────────────────────
//
// Native array_apply: apply a scalar fn to each element of an array.
// Used for SIN(arr), ABS(arr), UCASE$(arr), LEFT$(arr, n), etc. instead
// of dispatching via VM bridge. The fn pointer type is encoded by suffix:
//   _ff:  double(double)                 - SIN, COS, ABS, SQR, etc.
//   _ii:  int64(int64)                   - (rare, but e.g. BITNOT)
//   _ss:  char*(const char*)             - UCASE$, LCASE$, TRIM$, REVERSE$
//   _sfi: char*(const char*, int64)      - LEFT$, RIGHT$
//   _sfii: char*(const char*, int64, int64) - MID$
//   _ifs: int64(const char*)             - LEN$, ASC
//   _ffi: double(double, int64)          - ROUND(x, decimals)

typedef double (*fn_ff)(double);
typedef int64_t (*fn_ii)(int64_t);
typedef char* (*fn_ss)(const char*);
typedef char* (*fn_sfi)(const char*, int64_t);
typedef char* (*fn_sfii)(const char*, int64_t, int64_t);
typedef int64_t (*fn_ifs)(const char*);

// Numeric → numeric element-wise, rows recursed. The function is a pure math
// builtin, so a big array of numbers is mapped band by band on every core.
JdbArray* jdb_array_apply_ff(JdbArray* arr, void* fnp) {
    if (!arr) return jdb_array_new(0);
    fn_ff fn = (fn_ff)fnp;
    if (JdbArray* fast = ew_apply(arr, fn)) return fast;
    auto* r = jdb_array_new(arr->length);
    if (!arr_all_num(arr)) {
        for (int64_t i = 0; i < arr->length; i++) {
            int k = cell_kind(arr, i);
            if (k == JD_TAG_ARR)
                put_kind(r, i, encode_inner(jdb_array_apply_ff(decode_inner(arr->data[i]), fnp)), JD_TAG_ARR);
            else
                put_kind(r, i, kind_is_num(k) ? fn(cell_num(arr, i)) : 0.0, JD_TAG_F64);
        }
        return settle_kinds(r);
    } else {
        for (int64_t i = 0; i < arr->length; i++)
            r->data[i] = fn(arr->data[i]);
    }
    return r;
}

// A function over the string cells of an array, into the rows of a nested
// one: the leaf gets the string and answers the new cell, a cell that is no
// string stays as it is. str_result marks the answers as strings. An array
// that carries per-cell tags answers one that does too.
static JdbArray* apply_string_cells(JdbArray* arr, bool str_result,
                                    const std::function<double(const char*)>& leaf) {
    if (!arr) return jdb_array_new(0);
    auto* r = jdb_array_new(arr->length);
    bool tagged = (arr->flags & 8) && arr->elem_tags;
    if (tagged) {
        r->elem_tags = (int8_t*)malloc((size_t)(arr->length > 0 ? arr->length : 1));
        r->flags |= 8;
        bool all_str = arr->length > 0;
        for (int64_t i = 0; i < arr->length; i++) {
            int8_t t = arr->elem_tags[i];
            union { double d; int64_t i; } u; u.d = arr->data[i];
            if (t == JD_TAG_STR) {
                r->data[i] = leaf(u.i ? (const char*)(intptr_t)u.i : "");
                t = str_result ? (int8_t)JD_TAG_STR : (int8_t)JD_TAG_F64;
            } else if (t == JD_TAG_ARR) {
                r->data[i] = encode_inner(apply_string_cells(decode_inner(arr->data[i]), str_result, leaf));
            } else {
                r->data[i] = arr->data[i];
            }
            r->elem_tags[i] = t;
            if (t != JD_TAG_STR) all_str = false;
        }
        if (all_str) r->flags |= 3;
        else if (str_result) r->flags |= 1;
        return r;
    }
    if ((arr->flags & 1) && !(arr->flags & 2)) {
        r->flags |= 1;
        for (int64_t i = 0; i < arr->length; i++)
            r->data[i] = cell_is_arr(arr, i)
                ? encode_inner(apply_string_cells(decode_inner(arr->data[i]), str_result, leaf))
                : arr->data[i];
        return r;
    }
    if (!(arr->flags & 2)) {
        memcpy(r->data, arr->data, (size_t)arr->length * sizeof(double));
        r->flags = arr->flags;
        return r;
    }
    for (int64_t i = 0; i < arr->length; i++) {
        union { double d; int64_t i; } u; u.d = arr->data[i];
        r->data[i] = leaf(u.i ? (const char*)(intptr_t)u.i : "");
    }
    if (str_result) r->flags |= 3;
    return r;
}

static inline double encode_str_cell(char* s) {
    union { int64_t i; double d; } u; u.i = (int64_t)(intptr_t)s;
    return u.d;
}

// String → string element-wise (UCASE$, TRIM$, REVERSE$).
JdbArray* jdb_array_apply_ss(JdbArray* arr, void* fnp) {
    return jdb_guard([&]() -> JdbArray* {
        fn_ss fn = (fn_ss)fnp;
        return apply_string_cells(arr, true, [fn](const char* s) { return encode_str_cell(fn(s)); });
    }, [] { return jdb_array_new(0); });
}

// String → int element-wise (LEN$, ASC).
JdbArray* jdb_array_apply_ifs(JdbArray* arr, void* fnp) {
    return jdb_guard([&]() -> JdbArray* {
        fn_ifs fn = (fn_ifs)fnp;
        return apply_string_cells(arr, false, [fn](const char* s) { return (double)fn(s); });
    }, [] { return jdb_array_new(0); });
}

// String + int → string element-wise (LEFT$, RIGHT$ with scalar count).
JdbArray* jdb_array_apply_sfi(JdbArray* arr, int64_t n, void* fnp) {
    return jdb_guard([&]() -> JdbArray* {
        fn_sfi fn = (fn_sfi)fnp;
        return apply_string_cells(arr, true, [fn, n](const char* s) { return encode_str_cell(fn(s, n)); });
    }, [] { return jdb_array_new(0); });
}

// String + int + int → string element-wise (MID$).
JdbArray* jdb_array_apply_sfii(JdbArray* arr, int64_t a, int64_t b, void* fnp) {
    fn_sfii fn = (fn_sfii)fnp;
    return apply_string_cells(arr, true, [fn, a, b](const char* s) { return encode_str_cell(fn(s, a, b)); });
}

char* jdb_replace(const char* src, const char* find, const char* rep);

// REPLACE$ over every string cell of an array.
JdbArray* jdb_array_replace(JdbArray* arr, const char* find, const char* repl) {
    return jdb_guard([&]() -> JdbArray* {
        return apply_string_cells(arr, true, [&](const char* s) { return encode_str_cell(jdb_replace(s, find, repl)); });
    }, [] { return jdb_array_new(0); });
}

// double + int → double (ROUND(arr, 2))
JdbArray* jdb_array_apply_ffi(JdbArray* arr, int64_t n, void* fnp) {
    if (!arr) return jdb_array_new(0);
    double (*fn)(double, int64_t) = (double(*)(double, int64_t))fnp;
    auto* r = jdb_array_new(arr->length);
    if (!arr_all_num(arr)) {
        for (int64_t i = 0; i < arr->length; i++) {
            int k = cell_kind(arr, i);
            if (k == JD_TAG_ARR)
                put_kind(r, i, encode_inner(jdb_array_apply_ffi(decode_inner(arr->data[i]), n, fnp)), JD_TAG_ARR);
            else
                put_kind(r, i, kind_is_num(k) ? fn(cell_num(arr, i), n) : 0.0, JD_TAG_F64);
        }
        return settle_kinds(r);
    } else {
        for (int64_t i = 0; i < arr->length; i++)
            r->data[i] = fn(arr->data[i], n);
    }
    return r;
}

// Returns 1 if array flags indicate nested/ptr elements, else 0
int32_t jdb_array_is_nested(JdbArray* arr) {
    return (arr && (arr->flags & 1)) ? 1 : 0;
}

// Print an element of an array: uses flags bits to decide format.
// Bit 0: ptr element. Bit 1: element is a string (vs nested array).
// Bit 2: element is a boolean (TRUE/FALSE rendering).
// Bit 3: per-element tags array present - dispatch on the cell's own JdTag.
void jdb_print_array_elem(JdbArray* arr, int64_t idx) {
    if (!arr || idx < 0 || idx >= arr->length) {
        jdb_index_out_of_bounds(idx);
        return;
    }
    double val = arr->data[idx];
    {
        union { double d; int64_t i; } u; u.d = val;
        std::string text;
        bool shown = false;
        if (cell_kind(arr, idx) == JD_TAG_OBJ) {
            instance_text((const void*)(intptr_t)u.i, text);
            shown = true;
        } else if (u.i) {
            shown = udt_text((const void*)(intptr_t)u.i, text);
            if (shown) guess_note(GS_CELL_INSTANCE);
        }
        if (shown) {
            jdb_print_str(text.c_str());
            return;
        }
    }
    bool has_tagged = (arr->flags & 8) != 0 && arr->elem_tags != nullptr;
    bool has_ptr = (arr->flags & 1) != 0;
    bool has_string = (arr->flags & 2) != 0;
    bool has_bool = (arr->flags & 4) != 0;
    if (has_tagged) {
        // Per-cell tag - dispatch on the stored JdTag.
        int8_t t = arr->elem_tags[idx];
        if (t == 2) {  // STR
            union { double d; int64_t i; } u; u.d = val;
            const char* s = (const char*)(intptr_t)u.i;
            if (s) jdb_print_str(s);
            return;
        }
        if (t == 3) {  // ARR
            union { double d; int64_t i; } u; u.d = val;
            JdbArray* inner = (JdbArray*)(intptr_t)u.i;
            if (!inner) return;
            printf("[");
            for (int64_t i = 0; i < inner->length; i++) {
                if (i > 0) printf(", ");
                jdb_print_array_elem(inner, i);
            }
            printf("]");
            return;
        }
        if (t == JD_TAG_NATIVE_MAP) {
            union { double d; int64_t i; } u; u.d = val;
            JdbMap* m = (JdbMap*)(intptr_t)u.i;
            if (!m) return;
            char* s = jdb_map_str(m);
            if (s) { fputs(s, stdout); free(s); }
            return;
        }
        if (t == JD_TAG_OBJ) {
            union { double d; int64_t i; } u; u.d = val;
            std::string inst;
            instance_text((const void*)(intptr_t)u.i, inst);
            jdb_print_str(inst.c_str());
            return;
        }
        if (t == JD_TAG_I64) {
            union { double d; int64_t i; } u; u.d = val;
            printf("%lld", (long long)u.i);
            return;
        }
        if (t == 8) {  // BOOL
            printf("%s", val != 0.0 ? "TRUE" : "FALSE");
            return;
        }
        if (t == JD_TAG_VM_HANDLE) {
            // A VM value prints as the VM renders it, as in a whole array.
            union { double d; int64_t i; } u; u.d = val;
            const char* s = g_jdrt_handle ? jdrt_val_to_str(g_jdrt_handle, u.i) : nullptr;
            if (s) jdb_print_str(s);
            if (s) jdrt_str_free((char*)s);
            return;
        }
        if (t == JD_TAG_DATE) {
            char* iso = jdb_cvdate_num(val);
            fputs(iso ? iso : "", stdout);
            free(iso);
            return;
        }
        if (t == JD_TAG_NONE) {
            fputs("NONE", stdout);
            return;
        }
        // 0 (unknown), 1 (F64), other → numeric
        char num[512]; jdb_format_double(num, sizeof(num), val); fputs(num, stdout);
        return;
    }
    if (has_string) {
        // String-flag alone is enough - element is a ptr-encoded char*.
        union { double d; int64_t i; } u; u.d = val;
        const char* s = (const char*)(intptr_t)u.i;
        if (s) jdb_print_str(s);
    } else if (has_ptr) {
        // Nested array - print as [e0, e1, ...]
        union { double d; int64_t i; } u; u.d = val;
        JdbArray* inner = (JdbArray*)(intptr_t)u.i;
        if (!inner) return;
        printf("[");
        for (int64_t i = 0; i < inner->length; i++) {
            if (i > 0) printf(", ");
            jdb_print_array_elem(inner, i);
        }
        printf("]");
    } else if (has_bool) {
        printf("%s", val != 0.0 ? "TRUE" : "FALSE");
    } else if ((arr->flags & 16) != 0) {
        char* iso = jdb_cvdate_num(val);
        fputs(iso ? iso : "", stdout);
        free(iso);
    } else {
        char num[512];
        jdb_format_double(num, sizeof(num), val);
        fputs(num, stdout);
    }
}

// A VM value that is an array, joined cell by cell with s as
// jdb_array_str_concat joins a native array; null when the VM value is no
// array. The native copy it reads from is freed before it answers.
JdbArray* jdb_array_str_concat(JdbArray* arr, const char* s, int32_t scalar_left);
static JdbArray* vm_array_str_concat(int64_t h, const char* s, int32_t scalar_left) {
    if (!g_jdrt_handle || !jdrt_val_is_cell_array(g_jdrt_handle, h)) return nullptr;
    void* flat = jdrt_handle_to_hof_array(g_jdrt_handle, h);
    if (!flat) return nullptr;
    JdbArray* r = jdb_array_str_concat((JdbArray*)flat, s, scalar_left);
    jdrt_free_hof_array(g_jdrt_handle, flat);
    return r;
}

// Element-wise concat: each cell of arr + the scalar as suffix (or prefix if
// scalar_left). A string cell is joined as it is, a number cell as PRINT
// writes it, a row or a VM array cell row by row; the answer is a string
// array.
JdbArray* jdb_array_str_concat(JdbArray* arr, const char* s, int32_t scalar_left) {
    if (!arr || !s) return jdb_array_new(0);
    auto* r = jdb_array_new(arr->length);
    try {
        jdb_text::View sv = text_in(s);
        std::string scalar(sv.p ? sv.p : "", sv.n);
        for (int64_t i = 0; i < arr->length; i++) {
            int k = cell_kind(arr, i);
            if (k == JD_TAG_ARR) {
                JdbArray* sub = jdb_array_str_concat(decode_inner(arr->data[i]), s, scalar_left);
                put_kind(r, i, encode_inner(sub), JD_TAG_ARR);
                continue;
            }
            if (k == JD_TAG_VM_HANDLE) {
                union { double d; int64_t i; } u; u.d = arr->data[i];
                if (JdbArray* sub = vm_array_str_concat(u.i, s, scalar_left)) {
                    put_kind(r, i, encode_inner(sub), JD_TAG_ARR);
                    continue;
                }
            }
            std::string elem = (k == JD_TAG_STR || kind_is_num(k)) ? cell_text(arr->data[i], k) : std::string();
            put_kind(r, i, encode_str(text_out(scalar_left ? scalar + elem : elem + scalar)), JD_TAG_STR);
        }
    } catch (...) {
        jdb_err_set("out of memory for a string this size", 1);
    }
    return settle_kinds(r);
}

// ROUND of every cell to a number of places, into the rows of a matrix.
JdbArray* jdb_array_round_p(JdbArray* arr, double places) {
    if (!arr) return jdb_array_new(0);
    auto* r = jdb_array_new(arr->length);
    if (arr_all_num(arr)) {
        for (int64_t i = 0; i < arr->length; i++) r->data[i] = jdb_round_p(arr->data[i], places);
        return r;
    }
    for (int64_t i = 0; i < arr->length; i++) {
        int k = cell_kind(arr, i);
        if (k == JD_TAG_ARR)
            put_kind(r, i, encode_inner(jdb_array_round_p(decode_inner(arr->data[i]), places)), JD_TAG_ARR);
        else
            put_kind(r, i, kind_is_num(k) ? jdb_round_p(cell_num(arr, i), places) : 0.0, JD_TAG_F64);
    }
    return settle_kinds(r);
}

// The leaves of a fresh RESHAPE answer take the kinds of the cells they
// were filled from, cyclically; a string leaf is a copy of its own.
static void kind_leaves(JdbArray* a, const std::vector<int8_t>& kinds, size_t& idx) {
    if (!a) return;
    if (a->flags & 1) {
        for (int64_t i = 0; i < a->length; i++) kind_leaves(decode_inner(a->data[i]), kinds, idx);
        return;
    }
    for (int64_t i = 0; i < a->length; i++) {
        int k = kinds[idx++ % kinds.size()];
        if (k == JD_TAG_STR)
            put_kind(a, i, encode_str(jdb_str_dup_binary(decode_str(a->data[i]))), JD_TAG_STR);
        else
            put_kind(a, i, a->data[i], k);
    }
}

// RESHAPE(array, shape): the cells of the array, in order and again from the
// start when they run out, in the dimensions of the shape.
JdbArray* jdb_reshape(JdbArray* src, JdbArray* shape) {
    if (!src || !shape) return jdb_array_new(0);
    try {
        // An allocation that fails in here throws, so no builder writes the
        // cells it asked for into an array that did not get them.
        GuardDepth open;
        std::vector<int64_t> dims;
        for (int64_t i = 0; i < shape->length; i++) {
            double d = shape->data[i];
            bool num = cell_is_num(shape, i);
            // A cell that holds a VM value counts when that value is a number.
            if (!num && cell_kind(shape, i) == JD_TAG_VM_HANDLE && g_jdrt_handle) {
                union { double d; int64_t i; } c; c.d = d;
                if (jdrt_val_kind(g_jdrt_handle, c.i) == 2) {
                    d = jdrt_val_to_f64(g_jdrt_handle, c.i);
                    num = true;
                }
            }
            if (!num || d != d || d < 0 || d > 9.0e15) {
                jdb_err_set("RESHAPE: every dimension of the shape is a count", 11);
                return jdb_array_new(0);
            }
            dims.push_back((int64_t)d);
        }
        if (jdb_shape::too_many_cells(dims)) {
            jdb_err_set("Out of memory", 99);
            return jdb_array_new(0);
        }
        if (JdbArray* fast = ew_reshape(src, dims)) return fast;
        std::vector<double> flat;
        std::vector<int8_t> kinds;
        flatten_into(src, flat, &kinds);
        if (flat.empty()) { jdb_err_set("RESHAPE: the array has no cells", 11); return jdb_array_new(0); }
        if (dims.empty()) return jdb_array_new(0);
        size_t idx = 0;
        JdbArray* out = settle_shape(jdb_shape::build<RtShape>(dims, 0, flat, idx));
        bool plain = true;
        for (int8_t k : kinds) plain = plain && (k == JD_TAG_F64 || k == JD_TAG_I64);
        if (!plain) {
            size_t kidx = 0;
            kind_leaves(out, kinds, kidx);
        }
        return out;
    } catch (...) {
        jdb_err_set("RESHAPE: out of memory", 1);
        return jdb_array_new(0);
    }
}

// Get array element as a pointer (decodes f64-encoded ptr back).
// Used when array has flags bit 0 set (contains pointers/strings).
void* jdb_array_get_ptr(JdbArray* arr, int64_t idx) {
    if (!arr || idx < 0 || idx >= arr->length) return nullptr;
    union { double d; int64_t i; } u; u.d = arr->data[idx];
    return (void*)(intptr_t)u.i;
}

// One step of a nested write, a[i][j] = v or a[i]{"k"} = v: the row or the
// map in cell i, which the next step writes into. An index outside the
// array, or a cell that holds no container, raises the interpreter's error
// and answers null.
void* jdb_array_step_write(JdbArray* arr, int64_t idx) {
    if (arr && (idx < 0 || idx >= arr->length)) {
        std::string msg = "Multi-index: out of bounds " + std::to_string(idx);
        jdb_err_set(msg.c_str(), 13);
        return nullptr;
    }
    bool container = false;
    union { double d; uint64_t u; } c; c.u = 0;
    if (arr) {
        c.d = arr->data[idx];
        if ((arr->flags & 8) && arr->elem_tags) {
            int t = arr->elem_tags[idx];
            container = (t == JD_TAG_ARR || t == JD_TAG_NATIVE_MAP);
        } else {
            container = cell_kind(arr, idx) == JD_TAG_ARR && c.u != 0;
        }
    }
    if (!container) {
        jdb_err_set("Multi-index assignment: leaf is not array or object", 99);
        return nullptr;
    }
    return (void*)(intptr_t)c.u;
}

// LEN that returns shape array for nested (2D+) arrays, otherwise scalar length.
// Mirrors interpreter behavior: LEN(2d_arr) returns [rows, cols, ...].
// For 1D arrays returns a scalar-wrapped value (caller decodes).
// Returns: ptr to JdbArray holding the shape, OR ptr encoding a single i64.
// Caller uses flags to tell the difference: nested=shape array, non-nested=1D scalar wrap.
// Bit 0 says the cells hold pointers, which a string array sets as well, so
// it alone does not mean nested. Walking a string array as one dereferences
// a char* and reads the text as the next dimension.
static bool shape_is_nested(const JdbArray* a) {
    if (!a || !(a->flags & 1) || (a->flags & 2)) return false;
    if ((a->flags & 8) && a->elem_tags && a->length > 0)
        return a->elem_tags[0] == JD_TAG_ARR;
    return true;
}

}  // extern "C": the matrix product below is C++
// ── MATMUL / MATMUL_T on the program's own arrays ───────────
// The same rules as the VM's (numerics.cpp): a flat array on the right is a
// column, one on the left a row, the answer of a vector side is flat, and two
// vectors are no product. Rows are copied into one row-major block, Eigen
// multiplies, and a product big enough is cut into row bands, one per core.
using JdbMat = Eigen::Matrix<double, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor>;

static JdbArray* mat_row(const JdbArray* a, int64_t r) {
    union { double d; int64_t i; } u; u.d = a->data[r];
    return (JdbArray*)(intptr_t)u.i;
}

// rows x cols of a matrix argument; a flat one is rows x 0.
static bool mat_shape(const JdbArray* a, int64_t& rows, int64_t& cols, bool& flat) {
    rows = a ? a->length : 0;
    cols = 0;
    flat = true;
    if (rows > 0 && shape_is_nested(a)) {
        flat = false;
        const JdbArray* r0 = mat_row(a, 0);
        cols = r0 ? r0->length : 0;
    }
    return a != nullptr;
}

// Every cell a number: a flat array of them, or rows that each are one.
static bool mat_numbers(const JdbArray* a, bool flat) {
    auto flat_numbers = [](const JdbArray* v) {
        if (!v || (v->flags & 2)) return false;
        if ((v->flags & 8) && v->elem_tags) {
            for (int64_t i = 0; i < v->length; i++) {
                int t = v->elem_tags[i];
                if (t != JD_TAG_F64 && t != JD_TAG_I64 && t != JD_TAG_BOOL) return false;
            }
            return true;
        }
        return !(v->flags & 1);
    };
    if (flat) return flat_numbers(a);
    for (int64_t r = 0; r < a->length; r++) {
        if ((a->flags & 8) && a->elem_tags && a->elem_tags[r] != JD_TAG_ARR) return false;
        if (!flat_numbers(mat_row(a, r))) return false;
    }
    return true;
}

static JdbMat mat_from(const JdbArray* a, bool flat, int64_t rows, int64_t cols) {
    if (flat) {
        JdbMat m(rows, 1);
        for (int64_t r = 0; r < rows; r++) m(r, 0) = a->data[r];
        return m;
    }
    JdbMat m(rows, cols);
    for (int64_t r = 0; r < rows; r++) {
        const JdbArray* row = mat_row(a, r);
        int64_t n = row ? std::min<int64_t>(row->length, cols) : 0;
        double* dst = m.data() + r * cols;
        if (n) memcpy(dst, row->data, (size_t)n * sizeof(double));
        for (int64_t c = n; c < cols; c++) dst[c] = 0.0;
    }
    return m;
}

static void mat_free(JdbArray* m);

static JdbArray* matmul_body(JdbArray* a, JdbArray* b, int32_t transpose_left, const char* fn) {
    int64_t ra, ca, rb, cb;
    bool fa, fb;
    if (!mat_shape(a, ra, ca, fa) || !mat_shape(b, rb, cb, fb)) {
        jdb_err_set((std::string(fn) + ": expected a matrix argument").c_str(), 1);
        return jdb_array_new(0);
    }
    if (fa && fb) {
        jdb_err_set((std::string(fn) + ": two vectors; the dot product is SUM(a * b)").c_str(), 1);
        return jdb_array_new(0);
    }
    for (int side = 0; side < 2; side++) {
        JdbArray* m = side ? b : a;
        bool flat = side ? fb : fa;
        if (!flat && refuse_ragged(m, fn)) return jdb_array_new(0);
        if (!mat_numbers(m, flat)) {
            jdb_err_set((std::string(fn) + ": expected a matrix of numbers").c_str(), 1);
            return jdb_array_new(0);
        }
    }
    JdbMat R = mat_from(b, fb, rb, cb);
    JdbMat L = mat_from(a, fa, ra, ca);
    bool lt = fa || transpose_left;
    int64_t lrows = lt ? L.cols() : L.rows(), linner = lt ? L.rows() : L.cols();
    if (linner != R.rows()) {
        auto text = [](int64_t r, int64_t c, bool f) {
            return f ? std::to_string(r) : std::to_string(r) + "x" + std::to_string(c);
        };
        std::string left = transpose_left && !fa ? std::to_string(ca) + "x" + std::to_string(ra)
                                                 : text(ra, ca, fa);
        jdb_err_set((std::string(fn) + ": incompatible dimensions, " + left + " and " +
                     text(rb, cb, fb)).c_str(), 1);
        return jdb_array_new(0);
    }
    int64_t pcols = R.cols();
    JdbMat P(lrows, pcols);
    unsigned workers = mat_workers((double)lrows * (double)linner * (double)pcols);
    if (!lt) {
        mat_bands(lrows, workers, [&](int64_t lo, int64_t hi) {
            P.middleRows(lo, hi - lo).noalias() = L.middleRows(lo, hi - lo) * R;
        });
    } else if (workers <= 1) {
        P.noalias() = L.transpose() * R;
    } else {
        // L' * R sums over L's rows: each band adds its share, then the shares meet.
        int64_t n = L.rows();
        unsigned w = (unsigned)std::min<int64_t>(workers, n);
        std::vector<JdbMat> part(w, JdbMat::Zero(lrows, pcols));
        int64_t step = (n + w - 1) / w;
        mat_bands(w, w, [&](int64_t lo, int64_t hi) {
            for (int64_t k = lo; k < hi; k++) {
                int64_t s = k * step, e = (std::min)(n, s + step);
                if (s < e) part[k].noalias() = L.middleRows(s, e - s).transpose() * R.middleRows(s, e - s);
            }
        });
        P.setZero();
        for (auto& p : part) P += p;
    }
    if (fa || fb) {
        int64_t n = fa ? pcols : lrows;
        JdbArray* out = jdb_array_new(n);
        for (int64_t i = 0; i < n; i++) out->data[i] = fa ? P(0, i) : P(i, 0);
        return out;
    }
    JdbArray* out = jdb_array_new(lrows);
    out->flags |= 1;
    // A row that cannot be allocated throws under the guard: the rows
    // already made go with the matrix.
    try {
        mat_bands(lrows, mat_workers((double)lrows * (double)pcols * 4.0), [&](int64_t lo, int64_t hi) {
            for (int64_t r = lo; r < hi; r++) {
                JdbArray* row = jdb_array_new(pcols);
                if (pcols) memcpy(row->data, P.data() + r * pcols, (size_t)pcols * sizeof(double));
                union { double d; int64_t i; } u; u.i = (int64_t)(intptr_t)row;
                out->data[r] = u.d;
            }
        });
    } catch (...) {
        mat_free(out);
        throw;
    }
    return out;
}

// Whether a holds matrices: its first cell is an array whose first cell is one.
static bool mat_is_batch(JdbArray* a) {
    if (!a || a->length == 0 || !cell_is_arr(a, 0)) return false;
    JdbArray* first = decode_inner(a->data[0]);
    return first && first->length > 0 && cell_is_arr(first, 0);
}

// A product matmul_body built and nothing holds yet: its rows, then itself.
// A cell still 0 has no row yet.
static void mat_free(JdbArray* m) {
    if (!m) return;
    if (m->flags & 1)
        for (int64_t r = 0; r < m->length; r++) {
            union { double d; int64_t i; } u; u.d = m->data[r];
            if (u.i != 0 && cell_is_arr(m, r)) array_free_shallow(decode_inner(m->data[r]));
        }
    array_free_shallow(m);
}

// MATMUL with a 3-D side: the product per batch, as BMM answers it; a side
// that is one matrix meets every batch of the other.
static JdbArray* batch_body(JdbArray* a, JdbArray* b, const char* fn) {
    bool ba = mat_is_batch(a), bb = mat_is_batch(b);
    int64_t n = ba ? a->length : b->length;
    if (ba && bb && a->length != b->length) {
        jdb_err_set((std::string(fn) + ": batch sizes differ, " + std::to_string(a->length) +
                     " and " + std::to_string(b->length)).c_str(), 1);
        return jdb_array_new(0);
    }
    int64_t err_before = jdb_err_code();
    std::vector<JdbArray*> parts;
    // Memory running out partway frees what was built and goes on up.
    try {
        parts.reserve((size_t)n);
        for (int64_t i = 0; i < n; i++) {
            JdbArray* sa = ba ? (cell_is_arr(a, i) ? decode_inner(a->data[i]) : nullptr) : a;
            JdbArray* sb = bb ? (cell_is_arr(b, i) ? decode_inner(b->data[i]) : nullptr) : b;
            JdbArray* m = matmul_body(sa, sb, 0, fn);
            if (jdb_err_code() != err_before) {
                mat_free(m);
                for (JdbArray* p : parts) mat_free(p);
                return jdb_array_new(0);
            }
            parts.push_back(m);
        }
        JdbArray* out = jdb_array_new(n);
        out->flags |= 1;
        for (int64_t i = 0; i < n; i++) {
            union { double d; int64_t i; } u; u.i = (int64_t)(intptr_t)parts[(size_t)i];
            out->data[i] = u.d;
        }
        return out;
    } catch (...) {
        for (JdbArray* p : parts) mat_free(p);
        throw;
    }
}

// The C entry the compiled program calls: nothing of C++ crosses it.
extern "C" JdbArray* jdb_matmul(JdbArray* a, JdbArray* b, int32_t transpose_left) {
    const char* fn = transpose_left ? "MATMUL_T" : "MATMUL";
    try {
        // Under the guard an allocation that fails throws, so it reaches
        // the cleanup and the catch below instead of answering a short array.
        GuardDepth open;
        if (!transpose_left && (mat_is_batch(a) || mat_is_batch(b))) return batch_body(a, b, fn);
        return matmul_body(a, b, transpose_left, fn);
    } catch (...) {
        // Fixed texts: a message built here could need the memory that ran out.
        jdb_err_set(transpose_left ? "MATMUL_T: out of memory for a product this size"
                                   : "MATMUL: out of memory for a product this size", 1);
        return jdb_array_new(0);
    }
}

// TRANSPOSE: the columns of a matrix become its rows. A matrix of numbers is
// copied row by row of the answer, banded across the cores; other cells keep
// their kind. Rows of different lengths are refused. A flat array answers a
// copy of itself, as in the interpreter.
extern "C" JdbArray* jdb_transpose(JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        if (refuse_ragged(arr, "TRANSPOSE")) return jdb_array_new(0);
        int64_t rows = arr->length;
        if (rows == 0 || !cell_is_arr(arr, 0)) return RtShape::clone(arr);
        int64_t w = ew_matrix_width(arr);
        if (w >= 0) {
            bool as_bool = (decode_inner(arr->data[0])->flags & 4) != 0;
            JdbArray* out = ew_rows(w, rows, as_bool, [&](int64_t j, double* o) {
                for (int64_t i = 0; i < rows; i++) o[i] = decode_inner(arr->data[i])->data[j];
            });
            if (out) return out;
        }
        JdbArray* first = decode_inner(arr->data[0]);
        int64_t cols = first ? first->length : 0;
        JdbArray* out = jdb_array_new(cols);
        out->flags |= 1;
        for (int64_t j = 0; j < cols; j++) {
            JdbArray* col = jdb_array_new(rows);
            for (int64_t i = 0; i < rows; i++) {
                JdbArray* src = cell_is_arr(arr, i) ? decode_inner(arr->data[i]) : nullptr;
                int k = src && j < src->length ? cell_kind(src, j) : -1;
                if (k < 0) put_kind(col, i, 0.0, JD_TAG_F64);
                // A row in a cell is copied, so the answer shares none with
                // its source.
                else if (k == JD_TAG_ARR) put_kind(col, i, encode_inner(RtShape::clone(decode_inner(src->data[j]))), k);
                else put_kind(col, i, src->data[j], k);
            }
            out->data[j] = encode_inner(settle_kinds(col));
        }
        return out;
    }, [] { return jdb_array_new(0); });
}
extern "C" {

JdbArray* jdb_array_len_shape(JdbArray* arr) {
    if (!arr) return jdb_array_new(0);
    if (refuse_ragged(arr, "LENV")) return jdb_array_new(0);
    // Non-nested: return a single-element array with the length
    if (!shape_is_nested(arr)) {
        auto* r = jdb_array_new(1);
        r->data[0] = (double)arr->length;
        return r;
    }
    // Nested: walk structure to build shape
    auto* r = jdb_array_new(0);
    JdbArray* cur = arr;
    // An array that holds itself would be walked for ever; no real one is
    // that deep.
    while (cur && r->length < 256) {
        // Append current length
        union { int64_t i; double d; } u; u.i = 0;
        double val = (double)cur->length;
        // grow
        int64_t new_len = r->length + 1;
        double* new_data = (double*)calloc(new_len, sizeof(double));
        for (int64_t i = 0; i < r->length; i++) new_data[i] = r->data[i];
        new_data[r->length] = val;
        free(r->data);
        r->data = new_data;
        r->length = new_len;
        // Descend if nested
        if (shape_is_nested(cur) && cur->length > 0) {
            union { double d; int64_t i; } v; v.d = cur->data[0];
            cur = (JdbArray*)(intptr_t)v.i;
        } else {
            cur = nullptr;
        }
    }
    return r;
}

// ── OS.ARGS ─────────────────────────────────────────────────

static int g_argc = 0;
static char** g_argv = nullptr;

void jdb_set_args(int argc, char** argv) {
    g_argc = argc;
    g_argv = argv;
}

// OS.ARGS() returns a "string array" - each element stores the argv pointer
// as a double (via memcpy). When indexed and passed to VAL/PRINT, the
// pointer is recovered via jdb_array_get_str.
JdbArray* jdb_os_args() {
    auto* arr = jdb_array_new(g_argc);
    for (int i = 0; i < g_argc; i++) {
        // Store pointer as double via memcpy (avoids UB from bitcast)
        double d;
        intptr_t p = (intptr_t)g_argv[i];
        memcpy(&d, &p, sizeof(d));
        arr->data[i] = d;
    }
    arr->flags |= 3;  // string elements
    return arr;
}

// Get string pointer from an OS.ARGS array element
const char* jdb_array_get_str(JdbArray* arr, int64_t idx) {
    if (!arr || idx < 0 || idx >= arr->length) {
        jdb_index_out_of_bounds(idx);
        return "";
    }
    intptr_t p;
    memcpy(&p, &arr->data[idx], sizeof(p));
    return (const char*)p;
}

// Copies up to n bytes from p into out, a page at a time, and stops at the
// first NUL or at the first byte the process cannot read; answers how many
// it copied. On Windows, Linux and macOS the read goes through a system call
// that reports a bad address instead of faulting, so no address can end the
// program there.
static size_t copy_readable(const void* p, char* out, size_t n) {
    const size_t chunk_max = 4096;
    size_t done = 0;
    while (done < n) {
        uintptr_t at = (uintptr_t)p + done;
        size_t chunk = chunk_max - (size_t)(at & (chunk_max - 1));
        if (chunk > n - done) chunk = n - done;
        size_t got = 0;
#if defined(_WIN32)
        SIZE_T read_n = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), (LPCVOID)at, out + done, chunk, &read_n))
            break;
        got = (size_t)read_n;
#elif defined(__linux__) || defined(__APPLE__)
        static std::mutex probe_lock;
        static int probe_fds[2] = { -1, -1 };
        std::lock_guard<std::mutex> hold(probe_lock);
        if (probe_fds[0] < 0) {
            if (pipe(probe_fds) != 0) { probe_fds[0] = -1; break; }
            fcntl(probe_fds[0], F_SETFD, FD_CLOEXEC);
            fcntl(probe_fds[1], F_SETFD, FD_CLOEXEC);
        }
        ssize_t w;
        do { w = write(probe_fds[1], (const void*)at, chunk); } while (w < 0 && errno == EINTR);
        if (w <= 0) break;
        // Everything written comes back out, so the pipe is empty for the
        // next call.
        while (got < (size_t)w) {
            ssize_t r = read(probe_fds[0], out + done + got, (size_t)w - got);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            got += (size_t)r;
        }
#else
        memcpy(out + done, (const void*)at, chunk);
        got = chunk;
#endif
        if (got == 0) break;
        bool ended = memchr(out + done, 0, got) != nullptr;
        done += got;
        if (ended || got < chunk) break;
    }
    return done;
}

// VAL of a cell the compiler holds as a double: the bits of a string
// pointer (an OS.ARGS cell) are read as that string, a number is itself.
// Bits that look like an address the process cannot read are a number too
// small to matter, and VAL answers 0 for them.
double jdb_val_ptr(double encoded_ptr) {
    guess_note(GS_VAL_PTR);
    if (!bits_look_ptr(encoded_ptr)) return encoded_ptr;
    intptr_t p;
    memcpy(&p, &encoded_ptr, sizeof(p));
    const size_t probe = 64;
    char text[probe + 1];
    size_t got = copy_readable((const void*)p, text, probe);
    if (got == 0) return 0.0;
    text[got] = '\0';
    return atof(text);
}

// ── FORMAT$ ─────────────────────────────────────────────────
// Supports: {} for auto, {:.Nf} for fixed-point, {:d} for integer
// Up to 8 arguments (variadic via double array)

// Apply a Python-style format spec `[fill][align][width][.prec][#][type]`
// to a single value, mirroring the interpreter's FORMAT$ implementation.
// `spec` is the content between `{` and `}` (leading `:` is skipped here).
// `is_str=true` formats `str_val`; otherwise `val` is formatted per the
// type letter (d/f/x/X) or the default (`%g` or `.precf`). Returns chars
// written (excluding NUL); caller must pass `cap >= 2`.
// One placeholder of FORMAT$ rendered into out: a number, or a string that
// is read as a number when the spec asks for one. Raises FORMAT$'s error
// for a spec the language does not have.
static void jdb_format_one_arg(std::string& out, const char* spec, double val,
                               const char* str_val, bool is_str) {
    jdb_fmt::Spec s;
    if (!jdb_fmt::parse_spec(spec, s)) {
        const char* shown = spec ? (spec[0] == ':' ? spec + 1 : spec) : "";
        jdb_err_set(jdb_fmt::spec_error(shown).c_str(), 1);
        return;
    }
    std::string text;
    if (is_str && !jdb_fmt::wants_number(s)) {
        jdb_text::View sv = text_in(str_val);
        text.assign(sv.p ? sv.p : "", sv.n);
    } else {
        if (is_str) val = atof(str_val ? str_val : "");
        char plain[512];
        jdb_format_double(plain, (int)sizeof(plain), val);
        text = jdb_fmt::number_text(s, val, (int64_t)val, plain);
    }
    out += jdb_fmt::lay_out(s, text, !is_str);
}

// One placeholder of FORMAT$ rendered from a whole number, every digit kept.
static void jdb_format_int_arg(std::string& out, const char* spec, int64_t ival) {
    jdb_fmt::Spec s;
    if (!jdb_fmt::parse_spec(spec, s)) {
        const char* shown = spec ? (spec[0] == ':' ? spec + 1 : spec) : "";
        jdb_err_set(jdb_fmt::spec_error(shown).c_str(), 1);
        return;
    }
    out += jdb_fmt::lay_out(s, jdb_fmt::number_text(s, (double)ival, ival, std::to_string(ival)), true);
}

// FORMAT$ over an array of numbers.
char* jdb_format(const char* fmt, JdbArray* args) {
    std::string result;
    try {
        jdb_fmt::expand(fmt ? fmt : "", result,
            [&](int ai, const std::string& spec, std::string& out) {
                // A placeholder past the arguments renders as "?".
                if (!args || ai < 0 || ai >= args->length) { out += "?"; return true; }
                jdb_format_one_arg(out, spec.c_str(), args->data[ai], nullptr, false);
                return true;
            });
    } catch (...) {
        jdb_err_set("FORMAT$: out of memory for a text this size", 1);
        return _strdup("");
    }
    return text_out(result);
}

// Simple FORMAT$ with individual args (up to 4)
char* jdb_format1(const char* fmt, double a1) {
    auto* arr = jdb_array_new(1); arr->data[0] = a1;
    char* r = jdb_format(fmt, arr); free(arr->data); free(arr); return r;
}
char* jdb_format2(const char* fmt, double a1, double a2) {
    auto* arr = jdb_array_new(2); arr->data[0] = a1; arr->data[1] = a2;
    char* r = jdb_format(fmt, arr); free(arr->data); free(arr); return r;
}
char* jdb_format3(const char* fmt, double a1, double a2, double a3) {
    auto* arr = jdb_array_new(3); arr->data[0] = a1; arr->data[1] = a2; arr->data[2] = a3;
    char* r = jdb_format(fmt, arr); free(arr->data); free(arr); return r;
}
char* jdb_format4(const char* fmt, double a1, double a2, double a3, double a4) {
    auto* arr = jdb_array_new(4); arr->data[0] = a1; arr->data[1] = a2; arr->data[2] = a3; arr->data[3] = a4;
    char* r = jdb_format(fmt, arr); free(arr->data); free(arr); return r;
}

// VM-bridge handle plumbing. The LLVM-generated main() calls jdrt_init()
// to spin up the VM bridge, stores the handle in a module-internal global
// __jdrt_handle, and now also pings it back here via jdb_runtime_set_handle
// so VM_HANDLE args inside FORMAT$ can be materialised at runtime.
extern "C" {
    // Exported by jdbrt.dll - declared here so jdb_runtime.obj can call them
    // when the format spec demands either numeric or string materialisation
    // of a VM_HANDLE.
    double jdrt_val_to_f64(void* rt, int64_t handle);
    const char* jdrt_val_to_str(void* rt, int64_t handle);
    void jdrt_str_free(char* s);
}
// The text of a VM value is a copy the bridge made for the caller.
static void bridge_text_free(const char* s) { if (s) jdrt_str_free((char*)s); }
// What the program has buffered, for the bridge to write out before a child
// process shares its stdout or stderr.
static void flush_program_output() {
    fflush(stdout);
    fflush(stderr);
}
extern "C"
#ifdef _WIN32
__declspec(dllimport)
#endif
void jdrt_set_output_flush_hook(void (*flush)(void));
// What the VM prints while a capture of the program is open.
static void write_program_output(const char* text, size_t len) {
    if (text && len) fwrite(text, 1, len, stdout);
}
extern "C"
#ifdef _WIN32
__declspec(dllimport)
#endif
void jdrt_set_output_write_hook(void (*write)(const char* text, size_t len));
static void instance_walk(const void* p, void (*sink)(void*, const char*, int64_t, int32_t), void* ctx);
extern "C"
#ifdef _WIN32
__declspec(dllimport)
#endif
void jdrt_set_instance_walk(void (*walk)(const void*, void (*)(void*, const char*, int64_t, int32_t), void*));
extern "C" void jdb_runtime_set_handle(void* h) {
    g_jdrt_handle = h;
    jdrt_set_output_flush_hook(flush_program_output);
    jdrt_set_output_write_hook(write_program_output);
    jdrt_set_instance_walk(instance_walk);
}

// types[i] is 'd' for an f64 bit pun, 'i' for a whole number, 's' for a
// const char*, 'b' for a BOOLEAN, or 'h' for a VM handle (an i64 key into the VM's value
// store). A handle is read as a
// number when the spec asks for one and as text otherwise, which is the
// only stage that knows both the spec and the value's type: p{"name"} may
// be a string and p{"price"} a number in the same FORMAT$ call.
static char* jdb_format_tagged_impl(const char* fmt, const char* types,
                                     int n, const int64_t* raw) {
    std::string result;
    try {
        jdb_fmt::expand(fmt ? fmt : "", result,
            [&](int ai, const std::string& spec, std::string& out) {
                if (ai < 0 || ai >= n) { out += "?"; return true; }
                char tag = types ? types[ai] : 'd';
                int64_t r64 = raw[ai];
                if (tag == 's') {
                    jdb_format_one_arg(out, spec.c_str(), 0.0,
                                       (const char*)(intptr_t)r64, true);
                } else if (tag == 'h') {
                    // A VM value is formatted by the kind it holds: a number
                    // as a number, a BOOLEAN as under tag 'b', anything else
                    // (a date included) as its text.
                    jdb_fmt::Spec s;
                    bool parsed = jdb_fmt::parse_spec(spec.c_str(), s);
                    bool numeric = parsed && jdb_fmt::wants_number(s);
                    int32_t kind = g_jdrt_handle ? jdrt_val_kind(g_jdrt_handle, r64) : -1;
                    bool plain_number = kind == 2 &&
                        jdrt_val_num_tag(g_jdrt_handle, r64) != JD_TAG_DATE;
                    if (kind == 1) {
                        bool truth = jdrt_val_truth(g_jdrt_handle, r64) != 0;
                        if (numeric) jdb_format_int_arg(out, spec.c_str(), truth ? 1 : 0);
                        else jdb_format_one_arg(out, spec.c_str(), 0.0, truth ? "TRUE" : "FALSE", true);
                    } else if (g_jdrt_handle && (numeric || (plain_number && parsed && s.prec >= 0))) {
                        jdb_format_one_arg(out, spec.c_str(),
                                           jdrt_val_to_f64(g_jdrt_handle, r64), nullptr, false);
                    } else if (g_jdrt_handle) {
                        const char* vt = jdrt_val_to_str(g_jdrt_handle, r64);
                        jdb_format_one_arg(out, spec.c_str(), 0.0, vt, true);
                        bridge_text_free(vt);
                    } else {
                        out += "<no-runtime>";
                    }
                } else if (tag == 'i') {
                    jdb_format_int_arg(out, spec.c_str(), r64);
                } else if (tag == 'b') {
                    jdb_fmt::Spec s;
                    bool numeric = jdb_fmt::parse_spec(spec.c_str(), s) && jdb_fmt::wants_number(s);
                    if (numeric) jdb_format_int_arg(out, spec.c_str(), r64 ? 1 : 0);
                    else jdb_format_one_arg(out, spec.c_str(), 0.0, r64 ? "TRUE" : "FALSE", true);
                } else {
                    union { double d; int64_t i; } u; u.i = r64;
                    jdb_format_one_arg(out, spec.c_str(), u.d, nullptr, false);
                }
                return true;
            });
    } catch (...) {
        jdb_err_set("FORMAT$: out of memory for a text this size", 1);
        return _strdup("");
    }
    return text_out(result);
}

char* jdb_format1_t(const char* fmt, const char* types, int64_t a1) {
    int64_t raw[1] = { a1 };
    return jdb_format_tagged_impl(fmt, types, 1, raw);
}
char* jdb_format2_t(const char* fmt, const char* types, int64_t a1, int64_t a2) {
    int64_t raw[2] = { a1, a2 };
    return jdb_format_tagged_impl(fmt, types, 2, raw);
}
char* jdb_format3_t(const char* fmt, const char* types, int64_t a1, int64_t a2, int64_t a3) {
    int64_t raw[3] = { a1, a2, a3 };
    return jdb_format_tagged_impl(fmt, types, 3, raw);
}
char* jdb_format4_t(const char* fmt, const char* types, int64_t a1, int64_t a2, int64_t a3, int64_t a4) {
    int64_t raw[4] = { a1, a2, a3, a4 };
    return jdb_format_tagged_impl(fmt, types, 4, raw);
}

// ── String Builtins ─────────────────────────────────────────

// String slicing via `/`:  "str" / n → last n chars; n / "str" → first n.
// Binary-safe: uses the byte length registry (embedded NULs survive) and
// registers the result so downstream slices/compares see its true length.
// BASIC string slicing via `/`: n / "str" answers the first n bytes,
// "str" / n the last n.
char* jdb_str_slice(const char* s, int64_t n, int32_t from_left) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::slice(text_in(s), n, from_left != 0));
    }, [] { return _strdup(""); });
}

int64_t jdb_len_str(const char* s) {
    return s ? jdb_str_blen(s) : 0;
}

// Strict MID: a start past the end is an error TRY/CATCH can observe.
char* jdb_mid(const char* s, int64_t start, int64_t length) {
    return jdb_guard([&]() -> char* {
        jdb_text::View v = text_in(s);
        if (!jdb_text::in_range(v, start)) {
            jdb_err_set("MID: index out of range", 1);
            return _strdup("");
        }
        return text_out(jdb_text::mid(v, start, length));
    }, [] { return _strdup(""); });
}

// Lenient MID$: a start past the end answers an empty string, so a parser
// may scan past the end of its text without checking.
char* jdb_mid_lax(const char* s, int64_t start, int64_t length) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::mid(text_in(s), start, length));
    }, [] { return _strdup(""); });
}

char* jdb_left(const char* s, int64_t n) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::left(text_in(s), n));
    }, [] { return _strdup(""); });
}

char* jdb_right(const char* s, int64_t n) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::right(text_in(s), n));
    }, [] { return _strdup(""); });
}

char* jdb_upper(const char* s) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::upper(text_in(s)));
    }, [] { return _strdup(""); });
}

char* jdb_lower(const char* s) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::lower(text_in(s)));
    }, [] { return _strdup(""); });
}

char* jdb_trim(const char* s) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::trim(text_in(s)));
    }, [] { return _strdup(""); });
}

char* jdb_chr(int64_t code) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::chr(code));
    }, [] { return _strdup(""); });
}

int64_t jdb_asc(const char* s) {
    return jdb_text::asc(text_in(s));
}

int64_t jdb_instr(const char* haystack, const char* needle) {
    if (!haystack || !needle) return -1;
    return jdb_text::find(text_in(haystack), text_in(needle));
}

int64_t jdb_lenw(const char* s) {
    return jdb_text::char_count(text_in(s));
}

char* jdb_midw(const char* s, int64_t start, int64_t length) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::midw(text_in(s), start, length));
    }, [] { return _strdup(""); });
}

char* jdb_leftw(const char* s, int64_t n) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::leftw(text_in(s), n));
    }, [] { return _strdup(""); });
}

char* jdb_rightw(const char* s, int64_t n) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::rightw(text_in(s), n));
    }, [] { return _strdup(""); });
}

int64_t jdb_instrw(const char* haystack, const char* needle) {
    if (!haystack || !needle) return -1;
    return jdb_text::findw(text_in(haystack), text_in(needle));
}

char* jdb_replace(const char* src, const char* find, const char* rep) {
    return jdb_guard([&]() -> char* {
        if (!src || !find || !rep) return _strdup(src ? src : "");
        return text_out(jdb_text::replace_all(text_in(src), text_in(find), text_in(rep)));
    }, [] { return _strdup(""); });
}

char* jdb_str(double val) {
    char buf[512];
    jdb_format_double(buf, sizeof(buf), val);
    return _strdup(buf);
}

// Element-wise stringify: returns an ARRAY of string pointers, one per
// leaf scalar. Mirrors the interpreter's STR$(array).
JdbArray* jdb_array_str(JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        auto* r = jdb_array_new(arr->length);
        for (int64_t i = 0; i < arr->length; i++) {
            int k = cell_kind(arr, i);
            if (k == JD_TAG_ARR) {
                put_kind(r, i, encode_inner(jdb_array_str(decode_inner(arr->data[i]))), JD_TAG_ARR);
                continue;
            }
            // A truth value cell is tagged BOOL, or untagged in an array flagged bool.
            bool is_b = k == JD_TAG_BOOL || (k == JD_TAG_F64 && (arr->flags & 4) && !arr_tagged(arr));
            // A date cell is tagged DATE, or untagged in an array flagged date.
            bool is_d = k == JD_TAG_DATE || (k == JD_TAG_F64 && (arr->flags & 16) && !arr_tagged(arr));
            union { double d; int64_t i; } u; u.d = arr->data[i];
            char* s = k == JD_TAG_STR ? jdb_str_dup_binary(decode_str(arr->data[i]))
                    : k == JD_TAG_NATIVE_MAP ? jdb_map_str((JdbMap*)(intptr_t)u.i)
                    : k == JD_TAG_OBJ ? jdb_udt_text((JdbObject*)(intptr_t)u.i)
                    : is_d ? jdb_cvdate_num(arr->data[i])
                    : is_b ? jdb_str_bool(arr->data[i] != 0)
                    : kind_is_num(k) ? jdb_str(arr->data[i])
                    : k == JD_TAG_NONE ? _strdup("NONE") : _strdup("");
            if (k == JD_TAG_VM_HANDLE && g_jdrt_handle) {
                // A VM value is rendered by the VM, as PRINT of the array does.
                const char* vs = jdrt_val_to_str(g_jdrt_handle, u.i);
                if (vs) { free(s); s = _strdup(vs); jdrt_str_free((char*)vs); }
            }
            if (!s) s = _strdup("");
            put_kind(r, i, encode_str(s), JD_TAG_STR);
        }
        return settle_kinds(r);
    }, [] { return jdb_array_new(0); });
}

// Format a JdbMap* the way the interpreter does:
//   {"key1": value1, "key2": value2}
// Strings are quoted; numbers use jdb_format_double; booleans render as
// TRUE/FALSE; nested maps and arrays recurse.
char* jdb_frmv(JdbArray* arr);  // forward decl - definition below
static void jdb_map_text(JdbMap* m, std::string& out);

// The maps and arrays whose text is being written right now. One that holds
// itself, directly or further down, is not entered a second time.
struct TextPath {
    static std::vector<const void*>& stack() {
        static thread_local std::vector<const void*> s;
        return s;
    }
    bool entered = false;
    // False when p is already on the path.
    bool enter(const void* p) {
        auto& s = stack();
        if (std::find(s.begin(), s.end(), p) != s.end()) return false;
        s.push_back(p);
        entered = true;
        return true;
    }
    ~TextPath() { if (entered) stack().pop_back(); }
};

static void jdb_value_text(std::string& out, double val, int32_t tag) {
    union { double d; int64_t i; } u; u.d = val;
    char num[512];
    switch (tag) {
        case JD_TAG_I64:
            // A whole number in a map cell is held as its 64 bits.
            snprintf(num, sizeof num, "%lld", (long long)u.i);
            out += num;
            return;
        case JD_TAG_STR: {
            jdb_text::View s = text_in((const char*)(intptr_t)u.i);
            out += '"';
            out.append(s.p ? s.p : "", s.n);
            out += '"';
            return;
        }
        case JD_TAG_ARR: {
            char* sub = jdb_frmv((JdbArray*)(intptr_t)u.i);
            jdb_text::View s = text_in(sub);
            if (sub) out.append(s.p, s.n); else out += "[]";
            free(sub);
            return;
        }
        case JD_TAG_NATIVE_MAP:
            jdb_map_text((JdbMap*)(intptr_t)u.i, out);
            return;
        case JD_TAG_OBJ:
            instance_text((const void*)(intptr_t)u.i, out);
            return;
        case JD_TAG_BOOL:
            out += val != 0.0 ? "TRUE" : "FALSE";
            return;
        case JD_TAG_DATE: {
            char* iso = jdb_cvdate_num(val);
            if (iso) out += iso;
            free(iso);
            return;
        }
        case JD_TAG_NONE:
            out += "NONE";
            return;
        case JD_TAG_VM_HANDLE: {
            // A VM value (a map or an array from JSON.PARSE) is rendered by the VM.
            const char* vs = g_jdrt_handle ? jdrt_val_to_str(g_jdrt_handle, u.i) : nullptr;
            if (vs) { out += vs; jdrt_str_free((char*)vs); }
            return;
        }
        default:
            jdb_format_double(num, sizeof num, val);
            out += num;
            return;
    }
}

static void jdb_map_text(JdbMap* m, std::string& out) {
    // A TYPE instance travels where a map does.
    if (m && udt_text(m, out)) return;
    if (!m || m->count == 0) { out += "{}"; return; }
    TextPath path;
    if (!path.enter(m)) { out += "{...}"; return; }
    out += '{';
    for (int64_t i = 0; i < m->count; i++) {
        if (i > 0) out += ", ";
        out += '"';
        out += m->keys[i] ? m->keys[i] : "";
        out += "\": ";
        jdb_value_text(out, m->values[i], m->tags[i]);
    }
    out += '}';
}

char* jdb_map_str(JdbMap* m) {
    try {
        std::string out;
        jdb_map_text(m, out);
        return text_out(out);
    } catch (...) {
        jdb_err_set("out of memory for the text of a map this size", 1);
        return _strdup("{}");
    }
}

char* jdb_str_bool(int64_t val) {
    return _strdup(val ? "TRUE" : "FALSE");
}

// A value whose tag a typed slot does not take. `fits` has one bit per tag
// the slot takes. A VM value is asked for its kind and may fit after all:
// then the answer is 0. Otherwise the error is set and the answer is 1.
int32_t jdb_variant_refuse(void* rt, int64_t bits, int32_t tag, int32_t fits, const char* word) {
    if (tag == JD_TAG_VM_HANDLE && rt) {
        switch (jdrt_val_kind(rt, bits)) {
        case 0: tag = JD_TAG_NONE; break;
        case 1: tag = JD_TAG_BOOL; break;
        case 2: tag = JD_TAG_F64; break;
        case 3: tag = JD_TAG_STR; break;
        case 4: tag = JD_TAG_ARR; break;
        case 5: tag = JD_TAG_NATIVE_MAP; break;
        default: return 0;
        }
        if ((fits >> tag) & 1) return 0;
    }
    const char* kind = "VALUE";
    switch (tag) {
    case JD_TAG_I64: case JD_TAG_F64: kind = "NUMBER"; break;
    case JD_TAG_STR: kind = "STRING"; break;
    case JD_TAG_ARR: kind = "ARRAY"; break;
    case JD_TAG_NATIVE_MAP: kind = "MAP"; break;
    case JD_TAG_BOOL: kind = "BOOLEAN"; break;
    case JD_TAG_DATE: kind = "DATE"; break;
    case JD_TAG_FUNCREF: kind = "FUNCTION"; break;
    case JD_TAG_OBJ: kind = "INSTANCE"; break;
    }
    char msg[200];
    snprintf(msg, sizeof msg, "%s cannot be kept in a variable or FUNC declared AS %s; "
             "convert it or declare it AS VARIANT", kind, word ? word : "");
    jdb_err_set(msg, 99);
    return 1;
}

char* jdb_str_str(const char* s) {
    // STR$(string) - pass-through. Returns a fresh copy because callers
    // own (and may free) the result.
    return jdb_str_dup_binary(s);
}

char* jdb_space(int64_t n) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::spaces(n));
    }, [] { return _strdup(""); });
}

int64_t jdb_str_eq(const char* a, const char* b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    return jdb_text::equal(text_in(a), text_in(b)) ? 1 : 0;
}

int64_t jdb_str_ne(const char* a, const char* b) {
    return !jdb_str_eq(a, b);
}

// Binary-safe 3-way compare: <0 if a<b, 0 if equal, >0 if a>b. Powers the
// native string ordering operators (<,>,<=,>=) and string-array compares.
// Three-way compare of two tagged values: two strings compare by content,
// anything else as numbers (a string operand counts by its numeric value).

// The same comparison with the operands the other way round. Codes are
// 0=eq, 1=ne, 4=lt, 5=le, 6=gt, 7=ge.
static inline int32_t jdb_cmp_op_flipped(int32_t op) {
    switch (op) {
        case 4: return 6;
        case 6: return 4;
        case 5: return 7;
        case 7: return 5;
        default: return op;
    }
}
int64_t jdb_dyn_cmp(int64_t a, int32_t ta, int64_t b, int32_t tb) {
    // A VM value behind a handle is read through the bridge: as text
    // against a string, as a number otherwise.
    if (g_jdrt_handle && (ta == JD_TAG_VM_HANDLE || tb == JD_TAG_VM_HANDLE)) {
        bool textual = ta == JD_TAG_STR || tb == JD_TAG_STR ||
                       (ta == JD_TAG_VM_HANDLE && tb == JD_TAG_VM_HANDLE);
        if (textual) {
            const char* sa = ta == JD_TAG_VM_HANDLE ? jdrt_val_to_str(g_jdrt_handle, a)
                                                    : (const char*)(intptr_t)a;
            const char* sb = tb == JD_TAG_VM_HANDLE ? jdrt_val_to_str(g_jdrt_handle, b)
                                                    : (const char*)(intptr_t)b;
            int64_t order = jdb_str_cmp(sa, sb);
            if (ta == JD_TAG_VM_HANDLE) bridge_text_free(sa);
            if (tb == JD_TAG_VM_HANDLE) bridge_text_free(sb);
            return order;
        }
        if (ta == JD_TAG_VM_HANDLE) {
            double d = jdrt_val_to_f64(g_jdrt_handle, a);
            memcpy(&a, &d, sizeof d); ta = JD_TAG_F64;
        }
        if (tb == JD_TAG_VM_HANDLE) {
            double d = jdrt_val_to_f64(g_jdrt_handle, b);
            memcpy(&b, &d, sizeof d); tb = JD_TAG_F64;
        }
    }
    if (ta == JD_TAG_STR && tb == JD_TAG_STR)
        return jdb_str_cmp((const char*)(intptr_t)a, (const char*)(intptr_t)b);
    // Two whole numbers compare with all their 64 bits.
    if ((ta == JD_TAG_I64 || ta == JD_TAG_BOOL) && (tb == JD_TAG_I64 || tb == JD_TAG_BOOL))
        return a < b ? -1 : (a > b ? 1 : 0);
    auto as_num = [](int64_t v, int32_t t) -> double {
        if (t == JD_TAG_I64 || t == JD_TAG_BOOL) return (double)v;
        if (t == JD_TAG_STR) return 0.0;
        double d; memcpy(&d, &v, sizeof d); return d;
    };
    // A string against a number is no number and counts as 0.
    double x = as_num(a, ta), y = as_num(b, tb);
    return x < y ? -1 : (x > y ? 1 : 0);
}

// A runtime-tagged scalar as a number: a string, a map or a value without a
// runtime to ask is no number and counts as 0.
static double dyn_num(int64_t bits, int32_t t) {
    if (t == JD_TAG_I64 || t == JD_TAG_BOOL) return (double)bits;
    if (t == JD_TAG_VM_HANDLE) return g_jdrt_handle ? jdrt_val_to_f64(g_jdrt_handle, bits) : 0.0;
    if (!jd_is_f64_tag(t)) return 0.0;
    union { double d; int64_t i; } u; u.i = bits; return u.d;
}

// A comparison where an array hides behind one of the tags: it answers a
// truth value per element, so the caller needs the kind of the answer too.
// Anything else falls through to the three-way compare above, which the
// caller turns into a single truth value.
int64_t jdb_dyn_cmp_arr(int64_t a, int32_t ta, int64_t b, int32_t tb,
                        int32_t op, int32_t* out_tag) {
    bool a_arr = (ta == JD_TAG_ARR), b_arr = (tb == JD_TAG_ARR);
    if (a_arr || b_arr) {
        if (out_tag) *out_tag = JD_TAG_ARR;
        // A VM value beside the array takes part as the text or the number
        // it holds.
        std::string vm_text;
        auto resolve = [&](int64_t& bits, int32_t& t) {
            if (t != JD_TAG_VM_HANDLE || !g_jdrt_handle) return;
            if (jdrt_val_kind(g_jdrt_handle, bits) == 3) {
                const char* s = jdrt_val_to_str(g_jdrt_handle, bits);
                vm_text = s ? s : "";
                if (s) jdrt_str_free((char*)s);
                bits = (int64_t)(intptr_t)vm_text.c_str();
                t = JD_TAG_STR;
            } else {
                double d = jdrt_val_to_f64(g_jdrt_handle, bits);
                memcpy(&bits, &d, sizeof d);
                t = JD_TAG_F64;
            }
        };
        if (!a_arr) resolve(a, ta);
        if (!b_arr) resolve(b, tb);
        JdbArray* out = nullptr;
        if (a_arr && b_arr)
            out = jdb_array_cmp_arr((JdbArray*)(intptr_t)a, (JdbArray*)(intptr_t)b, op);
        else if (a_arr && tb == JD_TAG_STR)
            out = jdb_array_cmp_scalar_str((JdbArray*)(intptr_t)a, (const char*)(intptr_t)b, op);
        else if (b_arr && ta == JD_TAG_STR)
            out = jdb_array_cmp_scalar_str((JdbArray*)(intptr_t)b, (const char*)(intptr_t)a,
                                           jdb_cmp_op_flipped(op));
        else if (a_arr)
            out = jdb_array_cmp_scalar((JdbArray*)(intptr_t)a, dyn_num(b, tb), op);
        else
            out = jdb_array_cmp_scalar((JdbArray*)(intptr_t)b, dyn_num(a, ta),
                                       jdb_cmp_op_flipped(op));
        return (int64_t)(intptr_t)out;
    }
    if (out_tag) *out_tag = JD_TAG_BOOL;
    // = and <> with NONE: equal only when both are NONE (the caller reads the
    // answer as an ordering, 0 for equal).
    if ((op == 0 || op == 1) && (ta == JD_TAG_NONE || tb == JD_TAG_NONE))
        return (ta == JD_TAG_NONE && tb == JD_TAG_NONE) ? 0 : 1;
    return jdb_dyn_cmp(a, ta, b, tb);
}

// Arithmetic where both operands only name their kind when they run - two
// map values, two cells of a mixed array. An array on either side decides
// element-wise or array-with-a-scalar; a string answers what the
// interpreter's string operators answer (join, removal, repetition,
// slicing); anything else is a number. The caller reads the kind of the
// answer from out_tag.
int64_t jdb_dyn_arith(int64_t a, int32_t ta, int64_t b, int32_t tb,
                      int32_t op, int32_t* out_tag) {
    // A VM array joined with a text answers the array of joined cells, as a
    // native array does.
    if (op == 0 && ((ta == JD_TAG_VM_HANDLE && tb == JD_TAG_STR) ||
                    (tb == JD_TAG_VM_HANDLE && ta == JD_TAG_STR))) {
        bool left = ta == JD_TAG_VM_HANDLE;
        JdbArray* joined = vm_array_str_concat(left ? a : b,
            (const char*)(intptr_t)(left ? b : a), left ? 0 : 1);
        if (joined) {
            if (out_tag) *out_tag = JD_TAG_ARR;
            return (int64_t)(intptr_t)joined;
        }
    }
    // A VM value (a map field read through the bridge) takes part as the
    // text or the number it holds.
    std::string vm_text[2];
    auto resolve = [&](int64_t& bits, int32_t& t, int side) {
        if (t != JD_TAG_VM_HANDLE || !g_jdrt_handle) return;
        if (jdrt_val_kind(g_jdrt_handle, bits) == 3) {
            const char* s = jdrt_val_to_str(g_jdrt_handle, bits);
            vm_text[side] = s ? s : "";
            if (s) jdrt_str_free((char*)s);
            bits = (int64_t)(intptr_t)vm_text[side].c_str();
            t = JD_TAG_STR;
        } else {
            double d = jdrt_val_to_f64(g_jdrt_handle, bits);
            memcpy(&bits, &d, sizeof d);
            t = JD_TAG_F64;
        }
    };
    resolve(a, ta, 0);
    resolve(b, tb, 1);
    bool a_arr = (ta == JD_TAG_ARR), b_arr = (tb == JD_TAG_ARR);
    if (a_arr || b_arr) {
        if (out_tag) *out_tag = JD_TAG_ARR;
        JdbArray* out = nullptr;
        if (a_arr && b_arr)
            out = jdb_array_binop((JdbArray*)(intptr_t)a, (JdbArray*)(intptr_t)b, op);
        else if (a_arr && tb == JD_TAG_STR && op == 0)
            out = jdb_array_str_concat((JdbArray*)(intptr_t)a, (const char*)(intptr_t)b, 0);
        else if (b_arr && ta == JD_TAG_STR && op == 0)
            out = jdb_array_str_concat((JdbArray*)(intptr_t)b, (const char*)(intptr_t)a, 1);
        else if (a_arr)
            out = jdb_array_scalar_op((JdbArray*)(intptr_t)a, dyn_num(b, tb), op, 0);
        else
            out = jdb_array_scalar_op((JdbArray*)(intptr_t)b, dyn_num(a, ta), op, 1);
        return (int64_t)(intptr_t)out;
    }
    if (ta == JD_TAG_STR || tb == JD_TAG_STR) {
        bool sa = ta == JD_TAG_STR, sb = tb == JD_TAG_STR;
        auto text_of = [](int64_t bits, int32_t t) -> std::string {
            if (t == JD_TAG_STR) {
                jdb_text::View v = text_in((const char*)(intptr_t)bits);
                return std::string(v.p ? v.p : "", v.n);
            }
            return cell_text(dyn_num(bits, t), JD_TAG_F64);
        };
        std::string out;
        try {
            if (op == 1 && sa && sb)
                out = jdb_text::remove_all(text_in((const char*)(intptr_t)a),
                                           text_in((const char*)(intptr_t)b));
            else if (op == 2)
                out = sa ? jdb_text::repeat(text_in((const char*)(intptr_t)a),
                                            sb ? 0 : (int64_t)dyn_num(b, tb))
                         : jdb_text::repeat(text_in((const char*)(intptr_t)b), (int64_t)dyn_num(a, ta));
            else if (op == 3 && sa != sb)
                out = sa ? jdb_text::slice(text_in((const char*)(intptr_t)a), (int64_t)dyn_num(b, tb), false)
                         : jdb_text::slice(text_in((const char*)(intptr_t)b), (int64_t)dyn_num(a, ta), true);
            else if (op == 3)
                jdb_err_set("/: a text cannot be divided by a text; SPLIT cuts a text at a delimiter", 1);
            else
                out = text_of(a, ta) + text_of(b, tb);
        } catch (...) {
            jdb_err_set("out of memory for a string this size", 1);
            out.clear();
        }
        if (out_tag) *out_tag = JD_TAG_STR;
        return (int64_t)(intptr_t)text_out(out);
    }
    // Two integers stay an integer under + - *, as in the interpreter, until
    // the result leaves the INT64 range.
    if (ta == JD_TAG_I64 && tb == JD_TAG_I64 && op >= 0 && op <= 2) {
        uint64_t ua = (uint64_t)a, ub = (uint64_t)b;
        int64_t r = (int64_t)(op == 0 ? ua + ub : op == 1 ? ua - ub : ua * ub);
        bool ovf;
        if (op == 0)      ovf = ((a ^ r) & (b ^ r)) < 0;
        else if (op == 1) ovf = ((a ^ b) & (a ^ r)) < 0;
        else              ovf = (a == -1 && b == INT64_MIN) || (a != 0 && r / a != b);
        if (!ovf) {
            if (out_tag) *out_tag = JD_TAG_I64;
            return r;
        }
    }
    // The bitwise operators, the shifts, MOD and \ on two whole numbers are
    // whole-number arithmetic, exact past 2^53.
    if ((ta == JD_TAG_I64 || ta == JD_TAG_BOOL) && (tb == JD_TAG_I64 || tb == JD_TAG_BOOL) &&
        op >= 4 && op <= 11 && op != 10) {
        if (out_tag) *out_tag = JD_TAG_I64;
        switch (op) {
            case 4: return a & b;
            case 5: return a | b;
            case 6: return a ^ b;
            case 7: return jdb_num::shift_left(a, b);
            case 8: return jdb_num::shift_right(a, b);
            case 9:
                if (b == 0) { jdb_err_set("Division by zero", 1); return 0; }
                return jdb_num::int_mod(a, b);
            default:
                if (b == 0) { jdb_err_set("Division by zero", 1); return 0; }
                // The smallest integer by -1 spills to the DOUBLE 2^63, as + - * do.
                if (a == INT64_MIN && b == -1) {
                    if (out_tag) *out_tag = JD_TAG_F64;
                    union { double d; int64_t i; } q; q.d = 9223372036854775808.0; return q.i;
                }
                return jdb_num::int_div(a, b);
        }
    }
    if (out_tag) *out_tag = JD_TAG_F64;
    double x = dyn_num(a, ta), y = dyn_num(b, tb), r = 0.0;
    // Seconds added to a date or taken from one leave a date, as the VM's
    // jdb_date_arith; the difference of two dates is a number of seconds.
    if (out_tag && ((op == 0 && (ta == JD_TAG_DATE) != (tb == JD_TAG_DATE)) ||
                    (op == 1 && ta == JD_TAG_DATE && tb != JD_TAG_DATE)))
        *out_tag = JD_TAG_DATE;
    switch (op) {
        case 0: r = x + y; break;
        case 1: r = x - y; break;
        case 2: r = x * y; break;
        case 3:
            if (y == 0.0) { jdb_err_set("Division by zero", 12); r = 0.0; }
            else r = x / y;
            break;
        case 10: r = std::pow(x, y); break;
        case 9:
            // MOD on numbers that are not both whole keeps the fraction.
            if (y == 0.0) { jdb_err_set("Division by zero", 1); r = 0.0; }
            else r = std::fmod(x, y);
            break;
        default:
            // Bitwise, shifts, MOD and integer division answer a whole number.
            if (op >= 4 && op <= 11) {
                if (op == 11 && y == 0.0) {
                    jdb_err_set("Division by zero", 1);
                    if (out_tag) *out_tag = JD_TAG_I64;
                    return 0;
                }
                if (out_tag) *out_tag = JD_TAG_I64;
                return to_i64(scalar_op(x, y, op));
            }
            r = 0.0;
            break;
    }
    union { double d; int64_t i; } u; u.d = r; return u.i;
}

// An operand of a bitwise operator whose kind is known only now: a text, or
// a VM value that holds one, raises under the operator's name.
void jdb_bit_operand(int64_t bits, int32_t tag, const char* op_name) {
    bool text = tag == JD_TAG_STR ||
                (tag == JD_TAG_VM_HANDLE && g_jdrt_handle && jdrt_val_kind(g_jdrt_handle, bits) == 3);
    if (!text) return;
    try {
        jdb_err_set((std::string(op_name ? op_name : "") + jdb_num::BIT_TEXT_OPERAND).c_str(), 1);
    } catch (...) {
        jdb_err_set("a bitwise operator met a text", 1);
    }
}

// The truth of a value whose kind is known only now, as the interpreter
// reads it: a string is true when it is not empty, an array when every cell
// is, a map never, a number when it is not 0.
int64_t jdb_dyn_truth(int64_t bits, int32_t tag) {
    if (tag == JD_TAG_STR) {
        const char* s = (const char*)(intptr_t)bits;
        return s && text_in(s).n > 0;
    }
    if (tag == JD_TAG_ARR) {
        JdbArray* a = (JdbArray*)(intptr_t)bits;
        return a && a->length > 0 && jdb_array_all(a);
    }
    if (tag == JD_TAG_VM_HANDLE)
        return g_jdrt_handle ? jdrt_val_truth(g_jdrt_handle, bits) : 0;
    if (tag == JD_TAG_NATIVE_MAP || tag == JD_TAG_NONE) return 0;
    return dyn_num(bits, tag) != 0.0;
}

// AND (op 2), OR (op 3) and NOT (op 4, b unused) where an operand only names
// its kind when it runs: an array on either side makes it cell by cell,
// anything else answers one truth value. The caller reads the kind of the
// answer from out_tag.
int64_t jdb_dyn_logic(int64_t a, int32_t ta, int64_t b, int32_t tb,
                      int32_t op, int32_t* out_tag) {
    if (op == 4) {
        if (ta == JD_TAG_ARR) {
            if (out_tag) *out_tag = JD_TAG_ARR;
            return (int64_t)(intptr_t)jdb_array_cmp_scalar((JdbArray*)(intptr_t)a, 0.0, 0);
        }
        if (out_tag) *out_tag = JD_TAG_BOOL;
        return jdb_dyn_truth(a, ta) ? 0 : 1;
    }
    auto scalar = [](int64_t bits, int32_t t) -> double {
        return t == JD_TAG_STR ? (double)jdb_dyn_truth(bits, t) : dyn_num(bits, t);
    };
    if (ta == JD_TAG_ARR && tb == JD_TAG_ARR) {
        if (out_tag) *out_tag = JD_TAG_ARR;
        return (int64_t)(intptr_t)jdb_array_cmp_arr((JdbArray*)(intptr_t)a, (JdbArray*)(intptr_t)b, op);
    }
    if (ta == JD_TAG_ARR || tb == JD_TAG_ARR) {
        if (out_tag) *out_tag = JD_TAG_ARR;
        JdbArray* arr = (JdbArray*)(intptr_t)(ta == JD_TAG_ARR ? a : b);
        double s = ta == JD_TAG_ARR ? scalar(b, tb) : scalar(a, ta);
        return (int64_t)(intptr_t)jdb_array_cmp_scalar(arr, s, op);
    }
    if (out_tag) *out_tag = JD_TAG_BOOL;
    bool x = jdb_dyn_truth(a, ta) != 0, y = jdb_dyn_truth(b, tb) != 0;
    return op == 2 ? (x && y) : (x || y);
}

int64_t jdb_str_cmp(const char* a, const char* b) {
    if (a == b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    return jdb_text::compare(text_in(a), text_in(b));
}

char* jdb_ltrim(const char* s) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::ltrim(text_in(s)));
    }, [] { return _strdup(""); });
}

char* jdb_rtrim(const char* s) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::rtrim(text_in(s)));
    }, [] { return _strdup(""); });
}

int64_t jdb_startswith(const char* s, const char* prefix) {
    if (!s || !prefix) return 0;
    return jdb_text::starts_with(text_in(s), text_in(prefix)) ? 1 : 0;
}

int64_t jdb_endswith(const char* s, const char* suffix) {
    if (!s || !suffix) return 0;
    return jdb_text::ends_with(text_in(s), text_in(suffix)) ? 1 : 0;
}

char* jdb_hex(int64_t val) {
    char buf[32];
    jdb_num::format_hex(buf, sizeof(buf), val);
    return _strdup(buf);
}

char* jdb_bin(int64_t val) {
    char buf[72];
    jdb_num::format_bin(buf, sizeof(buf), val);
    return _strdup(buf);
}

char* jdb_oct(int64_t val) {
    char buf[32];
    jdb_num::format_oct(buf, sizeof(buf), val);
    return _strdup(buf);
}

char* jdb_join_arr(JdbArray* arr, const char* delim) {
    return jdb_guard([&]() -> char* {
        if (!arr || arr->length == 0) return _strdup("");
        try {
            jdb_text::View d = text_in(delim);
            std::string out;
            for (int64_t i = 0; i < arr->length; i++) {
                if (i > 0 && d.n) out.append(d.p, d.n);
                if (cell_kind(arr, i) == JD_TAG_STR) {
                    jdb_text::View s = text_in(decode_str(arr->data[i]));
                    if (s.n) out.append(s.p, s.n);
                } else {
                    out += cell_string_form(arr, i);
                }
            }
            return text_out(out);
        } catch (...) {
            jdb_err_set("JOIN: out of memory for a text this size", 1);
            return _strdup("");
        }
    }, [] { return _strdup(""); });
}

// SPLIT answers an array of strings, one per part between the delimiters.
JdbArray* jdb_split(const char* src, const char* delim) {
    return jdb_guard([&]() -> JdbArray* {
        if (!src || !delim) return jdb_array_new(0);
        std::vector<std::string> parts;
        jdb_text::split(text_in(src), text_in(delim), [&](std::string p) { parts.push_back(std::move(p)); });
        auto* arr = jdb_array_new((int64_t)parts.size());
        for (size_t i = 0; i < parts.size(); i++) {
            intptr_t ptr = (intptr_t)text_out(parts[i]);
            memcpy(&arr->data[i], &ptr, sizeof(double));
        }
        arr->flags |= 3;  // bit 0 (ptr) + bit 1 (string elems): PRINT + INDEX dispatch
        return arr;
    }, [] { return jdb_array_new(0); });
}

char* jdb_insert_str(const char* target, const char* insert, int64_t pos) {
    return jdb_guard([&]() -> char* {
        return jdb_guard([&]() -> char* {
            if (!target) return _strdup(insert ? insert : "");
            if (!insert) return _strdup(target);
            return text_out(jdb_text::insert(text_in(target), text_in(insert), pos));
        }, [] { return _strdup(""); });
    }, [] { return _strdup(""); });
}

// ── File I/O ────────────────────────────────────────────────

// A directory opens and reads as nothing where fopen accepts one, so the
// readers below ask instead of answering an empty file.
static bool jdb_path_is_directory(const char* path) { return path && jdb_path::is_dir(path); }

static void txtreader_failed(const char* path) {
    std::string msg = "TXTREADER$: Cannot open file: ";
    msg += path ? path : "";
    if (jdb_path_is_directory(path)) msg += " is a directory";
    jdb_err_set(msg.c_str(), 99);
}

static void txtwriter_failed(const char* path) {
    std::string msg = "TXTWRITER: Cannot write file: ";
    msg += path ? path : "";
    jdb_err_set(msg.c_str(), 1);
}

static void txt_unknown_encoding(const char* who, const std::string& enc) {
    std::string msg = std::string(who) + ": unknown encoding: " + enc;
    jdb_err_set(msg.c_str(), 1);
}

char* jdb_txtreader(const char* path) {
    FILE* f = path ? fopen(path, "rb") : nullptr;
    if (!f || jdb_path_is_directory(path)) {
        if (f) fclose(f);
        // A path that cannot be opened - a directory, a missing file - is an
        // error, the way the interpreter has it. Answering an empty string
        // made a typo look like an empty file.
        txtreader_failed(path);
        return _strdup("");
    }
    // Stream to EOF rather than sizing via ftell: /proc and /sys pseudo-files
    // report length 0, so a size-based read would return an empty string.
    std::string raw;
    char buf[65536];
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), f)) > 0) raw.append(buf, got);
    fclose(f);
    // Auto-detect UTF-16 (BOM or NUL pattern) and decode to UTF-8 so the
    // resulting C-string isn't truncated at the first interior NUL byte.
    try {
        std::string out = jdb_enc::decode_to_utf8(raw, "");
        return text_out(out);
    } catch (...) {
        return text_out(raw);
    }
}

// Writes the text with its full byte length; a file that cannot be opened
// or cannot take all of it is an error, as in the interpreter.
static void txt_write(const char* path, const char* content, const char* mode) {
    FILE* f = path ? fopen(path, mode) : nullptr;
    if (!f) {
        txtwriter_failed(path);
        return;
    }
    jdb_text::View s = text_in(content);
    bool stored = !s.n || fwrite(s.p, 1, s.n, f) == s.n;
    if (fclose(f) != 0) stored = false;
    if (!stored) txtwriter_failed(path);
}

void jdb_txtwriter(const char* path, const char* content) {
    jdb_guard_void([&] { txt_write(path, content, "wb"); });
}

void jdb_txtwriter_append(const char* path, const char* content) {
    jdb_guard_void([&] { txt_write(path, content, "ab"); });
}

// 3-arg form used by TXTWRITER with optional append flag - bridges
// the codegen-default of padding the 3rd i64 arg with 0 to no-append.
void jdb_txtwriter3(const char* path, const char* content, int64_t append) {
    if (append) jdb_txtwriter_append(path, content);
    else        jdb_txtwriter(path, content);
}

// 2-arg TXTREADER$ with codepage - decodes file bytes (in `encoding`) to UTF-8
// for the jdBasic string. encoding=NULL or "" means byte-pass-through (same as
// the 1-arg jdb_txtreader). On Windows the conversion goes via UTF-16; other
// platforms only support pass-through.
char* jdb_txtreader_enc(const char* path, const char* encoding) {
    FILE* f = path ? fopen(path, "rb") : nullptr;
    if (!f || jdb_path_is_directory(path)) {
        if (f) fclose(f);
        // A path that cannot be opened - a directory, a missing file - is an
        // error, the way the interpreter has it. Answering an empty string
        // made a typo look like an empty file.
        txtreader_failed(path);
        return _strdup("");
    }
    // Stream to EOF (see jdb_txtreader) so /proc and /sys files read fully.
    std::string raw;
    char buf[65536];
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), f)) > 0) raw.append(buf, got);
    fclose(f);
    std::string enc = text_in(encoding).str();
    if (jdb_enc::codepage_id(enc) == -1) {
        txt_unknown_encoding("TXTREADER$", enc);
        return _strdup("");
    }
    try {
        std::string out = jdb_enc::decode_to_utf8(raw, enc);
        return text_out(out);
    } catch (...) {
        // Fall back to pass-through on conversion error so the script can
        // recover; the (corrupt-on-bad-bytes) data is still readable.
        return text_out(raw);
    }
}

// 4-arg TXTWRITER with codepage - encodes UTF-8 jdBasic string to `encoding`
// bytes before writing. encoding=NULL or "" means byte-pass-through.
void jdb_txtwriter_enc(const char* path, const char* content, int64_t append,
                       const char* encoding) {
    std::string in = text_in(content).str();
    std::string enc = text_in(encoding).str();
    if (jdb_enc::codepage_id(enc) == -1) {
        txt_unknown_encoding("TXTWRITER", enc);
        return;
    }
    std::string out;
    try {
        out = jdb_enc::encode_from_utf8(in, enc, !append || !jdb_enc::file_has_bytes(path ? path : ""));
    } catch (const std::exception&) {
        out = in;
    }
    FILE* f = path ? fopen(path, append ? "ab" : "wb") : nullptr;
    if (!f) {
        txtwriter_failed(path);
        return;
    }
    bool stored = out.empty() || fwrite(out.data(), 1, out.size(), f) == out.size();
    if (fclose(f) != 0) stored = false;
    if (!stored) txtwriter_failed(path);
}

char* jdb_pwd() {
    char buf[4096];
#ifdef _WIN32
    DWORD n = GetCurrentDirectoryA(sizeof(buf), buf);
    if (n == 0 || n >= sizeof(buf)) buf[0] = 0;
#else
    if (!getcwd(buf, sizeof(buf))) buf[0] = 0;
#endif
    return _strdup(buf);
}

// Return the resulting current directory as a fresh string. The parser
// wraps `CD "..."` in a PRINT to show the path; matching that contract.
char* jdb_cd(const char* path) {
    // No argument answers the current directory; an argument that is empty is
    // a path the caller worked out wrongly, and answering the current
    // directory for it hides that. The interpreter raises, so this does too.
    if (path && !*path) {
        jdb_err_set("CD: empty path", 1);
        return _strdup("");
    }
#ifdef _WIN32
    if (path && *path) {
        if (!SetCurrentDirectoryA(path)) {
            jdb_err_set((std::string("Cannot change to directory: ") + path).c_str(), 1);
        }
    }
    char buf[MAX_PATH];
    DWORD n = GetCurrentDirectoryA(MAX_PATH, buf);
    return _strdup(n > 0 && n < MAX_PATH ? buf : "");
#else
    if (path && *path) {
        if (chdir(path) != 0) {
            jdb_err_set((std::string("Cannot change to directory: ") + path).c_str(), 1);
        }
    }
    char buf[4096];
    if (!getcwd(buf, sizeof(buf))) buf[0] = 0;
    return strdup(buf);
#endif
}

// Creates every missing parent too, like mkdir -p.
void jdb_mkdir_native(const char* path) {
    if (!path) path = "";
    std::string full(path), part;
    for (size_t i = 0; i <= full.size(); i++) {
        bool sep = i == full.size() || full[i] == '/' || full[i] == '\\';
        if (sep && !part.empty() && !(part.size() == 2 && part[1] == ':')) {
#ifdef _WIN32
            CreateDirectoryA(part.c_str(), NULL);
#else
            mkdir(part.c_str(), 0755);
#endif
        }
        if (i < full.size()) part += full[i];
    }
    struct stat st;
    if (stat(full.c_str(), &st) != 0 || !(st.st_mode & S_IFDIR)) {
        std::string msg = "MKDIR: Cannot create directory: " + full;
        jdb_err_set(msg.c_str(), 1);
    }
}

void jdb_kill(const char* path) {
    std::string why = jdb_path::remove_file(path ? path : "");
    if (!why.empty()) {
        std::string msg = std::string("KILL: Cannot delete ") + (path ? path : "") + ": " + why;
        jdb_err_set(msg.c_str(), 1);
    }
}

// ── Date/Time ───────────────────────────────────────────────
// A native date is an ISO timestamp in local time, or epoch seconds where
// it came through the VM bridge; the calendar itself is jdb_cal.

static char* iso_dup(const jdb_cal::Civil& c, bool with_time) {
    char buf[32];
    jdb_cal::format_iso(buf, sizeof(buf), c, with_time);
    return _strdup(buf);
}

double jdb_now_epoch() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// NOW as the ISO timestamp CVDATE answers.
char* jdb_now() {
    return iso_dup(jdb_cal::civil_local(jdb_now_epoch()), true);
}

char* jdb_date_str(double epoch) {
    return iso_dup(jdb_cal::civil_local(epoch), false);
}

char* jdb_time_str(double epoch) {
    char buf[32];
    jdb_cal::format_time(buf, sizeof(buf), jdb_cal::civil_local(epoch));
    return _strdup(buf);
}

// The parts of an instant's local wall clock.
int64_t jdb_year(double epoch)    { return jdb_cal::civil_local(epoch).y; }
int64_t jdb_month(double epoch)   { return jdb_cal::civil_local(epoch).mo; }
int64_t jdb_day(double epoch)     { return jdb_cal::civil_local(epoch).d; }
int64_t jdb_hour(double epoch)    { return jdb_cal::civil_local(epoch).h; }
int64_t jdb_minute(double epoch)  { return jdb_cal::civil_local(epoch).mi; }
int64_t jdb_second(double epoch)  { return jdb_cal::civil_local(epoch).se; }
int64_t jdb_weekday(double epoch) { return jdb_cal::civil_local(epoch).wd; }

// The parts of date text in a form CVDATE takes, as written; all 0 for text
// that is none.
static jdb_cal::Civil iso_parts(const char* s) {
    jdb_cal::Civil c;
    if (!jdb_cal::parse_iso(s, c) && !jdb_cal::parse_text(s, c)) c = jdb_cal::Civil{0, 0, 0, 0, 0, 0, 0};
    return c;
}
int64_t jdb_year_str(const char* s)   { return iso_parts(s).y; }
int64_t jdb_month_str(const char* s)  { return iso_parts(s).mo; }
int64_t jdb_day_str(const char* s)    { return iso_parts(s).d; }
int64_t jdb_hour_str(const char* s)   { return iso_parts(s).h; }
int64_t jdb_minute_str(const char* s) { return iso_parts(s).mi; }
int64_t jdb_second_str(const char* s) { return iso_parts(s).se; }

// FORMAT_DATE of an ISO timestamp read as a local wall clock, shown in the
// machine's zone, or in the zone tz_hours east of UTC when tz_hours is a
// number. A null or empty format is the standard timestamp.
char* jdb_format_date(const char* date_str, const char* fmt, double tz_hours) {
    jdb_cal::Civil c;
    if (!jdb_cal::parse_iso(date_str, c)) return _strdup("");
    char buf[256];
    if (jdb_cal::format_at(buf, sizeof(buf), fmt, jdb_cal::local_to_epoch(c), tz_hours == tz_hours, tz_hours) < 0)
        jdb_err_set("FORMAT_DATE: the format has an unknown conversion, or the year cannot be shown", 24);
    return _strdup(buf);
}

// FORMAT_DATE of an epoch rather than a timestamp: a date that came
// through the bridge inside an array is a number on this side.
char* jdb_format_date_num(double epoch, const char* fmt, double tz_hours) {
    // A date that was declared and never set has no text.
    if (epoch != epoch) return _strdup("");
    char buf[256];
    if (jdb_cal::format_at(buf, sizeof(buf), fmt, epoch, tz_hours == tz_hours, tz_hours) < 0)
        jdb_err_set("FORMAT_DATE: the format has an unknown conversion, or the year cannot be shown", 24);
    return _strdup(buf);
}

// ── System ──────────────────────────────────────────────────

char* jdb_getenv(const char* name) {
    const char* val = getenv(name);
    return _strdup(val ? val : "");
}

void jdb_setenv(const char* name, const char* val) {
    if (!name) return;
#ifdef _WIN32
    _putenv_s(name, val ? val : "");
    SetEnvironmentVariableA(name, (val && *val) ? val : NULL);
#else
    if (val && *val) setenv(name, val, 1);
    else unsetenv(name);
#endif
}

char* jdb_mktemp(const char* prefix) {
    const char* pfx = (prefix && *prefix) ? prefix : "jdb";
#ifdef _WIN32
    char tmp[MAX_PATH];
    DWORD n = GetTempPathA(MAX_PATH, tmp);
    if (n == 0) tmp[0] = '\0';
    char name[MAX_PATH];
    // A nonzero number makes GetTempFileNameA only build the name, so no
    // file is made. The number counts up within the process, so two calls
    // never answer the same path; a name another process holds is skipped.
    static std::atomic<unsigned> next{(unsigned)(GetTickCount() ^ (GetCurrentProcessId() << 7))};
    for (int tries = 0; tries < 65536; tries++) {
        UINT unique = next.fetch_add(1) & 0xFFFF;
        if (unique == 0) continue;
        if (!GetTempFileNameA(tmp, pfx, unique, name)) break;
        if (GetFileAttributesA(name) == INVALID_FILE_ATTRIBUTES) return _strdup(name);
    }
    return _strdup("");
#else
    const char* tmp = getenv("TMPDIR");
    if (!tmp) tmp = "/tmp";
    size_t cap = strlen(tmp) + 1 + strlen(pfx) + 7;
    char* tmpl = (char*)malloc(cap);
    snprintf(tmpl, cap, "%s/%sXXXXXX", tmp, pfx);
    int fd = mkstemp(tmpl);
    if (fd < 0) { free(tmpl); return _strdup(""); }
    close(fd); unlink(tmpl);
    return tmpl;
#endif
}

void jdb_rmdir(const char* path) {
    if (!path) return;
#ifdef _WIN32
    RemoveDirectoryA(path);
#else
    rmdir(path);
#endif
}

// ── File metadata ───────────────────────────────────────────
int64_t jdb_file_exists(const char* path) { return path && jdb_path::exists(path) ? 1 : 0; }
int64_t jdb_file_size(const char* path) { return path ? jdb_path::size(path) : -1; }
int64_t jdb_file_isdir(const char* path) { return path && jdb_path::is_dir(path) ? 1 : 0; }

// ── Path helpers ────────────────────────────────────────────
char* jdb_path_dirname(const char* p) { return p ? text_out(jdb_path::dirname(p)) : _strdup(""); }
char* jdb_path_normalize(const char* p) { return p ? text_out(jdb_path::normalize(p)) : _strdup(""); }

// ── Bit rotation ────────────────────────────────────────────
// A width other than 8, 16, 32 or 64 rotates within 64 bits.
int64_t jdb_rotl(int64_t x, int64_t n, int64_t bits) {
    int w = jdb_num::rotation_width_ok((int)bits) ? (int)bits : 64;
    return (int64_t)jdb_num::rotl((uint64_t)x, n, w);
}
int64_t jdb_rotr(int64_t x, int64_t n, int64_t bits) {
    int w = jdb_num::rotation_width_ok((int)bits) ? (int)bits : 64;
    return (int64_t)jdb_num::rotr((uint64_t)x, n, w);
}
// 2-arg forms used by native codegen (implicit 64-bit width).
int64_t jdb_rotl2(int64_t x, int64_t n) { return jdb_rotl(x, n, 64); }
int64_t jdb_rotr2(int64_t x, int64_t n) { return jdb_rotr(x, n, 64); }

// ── Math (GCD/LCM) - binary; variadic is expanded by codegen ─
int64_t jdb_gcd(int64_t a, int64_t b) { return jdb_num::gcd(a, b); }
int64_t jdb_lcm(int64_t a, int64_t b) { return jdb_num::lcm(a, b); }

// ── String padding ──────────────────────────────────────────
char* jdb_lpad(const char* s, int64_t n, const char* pad) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::lpad(text_in(s), n, text_in(pad)));
    }, [] { return _strdup(""); });
}
char* jdb_rpad(const char* s, int64_t n, const char* pad) {
    return jdb_guard([&]() -> char* {
        return text_out(jdb_text::rpad(text_in(s), n, text_in(pad)));
    }, [] { return _strdup(""); });
}
// 2-arg forms used by native codegen (default pad = " ").
char* jdb_lpad2(const char* s, int64_t n) { return jdb_lpad(s, n, " "); }
char* jdb_rpad2(const char* s, int64_t n) { return jdb_rpad(s, n, " "); }

// IIF (inline if): returns a or b based on condition
double jdb_iif(int64_t cond, double a, double b) {
    return cond ? a : b;
}

// The native array model for IIF over an array condition: like RtShape, but
// a cell carries its kind, so a text, a map or a handle keeps it in the
// answer. A text is the answer's own copy; a level stays untagged while its
// cells are all numbers, all texts or rows and numbers.
struct RtCell { double v = 0.0; int kind = JD_TAG_F64; };
struct RtPick {
    using Arr = JdbArray*;
    using Val = RtCell;
    static int64_t len(JdbArray* a) { return a ? a->length : 0; }
    static bool is_row(JdbArray* a, int64_t i) { return a && ::cell_is_arr(a, i); }
    static JdbArray* row(JdbArray* a, int64_t i) { return decode_inner(a->data[i]); }
    static RtCell cell(JdbArray* a, int64_t i) { return { a->data[i], cell_kind(a, i) }; }
    static JdbArray* make(int64_t n) {
        JdbArray* a = jdb_array_new(n);
        g_iif_built.insert(a);
        return a;
    }
    // The cells are written in order: the array-wide bits speak for all of
    // them while every cell so far is of one kind, a cell of another kind
    // gives the array a tag per cell. The cells before i take the kind the
    // bits name; the ones after it are not written yet.
    static void tag_so_far(JdbArray* a, int64_t i) {
        if (arr_tagged(a)) return;
        int8_t k = (a->flags & 2) ? JD_TAG_STR : (a->flags & 1) ? JD_TAG_ARR : JD_TAG_F64;
        int64_t cap = a->capacity > a->length ? a->capacity : a->length;
        int8_t* tags = (int8_t*)malloc((size_t)(cap > 0 ? cap : 1));
        if (!tags) return;
        memset(tags, JD_TAG_F64, (size_t)(cap > 0 ? cap : 1));
        memset(tags, k, (size_t)i);
        free(a->elem_tags);
        a->elem_tags = tags;
        a->flags |= 8;
    }
    static void put_row(JdbArray* a, int64_t i, JdbArray* r) {
        if (!arr_tagged(a) && !(a->flags & 2) && (i == 0 || (a->flags & 1))) {
            a->data[i] = encode_inner(r);
            a->flags |= 1;
        } else {
            tag_so_far(a, i);
            put_kind(a, i, encode_inner(r), JD_TAG_ARR);
        }
    }
    static void put(JdbArray* a, int64_t i, const RtCell& c) {
        bool plain = !arr_tagged(a);
        if (c.kind == JD_TAG_F64 && plain && !(a->flags & 3)) { a->data[i] = c.v; return; }
        double v = c.v;
        if (c.kind == JD_TAG_STR) {
            char* s = jdb_str_dup_binary(decode_str(c.v));
            memcpy(&v, &s, sizeof(double));
            if (plain && (i == 0 ? !(a->flags & 1) : (a->flags & 3) == 3)) {
                a->data[i] = v;
                a->flags |= 3;
                return;
            }
        }
        tag_so_far(a, i);
        put_kind(a, i, keep_vm_handle(v, c.kind), c.kind);
    }
};

// IIF over an array condition picks cell by cell, into nested rows as well;
// a branch that is an array gives its own cell (its rows for a nested
// condition), a number or a text is the same in every cell. The branches
// arrive as bits with their kind, since an array or a text is a pointer.
JdbArray* jdb_array_iif(JdbArray* cond, int64_t a, int32_t a_tag, int64_t b, int32_t b_tag) {
    return jdb_guard([&]() -> JdbArray* {
        g_iif_built.clear();
        g_iif_answer = nullptr;
        g_iif_answer_gen = 0;
        if (!cond) return jdb_array_new(0);
        auto branch = [](int64_t bits, int32_t tag) -> jdb_shape::Branch<RtPick> {
            union { int64_t i; double d; } u; u.i = bits;
            if (tag == JD_TAG_ARR) return { true, (JdbArray*)(intptr_t)bits, RtCell() };
            if (tag == JD_TAG_I64) return { false, nullptr, { (double)bits, JD_TAG_F64 } };
            if (tag == JD_TAG_BOOL) return { false, nullptr, { bits ? 1.0 : 0.0, JD_TAG_BOOL } };
            return { false, nullptr, { u.d, tag } };
        };
        JdbArray* out = settle_kinds(jdb_shape::pick<RtPick>(cond, branch(a, a_tag), branch(b, b_tag),
            [](const RtCell& c) { return c.v != 0.0; }));
        g_iif_answer = out;
        return out;
    }, [] { return jdb_array_new(0); });
}

// ISNUM, ISSTR, ISARR - type checking (simplified for native)
int64_t jdb_isnum(double val) { (void)val; return 1; }
int64_t jdb_isstr(const char* val) { (void)val; return 1; }

// ── Codec ───────────────────────────────────────────────────

char* jdb_base64_encode(const char* input) {
    jdb_text::View s = text_in(input);
    try {
        return text_out(jdb_crypto::base64_encode(s.p, s.n));
    } catch (...) {
        jdb_err_set("CODEC.BASE64_ENCODE$: out of memory", 1);
        return _strdup("");
    }
}

char* jdb_base64_decode(const char* input) {
    jdb_text::View s = text_in(input);
    return jdb_guard([&]() -> char* {
        bool valid = true;
        std::string out = jdb_crypto::base64_decode(s.p, s.n, &valid);
        if (!valid) throw std::runtime_error("CODEC.BASE64_DECODE$: the text is not Base64");
        return text_out(out);
    }, [] { return _strdup(""); });
}

char* jdb_uuid() {
    uint8_t bytes[16];
    if (!jdb_crypto::random_bytes(bytes, sizeof(bytes))) {
        jdb_err_set("CODEC.UUID$: the system random source failed", 5);
        return _strdup("");
    }
    char buf[37];
    jdb_crypto::uuid4_format(bytes, buf);
    return _strdup(buf);
}

char* jdb_randombytes(int64_t n) {
    if (n < 0 || n > jdb_crypto::RANDOM_BYTES_MAX) {
        jdb_err_set("CODEC.RANDOMBYTES$: count must be between 0 and 1048576", 5);
        return _strdup("");
    }
    char* out = (char*)malloc((size_t)n + 1);
    if (!jdb_crypto::random_bytes((uint8_t*)out, (size_t)n)) {
        free(out);
        jdb_err_set("CODEC.RANDOMBYTES$: the system random source failed", 5);
        return _strdup("");
    }
    out[n] = '\0';
    if ((size_t)n != strlen(out)) jdrt_register_binary(out, n);
    return out;
}

// ── Date Helpers ────────────────────────────────────────────
// The text CDATE accepts, YYYY-MM-DD or DD.MM.YYYY with an optional time
// after a space or a T; raises CDATE's error for anything else.
static bool rt_parse_cdate_text(const char* datestr, jdb_cal::Civil& c) {
    if (jdb_cal::parse_text(datestr ? datestr : "", c)) return true;
    std::string msg = std::string("CDATE: \"") + (datestr ? datestr : "") +
        "\" is not a date; write YYYY-MM-DD or DD.MM.YYYY, with HH:MM:SS after a space if needed";
    jdb_err_set(msg.c_str(), 99);
    return false;
}

// CVDATE: the text as a normalized ISO timestamp.
char* jdb_cvdate(const char* datestr) {
    jdb_cal::Civil c;
    if (!rt_parse_cdate_text(datestr, c)) return _strdup("");
    return iso_dup(c, true);
}

// The unit letter of DATEADD or DATEDIFF; 0 after raising an error when
// part is not one of the letters in allowed.
static char rt_date_unit(const char* part, const char* allowed, const char* fn, const char* hint) {
    char p = jdb_cal::unit(part, allowed);
    if (p) return p;
    char msg[200];
    snprintf(msg, sizeof(msg), "%s: unknown unit \"%.40s\"; use %s", fn, part ? part : "", hint);
    jdb_err_set(msg, 1);
    return 0;
}

// ── Dates as epoch seconds (JD_TAG_DATE) ────────────────────
// The same operations over the representation the VM uses: seconds since
// 1970-01-01 UTC.

// CDATE text to epoch seconds; 0 after raising the error, as the string
// form answers "" after raising it.
double jdb_cvdate_to_num(const char* datestr) {
    jdb_cal::Civil c;
    jdb_cal::TextZone zone;
    if (jdb_cal::parse_text_zone(datestr ? datestr : "", c, zone) && zone.given)
        return jdb_cal::utc_to_epoch(c) - (double)zone.east_sec;
    if (!rt_parse_cdate_text(datestr, c)) return 0.0;
    return jdb_cal::local_to_epoch(c);
}

double jdb_dateadd_num(const char* part, double amount, double epoch) {
    char p = rt_date_unit(part, "YMWDHNS", "DATEADD", "Y, M, W, D, H, N or S");
    return p ? jdb_cal::date_add(p, amount, epoch) : epoch;
}

double jdb_datediff_num(const char* part, double epoch1, double epoch2) {
    char p = rt_date_unit(part, "DHNS", "DATEDIFF", "D, H, N or S");
    return p ? jdb_cal::date_diff(p, epoch1, epoch2) : 0;
}

// CVDATE of a number: epoch seconds as a local ISO timestamp.
char* jdb_cvdate_num(double epoch_secs) {
    return iso_dup(jdb_cal::civil_local(epoch_secs), true);
}

// CVDATE on an array - element-wise. Numeric elements use jdb_cvdate_num,
// existing string elements pass through jdb_cvdate. Returns a string-flagged
// JdbArray so existing print / index paths Just Work.
JdbArray* jdb_cvdate_arr(JdbArray* in) {
    if (!in) return jdb_array_new(0);
    auto* out = jdb_array_new(in->length);
    out->flags |= 3;  // marks element storage as string ptrs
    for (int64_t i = 0; i < in->length; i++) {
        char* s;
        if (cell_is_text(in, i)) {
            union { double d; int64_t i; } u; u.d = in->data[i];
            const char* in_s = (const char*)(intptr_t)u.i;
            s = jdb_cvdate(in_s);
        } else {
            s = jdb_cvdate_num(in->data[i]);
        }
        union { double d; int64_t i; } u; u.i = (int64_t)(intptr_t)s;
        out->data[i] = u.d;
    }
    return out;
}

// DATEADD over an ISO timestamp, answering one.
char* jdb_dateadd(const char* part, double amount, const char* date_str) {
    char p = rt_date_unit(part, "YMWDHNS", "DATEADD", "Y, M, W, D, H, N or S");
    jdb_cal::Civil c;
    if (!p || !jdb_cal::parse_iso(date_str, c)) return _strdup("");
    double epoch = jdb_cal::date_add(p, amount, jdb_cal::local_to_epoch(c));
    return iso_dup(jdb_cal::civil_local(epoch), true);
}

// DATEDIFF between two ISO timestamps.
double jdb_datediff(const char* part, const char* date1, const char* date2) {
    char p = rt_date_unit(part, "DHNS", "DATEDIFF", "D, H, N or S");
    jdb_cal::Civil c1, c2;
    if (!p || !jdb_cal::parse_iso(date1, c1) || !jdb_cal::parse_iso(date2, c2)) return 0;
    return jdb_cal::date_diff(p, jdb_cal::local_to_epoch(c1), jdb_cal::local_to_epoch(c2));
}

// Vectorised FORMAT_DATE: one format over an array of dates. Cells are ISO
// strings when the array carries them, epoch seconds when it came over the
// VM bridge. Answers a string-flagged array, as jdb_cvdate_arr does.
JdbArray* jdb_format_date_vec(JdbArray* dates, const char* fmt, double tz_hours) {
    if (!dates) return jdb_array_new(0);
    bool tagged = (dates->flags & 8) && dates->elem_tags;
    bool all_str = (dates->flags & 2) != 0;
    auto* r = jdb_array_new(dates->length);
    r->flags |= 3;
    for (int64_t i = 0; i < dates->length; i++) {
        char* out;
        if (tagged ? (dates->elem_tags[i] == JD_TAG_STR) : all_str) {
            union { double d; int64_t i; } u; u.d = dates->data[i];
            out = jdb_format_date((const char*)(intptr_t)u.i, fmt, tz_hours);
        } else {
            out = jdb_format_date_num(dates->data[i], fmt, tz_hours);
        }
        union { double d; int64_t i; } u; u.i = (int64_t)(intptr_t)out;
        r->data[i] = u.d;
    }
    return r;
}

// Vectorized DATEDIFF: scalar start, array of end-dates. Cells are ISO
// strings when the array carries them, epoch seconds when it came over the
// VM bridge (DATERANGE), which stores a date as its number.
JdbArray* jdb_datediff_vec(const char* part, const char* date1, JdbArray* dates) {
    return jdb_guard([&]() -> JdbArray* {
        if (!dates) return jdb_array_new(0);
        bool tagged = (dates->flags & 8) && dates->elem_tags;
        bool all_str = (dates->flags & 2) != 0;
        auto* r = jdb_array_new(dates->length);
        for (int64_t i = 0; i < dates->length; i++) {
            bool is_str = tagged ? (dates->elem_tags[i] == JD_TAG_STR) : all_str;
            if (is_str) {
                union { double d; int64_t i; } u; u.d = dates->data[i];
                const char* date2 = (const char*)(intptr_t)u.i;
                r->data[i] = jdb_datediff(part, date1, date2);
            } else {
                char* date2 = jdb_cvdate_num(dates->data[i]);
                r->data[i] = jdb_datediff(part, date1, date2);
                free(date2);
            }
        }
        return r;
    }, [] { return jdb_array_new(0); });
}

} // end extern "C" - regex functions need C++ linkage internally

// ── Regex (C++ internally, extern "C" interface) ────────────

// VM convention is REGEX.MATCH(pattern, text) / REPLACE(pattern, text, repl)
// - see vm.cpp's register_native impls and doc/languages.md. Native must
// match that order or the same script picks one branch in interp and the
// opposite in native (e.g. native_test.jdb's REGEX section flipping
// PASS/FAIL between modes).
// Every match as a string; with capture groups, one row of group strings
// per match instead.
static JdbArray* regex_findall_impl(const char* pattern, const char* text) {
    std::vector<std::vector<std::string>> rows;
    bool has_groups = false;
    jdb_regex::find_all(text_in(pattern).str(), text_in(text).str(), rows, has_groups);
    auto put_str = [](JdbArray* a, int64_t i, const std::string& v) {
        char* copy = (char*)malloc(v.size() + 1);
        memcpy(copy, v.data(), v.size());
        copy[v.size()] = '\0';
        if (v.size() != strlen(copy)) jdrt_register_binary(copy, (int64_t)v.size());
        union { int64_t i; double d; } u; u.i = (int64_t)(intptr_t)copy;
        a->data[i] = u.d;
    };
    auto* arr = jdb_array_new((int64_t)rows.size());
    for (size_t i = 0; i < rows.size(); i++) {
        if (has_groups) {
            auto* inner = jdb_array_new((int64_t)rows[i].size());
            for (size_t g = 0; g < rows[i].size(); g++) put_str(inner, (int64_t)g, rows[i][g]);
            inner->flags |= 3;
            union { int64_t i; double d; } u; u.i = (int64_t)(intptr_t)inner;
            arr->data[i] = u.d;
        } else {
            put_str(arr, (int64_t)i, rows[i][0]);
        }
    }
    if (rows.size()) arr->flags |= has_groups ? 1 : 3;
    return arr;
}

// A regex error names the builtin the program called, once, as the
// interpreter's dispatch names any builtin's error.
template <class F, class G>
static auto regex_guard(const char* name, F&& body, G&& fail) -> decltype(body()) {
    try {
        GuardDepth open;
        return body();
    } catch (const std::bad_alloc&) {
        jdb_report_exception();
    } catch (const std::exception& e) {
        std::string msg = e.what();
        std::string prefix = std::string(name) + ": ";
        if (msg.compare(0, prefix.size(), prefix) != 0) msg = prefix + msg;
        jdb_err_set(msg.c_str(), 1);
    } catch (...) {
        jdb_report_exception();
    }
    return fail();
}

extern "C" {
int64_t jdb_regex_match(const char* pattern, const char* text) {
    return regex_guard("REGEX.MATCH", [&]() -> int64_t {
        return jdb_regex::search(text_in(pattern).str(), text_in(text).str()) ? 1 : 0;
    }, [] { return 0; });
}
char* jdb_regex_replace(const char* pattern, const char* text, const char* replacement) {
    return regex_guard("REGEX.REPLACE$", [&]() -> char* {
        return text_out(jdb_regex::replace(text_in(pattern).str(), text_in(text).str(), text_in(replacement).str()));
    }, [] { return _strdup(""); });
}
// The legacy REGEX_REPLACE$ takes the text first.
char* jdb_regex_replace_text_first(const char* text, const char* pattern, const char* replacement) {
    return regex_guard("REGEX_REPLACE$", [&]() -> char* {
        return text_out(jdb_regex::replace(text_in(pattern).str(), text_in(text).str(), text_in(replacement).str()));
    }, [] { return _strdup(""); });
}
JdbArray* jdb_regex_findall(const char* pattern, const char* text) {
    return regex_guard("REGEX.FINDALL", [&] { return regex_findall_impl(pattern, text); }, [] { return jdb_array_new(0); });
}

// ── SHA-256 ─────────────────────────────────────────────────
// Minimal self-contained SHA-256 implementation

static uint32_t sha_rotr(uint32_t x, int n) { return (x >> n) | (x << (32-n)); }
static uint32_t sha_ch(uint32_t x, uint32_t y, uint32_t z) { return (x & y) ^ (~x & z); }
static uint32_t sha_maj(uint32_t x, uint32_t y, uint32_t z) { return (x & y) ^ (x & z) ^ (y & z); }
static uint32_t sha_sig0(uint32_t x) { return sha_rotr(x,2)^sha_rotr(x,13)^sha_rotr(x,22); }
static uint32_t sha_sig1(uint32_t x) { return sha_rotr(x,6)^sha_rotr(x,11)^sha_rotr(x,25); }
static uint32_t sha_gam0(uint32_t x) { return sha_rotr(x,7)^sha_rotr(x,18)^(x>>3); }
static uint32_t sha_gam1(uint32_t x) { return sha_rotr(x,17)^sha_rotr(x,19)^(x>>10); }

static void sha256_digest(const uint8_t* input, size_t len, uint8_t out[32]) {
    static const uint32_t K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};

    // Pad message
    size_t padded_len = ((len + 8) / 64 + 1) * 64;
    uint8_t* msg = (uint8_t*)calloc(padded_len, 1);
    if (input && len) memcpy(msg, input, len);
    msg[len] = 0x80;
    uint64_t bits = len * 8;
    for (int i = 0; i < 8; i++) msg[padded_len - 1 - i] = (uint8_t)(bits >> (i * 8));

    // Process blocks
    for (size_t offset = 0; offset < padded_len; offset += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = (msg[offset+i*4]<<24)|(msg[offset+i*4+1]<<16)|(msg[offset+i*4+2]<<8)|msg[offset+i*4+3];
        for (int i = 16; i < 64; i++)
            w[i] = sha_gam1(w[i-2]) + w[i-7] + sha_gam0(w[i-15]) + w[i-16];
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t t1 = hh + sha_sig1(e) + sha_ch(e,f,g) + K[i] + w[i];
            uint32_t t2 = sha_sig0(a) + sha_maj(a,b,c);
            hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    free(msg);

    for (int i = 0; i < 8; i++) {
        out[i*4]   = (uint8_t)(h[i] >> 24);
        out[i*4+1] = (uint8_t)(h[i] >> 16);
        out[i*4+2] = (uint8_t)(h[i] >> 8);
        out[i*4+3] = (uint8_t)(h[i]);
    }
}

static char* hex_of(const uint8_t* b, size_t n) {
    static const char* d = "0123456789abcdef";
    char* out = (char*)malloc(n * 2 + 1);
    for (size_t i = 0; i < n; i++) { out[i*2] = d[b[i] >> 4]; out[i*2+1] = d[b[i] & 0x0F]; }
    out[n*2] = 0;
    return out;
}

char* jdb_sha256(const char* input) {
    uint8_t digest[32];
    sha256_digest((const uint8_t*)input, (size_t)jdb_str_blen(input), digest);
    return hex_of(digest, 32);
}

// HMAC per RFC 2104. algo is optional at the call site, so it arrives null
// for a two-argument call; SHA256 is the only algorithm.
char* jdb_hmac_sha256(const char* key, const char* message, const char* algo) {
    if (algo && *algo) {
        std::string want(algo);
        for (auto& ch : want) ch = (char)toupper((unsigned char)ch);
        if (want != "SHA256" && want != "SHA-256") {
            jdb_err_set(("CODEC.HMAC$: unsupported algorithm '" + want + "'").c_str(), 5);
            return _strdup("");
        }
    }
    const size_t BLOCK = 64;
    size_t key_len = (size_t)jdb_str_blen(key);
    size_t msg_len = (size_t)jdb_str_blen(message);

    uint8_t k[BLOCK];
    memset(k, 0, BLOCK);
    if (key_len > BLOCK) {
        sha256_digest((const uint8_t*)key, key_len, k);
    } else if (key_len) {
        memcpy(k, key, key_len);
    }

    uint8_t* inner = (uint8_t*)malloc(BLOCK + msg_len);
    for (size_t i = 0; i < BLOCK; i++) inner[i] = k[i] ^ 0x36;
    if (msg_len) memcpy(inner + BLOCK, message, msg_len);
    uint8_t inner_digest[32];
    sha256_digest(inner, BLOCK + msg_len, inner_digest);
    free(inner);

    uint8_t outer[BLOCK + 32];
    for (size_t i = 0; i < BLOCK; i++) outer[i] = k[i] ^ 0x5c;
    memcpy(outer + BLOCK, inner_digest, 32);
    uint8_t out_digest[32];
    sha256_digest(outer, sizeof(outer), out_digest);
    return hex_of(out_digest, 32);
}

char* jdb_pbkdf2(const char* password, const char* salt, int64_t iterations, int64_t n_bytes) {
    if (iterations < 1) {
        jdb_err_set("CODEC.PBKDF2$: iterations must be at least 1", 5);
        return _strdup("");
    }
    if (n_bytes < 1 || n_bytes > jdb_crypto::PBKDF2_BYTES_MAX) {
        jdb_err_set("CODEC.PBKDF2$: bytes must be between 1 and 65536", 5);
        return _strdup("");
    }
    std::vector<uint8_t> key((size_t)n_bytes);
    jdb_crypto::pbkdf2_hmac_sha256((const uint8_t*)(password ? password : ""),
                                   (size_t)jdb_str_blen(password),
                                   (const uint8_t*)(salt ? salt : ""),
                                   (size_t)jdb_str_blen(salt),
                                   (uint64_t)iterations, key.data(), key.size());
    return hex_of(key.data(), key.size());
}

// TYPEOF answers with one of ten fixed words, so it hands out a shared buffer
// rather than a fresh copy. Nothing in the runtime frees or mutates a string it
// was given, and a TYPEOF in a hot loop otherwise allocates once per pass -
// which is most of what a compiled emulator loop loses to memory.
static char* interned_word(const char* w) {
    static std::mutex words_mx;
    static std::unordered_map<std::string, char*> words;
    std::lock_guard<std::mutex> lock(words_mx);
    auto it = words.find(w);
    if (it != words.end()) return it->second;
    char* copy = _strdup(w);
    words[w] = copy;
    return copy;
}

// TYPEOF on compiled code: the type is usually known at compile time and
// codegen picks the matching stub. NaN on an f64 means the EXITFUNC
// sentinel was returned, which surfaces as "NONE".
char* jdb_typeof_f64(double v) {
    // A compiled FUNC returns f64, and one that fell out of EXITFUNC
    // without a value has nothing else to say so with: NaN is how the
    // native side spells "returned nothing", and the gate checks it.
    // The cost is that a genuine NaN answers NONE here while the
    // interpreter calls SQR(-1) a FLOAT64. Telling the two apart needs
    // a runtime-tagged return, not a wider tag on the value.
    if (v != v) return interned_word("NONE");
    return interned_word("FLOAT64");
}

// Both NATIVE_MAP and VM_HANDLE surface as "OBJECT" - user-facing type
// language doesn't distinguish native-runtime maps from VM Values.
char* jdb_typeof_tag(int64_t tag) {
    switch ((JdTag)tag) {
        case JdTag::I64:        return interned_word("INT64");
        case JdTag::F64:        return interned_word("FLOAT64");
        case JdTag::STR:        return interned_word("STRING");
        case JdTag::ARR:        return interned_word("ARRAY");
        case JdTag::NATIVE_MAP: return interned_word("OBJECT");
        case JdTag::FUNCREF:    return interned_word("FUNCREF");
        case JdTag::VM_HANDLE:  return interned_word("OBJECT");
        case JdTag::BOOL:       return interned_word("BOOLEAN");
        case JdTag::DATE:       return interned_word("DATE");
        case JdTag::NONE:       return interned_word("NONE");
        case JdTag::OBJ:        return interned_word("OBJECT");
        case JdTag::RUNTIME:
        default:                return interned_word("UNKNOWN");
    }
}

// TYPEOF of a value whose kind is known only from its tag and bits: a TYPE
// instance carries the array tag but is an OBJECT.
char* jdb_typeof_val(int64_t tag, int64_t bits) {
    if (tag != JD_TAG_NATIVE_MAP && is_instance(bits, (int32_t)tag))
        return interned_word("OBJECT");
    return jdb_typeof_tag(tag);
}

// 1 when a value with this tag and these bits is an array: a native array, or
// a VM value whose own kind is an array. Else 0.
int32_t jdb_val_is_array(int64_t bits, int32_t tag) {
    if (tag == JD_TAG_ARR) return 1;
    if (tag == JD_TAG_VM_HANDLE && g_jdrt_handle)
        return jdrt_val_is_cell_array(g_jdrt_handle, bits);
    return 0;
}

// Whether a value with this tag and these bits is a TYPE instance, which
// ISMAP answers TRUE for and ISARR FALSE.
int64_t jdb_val_is_udt(int64_t tag, int64_t bits) {
    return tag != JD_TAG_NATIVE_MAP && is_instance(bits, (int32_t)tag) ? 1 : 0;
}

// ── FRMV$ (format array as string) ──────────────────────────

char* jdb_frmv(JdbArray* arr) {
    return jdb_guard([&]() -> char* {
        // A TYPE instance travels where an array does.
        if (arr) {
            std::string text;
            if (udt_text(arr, text)) return text_out(text);
        }
        if (!arr || arr->length == 0) return _strdup("[]");
        TextPath path;
        if (!path.enter(arr)) return _strdup("[...]");
        bool has_tagged = (arr->flags & 8) != 0 && arr->elem_tags != nullptr;
        bool is_str = (arr->flags & 2) != 0;
        bool is_nested = (arr->flags & 1) != 0 && !is_str;
        bool is_bool = (arr->flags & 4) != 0;
        bool is_date = (arr->flags & 16) != 0;
        // A string cell is appended by its registered length, so a binary cell
        // (UNPACK "a", BINREADER$) keeps the bytes behind its first NUL.
        std::string out = "[";
        auto emit = [&](const char* s) {
            if (!s) return;
            int64_t n = jdrt_strlen(s);
            if (n < 0) n = (int64_t)strlen(s);
            out.append(s, (size_t)n);
        };
        for (int64_t i = 0; i < arr->length; i++) {
            if (i > 0) out += ", ";
            if (has_tagged) {
                // Per-cell JdTag (mixed arrays, e.g. AGG/TALLY rows [key, n]).
                int8_t t = arr->elem_tags[i];
                union { double d; int64_t i; } u; u.d = arr->data[i];
                if (t == 2) {  // STR
                    emit((const char*)(intptr_t)u.i ? (const char*)(intptr_t)u.i : "");
                } else if (t == 3) {  // ARR
                    char* sub = jdb_frmv((JdbArray*)(intptr_t)u.i);
                    emit(sub ? sub : "[]");
                    free(sub);
                } else if (t == JD_TAG_NATIVE_MAP) {
                    char* ms = jdb_map_str((JdbMap*)(intptr_t)u.i);
                    emit(ms ? ms : "{}");
                    free(ms);
                } else if (t == JD_TAG_OBJ) {
                    std::string inst;
                    instance_text((const void*)(intptr_t)u.i, inst);
                    out += inst;
                } else if (t == JD_TAG_VM_HANDLE) {
                    const char* vs = g_jdrt_handle
                        ? jdrt_val_to_str(g_jdrt_handle, u.i) : nullptr;
                    emit(vs ? vs : "");
                    bridge_text_free(vs);
                } else if (t == JD_TAG_DATE) {
                    char* iso = jdb_cvdate_num(arr->data[i]);
                    emit(iso ? iso : "");
                    free(iso);
                } else if (t == 8) {  // BOOL
                    emit(arr->data[i] != 0.0 ? "TRUE" : "FALSE");
                } else if (t == JD_TAG_NONE) {
                    emit("NONE");
                } else if (t == JD_TAG_DATE) {
                    char* iso = jdb_cvdate_num(arr->data[i]);
                    emit(iso ? iso : "");
                    free(iso);
                } else {       // F64 / I64 / unknown
                    char num[512];
                    cell_num_text(num, (int)sizeof(num), arr, i);
                    emit(num);
                }
            } else if (is_str || is_nested) {
                // Flags mark the array as carrying pointers, but individual
                // cells may still be plain numbers (mixed rows like ["bob", 30]).
                // Classify per cell instead of dereferencing every slot.
                int32_t ct = jdb_array_classify_elem(arr, arr->data[i]);
                union { double d; int64_t i; } u; u.d = arr->data[i];
                if (ct == 2) {
                    const char* s = (const char*)(intptr_t)u.i;
                    emit(s ? s : "");
                } else if (ct == 3) {
                    char* sub = jdb_frmv((JdbArray*)(intptr_t)u.i);
                    emit(sub ? sub : "[]");
                    free(sub);
                } else {
                    char num[512];
                    cell_num_text(num, (int)sizeof(num), arr, i);
                    emit(num);
                }
            } else if (is_bool) {
                emit(arr->data[i] != 0.0 ? "TRUE" : "FALSE");
            } else if (is_date) {
                char* iso = jdb_cvdate_num(arr->data[i]);
                emit(iso ? iso : "");
                free(iso);
            } else {
                char num[512];
                cell_num_text(num, (int)sizeof(num), arr, i);
                emit(num);
            }
        }
        out += "]";
        return text_out(out);
    }, [] { return _strdup(""); });
}

// FRMV$ as the language documents it: a 1-D array becomes one element per
// line, a 2-D array a right-aligned column matrix. jdb_frmv is the bracketed
// one-line form PRINT uses for an array, which is a different job.
char* jdb_frmv_matrix(JdbArray* arr) {
    return jdb_guard([&]() -> char* {
        if (!arr) return _strdup("");
        auto cell_text = [](JdbArray* a, int64_t i) -> std::string {
            int32_t t = (a->flags & 8) && a->elem_tags ? (int32_t)a->elem_tags[i]
                                                       : jdb_array_classify_elem(a, a->data[i]);
            union { double d; int64_t i; } u; u.d = a->data[i];
            if (t == JD_TAG_STR) {
                const char* s = (const char*)(intptr_t)u.i;
                return s ? std::string(s) : std::string();
            }
            if (t == JD_TAG_BOOL) return a->data[i] != 0.0 ? "TRUE" : "FALSE";
            if (t == JD_TAG_NATIVE_MAP) {
                char* ms = jdb_map_str((JdbMap*)(intptr_t)u.i);
                std::string out = ms ? ms : "{}";
                free(ms);
                return out;
            }
            if (t == JD_TAG_OBJ) {
                std::string out;
                instance_text((const void*)(intptr_t)u.i, out);
                return out;
            }
            if (t == JD_TAG_DATE) {
                char* iso = jdb_cvdate_num(a->data[i]);
                std::string out = iso ? iso : "";
                free(iso);
                return out;
            }
            char num[512];
            jdb_format_double(num, sizeof num, a->data[i]);
            return num;
        };
        bool is_2d = arr->length > 0 && cell_is_arr(arr, 0);
        std::string out;
        if (!is_2d) {
            for (int64_t i = 0; i < arr->length; i++) out += cell_text(arr, i) + "\n";
            return text_out(out);
        }
        std::vector<std::vector<std::string>> cells;
        std::vector<size_t> widths;
        for (int64_t r = 0; r < arr->length; r++) {
            union { double d; int64_t i; } u; u.d = arr->data[r];
            JdbArray* row = (JdbArray*)(intptr_t)u.i;
            std::vector<std::string> line;
            if (!cell_is_arr(arr, r)) line.push_back(cell_text(arr, r));
            else if (row)
                for (int64_t c = 0; c < row->length; c++) line.push_back(cell_text(row, c));
            if (widths.size() < line.size()) widths.resize(line.size(), 0);
            for (size_t c = 0; c < line.size(); c++)
                if (line[c].size() > widths[c]) widths[c] = line[c].size();
            cells.push_back(std::move(line));
        }
        for (auto& line : cells) {
            for (size_t c = 0; c < line.size(); c++) {
                if (widths[c] > line[c].size()) out.append(widths[c] - line[c].size(), ' ');
                out += line[c];
                if (c + 1 < line.size()) out += " ";
            }
            out += "\n";
        }
        return text_out(out);
    }, [] { return _strdup(""); });
}

// ── Misc ────────────────────────────────────────────────────

// The number CINT, CLNG, CDBL and CSNG read from a string: parsed whole,
// surrounding spaces allowed; ISO date text reads as its epoch seconds;
// other text raises a type mismatch.
double jdb_conv_str(const char* s, const char* fn) {
    const char* p = s ? s : "";
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p) {
        double d;
        if (jdb_num::parse_whole(p, d)) return d;
        jdb_cal::Civil c;
        if (jdb_cal::looks_iso(p) && jdb_cal::parse_iso(p, c)) return jdb_cal::local_to_epoch(c);
    }
    char msg[256];
    snprintf(msg, sizeof(msg), "%s: \"%.200s\" is not a number", fn, s ? s : "");
    jdb_err_set(msg, 1);
    return 0.0;
}

double jdb_cdbl(double x) { return x; }
int64_t jdb_cint(double x) { return jdb_num::cint(x); }
int64_t jdb_clng(double x) { return jdb_num::clng(x); }
double jdb_csng(double x) { return jdb_num::csng(x); }
int64_t jdb_cbool(double x) { return x != 0.0 ? 1 : 0; }
char* jdb_tostr(double x) { return jdb_str(x); }
char* jdb_cstr(double x) { return jdb_str(x); }
double jdb_tonum(const char* s) { return jdb_num::parse_prefix(s); }

int64_t jdb_byteat(const char* s, int64_t idx) {
    if (!s || idx < 0) return 0;
    // No NUL up to idx: the byte is inside the string, whatever its length.
    // Only a NUL before it asks the binary registry (BINREADER$, PACK$),
    // whose strings carry zero bytes; scanning just this far keeps a loop
    // over a long string from reading all of it on every call.
    if (!memchr(s, 0, (size_t)idx + 1)) return (uint8_t)s[idx];
    int64_t blen = jdrt_strlen(s);
    if (blen < 0) blen = (int64_t)strlen(s);
    if (idx >= blen) return 0;
    return (uint8_t)s[idx];
}

// OS info
// Match the VM's getos_fn in vm.cpp - uppercase platform tags so
// `IF OS.GETOS$() = "WINDOWS"` works the same way in interp + native.
char* jdb_os_getos() {
#ifdef _WIN32
    return _strdup("WINDOWS");
#elif __APPLE__
    return _strdup("MACOS");
#elif __linux__
    return _strdup("LINUX");
#else
    return _strdup("unknown");
#endif
}

char* jdb_os_hostname() {
    char buf[256] = {0};
#ifdef _WIN32
    DWORD size = sizeof(buf);
    GetComputerNameA(buf, &size);
#else
    gethostname(buf, sizeof(buf));
#endif
    return _strdup(buf);
}

} // end extern "C" for UDT section

// ── UDT (User-Defined Types) ────────────────────────────────
#include <unordered_map>

struct JdbObject {
    std::unordered_map<std::string, double> num_fields;
    // The exact value of a whole number member, beside its double in
    // num_fields; a write of a double drops it.
    std::unordered_map<std::string, int64_t> int_fields;
    std::unordered_map<std::string, char*> str_fields;
    // A member declared AS <user type> holds the instance itself, so two
    // objects can share one nested instance.
    std::unordered_map<std::string, JdbObject*> obj_fields;
    char* type_name;
    // The declared members in order, "NAME=k;..." with the kind letters of
    // udt_kind_in, or v for a member of no declared kind; a constant the
    // compiler writes once per TYPE.
    const char* layout = nullptr;
    // The containers held in members AS ARRAY or AS MAP that this instance
    // counts, by member name: the setter retains what it stores here and
    // the free lets go of exactly these.
    std::unordered_map<std::string, int64_t> held;
};

// An instance as the interpreter prints it: {"__TYPE__": "NAME", "MEMBER":
// value, ...}, names in capitals, members in declaration order.
static bool udt_text(const void* p, std::string& out) {
    if (!p || !udt_is_live(p)) return false;
    instance_text(p, out);
    return true;
}

// The text of the instance at p, which the caller knows to be one by its tag
// or by the member that holds it.
static void instance_text(const void* p, std::string& out) {
    if (!p || !udt_is_live(p)) { out += "{}"; return; }
    // An instance already being written (a member that points back to an
    // owner) and a text past 1 MB are cut off, so shared and circular
    // members cannot multiply the work level by level.
    static thread_local std::vector<const void*> open;
    if (open.size() > 32 || out.size() > (1u << 20) ||
        std::find(open.begin(), open.end(), p) != open.end()) {
        out += "{...}";
        return;
    }
    struct Deeper {
        const void* p;
        explicit Deeper(const void* q) : p(q) { open.push_back(p); }
        ~Deeper() { open.pop_back(); }
    } deeper(p);
    const JdbObject* obj = (const JdbObject*)p;
    auto upper = [](std::string s) {
        for (auto& c : s) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        return s;
    };
    out += "{\"__TYPE__\": \"" + upper(obj->type_name ? obj->type_name : "") + "\"";
    for (const char* q = obj->layout; q && *q; ) {
        const char* eq = strchr(q, '=');
        if (!eq || !eq[1]) break;
        std::string name(q, (size_t)(eq - q));
        char kind = eq[1];
        q = strchr(eq, ';');
        if (q) q++;
        out += ", \"" + upper(name) + "\": ";
        auto n = obj->num_fields.find(name);
        double d = n != obj->num_fields.end() ? n->second : 0.0;
        auto s = obj->str_fields.find(name);
        auto o = obj->obj_fields.find(name);
        if (kind == 's' || (kind == 'v' && s != obj->str_fields.end())) {
            out += '"';
            if (s != obj->str_fields.end() && s->second) out += s->second;
            out += '"';
        } else if (kind == 'o' || (kind == 'v' && o != obj->obj_fields.end())) {
            if (o == obj->obj_fields.end() || !udt_text(o->second, out)) out += "{}";
        } else if (kind == 'm') {
            union { double d; int64_t i; } u; u.d = d;
            jdb_map_text(u.i ? (JdbMap*)(intptr_t)u.i : nullptr, out);
        } else if (kind == 'a') {
            union { double d; int64_t i; } u; u.d = d;
            if (u.i) jdb_value_text(out, d, JD_TAG_ARR);
            else out += "[]";
        } else if (kind == 'b') {
            out += d != 0.0 ? "TRUE" : "FALSE";
        } else if (kind == 'i') {
            auto w = obj->int_fields.find(name);
            char num[32];
            snprintf(num, sizeof num, "%lld",
                     (long long)(w != obj->int_fields.end() ? w->second : (int64_t)d));
            out += num;
        } else {
            char num[512];
            jdb_format_double(num, sizeof num, d);
            out += num;
        }
    }
    out += '}';
}

// The members of an instance for the bridge, which copies it into a VM
// object: __TYPE__ first, then each declared member under its name in
// capitals with its value as bits and tag, as instance_text orders them. An
// instance that is no longer live has no members.
static void instance_walk(const void* p, void (*sink)(void*, const char*, int64_t, int32_t), void* ctx) {
    const JdbObject* obj = (const JdbObject*)p;
    if (!obj || !sink || !udt_is_live(p)) return;
    auto upper = [](std::string s) {
        for (auto& c : s) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        return s;
    };
    std::string tn = upper(obj->type_name ? obj->type_name : "");
    sink(ctx, "__TYPE__", (int64_t)(intptr_t)tn.c_str(), JD_TAG_STR);
    for (const char* q = obj->layout; q && *q; ) {
        const char* eq = strchr(q, '=');
        if (!eq || !eq[1]) break;
        std::string name(q, (size_t)(eq - q));
        char kind = eq[1];
        q = strchr(eq, ';');
        if (q) q++;
        std::string key = upper(name);
        auto n = obj->num_fields.find(name);
        union { double d; int64_t i; } u;
        u.d = n != obj->num_fields.end() ? n->second : 0.0;
        auto s = obj->str_fields.find(name);
        auto o = obj->obj_fields.find(name);
        if (kind == 's' || (kind == 'v' && s != obj->str_fields.end())) {
            const char* text = s != obj->str_fields.end() && s->second ? s->second : "";
            sink(ctx, key.c_str(), (int64_t)(intptr_t)text, JD_TAG_STR);
        } else if (kind == 'o' || (kind == 'v' && o != obj->obj_fields.end())) {
            const JdbObject* member = o != obj->obj_fields.end() ? o->second : nullptr;
            if (member) sink(ctx, key.c_str(), (int64_t)(intptr_t)member, JD_TAG_OBJ);
            else sink(ctx, key.c_str(), 0, JD_TAG_NONE);
        } else if (kind == 'm') {
            sink(ctx, key.c_str(), u.i, u.i ? JD_TAG_NATIVE_MAP : JD_TAG_NONE);
        } else if (kind == 'a') {
            sink(ctx, key.c_str(), u.i, JD_TAG_ARR);
        } else if (kind == 'b') {
            sink(ctx, key.c_str(), u.d != 0.0 ? 1 : 0, JD_TAG_BOOL);
        } else if (kind == 'i') {
            auto w = obj->int_fields.find(name);
            sink(ctx, key.c_str(), w != obj->int_fields.end() ? w->second : (int64_t)u.d, JD_TAG_I64);
        } else {
            sink(ctx, key.c_str(), u.i, JD_TAG_F64);
        }
    }
}

extern "C" {

// The text of an instance the caller knows to be one, as PRINT shows it; the
// caller owns the text.
char* jdb_udt_text(JdbObject* obj) {
    return jdb_guard([&]() -> char* {
        std::string out;
        instance_text(obj, out);
        return text_out(out);
    }, [] { return _strdup(""); });
}

JdbObject* jdb_udt_new(const char* type_name) {
    return jdb_guard([&]() -> JdbObject* {
        auto* obj = new JdbObject();
        obj->type_name = _strdup(type_name ? type_name : "");
        udt_live_add(obj);
        return obj;
    }, [] { return nullptr; });
}

void jdb_udt_layout(JdbObject* obj, const char* layout) {
    if (obj) obj->layout = layout;
}

void jdb_udt_set_f64(JdbObject* obj, const char* field, double val) {
    jdb_guard_void([&] {
        if (!obj || !field) return;
        obj->num_fields[field] = val;
        if (!obj->int_fields.empty()) obj->int_fields.erase(field);
    });
}

// A container into a member AS ARRAY or AS MAP: the instance counts the new
// one before it lets go of the one it held there, so `q.a = q.a` keeps it.
void jdb_udt_set_container(JdbObject* obj, const char* field, int64_t bits) {
    jdb_guard_void([&] {
        if (!obj || !field) return;
        union { double d; int64_t i; } u; u.i = bits;
        obj->num_fields[field] = u.d;
        auto it = obj->held.find(field);
        int64_t old = it != obj->held.end() ? it->second : 0;
        if (old == bits) return;
        if (bits) {
            jdb_rc_retain(bits);
            obj->held[field] = bits;
        } else if (it != obj->held.end()) {
            obj->held.erase(it);
        }
        if (old) jdb_rc_release(old, 1);
    });
}

void jdb_udt_set_i64(JdbObject* obj, const char* field, int64_t val) {
    jdb_guard_void([&] {
        if (!obj || !field) return;
        obj->num_fields[field] = (double)val;
        obj->int_fields[field] = val;
    });
}

double jdb_udt_get_f64(JdbObject* obj, const char* field) {
    if (obj && field) {
        auto it = obj->num_fields.find(field);
        if (it != obj->num_fields.end()) return it->second;
    }
    return 0.0;
}

int64_t jdb_udt_get_i64(JdbObject* obj, const char* field) {
    if (obj && field) {
        auto it = obj->int_fields.find(field);
        if (it != obj->int_fields.end()) return it->second;
    }
    return to_i64(jdb_udt_get_f64(obj, field));
}

static void udt_drop_text(char* s) {
    if (!s) return;
    if (rc_poison()) { if (*s) s[0] = '\x7f'; }
    else free(s);
}

// An instance the compiler proved nobody else holds: its own texts, the
// containers it counts in its members and the object go. A nested
// instance may be shared, so it stays.
void jdb_udt_free(JdbObject* obj) {
    if (!obj) return;
    for (auto& kv : obj->str_fields) udt_drop_text(kv.second);
    for (auto& kv : obj->held) jdb_rc_release(kv.second, 1);
    obj->held.clear();
    if (rc_poison()) {
        obj->num_fields.clear();
        obj->int_fields.clear();
        return;
    }
    udt_live_remove(obj);
    free(obj->type_name);
    delete obj;
}

void jdb_udt_set_str(JdbObject* obj, const char* field, const char* val) {
    jdb_guard_void([&] {
        if (!obj || !field) return;
        char* fresh = _strdup(val ? val : "");
        char*& slot = obj->str_fields[field];
        udt_drop_text(slot);
        slot = fresh;
    });
}

void jdb_udt_set_obj(JdbObject* obj, const char* field, JdbObject* val) {
    jdb_guard_void([&] {
        if (obj && field) obj->obj_fields[field] = val;
    });
}

JdbObject* jdb_udt_get_obj(JdbObject* obj, const char* field) {
    if (obj && field) {
        auto it = obj->obj_fields.find(field);
        if (it != obj->obj_fields.end()) return it->second;
    }
    return nullptr;
}

// The instance held in a member of the type's own kind, made by that type's
// constructor on first use (the constructor leaves that member empty).
JdbObject* jdb_udt_obj_for_write(JdbObject* obj, const char* field, JdbObject* (*ctor)()) {
    if (!obj || !field) return nullptr;
    auto it = obj->obj_fields.find(field);
    if (it != obj->obj_fields.end() && it->second) return it->second;
    JdbObject* made = ctor();
    jdb_guard_void([&] { obj->obj_fields[field] = made; });
    return made;
}

const char* jdb_udt_get_str(JdbObject* obj, const char* field) {
    if (obj && field) {
        if (strcmp(field, "__TYPE__") == 0) {
            // The type name in capitals (interpreter-compat), one copy per
            // type, borrowed like every other field read.
            std::string up = obj->type_name ? obj->type_name : "";
            for (auto& c : up) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
            return interned_word(up.c_str());
        }
        auto it = obj->str_fields.find(field);
        if (it != obj->str_fields.end()) return it->second;
    }
    return "";
}

// What a TYPE declares a member as, from a table "TYPE=k;..." the compiler
// writes per member name: n number, i whole number, b BOOLEAN, m MAP, a ARRAY,
// s STRING, o an instance. 0 when the object's type does not declare it.
static char udt_kind_in(const char* table, const JdbObject* obj) {
    const char* tn = obj->type_name ? obj->type_name : "";
    size_t n = strlen(tn);
    for (const char* p = table; p && *p; ) {
        const char* eq = strchr(p, '=');
        if (!eq || !eq[1]) break;
        if ((size_t)(eq - p) == n && strncmp(p, tn, n) == 0) return eq[1];
        p = strchr(eq, ';');
        if (p) p++;
    }
    return 0;
}

// Whether a runtime-tagged value is an instance whose TYPE declares the
// member kinds is the table of.
int32_t jdb_udt_has_member(int64_t bits, int32_t tag, const char* kinds) {
    const JdbObject* obj = (const JdbObject*)(intptr_t)bits;
    return is_instance(bits, tag) && udt_kind_in(kinds, obj) ? 1 : 0;
}

// Whether a runtime-tagged value is an instance of a TYPE.
int32_t jdb_udt_is_instance(int64_t bits, int32_t tag) {
    const JdbObject* obj = (const JdbObject*)(intptr_t)bits;
    return is_instance(bits, tag) && obj->type_name && *obj->type_name ? 1 : 0;
}

// A member declared AS MAP: one never assigned gets its empty map on the
// first read, so a write through the read reaches the instance.
void* jdb_udt_get_map(JdbObject* obj, const char* field) {
    return jdb_guard([&]() -> void* {
        if (!obj || !field) return nullptr;
        double& slot = obj->num_fields[field];
        union { double d; int64_t i; } u; u.d = slot;
        if (!u.i) {
            u.i = (int64_t)(intptr_t)jdb_map_new();
            slot = u.d;
        }
        return (void*)(intptr_t)u.i;
    }, [] { return (void*)nullptr; });
}

// A member declared AS ARRAY: one never assigned gets its empty array on the
// first read, so a write through the read reaches the instance.
void* jdb_udt_get_arr(JdbObject* obj, const char* field) {
    return jdb_guard([&]() -> void* {
        if (!obj || !field) return nullptr;
        double& slot = obj->num_fields[field];
        union { double d; int64_t i; } u; u.d = slot;
        if (!u.i) {
            u.i = (int64_t)(intptr_t)jdb_array_new(0);
            slot = u.d;
        }
        return (void*)(intptr_t)u.i;
    }, [] { return (void*)nullptr; });
}

// A member of a runtime-tagged value (a map value, an untyped cell):
// answers the tag, the bits go to *out. A text is borrowed, as with
// jdb_udt_get_str. A map has keys, not members, and a member the
// instance does not have is NONE; with optional set an absent value
// answers NONE instead of raising.
int32_t jdb_udt_get_tagged(int64_t bits, int32_t tag, const char* field,
                           const char* kinds, int32_t optional, int64_t* out) {
    *out = 0;
    // A value typed as a map at compile time may be an instance.
    if (tag == JD_TAG_NATIVE_MAP && !is_instance(bits, tag)) return JD_TAG_NONE;
    if (optional && tag == JD_TAG_NONE) return JD_TAG_NONE;
    JdbObject* obj = (JdbObject*)(intptr_t)bits;
    if (!is_instance(bits, tag)) {
        jdb_err_set("Cannot access field on non-object", 1);
        return JD_TAG_NONE;
    }
    if (!field) return JD_TAG_NONE;
    if (strcmp(field, "__TYPE__") == 0) {
        *out = (int64_t)(intptr_t)jdb_udt_get_str(obj, field);
        return JD_TAG_STR;
    }
    char k = udt_kind_in(kinds, obj);
    auto s = obj->str_fields.find(field);
    if (k == 's' || (!k && s != obj->str_fields.end())) {
        *out = (int64_t)(intptr_t)(s != obj->str_fields.end() && s->second ? s->second : "");
        return JD_TAG_STR;
    }
    auto o = obj->obj_fields.find(field);
    if (k == 'o' || (!k && o != obj->obj_fields.end())) {
        JdbObject* v = o != obj->obj_fields.end() ? o->second : nullptr;
        *out = (int64_t)(intptr_t)v;
        return v ? JD_TAG_OBJ : JD_TAG_NONE;
    }
    auto n = obj->num_fields.find(field);
    double d = n != obj->num_fields.end() ? n->second : 0.0;
    if (!k && n == obj->num_fields.end()) return JD_TAG_NONE;
    if (k == 'b') { *out = d != 0.0 ? 1 : 0; return JD_TAG_BOOL; }
    union { double d; int64_t i; } u;
    u.d = d;
    *out = u.i;
    if (k == 'm') {
        *out = (int64_t)(intptr_t)jdb_udt_get_map(obj, field);
        return *out ? JD_TAG_NATIVE_MAP : JD_TAG_NONE;
    }
    if (k == 'a') {
        *out = (int64_t)(intptr_t)jdb_udt_get_arr(obj, field);
        return *out ? JD_TAG_ARR : JD_TAG_NONE;
    }
    return JD_TAG_F64;
}

// jdb_udt_get_tagged for a dotted name: a text is a copy the reader owns,
// and a member the table names i (whole number) answers a whole number.
int32_t jdb_udt_get_own(int64_t bits, int32_t tag, const char* field,
                        const char* kinds, int64_t* out) {
    int32_t got = jdb_udt_get_tagged(bits, tag, field, kinds, 0, out);
    if (got == JD_TAG_STR) {
        *out = (int64_t)(intptr_t)jdb_str_own((const char*)(intptr_t)*out);
    } else if (got == JD_TAG_F64 &&
               udt_kind_in(kinds, (const JdbObject*)(intptr_t)bits) == 'i') {
        union { double d; int64_t i; } u;
        u.i = *out;
        *out = (int64_t)u.d;
        return JD_TAG_I64;
    }
    return got;
}

// Writes a member of a runtime-tagged value. An instance keeps the member
// in the store its type declares it in; a map takes the name as a key.
void jdb_udt_set_tagged(int64_t bits, int32_t tag, const char* field,
                        const char* kinds, int64_t vbits, int32_t vtag) {
    union { double d; int64_t i; } u;
    u.i = vbits;
    double num = (vtag == JD_TAG_I64 || vtag == JD_TAG_BOOL) ? (double)vbits : u.d;
    // A value typed as a map at compile time may be an instance.
    const bool instance = is_instance(bits, tag);
    if (tag == JD_TAG_NATIVE_MAP && bits && !instance) {
        jdb_map_set_bits((JdbMap*)(intptr_t)bits, field, vbits, vtag);
        return;
    }
    JdbObject* obj = (JdbObject*)(intptr_t)bits;
    if (!instance) {
        jdb_err_set("Cannot index-assign into this type", 1);
        return;
    }
    if (!field) return;
    char k = udt_kind_in(kinds, obj);
    if (!k) k = vtag == JD_TAG_STR ? 's' : vtag != JD_TAG_NATIVE_MAP && is_instance(vbits, vtag) ? 'o' : 'n';
    if (k == 's') {
        if (vtag == JD_TAG_STR) {
            jdb_udt_set_str(obj, field, (const char*)(intptr_t)vbits);
        } else {
            char* text = jdb_str(num);
            jdb_udt_set_str(obj, field, text);
            jdb_str_drop(text);
        }
    } else if (k == 'o') {
        void* v = (void*)(intptr_t)vbits;
        jdb_udt_set_obj(obj, field, vtag != JD_TAG_NATIVE_MAP && is_instance(vbits, vtag) ? (JdbObject*)v : nullptr);
    } else if (k == 'b') {
        jdb_udt_set_f64(obj, field, vtag == JD_TAG_STR ? 0.0 : (num != 0.0 ? 1.0 : 0.0));
    } else if (k == 'm') {
        // The slot is read back as a JdbMap*: only a map goes in, a VM map
        // as a native copy.
        if (vtag == JD_TAG_NATIVE_MAP && vbits && !is_instance(vbits, vtag)) {
            jdb_udt_set_container(obj, field, vbits);
        } else if (vtag == JD_TAG_VM_HANDLE && g_jdrt_handle) {
            JdbMap* m = jdb_map_new();
            map_merge_from_vm(m, vbits);
            union { double d; int64_t i; } w; w.i = (int64_t)(intptr_t)m;
            jdb_udt_set_container(obj, field, w.i);
        } else {
            jdb_err_set("Cannot assign this value to a member declared AS MAP", 1);
        }
    } else if (k == 'a') {
        // The slot is read back as a JdbArray*: only an array goes in, a VM
        // array as a native copy, NONE as an empty member.
        if (vtag == JD_TAG_ARR && !is_instance(vbits, vtag)) {
            jdb_udt_set_container(obj, field, vbits);
        } else if (vtag == JD_TAG_VM_HANDLE && g_jdrt_handle) {
            union { double d; int64_t i; } w;
            w.i = (int64_t)(intptr_t)jdrt_handle_to_hof_array(g_jdrt_handle, vbits);
            jdb_udt_set_container(obj, field, w.i);
        } else if (vtag == JD_TAG_NONE) {
            jdb_udt_set_container(obj, field, 0);
        } else {
            jdb_err_set("Cannot assign this value to a member declared AS ARRAY", 1);
        }
    } else {
        jdb_udt_set_f64(obj, field, vtag == JD_TAG_STR || vtag == JD_TAG_NONE ? 0.0 : num);
    }
}

// The instance a runtime-tagged value holds, for a method call: answers
// the position of its type in types ("A;B;"), the TYPEs that declare the
// method, and raises when the value is no instance or its type has none.
int32_t jdb_udt_method_of(int64_t bits, int32_t tag, const char* method, const char* types) {
    JdbObject* obj = (JdbObject*)(intptr_t)bits;
    std::string up = method ? method : "";
    for (auto& c : up) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    // A value typed as a map at compile time may be an instance.
    if (!is_instance(bits, tag)) {
        jdb_err_set(("Cannot call method '" + up + "' on value").c_str(), 1);
        return -1;
    }
    std::string tn = obj->type_name ? obj->type_name : "";
    int32_t i = 0;
    for (const char* p = types; p && *p; i++) {
        const char* e = strchr(p, ';');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == tn.size() && strncmp(p, tn.c_str(), len) == 0) return i;
        if (!e) break;
        p = e + 1;
    }
    std::string ut = tn;
    for (auto& c : ut) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    jdb_err_set(("Undefined function: " + ut + "." + up).c_str(), 1);
    return -1;
}

// ── Lambda closures ─────────────────────────────────────────

// A LAMBDA USE(...) written inside a function keeps its own copy of the
// captured values, so two closures of the same lambda can hold different
// ones. The value handed around is a pointer to the closure; a call site
// resolves it to the lambda's function pointer and makes that copy readable
// for the duration of the call.
struct JdbClosure {
    uint64_t magic;
    void*    fn;
    int32_t  n;
    int64_t* bits;
    int32_t* tags;
};

static const uint64_t JDB_CLOSURE_MAGIC = 0x6a64436c6f737231ULL;

// A funcref is either a closure pointer or a plain function pointer. Code
// addresses never fall inside the heap span the closures were cut from, so
// the span plus the header word tells the two apart without dereferencing
// anything that might not be ours.
static std::atomic<uintptr_t> g_clo_lo{ (uintptr_t)-1 };
static std::atomic<uintptr_t> g_clo_hi{ 0 };
static thread_local std::vector<JdbClosure*> g_closure_stack;

void* jdb_closure_new(void* fn, int32_t n) {
    if (n < 0) n = 0;
    JdbClosure* c = (JdbClosure*)calloc(1, sizeof(JdbClosure));
    if (!c) return fn;
    c->magic = JDB_CLOSURE_MAGIC;
    c->fn = fn;
    c->n = n;
    if (n > 0) {
        c->bits = (int64_t*)calloc((size_t)n, sizeof(int64_t));
        c->tags = (int32_t*)calloc((size_t)n, sizeof(int32_t));
        if (!c->bits || !c->tags) { c->n = 0; }
    }
    uintptr_t a = (uintptr_t)c;
    uintptr_t lo = g_clo_lo.load(std::memory_order_relaxed);
    while (a < lo && !g_clo_lo.compare_exchange_weak(lo, a, std::memory_order_relaxed)) {}
    uintptr_t hi = g_clo_hi.load(std::memory_order_relaxed);
    while (a > hi && !g_clo_hi.compare_exchange_weak(hi, a, std::memory_order_relaxed)) {}
    return c;
}

// A captured text belongs to the closure: it is copied, and jdb_closure_free
// gives it back, so the function that made the closure may let go of its
// own text locals when it returns. An array or a map is pinned by the code
// that captures it.
void jdb_closure_set(void* h, int32_t i, int64_t bits, int32_t tag) {
    JdbClosure* c = (JdbClosure*)h;
    if (!c || c->magic != JDB_CLOSURE_MAGIC || i < 0 || i >= c->n) return;
    if (tag == JD_TAG_STR && bits)
        bits = (int64_t)(intptr_t)jdb_str_dup_binary((const char*)(intptr_t)bits);
    c->bits[i] = bits;
    c->tags[i] = tag;
}

static bool closure_is_live(const void* p) {
    uintptr_t a = (uintptr_t)p;
    if (!p || a < g_clo_lo.load(std::memory_order_relaxed) ||
        a > g_clo_hi.load(std::memory_order_relaxed)) return false;
    return ((const JdbClosure*)p)->magic == JDB_CLOSURE_MAGIC;
}

// Answers the function pointer to call, and keeps the captured values of a
// closure reachable until the matching leave.
void* jdb_closure_enter(void* p) {
    JdbClosure* c = nullptr;
    uintptr_t a = (uintptr_t)p;
    if (p && a >= g_clo_lo.load(std::memory_order_relaxed) &&
             a <= g_clo_hi.load(std::memory_order_relaxed)) {
        JdbClosure* cand = (JdbClosure*)p;
        if (cand->magic == JDB_CLOSURE_MAGIC) c = cand;
    }
    g_closure_stack.push_back(c);
    return c ? c->fn : p;
}

void jdb_closure_leave(void) {
    if (!g_closure_stack.empty()) g_closure_stack.pop_back();
}

// A closure written straight into a call is held by nothing once the call
// returns. A plain function pointer is left alone.
void jdb_closure_free(void* p) {
    uintptr_t a = (uintptr_t)p;
    if (!p || a < g_clo_lo.load(std::memory_order_relaxed) ||
        a > g_clo_hi.load(std::memory_order_relaxed)) return;
    JdbClosure* c = (JdbClosure*)p;
    if (c->magic != JDB_CLOSURE_MAGIC) return;
    c->magic = 0;
    for (int32_t i = 0; i < c->n; i++)
        if (c->tags[i] == JD_TAG_STR && c->bits[i])
            jdb_str_drop((char*)(intptr_t)c->bits[i]);
    free(c->bits);
    free(c->tags);
    free(c);
}

// The names of the functions a compiled program takes with name@, keyed by
// the code pointer a reference carries. The program enters them before its
// first statement runs, so a reference read back from an array cell or a
// VARIANT renders as the function's name, as in the interpreter.
static std::unordered_map<const void*, const char*>& funcref_names() {
    static std::unordered_map<const void*, const char*> names;
    return names;
}

void jdb_funcref_name_add(void* fn, const char* name) {
    if (fn && name) funcref_names()[fn] = name;
}

// Text of a function reference: the name of the function it calls (through
// its closure, if it carries one), or "" for a lambda, which has none.
char* jdb_funcref_text(void* p) {
    if (closure_is_live(p)) p = ((JdbClosure*)p)->fn;
    auto& names = funcref_names();
    auto it = names.find(p);
    return _strdup(it != names.end() ? it->second : "");
}

// Capture i of the closure whose call is innermost. A lambda body only reads
// a slot its own closure filled; anything else answers zero rather than the
// captures of an unrelated call.
int64_t jdb_closure_get(int32_t i) {
    if (g_closure_stack.empty()) return 0;
    JdbClosure* c = g_closure_stack.back();
    if (!c || i < 0 || i >= c->n) return 0;
    return c->bits[i];
}

int32_t jdb_closure_get_tag(int32_t i) {
    if (g_closure_stack.empty()) return JD_TAG_F64;
    JdbClosure* c = g_closure_stack.back();
    if (!c || i < 0 || i >= c->n) return JD_TAG_F64;
    return c->tags[i];
}

// ── Higher-order Array Functions (with native function pointers) ─

// Function pointer type: double fn(double)
typedef double (*JdbMapFn)(double);
typedef double (*JdbReduceFn)(double, double);

// The element a higher-order loop hands to a lambda, as tag and bits, and
// the tag of the lambda's answer, valid only at the loop's own depth.
static thread_local int32_t g_hof_elem_tag = JD_TAG_F64;
static thread_local int64_t g_hof_elem_bits = 0;
static thread_local int32_t g_hof_depth = 0;
// One higher-order call open while it lives, also when a cell's work throws.
struct HofDepth {
    HofDepth() { g_hof_depth++; }
    ~HofDepth() { g_hof_depth--; }
};
static thread_local int32_t g_hof_ret_tag = -1;
static thread_local int32_t g_hof_ret_depth = -1;
// Whether the text the last call answered is its caller's to keep: a FUNC
// whose answer is always a fresh text says so after its answer's kind.
static thread_local bool g_hof_ret_fresh = false;

// An array of dates may say so with one array-wide bit in place of cell tags.
static bool untagged_dates(const JdbArray* a) { return (a->flags & 16) && !arr_tagged(a); }
// The kind a cell is handed to a callee as.
static int32_t arg_kind(const JdbArray* a, int64_t i) {
    return untagged_dates(a) ? JD_TAG_DATE : cell_kind(a, i);
}

// Publishes element i of arr for the lambda or FUNC about to be called.
static void hof_publish(JdbArray* arr, int64_t i) {
    if (arr->flags & (1 | 8)) rc_cell_out(arr, i);
    int32_t t = (arr->flags & 8) && arr->elem_tags ? (int32_t)arr->elem_tags[i]
                                                   : (int32_t)jdb_tag_from_flags(arr->flags);
    if (t == JD_TAG_F64 && untagged_dates(arr)) t = JD_TAG_DATE;
    union { double d; int64_t i; } u; u.d = arr->data[i];
    g_hof_elem_tag = t;
    g_hof_elem_bits = (t == JD_TAG_BOOL || (t == JD_TAG_I64 && !cell_is_int(arr, i))) ? (int64_t)arr->data[i] : u.i;
    g_hof_ret_tag = -1;
    g_hof_ret_fresh = false;
    set_arg_tags(t);
}

int32_t jdb_hof_elem_tag(void) { return g_hof_elem_tag; }
int64_t jdb_hof_elem_bits(void) { return g_hof_elem_bits; }

void jdb_hof_set_ret(int32_t tag) { g_hof_ret_tag = tag; g_hof_ret_depth = g_hof_depth; g_hof_ret_fresh = false; }
void jdb_hof_set_fresh(void) { if (g_hof_ret_depth == g_hof_depth) g_hof_ret_fresh = true; }

// Whether the next SELECT or AGG answer goes to a holder that frees its
// texts: the loop then makes every text cell its own. Read once, on entry,
// before anything else runs, also when an error is pending.
static thread_local bool g_hof_answer_owned = false;
void jdb_hof_answer_owned(void) { g_hof_answer_owned = true; }
static bool hof_take_answer_owned(void) {
    const bool owned = g_hof_answer_owned;
    g_hof_answer_owned = false;
    return owned;
}

// A runtime-typed lambda answer as the f64 slot of the call, with its tag reported.
double jdb_hof_ret_tagged(int64_t bits, int32_t tag) {
    if (tag == JD_TAG_I64 || tag == JD_TAG_BOOL) {
        jdb_hof_set_ret(tag == JD_TAG_BOOL ? JD_TAG_BOOL : JD_TAG_F64);
        return (double)bits;
    }
    jdb_hof_set_ret(tag);
    union { double d; int64_t i; } u; u.i = bits;
    return u.d;
}

// The tag the lambda reported for its answer, -1 when it reported none.
static int32_t hof_answer_tag(void) {
    return g_hof_ret_depth == g_hof_depth ? g_hof_ret_tag : -1;
}

// A text answer as the loop's own: kept when the call made it fresh for
// its caller, copied when it may be one of the arguments' or another holder's.
static double hof_own_text(double slot) {
    if (g_hof_ret_fresh && g_hof_ret_depth == g_hof_depth) return slot;
    union { double d; int64_t i; } u; u.d = slot;
    const char* s = (const char*)(intptr_t)u.i;
    u.i = (int64_t)(intptr_t)jdb_str_own(s ? s : "");
    return u.d;
}

// A predicate's answer as a truth value (any nonzero bits); a text the call
// handed to the loop (jdb_hof_set_fresh) is let go of once tested.
static bool hof_truth(JdbMapFn fn, double arg) {
    g_hof_ret_tag = -1;
    g_hof_ret_fresh = false;
    const double answer = call_compiled(fn, arg);
    if (hof_answer_tag() == JD_TAG_STR && g_hof_ret_fresh) {
        union { double d; int64_t i; } u; u.d = answer;
        jdb_str_drop((char*)(intptr_t)u.i);
    }
    g_hof_ret_fresh = false;
    return answer != 0.0;
}

// Gives r one tag per cell from tags, and the array-wide flags they imply.
static void hof_tag_cells(JdbArray* r, const std::vector<int8_t>& tags) {
    if (r->length == 0) return;
    r->elem_tags = (int8_t*)malloc((size_t)r->length);
    bool ptr = false, all_str = true;
    for (int64_t i = 0; i < r->length; i++) {
        r->elem_tags[i] = tags[(size_t)i];
        int t = tags[(size_t)i];
        if (t == JD_TAG_STR || t == JD_TAG_ARR || t == JD_TAG_NATIVE_MAP || t == JD_TAG_OBJ) ptr = true;
        if (t != JD_TAG_STR) all_str = false;
    }
    r->flags |= 8;
    if (ptr) r->flags |= 1;
    if (all_str) r->flags |= 2;
}

// The cells of arr chosen by keep, with their per-cell tags.
static JdbArray* hof_pick(JdbArray* arr, const std::vector<int64_t>& keep) {
    auto* r = jdb_array_new((int64_t)keep.size());
    for (size_t j = 0; j < keep.size(); j++) r->data[j] = arr->data[keep[j]];
    r->flags = arr->flags & ~((int32_t)8 | JDB_ARR_OWNS_CHILDREN);
    if ((arr->flags & 8) && arr->elem_tags && !keep.empty()) {
        r->elem_tags = (int8_t*)malloc(keep.size());
        for (size_t j = 0; j < keep.size(); j++) r->elem_tags[j] = arr->elem_tags[keep[j]];
        r->flags |= 8;
    }
    return r;
}

JdbArray* jdb_select_fn(JdbMapFn fn, JdbArray* arr) {
    const bool owned = hof_take_answer_owned();
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        auto* r = jdb_array_new(arr->length);
        std::vector<int8_t> tags((size_t)arr->length, (int8_t)JD_TAG_F64);
        bool tagged = false;
        HofDepth hof_depth_scope;
        // A callback may grow or shrink the array it walks: these walks cover
        // the cells there were when they began, as long as they still exist.
        for (int64_t i = 0, n = arr->length; i < n && i < arr->length; i++) {
            hof_publish(arr, i);
            r->data[i] = call_compiled(fn, cell_num(arr, i));
            int32_t t = hof_answer_tag();
            if (t == JD_TAG_STR && owned) r->data[i] = hof_own_text(r->data[i]);
            if (t >= 0) {
                tags[(size_t)i] = (int8_t)t;
                if (t != JD_TAG_F64) tagged = true;
            }
        }
        if (tagged) hof_tag_cells(r, tags);
        return r;
    }, [] { return jdb_array_new(0); });
}

// `arr |> fn`: fn applied to every value that is not itself an array, the
// nesting kept. A cell holding an array answers the array of its answers.
// answers_str says the function hands back text, which it reports no tag for.
static JdbArray* pipe_cells(JdbMapFn fn, JdbArray* arr, int32_t answers_str) {
    auto* r = jdb_array_new(arr->length);
    std::vector<int8_t> tags((size_t)arr->length, (int8_t)JD_TAG_F64);
    bool tagged = false;
    for (int64_t i = 0, n = arr->length; i < n && i < arr->length; i++) {
        if (cell_is_arr(arr, i)) {
            union { double d; int64_t b; } u; u.d = arr->data[i];
            JdbArray* inner = (JdbArray*)(intptr_t)u.b;
            union { int64_t b; double d; } out;
            out.b = (int64_t)(intptr_t)(inner ? pipe_cells(fn, inner, answers_str) : jdb_array_new(0));
            r->data[i] = out.d;
            tags[(size_t)i] = (int8_t)JD_TAG_ARR;
            tagged = true;
            continue;
        }
        hof_publish(arr, i);
        r->data[i] = call_compiled(fn, cell_num(arr, i));
        int32_t t = answers_str ? JD_TAG_STR : hof_answer_tag();
        if (t >= 0) {
            tags[(size_t)i] = (int8_t)t;
            if (t != JD_TAG_F64) tagged = true;
        }
    }
    if (tagged) hof_tag_cells(r, tags);
    return r;
}

JdbArray* jdb_pipe_fn(JdbMapFn fn, JdbArray* arr, int32_t answers_str) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        HofDepth hof_depth_scope;
        return pipe_cells(fn, arr, answers_str);
    }, [] { return jdb_array_new(0); });
}

// AGG(keys, values, reducer) - group `values` by the matching `keys` entry
// (first-seen order), call reducer(group) per group, return [[key, reduced],
// ...]. `reducer` is the funcref wrapper (double(double)); it receives the
// group as a punned array ptr and returns a numeric result. Key cells keep
// the key array's type (string vs numeric); each result row carries per-cell
// tags so nested reads (row[0]=key, row[1]=reduced) decode correctly.
JdbArray* jdb_agg_fn(JdbMapFn reducer, JdbArray* keys, JdbArray* vals, int32_t reduced_tag) {
    const bool owned = hof_take_answer_owned();
    return jdb_guard([&]() -> JdbArray* {
        if (!keys || !vals) return jdb_array_new(0);
        int64_t n = keys->length < vals->length ? keys->length : vals->length;
        std::vector<double> key_cell;               // raw key bits per group
        std::vector<int8_t> key_kind;               // the kind of each group's key
        std::vector<std::vector<double>> gdata;     // value bits per group
        std::vector<std::vector<int8_t>> gkind;     // value kinds per group
        try {
            // A key is found by its kind and its content: a string by its bytes,
            // anything else by its bits.
            std::unordered_map<std::string, int64_t> seen;
            for (int64_t i = 0; i < n; i++) {
                double kc = keys->data[i];
                int kk = cell_kind(keys, i);
                std::string vm_text;
                bool vm_is_text = false;
                if (kk == JD_TAG_VM_HANDLE && g_jdrt_handle) {
                    // A VM value groups by the text or number it holds.
                    union { double d; int64_t b; } u; u.d = kc;
                    if (jdrt_val_kind(g_jdrt_handle, u.b) == 3) {
                        const char* s = jdrt_val_to_str(g_jdrt_handle, u.b);
                        vm_text = s ? s : "";
                        if (s) jdrt_str_free((char*)s);
                        vm_is_text = true;
                    } else {
                        double d = jdrt_val_to_f64(g_jdrt_handle, u.b);
                        std::string hn(1, (char)JD_TAG_F64);
                        hn.append((const char*)&d, sizeof d);
                        vm_text = hn;
                    }
                }
                std::string hk(1, kind_is_num(kk) ? (char)JD_TAG_F64 : (char)kk);
                if (kk == JD_TAG_VM_HANDLE && g_jdrt_handle) {
                    hk = vm_is_text ? std::string(1, (char)JD_TAG_STR) + vm_text : vm_text;
                } else if (kk == JD_TAG_STR) {
                    jdb_text::View s = text_in(decode_str(kc));
                    hk.append(s.p ? s.p : "", s.n);
                } else {
                    hk.append((const char*)&kc, sizeof kc);
                }
                auto it = seen.find(hk);
                int64_t g;
                if (it == seen.end()) {
                    g = (int64_t)key_cell.size();
                    seen.emplace(std::move(hk), g);
                    key_cell.push_back(kc);
                    key_kind.push_back((int8_t)kk);
                    gdata.push_back({});
                    gkind.push_back({});
                } else {
                    g = it->second;
                }
                gdata[(size_t)g].push_back(vals->data[i]);
                gkind[(size_t)g].push_back((int8_t)cell_kind(vals, i));
            }
        } catch (...) {
            jdb_err_set("AGG: out of memory", 1);
            return jdb_array_new(0);
        }

        int64_t ng = (int64_t)key_cell.size();
        JdbArray* r = jdb_array_new(ng);
        HofDepth hof_depth_scope;
        for (int64_t g = 0; g < ng; g++) {
            JdbArray* grp = jdb_array_new((int64_t)gdata[(size_t)g].size());
            for (size_t j = 0; j < gdata[(size_t)g].size(); j++)
                put_kind(grp, (int64_t)j, gdata[(size_t)g][j], gkind[(size_t)g][j]);
            settle_kinds(grp);
            grp->flags |= vals->flags & (4 | 16);
            union { double d; int64_t i; } ug; ug.i = (int64_t)(intptr_t)grp;
            // The group lives as long as somebody holds it; the reducer's
            // answer may be the group itself, which the row then keeps.
            jdb_rc_new(grp, JD_TAG_ARR);
            g_hof_ret_tag = -1;
            g_hof_ret_fresh = false;
            set_arg_tags(JD_TAG_ARR);
            double reduced = call_compiled(reducer, ug.d);
            // A FUNC names the kind of its answer; a reducer that does not
            // answers the kind the compiler gave it.
            int32_t answer_tag = hof_answer_tag();
            if (answer_tag < 0) answer_tag = reduced_tag;
            union { double d; int64_t i; } ur0; ur0.d = reduced;
            // The group kept for good keeps the maps and rows it shares with
            // the values for good as well: no count of its own holds them.
            if (ur0.i == ug.i) {
                jdb_rc_pin(ug.i);
                jdb_rc_pin_cells(grp);
            }

            // For a holder that frees them, the row's texts are its own: a
            // copy of a text key, and the reducer's text answer, kept when it
            // made it fresh, else copied.
            double key = key_cell[(size_t)g];
            if (owned && key_kind[(size_t)g] == JD_TAG_STR) {
                const char* ks = decode_str(key);
                key = encode_str(jdb_str_own(ks ? ks : ""));
            }
            if (owned && answer_tag == JD_TAG_STR) reduced = hof_own_text(reduced);
            JdbArray* row = jdb_array_new(2);
            row->data[0] = key;
            row->data[1] = reduced;
            row->elem_tags = (int8_t*)malloc(2);
            row->elem_tags[0] = key_kind[(size_t)g];
            // The reducer's real return type (F64 for SUM/MEAN/..., STR/ARR for a
            // string/array-producing reducer like JOIN). reduced holds the punned
            // pointer for STR/ARR, so the per-cell tag drives the typed read.
            row->elem_tags[1] = (int8_t)answer_tag;
            // A mixed [key, number] row is tagged per-cell ONLY (flag 8). Do NOT
            // set the array-wide nested(bit0)/string(bit1) flags: bit0 would make
            // array walkers recurse into the numeric cell as a JdbArray* (crash),
            // and the per-cell tags already drive every typed read.
            row->flags |= 8;

            union { double d; int64_t i; } ur; ur.i = (int64_t)(intptr_t)row;
            r->data[g] = ur.d;
        }
        r->flags |= 1;  // rows are nested arrays
        if (ng > 0) {
            r->elem_tags = (int8_t*)malloc((size_t)ng);
            for (int64_t g = 0; g < ng; g++) r->elem_tags[g] = (int8_t)3;  // ARR
            r->flags |= 8;
        }
        return r;
    }, [] { return jdb_array_new(0); });
}

JdbArray* jdb_filter_fn(JdbMapFn fn, JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        std::vector<int64_t> keep;
        HofDepth hof_depth_scope;
        for (int64_t i = 0, n = arr->length; i < n && i < arr->length; i++) {
            hof_publish(arr, i);
            if (hof_truth(fn, cell_num(arr, i))) keep.push_back(i);
        }
        return hof_pick(arr, keep);
    }, [] { return jdb_array_new(0); });
}

// The kind of the answer of the last REDUCE walk on this thread.
static thread_local int32_t g_reduce_ret_tag = JD_TAG_F64;
int32_t jdb_reduce_ret_tag(void) { return g_reduce_ret_tag; }

// The accumulator walk of REDUCE over the cells from `first` on. The function
// is handed the accumulator with its kind (the start value's, then the kind
// of its own last answer) and the cell with the cell's.
static double reduce_from(JdbReduceFn fn, JdbArray* arr, double acc, int64_t first,
                          int32_t acc_tag, bool drops, bool text_answer) {
    HofDepth hof_depth_scope;
    // Whether acc is a text the walk made: it lets go of it once the next
    // answer is in, unless the function may keep its accumulator (drops is
    // false), and never of the start value, which is its caller's.
    bool made = false;
    g_hof_ret_tag = -1;
    g_hof_ret_fresh = false;
    for (int64_t i = first, n = arr->length; i < n && i < arr->length; i++) {
        hof_publish(arr, i);
        set_arg_tags(acc_tag, g_arg_tags[0]);
        const double prev = acc;
        const bool prev_made = made;
        acc = call_compiled(fn, acc, cell_num(arr, i));
        int32_t t = hof_answer_tag();
        acc_tag = t >= 0 ? t : JD_TAG_F64;
        made = drops && acc_tag == JD_TAG_STR;
        if (made) acc = hof_own_text(acc);
        if (prev_made) {
            union { double d; int64_t i; } up, ua; up.d = prev; ua.d = acc;
            if (up.i != ua.i) jdb_str_drop((char*)(intptr_t)up.i);
        }
    }
    // For a caller that takes a text, the answer is its to keep: the last
    // answer when the function made it fresh, otherwise a copy, also of the
    // start value when no step ran.
    if (acc_tag == JD_TAG_STR && !made && text_answer) acc = hof_own_text(acc);
    // A caller that takes a text gets one also when the start value or the
    // last answer was a number.
    else if (acc_tag != JD_TAG_STR && text_answer) acc = encode_str(jdb_double_to_str(acc));
    g_reduce_ret_tag = acc_tag;
    return acc;
}

double jdb_reduce_tagged_fn(JdbReduceFn fn, JdbArray* arr, double init, int32_t init_tag,
                            int32_t mode) {
    return jdb_guard([&]() -> double {
        // mode: 1 the walk may let go of the texts it made, 2 the caller takes
        // a text.
        g_reduce_ret_tag = init_tag;
        if (arr) return reduce_from(fn, arr, init, 0, init_tag, (mode & 1) != 0, (mode & 2) != 0);
        if (init_tag != JD_TAG_STR) return (mode & 2) ? encode_str(jdb_double_to_str(init)) : init;
        union { double d; int64_t i; } u; u.d = init;
        const char* s = (const char*)(intptr_t)u.i;
        u.i = (int64_t)(intptr_t)jdb_str_own(s ? s : "");
        return u.d;
    }, [] { return 0.0; });
}

// REDUCE with a start value that is a number.
double jdb_reduce_fn(JdbReduceFn fn, JdbArray* arr, double init) {
    return jdb_reduce_tagged_fn(fn, arr, init, JD_TAG_F64, 0);
}

// REDUCE without a start value: a first cell that is a number is the start
// and the walk begins at the second cell. A first cell that is a text
// raises: the walk carries a number between the calls. Any other first cell
// starts at 0.
double jdb_reduce_first_fn(JdbReduceFn fn, JdbArray* arr, int32_t mode) {
    return jdb_guard([&]() -> double {
        if (!arr) return (mode & 2) ? encode_str(jdb_double_to_str(0.0)) : 0.0;
        if (arr->length > 0 && cell_is_text(arr, 0))
            throw std::runtime_error("REDUCE: without a start value the first element must be a number or a truth value, it is a text; pass a start value");
        if (arr->length > 0 && cell_is_num(arr, 0))
            return reduce_from(fn, arr, arr->data[0], 1, cell_kind(arr, 0), (mode & 1) != 0, (mode & 2) != 0);
        return reduce_from(fn, arr, 0.0, 0, JD_TAG_F64, (mode & 1) != 0, (mode & 2) != 0);
    }, [] { return 0.0; });
}

// TAKE_WHILE(pred@, arr): longest prefix where pred(elem) is true.
JdbArray* jdb_take_while_fn(JdbMapFn pred, JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        std::vector<int64_t> keep;
        HofDepth hof_depth_scope;
        for (int64_t i = 0, n = arr->length; i < n && i < arr->length; i++) {
            hof_publish(arr, i);
            if (!hof_truth(pred, cell_num(arr, i))) break;
            keep.push_back(i);
        }
        return hof_pick(arr, keep);
    }, [] { return jdb_array_new(0); });
}

// DROP_WHILE(pred@, arr): drop the longest true-prefix, return the remainder.
JdbArray* jdb_drop_while_fn(JdbMapFn pred, JdbArray* arr) {
    return jdb_guard([&]() -> JdbArray* {
        if (!arr) return jdb_array_new(0);
        int64_t start = 0;
        HofDepth hof_depth_scope;
        const int64_t n = arr->length;
        while (start < n && start < arr->length) {
            hof_publish(arr, start);
            if (!hof_truth(pred, cell_num(arr, start))) break;
            start++;
        }
        std::vector<int64_t> keep;
        for (int64_t i = start; i < arr->length; i++) keep.push_back(i);
        return hof_pick(arr, keep);
    }, [] { return jdb_array_new(0); });
}

// OUTER(a, b, op) with a user funcref operator: a 2D table whose cell [i][j]
// is op(a[i], b[j]). The string-operator form ("+", "*", ...) goes through the
// VM bridge; this native path exists so a FUNC used as an operator (op@) can be
// called directly instead of by-name through the bridge (which can't resolve a
// compiled user function).
JdbArray* jdb_outer_fn(JdbArray* a, JdbArray* b, JdbReduceFn op) {
    return jdb_guard([&]() -> JdbArray* {
        if (!a || !b) return jdb_array_new(0);
        // The sizes as the call found them: an operator that pushes onto a
        // or b must not walk the answer past what it was made for.
        const int64_t na = a->length, nb = b->length;
        auto* r = jdb_array_new(na);
        HofDepth hof_depth_scope;
        for (int64_t i = 0; i < na && i < a->length; i++) {
            auto* row = jdb_array_new(nb);
            std::vector<int8_t> tags((size_t)nb, (int8_t)JD_TAG_F64);
            bool tagged = false;
            for (int64_t j = 0; j < nb && j < b->length; j++) {
                g_hof_ret_tag = -1;
                g_hof_ret_fresh = false;
                set_arg_tags(arg_kind(a, i), arg_kind(b, j));
                row->data[j] = call_compiled(op, cell_num(a, i), cell_num(b, j));
                int32_t t = hof_answer_tag();
                // A text answer may be one of a's or b's own cells: the row
                // keeps it as its own.
                if (t == JD_TAG_STR) row->data[j] = hof_own_text(row->data[j]);
                if (t >= 0) {
                    tags[(size_t)j] = (int8_t)t;
                    if (t != JD_TAG_F64) tagged = true;
                }
            }
            if (tagged) hof_tag_cells(row, tags);
            r->data[i] = encode_inner(row);
        }
        if (na > 0) r->flags |= 1;  // rows are nested arrays
        return r;
    }, [] { return jdb_array_new(0); });
}

} // extern "C"
