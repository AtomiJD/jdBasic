// vm_bridge.cpp - C-linkage bridge to the jdBasic VM for native executables.
// Compiled into jdbrt.dll. Wraps VM::call_function() with a simple C API.

#include "vm.h"
#include "vm_bridge.h"
#include "jdb_tags.h"
#include "jdb_stack.h"
#include "host_output.h"
#include "lexer.h"
#include "parser.h"
#include "compiler.h"
#include "async_task.h"
#include "jdb_module_path.h"
#include "channels.h"
#include "opengl.h"
#ifdef OPENGL
#include "scene_gl.h"
#endif
#include <cstring>
#include <deque>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <thread>
#include <atomic>
#include <memory>

#ifdef GFX
void gfx_shutdown();
void sound_shutdown();
#endif

// MSVC's _strdup is POSIX strdup with an underscore prefix. Map them so
// the call sites stay portable.
#if !defined(_WIN32)
#define _strdup strdup
#endif

// Map of char* buffers that came out of PACK$/binary I/O and may contain
// embedded nulls. jdrt_strlen consults this registry before falling back
// to strlen() so LEN$ reports the true byte length.
static std::unordered_map<const void*, size_t>& bin_lens() {
    static std::unordered_map<const void*, size_t> m;
    return m;
}
static std::mutex& bin_mx() { static std::mutex m; return m; }
// A whole number a double holds exactly: at most 53 bits between its highest
// and lowest set bit. Past that a native cell keeps the integer's bits.
static bool vm_int_exact(int64_t v) {
    uint64_t m = v < 0 ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
    if (m <= (1ULL << 53)) return true;
    while (!(m & 1)) m >>= 1;
    return m < (1ULL << 53);
}

// Defined next to jdrt_strlen below; declared here because the array and map
// converters above it need the length-aware char* to Value conversion. The
// linkage has to match the definition, which sits inside the extern "C" block.
extern "C" { JDRT_API void jdrt_register_binary(const char* s, int64_t n); }
extern "C" { static Value value_from_native_str(const char* s); }
extern "C" { static char* native_str_from_string(const std::string& s); }

// Forward declarations for module registrations
extern void register_sound_builtins(VM& vm);
extern void register_audiofx_builtins(VM& vm);
extern void register_midi_builtins(VM& vm);
extern void register_python_builtins(VM& vm);
extern void register_audioio_builtins(VM& vm);
extern void register_ffi_builtins(VM& vm);
extern void register_ai_builtins(VM& vm);
extern void register_numerics_builtins(VM& vm);
extern void register_llm_builtins(VM& vm);
#ifdef SQLITE
extern void register_sql_builtins(VM& vm);
#endif
#ifdef JDB_USE_UIA
extern void register_uia_builtins(VM& vm);
#endif
#ifdef COM
extern void register_com_builtins(VM& vm);
#include "com.h"
#endif
#ifdef HTTP
extern void register_http_builtins(VM& vm);
#endif
#ifdef NET
extern void register_net_builtins(VM& vm);
#endif
#ifdef USE_SERIAL
extern void register_serial_builtins(VM& vm);
#endif
#ifdef GFX
extern void register_graphics_builtins(VM& vm);
#endif
#ifdef OPENGL
extern void register_opengl_builtins(VM& vm);
extern void register_scene_builtins(VM& vm);
extern void register_tape_builtins(VM& vm);
#ifdef JOLT
extern void register_physics_builtins(VM& vm);
#endif
#endif
#ifdef IMGUI
extern void register_gui_builtins(VM& vm);
#endif
#ifdef TUI
extern void register_tui_natives(VM& vm);
#endif
#ifdef FORMS
extern void register_forms_builtins(VM& vm);
#endif

// DLL-local base directory for module imports. Non-static so graphics.cpp
// can extern-link it for asset-path resolution.
std::string g_base_dir = ".";

static void setup_parser_modules(Parser& parser) {
    // Minimal module reader for EVAL/EXECUTE
    parser.file_reader = [](const std::string& module_name) -> std::pair<std::string, std::string> {
        std::vector<std::string> candidates =
            jdb_modpath::candidates(module_name, g_base_dir);
        for (auto& cand : candidates) {
            std::ifstream f(cand);
            if (f.is_open()) {
                std::stringstream ss; ss << f.rdbuf();
                return {ss.str(), cand};
            }
        }
        return {"", ""};
    };
}

static void run_on_vm(VM& vm, const std::string& source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    setup_parser_modules(parser);
    auto ast = parser.parse();
    Compiler compiler;
    compiler.seed_globals(vm.get_global_names());
    compiler.seed_declared_globals(vm.dim_globals);
    compiler.compile(ast);
    vm.dim_globals.insert(compiler.declared_globals().begin(), compiler.declared_globals().end());
    vm.run_code(compiler.main_chunk(), compiler.functions());
}

// Internal: set up all builtins on a VM (mirrors main.cpp setup_dynamic_code)
static void setup_all_builtins(VM& vm) {
    vm.setup_builtins = setup_all_builtins;
    // While the compiled program captures its output, PRINT of the VM goes
    // into the program's stdout, which the capture holds; otherwise it goes
    // to std::cout of this library's C runtime. OUTPUT.CAPTURE_BEGIN inside
    // the VM stacks its own handler on top of this one and restores it.
    vm.on_output = [](const std::string& s) {
        auto write = host_output::write_hook.load();
        if (write && host_output::capture_depth.load() > 0) write(s.data(), s.size());
        else std::cout << s;
    };
    vm.on_execute = [](VM& v, const std::string& code) {
        run_on_vm(v, code + "\n");
    };
    vm.on_eval = [](VM& v, const std::string& expr) -> Value {
        std::string code = "LET __EVAL_RESULT__ = " + expr + "\n";
        run_on_vm(v, code);
        auto& names = v.get_global_names();
        auto& globals = v.get_globals();
        auto it = names.find("__EVAL_RESULT__");
        if (it != names.end() && it->second < globals.size())
            return globals[it->second];
        return Value::make_none();
    };

    // Builtins registered between ++ and -- of thread_bound_depth belong to
    // the program's thread; an ASYNC FUNC refuses them (see main.cpp).
#ifdef COM
    ++vm.thread_bound_depth;
    register_com_builtins(vm);
    --vm.thread_bound_depth;
#endif
#ifdef HTTP
    register_http_builtins(vm);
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
    // These compile to empty stubs without FX / MINIAUDIO / MIDI / PYTHON,
    // so the calls are unconditional like register_sound_builtins above.
    register_audiofx_builtins(vm);
    register_midi_builtins(vm);
    register_python_builtins(vm);
    register_audioio_builtins(vm);
    --vm.thread_bound_depth;
    register_ffi_builtins(vm);
    register_ai_builtins(vm);
    register_numerics_builtins(vm);
    register_llm_builtins(vm);
#ifdef SQLITE
    register_sql_builtins(vm);
#endif
#ifdef JDB_USE_UIA
    register_uia_builtins(vm);
#endif
}

// The last error of the bridge: its text and, when the error carries one,
// the ERR code the compiled program sees (0 = none carried, ERR is 1). A
// plain text assigned to it carries no code. An error is pending from the
// assignment until clear(), also when its text is empty.
struct BridgeError {
    std::string text;
    int64_t code = 0;
    bool pending = false;
    BridgeError& operator=(const std::string& s) { text = s; code = 0; pending = true; return *this; }
    BridgeError& operator=(const char* s) { text = s ? s : ""; code = 0; pending = true; return *this; }
    bool empty() const { return !pending; }
    void clear() { text.clear(); code = 0; pending = false; }
    const char* c_str() const { return text.c_str(); }
};

// One VM instance per jdrt_init() caller, plus the side tables used to
// translate between VM Values and the integer handles the native-compiled
// code can store in i64 variables.
struct JdRTImpl {
    VM vm;
    BridgeError last_error;
    std::unordered_map<int64_t, Value> value_store;
    int64_t next_handle = 1;            // positive - frame-temp, swept
    int64_t next_persistent = -1;       // negative - persistent, never swept
    std::unordered_map<int64_t, int64_t> handle_owner;  // persistent key -> variable (jdrt_adopt_handle)
    std::unordered_set<int64_t> foreach_temps;          // arrays jdrt_foreach_begin built to walk
    JdrtEventDispatch user_event_dispatch = nullptr;

    int64_t store_value(Value v) {
        int64_t h = next_handle++;
        value_store[h] = std::move(v);
        return h;
    }

    // Promote a frame-temp value to a persistent key so it survives
    // jdrt_frame_end sweeps. Used when a VM handle is stored into a
    // long-lived container (NATIVE_MAP, ARRAY) - without this the
    // sweep at the end of the enclosing DO-loop iteration would erase
    // the value, and the next iteration's read would fault.
    int64_t store_persistent(Value v) {
        int64_t h = next_persistent--;
        value_store[h] = std::move(v);
        return h;
    }
};

// Helper: convert double args to Value vector
static std::vector<Value> args_to_values(const double* args, int nargs) {
    std::vector<Value> vargs;
    vargs.reserve(nargs);
    for (int i = 0; i < nargs; i++)
        vargs.push_back(Value::make_f64(args[i]));
    return vargs;
}

extern "C" {

// A compiled program calls jdrt_init() once and keeps the handle in a module
// global, so every ASYNC task reaches the bridge through it. JdRTImpl holds a
// VM, a value_store and a non-atomic next_handle, none of which is safe to
// share across threads, so each thread gets its own instance.
//
// The bridge VM carries builtins only (no user functions, no globals), which
// makes a per-thread instance equivalent, and no handle crosses a thread:
// whichever thread stores a Value is the one that reads it back.
static JdRTImpl* g_primary_rt = nullptr;
static std::thread::id g_primary_thread;

// TRUE on a thread jdrt_async_spawn started for an ASYNC FUNC: its bridge
// VM runs a task and refuses the builtins of the program's thread.
static thread_local bool tls_runs_task = false;

// Deliberately leaked: a thread_local with a non-trivial destructor is torn
// down inside DLL unload, where the VM's own statics may already be gone.
// A worker's bridge state lives as long as its thread and the process ends
// shortly after, so the leak is bounded by the number of ASYNC tasks.
static JdRTImpl* thread_rt() {
    static thread_local JdRTImpl* tls = nullptr;
    if (!tls) {
        tls = new JdRTImpl();
        tls->vm.runs_task = tls_runs_task;
        setup_all_builtins(tls->vm);
        if (tls_runs_task) tls->vm.refuse_thread_bound();
        // Events raised on a worker still reach the program's handlers.
        if (g_primary_rt && g_primary_rt->user_event_dispatch)
            tls->vm.user_event_dispatch = g_primary_rt->vm.user_event_dispatch;
        if (g_primary_rt && g_primary_rt->vm.compiled_call_hook)
            tls->vm.compiled_call_hook = g_primary_rt->vm.compiled_call_hook;
    }
    return tls;
}

// Entry points take the handle the compiled code holds; on the thread that
// created it that IS the right state, on any other thread it is shared
// mutable state and gets replaced by the caller's own.
// Set while a compiled function runs on behalf of a builtin (an HTTP
// handler on a worker thread): the program's own state is the one it
// reads and writes, so the values it stores stay reachable afterwards.
static thread_local bool tls_use_primary = false;

// The info map an event handler was handed, while it runs. A compiled handler
// receives a copy built on its own side of the bridge, so what it writes has
// to be carried back into the object the raiser still holds. That is how an
// event is answered at all: UNLOAD reading back cancel is the first answer,
// and any later one travels the same way.
static thread_local ObjectObj* tls_event_info = nullptr;


// The bridge state of the calling thread: the program's own on its main
// thread and while a compiled function runs for a builtin, a worker's
// otherwise.
static inline JdRTImpl* current_rt() {
    if (g_primary_rt && (tls_use_primary || std::this_thread::get_id() == g_primary_thread))
        return g_primary_rt;
    return thread_rt();
}

static inline JdRTImpl* resolve_rt(JdRT handle) {
    auto* rt = (JdRTImpl*)handle;
    if (rt == g_primary_rt && std::this_thread::get_id() != g_primary_thread &&
        !tls_use_primary)
        return thread_rt();
    return rt;
}

// An error caught from the VM: a failed task's error carries the code its
// function raised, any other error none.
static void note_error(JdRTImpl* rt, const std::exception& e) {
    rt->last_error = e.what();
    if (auto* failed = dynamic_cast<const AsyncTaskError*>(&e))
        rt->last_error.code = (int64_t)failed->code;
}

// Compiled code has no unwind tables, so no exception may leave an entry it
// calls: what body throws becomes the bridge's last error, which the program
// reads after the statement, and fail() is answered instead.
static void bridge_report(JdRT handle, const std::exception& e) {
    if (!handle) return;
    if (auto* rt = resolve_rt(handle)) note_error(rt, e);
}

static void bridge_report_text(JdRT handle, const char* msg) {
    if (!handle) return;
    if (auto* rt = resolve_rt(handle)) rt->last_error = msg;
}

}  // extern "C": the guards are templates

template <class F, class G>
static auto bridge_guard(JdRT handle, F&& body, G&& fail) -> decltype(body()) {
    try {
        return body();
    } catch (const std::exception& e) {
        bridge_report(handle, e);
    } catch (...) {
        bridge_report_text(handle, "Internal error in the runtime");
    }
    return fail();
}

template <class F>
static void bridge_guard_void(JdRT handle, F&& body) {
    try {
        body();
    } catch (const std::exception& e) {
        bridge_report(handle, e);
    } catch (...) {
        bridge_report_text(handle, "Internal error in the runtime");
    }
}

extern "C" {

JDRT_API JdRT jdrt_init(void) {
    auto* rt = new JdRTImpl();
    setup_all_builtins(rt->vm);
    if (!g_primary_rt) {
        g_primary_rt = rt;
        g_primary_thread = std::this_thread::get_id();
        // The compiled program runs on this thread from here on and holds
        // the VM's exec lock while it does: an HTTP handler, whose compiled
        // code reads the same globals, runs only while it waits (SLEEP,
        // HTTP.SERVER.WAIT).
        rt->vm.exec_lock.acquire();
        rt->vm.exec_lock.make_home();
    }
    return (JdRT)rt;
}

// A wait of the compiled program (SLEEP): HTTP handlers may run meanwhile.
JDRT_API int jdrt_exec_yield_begin(void) {
    return g_primary_rt ? g_primary_rt->vm.exec_lock.yield_begin() : 0;
}

JDRT_API void jdrt_exec_yield_end(int depth) {
    if (g_primary_rt) g_primary_rt->vm.exec_lock.yield_end(depth);
}

// On a thread of an ASYNC FUNC, the error a statement of the program's
// thread raises there (the one its refused builtins raise); NULL on any
// other thread. The text lives until the next call on the same thread.
JDRT_API const char* jdrt_task_refusal(const char* name) {
    if (!tls_runs_task) return nullptr;
    static thread_local std::string msg;
    msg = VM::thread_bound_refusal(name ? name : "");
    return msg.c_str();
}

// The program's end, as in the interpreter: the windows, the GL contexts and
// the audio device close while the process is whole. Left to the DLL's atexit
// handler they close after the graphics driver has gone.
JDRT_API void jdrt_close_devices(void) {
#ifdef OPENGL
    opengl_shutdown();
    scene::close_hidden_context();
#endif
#ifdef GFX
    sound_shutdown();
    gfx_shutdown();
#endif
}

JDRT_API void jdrt_shutdown(JdRT handle) {
    if ((JdRTImpl*)handle == g_primary_rt) jdrt_close_devices();
    delete (JdRTImpl*)handle;
}

JDRT_API double jdrt_call_f64(JdRT handle, const char* name,
                               const double* args, int nargs) {
    auto* rt = resolve_rt(handle);
    try {
        auto vargs = args_to_values(args, nargs);
        Value result = rt->vm.call_function(name, vargs);
        rt->last_error.clear();
        return result.to_double();
    } catch (const std::exception& e) {
        note_error(rt, e);
        return 0.0;
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
        return 0.0;
    }
}

JDRT_API char* jdrt_call_str(JdRT handle, const char* name,
                              const double* args, int nargs) {
    auto* rt = resolve_rt(handle);
    try {
        auto vargs = args_to_values(args, nargs);
        Value result = rt->vm.call_function(name, vargs);
        rt->last_error.clear();
        return native_str_from_string(result.to_string());
    } catch (const std::exception& e) {
        note_error(rt, e);
        return _strdup("");
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
        return _strdup("");
    }
}

JDRT_API void jdrt_call_void(JdRT handle, const char* name,
                              const double* args, int nargs) {
    auto* rt = resolve_rt(handle);
    try {
        auto vargs = args_to_values(args, nargs);
        rt->vm.call_function(name, vargs);
        rt->last_error.clear();
    } catch (const std::exception& e) {
        note_error(rt, e);
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
    }
}

JDRT_API void jdrt_free(void* ptr) {
    free(ptr);
}

// Must stay layout-compatible with JdbArray in jdb_runtime.cpp; duplicated
// so the bridge does not pull the whole runtime header in.
// bit 3 (= 8) marks per-element tag arrays added 2026-05-04 for ARRAY_LITERAL
// containing map-lookup elements; elem_tags is allocated only when bit 3 set.
struct JdbArrayFwd {
    double* data;
    int64_t length;
    int32_t flags;
    int8_t* elem_tags;
    int64_t capacity;
    void* parent;
};

// flags bit 0: element doubles are pointers punned as f64.
// flags bit 1: those pointers are char* strings (else JdbArray* nested).
// flags bit 2: elements are bool (TRUE/FALSE rendering vs 1/0).
// flags bit 3: per-element JdTag carried in elem_tags (mixed-type literals).
// flags bit 4: elements are Unix-epoch dates (formatted rendering vs a number).
//   The VM marks a date with a subtype on the value; the native side has no
//   tag for one, so an array-wide bit carries what the cells mean.
// Heuristic: distinguish a real f64 number from an f64-punned pointer.
// Userspace pointers on Linux/Windows x86_64 sit below 2^47. Any finite
// f64 with non-zero magnitude has its exponent bits set high enough that
// the raw bit pattern is at least 2^52, well above the pointer range.
// Used by jdbarray_to_value to walk mixed-type arrays where the JdbArray
// flags say "has pointers" but individual cells may carry either kind.
static inline bool bits_look_like_ptr(double d) {
    union { double d; uint64_t u; } u; u.d = d;
    return u.u != 0 && u.u < (1ULL << 47);
}

struct JdbMapFwd;
static Value jdbmap_to_value(JdbMapFwd* m);

struct CyclicMap : std::runtime_error {
    CyclicMap() : std::runtime_error("A map that refers back to itself cannot be converted") {}
};
// What jdrt_map_to_handle answers for such a map. No value is ever stored
// under this key; a builtin that receives it raises instead of running.
static constexpr int64_t CYCLIC_MAP_HANDLE = INT64_MIN;
// The same for a map nested deeper than the copy can follow.
static constexpr int64_t TOO_DEEP_MAP_HANDLE = INT64_MIN + 1;

JDRT_API void jdrt_event_writeback(void* map) {
    if (!tls_event_info || !map) return;
    bridge_guard_void((JdRT)current_rt(), [&] {
        Value back = jdbmap_to_value((JdbMapFwd*)map);
        auto* src = back.as_object();
        if (!src) return;
        for (auto& field : src->fields) tls_event_info->set(field.first, field.second);
    });
}

// A TYPE instance of the compiled program, copied into an object with its
// __TYPE__ and members. The program's runtime names the members; an instance
// nested past the limit, or met with no walker set, is an empty object. An
// instance met again within one crossing is the object made for it the
// first time, so a shared member is copied once; a member that points back
// to an instance still being copied is an empty object.
static JdrtInstanceWalk g_instance_walk = nullptr;
static Value jdbarray_to_value(JdbArrayFwd* arr);
static Value instance_to_value(const void* inst) {
    static thread_local int depth = 0;
    static thread_local std::unordered_map<const void*, Value> seen;
    static thread_local std::unordered_set<const void*> open;
    if (inst) {
        auto met = seen.find(inst);
        if (met != seen.end()) return met->second;
    }
    Value v = Value::make_object();
    if (!inst || !g_instance_walk || depth > 32 || !open.insert(inst).second) return v;
    struct Leave { ~Leave() { if (--depth == 0) { seen.clear(); open.clear(); } } } leave;
    struct Ctx { ObjectObj* obj; std::exception_ptr failed; } ctx{ v.as_object(), nullptr };
    depth++;
    g_instance_walk(inst, [](void* c, const char* key, int64_t bits, int32_t tag) {
        Ctx* ctx = (Ctx*)c;
        if (ctx->failed) return;
        try {
            Value cell;
            double d;
            memcpy(&d, &bits, sizeof d);
            switch (static_cast<JdTag>(tag)) {
                case JdTag::I64:  cell = Value::make_i64(bits); break;
                case JdTag::BOOL: cell = Value::make_bool(bits != 0); break;
                case JdTag::STR:  cell = value_from_native_str((const char*)(intptr_t)bits); break;
                case JdTag::ARR:  cell = jdbarray_to_value((JdbArrayFwd*)(intptr_t)bits); break;
                case JdTag::NATIVE_MAP: cell = jdbmap_to_value((JdbMapFwd*)(intptr_t)bits); break;
                case JdTag::OBJ: cell = instance_to_value((const void*)(intptr_t)bits); break;
                case JdTag::NONE: cell = Value::make_none(); break;
                case JdTag::DATE: cell = Value::make_date(d); break;
                default:          cell = Value::make_f64(d); break;
            }
            ctx->obj->set(std::string(key ? key : ""), std::move(cell));
        } catch (...) {
            ctx->failed = std::current_exception();
        }
    }, &ctx);
    if (ctx.failed) std::rethrow_exception(ctx.failed);
    open.erase(inst);
    seen.emplace(inst, v);
    return v;
}

static Value jdbarray_to_value(JdbArrayFwd* arr) {
    check_walk_depth();
    if (!arr) return Value::make_array();
    Value r = Value::make_array();
    auto* out = r.as_array();
    out->elements.reserve(arr->length);
    bool has_tagged = (arr->flags & 8) != 0 && arr->elem_tags != nullptr;
    bool has_ptr = (arr->flags & 1) != 0;
    bool has_string = (arr->flags & 2) != 0;
    bool has_bool = (arr->flags & 4) != 0;
    bool has_date = (arr->flags & 16) != 0;
    for (int64_t i = 0; i < arr->length; i++) {
        double d = arr->data[i];
        if (has_tagged) {
            // Per-cell tags from the tagged ARRAY_LITERAL path. This is
            // what makes vo's GUI.COMBO pick up the actual string items
            // when its third arg is a map-stored array of mixed type.
            int8_t t = arr->elem_tags[i];
            union { double d; int64_t i; } u; u.d = d;
            if (t == jd_tag(JdTag::STR)) {
                const char* p = (const char*)(intptr_t)u.i;
                out->elements.push_back(p ? value_from_native_str(p) : Value::make_none());
            } else if (t == jd_tag(JdTag::ARR)) {
                JdbArrayFwd* inner = (JdbArrayFwd*)(intptr_t)u.i;
                out->elements.push_back(inner ? jdbarray_to_value(inner) : Value::make_none());
            } else if (t == jd_tag(JdTag::OBJ)) {
                out->elements.push_back(instance_to_value((const void*)(intptr_t)u.i));
            } else if (t == jd_tag(JdTag::BOOL)) {
                out->elements.push_back(Value::make_bool(d != 0.0));
            } else if (t == jd_tag(JdTag::NATIVE_MAP)) {
                JdbMapFwd* m = (JdbMapFwd*)(intptr_t)u.i;
                out->elements.push_back(m ? jdbmap_to_value(m) : Value::make_none());
            } else if (t == jd_tag(JdTag::VM_HANDLE)) {
                auto* rt = current_rt();
                auto it = rt->value_store.find(u.i);
                out->elements.push_back(it != rt->value_store.end() ? it->second
                                                                    : Value::make_none());
            } else if (t == jd_tag(JdTag::I64)) {
                // An I64 cell holds the integer's bits.
                out->elements.push_back(Value::make_i64(u.i));
            } else if (t == jd_tag(JdTag::NONE)) {
                out->elements.push_back(Value::make_none());
            } else if (t == jd_tag(JdTag::DATE)) {
                out->elements.push_back(Value::make_date(d));
            } else if (has_date) {
                out->elements.push_back(Value::make_date(d));
            } else {
                // F64 - numeric.
                out->elements.push_back(Value::make_f64(d));
            }
            continue;
        }
        if (has_ptr && bits_look_like_ptr(d)) {
            union { double d; int64_t i; } u; u.d = d;
            void* p = (void*)(intptr_t)u.i;
            if (!p) {
                out->elements.push_back(Value::make_none());
                continue;
            }
            if (has_string) {
                out->elements.push_back(value_from_native_str((const char*)p));
            } else {
                // Nested array: recurse
                out->elements.push_back(jdbarray_to_value((JdbArrayFwd*)p));
            }
        } else if (has_bool) {
            // Comparison-result array (flags bit2): cells are 0/1 booleans.
            out->elements.push_back(Value::make_bool(d != 0.0));
        } else if (has_date) {
            out->elements.push_back(Value::make_date(d));
        } else {
            // Either uniform f64 array, or a numeric cell inside a mixed-
            // type literal like [1, "x", 3] - the bit pattern reveals it
            // as a real number despite the array-level has_ptr flag.
            out->elements.push_back(Value::make_f64(d));
        }
    }
    return r;
}

// Decode the {args, tags} wire format into VM Values. Only the tags that
// appear on the wire are handled here - NATIVE_MAP never crosses the
// bridge (codegen downgrades it to I64) and RUNTIME is unpacked by the
// caller into one of the concrete tags below.
static std::vector<Value> typed_args_to_values(JdRTImpl* rt, const int64_t* args, const int32_t* tags, int nargs) {
    std::vector<Value> vargs;
    vargs.reserve(nargs);
    for (int i = 0; i < nargs; i++) {
        switch (static_cast<JdTag>(tags[i])) {
            case JdTag::I64: {
                vargs.push_back(Value::make_i64(args[i]));
                break;
            }
            case JdTag::F64: {
                double d;
                memcpy(&d, &args[i], sizeof(double));
                vargs.push_back(Value::make_f64(d));
                break;
            }
            case JdTag::STR: {
                const char* s = (const char*)(intptr_t)args[i];
                if (!s) { vargs.push_back(Value::make_string("")); break; }
                int64_t blen;
                {
                    std::lock_guard<std::mutex> lk(bin_mx());
                    auto it = bin_lens().find((const void*)s);
                    blen = (it != bin_lens().end()) ? (int64_t)it->second : -1;
                }
                if (blen >= 0)
                    vargs.push_back(Value::make_string(std::string(s, (size_t)blen)));
                else
                    vargs.push_back(Value::make_string(s));
                break;
            }
            case JdTag::ARR: {
                JdbArrayFwd* arr = (JdbArrayFwd*)(intptr_t)args[i];
                vargs.push_back(jdbarray_to_value(arr));
                break;
            }
            case JdTag::NATIVE_MAP: {
                // A runtime-tagged value read off a native JdbMap* carries
                // the map pointer itself; it becomes a Value the way a
                // statically typed map argument does.
                vargs.push_back(jdbmap_to_value((JdbMapFwd*)(intptr_t)args[i]));
                break;
            }
            case JdTag::OBJ:
                vargs.push_back(instance_to_value((const void*)(intptr_t)args[i]));
                break;
            case JdTag::VM_HANDLE: {
                if (args[i] == CYCLIC_MAP_HANDLE) throw CyclicMap();
                if (args[i] == TOO_DEEP_MAP_HANDLE) throw WalkTooDeep();
                auto it = rt->value_store.find(args[i]);
                if (it != rt->value_store.end())
                    vargs.push_back(it->second);
                else
                    vargs.push_back(Value::make_none());
                break;
            }
            case JdTag::BOOL: {
                // Wire carries the bool as a 0/1 integer. Without this case it
                // fell through to default and memcpy'd the i64 bits into a
                // double (1 -> the denormal 5e-324), not the boolean.
                vargs.push_back(Value::make_bool(args[i] != 0));
                break;
            }
            case JdTag::DATE: {
                double d;
                memcpy(&d, &args[i], sizeof(double));
                vargs.push_back(Value::make_date(d));
                break;
            }
            case JdTag::NONE:
                vargs.push_back(Value::make_none());
                break;
            case JdTag::FUNCREF:
            case JdTag::RUNTIME:
            default: {
                double d;
                memcpy(&d, &args[i], sizeof(double));
                vargs.push_back(Value::make_f64(d));
                break;
            }
        }
    }
    return vargs;
}

JDRT_API double jdrt_call_typed_f64(JdRT handle, const char* name,
                                     const int64_t* args, const int32_t* tags, int nargs) {
    auto* rt = resolve_rt(handle);
    try {
        auto vargs = typed_args_to_values(rt, args, tags, nargs);
        Value result = rt->vm.call_function(name, vargs);
        rt->vm.event_poll();
        rt->last_error.clear();
        return result.to_double();
    } catch (const std::exception& e) {
        note_error(rt, e);
        return 0.0;
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
        return 0.0;
    }
}

static void register_binary_string(const char* s, size_t n) {
    if (!s || n == 0) return;
    // Plain C strings don't need an entry - strlen already gets it right.
    if (strlen(s) == n) return;
    std::lock_guard<std::mutex> lk(bin_mx());
    bin_lens()[(const void*)s] = n;
}

// Called by the native runtime's jdb_len_str before it falls back to
// strlen. Returns -1 for unregistered buffers.
JDRT_API int64_t jdrt_strlen(const char* s) {
    if (!s) return 0;
    std::lock_guard<std::mutex> lk(bin_mx());
    auto it = bin_lens().find((const void*)s);
    if (it != bin_lens().end()) return (int64_t)it->second;
    return -1;
}

// A char* crossing into a VM Value: take the registered byte length when
// the buffer holds an interior NUL, so binary content (PACK$, BINREADER$,
// a ZIP entry) keeps every byte instead of stopping at the first zero.
static Value value_from_native_str(const char* s) {
    if (!s) return Value::make_string("");
    int64_t n = jdrt_strlen(s);
    if (n >= 0) return Value::make_string(std::string(s, (size_t)n));
    return Value::make_string(s);
}

// Memory a value crossing the bridge cannot do without is gone: as in the
// runtime, nothing can go on.
static void* bridge_must(void* p) {
    if (p) return p;
    fputs("Out of memory", stderr);
    fputc(10, stderr);
    exit(7);
}

// The way back: a VM string handed to compiled code as a char*. Copies the
// whole std::string and registers the length when it holds an interior NUL,
// so LEN and the next concat on the native side still see all of it.
static char* native_str_from_string(const std::string& s) {
    char* r = (char*)bridge_must(malloc(s.size() + 1));
    if (!s.empty()) memcpy(r, s.data(), s.size());
    r[s.size()] = '\0';
    if (s.size() != strlen(r)) jdrt_register_binary(r, (int64_t)s.size());
    return r;
}

// Exposed so the jdb_runtime helpers (MID$, LEFT$, RIGHT$, REPLACE$, ...)
// can record their own result lengths when they produce buffers that
// contain embedded NULs. Without this, slicing a binary buffer (BINREADER$
// content, PACK$ output) loses the length the moment it passes through
// MID$ - downstream BYTEAT/MID$/INSTR calls would then trip over the
// strlen fallback at the first 0x00 byte.
JDRT_API void jdrt_register_binary(const char* s, int64_t n) {
    if (!s || n <= 0) return;
    if (strlen(s) == (size_t)n) return;
    std::lock_guard<std::mutex> lk(bin_mx());
    bin_lens()[(const void*)s] = (size_t)n;
}

// Called just before a buffer is freed. Without this the entry outlives the
// allocation, and the next malloc that lands on the same address inherits a
// byte length that has nothing to do with it.
JDRT_API void jdrt_forget_binary(const char* s) {
    if (!s) return;
    std::lock_guard<std::mutex> lk(bin_mx());
    bin_lens().erase((const void*)s);
}

// Frees a string the bridge handed out. The DLL and a compiled program each
// carry their own C runtime, so a buffer goes back to the malloc that made it.
JDRT_API void jdrt_str_free(char* s) {
    if (!s) return;
    jdrt_forget_binary(s);
    free(s);
}

JDRT_API char* jdrt_call_typed_str(JdRT handle, const char* name,
                                    const int64_t* args, const int32_t* tags, int nargs) {
    auto* rt = resolve_rt(handle);
    try {
        auto vargs = typed_args_to_values(rt, args, tags, nargs);
        Value result = rt->vm.call_function(name, vargs);
        rt->vm.event_poll();
        rt->last_error.clear();
        if (result.type == ValueType::STRING) {
            // memcpy preserves embedded nulls (PACK$, binary I/O) that
            // strcpy would truncate; register the length so LEN$ can
            // recover it later.
            const std::string& s = result.as_string()->data;
            char* buf = (char*)bridge_must(malloc(s.size() + 1));
            memcpy(buf, s.data(), s.size());
            buf[s.size()] = '\0';
            register_binary_string(buf, s.size());
            return buf;
        }
        return native_str_from_string(result.to_string());
    } catch (const CyclicMap& e) {
        // NODE.PACK$ words it as its own depth limit, as the interpreter does.
        rt->last_error = strcmp(name, "NODE.PACK$") == 0
            ? "NODE.PACK: nested deeper than 64 levels" : e.what();
        return _strdup("");
    } catch (const std::exception& e) {
        note_error(rt, e);
        return _strdup("");
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
        return _strdup("");
    }
}

JDRT_API void jdrt_call_typed_void(JdRT handle, const char* name,
                                    const int64_t* args, const int32_t* tags, int nargs) {
    auto* rt = resolve_rt(handle);
    try {
        auto vargs = typed_args_to_values(rt, args, tags, nargs);
        rt->vm.call_function(name, vargs);
        rt->vm.event_poll();
        rt->last_error.clear();
    } catch (const std::exception& e) {
        note_error(rt, e);
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
    }
}

JDRT_API int64_t jdrt_call_typed_obj(JdRT handle, const char* name,
                                     const int64_t* args, const int32_t* tags, int nargs) {
    auto* rt = resolve_rt(handle);
    try {
        auto vargs = typed_args_to_values(rt, args, tags, nargs);
        Value result = rt->vm.call_function(name, vargs);
        rt->last_error.clear();
        return rt->store_value(std::move(result));
    } catch (const std::exception& e) {
        note_error(rt, e);
        return 0;
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
        return 0;
    }
}

JDRT_API void jdrt_release_value(JdRT handle, int64_t val_handle) {
    auto* rt = resolve_rt(handle);
    rt->value_store.erase(val_handle);
}

// Snapshot next_handle at loop start; anything allocated between begin
// and end is a frame-local temporary and gets swept at end so
// value_store doesn't grow unbounded across frames.
JDRT_API int64_t jdrt_frame_begin(JdRT handle) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        return rt->next_handle;
    }, [] { return 0; });
}

// Frame temps are exactly the keys watermark..next_handle-1. A loop sweeps
// every few passes with the watermark of its start, so the range grows with
// the loop while most of its keys are gone already: the sweep walks the
// range or value_store, whichever is smaller. Negative keys are persistent
// (jdrt_promote_handle) and are never in the range.
JDRT_API void jdrt_frame_end(JdRT handle, int64_t watermark) {
    bridge_guard_void(handle, [&] {
        auto* rt = resolve_rt(handle);
        if (rt->value_store.empty()) return;
        int64_t first = watermark > 0 ? watermark : 1;
        if (rt->next_handle - first > (int64_t)rt->value_store.size()) {
            // The values leave the map before any of them is destroyed: a
            // TYPE's DISPOSE may reach the bridge and erase other keys.
            std::vector<Value> swept;
            int64_t last = rt->next_handle;
            for (auto it = rt->value_store.begin(); it != rt->value_store.end();) {
                if (it->first >= first && it->first < last) {
                    swept.push_back(std::move(it->second));
                    it = rt->value_store.erase(it);
                } else {
                    ++it;
                }
            }
            return;
        }
        for (int64_t h = first; h < rt->next_handle; ++h)
            rt->value_store.erase(h);
    });
}

// Re-store a frame-temp handle's Value at a persistent (negative) key
// and return the new key. The original temp key is left in place - the
// next jdrt_frame_end will sweep it. Idempotent on already-persistent
// handles (returns the input key unchanged).
JDRT_API int64_t jdrt_promote_handle(JdRT handle, int64_t h) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        // A container now holds the key as well: the variable that adopted it
        // no longer owns it alone and must not release it on reassignment.
        if (h < 0) { rt->handle_owner.erase(h); return h; }
        if (h == 0) return h;
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end()) return h;
        return rt->store_persistent(it->second);
    }, [] { return 0; });
}

// A VM handle assigned to a variable: the variable gets a persistent copy
// of its own, so the sweep at the end of a DO-loop pass cannot take the
// value away. The copy the variable held before is released when this
// variable made it (owner is a number per variable), so a loop that keeps
// reassigning does not grow value_store.
JDRT_API int64_t jdrt_adopt_handle(JdRT handle, int64_t owner, int64_t old_key, int32_t old_tag, int64_t h) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        if (h == 0 || (h == old_key && old_tag == jd_tag(JdTag::VM_HANDLE))) return h;
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end()) return h;
        int64_t k = rt->store_persistent(it->second);
        rt->handle_owner[k] = owner;
        if (owner != 0 && old_tag == jd_tag(JdTag::VM_HANDLE) && old_key < 0) {
            auto o = rt->handle_owner.find(old_key);
            if (o != rt->handle_owner.end() && o->second == owner) {
                rt->handle_owner.erase(o);
                rt->value_store.erase(old_key);
            }
        }
        return k;
    }, [] { return 0; });
}

// A VM array as a native array for SELECT, FILTER and the other loops that
// call a function per element: strings and numbers become native cells,
// every other element a persistent VM handle, each cell with its own tag.
JDRT_API void* jdrt_handle_to_hof_array(JdRT handle, int64_t h) {
    return bridge_guard(handle, [&]() -> void* {
        auto* rt = resolve_rt(handle);
        auto* r = (JdbArrayFwd*)bridge_must(malloc(sizeof(JdbArrayFwd)));
        r->data = nullptr;
        r->length = 0;
        r->flags = 0;
        r->elem_tags = nullptr;
        r->capacity = 0;
        r->parent = nullptr;
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end() || it->second.type != ValueType::ARRAY) return r;
        Value whole = it->second;
        auto* arr = whole.as_array();
        int64_t n = (int64_t)arr->elements.size();
        r->length = n;
        r->capacity = n > 0 ? n : 1;
        r->data = (double*)bridge_must(calloc((size_t)r->capacity, sizeof(double)));
        r->elem_tags = (int8_t*)bridge_must(malloc((size_t)r->capacity));
        bool any_ptr = false;
        for (int64_t i = 0; i < n; i++) {
            const Value& e = arr->elements[(size_t)i];
            union { int64_t i; double d; } u;
            if (e.type == ValueType::STRING) {
                u.i = (int64_t)(intptr_t)native_str_from_string(e.as_string()->data);
                r->data[i] = u.d;
                r->elem_tags[i] = (int8_t)jd_tag(JdTag::STR);
                any_ptr = true;
            } else if (e.type == ValueType::NONE) {
                r->data[i] = 0.0;
                r->elem_tags[i] = (int8_t)jd_tag(JdTag::NONE);
            } else if (e.type == ValueType::BOOLEAN) {
                r->data[i] = e.to_int() ? 1.0 : 0.0;
                r->elem_tags[i] = (int8_t)jd_tag(JdTag::BOOL);
            } else if (e.type == ValueType::INT64 || e.type == ValueType::INT32 ||
                       e.type == ValueType::INT16 || e.type == ValueType::BYTE) {
                int64_t iv = e.to_int();
                if (vm_int_exact(iv)) {
                    r->data[i] = (double)iv;
                    r->elem_tags[i] = (int8_t)jd_tag(JdTag::F64);
                } else {
                    u.i = iv;
                    r->data[i] = u.d;
                    r->elem_tags[i] = (int8_t)jd_tag(JdTag::I64);
                }
            } else if (e.type == ValueType::ARRAY || e.type == ValueType::OBJECT) {
                u.i = rt->store_persistent(e);
                r->data[i] = u.d;
                r->elem_tags[i] = (int8_t)jd_tag(JdTag::VM_HANDLE);
            } else {
                r->data[i] = e.to_double();
                r->elem_tags[i] = (int8_t)jd_tag(JdTag::F64);
            }
        }
        r->flags = 8 | (any_ptr ? 1 : 0);
        return r;
    }, [] { return nullptr; });
}

// Frees an array jdrt_handle_to_hof_array made: its string cells, the VM
// values its array and map cells were stored as, then the array itself.
JDRT_API void jdrt_free_hof_array(JdRT handle, void* p) {
    auto* a = (JdbArrayFwd*)p;
    if (!a) return;
    auto* rt = resolve_rt(handle);
    for (int64_t i = 0; i < a->length; i++) {
        if (!a->elem_tags) break;
        union { int64_t i; double d; } u;
        u.d = a->data[i];
        if (a->elem_tags[i] == (int8_t)jd_tag(JdTag::STR))
            jdrt_str_free((char*)(intptr_t)u.i);
        else if (a->elem_tags[i] == (int8_t)jd_tag(JdTag::VM_HANDLE) && rt)
            rt->value_store.erase(u.i);
    }
    free(a->data);
    free(a->elem_tags);
    free(a);
}

// Every obj_get_* returns a safe default on unknown-handle or missing-key
// so a typo in compiled code never crashes the exe. A key read on a
// number, a truth value or NONE is the interpreter's error; on a text, an
// array or a tensor it reads as absent.
static const Value* obj_field(JdRTImpl* rt, int64_t h, const char* key) {
    auto it = rt->value_store.find(h);
    if (it == rt->value_store.end()) return nullptr;
    if (it->second.type != ValueType::OBJECT) {
        ValueType t = it->second.type;
        if (t != ValueType::STRING && t != ValueType::ARRAY && t != ValueType::TENSOR)
            rt->last_error = "Cannot index into " + it->second.to_string();
        return nullptr;
    }
    auto* m = it->second.as_object();
    Value* found = m->get(std::string(key ? key : ""));
    return found;
}

JDRT_API double jdrt_obj_get_f64(JdRT handle, int64_t h, const char* key) {
    return bridge_guard(handle, [&]() -> double {
        auto* rt = resolve_rt(handle);
        const Value* v = obj_field(rt, h, key);
        return v ? v->to_double() : 0.0;
    }, [] { return 0.0; });
}

// A field holding a whole number with all its 64 bits: answers 1 and writes
// it to out, or answers 0 for any other kind.
JDRT_API int32_t jdrt_obj_get_whole(JdRT handle, int64_t h, const char* key, int64_t* out) {
    return bridge_guard(handle, [&]() -> int32_t {
        auto* rt = resolve_rt(handle);
        const Value* v = obj_field(rt, h, key);
        if (!v || v->type != ValueType::INT64) return 0;
        *out = v->i64;
        return 1;
    }, [] { return (int32_t)0; });
}

JDRT_API const char* jdrt_obj_get_str(JdRT handle, int64_t h, const char* key) {
    return bridge_guard(handle, [&]() -> const char* {
        auto* rt = resolve_rt(handle);
        const Value* v = obj_field(rt, h, key);
        if (!v) return _strdup("NONE");
        if (v->type == ValueType::STRING) return native_str_from_string(v->as_string()->data);
        return native_str_from_string(v->to_string());
    }, [] { return (const char*)_strdup(""); });
}

JDRT_API int64_t jdrt_obj_get_obj(JdRT handle, int64_t h, const char* key) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        const Value* v = obj_field(rt, h, key);
        if (!v) return 0;
        // Store every non-missing field - including scalars - so the caller
        // always gets a live handle. Scalars materialise via the val_to_*
        // coerce paths; returning 0 for a string-typed scalar would break
        // patterns like `title = g{"title"}`.
        return rt->store_value(*v);
    }, [] { return 0; });
}

JDRT_API int64_t jdrt_obj_exists(JdRT handle, int64_t h, const char* key) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end() || it->second.type != ValueType::OBJECT)
            return 0;
        auto* m = it->second.as_object();
        return m->get(std::string(key ? key : "")) ? 1 : 0;
    }, [] { return 0; });
}

// ISNONE of m{key} on a VM map: 1 when the key is missing or holds NONE
// (a JSON null), without copying the value out.
JDRT_API int64_t jdrt_obj_is_none(JdRT handle, int64_t h, const char* key) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end() || it->second.type != ValueType::OBJECT)
            return 1;
        const Value* v = it->second.as_object()->get(std::string(key ? key : ""));
        return (!v || v->type == ValueType::NONE) ? 1 : 0;
    }, [] { return 1; });
}

JDRT_API int64_t jdrt_obj_delete(JdRT handle, int64_t h, const char* key) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end() || it->second.type != ValueType::OBJECT)
            return 0;
        auto* m = it->second.as_object();
        std::string k(key ? key : "");
        for (auto f = m->fields.begin(); f != m->fields.end(); ++f) {
            if (f->first == k) { m->fields.erase(f); return 1; }
        }
        return 0;
    }, [] { return 0; });
}

// A step of a chained write on the VM value at `h`: `key` names a map entry,
// a null key means position `idx`. Answers 0 when it can be taken, 1 when
// there is no container, 2 for a position outside the array. Unless `leaf`,
// `out` gets a new handle on the map or array under the key.
JDRT_API int32_t jdrt_step_write(JdRT handle, int64_t h, const char* key, int64_t idx,
                                 int32_t leaf, int64_t* out) {
    return bridge_guard(handle, [&]() -> int32_t {
        *out = 0;
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end()) return 1;
        const Value* v = nullptr;
        if (it->second.type == ValueType::OBJECT) {
            if (leaf) return 0;
            v = it->second.as_object()->get(key ? std::string(key) : std::to_string(idx));
        } else if (it->second.type == ValueType::ARRAY && !key) {
            auto* a = it->second.as_array();
            if (idx < 0 || (size_t)idx >= a->elements.size()) return 2;
            if (leaf) return 0;
            v = &a->elements[(size_t)idx];
        }
        if (!v || (v->type != ValueType::OBJECT && v->type != ValueType::ARRAY)) return 1;
        Value child = *v;
        *out = rt->store_value(std::move(child));
        return 0;
    }, [] { return 1; });
}

// Write `key` into the VM object at handle `h` from a native (bits, tag) pair.
// Arrays and native maps are copied into VM values.
JDRT_API void jdrt_obj_set_tagged(JdRT handle, int64_t h, const char* key, int64_t bits, int32_t tag) {
    bridge_guard_void(handle, [&] {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end() || it->second.type != ValueType::OBJECT) return;
        Value cell;
        switch (static_cast<JdTag>(tag)) {
            case JdTag::I64:  cell = Value::make_i64(bits); break;
            case JdTag::BOOL: cell = Value::make_bool(bits != 0); break;
            case JdTag::STR:  cell = value_from_native_str((const char*)(intptr_t)bits); break;
            case JdTag::ARR:  cell = jdbarray_to_value((JdbArrayFwd*)(intptr_t)bits); break;
            case JdTag::NATIVE_MAP: cell = jdbmap_to_value((JdbMapFwd*)(intptr_t)bits); break;
            case JdTag::OBJ: cell = instance_to_value((const void*)(intptr_t)bits); break;
            case JdTag::VM_HANDLE: {
                auto f = rt->value_store.find(bits);
                cell = f != rt->value_store.end() ? f->second : Value::make_none();
                break;
            }
            case JdTag::NONE: cell = Value::make_none(); break;
            case JdTag::DATE: {
                double d;
                memcpy(&d, &bits, 8);
                cell = Value::make_date(d);
                break;
            }
            default: {
                double d;
                memcpy(&d, &bits, 8);
                cell = Value::make_f64(d);
            }
        }
        it->second.as_object()->set(std::string(key ? key : ""), std::move(cell));
    });
}

// Must stay layout-compatible with JdbArray in jdb_runtime.cpp.
// elem_tags added 2026-05-04 - non-null when flags & 8.
struct JdbArray {
    double* data;
    int64_t length;
    int32_t flags;
    int8_t* elem_tags;
    int64_t capacity;
    JdbArray* parent;
};

// Inverse of jdbarray_to_value: walk a VM array, copy its numeric cells
// verbatim and pun inner strings/arrays as pointers into the data[]
// slots. flags records which punning the decoder should do.
static JdbMapFwd* value_to_jdbmap(const Value& v);

static JdbArray* value_to_jdbarray(const Value& v) {
    auto* r = (JdbArray*)bridge_must(malloc(sizeof(JdbArray)));
    r->data = nullptr;
    r->length = 0;
    r->flags = 0;
    r->elem_tags = nullptr;
    r->capacity = 0;
    r->parent = nullptr;
    if (v.type != ValueType::ARRAY) return r;
    auto* arr = v.as_array();
    r->length = (int64_t)arr->elements.size();
    r->data = (double*)bridge_must(calloc(r->length > 0 ? r->length : 1, sizeof(double)));
    r->capacity = r->length > 0 ? r->length : 1;
    bool has_ptr = false, has_string = false, has_other = false, has_none = false;
    bool has_map = false, has_big_int = false;
    // Dates are numbers the VM marks with a subtype. The native side has no
    // tag for one, so the array says it holds them and every cell must agree.
    // Truth values are the same: an array of nothing but them renders them.
    int64_t date_cells = 0;
    int64_t bool_cells = 0;
    std::vector<int8_t> cell_tags((size_t)(r->length > 0 ? r->length : 1), 1);
    for (int64_t i = 0; i < r->length; i++) {
        const auto& e = arr->elements[i];
        if (e.type == ValueType::ARRAY) {
            has_ptr = true; has_other = true;
            cell_tags[(size_t)i] = 3;  // JD_TAG_ARR
            JdbArray* inner = value_to_jdbarray(e);
            union { int64_t i; double d; } u; u.i = (int64_t)(intptr_t)inner;
            r->data[i] = u.d;
        } else if (e.type == ValueType::STRING) {
            has_ptr = true; has_string = true;
            cell_tags[(size_t)i] = 2;  // JD_TAG_STR
            const std::string& s = e.as_string()->data;
            char* copy = native_str_from_string(s);
            union { int64_t i; double d; } u; u.i = (int64_t)(intptr_t)copy;
            r->data[i] = u.d;
        } else if (e.type == ValueType::OBJECT) {
            has_ptr = true; has_other = true; has_map = true;
            cell_tags[(size_t)i] = (int8_t)jd_tag(JdTag::NATIVE_MAP);
            JdbMapFwd* inner = value_to_jdbmap(e);
            union { int64_t i; double d; } u; u.i = (int64_t)(intptr_t)inner;
            r->data[i] = u.d;
        } else if (e.type == ValueType::NONE) {
            has_other = true;
            has_none = true;
            cell_tags[(size_t)i] = 9;  // JD_TAG_NONE
            r->data[i] = 0.0;
        } else if (e.type == ValueType::INT64 || e.type == ValueType::INT32 ||
                   e.type == ValueType::INT16 || e.type == ValueType::BYTE) {
            has_other = true;
            int64_t iv = e.to_int();
            if (vm_int_exact(iv)) {
                r->data[i] = (double)iv;
            } else {
                cell_tags[(size_t)i] = 0;  // JD_TAG_I64: the cell holds the integer's bits
                union { int64_t i; double d; } u; u.i = iv;
                r->data[i] = u.d;
                has_big_int = true;
            }
        } else {
            has_other = true;
            if (e.type == ValueType::FLOAT64 && e.subtype == ValueSubtype::DATE) {
                date_cells++;
                cell_tags[(size_t)i] = 10;  // JD_TAG_DATE
            }
            if (e.type == ValueType::BOOLEAN) {
                bool_cells++;
                cell_tags[(size_t)i] = (int8_t)jd_tag(JdTag::BOOL);
            }
            r->data[i] = e.to_double();
        }
    }
    if (has_ptr) r->flags |= 1;
    if (has_string) r->flags |= 2;
    if (date_cells > 0 && date_cells == r->length) r->flags |= 16;
    if (bool_cells > 0 && bool_cells == r->length) r->flags |= 4;
    // String cells mixed with anything else make flags-only decoding
    // ambiguous (a numeric cell in a string-flagged row would be
    // dereferenced as char*) - per-element tags pin the layout for those.
    // A NONE cell needs its tag to read back as NONE rather than 0.
    // Uniform numeric arrays keep the plain flags encoding.
    // A date among cells that are not dates needs its tag too: the
    // array-wide date flag speaks only for an array whose every cell is one.
    // A map cell is told from an inner array by its tag, a truth value among
    // numbers from a number by its tag. A pointer cell next to any cell that
    // holds a plain value is told by its tag too, or a number whose bits look
    // like an address would be read as a row.
    int64_t ptr_cells = 0;
    for (int64_t i = 0; i < r->length; i++) {
        int8_t t = cell_tags[(size_t)i];
        if (t == 2 || t == 3 || t == (int8_t)jd_tag(JdTag::NATIVE_MAP)) ptr_cells++;
    }
    bool ptr_with_values = ptr_cells > 0 && ptr_cells < r->length;
    if ((has_string && has_other) || has_none || has_map || ptr_with_values || has_big_int ||
        (date_cells > 0 && date_cells != r->length) ||
        (bool_cells > 0 && bool_cells != r->length)) {
        r->elem_tags = (int8_t*)bridge_must(malloc((size_t)(r->length > 0 ? r->length : 1)));
        memcpy(r->elem_tags, cell_tags.data(), (size_t)(r->length > 0 ? r->length : 1));
        r->flags |= 8;
    }
    return r;
}

// Frees an array value_to_jdbarray made for a read, with this library's
// allocator. Only a flat one: an array holding pointers is left alone.
JDRT_API void jdrt_free_flat_array(void* p) {
    auto* a = (JdbArray*)p;
    if (!a || (a->flags & 1)) return;
    free(a->data);
    free(a->elem_tags);
    free(a);
}

// Layout-compatible mirror of JdbMap from jdb_runtime.cpp. Used to
// box a native JdbMap* into a Value::OBJECT before crossing the bridge,
// so generic native CALLs that accept arbitrary Values (e.g. CHAN.SEND)
// can store the map under VM_HANDLE without losing the contents.
struct JdbMapFwd {
    int64_t  count;
    int64_t  capacity;
    char**   keys;
    double*  values;
    int32_t* tags;
    void*    index;  // the runtime's key index; null in a map made here
    int32_t  lower_keys;  // see jdb_lower_keys.h
    int64_t  vm_origin;  // set by the runtime; 0 in a map made here
};

// The maps jdbmap_to_value is inside of right now. Meeting one of them again
// means a map refers back to itself, which no VM copy can follow.
static thread_local std::unordered_set<const JdbMapFwd*> tls_map_path;

struct MapPathEntry {
    const JdbMapFwd* m;
    explicit MapPathEntry(const JdbMapFwd* map) : m(map) {
        if (!tls_map_path.insert(m).second) throw CyclicMap();
    }
    ~MapPathEntry() { tls_map_path.erase(m); }
};

// Walk a native JdbMap*, build a fresh Value::OBJECT mirroring its
// entries. Recurses into nested arrays and maps so array-of-map and
// map-of-map values marshal faithfully. Caller retains ownership of
// the JdbMap. Tag values follow JdTag enum.
static Value jdbmap_to_value(JdbMapFwd* m) {
    check_walk_depth();
    Value v = Value::make_object();
    if (!m) return v;
    MapPathEntry on_path(m);
    auto* obj = v.as_object();
    obj->lower_keys = m->lower_keys != 0;
    // A native map's keys are unique, so each field is appended instead of
    // looked up first, which made boxing a big map quadratic.
    obj->fields.reserve((size_t)m->count);
    for (int64_t i = 0; i < m->count; i++) {
        std::string k = m->keys[i] ? m->keys[i] : "";
        int32_t t = m->tags ? m->tags[i] : 0; // F64 default
        double  d = m->values[i];
        Value cell;
        switch (static_cast<JdTag>(t)) {
            case JdTag::I64: {
                // An I64 cell holds the integer's 64 bits.
                int64_t bits;
                memcpy(&bits, &d, sizeof bits);
                cell = Value::make_i64(bits);
                break;
            }
            case JdTag::BOOL: {
                cell = Value::make_bool(d != 0.0);
                break;
            }
            case JdTag::STR: {
                int64_t bits;
                memcpy(&bits, &d, sizeof(bits));
                const char* s = (const char*)(intptr_t)bits;
                cell = value_from_native_str(s);
                break;
            }
            case JdTag::ARR: {
                int64_t bits;
                memcpy(&bits, &d, sizeof(bits));
                cell = jdbarray_to_value((JdbArrayFwd*)(intptr_t)bits);
                break;
            }
            case JdTag::NATIVE_MAP: {
                int64_t bits;
                memcpy(&bits, &d, sizeof(bits));
                cell = jdbmap_to_value((JdbMapFwd*)(intptr_t)bits);
                break;
            }
            case JdTag::OBJ: {
                int64_t bits;
                memcpy(&bits, &d, sizeof(bits));
                cell = instance_to_value((const void*)(intptr_t)bits);
                break;
            }
            case JdTag::VM_HANDLE: {
                int64_t bits;
                memcpy(&bits, &d, sizeof(bits));
                auto* rt = current_rt();
                auto it = rt->value_store.find(bits);
                cell = it != rt->value_store.end() ? it->second : Value::make_none();
                break;
            }
            case JdTag::NONE:
                cell = Value::make_none();
                break;
            case JdTag::DATE:
                // Epoch seconds that have to keep saying they are a date.
                cell = Value::make_date(d);
                break;
            case JdTag::F64:
            default:
                cell = Value::make_f64(d);
                break;
        }
        obj->fields.emplace_back(std::move(k), std::move(cell));
    }
    return v;
}

// Box a native JdbMap* into a Value::OBJECT, store it in value_store,
// return the new handle. Caller retains ownership of the JdbMap.
// The other direction: a VM object becomes a native map, so a compiled
// function whose parameter is a map can be called by name. The map is
// built here rather than through the runtime helpers, which live in the
// executable and not in this library.
static JdbMapFwd* new_jdbmap(int64_t room) {
    auto* m = (JdbMapFwd*)bridge_must(malloc(sizeof(JdbMapFwd)));
    m->count = 0;
    m->capacity = room > 0 ? room : 1;
    m->keys = (char**)bridge_must(malloc(sizeof(char*) * m->capacity));
    m->values = (double*)bridge_must(malloc(sizeof(double) * m->capacity));
    m->tags = (int32_t*)bridge_must(malloc(sizeof(int32_t) * m->capacity));
    m->index = nullptr;
    m->lower_keys = 0;
    m->vm_origin = 0;
    return m;
}

// Writes a key of a native map: the cell it already has, or a new one, the
// storage grown when the room runs out. The runtime's own setter lives in the
// executable, so this library keeps its own.
static void set_jdbmap_key(JdbMapFwd* m, const std::string& key, double val, int32_t tag) {
    if (!m) return;
    for (int64_t i = 0; i < m->count; i++) {
        if (m->keys[i] && key == m->keys[i]) {
            // The map owns the texts in its cells: the one written over goes.
            if (m->tags[i] == jd_tag(JdTag::STR)) {
                char* old = nullptr;
                memcpy(&old, &m->values[i], sizeof old);
                if (old) { jdrt_forget_binary(old); free(old); }
            }
            m->values[i] = val;
            m->tags[i] = tag;
            return;
        }
    }
    if (m->count >= m->capacity) {
        int64_t room = m->capacity > 0 ? m->capacity * 2 : 4;
        m->keys = (char**)bridge_must(realloc(m->keys, sizeof(char*) * room));
        m->values = (double*)bridge_must(realloc(m->values, sizeof(double) * room));
        m->tags = (int32_t*)bridge_must(realloc(m->tags, sizeof(int32_t) * room));
        m->capacity = room;
    }
    int64_t at = m->count++;
    m->keys[at] = _strdup(key.c_str());
    m->values[at] = val;
    m->tags[at] = tag;
}

static void put_jdbmap(JdbMapFwd* m, const std::string& key, double val, int32_t tag) {
    if (!m || m->count >= m->capacity) return;
    int64_t at = m->count++;
    m->keys[at] = _strdup(key.c_str());
    m->values[at] = val;
    m->tags[at] = tag;
}

static JdbMapFwd* value_to_jdbmap(const Value& v) {
    const auto* obj = (v.type == ValueType::OBJECT) ? v.as_object() : nullptr;
    JdbMapFwd* m = new_jdbmap(obj ? (int64_t)obj->fields.size() : 1);
    if (!obj) return m;
    m->lower_keys = obj->lower_keys ? 1 : 0;
    for (const auto& entry : obj->fields) {
        const Value& cell = entry.second;
        union { double d; int64_t i; } u; u.d = 0.0;
        switch (cell.type) {
            case ValueType::STRING: {
                const std::string& text = cell.as_string() ? cell.as_string()->data
                                                           : std::string();
                u.i = (int64_t)(intptr_t)native_str_from_string(text);
                put_jdbmap(m, entry.first, u.d, jd_tag(JdTag::STR));
                break;
            }
            case ValueType::BOOLEAN:
                put_jdbmap(m, entry.first, cell.to_double(), jd_tag(JdTag::BOOL));
                break;
            case ValueType::INT64: case ValueType::INT32: case ValueType::INT16:
            case ValueType::BYTE:
                u.i = cell.to_int();
                put_jdbmap(m, entry.first, u.d, jd_tag(JdTag::I64));
                break;
            case ValueType::ARRAY:
                u.i = (int64_t)(intptr_t)value_to_jdbarray(cell);
                put_jdbmap(m, entry.first, u.d, jd_tag(JdTag::ARR));
                break;
            case ValueType::OBJECT:
                u.i = (int64_t)(intptr_t)value_to_jdbmap(cell);
                put_jdbmap(m, entry.first, u.d, jd_tag(JdTag::NATIVE_MAP));
                break;
            case ValueType::NONE:
                put_jdbmap(m, entry.first, 0.0, jd_tag(JdTag::NONE));
                break;
            case ValueType::FLOAT64:
                // A date keeps its tag, so the native map still reads it as one.
                put_jdbmap(m, entry.first, cell.f64,
                           jd_tag(cell.subtype == ValueSubtype::DATE ? JdTag::DATE : JdTag::F64));
                break;
            default:
                put_jdbmap(m, entry.first, cell.to_double(), jd_tag(JdTag::F64));
                break;
        }
    }
    return m;
}

JDRT_API void* jdrt_handle_to_map(JdRT handle, int64_t val_handle) {
    return bridge_guard(handle, [&]() -> void* {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(val_handle);
        if (it == rt->value_store.end()) return new_jdbmap(1);
        return value_to_jdbmap(it->second);
    }, [] { return nullptr; });
}

// A VM value as native containers all the way down: an array, or a map when
// mode has bit 0. Any other kind gives an empty container of that kind; with
// bit 1 (a variable declared AS ARRAY or AS MAP) a kind other than NONE also
// sets a Type mismatch. With bit 2 the value is the fresh answer of a builtin
// (a positive key nothing else knows) and is released once it is converted.
// With bit 3 the target is a variable, and NONE bound for a variable declared
// AS MAP is refused.
JDRT_API void* jdrt_handle_to_container(JdRT handle, int64_t val_handle, int32_t mode) {
    bool want_map = (mode & 1) != 0;
    return bridge_guard(handle, [&]() -> void* {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(val_handle);
        ValueType want = want_map ? ValueType::OBJECT : ValueType::ARRAY;
        void* built = nullptr;
        if (it != rt->value_store.end() && it->second.type == want) {
            built = want_map ? (void*)value_to_jdbmap(it->second)
                             : (void*)value_to_jdbarray(it->second);
        } else {
            if ((mode & 2) && it != rt->value_store.end() && it->second.type != ValueType::NONE)
                rt->last_error = std::string("Type mismatch: the variable is AS ") +
                                 (want_map ? "MAP" : "ARRAY") + ", the value is not one";
            if (want_map && (mode & 8) && it != rt->value_store.end() &&
                it->second.type == ValueType::NONE)
                rt->last_error = "NONE cannot be kept in a variable declared AS MAP; declare it AS VARIANT";
            built = want_map ? (void*)new_jdbmap(1) : (void*)value_to_jdbarray(Value());
        }
        if ((mode & 4) && val_handle > 0 && it != rt->value_store.end()) {
            // The value leaves the map before it is destroyed: a TYPE's
            // DISPOSE may reach the bridge.
            Value gone = std::move(it->second);
            rt->value_store.erase(it);
        }
        return built;
    }, [] { return nullptr; });
}

JDRT_API int64_t jdrt_map_to_handle(JdRT handle, void* m_ptr) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        try {
            Value v = jdbmap_to_value(m_ptr ? (JdbMapFwd*)m_ptr : nullptr);
            return rt->store_value(std::move(v));
        } catch (const CyclicMap& e) {
            note_error(rt, e);
            return CYCLIC_MAP_HANDLE;
        } catch (const WalkTooDeep& e) {
            note_error(rt, e);
            return TOO_DEEP_MAP_HANDLE;
        }
    }, [] { return 0; });
}

// ── ASYNC FUNC dispatch from native code ───────────────────────
//
// Native compile emits each user FUNC as a real LLVM Function - they
// never reach the runtime VM's func_map, so the OpCode::CALL ASYNC
// path inside vm.cpp can't help. Instead, codegen synthesises a
// uniform funcref wrapper for the target FUNC (f64 args, f64 return,
// see build_funcref_wrapper) and calls jdrt_async_spawn with the
// wrapper pointer. This routine spawns the thread, invokes the
// wrapper with the packed args, repacks the f64 result into a Value
// based on the user's declared return tag, and returns a task id
// the caller can AWAIT through the existing g_async_tasks registry.
// async_task.h declares g_async_tasks / g_async_mutex / g_async_next_id
// (defined in vm.cpp).

// The kinds of the arguments travel with them: set_tags is compiled code
// that writes them into the tag channel of the thread that runs the call,
// so an untyped parameter reads a string as a string.
JDRT_API int64_t jdrt_async_spawn(JdRT handle, void* fn_ptr,
                                   const double* args, int nargs,
                                   int return_tag, const int32_t* tags,
                                   void* set_tags, void* get_ret_tag,
                                   void* take_err) {
    return bridge_guard(handle, [&]() -> int64_t {
        int task_id = g_async_next_id++;
        auto task = std::make_shared<AsyncTask>();
        std::vector<double> args_copy(args, args + nargs);
        std::vector<int32_t> tags_copy;
        if (tags && nargs > 0) tags_copy.assign(tags, tags + nargs);
        int rtag = return_tag;

        task->thread = std::thread([fn_ptr, args_copy, tags_copy, set_tags, get_ret_tag, take_err, rtag, task]() {
            double r = 0.0;
            tls_runs_task = true;
            try {
                if (set_tags && !tags_copy.empty())
                    ((void(*)(const int32_t*))set_tags)(tags_copy.data());
                const auto& A = args_copy;
                switch ((int)A.size()) {
                    case 0: r = ((double(*)())fn_ptr)(); break;
                    case 1: r = ((double(*)(double))fn_ptr)(A[0]); break;
                    case 2: r = ((double(*)(double,double))fn_ptr)(A[0],A[1]); break;
                    case 3: r = ((double(*)(double,double,double))fn_ptr)(A[0],A[1],A[2]); break;
                    case 4: r = ((double(*)(double,double,double,double))fn_ptr)(A[0],A[1],A[2],A[3]); break;
                    case 5: r = ((double(*)(double,double,double,double,double))fn_ptr)(A[0],A[1],A[2],A[3],A[4]); break;
                    case 6: r = ((double(*)(double,double,double,double,double,double))fn_ptr)(A[0],A[1],A[2],A[3],A[4],A[5]); break;
                    case 7: r = ((double(*)(double,double,double,double,double,double,double))fn_ptr)(A[0],A[1],A[2],A[3],A[4],A[5],A[6]); break;
                    case 8: r = ((double(*)(double,double,double,double,double,double,double,double))fn_ptr)(A[0],A[1],A[2],A[3],A[4],A[5],A[6],A[7]); break;
                    default:
                        throw std::runtime_error(
                            "ASYNC FUNC native dispatch supports up to 8 args");
                }
                // An error the function raised and did not catch is still
                // pending in this thread's error state; take_err hands it
                // over and clears it. The answer bits carry nothing then.
                if (take_err) {
                    char msg[512] = "";
                    int64_t code = ((int64_t(*)(char*, int64_t))take_err)(msg, (int64_t)sizeof msg);
                    if (code != 0) {
                        task->fail(msg, (int)code);
                        task->finish();
                        return;
                    }
                }
                Value result;
                int64_t bits;
                memcpy(&bits, &r, sizeof(bits));
                // A runtime-typed answer: the kind its bits hold is the one
                // the wrapper left in this thread's channel.
                int kind = rtag;
                if (kind == JD_TAG_RUNTIME)
                    kind = get_ret_tag ? ((int32_t(*)())get_ret_tag)() : JD_TAG_F64;
                switch (kind) {
                    case JD_TAG_I64:
                        result = Value::make_i64(bits);
                        break;
                    case JD_TAG_BOOL:
                        result = Value::make_bool(bits != 0);
                        break;
                    case JD_TAG_STR: {
                        const char* s = (const char*)(intptr_t)bits;
                        result = value_from_native_str(s);
                        break;
                    }
                    case JD_TAG_ARR: {
                        JdbArrayFwd* arr = (JdbArrayFwd*)(intptr_t)bits;
                        result = jdbarray_to_value(arr);
                        break;
                    }
                    case JD_TAG_NATIVE_MAP:
                        result = jdbmap_to_value((JdbMapFwd*)(intptr_t)bits);
                        break;
                    case JD_TAG_OBJ:
                        result = instance_to_value((const void*)(intptr_t)bits);
                        break;
                    case JD_TAG_VM_HANDLE: {
                        JdRTImpl* rt = current_rt();
                        auto it = rt->value_store.find(bits);
                        result = it != rt->value_store.end() ? it->second : Value::make_none();
                        break;
                    }
                    case JD_TAG_DATE:
                        result = Value::make_date(r);
                        break;
                    case JD_TAG_NONE:
                        result = Value::make_none();
                        break;
                    case -1: // SUB return - discard
                        result = Value::make_none();
                        break;
                    case JD_TAG_F64:
                    default:
                        result = Value::make_f64(r);
                        break;
                }
                task->result = std::move(result);
            } catch (const jdError& e) {
                task->fail(e.what(), (int)e.code);
            } catch (const std::exception& e) {
                task->fail(e.what(), (int)ErrCode::RUNTIME_ERROR);
            } catch (...) {
                task->fail("Internal error in the runtime", (int)ErrCode::RUNTIME_ERROR);
            }
            task->finish();
        });
        task->thread.detach();

        { std::lock_guard<std::mutex> lock(g_async_mutex);
          g_async_tasks[task_id] = task; }
        (void)handle;
        return task_id;
    }, [] { return 0; });
}

// Materialise a handle as a concrete scalar. Numeric values round-trip
// exactly; Maps/Arrays fall back to to_double()==0 and to_string()'s
// formatted dump - callers that care must check the type first.
JDRT_API double jdrt_val_to_f64(JdRT handle, int64_t h) {
    return bridge_guard(handle, [&]() -> double {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        return (it != rt->value_store.end()) ? it->second.to_double() : 0.0;
    }, [] { return 0.0; });
}

// A stored whole number with all its 64 bits: answers 1 and writes it to
// out, or answers 0 for any other kind.
JDRT_API int32_t jdrt_val_whole(JdRT handle, int64_t h, int64_t* out) {
    return bridge_guard(handle, [&]() -> int32_t {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end() || it->second.type != ValueType::INT64) return 0;
        *out = it->second.i64;
        return 1;
    }, [] { return (int32_t)0; });
}

// The tag of a stored number read out as a double: DATE for a date, else F64.
JDRT_API int32_t jdrt_val_num_tag(JdRT handle, int64_t h) {
    return bridge_guard(handle, [&]() -> int32_t {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        bool date = it != rt->value_store.end() && it->second.type == ValueType::FLOAT64 &&
                    it->second.subtype == ValueSubtype::DATE;
        return jd_tag(date ? JdTag::DATE : JdTag::F64);
    }, [] { return jd_tag(JdTag::F64); });
}

// The truth of a stored Value, by the interpreter's own rule (an array is
// true when it has cells and every cell is, a map never).
JDRT_API int64_t jdrt_val_truth(JdRT handle, int64_t h) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        return (it != rt->value_store.end() && it->second.to_bool()) ? 1 : 0;
    }, [] { return (int64_t)0; });
}

JDRT_API const char* jdrt_val_to_str(JdRT handle, int64_t h) {
    return bridge_guard(handle, [&]() -> const char* {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end()) return _strdup("");
        if (it->second.type == ValueType::STRING)
            return native_str_from_string(it->second.as_string()->data);
        return native_str_from_string(it->second.to_string());
    }, [] { return (const char*)_strdup(""); });
}

JDRT_API const char* jdrt_val_to_declared_str(JdRT handle, int64_t h) {
    return bridge_guard(handle, [&]() -> const char* {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it != rt->value_store.end() &&
            (chan_value_is_eof(it->second) || chan_value_is_timeout(it->second))) {
            rt->last_error = std::string(chan_value_is_eof(it->second) ? "The end-of-channel marker"
                                                                       : "The timeout marker") +
                " cannot be kept in a variable declared AS STRING; declare it AS VARIANT, or use a name ending in $ without AS";
            return nullptr;
        }
        return jdrt_val_to_str(handle, h);
    }, [] { return (const char*)_strdup(""); });
}

// TYPEOF of a stored Value. A JD_TAG_VM_HANDLE only says that a handle is in
// play, so reporting it as OBJECT hides what the bridge actually returned -
// NONE included, which is what an object-returner hands back for a miss. The
// VM's own TYPEOF does the mapping, so the two runtimes cannot drift apart.
JDRT_API const char* jdrt_val_type_str(JdRT handle, int64_t h) {
    return bridge_guard(handle, [&]() -> const char* {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end()) return _strdup("NONE");
        Value t = rt->vm.call_function("TYPEOF", { it->second });
        return _strdup(t.type == ValueType::STRING ? t.as_string()->data.c_str()
                                                   : "UNKNOWN");
    }, [] { return (const char*)_strdup(""); });
}

// The cell of a tensor at a flat position, as the VM's INDEX_GET reads it.
static double tensor_cell(const Value& t, int64_t idx) {
    auto* tp = t.as_tensor();
    if (idx < 0 || (size_t)idx >= tp->data.size())
        throw std::runtime_error("Tensor index out of bounds");
    return tp->data[(size_t)idx];
}

// Returns a fresh handle for the element so the caller sees the real
// element type on subsequent ops (needed for arrays of mixed types).
JDRT_API int64_t jdrt_val_arr_get(JdRT handle, int64_t h, int64_t idx) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it != rt->value_store.end() && it->second.type == ValueType::TENSOR)
            return rt->store_value(Value::make_f64(tensor_cell(it->second, idx)));
        if (it == rt->value_store.end() || it->second.type != ValueType::ARRAY) return 0;
        auto* arr = it->second.as_array();
        if (idx < 0 || (size_t)idx >= arr->elements.size()) {
            rt->last_error = "Array index out of bounds: " + std::to_string(idx);
            return 0;
        }
        return rt->store_value(arr->elements[(size_t)idx]);
    }, [] { return 0; });
}

// arr[[i, j, ...]] on a VM array: the elements at the positions of the
// index array, nested index arrays keeping their shape, as the VM's
// INDEX_GET does. A position out of range raises.
static Value gather_positions(const Value& container, const Value& iv) {
    if (iv.type == ValueType::TENSOR) {
        Value out = Value::make_array();
        for (double d : iv.as_tensor()->data) {
            if (!(d >= 0.0 && d < (double)container.as_array()->elements.size()))
                throw std::runtime_error("Array index out of bounds: " + std::to_string(d));
            out.as_array()->elements.push_back(gather_positions(container, Value::make_i64((int64_t)d)));
        }
        return out;
    }
    if (iv.type == ValueType::ARRAY) {
        Value out = Value::make_array();
        auto& dst = out.as_array()->elements;
        for (auto& e : iv.as_array()->elements) dst.push_back(gather_positions(container, e));
        return out;
    }
    auto* arr = container.as_array();
    int64_t i = iv.to_int();
    if (i < 0 || i >= (int64_t)arr->elements.size())
        throw std::runtime_error("Array index out of bounds: " + std::to_string(i));
    return arr->elements[(size_t)i];
}

// The positions come as a native array (tag ARR) or as a VM array (tag
// VM_HANDLE).
JDRT_API int64_t jdrt_val_arr_gather(JdRT handle, int64_t h, int64_t idx_bits, int32_t idx_tag) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        Value idx;
        if (idx_tag == jd_tag(JdTag::VM_HANDLE)) {
            auto ii = rt->value_store.find(idx_bits);
            idx = ii == rt->value_store.end() ? Value::make_none() : ii->second;
        } else {
            idx = jdbarray_to_value((JdbArrayFwd*)(intptr_t)idx_bits);
        }
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end() || it->second.type != ValueType::ARRAY) {
            // A text is a key, not a position: the field of that name.
            if (idx.type == ValueType::STRING) {
                const Value* v = obj_field(rt, h, idx.as_string()->data.c_str());
                return rt->store_value(v ? *v : Value::make_none());
            }
            if (idx.type == ValueType::ARRAY || idx.type == ValueType::TENSOR)
                throw std::runtime_error("Only an array takes an array of positions");
            return (int64_t)0;
        }
        return rt->store_value(gather_positions(it->second, idx));
    }, [] { return 0; });
}

JDRT_API int64_t jdrt_val_length(JdRT handle, int64_t h) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end()) return 0;
        if (it->second.type == ValueType::ARRAY) return (int64_t)it->second.as_array()->elements.size();
        if (it->second.type == ValueType::STRING) return (int64_t)it->second.as_string()->data.size();
        if (it->second.type == ValueType::OBJECT) return (int64_t)it->second.as_object()->fields.size();
        return 0;
    }, [] { return 0; });
}

// What kind of value a handle actually holds. A compiled program knows only
// that something came back as a VM_HANDLE - the tag says "ask the store", not
// what is in it - so ISARR / ISSTR / ISMAP / ISNONE / TYPEOF have to ask.
//
// The codes are deliberately their own numbering rather than ValueType's:
// reordering an interpreter enum must not silently change what an already
// compiled program believes about a value. Keep them in step with
// kValKind* in llvm_codegen.cpp.
//
//   0 none   1 bool   2 number   3 string   4 array   5 map/object
JDRT_API int32_t jdrt_val_kind(JdRT handle, int64_t h) {
    return bridge_guard(handle, [&]() -> int32_t {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end()) return 0;
        switch (it->second.type) {
            case ValueType::NONE:    return 0;
            case ValueType::BOOLEAN: return 1;
            case ValueType::STRING:  return 3;
            case ValueType::ARRAY:
            case ValueType::TENSOR:  return 4;
            case ValueType::OBJECT:  return 5;
            default:                 return 2;   // every numeric width
        }
    }, [] { return jd_tag(JdTag::NONE); });
}

// 1 when the VM value at h is an array of cells; a tensor, which
// jdrt_val_kind counts as an array too, answers 0, as every other kind.
JDRT_API int32_t jdrt_val_is_cell_array(JdRT handle, int64_t h) {
    return bridge_guard(handle, [&]() -> int32_t {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        return it != rt->value_store.end() && it->second.type == ValueType::ARRAY ? 1 : 0;
    }, [] { return 0; });
}

// Pull `key` out of the VM Value stored at handle `h` and return it as a
// (tag, bits) pair. Used by the tag-7 dispatch path in compiled code.
// A VM value as the bits and tag native code reads: strings as native
// strings, flat numeric arrays as JdbArray, objects and mixed arrays as
// VM handles, integers and booleans with their own tag.
static int32_t value_to_tagged(JdRTImpl* rt, const Value& v, int64_t* out_val) {
    *out_val = 0;
    union { double d; int64_t i; } u;
    switch (v.type) {
        case ValueType::STRING:
            *out_val = (int64_t)(intptr_t)native_str_from_string(v.as_string()->data);
            return jd_tag(JdTag::STR);
        case ValueType::ARRAY: {
            auto* arr = v.as_array();
            bool pure_numeric = true;
            for (auto& e : arr->elements) {
                if (e.type == ValueType::STRING || e.type == ValueType::OBJECT ||
                    e.type == ValueType::ARRAY) {
                    pure_numeric = false; break;
                }
            }
            if (pure_numeric) {
                *out_val = (int64_t)(intptr_t)value_to_jdbarray(v);
                return jd_tag(JdTag::ARR);
            }
            *out_val = rt->store_value(v);
            return jd_tag(JdTag::VM_HANDLE);
        }
        case ValueType::OBJECT:
            *out_val = rt->store_value(v);
            return jd_tag(JdTag::VM_HANDLE);
        case ValueType::INT64:
            *out_val = v.to_int();
            return jd_tag(JdTag::I64);
        case ValueType::BOOLEAN:
            *out_val = v.to_int() ? 1 : 0;
            return jd_tag(JdTag::BOOL);
        case ValueType::NONE:
            return jd_tag(JdTag::NONE);
        default:
            if (is_numeric(v.type)) {
                u.d = v.to_double();
                *out_val = u.i;
                // A date is epoch seconds like any other f64, but it has to
                // keep saying it is one or the compiled side renders the
                // number instead of the wall clock.
                if (v.type == ValueType::FLOAT64 && v.subtype == ValueSubtype::DATE)
                    return jd_tag(JdTag::DATE);
                return jd_tag(JdTag::F64);
            }
            *out_val = rt->store_value(v);
            return jd_tag(JdTag::VM_HANDLE);
    }
}

// An array of rows, however deep: every cell is an array of numbers or of
// such rows. A level that mixes numbers and arrays does not qualify.
static bool is_row_nest(const Value& v) {
    if (v.type != ValueType::ARRAY || v.as_array()->elements.empty()) return false;
    for (auto& row : v.as_array()->elements) {
        if (row.type != ValueType::ARRAY) return false;
        if (is_row_nest(row)) continue;
        for (auto& e : row.as_array()->elements)
            if (e.type == ValueType::STRING || e.type == ValueType::OBJECT ||
                e.type == ValueType::ARRAY) return false;
    }
    return true;
}

// A call whose answer the signature table records no kind for, because only
// the running program knows one. Answers the bits and says what they are.
JDRT_API int64_t jdrt_call_typed_tagged(JdRT handle, const char* name,
                                        const int64_t* args, const int32_t* tags,
                                        int nargs, int32_t* out_tag) {
    auto* rt = resolve_rt(handle);
    if (out_tag) *out_tag = jd_tag(JdTag::NONE);
    try {
        auto vargs = typed_args_to_values(rt, args, tags, nargs);
        Value result = rt->vm.call_function(name, vargs);
        rt->vm.event_poll();
        rt->last_error.clear();
        int64_t bits = 0;
        int32_t t;
        // A matrix is a native array too, so SUM and arithmetic reach its
        // cells.
        if (is_row_nest(result)) {
            bits = (int64_t)(intptr_t)value_to_jdbarray(result);
            t = jd_tag(JdTag::ARR);
        } else {
            t = value_to_tagged(rt, result, &bits);
        }
        if (out_tag) *out_tag = t;
        return bits;
    } catch (const std::exception& e) {
        note_error(rt, e);
        return 0;
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
        return 0;
    }
}

// An array whose every level holds only plain numbers or only rows of the
// same kind: a vector or a matrix of any rank, which a native array holds
// without per-cell tags and without cells it would have to own.
static bool numeric_tree(const Value& v, int depth) {
    if (v.type != ValueType::ARRAY || depth > 64) return false;
    bool rows = false, nums = false;
    for (const auto& e : v.as_array()->elements) {
        if (e.type == ValueType::ARRAY) {
            if (nums || !numeric_tree(e, depth + 1)) return false;
            rows = true;
        } else if ((e.type == ValueType::FLOAT64 && e.subtype != ValueSubtype::DATE) ||
                   e.type == ValueType::INT64 || e.type == ValueType::INT32 ||
                   e.type == ValueType::INT16 || e.type == ValueType::BYTE) {
            if (rows) return false;
            // A whole number the double cannot hold needs its cell's own kind.
            if (e.type == ValueType::INT64 && !vm_int_exact(e.to_int())) return false;
            nums = true;
        } else {
            return false;
        }
    }
    return true;
}

// jdrt_call_typed_tagged for a builtin a compiled program runs in the VM on a
// value of any kind: an answer that is a vector or a matrix of numbers comes
// back as a native array, so the program computes on with it natively; any
// other answer comes back as jdrt_call_typed_tagged answers it.
JDRT_API int64_t jdrt_call_typed_native(JdRT handle, const char* name,
                                        const int64_t* args, const int32_t* tags,
                                        int nargs, int32_t* out_tag) {
    auto* rt = resolve_rt(handle);
    if (out_tag) *out_tag = jd_tag(JdTag::NONE);
    try {
        auto vargs = typed_args_to_values(rt, args, tags, nargs);
        Value result = rt->vm.call_function(name, vargs);
        rt->vm.event_poll();
        rt->last_error.clear();
        if (numeric_tree(result, 0)) {
            if (out_tag) *out_tag = jd_tag(JdTag::ARR);
            return (int64_t)(intptr_t)value_to_jdbarray(result);
        }
        int64_t bits = 0;
        int32_t t = value_to_tagged(rt, result, &bits);
        if (out_tag) *out_tag = t;
        return bits;
    } catch (const std::exception& e) {
        note_error(rt, e);
        return 0;
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
        return 0;
    }
}

// A member of a runtime value: a COM property, or a field of a VM object.
// Answers the tag and writes the bits to out_val; an error is kept for
// the caller's error check and answers NONE.
JDRT_API int32_t jdrt_member_get(JdRT handle, int64_t obj_bits, int32_t obj_tag,
                                 const char* name, int64_t* out_val) {
    *out_val = 0;
    auto* rt = resolve_rt(handle);
    try {
        Value obj = typed_args_to_values(rt, &obj_bits, &obj_tag, 1)[0];
        Value r;
#ifdef COM
        if (com_try_get_field(obj, name, r)) {
            rt->last_error.clear();
            return value_to_tagged(rt, r, out_val);
        }
#endif
        if (obj_tag == jd_tag(JdTag::VM_HANDLE)) {
            const Value* v = obj_field(rt, obj_bits, name);
            if (v) {
                rt->last_error.clear();
                return value_to_tagged(rt, *v, out_val);
            }
        }
        throw std::runtime_error(std::string("no member '") + name + "'");
    } catch (const std::exception& e) {
        note_error(rt, e);
        return jd_tag(JdTag::NONE);
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
        return jd_tag(JdTag::NONE);
    }
}

// Sets a member of a runtime value: a COM property, or a field of a VM
// object.
JDRT_API void jdrt_member_set(JdRT handle, int64_t obj_bits, int32_t obj_tag,
                              const char* name, int64_t val_bits, int32_t val_tag) {
    auto* rt = resolve_rt(handle);
    try {
        Value obj = typed_args_to_values(rt, &obj_bits, &obj_tag, 1)[0];
        Value val = typed_args_to_values(rt, &val_bits, &val_tag, 1)[0];
#ifdef COM
        if (com_try_set_field(obj, name, val)) {
            rt->last_error.clear();
            return;
        }
#endif
        if (obj_tag == jd_tag(JdTag::VM_HANDLE)) {
            jdrt_obj_set_tagged(handle, obj_bits, name, val_bits, val_tag);
            return;
        }
        throw std::runtime_error(std::string("cannot set member '") + name + "'");
    } catch (const std::exception& e) {
        note_error(rt, e);
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
    }
}

// Calls a method of a runtime value (a COM object) with typed arguments;
// answers the result's tag and writes its bits to out_val.
JDRT_API int32_t jdrt_member_call(JdRT handle, int64_t obj_bits, int32_t obj_tag,
                                  const char* name, const int64_t* args,
                                  const int32_t* tags, int nargs, int64_t* out_val) {
    *out_val = 0;
    auto* rt = resolve_rt(handle);
    try {
        Value obj = typed_args_to_values(rt, &obj_bits, &obj_tag, 1)[0];
        auto vargs = typed_args_to_values(rt, args, tags, nargs);
        Value r;
#ifdef COM
        if (com_try_call_method(obj, name, vargs, r)) {
            rt->last_error.clear();
            return value_to_tagged(rt, r, out_val);
        }
        if (vargs.empty() && com_try_get_field(obj, name, r)) {
            rt->last_error.clear();
            return value_to_tagged(rt, r, out_val);
        }
#endif
        throw std::runtime_error(std::string("no method '") + name + "'");
    } catch (const std::exception& e) {
        note_error(rt, e);
        return jd_tag(JdTag::NONE);
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
        return jd_tag(JdTag::NONE);
    }
}

// A VM value as bits and the tag of its kind: a scalar as itself, a text as
// a new native string, a map as a handle. An array is a handle as well, or,
// with flat_numbers, a native array when every element is a number.
static int32_t tagged_out(JdRTImpl* rt, const Value* v, int64_t* out_val, bool flat_numbers) {
        union { double d; int64_t i; } u;
        switch (v->type) {
            case ValueType::STRING:
                *out_val = (int64_t)(intptr_t)native_str_from_string(v->as_string()->data);
                return jd_tag(JdTag::STR);
            case ValueType::ARRAY: {
                // Pure-numeric arrays convert cheaply to a flat JdbArray; mixed
                // arrays need a VM handle so per-element typed access works.
                auto* arr = v->as_array();
                bool pure_numeric = true;
                for (auto& e : arr->elements) {
                    if (e.type == ValueType::STRING || e.type == ValueType::OBJECT ||
                        e.type == ValueType::ARRAY) {
                        pure_numeric = false; break;
                    }
                }
                if (flat_numbers && pure_numeric) {
                    *out_val = (int64_t)(intptr_t)value_to_jdbarray(*v);
                    return jd_tag(JdTag::ARR);
                }
                *out_val = rt->store_value(*v);
                return jd_tag(JdTag::VM_HANDLE);
            }
            case ValueType::OBJECT:
                *out_val = rt->store_value(*v);
                return jd_tag(JdTag::VM_HANDLE);
            case ValueType::INT64:
                // Preserve the integer tag so `TYPEOF(row{"id"}) = "INT64"`
                // matches in native - vo's load_form() guards `IF TYPEOF(
                // row{"vertreter_id"}) = "INT64" THEN ...` and silently
                // falls through to the default -1 if we collapse INT to FLOAT.
                *out_val = v->to_int();
                return jd_tag(JdTag::I64);
            case ValueType::BOOLEAN:
                *out_val = v->to_int() ? 1 : 0;
                return jd_tag(JdTag::BOOL);
            case ValueType::NONE:
                return jd_tag(JdTag::NONE);
            default:
                u.d = v->to_double();
                *out_val = u.i;
                if (v->type == ValueType::FLOAT64 && v->subtype == ValueSubtype::DATE)
                    return jd_tag(JdTag::DATE);
                return jd_tag(JdTag::F64);
        }
}

JDRT_API int32_t jdrt_obj_get_tagged(JdRT handle, int64_t h, const char* key, int64_t* out_val) {
    return bridge_guard(handle, [&]() -> int32_t {
        *out_val = 0;
        auto* rt = resolve_rt(handle);
        const Value* v = obj_field(rt, h, key);
        if (!v) return jd_tag(JdTag::NONE);
        return tagged_out(rt, v, out_val, true);
    }, [] { return jd_tag(JdTag::NONE); });
}

// The element of a VM array at a position, as bits and the tag of its kind:
// a row or a map stays a VM value. A position past the end is the
// interpreter's error; a value without positions answers NONE.
JDRT_API int32_t jdrt_val_arr_get_tagged(JdRT handle, int64_t h, int64_t idx, int64_t* out_val) {
    return bridge_guard(handle, [&]() -> int32_t {
        *out_val = 0;
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end()) return jd_tag(JdTag::NONE);
        if (it->second.type == ValueType::TENSOR) {
            double d = tensor_cell(it->second, idx);
            memcpy(out_val, &d, sizeof d);
            return jd_tag(JdTag::F64);
        }
        if (it->second.type != ValueType::ARRAY) return jd_tag(JdTag::NONE);
        auto* a = it->second.as_array();
        if (idx < 0 || (size_t)idx >= a->elements.size()) {
            rt->last_error = "Array index out of bounds: " + std::to_string(idx);
            return jd_tag(JdTag::NONE);
        }
        // A copy: storing a row as a handle may grow value_store, and the
        // element must not be read through the iterator after that.
        Value elem = a->elements[(size_t)idx];
        return tagged_out(rt, &elem, out_val, false);
    }, [] { return jd_tag(JdTag::NONE); });
}

// Entry point for tag-7 INDEX dispatch on a key. val_bits is either a VM
// value_store key or a native JdbMap* depending on val_tag; this function
// dispatches to the right getter and returns the field's runtime tag.
// Duplicates jdb_map_get_tagged's read-path rather than cross-linking
// (bridge and native runtime are separate DLLs).
JDRT_API int32_t jdrt_tagged_get(JdRT handle, int64_t val_bits, int32_t val_tag,
                                  const char* key, int64_t* out_val) {
    return bridge_guard(handle, [&]() -> int32_t {
        *out_val = 0;
        if (val_tag == jd_tag(JdTag::VM_HANDLE)) {
            return jdrt_obj_get_tagged(handle, val_bits, key, out_val);
        }
        // Absent stays absent: a base that is not there, and a key that is
        // not in the map, both read as NONE rather than as the integer zero.
        // A value that is no map has no keys. A number, a truth value, a date
        // and NONE raise the interpreter's error, whatever their bits; a text
        // or an array reads as absent.
        if (val_tag != jd_tag(JdTag::NATIVE_MAP)) {
            auto* rt = resolve_rt(handle);
            double d;
            memcpy(&d, &val_bits, sizeof d);
            if (val_tag == jd_tag(JdTag::F64))
                rt->last_error = "Cannot index into " + Value::make_f64(d).to_string();
            else if (val_tag == jd_tag(JdTag::I64))
                rt->last_error = "Cannot index into " + std::to_string(val_bits);
            else if (val_tag == jd_tag(JdTag::BOOL))
                rt->last_error = std::string("Cannot index into ") + (val_bits ? "TRUE" : "FALSE");
            else if (val_tag == jd_tag(JdTag::DATE))
                rt->last_error = "Cannot index into " + Value::make_date(d).to_string();
            else if (val_tag == jd_tag(JdTag::NONE))
                rt->last_error = "Cannot index into NONE";
            return jd_tag(JdTag::NONE);
        }
        auto* m = (JdbMapFwd*)(intptr_t)val_bits;
        if (!m || !key) return jd_tag(JdTag::NONE);
        int64_t idx = -1;
        for (int64_t i = 0; i < m->count; i++) {
            if (m->keys[i] && strcmp(m->keys[i], key) == 0) { idx = i; break; }
        }
        if (idx < 0 && m->lower_keys) {
            std::string lower = jdb_lowered_key(key);
            for (int64_t i = 0; !lower.empty() && i < m->count; i++) {
                if (m->keys[i] && lower == m->keys[i]) { idx = i; break; }
            }
            if (idx >= 0) jdb_warn_upper_key(key, lower);
        }
        if (idx < 0) return jd_tag(JdTag::NONE);
        union { double d; int64_t i; } u;
        u.d = m->values[idx];
        int32_t t = m->tags[idx];
        if (t == jd_tag(JdTag::STR)) {
            const char* s = (const char*)(intptr_t)u.i;
            int64_t n = s ? jdrt_strlen(s) : 0;
            if (s && n < 0) n = (int64_t)strlen(s);
            *out_val = (int64_t)(intptr_t)native_str_from_string(
                s ? std::string(s, (size_t)n) : std::string());
            return jd_tag(JdTag::STR);
        }
        // An integer is held as its bits and a boolean as a double; both
        // travel as the real integer with their own tag, the way
        // jdb_map_get_tagged answers.
        if (t == jd_tag(JdTag::I64)) {
            *out_val = u.i;
            return t;
        }
        if (t == jd_tag(JdTag::BOOL)) {
            *out_val = (int64_t)u.d;
            return t;
        }
        // A stored absent value reads back as absent, like a missing key.
        if (t == jd_tag(JdTag::NONE)) return jd_tag(JdTag::NONE);
        *out_val = u.i;
        // Preserve pointer-ish tags and a date; anything else is treated as
        // f64-in-bits.
        return (t == jd_tag(JdTag::ARR) || t == jd_tag(JdTag::NATIVE_MAP) || t == jd_tag(JdTag::OBJ) ||
                t == jd_tag(JdTag::VM_HANDLE) || t == jd_tag(JdTag::DATE))
                   ? t : jd_tag(JdTag::F64);
    }, [] { return jd_tag(JdTag::NONE); });
}

// Entry point for tag-7 INDEX dispatch on an integer index. For VM arrays
// the result is itself a VM handle (so the caller can keep drilling with
// typed access); for native arrays every element is f64.
JDRT_API int32_t jdrt_tagged_arr_get(JdRT handle, int64_t val_bits, int32_t val_tag,
                                      int64_t idx, int64_t* out_val) {
    return bridge_guard(handle, [&]() -> int32_t {
        *out_val = 0;
        auto* rt = resolve_rt(handle);
        // An index past the end is the interpreter's error, raised through the
        // bridge's error slot so the statement's check picks it up.
        auto out_of_range = [&](int64_t i) {
            rt->last_error = "Array index out of bounds: " + std::to_string(i);
            return jd_tag(JdTag::NONE);
        };
        // A number on a map is the key spelled as text, as in the interpreter;
        // a missing key reads as NONE.
        if (val_tag == jd_tag(JdTag::NATIVE_MAP)) {
            std::string key = std::to_string(idx);
            return jdrt_tagged_get(handle, val_bits, val_tag, key.c_str(), out_val);
        }
        if (val_tag == jd_tag(JdTag::VM_HANDLE)) {
            auto it = rt->value_store.find(val_bits);
            if (it != rt->value_store.end() && it->second.type == ValueType::TENSOR) {
                double d = tensor_cell(it->second, idx);
                memcpy(out_val, &d, sizeof d);
                return jd_tag(JdTag::F64);
            }
            if (it != rt->value_store.end() && it->second.type == ValueType::OBJECT) {
                std::string key = std::to_string(idx);
                return jdrt_obj_get_tagged(handle, val_bits, key.c_str(), out_val);
            }
            if (it == rt->value_store.end() || it->second.type != ValueType::ARRAY)
                return jd_tag(JdTag::NONE);
            auto* a = it->second.as_array();
            if (idx < 0 || (size_t)idx >= a->elements.size()) return out_of_range(idx);
            *out_val = rt->store_value(a->elements[(size_t)idx]);
            return jd_tag(JdTag::VM_HANDLE);
        }
        if (val_tag == jd_tag(JdTag::NONE)) return jd_tag(JdTag::NONE);
        // Only an array has positions. A number is a value, whatever its bits,
        // and indexing it is the interpreter's error.
        bool arr_like = val_tag == jd_tag(JdTag::ARR);
        if (!arr_like) {
            if (val_tag == jd_tag(JdTag::I64)) {
                rt->last_error = "Cannot index into " + std::to_string(val_bits);
            } else if (val_tag == jd_tag(JdTag::F64)) {
                double d; memcpy(&d, &val_bits, sizeof d);
                rt->last_error = "Cannot index into " + Value::make_f64(d).to_string();
            } else {
                rt->last_error = "Cannot index into this type";
            }
            return jd_tag(JdTag::NONE);
        }
        auto* arr = (JdbArray*)(intptr_t)val_bits;
        if (!arr) return jd_tag(JdTag::NONE);
        if (idx < 0 || idx >= arr->length) return out_of_range(idx);
        union { double d; int64_t i; } u;
        u.d = arr->data[idx];
        *out_val = u.i;
        // Per-element tags (flags bit 3) win - they're set by the tagged
        // ARRAY_LITERAL path for `[m{"name"}, m{"age"}, ...]` so each cell
        // carries its real JdTag. Falls back to the array-wide kind bits and
        // finally to F64 for pure-numeric arrays.
        int32_t t;
        if ((arr->flags & 8) && arr->elem_tags) t = (int32_t)arr->elem_tags[idx];
        else if (arr->flags & 2) t = jd_tag(JdTag::STR);
        else if (arr->flags & 4) t = jd_tag(JdTag::BOOL);
        else if (arr->flags & 1) t = jd_tag(JdTag::ARR);
        else if (arr->flags & 16) t = jd_tag(JdTag::DATE);
        else t = jd_tag(JdTag::F64);
        // A bool cell holds a real double and travels as the integer; an I64
        // cell holds the integer's bits already.
        if (t == jd_tag(JdTag::BOOL)) *out_val = (int64_t)u.d;
        return t;
    }, [] { return jd_tag(JdTag::NONE); });
}

// The write that matches jdrt_tagged_arr_get: a cell of a VM array handle or
// of a native array, addressed by position. A compiled `m[0] = v` on a value
// that came out of another container is a handle, not a pointer - writing it
// as a pointer is what made that shape crash.
JDRT_API void jdrt_tagged_arr_set(JdRT handle, int64_t val_bits, int32_t val_tag,
                                  int64_t idx, int64_t bits, int32_t tag) {
    bridge_guard_void(handle, [&] {
        auto* rt = resolve_rt(handle);
        // A map takes every index as a key, a number included, the way the
        // interpreter does; only an array has positions.
        auto cell_of = [&](int32_t t, int64_t b) -> Value {
            switch (static_cast<JdTag>(t)) {
                case JdTag::I64:  return Value::make_i64(b);
                case JdTag::BOOL: return Value::make_bool(b != 0);
                case JdTag::STR:  return value_from_native_str((const char*)(intptr_t)b);
                case JdTag::ARR:  return jdbarray_to_value((JdbArrayFwd*)(intptr_t)b);
                case JdTag::NATIVE_MAP: return jdbmap_to_value((JdbMapFwd*)(intptr_t)b);
                case JdTag::OBJ: return instance_to_value((const void*)(intptr_t)b);
                case JdTag::VM_HANDLE: {
                    auto f = rt->value_store.find(b);
                    return f != rt->value_store.end() ? f->second : Value::make_none();
                }
                case JdTag::NONE: return Value::make_none();
                case JdTag::DATE: {
                    double d;
                    memcpy(&d, &b, 8);
                    return Value::make_date(d);
                }
                default: {
                    double d;
                    memcpy(&d, &b, 8);
                    return Value::make_f64(d);
                }
            }
        };
        // A native container keeps the key itself, so it gets a persistent one
        // the sweep at the end of a loop pass leaves alone.
        if (tag == jd_tag(JdTag::VM_HANDLE) && val_tag != jd_tag(JdTag::VM_HANDLE))
            bits = jdrt_promote_handle(handle, bits);
        if (val_tag == jd_tag(JdTag::NATIVE_MAP)) {
            // The native map stores a whole number and a pointer as their
            // bits, any other number as itself.
            double d;
            if (tag == jd_tag(JdTag::BOOL)) d = (double)bits;
            else memcpy(&d, &bits, 8);
            // The map keeps a copy of a string, as every other setter does, and
            // releases it when the key is written over.
            if (tag == jd_tag(JdTag::STR)) {
                Value text = value_from_native_str((const char*)(intptr_t)bits);
                char* copy = native_str_from_string(text.as_string() ? text.as_string()->data : std::string());
                memcpy(&d, &copy, 8);
            }
            set_jdbmap_key((JdbMapFwd*)(intptr_t)val_bits, std::to_string(idx), d, tag);
            return;
        }
        if (val_tag == jd_tag(JdTag::VM_HANDLE)) {
            auto it = rt->value_store.find(val_bits);
            if (it == rt->value_store.end()) return;
            if (it->second.type == ValueType::OBJECT) {
                it->second.as_object()->set(std::to_string(idx), cell_of(tag, bits));
                return;
            }
            if (it->second.type == ValueType::TENSOR) {
                auto* tp = it->second.as_tensor();
                if (idx < 0 || (size_t)idx >= tp->data.size()) {
                    rt->last_error = "Tensor index out of bounds";
                    return;
                }
                tp->data[(size_t)idx] = cell_of(tag, bits).to_double();
                return;
            }
            if (it->second.type != ValueType::ARRAY) return;
            auto* a = it->second.as_array();
            if (idx < 0 || (size_t)idx >= a->elements.size()) {
                rt->last_error = "Array index out of bounds: " + std::to_string(idx);
                return;
            }
            Value cell;
            switch (static_cast<JdTag>(tag)) {
                case JdTag::I64:  cell = Value::make_i64(bits); break;
                case JdTag::BOOL: cell = Value::make_bool(bits != 0); break;
                case JdTag::STR:  cell = value_from_native_str((const char*)(intptr_t)bits); break;
                case JdTag::ARR:  cell = jdbarray_to_value((JdbArrayFwd*)(intptr_t)bits); break;
                case JdTag::NATIVE_MAP: cell = jdbmap_to_value((JdbMapFwd*)(intptr_t)bits); break;
                case JdTag::OBJ: cell = instance_to_value((const void*)(intptr_t)bits); break;
                case JdTag::VM_HANDLE: {
                    auto f = rt->value_store.find(bits);
                    cell = f != rt->value_store.end() ? f->second : Value::make_none();
                    break;
                }
                case JdTag::NONE: cell = Value::make_none(); break;
                case JdTag::DATE: {
                    double d;
                    memcpy(&d, &bits, 8);
                    cell = Value::make_date(d);
                    break;
                }
                default: {
                    double d;
                    memcpy(&d, &bits, 8);
                    cell = Value::make_f64(d);
                }
            }
            a->elements[(size_t)idx] = std::move(cell);
            return;
        }
        if (val_tag == jd_tag(JdTag::NONE)) return;
        if (val_tag != jd_tag(JdTag::ARR)) {
            rt->last_error = "Cannot index-assign into this type";
            return;
        }
        // A native array: store the cell the way the runtime's own setter does,
        // a number as itself and a pointer as its bits, with the cell's tag.
        auto* arr = (JdbArray*)(intptr_t)val_bits;
        if (!arr || idx < 0 || idx >= arr->length) {
            if (arr) rt->last_error = "Array index out of bounds: " + std::to_string(idx);
            return;
        }
        double d;
        if (tag == jd_tag(JdTag::I64) || tag == jd_tag(JdTag::BOOL)) d = (double)bits;
        else memcpy(&d, &bits, 8);
        arr->data[idx] = d;
        if (arr->elem_tags && (arr->flags & 8)) arr->elem_tags[idx] = (int8_t)tag;
    });
}

// PUSH on a VM array handle: the array itself grows by one cell, which takes
// the value the way jdrt_tagged_arr_set stores one.
JDRT_API void jdrt_tagged_arr_push(JdRT handle, int64_t h, int64_t bits, int32_t tag) {
    int64_t idx = -1;
    bridge_guard_void(handle, [&] {
        auto* rt = resolve_rt(handle);
        auto it = rt->value_store.find(h);
        if (it == rt->value_store.end()) return;
        if (it->second.type != ValueType::ARRAY) {
            rt->last_error = "PUSH: the first argument must be an array";
            return;
        }
        auto* a = it->second.as_array();
        a->elements.push_back(Value::make_none());
        idx = (int64_t)a->elements.size() - 1;
    });
    if (idx >= 0) jdrt_tagged_arr_set(handle, h, jd_tag(JdTag::VM_HANDLE), idx, bits, tag);
}

// FOR EACH in compiled code: what the loop walks and how many passes it
// makes. Each pass reads the loop variable from walk b with
// jdrt_tagged_arr_get and, with two loop variables, the index or key from
// walk a with jdrt_foreach_key. An array, native or a VM handle, is walked as
// it is and a string as its UTF-8 characters; a stays NONE, so the first
// variable is the position. A map is walked over a snapshot taken here: b
// holds its keys for one loop variable, a the keys and b the values for two.
// A number or a channel handle set the error slot and walk nothing, and so
// does NONE, without the error.
JDRT_API int64_t jdrt_foreach_begin(JdRT handle, int64_t val_bits, int32_t val_tag, int32_t pair,
                                    int64_t* a_bits, int32_t* a_tag,
                                    int64_t* out_bits, int32_t* out_tag) {
    return bridge_guard(handle, [&]() -> int64_t {
        auto* rt = resolve_rt(handle);
        *a_bits = 0;
        *a_tag = jd_tag(JdTag::NONE);
        *out_bits = 0;
        *out_tag = jd_tag(JdTag::NONE);
        auto refuse_other = [&]() -> int64_t {
            rt->last_error = "FOR EACH needs an array, a string or a map; walking a channel is interpreter-only";
            return 0;
        };
        auto walk_array = [&](int64_t bits) -> int64_t {
            auto* arr = (JdbArray*)(intptr_t)bits;
            *out_bits = bits;
            *out_tag = jd_tag(JdTag::ARR);
            return arr ? arr->length : 0;
        };
        auto walk_map = [&](const Value& obj) -> int64_t {
            Value keys = Value::make_array();
            Value vals = Value::make_array();
            for (auto& [k, v] : obj.as_object()->fields) {
                keys.as_array()->elements.push_back(Value::make_string(k));
                vals.as_array()->elements.push_back(v);
            }
            int64_t n = (int64_t)keys.as_array()->elements.size();
            int64_t key_bits = (int64_t)(intptr_t)value_to_jdbarray(keys);
            rt->foreach_temps.insert(key_bits);
            if (pair) {
                *a_bits = key_bits;
                *a_tag = jd_tag(JdTag::ARR);
                *out_bits = rt->store_value(std::move(vals));
                *out_tag = jd_tag(JdTag::VM_HANDLE);
            } else {
                *out_bits = key_bits;
                *out_tag = jd_tag(JdTag::ARR);
            }
            return n;
        };
        auto walk_string = [&](const std::string& s) -> int64_t {
            Value chars = Value::make_array();
            for (size_t i = 0; i < s.size(); ) {
                unsigned char c = (unsigned char)s[i];
                size_t len = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
                if (i + len > s.size()) len = s.size() - i;
                chars.as_array()->elements.push_back(Value::make_string(s.substr(i, len)));
                i += len;
            }
            JdbArray* arr = value_to_jdbarray(chars);
            rt->foreach_temps.insert((int64_t)(intptr_t)arr);
            return walk_array((int64_t)(intptr_t)arr);
        };

        if (val_tag == jd_tag(JdTag::ARR)) return walk_array(val_bits);
        if (val_tag == jd_tag(JdTag::NONE)) return 0;
        if (val_tag == jd_tag(JdTag::NATIVE_MAP))
            return walk_map(jdbmap_to_value((JdbMapFwd*)(intptr_t)val_bits));
        if (val_tag == jd_tag(JdTag::STR)) {
            const char* s = (const char*)(intptr_t)val_bits;
            if (!s) return 0;
            int64_t n = jdrt_strlen(s);
            return walk_string(n >= 0 ? std::string(s, (size_t)n) : std::string(s));
        }
        if (val_tag == jd_tag(JdTag::VM_HANDLE)) {
            auto it = rt->value_store.find(val_bits);
            if (it == rt->value_store.end()) return 0;
            const Value& v = it->second;
            if (v.type == ValueType::NONE) return 0;
            if (v.type == ValueType::ARRAY) {
                *out_bits = val_bits;
                *out_tag = jd_tag(JdTag::VM_HANDLE);
                return (int64_t)v.as_array()->elements.size();
            }
            if (v.type == ValueType::STRING) return walk_string(v.as_string()->data);
            if (v.type == ValueType::OBJECT) return walk_map(v);
            return refuse_other();
        }
        return refuse_other();
    }, [] { return 0; });
}

// The first of two FOR EACH loop variables: the key from walk a, or the
// position when a is NONE.
JDRT_API int32_t jdrt_foreach_key(JdRT handle, int64_t a_bits, int32_t a_tag,
                                  int64_t idx, int64_t* out_val) {
    return bridge_guard(handle, [&]() -> int32_t {
        if (a_tag == jd_tag(JdTag::NONE)) {
            *out_val = idx;
            return jd_tag(JdTag::I64);
        }
        return jdrt_tagged_arr_get(handle, a_bits, a_tag, idx, out_val);
    }, [] { return jd_tag(JdTag::NONE); });
}

// After a FOR EACH whose loop variables kept nothing: the keys or characters
// jdrt_foreach_begin built for it go, strings included. Anything else it is
// handed (an array the program owns) is left alone.
JDRT_API void jdrt_foreach_end(JdRT handle, int64_t bits) {
    auto* rt = resolve_rt(handle);
    auto it = rt->foreach_temps.find(bits);
    if (it == rt->foreach_temps.end()) return;
    rt->foreach_temps.erase(it);
    auto* a = (JdbArray*)(intptr_t)bits;
    if (!a) return;
    for (int64_t i = 0; i < a->length; i++) {
        bool is_str = (a->flags & 8) && a->elem_tags ? a->elem_tags[i] == jd_tag(JdTag::STR)
                                                     : (a->flags & 2) != 0;
        if (!is_str) continue;
        union { double d; int64_t p; } u;
        u.d = a->data[i];
        jdrt_str_free((char*)(intptr_t)u.p);
    }
    free(a->data);
    free(a->elem_tags);
    free(a);
}

// Tag-7 INDEX dispatch when the key is tagged too: a string key, native or
// held by a VM value, reads the base as a map, a number reads a VM or native array, and a number on a
// map is the map key spelled as text.
JDRT_API int32_t jdrt_tagged_index(JdRT handle, int64_t val_bits, int32_t val_tag,
                                    int64_t key_bits, int32_t key_tag, int64_t* out_val) {
    return bridge_guard(handle, [&]() -> int32_t {
        *out_val = 0;
        if (key_tag == jd_tag(JdTag::STR)) {
            const char* key = (const char*)(intptr_t)key_bits;
            return jdrt_tagged_get(handle, val_bits, val_tag, key ? key : "", out_val);
        }
        int64_t idx = -1;
        // NaN or a number outside the int64 range is -1, which the reads refuse.
        auto position = [](double d) {
            return (d >= -9.0e18 && d <= 9.0e18) ? (int64_t)d : (int64_t)-1;
        };
        if (key_tag == jd_tag(JdTag::VM_HANDLE)) {
            auto* rt = resolve_rt(handle);
            auto it = rt->value_store.find(key_bits);
            if (it != rt->value_store.end()) {
                const Value& k = it->second;
                if (k.type == ValueType::STRING) {
                    // A copy: the read may grow value_store.
                    std::string key = k.as_string()->data;
                    return jdrt_tagged_get(handle, val_bits, val_tag, key.c_str(), out_val);
                }
                if (k.type != ValueType::NONE && k.type != ValueType::ARRAY &&
                    k.type != ValueType::TENSOR && k.type != ValueType::OBJECT)
                    idx = position(k.to_double());
                // Any other kind names no entry of a map.
                else if (val_tag == jd_tag(JdTag::NATIVE_MAP))
                    return jd_tag(JdTag::NONE);
            }
        } else if (key_tag == jd_tag(JdTag::I64) || key_tag == jd_tag(JdTag::BOOL)) {
            idx = key_bits;
        } else {
            union { double d; int64_t i; } u;
            u.i = key_bits;
            idx = position(u.d);
        }
        if (val_tag == jd_tag(JdTag::ARR)) return jdrt_tagged_arr_get(handle, val_bits, val_tag, idx, out_val);
        if (val_tag == jd_tag(JdTag::VM_HANDLE)) {
            auto* rt = resolve_rt(handle);
            auto it = rt->value_store.find(val_bits);
            if (it != rt->value_store.end() &&
                (it->second.type == ValueType::ARRAY || it->second.type == ValueType::TENSOR))
                return jdrt_tagged_arr_get(handle, val_bits, val_tag, idx, out_val);
        }
        std::string key = std::to_string(idx);
        return jdrt_tagged_get(handle, val_bits, val_tag, key.c_str(), out_val);
    }, [] { return jd_tag(JdTag::NONE); });
}

// Deferred from the obj_get_* block because value_to_jdbarray and the
// JdbArray layout aren't in scope up there.
JDRT_API void* jdrt_obj_get_arr(JdRT handle, int64_t h, const char* key) {
    return bridge_guard(handle, [&]() -> void* {
        auto* rt = resolve_rt(handle);
        const Value* v = obj_field(rt, h, key);
        if (!v) {
            auto* r = (JdbArray*)bridge_must(malloc(sizeof(JdbArray)));
            r->data = nullptr; r->length = 0; r->flags = 0; r->elem_tags = nullptr; r->capacity = 0; r->parent = nullptr;
            return r;
        }
        return value_to_jdbarray(*v);
    }, [] { return nullptr; });
}

// Returns a JdbArray* for functions that return arrays (SPLIT, KEYS, etc.)
JDRT_API void* jdrt_call_typed_arr(JdRT handle, const char* name,
                                    const int64_t* args, const int32_t* tags, int nargs) {
    auto* rt = resolve_rt(handle);
    try {
        auto vargs = typed_args_to_values(rt, args, tags, nargs);
        Value result = rt->vm.call_function(name, vargs);
        rt->last_error.clear();
        return value_to_jdbarray(result);
    } catch (const std::exception& e) {
        note_error(rt, e);
        auto* r = (JdbArray*)bridge_must(malloc(sizeof(JdbArray)));
        r->data = nullptr; r->length = 0; r->flags = 0; r->elem_tags = nullptr; r->capacity = 0; r->parent = nullptr;
        return r;
    } catch (...) {
        rt->last_error = "Internal error in the runtime";
        auto* r = (JdbArray*)bridge_must(malloc(sizeof(JdbArray)));
        r->data = nullptr; r->length = 0; r->flags = 0; r->elem_tags = nullptr; r->capacity = 0; r->parent = nullptr;
        return r;
    }
}

JDRT_API const char* jdrt_last_error(JdRT handle) {
    auto* rt = resolve_rt(handle);
    return rt->last_error.empty() ? nullptr : rt->last_error.c_str();
}

// The ERR code of the last error: the one it carries, else 1.
JDRT_API int64_t jdrt_last_error_code(JdRT handle) {
    auto* rt = resolve_rt(handle);
    return rt->last_error.code != 0 ? rt->last_error.code : 1;
}

// Compiled functions the VM reaches by name. One process-wide table: a
// handler registered on the main thread is called on whichever thread the
// builtin runs on, with that thread's own bridge state for the values.
static std::mutex g_compiled_fns_mutex;
static std::unordered_map<std::string, JdrtCompiledFn> g_compiled_fns;

// The counts of a compiled program live in the program, not in this
// library; a program whose handlers may count hands its guest entry points
// over (jdrt_set_rc_guest_hooks).
static int64_t (*g_rc_guest_enter)(void) = nullptr;
static void (*g_rc_guest_leave)(int64_t) = nullptr;

static bool call_compiled_fn(const std::string& name, const std::vector<Value>& args, Value& out) {
    JdrtCompiledFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_compiled_fns_mutex);
        auto it = g_compiled_fns.find(name);
        if (it == g_compiled_fns.end()) return false;
        fn = it->second;
    }
    bool saved_primary = tls_use_primary;
    // Restores the thread's choice also when a conversion below throws.
    struct PrimaryRestore {
        bool saved;
        ~PrimaryRestore() { tls_use_primary = saved; }
    } primary_restore{ saved_primary };
    // A task's thread keeps its own state, whose builtins refuse those of
    // the program's thread.
    tls_use_primary = g_primary_rt != nullptr && !tls_runs_task;
    JdRTImpl* rt = tls_use_primary ? g_primary_rt : thread_rt();
    std::vector<int64_t> bits;
    std::vector<int32_t> tags;
    std::vector<std::string> keep;
    keep.reserve(args.size());
    std::vector<int64_t> arg_handles;
    for (const Value& v : args) {
        switch (v.type) {
            case ValueType::INT64: case ValueType::INT32: case ValueType::INT16:
            case ValueType::BYTE:
                bits.push_back(v.to_int()); tags.push_back(JD_TAG_I64); break;
            case ValueType::BOOLEAN:
                bits.push_back(v.to_int()); tags.push_back(JD_TAG_BOOL); break;
            case ValueType::FLOAT64: case ValueType::FLOAT32: case ValueType::FLOAT16: {
                double d = v.to_double(); int64_t b; memcpy(&b, &d, sizeof(double));
                bits.push_back(b); tags.push_back(JD_TAG_F64); break;
            }
            case ValueType::STRING:
                keep.push_back(v.as_string() ? v.as_string()->data : std::string());
                bits.push_back((int64_t)(intptr_t)keep.back().c_str());
                tags.push_back(JD_TAG_STR); break;
            default: {
                int64_t h = rt->store_value(v);
                arg_handles.push_back(h);
                bits.push_back(h); tags.push_back(JD_TAG_VM_HANDLE); break;
            }
        }
    }
    // The arguments' handles live as long as the call: what the handler kept
    // of them it copied into a key of its own.
    struct ArgHandles {
        JdRTImpl* rt; std::vector<int64_t>& keys;
        ~ArgHandles() { for (int64_t k : keys) rt->value_store.erase(k); }
    } arg_scope{ rt, arg_handles };
    // On a server's thread the call counts as the main thread's guest; what
    // it made is freed once its answer has been copied into a Value below.
    struct GuestScope {
        int64_t mark;
        ~GuestScope() { if (g_rc_guest_leave) g_rc_guest_leave(mark); }
    } guest{ g_rc_guest_enter ? g_rc_guest_enter() : -1 };
    int64_t ob = 0;
    int32_t ot = JD_TAG_NONE;
    fn(bits.data(), tags.data(), (int32_t)bits.size(), &ob, &ot);
    if (ot == JD_TAG_RAISED) {
        tls_use_primary = saved_primary;
        const char* m = (const char*)(intptr_t)ob;
        throw std::runtime_error(m && *m ? m : "error in " + name);
    }
    if (ot == JD_TAG_NONE) {
        tls_use_primary = saved_primary;
        out = Value::make_none();
        return true;
    }
    auto vals = typed_args_to_values(rt, &ob, &ot, 1);
    tls_use_primary = saved_primary;
    out = vals.empty() ? Value::make_none() : vals[0];
    return true;
}

JDRT_API void jdrt_register_compiled_fn(JdRT handle, const char* name, JdrtCompiledFn fn) {
    if (!name || !fn) return;
    {
        std::lock_guard<std::mutex> lock(g_compiled_fns_mutex);
        g_compiled_fns[name] = fn;
    }
    auto* rt = resolve_rt(handle);
    if (!rt->vm.compiled_call_hook) rt->vm.compiled_call_hook = call_compiled_fn;
    if (g_primary_rt && !g_primary_rt->vm.compiled_call_hook)
        g_primary_rt->vm.compiled_call_hook = call_compiled_fn;
}

JDRT_API void jdrt_set_output_flush_hook(void (*flush)(void)) {
    host_output::flush_hook = flush;
}

JDRT_API void jdrt_set_output_write_hook(void (*write)(const char* text, size_t len)) {
    host_output::write_hook = write;
}

JDRT_API void jdrt_set_host_capture(int depth) {
    // What the VM printed before the change goes out where it was headed.
    std::cout.flush();
    fflush(stdout);
    host_output::capture_depth = depth < 0 ? 0 : depth;
}

JDRT_API void jdrt_set_instance_walk(JdrtInstanceWalk walk) {
    g_instance_walk = walk;
}

JDRT_API void jdrt_set_rc_guest_hooks(void* enter, void* leave) {
    g_rc_guest_enter = (int64_t (*)(void))enter;
    g_rc_guest_leave = (void (*)(int64_t))leave;
}

JDRT_API void jdrt_set_event_dispatcher(JdRT handle, JdrtEventDispatch fn) {
    auto* rt = (JdRTImpl*)handle;
    rt->user_event_dispatch = fn;
    // Wire it into the VM so that event_raise in vm.cpp picks the
    // user dispatcher whenever a handler is registered.
    rt->vm.user_event_dispatch =
        [fn, rt](const std::string& name, const std::vector<Value>& data) {
            if (!fn) return;

            // Flatten: scalar Values pass through as one slot; OBJECT
            // values get expanded into one slot per field, in the order
            // event_poll() built them. The .exe-side trampoline
            // (jdrt_dispatch_event) reads slots positionally per event
            // schema (KEYDOWN: scancode, keycode, key, repeat).
            std::vector<int64_t> args;
            std::vector<int32_t> tags;
            args.reserve(8);
            tags.reserve(8);
            // Joined string arrays live here until the handler has run;
            // a deque keeps each one's c_str() where it was.
            std::deque<std::string> packed;

            auto push_value = [&](const Value& v) {
                switch (v.type) {
                    case ValueType::INT64:
                    case ValueType::INT32:
                    case ValueType::INT16:
                    case ValueType::BYTE:
                    case ValueType::BOOLEAN:
                        args.push_back(v.to_int());
                        tags.push_back(JD_TAG_I64);
                        break;
                    case ValueType::FLOAT64:
                    case ValueType::FLOAT32:
                    case ValueType::FLOAT16: {
                        double d = v.to_double();
                        int64_t bits;
                        memcpy(&bits, &d, sizeof(double));
                        args.push_back(bits);
                        tags.push_back(JD_TAG_F64);
                        break;
                    }
                    case ValueType::STRING:
                        args.push_back((int64_t)(intptr_t)
                            (v.as_string() ? v.as_string()->data.c_str() : ""));
                        tags.push_back(JD_TAG_STR);
                        break;
                    case ValueType::ARRAY: {
                        // e.g. DROPFILES "files": the paths, joined by the
                        // unit separator, which no path or text contains
                        std::string joined;
                        bool first = true;
                        for (auto& el : v.as_array()->elements) {
                            if (!first) joined += '\x1f';
                            joined += el.to_string();
                            first = false;
                        }
                        packed.push_back(std::move(joined));
                        args.push_back((int64_t)(intptr_t)packed.back().c_str());
                        tags.push_back(JD_TAG_ARR);
                        break;
                    }
                    default:
                        args.push_back(v.to_int());
                        tags.push_back(JD_TAG_I64);
                        break;
                }
            };

            // The six SDL events keep their positional wire format - the
            // trampoline reads their slots by fixed schema. Every other
            // event (forms controls, custom names) is keyed: OBJECT fields
            // go out as (key STR, value) pairs so the trampoline can
            // rebuild the info map without knowing the event's schema.
            static const std::unordered_set<std::string> positional_events = {
                "KEYDOWN", "KEYUP", "QUIT", "MOUSEDOWN", "MOUSEUP", "MOUSEMOVE"
            };
            bool keyed = !positional_events.count(name);
            static const char* kValueKey = "value";

            for (const Value& v : data) {
                if (v.type == ValueType::OBJECT && v.as_object()) {
                    for (auto& field : v.as_object()->fields) {
                        if (keyed) {
                            args.push_back((int64_t)(intptr_t)field.first.c_str());
                            tags.push_back(JD_TAG_STR);
                        }
                        push_value(field.second);
                    }
                } else {
                    if (keyed) {
                        args.push_back((int64_t)(intptr_t)kValueKey);
                        tags.push_back(JD_TAG_STR);
                    }
                    push_value(v);
                }
            }
            // Name the object the handler is answering about, so what it
            // writes into its own copy of the info map comes back here.
            ObjectObj* prev_info = tls_event_info;
            tls_event_info = (!data.empty() && data[0].type == ValueType::OBJECT)
                             ? data[0].as_object() : nullptr;
            fn(name.c_str(), args.data(), tags.data(), (int)args.size());
            tls_event_info = prev_info;
        };
}

JDRT_API void jdrt_clear_last_error(JdRT handle) {
    auto* rt = resolve_rt(handle);
    rt->last_error.clear();
}

} // extern "C"
