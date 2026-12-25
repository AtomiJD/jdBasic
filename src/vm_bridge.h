#pragma once
// vm_bridge.h - C-API for the jdBasic VM runtime DLL (jdbrt.dll)
// Native-compiled executables call through this bridge to access
// all 230+ VM builtins (MAP.*, JSON.*, GFX, etc.)

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
  #ifdef JDRT_EXPORTS
    #define JDRT_API __declspec(dllexport)
  #else
    #define JDRT_API __declspec(dllimport)
  #endif
#else
  // POSIX: default visibility is fine - symbols come from a shared library
  // (or static archive) without needing per-symbol annotations.
  #define JDRT_API
#endif

// Opaque handle to the VM runtime
typedef void* JdRT;

// Initialize the runtime (creates VM, registers all builtins)
JDRT_API JdRT  jdrt_init(void);

// Shutdown the runtime (destroys VM)
JDRT_API void  jdrt_shutdown(JdRT rt);

// Close the window and the audio device, before exit()
JDRT_API void  jdrt_close_devices(void);

// On a thread of an ASYNC FUNC, the error a statement of the program's
// thread (INPUT) raises there; NULL on the program's thread
JDRT_API const char* jdrt_task_refusal(const char* name);

// Around a wait of the compiled program: lets the VM's exec lock go so an
// HTTP handler can run, and takes it back (exec_lock.h).
JDRT_API int   jdrt_exec_yield_begin(void);
JDRT_API void  jdrt_exec_yield_end(int depth);

// Call a function by name, passing args as doubles.
// Returns the result as double. Strings are pointer-encoded.
JDRT_API double jdrt_call_f64(JdRT rt, const char* name,
                               const double* args, int nargs);

// Call a function by name, returning a string result.
// Caller must free the returned string with jdrt_free().
JDRT_API char*  jdrt_call_str(JdRT rt, const char* name,
                               const double* args, int nargs);


// Call a void function (SUB) by name.
JDRT_API void   jdrt_call_void(JdRT rt, const char* name,
                                const double* args, int nargs);

// Free a string returned by jdrt_call_str
JDRT_API void   jdrt_free(void* ptr);

// Call returning an opaque VM value handle (for MAP, JSON objects etc.)
// The handle is valid until jdrt_release_value is called.
JDRT_API int64_t jdrt_call_typed_obj(JdRT rt, const char* name,
                                      const int64_t* args, const int32_t* tags, int nargs);

// Release a VM value handle returned by jdrt_call_typed_obj
JDRT_API void jdrt_release_value(JdRT rt, int64_t handle);

// Field access on a VM Value handle (Map / JSON object). The handle was
// returned by jdrt_call_typed_obj or jdrt_obj_get_obj. All return safe
// defaults (0 / "" / 0-handle / empty array) if the key is missing.
JDRT_API double      jdrt_obj_get_f64(JdRT rt, int64_t h, const char* key);
JDRT_API const char* jdrt_obj_get_str(JdRT rt, int64_t h, const char* key);
JDRT_API int64_t     jdrt_obj_get_obj(JdRT rt, int64_t h, const char* key);
JDRT_API void*       jdrt_obj_get_arr(JdRT rt, int64_t h, const char* key);
JDRT_API int64_t     jdrt_obj_exists (JdRT rt, int64_t h, const char* key);
// A step of a chained write: `key`, or position `idx` when it is null. 0 ok,
// 1 no container, 2 out of range; unless `leaf`, `out` gets the child's handle.
JDRT_API int32_t     jdrt_step_write(JdRT rt, int64_t h, const char* key, int64_t idx,
                                     int32_t leaf, int64_t* out);
JDRT_API int64_t     jdrt_obj_is_none(JdRT rt, int64_t h, const char* key);
JDRT_API int64_t     jdrt_obj_delete (JdRT rt, int64_t h, const char* key);

// Dereference a VM Value handle - used when compiled code needs a
// concrete scalar (passing to a runtime function expecting f64/str).
JDRT_API double      jdrt_val_to_f64 (JdRT rt, int64_t h);
JDRT_API const char* jdrt_val_to_str (JdRT rt, int64_t h);
// The same, for a variable declared AS STRING: a channel marker is refused
// with an error in the runtime's error slot.
JDRT_API const char* jdrt_val_to_declared_str(JdRT rt, int64_t h);
// The stored Value's TYPEOF name, so a handle reports NONE / ARRAY / STRING
// rather than the blanket OBJECT its static tag implies.
JDRT_API const char* jdrt_val_type_str(JdRT rt, int64_t h);
JDRT_API int64_t     jdrt_val_length (JdRT rt, int64_t h);
// Integer-indexed access on an array-typed handle; returns a fresh handle.
JDRT_API int64_t     jdrt_val_arr_get(JdRT rt, int64_t h, int64_t idx);
JDRT_API int64_t     jdrt_val_arr_gather(JdRT rt, int64_t h, int64_t idx_bits, int32_t idx_tag);

// Tagged field access: writes val to *out_val, returns tag.
JDRT_API int32_t jdrt_obj_get_tagged(JdRT rt, int64_t h, const char* key, int64_t* out_val);
// The element of a VM array at a position; a row or a map stays a handle.
JDRT_API int32_t jdrt_val_arr_get_tagged(JdRT rt, int64_t h, int64_t idx, int64_t* out_val);
JDRT_API void    jdrt_obj_set_tagged(JdRT rt, int64_t h, const char* key, int64_t bits, int32_t tag);
// Members of a runtime value (COM properties and methods, VM object fields).
JDRT_API int32_t jdrt_member_get(JdRT rt, int64_t obj, int32_t obj_tag,
                                 const char* name, int64_t* out_val);
JDRT_API void    jdrt_member_set(JdRT rt, int64_t obj, int32_t obj_tag,
                                 const char* name, int64_t bits, int32_t tag);
JDRT_API int32_t jdrt_member_call(JdRT rt, int64_t obj, int32_t obj_tag,
                                  const char* name, const int64_t* args,
                                  const int32_t* tags, int nargs, int64_t* out_val);
// Unified dispatchers: auto-detect native map vs VM handle from val_tag.
JDRT_API int32_t jdrt_tagged_get(JdRT rt, int64_t val, int32_t val_tag,
                                  const char* key, int64_t* out_val);
JDRT_API int32_t jdrt_tagged_arr_get(JdRT rt, int64_t val, int32_t val_tag,
                                      int64_t idx, int64_t* out_val);

// Frame-based cleanup: save watermark at loop start, sweep at loop end.
JDRT_API int64_t     jdrt_frame_begin(JdRT rt);
JDRT_API void        jdrt_frame_end  (JdRT rt, int64_t watermark);
// Re-store a temp handle as a persistent one (negative key, never swept).
JDRT_API int64_t     jdrt_promote_handle(JdRT rt, int64_t h);
// A handle assigned to a variable: a persistent copy owned by that variable;
// the variable's previous copy is released when it owned that one.
JDRT_API int64_t     jdrt_adopt_handle(JdRT rt, int64_t owner, int64_t old_key, int32_t old_tag, int64_t h);
JDRT_API void*       jdrt_handle_to_hof_array(JdRT rt, int64_t h);
JDRT_API void        jdrt_free_hof_array(JdRT rt, void* p);
// A VM array (mode bit 0 clear) or map (set) as native containers all the
// way down; mode bit 1 raises a Type mismatch on any other kind but NONE,
// bit 2 releases a fresh builtin answer once converted.
JDRT_API void*       jdrt_handle_to_container(JdRT rt, int64_t h, int32_t mode);

// Type-aware call: each arg has a JdTag (see jdb_tags.h). The wire only
// carries I64 / F64 / STR / ARR / VM_HANDLE; NATIVE_MAP and FUNCREF have
// no wire representation. Values are passed as i64 (f64 bitcast, char*
// and JdbArray* as intptr).
JDRT_API double jdrt_call_typed_f64(JdRT rt, const char* name,
                                     const int64_t* args, const int32_t* tags, int nargs);

JDRT_API char*  jdrt_call_typed_str(JdRT rt, const char* name,
                                     const int64_t* args, const int32_t* tags, int nargs);
// Frees a string jdrt_call_typed_str returned, with the DLL's own allocator.
JDRT_API void   jdrt_str_free(char* s);
// Frees a flat array a VM object field read handed out (no-op for one
// holding pointers).
JDRT_API void   jdrt_free_flat_array(void* a);

JDRT_API void   jdrt_call_typed_void(JdRT rt, const char* name,
                                      const int64_t* args, const int32_t* tags, int nargs);

// Call returning an array (JdbArray*) - for SPLIT, KEYS, VALUES, etc.
JDRT_API void*  jdrt_call_typed_arr(JdRT rt, const char* name,
                                     const int64_t* args, const int32_t* tags, int nargs);


// Call whose answer has no recorded kind: answers the bits and writes what
// they are, so the value arrives as what it is instead of as a number.
JDRT_API int64_t jdrt_call_typed_tagged(JdRT rt, const char* name,
                                        const int64_t* args, const int32_t* tags,
                                        int nargs, int32_t* out_tag);
// The same for a builtin run in the VM on a value of any kind: an array
// answer comes back as a native array whatever its cells hold.
JDRT_API int64_t jdrt_call_typed_native(JdRT rt, const char* name,
                                        const int64_t* args, const int32_t* tags,
                                        int nargs, int32_t* out_tag);

// What a handler wrote into the info map it was handed. A compiled handler
// gets a copy on its own side of the bridge, so this carries the fields back
// into the object the raiser still holds - UNLOAD reading back cancel is the
// first thing that needs it.
JDRT_API void jdrt_event_writeback(void* map);

// Native-mode event dispatch. The bridge's VM holds the
// event_handlers map (set up by __EVENT_ON), but in native mode the
// handler bodies live as LLVM-IR in the .exe - the bridge VM has no
// way to call them. Instead, the .exe-side runtime registers a
// dispatcher function once at startup; whenever the bridge would have
// called vm.call_function(handler_name, ...) for an event, it now
// hands the event off to that dispatcher.
//
// args/tags use the same wire encoding as jdrt_call_typed_*:
//   I64 → raw int64
//   F64 → double bit-cast into int64
//   STR → const char* cast to int64
typedef void (*JdrtEventDispatch)(const char* event_name,
                                   const int64_t* args,
                                   const int32_t* tags,
                                   int nargs);
JDRT_API void jdrt_set_event_dispatcher(JdRT rt, JdrtEventDispatch fn);

// A compiled function the VM may call by name: takes tagged argument slots
// and answers one tagged value. Registered by the .exe for the functions a
// builtin reaches by name, such as HTTP.SERVER handlers.
typedef void (*JdrtCompiledFn)(const int64_t* args, const int32_t* tags, int32_t nargs,
                               int64_t* out_bits, int32_t* out_tag);
JDRT_API void jdrt_register_compiled_fn(JdRT rt, const char* name, JdrtCompiledFn fn);

// A compiled program with handlers and no ASYNC FUNC hands over its
// jdb_rc_guest_enter / jdb_rc_guest_leave, so a handler call on a server's
// thread counts and frees what it made.
JDRT_API void jdrt_set_rc_guest_hooks(void* enter, void* leave);

// A compiled program hands over a function that flushes its own stdout and
// stderr; the VM calls it before it starts a child process.
JDRT_API void jdrt_set_output_flush_hook(void (*flush)(void));

// A compiled program hands over a function that writes text into its own
// stdout, and says how many of its OUTPUT.CAPTURE_BEGIN are open: while one
// is, what the VM prints is written through that function, so the capture
// of the program holds it.
JDRT_API void jdrt_set_output_write_hook(void (*write)(const char* text, size_t len));
JDRT_API void jdrt_set_host_capture(int depth);

// A compiled program hands over the function that walks a TYPE instance of
// its own: it calls sink once for __TYPE__ and once per member, each with the
// name and the value as bits and tag. The bridge copies an instance that
// crosses to the VM into an object that way.
typedef void (*JdrtMemberSink)(void* ctx, const char* key, int64_t bits, int32_t tag);
typedef void (*JdrtInstanceWalk)(const void* obj, JdrtMemberSink sink, void* ctx);
JDRT_API void jdrt_set_instance_walk(JdrtInstanceWalk walk);

// Get last error message (NULL if no error)
JDRT_API const char* jdrt_last_error(JdRT rt);

// ERR code of the last error: the code a failed ASYNC task's error carries,
// 1 for any other error.
JDRT_API int64_t jdrt_last_error_code(JdRT rt);

// Clear the bridge's last-error slot. Called by generated code once it
// has pulled the message into the native runtime's g_err_msg, so the
// next per-stmt propagation check doesn't re-read the same error.
JDRT_API void jdrt_clear_last_error(JdRT rt);

#ifdef __cplusplus
}
#endif
