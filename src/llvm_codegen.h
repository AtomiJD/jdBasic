#pragma once
#ifdef LLVM_CODEGEN

#include <string>
#include <vector>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <stack>
#include <set>
#include <map>
#include <cstdlib>
#include "ast.h"
#include "jdb_tags.h"
#include "llvm-c/Core.h"
#include "llvm-c/Target.h"
#include "llvm-c/TargetMachine.h"
#include "llvm-c/Analysis.h"

class LLVMCodegen {
public:
    LLVMCodegen();
    ~LLVMCodegen();

    bool compile(const std::vector<StmtPtr>& program,
                 const std::string& output_exe,
                 const std::string& source_path = "");
    bool emit_ir(const std::vector<StmtPtr>& program);

    std::string error_msg;
    bool debug_log = false;  // emit line-by-line runtime trace
    // Names the VM registers as builtins, upper case; a call by one of these
    // names is the builtin even when a local of that name exists.
    std::unordered_set<std::string> known_natives;
    // The number of arguments each of those builtins requires, as the VM
    // registers it; a call with fewer raises the VM's run-time error.
    std::unordered_map<std::string, int> known_native_min;
    // Modules the program imports, directly or through another module.
    std::unordered_set<std::string> imported_modules;

#ifdef KERNEL
    // Freestanding target: emit an ELF object for a bare-metal loader instead
    // of a hosted .exe. The object stops at emit_object_file(); boot code,
    // linker script and the bare runtime live outside the compiler.
    bool kernel_target = false;
#endif

    // STRICT/EXPLICIT compile mode. Defaults are OFF during the staged
    // The native compiler (`-c`) is STRICT + EXPLICIT by default: every native
    // compile must declare its variables and types. The interpreter stays loose
    // (it never runs this codegen). A *main* file opts out per-unit with
    // OPTION "EXPLICITOFF" / OPTION "NOSTRICT"; IMPORTed modules are loose
    // unless they opt in (is_strict_here keys on file.empty() = the main file).
    //   explicit_mode: undeclared variable use is a compile error.
    //   strict_mode:   every DIM needs a declared type, every assignment/call
    //                  is type-checked, diagnostics include file:line.
    bool explicit_mode = true;
    bool strict_mode = true;

    // Accumulated compile diagnostics under STRICT/EXPLICIT. Reported after
    // the codegen pass so the user sees every mismatch, not just the first.
    struct Diag { std::string file; int line; std::string msg; };
    std::vector<Diag> diagnostics;
    void report_error(const std::string& file, int line, const std::string& msg) {
        diagnostics.push_back({file, line, msg});
    }

    // Phase 2: compile-time type label. Collapses the parser's width-specific
    // VarType enum into coarse buckets - INTEGER covers all int widths,
    // NUMBER covers all float widths. Width-strict checking can be layered
    // on later if needed; for now the pivot only cares about ptr-vs-scalar
    // mismatches (the class of bug that slipped past the LLVM verifier).
    // STRICT uses this to validate assignments / calls / returns; EXPLICIT
    // uses it to detect uses of undeclared variables (kind == UNKNOWN).
    struct StaticType {
        enum class Kind {
            UNKNOWN,   // not declared - under EXPLICIT, a use is an error
            ANY,       // explicit opt-out (reserved for AS ANY, future)
            INTEGER, NUMBER, STRING, BOOLEAN, DATE,
            ARRAY, MAP, UDT, TENSOR, FUNCREF
        };
        Kind kind = Kind::UNKNOWN;
        std::string name;                    // UDT name (UDT / ARRAY[UDT])
        std::shared_ptr<StaticType> elem;    // ARRAY element type when known

        bool is_unknown() const { return kind == Kind::UNKNOWN; }
        std::string describe() const;
        static StaticType from_vartype(VarType vt, VarType et, const std::string& udt_name);
    };

    // name → declared type. Populated by populate_type_env() from the
    // program's top-level DIMs. Phase 3/4 will extend to FUNC params/locals.
    std::unordered_map<std::string, StaticType> type_env;
    void populate_type_env(const std::vector<StmtPtr>& program);
    // The declared type of the global `name`, or nullptr when no global of
    // that name is declared or a local or parameter of the function being
    // compiled shadows it.
    const StaticType* global_type(const std::string& name) const;

    // Per-file OPTION scope: each imported .jdb file sets its own flags.
    // A strict program can IMPORT a loose module without cascading the
    // strictness. The pre-scan builds these from top-level OPTION_STMTs
    // grouped by their source_file; diagnostic sites consult them via
    // is_explicit_here()/is_strict_here() instead of the global bools.
    std::unordered_set<std::string> explicit_files;
    std::unordered_set<std::string> strict_files;
    bool is_explicit_here(const std::string& file) const {
        if (explicit_files.count(file)) return true;
        return explicit_mode && file.empty();  // inline toggles / main
    }
    bool is_strict_here(const std::string& file) const {
        if (strict_files.count(file)) return true;
        return strict_mode && file.empty();
    }

    // Phase 4: infer the static type of an expression. Conservative -
    // returns UNKNOWN whenever the shape can't be determined without
    // running codegen. Callers treat UNKNOWN as "no check possible".
    StaticType infer_expr_type(const Expr& e) const;
    // Assignment / argument compatibility: can a value of type `src`
    // be used where `dst` is expected? UNKNOWN on either side accepts
    // (avoid false positives while coverage is still incomplete).
    static bool types_compatible(const StaticType& src, const StaticType& dst);

    // Source file of the statement currently being codegen'd. Diagnostics
    // raised from deep inside codegen_expr use this for the file: prefix
    // (Expr itself doesn't carry source_file - only Stmt does).
    std::string m_current_stmt_file;
    // The line of the statement under codegen, so the error check can record
    // where an error happened for ERL and STACK$.
    int m_current_stmt_line = 0;
    // A call was emitted since the last error check, so an error may be set
    bool m_raise_pending = false;
    // The function in whose code a call's arguments are being generated
    LLVMValueRef m_call_args_fn = nullptr;
    // Set once the walk ran out of stack, so the error is reported only once.
    bool stack_error_reported = false;
    // Thrown out of an expression walk that ran out of stack; the statement
    // that contains it catches it.
    struct StackExhausted : std::runtime_error {
        StackExhausted() : std::runtime_error("the program nests too deeply to compile") {}
    };

    // Transient codegen state: true while evaluating an expression whose
    // result will be the LEFT of an INDEX chain (e.g. inner `a{"b"}` of
    // `a{"b"}{"c"}`). Consumers return a raw map ptr (tag=4) instead of a
    // formatted string so the outer INDEX can traverse further.
    //
    // RAII rule: NEVER mutate directly. Use ScopedPtrResult below - a leaked
    // hint into a recursive subexpr is the source of an entire bug class
    // (hint applies to the wrong codegen frame).
    bool m_want_ptr_result = false;
    // Set while the left side of an int index is read: an array cell read
    // there asks its own tag whether it stores a VM value (cell_vm).
    bool m_want_cell_kind = false;
    // The one + expression whose join with a text may answer an array: the
    // value of a target declared AS ARRAY or AS VARIANT, an argument for such
    // a parameter, or the argument of JSON.STRINGIFY$. Every other join of a
    // runtime-typed value and a text is a text. Set with ScopedArrayJoin.
    const Expr* m_array_join = nullptr;
    // The FUNC being compiled is declared AS ARRAY or AS VARIANT: the join
    // it returns may answer an array.
    bool m_fn_returns_join = false;
    // The array literal an INDEX reads from, while it is generated.
    const Expr* m_indexed_literal = nullptr;
    // Set while a SELECT stands for `array |> fn`: fn goes to every value
    // that is not an array, the nesting kept.
    const Expr* m_pipe_select = nullptr;
    const Expr* m_freed_lambda = nullptr;
    std::unordered_set<LLVMValueRef> global_closures;
    // The INDEX expression whose escaping answer codegen_expr is pinning.
    const Expr* m_index_pinning = nullptr;
    // The read of an AS DATE parameter being turned into its date.
    const Expr* m_date_param_read = nullptr;

    // Transient: when set to 0/1/2, an INDEX leaf on a Map (native tag=4 or
    // VM handle tag=6) picks the matching get_* runtime function so the
    // value comes back with the right type instead of always-stringified.
    // -1 = no preference (default = stringify, matches legacy behavior).
    //
    // RAII rule: NEVER mutate directly. Use ScopedLeafTag below.
    int m_want_leaf_tag = -1;
    // Set while the owner of a member or method is generated: a cell read
    // there is an instance, never a whole number.
    bool m_reading_owner = false;
    // The initializer of a DIM declared AS INTEGER, LONG or INT64 while it is
    // compiled: a map field read there keeps a whole number's 64 bits.
    const Expr* m_whole_dim_expr = nullptr;
    // A key read whose NONE is refused, with the kind word of the slot it goes to.
    const Expr* m_none_refused_expr = nullptr;
    const char* m_none_refused_word = nullptr;
    // The leaf hint the expression around a call had: its arguments are read
    // without one, a method's owner with this.
    int m_call_leaf_tag = -1;

private:
    LLVMContextRef ctx;
    LLVMModuleRef  module;
    LLVMBuilderRef builder;

    // Current function being built
    LLVMValueRef current_fn;

    struct VarInfo {
        LLVMValueRef alloca_val;
        int tag;  // JdTag (see jdb_tags.h)
        LLVMValueRef runtime_tag_alloca = nullptr;  // i32 runtime type; used when tag == JD_TAG_RUNTIME
        // For tag == JD_TAG_FUNCREF: the referenced function's return tag,
        // so an indirect call through this variable decodes its result
        // instead of assuming f64. -1 when unknown.
        int funcref_return_tag = -1;
        // For tag == JD_TAG_FUNCREF: the referenced function's name, so PRINT
        // can render it the way the interpreter does instead of formatting the
        // raw pointer.
        std::string funcref_name;
        // For tag == JD_TAG_FUNCREF: the capture-free lambda this variable was
        // assigned, so a later higher-order call can emit an instance whose
        // parameter takes the element kind. Null once anything else landed in
        // the slot.
        const Expr* lambda_src = nullptr;
        // The LLVM function of that lambda's default instance, to tell at run
        // time whether the slot still holds it.
        LLVMValueRef lambda_default = nullptr;
    };

    // Scope stack for local variables (functions push/pop scopes)
    struct Scope {
        std::unordered_map<std::string, VarInfo> vars;
        // The parameters and locals of this scope declared AS a number type
        // or AS BOOLEAN.
        std::unordered_set<std::string> declared_numbers;
    };
    // True when the declarations say the expression is a number or a truth
    // value: a literal, a variable or parameter declared so, a FUNC declared
    // to answer one, or arithmetic on those.
    bool declared_number_expr(const Expr& e) const;
    // SUM, MIN or MAX of one array, or a cell of an array variable read by
    // position: asked for a whole number, it answers the exact one.
    bool whole_leaf_read(const Expr* e);
    std::vector<Scope> scopes;  // scopes[0] = global, scopes.back() = current

    VarInfo* lookup_var(const std::string& name);
    // A bare name that reads as the absent value: NONE and NULL always, since
    // no variable takes those names; NOTHING when no variable in scope has it.
    bool is_none_literal(const std::string& name);
    VarInfo& create_var(const std::string& name, int tag);
    LLVMValueRef scratch_alloca(LLVMTypeRef ty, const char* name);
    // A VM handle about to be stored in variable `name`: a persistent copy
    // owned by that variable's slot (jdrt_adopt_handle). `local_only` looks
    // the variable up in the innermost scope, as a DIM inside a FUNC does.
    LLVMValueRef adopt_vm_handle(const std::string& name, LLVMValueRef h, bool local_only);
    VarInfo* adopt_slot(const std::string& name, bool local_only);
    void adopt_operands(VarInfo* vi, LLVMValueRef ops[3]);
    // Adopt calls emitted before their statement created the variable;
    // finish_pending_adopts fills in owner and old value after the statement.
    struct PendingAdopt { LLVMValueRef call; std::string name; bool local_only; };
    std::vector<PendingAdopt> pending_adopts;
    void finish_pending_adopts();
    // A loop pass as a frame of VM handles: what the pass allocated and no
    // variable adopted is released at its end (jdrt_frame_begin/end).
    LLVMValueRef emit_frame_begin();
    void emit_frame_end(LLVMValueRef watermark);
    LLVMTypeRef param_slot_type(int tag) const;

    // User-defined functions: name -> {LLVMValueRef, return_tag, param_tags}
    struct FuncInfo {
        LLVMValueRef fn;
        int return_tag;             // 0=i64, 1=f64, 2=str, -1=void(sub)
        std::vector<int> param_tags;
        // Literal defaults for trailing parameters a call may leave out.
        // Null for a required one. The call site codegens these through
        // the same path as a supplied argument, so the coercion to the
        // parameter tag happens once, here as everywhere.
        std::vector<const Expr*> param_defaults;
        bool is_async = false;      // ASYNC FUNC: call site spawns a thread
        // A FUNC AS VARIANT with a RETURN that waits for a FINALLY: every
        // text it answers is a text of its own that the caller lets go of.
        bool hands_text = false;
        // The type each parameter was declared with (NONE for none or AS
        // VARIANT): a text handed to a number parameter is converted, one
        // handed to a container parameter is refused.
        std::vector<VarType> declared_types;
        // Parameters declared AS DATE, which declared_types records as STRING.
        std::vector<bool> date_params;
        // Declared AS DATE, whichever kind the body answers its date in.
        bool returns_date = false;
        // Method parameters declared AS ARRAY; a TYPE parameter shares their tag.
        std::vector<bool> array_params;
        bool takes_array(size_t i) const { return i < array_params.size() && array_params[i]; }
        // Parameters declared AS ARRAY or AS VARIANT: a join handed to one may
        // answer an array.
        std::vector<bool> join_params;
        bool takes_join(size_t i) const { return i < join_params.size() && join_params[i]; }
    };
    std::unordered_map<std::string, FuncInfo> user_functions;
    // FUNCs and methods declared AS MAP: a RETURN of a TYPE instance there is refused.
    std::unordered_set<std::string> map_answer_funcs;

    // Cache of "(name@, arity) -> wrapper LLVM function" so HOFs like
    // SELECT/FILTER/REDUCE can pass a JdbMapFn-shaped pointer to the
    // runtime even when the target user FUNC has a non-f64 signature.
    // Wrapper is generated lazily on first reference.
    std::unordered_map<std::string, LLVMValueRef> funcref_wrappers;
    // to_bridge: the answer goes to the bridge (an ASYNC FUNC's thread), which
    // makes its own value of it, so a text is never copied for a caller.
    LLVMValueRef build_funcref_wrapper(const std::string& fn_name, int arity, bool to_bridge = false);
    LLVMValueRef funcref_arg_channel();
    LLVMValueRef funcref_ret_channel();
    // Thread-local: a bit per argument an indirect call hands its callee as
    // a text of its own, and the function the bits are for. A FUNC's
    // wrapper takes them when it is that function and lets go of each such
    // text its FUNC does not keep.
    LLVMValueRef funcref_handed_mask();
    LLVMValueRef funcref_handed_to();
    LLVMValueRef stmt_ref_call_to();
    LLVMValueRef funcref_arg_slot(unsigned idx);
    LLVMValueRef funcref_tag_setter(unsigned n);
    void funcref_put_arg_tag(unsigned idx, LLVMValueRef tag);
    LLVMValueRef funcref_take_arg_tag(unsigned idx, LLVMValueRef by_loop);
    LLVMValueRef funcref_wire_tag(LLVMValueRef t);
    LLVMValueRef funcref_num_tag(LLVMValueRef t);
    LLVMValueRef funcref_unwire_bits(LLVMValueRef f64v, LLVMValueRef tag);
    void emit_scalar_step_check(LLVMValueRef map_ptr, LLVMValueRef key, LLVMValueRef tag);
    LLVMValueRef build_builtin_funcref_wrapper(const std::string& fn_name, int arity);
    LLVMValueRef builtin_funcref_by_name(const std::string& fn_name);

    // Loop control: stack of {break_bb, continue_bb} for EXITDO/EXITFOR/CONTINUE
    struct LoopCtx {
        LLVMBasicBlockRef break_bb;
        LLVMBasicBlockRef continue_bb;
        bool is_for = false;   // FOR and FOR EACH; DO and WHILE are not
        size_t holds = 0;      // FOR EACH walks open when the body begins
        size_t nest_depth = 0; // entries of `nest` open when the loop began
    };
    std::stack<LoopCtx> loop_stack;
    // The loop an EXIT or CONTINUE statement acts on: the innermost loop of
    // the kind it names, or the innermost loop when none of that kind is
    // open.
    LoopCtx loop_target(const Stmt& stmt);
    std::vector<LLVMBasicBlockRef> switch_exits;  // EXITSWITCH targets, innermost last
    std::vector<size_t> switch_nest_depths;       // entries of `nest` open at each SWITCH

    // What the pending answer of a RETURN holds a share of while FINALLY
    // runs: a text made for the RETURN or one the caller is to own (a FUNC
    // whose answers are always fresh), a counted array or map, or, in a
    // VARIANT answer, an array or a map its tag names.
    enum class RetOwn { NOTHING, TEXT, CONTAINER, DYN };
    // Where a jump out of blocks goes: a block of this function (a loop's
    // end or next pass, a SWITCH's end) or out of the function.
    struct ExitTarget {
        bool returns = false;
        LLVMBasicBlockRef bb = nullptr;
        bool release_walks = true;   // lets go of the FOR EACH walks it leaves
        size_t holds = 0;            // FOR EACH walks still open at bb
        size_t nest_depth = 0;       // entries of `nest` still open at bb
        LLVMValueRef ret_val = nullptr;  // the answer, until a FINALLY stops the RETURN
        LLVMValueRef ret_slot = nullptr; // the answer, in the slot of the TRY it waited at
        RetOwn owns = RetOwn::NOTHING;
        bool retained = false;       // a CONTAINER answer was counted when it first waited
        bool text_owned = false;     // a text in a VARIANT answer is the answer's own
        std::vector<LLVMValueRef> hand_back; // TYPE locals the caller gets, emptied after FINALLY
    };
    // The TRY blocks open in the function under codegen, outermost first. An
    // exit leaves them innermost first: a FINALLY of a TRY without CATCH
    // raises the error it holds, and a TRY body or CATCH with a FINALLY stops
    // the exit there: the exit stores its number in the selector and jumps to
    // FINALLY, and after FINALLY the selector picks the code that goes on with it.
    // A RETURN that waits there keeps its answer in the TRY's own slot; while
    // ret_live is set that answer is the TRY's to let go of if FINALLY leaves
    // another way.
    struct NestEntry {
        enum Kind { TRY_BODY, TRY_CATCH, TRY_FINALLY } kind = TRY_BODY;
        bool has_finally = false;
        bool passes_on = false;      // TRY ... FINALLY without CATCH
        size_t try_depth = 0;        // try_stack outside the TRY
        size_t holds = 0;            // FOR EACH walks open at the TRY
        LLVMValueRef selector = nullptr;
        LLVMBasicBlockRef finally_bb = nullptr;
        LLVMValueRef held_flag = nullptr, held_msg = nullptr,
                     held_code = nullptr, held_line = nullptr;
        LLVMValueRef ret_slot = nullptr;
        LLVMValueRef ret_live = nullptr;
        RetOwn ret_owns = RetOwn::NOTHING;
        bool ret_text_owned = false;
        // An error the waiting RETURN raised itself, set again when it goes on.
        LLVMValueRef ret_err_flag = nullptr, ret_err_msg = nullptr,
                     ret_err_code = nullptr, ret_err_line = nullptr;
        std::vector<ExitTarget> pending; // exit k + 1 is pending[k]
    };
    std::vector<NestEntry> nest;
    bool exit_meets_finally(size_t to) const;
    // Whether a RETURN here waits for a FINALLY before it leaves.
    bool exit_stops_at_finally() const;
    void emit_exit(const ExitTarget& ex);
    void emit_release_walks(size_t down_to);
    // Lets go of the answer a cancelled RETURN left waiting at the TRY.
    void emit_drop_waiting_answer(const NestEntry& e);
    // Counts the array or map of an answer once more, or once less.
    void emit_answer_count(LLVMValueRef answer, RetOwn owns, bool retain);
    // Lets go of the answer of a RETURN an error stops on its way out.
    void emit_release_answer(const ExitTarget& ex);
    // Frees the text of a VARIANT answer when its tag names one.
    void emit_drop_dyn_text(LLVMValueRef answer);
    // RETURN and EXITFUNC: the value is stored before any FINALLY runs.
    void emit_return_through(LLVMValueRef val);
    // TYPE locals a RETURN hands back while a FINALLY still has to run.
    std::vector<LLVMValueRef> hand_back_after_finally;
    // The text the RETURN under codegen answers was made for it.
    bool return_text_fresh = false;
    // An i64 slot set to 0 in the entry block.
    LLVMValueRef zeroed_slot(const char* name);

    // TRY/CATCH: stack of catch-block labels. THROW and guarded div-by-zero
    // branch to try_stack.back() when non-empty, else call jdb_throw_uncaught.
    std::vector<LLVMBasicBlockRef> try_stack;

    // GOTO/LABEL: jump targets of the function under codegen, created on
    // first mention so forward jumps resolve. Saved and cleared around each
    // user function; a label left without a terminator fails module verify.
    std::unordered_map<std::string, LLVMBasicBlockRef> label_blocks;

    // CONST tracking: names (upper-cased) bound to user-declared constants.
    // Subsequent assignments throw at runtime.
    std::unordered_set<std::string> const_vars;

    // Booleans are stored as i64 in codegen, but TYPEOF must still report
    // "BOOLEAN" for vars declared AS BOOLEAN or initialized with TRUE/FALSE.
    std::unordered_set<std::string> bool_vars;

    // Variables initialised from CVDATE/DATEADD/NOW are tagged DATE for TYPEOF.
    std::unordered_set<std::string> date_vars;

    // SUBs registered as event handlers via `ON "X" CALL Handler` - their
    // first parameter is forced to tag=3 (JdbArray*) so RAISEEVENT can
    // pass a packed args array.
    std::unordered_set<std::string> event_handler_subs;
    // Functions a builtin calls by name (HTTP.SERVER handlers): their first
    // parameter is a VM handle, their result is runtime-typed, and a
    // wrapper of the uniform tagged shape is registered with the bridge.
    std::unordered_set<std::string> http_handler_subs;
    // Functions whose name is taken with @ anywhere: they may travel as
    // their name through a map or an array and be called from there.
    std::unordered_set<std::string> funcref_named;
    LLVMValueRef build_compiled_call_wrapper(const std::string& fn_name);

    // Functions declared via `DECLARE FUNC ... AS <ret_type>` - populated
    // by a pre-pass in declare_functions(). The bridge dispatch site uses
    // these to route the call through the right jdrt_call_typed_*
    // variant, since FFI names are user-supplied and so cannot live in
    // the static array_returners / string_returners sets.
    std::unordered_set<std::string> ffi_array_returners;
    std::unordered_set<std::string> ffi_string_returners;
    std::unordered_set<std::string> ffi_void_returners;

    // Vars whose array elements are known to be strings - INDEX returns tag=2
    // (decoded char*) for these. Currently populated for the data param of
    // event handler SUBs.
    std::unordered_set<std::string> string_array_vars;
    // Arrays every cell of which is a date, so a cell read answers one.
    std::unordered_set<std::string> date_array_vars;

    // User-defined FUNCs whose RETURN value is an ARR-tagged array whose
    // cells are i8* string pointers. Populated by a Phase-1 fixpoint pass
    // that walks each FUNC body and traces string-array-ness through known
    // string builtins, APPEND, and recursive callee tags. Caller-side
    // (codegen_dim / codegen_let_or_assign) consults this set so
    // `DIM files = walk(root)` adds `files` to string_array_vars.
    std::unordered_set<std::string> string_array_returning_funcs;
    // Functions that answer an array whose cells are arrays, so a caller
    // reading a cell gets the array rather than the bits of one.
    std::unordered_set<std::string> nested_array_returning_funcs;
    // Functions that return STR$ of an array that may hold rows: a caller
    // reads each cell of the answer by the kind it carries.
    std::unordered_set<std::string> str_cells_returning_funcs;

    // Top-level vars that hold a scalar string (DIM x AS STRING / DIM x$ /
    // assigned a LITERAL_STRING). Lets ARRAY_LITERAL tracking recognise
    // `[s1, s2, s3]` as a string array when s1..s3 are string variables
    // rather than literals.
    std::unordered_set<std::string> string_scalar_vars;

    // Vars that hold a scalar map (DIM m = {} / MAP_LITERAL RHS). Lets
    // ARRAY_LITERAL tracking recognise `[m1, m2]` as a map-bearing array so
    // its element reads route through the per-cell-tag getter instead of
    // falling through to the numeric F64 default.
    std::unordered_set<std::string> map_scalar_vars;

    // Vars holding mixed-type array literals (e.g. [1, "Alice", 90]). INDEX
    // on these can't be tagged statically - every cell could be either a
    // numeric f64 or a string pointer. The runtime classifier
    // jdb_array_classify_elem inspects the bit pattern at access time and
    // we hand back a JD_TAG_RUNTIME value carrying the per-cell tag.
    std::unordered_set<std::string> mixed_array_vars;

    // Vars a DIM gave an array of numbers (a literal without strings, IOTA,
    // ZEROS, ONES, RANGE, LINSPACE). A string written into one makes it a
    // mixed array, not a string array.
    std::unordered_set<std::string> number_array_vars;
    bool holds_non_strings(const std::string& name) const { return number_array_vars.count(name) > 0; }
    // Vars one cell of which is written with a value that may not be a text
    // (`a[2] = 5`). A string array among them reads per cell.
    std::unordered_set<std::string> number_cell_vars;
    // `DIM x AS DYNAMIC` globals that were given a tag slot up front.
    std::unordered_set<std::string> tagged_dynamic_dims;
    bool text_cells_only(const std::string& name) const {
        return string_array_vars.count(name) > 0 && number_cell_vars.count(name) == 0;
    }
    // What the cells of STR$(arg) hold, as far as the argument's kind is known
    // before the program runs: only texts (a flat array), only rows (an array
    // of arrays, a matrix), or an array of unknown rank, where each cell is
    // read by its own tag.
    enum class StrCells { Texts, Rows, PerCell };
    StrCells str_cells_of(const Expr* arg);
    // Files the name that STR$(arg) is stored into under the matching set.
    void track_str_result(const std::string& name, const Expr* arg);

    // Vars whose array elements are known to hold map pointers - INDEX decodes
    // the punned-f64 and returns tag=4 so `q = arr[i]; q{"k"} = v` mutates
    // the shared map instead of silently bailing in INDEX_ASSIGN.
    std::unordered_set<std::string> map_array_vars;

    // Vars whose array elements are known to hold VM value handles (tag=6):
    // JSON-parsed nested maps, MAP.* results, etc. PUSH stores the raw i64
    // handle bits via pun_i64_to_f64; INDEX read puns back and returns tag=6
    // so MAP_ACCESS routes through __jdrt_obj_get_* instead of the native
    // JdbMap path (which would crash on a non-ptr handle).
    std::unordered_set<std::string> vm_array_vars;

    // Vars whose array elements are known to hold native array (matrix)
    // pointers - `glyph_cache[ch] = ZEROS([8,7])` and similar. INDEX read
    // puns the f64 element back to an i8* and returns tag=3 so the matrix
    // survives downstream native calls (PLOTRAW, vector arithmetic, etc.)
    // that look for an ARR-tagged argument.
    std::unordered_set<std::string> array_array_vars;
    // Names whose map fields were seen holding an array or a map. Kept
    // apart from array_array_vars: these sets are keyed by name alone, and
    // a field of a map says nothing about a cell of a same-named array.
    std::unordered_set<std::string> field_array_vars;
    // The pre-pass entries for the locals and parameters of one FUNC/SUB,
    // keyed by function name; codegen_function adds them for its body only.
    // Names marked as string or mixed arrays by a top-level array literal,
    // and names the PUSH pre-pass marked; a function's own local or
    // parameter of the first kind does not inherit the mark.
    std::unordered_set<std::string> top_literal_arrays;
    std::unordered_set<std::string> pushed_arrays;
    std::unordered_map<std::string, std::unordered_set<std::string>> local_array_array_by_fn;
    std::unordered_map<std::string, std::unordered_set<std::string>> local_field_array_by_fn;
    // Arrays one cell of which is written with a map, by the FUNC/SUB that
    // owns them ("" for globals). Locals and parameters join
    // mixed_array_vars for that body only.
    std::unordered_map<std::string, std::unordered_set<std::string>> local_map_cell_by_fn;
    // Every such name, local or global, for the return tag.
    std::unordered_set<std::string> map_cell_names;
    // A read by position from a variable that holds rows: STR$ of it answers
    // an array of texts or one text, as the cell's tag says.
    bool reads_row_cell(const Expr& e) const {
        return e.kind == ExprKind::INDEX && e.left && e.left->kind == ExprKind::VARIABLE &&
               !(e.right && e.right->kind == ExprKind::LITERAL_STRING) &&
               array_array_vars.count(e.left->str_val) && !map_cell_names.count(e.left->str_val);
    }
    // FUNCs declared AS a user type: what they answer is no map.
    std::unordered_set<std::string> udt_returning_funcs;

    // Maps a top-level-DIM'd global name to the source file it came from.
    // Used by codegen_let_or_assign to decide whether an implicit assignment
    // inside a SUB should update that global (same file) or create a local
    // alloca (different file / imported module).
    std::unordered_map<std::string, std::string> global_source_file;

    // source_file of the FUNC/SUB currently being codegen'd. Empty while
    // codegen runs over main-level statements.
    std::string current_fn_source_file;

    // Unified exit block for the user FUNC/SUB currently being codegen'd.
    // Every RET in the body branches here instead of emitting ret directly,
    // so the recursion-guard leave can be placed in one spot and the error
    // unwind path has a target to jump to. nullptr when codegen is in main.
    LLVMBasicBlockRef current_exit_bb = nullptr;
    bool              in_lambda = false;       // codegen is inside a LAMBDA body
    // A LAMBDA written as the function argument of SELECT, FILTER, TAKE_WHILE,
    // DROP_WHILE (1) or REDUCE (2): its parameters take the element kind the
    // loop publishes; 0 when the next lambda is not such an argument.
    int               hof_lambda_mode = 0;
    int               hof_elem_hint = 0;       // JdTag of the elements, or JD_TAG_RUNTIME
    int               hof_acc_hint = 0;        // JdTag of the REDUCE accumulator
    LLVMValueRef      current_retval_alloca = nullptr; // null for void / main

    // Emit either "store val→retval; br exit_bb" (inside a user FUNC/SUB,
    // so the guard leave runs on the common exit path) or a plain ret
    // (main). val is ignored for void functions; pass nullptr to return
    // the function's default zero value.
    void emit_fn_return(LLVMValueRef val);

    // After a call that may have set g_err_code, check and branch:
    //   - TRY active here → try_stack.back()
    //   - inside a user FUNC → propagate by exiting the function with
    //     the default retval (caller's per-stmt check picks it up)
    //   - inside main with no TRY → __throw_uncaught + unreachable
    // The builder is left positioned at the fall-through ok block.
    void emit_err_check(const std::function<void()>& on_err = {});
    void emit_bridge_err_pull();
    // Record the line an error happened on, for ERL and STACK$. Every place
    // that raises and jumps straight to the handler needs it: such a jump
    // passes no error check, and the check is the only other place that knows.
    void emit_err_line(int line);
    // Leave a raise: for the enclosing TRY, or out of the function so the
    // caller's check carries the error on, or abort when nobody is left.
    void emit_raise_exit();
    void emit_err_code_branch(const std::function<void()>& on_err = {});
    // The check after a native array read: leaves on an index out of bounds,
    // drops the arguments already made for the user calls it stands in and
    // pulls a bridge error left by an earlier call of the statement first.
    void emit_read_err_check();
    // Cleanups of the user calls whose arguments are being evaluated, with the
    // function they were emitted in.
    std::vector<std::pair<LLVMValueRef, std::function<void()>>> m_arg_cleanups;
    void emit_cell_out(LLVMValueRef bits, LLVMValueRef tag);
    void codegen_input(const Stmt& stmt);

    // LLVM types
    LLVMTypeRef i64_type;
    LLVMTypeRef f64_type;
    LLVMTypeRef i8_ptr_type;
    LLVMTypeRef tagged_val_type;  // {i64, i32} - JdTaggedVal
    LLVMTypeRef i32_type;
    LLVMTypeRef void_type;

    // Runtime function declarations (looked up by name)
    // What a pointer parameter of a runtime binding takes, as its C
    // declaration says: a text, an array it reads, an array it writes in
    // place and answers, or a pointer of another kind.
    enum class PtrParam : uint8_t { Other, Text, Array, ArrayWritten };
    struct RuntimeFunc {
        LLVMValueRef fn;
        LLVMTypeRef fn_type;
        int return_tag;  // 0=i64, 1=f64, 2=str, -1=void
        std::vector<PtrParam> ptr_params = {};  // one per parameter
        PtrParam ptr_param(size_t i) const {
            return i < ptr_params.size() ? ptr_params[i] : PtrParam::Other;
        }
    };
    std::unordered_map<std::string, RuntimeFunc> runtime_funcs;

    // Typed value returned by expression codegen
    struct TypedValue {
        LLVMValueRef val;
        int tag;  // JdTag (see jdb_tags.h)
        LLVMValueRef runtime_tag = nullptr;  // i32 runtime type when tag == JD_TAG_RUNTIME
        // The expression is typed AS a user type: the pointer is a TYPE
        // instance, and a cell, a map field or a runtime-tagged slot that
        // takes it is tagged JD_TAG_OBJ.
        bool instance = false;
        // Set only for a string this expression has just allocated through a
        // runtime call, with no other holder: it may be handed to a slot that
        // takes ownership, or dropped once consumed. Default false, because a
        // value wrongly marked owned is a double free while one wrongly left
        // unowned is only the leak we already have.
        bool owned = false;
        // For a runtime-tagged field read: an i1 saying that a string or an
        // array it answers was allocated for this read alone (a copy out of
        // a VM object). drop_read_temp releases it after a reading consumer.
        LLVMValueRef fresh_ptr = nullptr;
        // An array whose texts this expression made for it.
        bool fresh_texts = false;
        // An array or map this call built for its caller alone (the bridge
        // copies every answer); the caller registers it with the counts.
        bool fresh_container = false;
        // Its cells belong to another array, so its rows are not its own.
        bool fresh_flat = false;
        // i1: a string this program's heap copied out for the read (a
        // native map hands out a copy); drop_read_temp gives it back.
        LLVMValueRef fresh_native = nullptr;
        // i1, for a text read out of a runtime-tagged value: the text was
        // rendered for this read alone (a date, a number, a bool or a
        // container), so a slot that copies it drops it afterwards.
        LLVMValueRef made_text = nullptr;
        // i1, for a runtime-tagged answer: it is an array this call built
        // for its caller alone, which the caller registers with the counts.
        LLVMValueRef fresh_arr = nullptr;
        // i1, for an array cell read as a number ahead of a key read: the
        // cell's own per-cell tag says it stores a VM value, so the key is
        // read through the bridge with the bits as the VM handle.
        LLVMValueRef cell_vm = nullptr;
        // The array and position the cell was read from, beside cell_vm: an
        // index into the cell asks the array for the cell's kind.
        LLVMValueRef cell_arr = nullptr;
        LLVMValueRef cell_idx = nullptr;
        // The joined answer of a call that takes an array or one text.
        bool cells_answer = false;
    };
    // An argument a builtin's own path already evaluated before it fell
    // through to the general call: the general path takes it from here
    // instead of evaluating it a second time.
    std::unordered_map<const Expr*, TypedValue> call_arg_preset;
    // An APPEND whose new cell holds a text made for it: the text and an i1
    // saying it was. The answer's owner lets go of it once it took copies.
    std::unordered_map<const Expr*, std::pair<LLVMValueRef, LLVMValueRef>> append_handed;
    // The branch of the call being generated that took an array in a text
    // argument to the VM; codegen_call joins it with the one-value branch.
    struct CellsArm {
        LLVMBasicBlockRef end = nullptr;
        TypedValue answer{};
    };
    CellsArm m_cells_arm;
    TypedValue codegen_call_body(const Expr& expr);
    TypedValue join_cells_arm(const Expr& expr, TypedValue one, const CellsArm& arm);
    // i1: a value that carries its kind holds an array.
    LLVMValueRef holds_array(const TypedValue& v);
    // The call run in the VM on arguments already evaluated, each with its tag.
    TypedValue call_vm_tagged(const Expr& expr, const std::string& upper,
                              const std::vector<TypedValue>& args);
    // The values of the pipes whose call is being generated, innermost last;
    // a ? placeholder reads the last one.
    std::vector<TypedValue> pipe_values;
    // adopt_vm_handle for a value that may be a VM handle only at run time.
    void adopt_if_vm_handle(const std::string& name, TypedValue& rhs, bool local_only);
    // A text read out of an instance field is copied before a variable keeps
    // it: the field lets go of that text when it is written again or the
    // instance goes.
    void copy_field_text(const Expr& e, TypedValue& rhs);

    // Runtime string functions whose result is NOT a fresh allocation, so it
    // must never be dropped or taken over by a slot.
    static bool returns_shared_string(const std::string& fn_name);
    bool expr_yields_fresh_string(const Expr& e) const;
    // Releases a string temporary its consumer has finished reading, when the
    // expression allocated it for this one use.
    void drop_fresh_temp(const Expr& e, const TypedValue& tv);
    // arrays_too = false where the consumer keeps an array it is handed.
    void drop_read_temp(const TypedValue& tv, bool arrays_too = true);
    // i1 saying that tv, the value of e, is a text handed to its consumer
    // (a STRING made for it, or a run-time text whose fresh_native says
    // so); null when it never is.
    LLVMValueRef handed_text(const Expr& e, const TypedValue& tv);
    LLVMValueRef handed_text(const TypedValue& tv);
    // Sets owned on a STRING that e made for its consumer, so the value
    // carries that on to a consumer that no longer sees e.
    void mark_handed(const Expr& e, TypedValue& tv);
    // After a call of the method compiled as fn_name: the texts handed to
    // parameters it does not keep go.
    void drop_method_args(const std::string& fn_name, const std::vector<TypedValue>& vals);
    // Lets go of a text handed_text answered for, where `handed` (and
    // `when`, if given) hold.
    void drop_handed_text(const TypedValue& tv, LLVMValueRef handed, LLVMValueRef when = nullptr);
    // IIF answering one of two arms of any kind: the arm not chosen lets go
    // of a text handed to it; the answer is i1, the chosen arm's text is
    // the reader's own (null when neither arm is ever handed).
    LLVMValueRef iif_hand_on(LLVMValueRef cond_i1, const Expr& e1, const TypedValue& v1,
                             const Expr& e2, const TypedValue& v2);
    void mark_native_read(TypedValue& tv);
    // A runtime-tagged value bound for a string slot, as an owned string
    // when it is a field read's fresh buffer.
    TypedValue runtime_into_str_slot(const TypedValue& rhs);
    // i1: a runtime tag whose text runtime_to_str renders into a new buffer.
    LLVMValueRef runtime_text_is_made(LLVMValueRef rtag);
    // Drops text when made (an i1) is set.
    void drop_made_text(LLVMValueRef text, LLVMValueRef made);
    TypedValue vm_handle_into_kind(TypedValue rhs, VarType vt);
    TypedValue vm_handle_into_container(const TypedValue& rhs, bool is_map, const Expr* src = nullptr,
                                        bool variable = false);
    // The array argument of AGG or OUTER as a native array pointer: a VM
    // array becomes a counted native tree, as a variable AS ARRAY holds it.
    bool call_answers_own_vm_value(const Expr* src);
    LLVMValueRef native_array_arg(const TypedValue& tv, const Expr* src);

    // Top-level string variables the program only ever writes by plain
    // assignment and never lets alias. Their slots take ownership of what
    // they hold, so the previous buffer is released on overwrite instead of
    // being lost. Computed by scan_owned_str_globals; empty means the older
    // never-free behaviour, which is always safe.
    std::unordered_set<std::string> owned_str_globals;
    // The same for names without $, whose slot is runtime-tagged: only the
    // stores into such a slot consult these.
    std::unordered_set<std::string> owned_rt_globals;
    std::unordered_map<std::string, std::unordered_set<std::string>> owned_rt_locals_by_fn;
    std::unordered_set<std::string> owned_rt_locals;
    void scan_owned_str_globals(const std::vector<StmtPtr>& program);
    // The shadow global holding what a slot currently owns. The release
    // targets this rather than the slot, so a write through any path this
    // analysis did not model can lose a buffer but never free a foreign one.
    std::unordered_map<std::string, LLVMValueRef> owned_str_shadow;
    LLVMValueRef owned_shadow_for(const std::string& var_name);
    // Emits the release-and-take-over sequence. Returns the pointer to store.
    LLVMValueRef take_string_ownership(const std::string& var_name, TypedValue rhs, bool rhs_is_fresh);
    bool owns_text_slot(const std::string& var_name, VarInfo* vi);
    void adopt_runtime_text(const std::string& var_name, TypedValue& rhs);
    LLVMValueRef own_runtime_str(const std::string& var_name, const TypedValue& rhs, const Expr* src);
    // The same for the $ locals a FUNC/SUB declares with DIM and only ever
    // writes by plain assignment. owned_locals_by_fn holds every function's
    // set; owned_str_locals and owned_local_shadow belong to the function
    // being compiled and are released in its exit block. A local handed back
    // by RETURN leaves its shadow empty so the caller takes it over.
    std::unordered_map<std::string, std::unordered_set<std::string>> owned_locals_by_fn;
    std::unordered_set<std::string> owned_str_locals;
    // Locals of the function being generated that a later assignment feeds
    // from an index read or a runtime-typed call; their slots are
    // runtime-typed from the declaration on, so every read asks the tag.
    std::unordered_set<std::string> runtime_later_locals;
    // Parameter names of the function being generated: an element read
    // out of an untyped array parameter asks the cell for its kind.
    std::unordered_set<std::string> current_param_names;
    // Loop variable slots of the FUNC being compiled that a later loop of the
    // same name replaced in the scope: the FUNC's exit lets go of what they
    // counted, as of its live locals.
    std::vector<LLVMValueRef> orphan_loop_slots;
    // Those of them declared without a user type: a global object of the
    // same name does not describe them.
    std::unordered_set<std::string> current_untyped_params;
    // Parameters declared AS DATE; they arrive as the date's text.
    std::unordered_set<std::string> current_date_params;
    // Locals of that function declared AS a user type.
    std::unordered_set<std::string> current_udt_locals;
    // Names declared as `DIM name[n] AS <user type>`: the variable is the
    // array, its cells are the instances. Globals, and the locals of the
    // function being compiled.
    std::unordered_set<std::string> udt_array_globals;
    std::unordered_set<std::string> current_udt_array_locals;
    // TYPE methods declared AS a user type, by their TYPE.METHOD name.
    std::unordered_set<std::string> udt_answering_methods;
    // The answer of a call of the method `full_name`: an instance when the
    // method is declared AS a user type.
    TypedValue method_answer(TypedValue r, const std::string& full_name);
    // A FUNC declared AS a user type, the constructor a TYPE declares, or a
    // method declared AS a user type: its answer is an instance.
    bool func_answers_instance(const std::string& name);
    // The same for top-level variables, over the whole program: a SUB body
    // may assign a global long after the main body has read it statically.
    std::unordered_set<std::string> runtime_later_globals;
    // `$` names declared without AS that a plain assignment feeds from a
    // channel receive; their slots are runtime-typed from the declaration on.
    std::unordered_set<std::string> received_text_globals;
    std::unordered_set<std::string> received_text_locals;
    std::unordered_map<std::string, std::unordered_set<std::string>> received_text_locals_by_fn;
    void scan_received_texts(const std::vector<StmtPtr>& program);
    bool takes_receive(const std::string& var_name) const;
    std::unordered_map<std::string, LLVMValueRef> owned_local_shadow;
    void scan_owned_str_locals(const std::vector<StmtPtr>& program);
    // Slots of variables the program declares as text (their VarInfo tag is
    // STR when their scope closes), for the text counts of JDB_TEXT_RC: every
    // store into one counts the new text and lets go of the old one.
    std::vector<LLVMValueRef> text_slot_list;
    std::unordered_set<LLVMValueRef> text_slots;
    // Runtime-tagged slots: the value slot with its tag slot, both ways.
    std::unordered_map<LLVMValueRef, std::pair<LLVMValueRef, LLVMValueRef>> tagged_text_pairs;
    enum { TEXT_SLOT_OTHER, TEXT_SLOT_STR, TEXT_SLOT_TAGGED, TEXT_SLOT_TAG, TEXT_SLOT_MIXED };
    std::unordered_map<LLVMValueRef, int> text_slot_kind;
    std::unordered_map<LLVMValueRef, LLVMValueRef> tag_slot_of;
    bool text_rc_compile = std::getenv("JDB_TEXT_RC") != nullptr;
    void collect_text_slots(const Scope& scope);
    void collect_all_text_slots();
    void instrument_text_slots();
    // The kind a variable had when a store into its slot was built: one of
    // the TEXT_SLOT_ kinds, with the value slot and, for a runtime-tagged
    // variable, its tag slot. A slot seen with two kinds counts by these.
    struct TextStoreNote { int kind; LLVMValueRef value_slot; LLVMValueRef tag_slot; };
    std::unordered_map<LLVMValueRef, TextStoreNote> text_store_notes;
    // The scope and the name of the variable a slot belonged to at the last
    // statement, and the slots that belonged to none then.
    std::unordered_map<LLVMValueRef, std::pair<size_t, std::string>> text_slot_owner;
    std::unordered_set<LLVMValueRef> text_slot_no_owner;
    LLVMValueRef note_text_store(LLVMValueRef store);
    LLVMValueRef text_slot_address_user(LLVMValueRef slot);
    bool count_text_slot_by_stores(LLVMValueRef slot, std::string& why);
    size_t text_slots_by_store = 0;
    // Under JDB_TEXT_RC: the entry of a made text into the counts, and the
    // mark a loop inside a FUNC or SUB takes for its texts, kept by the mark
    // of its containers.
    void text_made(LLVMValueRef text, LLVMValueRef is_text, int count);
    void text_made_handed(const TypedValue& tv, LLVMValueRef handed, int count);
    void text_let_go(LLVMValueRef text, LLVMValueRef is_text);
    LLVMValueRef text_made_for_call(const TypedValue& tv, LLVMValueRef handed);
    void enter_method_args(const std::string& fn_name, const std::vector<TypedValue>& vals);
    std::unordered_map<LLVMValueRef, LLVMValueRef> method_args_entered;
    bool takes_runtime_str(const TypedValue& rhs, const Expr* src);
    LLVMValueRef text_loop_mark();
    std::unordered_map<LLVMValueRef, LLVMValueRef> text_mark_of;
    LLVMValueRef text_mark_pending = nullptr;
    // The call a call statement makes, and the per-thread flag such a call
    // of a SUB raises: a SUB entered with the flag down was reached from
    // inside an expression and counts as a frame of its own.
    const Expr* m_stmt_call = nullptr;
    bool m_method_by_stmt = false;
    LLVMValueRef text_stmt_call_flag();
    void emit_stmt_park(bool on);
    static bool builtin_parks_program(const std::string& upper);
    LLVMValueRef event_handler_entry(const std::string& fn_name);
    bool owns_local_string(const std::string& var_name) const;
    // Whether a store to this name writes an owned local of the current
    // function: the function owns a local of that name and the name already
    // resolves to it (before its DIM it still names the global).
    bool writes_owned_local(const std::string& var_name);
    // The name the DIM under codegen declares, empty outside a DIM.
    std::string dim_declaring;
    // What each FOR EACH open in the current function holds for its walk: a
    // RETURN from inside it lets go of these as the loop's end would.
    struct ForEachHold {
        LLVMValueRef rc_coll = nullptr;   // counted collection, retained
        bool rc_global = false;
        LLVMValueRef walk_bits = nullptr; // bridge walk to end, or null
        LLVMValueRef key_bits = nullptr;
    };
    std::vector<ForEachHold> foreach_holds;
    void emit_foreach_release(const ForEachHold& h);
    LLVMValueRef owned_local_shadow_for(const std::string& var_name);
    void emit_owned_local_release();
    // User FUNCs whose every RETURN hands back a buffer allocated for the
    // caller, so the result is dropped or taken over like a builtin's.
    std::unordered_set<std::string> fresh_string_funcs;
    // Fresh because each text answer they do not make is copied: they hold
    // a RETURN that waits for a FINALLY.
    std::unordered_set<std::string> copy_all_text_funcs;
    // Inside such a FUNC a string parameter handed back is copied, so the
    // caller's argument still dies after the call.
    bool copy_param_returns = false;
    bool copy_all_text_returns = false;
    const Stmt* escape_scan_fn = nullptr;
    static bool string_param(const Stmt& fn, const std::string& name);
    // JDB_TYPE_REPORT=<file>: every DIM, parameter and FUNC answer without
    // a type, the kind -c gave it and the kinds stored into it, appended
    // to <file> as tab-separated lines (tools/jdb_type_dims.jdb reads it).
    bool type_report = std::getenv("JDB_TYPE_REPORT") != nullptr;
    std::string type_report_main;
    struct TypeSite { std::string kind, file, scope, name, chosen; int line = 0; };
    std::vector<TypeSite> type_sites;
    std::unordered_map<LLVMValueRef, size_t> type_site_of_slot;
    std::unordered_map<LLVMValueRef, std::set<std::string>> type_seen_slot;
    std::map<std::string, std::set<std::string>> type_seen_key;
    std::string type_kind_name(const TypedValue& v, const Expr* src);
    static std::string type_tag_name(int tag);
    void type_note_slot(LLVMValueRef slot, const TypedValue& v, const Expr* src);
    void type_note_key(const std::string& key, const TypedValue& v, const Expr* src);
    void type_site_dim(const Stmt& stmt);
    // JDB_VARIANT_REPORT=<file>: every store of a value whose kind the source
    // does not name into a typed slot (DIM, assignment, argument, RETURN),
    // appended to <file> as tab-separated lines.
    bool variant_report = std::getenv("JDB_VARIANT_REPORT") != nullptr;
    static std::string variant_slot_word(VarType t);
    static bool variant_conversion(const std::string& name);
    std::string variant_source(const Expr& e);
    void variant_store_site(const char* sink, const std::string& file, int line,
                            const std::string& target, const std::string& target_type,
                            const TypedValue& v, const Expr* src);
    // The stores that get a warning: file:line:target of each, once.
    std::set<std::string> variant_warned;
    static int variant_slot_tag(VarType t);
    // Raises when a value that carries its kind is of a kind the slot does
    // not take. on_err runs on the way out.
    void refuse_wrong_kind(const TypedValue& v, int slot_tag, const std::string& word,
                           const std::function<void()>& on_err = {});
    void write_type_report(const std::vector<StmtPtr>& program);
    // Maps built by a MAP_LITERAL whose cells are scalars, strings and maps
    // of the same kind: nothing else points into them, so a consumer that
    // copies the map may free the whole tree (jdb_map_free_tree).
    std::unordered_set<LLVMValueRef> pure_map_literals;
    // Reference counts for arrays and maps (jdb_rc_* in jdb_runtime.cpp).
    // A container made where nothing untracked can take it is registered;
    // a variable store counts it; the end of a loop pass frees what nobody
    // counts. Inside rc_escape a value goes somewhere that does not count
    // (a cell, a builtin that keeps its arguments): what is made there is
    // not registered, and what a variable or a FUNC hands over is pinned.
    friend struct ScopedRcEscape;
    friend struct ScopedJoin;
    bool rc_on = false;
    // JDB_RC_RULE at compile time: containers counted by one rule (epic #1261
    // stage 4 prototype); the program tells its runtime at start.
    bool rc_rule = false;
    // JDB_VARIANT at compile time (epic #1261 stage 5): a variable without
    // AS holds its value as bits and a run-time tag, whatever is assigned.
    bool variant_mode = std::getenv("JDB_VARIANT") != nullptr;
    int rc_escape = 0;
    bool bind_literal_funcrefs(const Expr& lit, std::vector<TypedValue>& elems);
    static bool rc_tag(int t) {
        return t == JD_TAG_ARR || t == JD_TAG_NATIVE_MAP || t == JD_TAG_RUNTIME;
    }
    LLVMValueRef rc_bits(LLVMValueRef v);
    LLVMValueRef rc_born(LLVMValueRef p, int kind, bool rows = false);
    LLVMValueRef rc_tree_born(LLVMValueRef p, int kind);
    // A slot that took a number before it took a container counts only what
    // it was handed since; this i8 says whether it counts what it holds now.
    std::unordered_map<LLVMValueRef, LLVMValueRef> rc_count_flags;
    LLVMValueRef rc_count_flag(LLVMValueRef slot);
    void rc_born_if_array(LLVMValueRef bits, LLVMValueRef tag);
    // i1: the value behind bits and a runtime tag is a VM array of cells, or,
    // with native_too, a native array.
    LLVMValueRef runtime_is_array(LLVMValueRef bits, LLVMValueRef tag, const char* name,
                                  bool native_too);
    // A join answer that is an array, read only by its one consumer: the
    // texts the join made in it go with it.
    void own_join_texts(const TypedValue& tv);
    void rc_pin(const TypedValue& tv);
    void rc_slot_store(LLVMValueRef slot, LLVMValueRef val, int old_tag, int new_tag);
    void rc_retain_slot(LLVMValueRef slot);
    void rc_release_locals(size_t first_scope);
    LLVMValueRef rc_mark();
    void rc_drain(LLVMValueRef mark);
    void scan_fresh_string_funcs(const std::vector<StmtPtr>& program);
    // Per user FUNC/SUB, whether each parameter may outlive the call: handed
    // back, stored, aliased or passed on to somewhere that keeps it. A string
    // the caller allocated for a parameter that does not escape dies after
    // the call. Missing entries count as escaping.
    std::unordered_map<std::string, std::vector<bool>> param_escapes;
    // Variables that own the closure they hold: every assignment hands them
    // a new one (a LAMBDA or a FUNC answering one), and they are only called,
    // handed to SELECT/FILTER/REDUCE/TAKE_WHILE/DROP_WHILE, or passed to a
    // FUNC parameter that does not escape. Such a slot frees the closure it
    // held when it takes the next one, and a local frees it when its FUNC
    // returns.
    std::unordered_set<std::string> owned_closure_globals;
    std::unordered_map<std::string, std::unordered_set<std::string>> owned_closure_locals_by_fn;
    std::unordered_set<std::string> owned_closure_locals;
    // The slots of those locals the FUNC being generated has written, freed
    // in its exit block whatever block scope they were declared in.
    std::vector<LLVMValueRef> closure_local_slots;
    void scan_owned_closures(const std::vector<StmtPtr>& program);
    bool owns_closure_slot(const std::string& name) const;
    void free_closure_in_slot(LLVMValueRef slot, bool note_local = true);
    void scan_param_escapes(const std::vector<StmtPtr>& program);
    std::unordered_set<std::string> fn_local_names(const Stmt& fn) const;
    // The globals the top level declares with DIM. A FOR or FOR EACH inside
    // a FUNC or SUB loops over such a global unless the FUNC declares the
    // name itself; any other loop variable there is the FUNC's own.
    std::unordered_set<std::string> dim_globals;
    void collect_dim_globals(const std::vector<StmtPtr>& program);
    // Whether a loop variable inside the FUNC being compiled is the global.
    bool loop_var_is_global(const std::string& name) const;
    // Warns on stderr that a FOR / FOR EACH in a FUNC writes the global `name`.
    void warn_loop_writes_global(const Stmt& stmt, const char* loop_kind, const std::string& name);
    std::unordered_set<std::string> loop_global_warned;
    int each_global_counter = 0;
    int destruct_src_counter = 0;
    // With answer set, only that expression is judged (a LAMBDA body), and a
    // bare p as the whole answer escapes.
    bool body_lets_escape(const std::vector<StmtPtr>& body, const std::string& p,
                          const Expr* answer = nullptr);
    // FOR EACH loops after which the keys or characters walked can go.
    std::unordered_set<const Stmt*> foreach_release;
    void scan_foreach_release(const std::vector<StmtPtr>& program);
    // Variables whose arrays only ever have their cells read and copied:
    // an array the bridge built for one of them takes its strings with it
    // when it is freed.
    std::unordered_set<std::string> cell_owner_vars;
    // Locals a FUNC returns whose texts its call site may take, by kind.
    std::unordered_map<std::string, int> lent_locals;
    const Expr* cell_owner_rhs = nullptr;
    // Whether the call being compiled answers into a place that escapes the
    // counts, as the statement around it sees it (inside the call the
    // arguments' own escape rule holds).
    bool m_call_escapes = false;
    // Operands consumed in place by something that only reads them (a PRINT
    // item, the argument of LEN): no text goes into them and no cell leaves.
    const Expr* read_only_operand = nullptr;
    struct ScopedReadOnly {
        LLVMCodegen* cg; const Expr* saved;
        ScopedReadOnly(LLVMCodegen* c, const Expr* e) : cg(c), saved(c->read_only_operand) { c->read_only_operand = e; }
        ~ScopedReadOnly() { cg->read_only_operand = saved; }
    };
    // A cell of a call's answer read in place (`LEN(SPLIT(s$, ",")[0])`):
    // the answer is the operand that is only read.
    static const Expr* read_only_target(const Expr* e) {
        if (e && e->kind == ExprKind::INDEX && e->left && e->left->kind == ExprKind::CALL)
            return e->left.get();
        return e;
    }
    std::unordered_set<std::string> iif_returning_funcs;
    // Variables only ever given array or map literals, whose cells are only
    // read in place: a container written into one of their cells, from a
    // literal, a call or a variable, is counted by the cell (jdb_rc_adopt).
    std::unordered_set<std::string> child_owner_vars;
    void scan_child_owners(const std::vector<StmtPtr>& program);
    // The cell-owner scans judge each variable by its uses alone. A FUNC's
    // own local is keyed with the FUNC's name, so a same-named variable
    // elsewhere neither bans nor vouches for it; a global, and a local DIM
    // that shadows one, keeps its bare name.
    std::unordered_map<std::string, std::unordered_set<std::string>> owner_locals_by_fn;
    std::string current_fn_name;  // the FUNC or SUB being generated, "" in the main program
    void build_owner_locals(const std::vector<StmtPtr>& program);
    std::string owner_key(const std::string& fn, const std::string& name) const;
    std::string owner_key_here(const std::string& name) const { return owner_key(current_fn_name, name); }
    // bool_vars and date_vars hold a global's name, and a FUNC's own
    // variable as FUNC + '\x1f' + NAME, so a BOOLEAN or a DATE in one FUNC
    // says nothing about the same name in another.
    bool named_in(const std::unordered_set<std::string>& set, const std::string& name);
    void note_named(std::unordered_set<std::string>& set, const std::string& name, bool declaring);
    bool is_bool_name(const std::string& name) { return named_in(bool_vars, name); }
    void note_bool_name(const std::string& name, bool declaring) { note_named(bool_vars, name, declaring); }
    bool is_date_name(const std::string& name) { return named_in(date_vars, name); }
    void note_date_name(const std::string& name, bool declaring) { note_named(date_vars, name, declaring); }
    bool adopts_value(const std::string& var, const Expr* value);
    // Whether a member AS ARRAY or AS MAP counts the container written into
    // it: one the write made (a literal, a call, an operator) or one a
    // variable slot counts. Any other value is held as it escapes.
    bool member_adopts(const Expr* value);
    bool literal_cell_counts(const Expr& e);
    // cell_idx: adopt only if that cell of the array parent holds the child.
    void rc_adopt(LLVMValueRef parent, const TypedValue& child, LLVMValueRef cell_idx = nullptr);
    void scan_cell_owners(const std::vector<StmtPtr>& program);
    bool hands_on_cells(const Expr& e);
    int lend_kind(const Expr& e);
    void if_array(const TypedValue& tv, const std::function<void(LLVMValueRef)>& call);
    void rc_lend_texts(const TypedValue& tv, int how);
    void rc_claim_texts(const TypedValue& tv);
    bool reverse_of_cells(const Expr& e);
    bool param_escapes_at(const std::string& fn, size_t i) const;

    std::string dim_funcref_name(const TypedValue& tv);
    bool is_text_concat(const Expr& e) const;
    static const Expr* stored_lambda_src(const Expr* e);
    bool hof_fn_answers_str(const Expr& fn_arg) const;
    void record_stored_lambda(VarInfo& vi, const Expr* e, const TypedValue& rhs);

    // Setup
    void init_module();
    void declare_runtime_functions();
    void create_main_function();

    // Pre-pass: declare all FUNC/SUB signatures before codegen
    void declare_functions(const std::vector<StmtPtr>& program);

    // Codegen
    void codegen_program(const std::vector<StmtPtr>& program);
    void codegen_stmt(const Stmt& stmt);
    void codegen_let_or_assign(const Stmt& stmt);
    bool codegen_self_append(const Stmt& stmt);
    LLVMValueRef emit_push_cell(const Expr& target, const Expr& item, LLVMValueRef arr_ptr, TypedValue& val_tv,
                                LLVMValueRef tagged_bits = nullptr, LLVMValueRef tagged_tag = nullptr);
    void codegen_dim(const Stmt& stmt);
    // STATIC DIM <name> [AS T] [= init] inside a FUNC/SUB. Allocates a
    // module-private global plus an i1 init guard, wraps the init in a
    // first-call branch, and records the slot in scope.vars so subsequent
    // reads/writes route through the regular alloca-based load/store path.
    void codegen_static_dim(const Stmt& stmt);
    void codegen_index_assign(const Stmt& stmt);
    void codegen_chain_set(const Stmt& stmt, const VarInfo& vi,
                           const std::vector<TypedValue>& keys);
    void codegen_print(const Stmt& stmt);
    void runtime_type_loop_vars(const Stmt& loop);
    // Names DIMmed with a type (AS INTEGER, AS DOUBLE...): a loop never
    // turns them runtime-typed.
    std::unordered_set<std::string> declared_type_vars;
    // Top-level names DIMmed AS a number, known before any FUNC or SUB that
    // writes them is compiled.
    std::unordered_set<std::string> declared_number_globals;
    // Top-level names DIMmed AS a number kind or BOOLEAN, with that kind:
    // NONE stored into one is refused.
    std::unordered_map<std::string, VarType> number_slot_globals;
    // The kind word of the variable an assignment writes when it is declared
    // AS a number kind or BOOLEAN, else nullptr.
    const char* declared_number_word(const std::string& name);
    // An i1 that holds when the value's tag says NONE (its runtime tag, or
    // the kind a VM value reports); nullptr when its static tag says another kind.
    LLVMValueRef tag_says_none(const TypedValue& v);
    // Raises before the store when the value is NONE by its tag, and for a
    // whole-number kind when it is a floating-point number outside 64 bits.
    void refuse_none_number(const TypedValue& v, const char* word);
    // Raises "Integer overflow" when v is a floating-point number (by its
    // static or runtime tag) outside the 64-bit signed range.
    void refuse_int_overflow(const TypedValue& v);
    // Raises when none (an i1 or a nonzero integer) holds.
    void refuse_none_if(LLVMValueRef none, const char* word);
    // Variables declared AS ARRAY or AS MAP without a user type, with that
    // kind: a VM value stored into one becomes a native container. Globals
    // come from the pre-pass, locals of the body being compiled from their DIM.
    std::unordered_map<std::string, int> declared_container_globals;
    std::unordered_map<std::string, int> declared_container_locals;
    int declared_container_kind(const std::string& name);
    // Variables declared AS STRING (not a date), found the same way: a channel
    // marker stored into one is refused.
    std::unordered_set<std::string> declared_text_globals;
    std::unordered_set<std::string> declared_text_locals;
    bool declared_as_text(const std::string& name);
    // Variables and parameters declared AS ARRAY or AS VARIANT, found the
    // same way: a join written into one may answer an array.
    std::unordered_set<std::string> array_join_globals;
    std::unordered_set<std::string> array_join_locals;
    bool takes_array_join(const std::string& name);
    // An index expression that is a variable declared AS ARRAY or a cell
    // read, or arithmetic over one: it may hold an array of positions, so a
    // runtime-tagged value of it is dispatched on its tag instead of being
    // read as one position.
    bool index_admits_array(const Expr& idx);
    // Globals DIMmed AS DATE.
    std::unordered_set<std::string> declared_date_globals;
    // Number globals an assignment adds tagged cells to (`t = t + m{k}`):
    // their DIM keeps them runtime-typed instead of narrowing to the
    // initializer's kind.
    std::unordered_set<std::string> arith_runtime_globals;
    // Statements the compiler writes itself (a destructuring split into one
    // LET per target); kept for the life of the module.
    std::vector<StmtPtr> synth_stmts;
    // Top-level names DIMmed to a table (rows), marked before the FUNCs and
    // SUBs that read them are compiled.
    std::unordered_set<std::string> table_globals;
    // Globals whose every write is a text (appended or into a cell), marked
    // as string arrays before the FUNCs and SUBs are compiled.
    std::unordered_set<std::string> text_globals;
    void codegen_for(const Stmt& stmt);
    void codegen_if(const Stmt& stmt);
    void codegen_do_loop(const Stmt& stmt);
    void codegen_function(const Stmt& stmt);
    LLVMBasicBlockRef get_label_block(const std::string& name);
    void codegen_return(const Stmt& stmt);
    void codegen_switch(const Stmt& stmt);
    void codegen_for_each(const Stmt& stmt);
    void codegen_enum(const Stmt& stmt);
    void codegen_type_decl(const Stmt& stmt);
    // When set, codegen_type_decl declares the methods and leaves their
    // bodies to codegen_type_methods, so every TYPE is known to each body.
    bool m_defer_type_methods = false;
    void codegen_type_methods(const Stmt& stmt);

    // UDT type registry: type_name → list of {field_name, is_string, udt_type}
    // udt_type names the user type of a member declared AS <user type>,
    // empty for every other member.
    struct UDTField { std::string name; bool is_string; std::string udt_type; bool is_map = false; bool is_bool = false;
                     // Declared as a number, text or truth value, not as a date.
                     bool is_plain = false;
                     // Declared as a whole-number kind (BYTE .. INT64).
                     bool is_int = false;
                     // Declared AS ARRAY: the array's bits sit in the number slot.
                     bool is_array = false; };
    std::unordered_map<std::string, std::vector<UDTField>> udt_types;
    // The instances the constructors made for members of other types, each
    // waiting for its type's INIT to be called at the end of its constructor.
    struct MemberInit { LLVMValueRef ctor; LLVMValueRef instance; std::string type_name; };
    std::vector<MemberInit> m_member_inits;
    void emit_member_inits();
    void register_udt_fields(const Stmt& type_decl);
    const UDTField* udt_field(const std::string& type_name, const std::string& field_name);
    // A member declared as a whole number, read from its double slot.
    TypedValue udt_int_read(LLVMValueRef obj, LLVMValueRef field);
    void udt_set_number(LLVMValueRef obj, LLVMValueRef field, const TypedValue& val,
                        const UDTField* fld);
    // A member declared AS MAP or AS ARRAY: its slot holds the container's
    // pointer, read back with the declared kind as the tag.
    TypedValue udt_container_read(LLVMValueRef obj, LLVMValueRef field, const UDTField& fld);
    void udt_set_container(LLVMValueRef obj, LLVMValueRef field, TypedValue val,
                           const UDTField& fld, const Expr* src);
    LLVMValueRef runtime_to_int(const TypedValue& tv);
    // Static user type of an expression, empty when unknown.
    std::string expr_udt_type(const Expr& e);
    // Whether the program types the expression AS a user type, so its value
    // is a TYPE instance.
    bool expr_is_instance(const Expr& e);
    const Expr* m_instance_mark = nullptr;
    // The tag a value takes into a cell, a map field or a runtime-tagged
    // slot: JD_TAG_OBJ for an instance, any other value its static tag.
    static int stored_tag(const TypedValue& v) {
        return v.instance && (v.tag == JD_TAG_ARR || v.tag == JD_TAG_NATIVE_MAP) ? JD_TAG_OBJ : v.tag;
    }
    static TypedValue as_instance(TypedValue v) { v.instance = true; return v; }
    LLVMValueRef stored_tag_const(const TypedValue& v) {
        return LLVMConstInt(i32_type, (unsigned long long)stored_tag(v), 0);
    }
    // The declared member a member read names (b.meta, x.inn.m, cells[i].k),
    // null when the owner's user type is not known at compile time.
    const UDTField* member_udt_field(const Expr& e);
    // A member declared AS a user type (a.nxt, a.nxt.nxt, p.inner) or a
    // variable this scope declared AS one: its value is an instance pointer,
    // null when the member was never written. ISNONE and TYPEOF read null
    // as NONE.
    bool udt_ptr_expr(const Expr& e);
    // Static user type named by a dotted path: root variable, then fields.
    std::string dotted_udt_type(const std::string& dotted);
    // Follows a dotted path through nested instances. Returns the pointer
    // of the object that holds the last field; holder_type receives that
    // object's type and leaf_field the remaining field name. With
    // make_own_kind an empty member on the way gets its instance.
    LLVMValueRef udt_walk_path(LLVMValueRef root_ptr, const std::string& root_type,
                               const std::vector<std::string>& segs,
                               std::string& holder_type, std::string& leaf_field,
                               bool make_own_kind = true);
    // The owner of a member write, reached through members AS a user type:
    // an empty member gets its instance, as udt_walk_path does for a dotted
    // name. Any other owner is read as is.
    TypedValue udt_write_owner(const Expr& e);
    // A TYPE that declares a member of this name AS its own type, empty when
    // none does. A write through such a member on an owner whose type the
    // program does not state may have to make the instance, and is refused.
    std::string own_kind_member_type(const std::string& member);
    void refuse_untyped_owner_write(const std::string& member, const std::string& target,
                                    int line);
    LLVMValueRef udt_ptr_from(TypedValue tv);
    // Whether the owner of a member read takes the hint of what the member
    // is wanted as: anything but an element read, and a cell of an array.
    bool owner_keeps_hint(const Expr& owner);
    // Runs in_range() when the whole number v lies within +-2^53, where its
    // double is exact, else past_range(); joins their answers when both give one.
    LLVMValueRef split_small_int(LLVMValueRef v, const std::function<LLVMValueRef()>& in_range,
                                 const std::function<LLVMValueRef()>& past_range);
    // "TYPE=k;..." for every TYPE that declares a member of this name; with
    // ints a whole-number member is i instead of n.
    std::string udt_kind_table(const std::string& field, bool ints = false);
    // Runs vm() when a runtime-tagged value holds a VM or COM object and
    // native() otherwise; joins their runtime-tagged answers. to_vm, when
    // given, is the condition for vm() instead of the tag.
    TypedValue runtime_owner_split(const TypedValue& obj,
                                   const std::function<TypedValue()>& vm,
                                   const std::function<TypedValue()>& native,
                                   LLVMValueRef to_vm = nullptr);
    // A method called on a runtime-tagged value, dispatched on the type of
    // the instance it holds; args are evaluated already.
    TypedValue udt_call_runtime(const TypedValue& obj, const std::string& method,
                                const std::vector<TypedValue>& args);
    // Whether a method call on an instance picks the method by the instance's
    // TYPE: there are several TYPEs and one declares it with nargs parameters.
    bool udt_method_by_instance(const std::string& method, size_t nargs);
    // Evaluates args and calls the method of the TYPE of the instance at
    // this_ptr.
    TypedValue udt_call_instance(LLVMValueRef this_ptr, const std::string& method,
                                 const std::vector<ExprPtr>& args);
    // A runtime-tagged value in the shape an untyped (f64) parameter takes.
    LLVMValueRef runtime_to_untyped_param(TypedValue tv);
    // A run-time typed argument for a pointer parameter; fresh_arr and
    // fresh_str receive the array or text made from a VM value (null on the
    // other paths), for the caller to free after the call.
    LLVMValueRef vm_container_param(const TypedValue& av, int expected_tag,
                                    bool refuse_scalars = false);
    void emit_refuse_map_arg(const TypedValue& v, const char* message, int line);
    // SUM, PRODUCT, MEAN, MEDIAN, VARIANCE, STDEV, ANY or ALL of one value,
    // reduced in the runtime by the kind the value carries; the answer has
    // the type of the builtin's direct binding (f64, or i64 for ANY and ALL).
    LLVMValueRef emit_reduce_by_kind(const std::string& upper, const TypedValue& v);
    std::unordered_set<const Expr*> refused_param_calls;
    std::unordered_map<std::string, std::string> user_function_file;
    std::string m_fn_source_file;
    // Parameters of the lambdas being generated; they hide a parameter of
    // the same name of the SUB or FUNC around them.
    std::unordered_set<std::string> lambda_own_params;
    bool calls_through_param(const std::string& name);
    LLVMValueRef runtime_ptr_arg(TypedValue tv, LLVMValueRef* fresh_arr = nullptr,
                                 LLVMValueRef* fresh_str = nullptr,
                                 PtrParam kind = PtrParam::Text);
    // A VM value read where only a scalar fits becomes the native value it
    // holds: a VM text a bridge text (fresh_ptr set, give it back with
    // drop_read_temp), any other VM value its number. Native values pass.
    TypedValue vm_scalar_as_native(const TypedValue& tv);
    // TYPE methods whose untyped parameters a call site hands a pointer
    // kind: those parameters are runtime-typed (by method name, per index).
    std::unordered_map<std::string, std::vector<bool>> method_runtime_params;
    void push_runtime_arg(const TypedValue& av, std::vector<LLVMValueRef>& args);
    LLVMValueRef truth_slot(TypedValue av);
    void push_method_arg(const TypedValue& av, int expected, std::vector<LLVMValueRef>& args,
                         bool declared_array = false);
    void emit_not_an_array();
    LLVMValueRef funcref_wire_bits(TypedValue tv);
    // A FUNC whose result kind is only known at run time returns this pair
    // of value bits and JdTag, the shape a tagged map read has.
    LLVMTypeRef dyn_ret_ty();
    LLVMValueRef pack_dyn_ret(TypedValue tv);
    TypedValue unpack_dyn_ret(LLVMValueRef pair, bool hands_text);
    TypedValue own_dyn_text_answer(TypedValue rv, const Expr& e);
    void hof_report_fresh_if(LLVMValueRef is_fresh);
    bool returns_through_finally(const Stmt& fn);

    // Variable-to-UDT-type mapping: var_name → UDT type name
    std::unordered_map<std::string, std::string> var_udt_type;
    // Keys of var_udt_type that a global DIM AS a user type declares, and
    // the entries of those that a FUNC's own parameter or DIM of no user
    // type shadows; codegen_function puts them back after the body.
    std::unordered_set<std::string> global_udt_dims;
    std::vector<std::pair<std::string, std::string>> hidden_udt_types;
    void hide_udt_type(const std::string& name);

    // DISPOSE tracking: per function (current_fn), the list of locals whose
    // type registers a SUB DISPOSE. codegen_function emits cleanup calls
    // for each before any Ret. is_array=true means iterate the slot's array.
    struct DisposeLocal { std::string var_name; std::string type_name; bool is_array; };
    std::vector<DisposeLocal> dispose_locals;
    void track_dispose_local(const std::string& var, const std::string& type_name, bool is_array) {
        if (!user_functions.count(type_name + ".DISPOSE")) return;
        // One slot is disposed once, however many DIMs (one per branch) name it.
        for (auto& d : dispose_locals)
            if (d.var_name == var) return;
        dispose_locals.push_back({ var, type_name, is_array });
    }
    void emit_dispose_cleanup(); // called before LLVMBuildRet/main-end

    // A tracked UDT variable that a plain write gave an instance named
    // elsewhere (a variable, a parameter, a member or a cell) does not own
    // it: a per-slot flag, set by the compiler at each write, says so, and
    // the cleanup leaves such a slot alone. Function locals keep the flag
    // in an alloca (udt_borrow_flags), globals in a module global named
    // after the variable, so a SUB writing the global sets the flag main
    // reads at its end.
    std::unordered_map<std::string, LLVMValueRef> udt_borrow_flags;
    const std::vector<StmtPtr>* current_fn_body = nullptr;
    // The FUNC or SUB whose body is being compiled.
    const Stmt* current_fn_stmt = nullptr;
    const std::vector<StmtPtr>* program_body = nullptr;
    LLVMValueRef udt_borrow_flag(const std::string& var, bool global);
    LLVMValueRef udt_borrow_flag_if_any(const std::string& var, bool global);
    void udt_mark_borrowed(const std::string& var, bool borrowed);
    bool udt_rhs_named_elsewhere(const Expr& rhs) const;
    struct UdtWrite {
        std::string var_name, type_name;
        LLVMValueRef flag = nullptr;
        LLVMValueRef old_obj = nullptr;
        LLVMValueRef old_borrowed = nullptr;
        bool borrowed_rhs = false;
        bool may_dispose = false;
    };
    UdtWrite udt_write_begin(const Stmt& stmt);
    void udt_write_end(const UdtWrite& w);

    // UDT instances DIMmed in the current function (or the main program)
    // whose name is only ever used for its fields and methods: nothing else
    // can hold them, so a second DIM and the end of the frame free them.
    std::unordered_set<std::string> udt_free_locals;
    std::unordered_set<std::string> udt_types_leaking_this;
    void scan_udt_this(const std::vector<StmtPtr>& program);
    // owners[b], when given, is the FUNC, SUB or method bodies[b] belongs to.
    std::unordered_set<std::string> udt_free_candidates(
        const std::vector<const std::vector<StmtPtr>*>& bodies,
        const std::vector<const Stmt*>* owners = nullptr);
    void emit_udt_free(LLVMValueRef slot_ptr, const std::string& type_name);
    void emit_udt_free_locals();
    // The locals a FUNC of fresh_udt_answers names in a RETURN: the frame
    // owns what such a slot holds until a RETURN hands it to the caller.
    std::unordered_set<std::string> udt_answer_locals;
    // Whether a write or a DIM here lets go of the instance the answer
    // local held: not inside FINALLY, where it may be the waiting answer.
    bool owns_udt_answer_local(const std::string& var) const;
    // FUNCs AS a TYPE (in capitals, with that TYPE) whose every answer is an
    // instance made for the caller alone, so the receiver owns it.
    std::unordered_map<std::string, std::string> fresh_udt_answers;
    // The FUNCs and SUBs of the program by their name in capitals.
    std::unordered_map<std::string, const Stmt*> udt_fn_stmts;
    // The main program's udt_free_locals: globals a FUNC or SUB writes.
    std::unordered_set<std::string> main_udt_free_locals;
    std::unordered_set<std::string> udt_method_receivers;
    void scan_udt_method_receivers(const std::vector<StmtPtr>& program);
    // While a user call's arguments are generated: the argument calls whose
    // fresh answer the callee only reads, and the slot each answer goes to.
    std::unordered_map<const Expr*, LLVMValueRef>* udt_temp_args = nullptr;
    void scan_fresh_udt_answers(const std::vector<StmtPtr>& program);
    bool answers_fresh_udt(const Stmt& fn);
    // The TYPE of the instance a call of such a FUNC answers; empty otherwise.
    std::string fresh_udt_answer(const Expr& e) const;
    bool udt_param_kept(const std::string& fn, size_t i, const std::string& type_name);
    bool udt_field_is_number(const std::string& type_name, const std::string& field) const;
    LLVMValueRef udt_answer_ptr(const TypedValue& v);
    // An instance nobody else holds: SUB DISPOSE runs on it and it is freed
    // at the next drain outside every FUNC. A null pointer is left alone.
    void emit_udt_release(LLVMValueRef obj, const std::string& type_name);
    // A variable whose instance the current frame (or, for a global written
    // in a FUNC or SUB, the main program) owns and frees.
    bool owns_udt_slot(const std::string& var);
    LLVMValueRef fresh_udt_instance(const std::string& type_name);
    // The zero of its declared kind a FUNC answers without a value, in the
    // FUNC's return type: at its end, at a bare RETURN and at EXITFUNC. Not
    // for AS MAP, whose empty map is made by a RETURN {}.
    LLVMValueRef declared_zero_answer(const Stmt& fn, LLVMTypeRef ret_ty);
    // A bare RETURN or EXITFUNC of a FUNC declared with a kind answers that
    // zero; false, with nothing emitted, for any other FUNC and a SUB.
    bool emit_declared_zero_return(int line);
    // RETURN {} in a FUNC AS MAP.
    void return_empty_map(int line);
    // obj.field = text: the field keeps a copy, so a temporary goes back.
    void udt_set_text(LLVMValueRef obj, LLVMValueRef field, const TypedValue& val, const Expr& src);

    // Calls a function the runtime knows by name, with its arguments
    // packed the way the bridge takes them.
    TypedValue emit_named_call(LLVMValueRef name_ptr, const Expr& expr);
    TypedValue codegen_expr(const Expr& expr);
    // An expression whose value the caller has already generated: the next
    // codegen_expr of it answers that value once instead of running it again.
    const Expr* m_evaluated_expr = nullptr;
    TypedValue m_evaluated_tv{};
    TypedValue codegen_binary(const Expr& expr);
    TypedValue codegen_binary_body(const Expr& expr);
    // The arm of an operator over a VM value that holds an array, joined
    // with the scalar answer by codegen_binary.
    CellsArm m_binary_arm;
    TypedValue codegen_unary(const Expr& expr);
    TypedValue codegen_call(const Expr& expr);

    // Helpers
    LLVMValueRef to_i1(TypedValue tv);
    TypedValue promote_to_f64(TypedValue tv);
    bool is_udt_string_field(const std::string& var_name, const std::string& field_name);
    bool expr_involves_strings(const Expr& e);
    void emit_trace(int line, const std::string& source_file = "");
    // Emit a divisor-zero check: if rhs == 0, record "Division by zero"
    // and branch to the top-of-stack catch block (or abort if none).
    // Caller positions the builder in the normal-path block afterwards.
    void emit_div_zero_check(TypedValue rhs);
    // When the i1 overflowed is set: record "Integer overflow" and raise
    // like a division by zero. The raise block is weighted as never taken.
    void emit_int_overflow_raise(LLVMValueRef overflowed);
    // INTEGER + - * through llvm.s{add,sub,mul}.with.overflow, raising on
    // a result outside 64 bits; two constants that fit fold to a constant.
    LLVMValueRef emit_checked_int_arith(int op, LLVMValueRef lhs, LLVMValueRef rhs);
    // Reading into a runtime-tagged base that is absent: an optional step
    // yields absent, a plain one raises the interpreter's error. The getter
    // runs only when the base is there.
    TypedValue index_none_guard(const TypedValue& base, bool optional,
                                const std::function<TypedValue()>& getter);
    // Reading into a map pointer that is null, which is how a missing key
    // arrives when the chain asked for a pointer: same rule as above.
    TypedValue map_null_guard(LLVMValueRef ptr, bool optional,
                              const std::function<TypedValue()>& getter);
    // Any value as (i64 bits, i32 tag), the pair a runtime-tagged slot holds.
    void to_bits_tag(const TypedValue& tv, LLVMValueRef& bits, LLVMValueRef& tag);
    bool bit_operand_is_text(const char* op_name, int line, const TypedValue& tv, const Expr* e,
                            const std::function<void()>& on_err = {});
    bool member_chain(const std::string& dotted, std::vector<std::string>& parts);
    // Every dotted name a declaration in the program introduces.
    std::unordered_set<std::string> declared_dotted;
    void collect_declared_dotted(const std::vector<StmtPtr>& stmts);
    bool is_unknown_module_name(const std::string& dotted);
    TypedValue member_get(const TypedValue& obj, const std::string& name);
    // The condition for the bridge leg of a dotted name on a runtime-tagged
    // variable: true unless it holds an instance whose TYPE declares the
    // member. Null when the value cannot be one.
    LLVMValueRef not_instance_member(const TypedValue& obj, const std::string& name);
    TypedValue member_walk(const std::vector<std::string>& parts, size_t upto, int line);
    TypedValue member_call(const std::vector<std::string>& parts, const Expr& call);
    TypedValue member_call_on(const TypedValue& obj, const std::string& method,
                              const std::vector<ExprPtr>& call_args);
    TypedValue member_call_values(const TypedValue& obj, const std::string& method,
                                  const std::vector<TypedValue>& vals);
    void member_set(const std::vector<std::string>& parts, const TypedValue& val, int line);
    void member_set_value(const TypedValue& obj, const std::string& name, const TypedValue& val);
    bool member_expr(const Expr& x);
    // A runtime-tagged value rendered the way PRINT would show it.
    LLVMValueRef runtime_to_text(LLVMValueRef bits, LLVMValueRef rtag);
    RuntimeFunc* get_runtime_func(const std::string& name);
    LLVMValueRef text_into_date(LLVMValueRef text);
    LLVMValueRef runtime_into_date(TypedValue tv);
    // Coerce a TypedValue to the expected LLVM type (prevents type mismatches)
    // A pointer target takes NONE as the empty value of the kind given.
    LLVMValueRef coerce_to(TypedValue tv, LLVMTypeRef target, PtrParam kind = PtrParam::Text);
    LLVMValueRef codegen_array_size(const Expr& e);
    LLVMValueRef codegen_filled(const Expr& shape, double fill, const std::string& name);
    // The text STR$ gives a number, truth value or date, as a fresh owned
    // string; with cell also a run-time-typed cell read, whose text is
    // copied. Any other value is answered unchanged.
    TypedValue scalar_text(const TypedValue& av, bool cell = false);
    // An array argument as the runtime takes it: the array itself, or one
    // number laid into an array of one cell.
    LLVMValueRef array_or_single(const TypedValue& tv);
    TypedValue coerce_to_tag(TypedValue tv, int target_tag);
    // Convert any TypedValue to a real char* string ptr. For numeric tags
    // this calls __double_to_str (formatted text), not a bitcast - use this
    // when a runtime expects an actual string, not a punned ptr.
    LLVMValueRef to_string_ptr(TypedValue tv);
    // Type-pun between i64 and f64 (avoids LLVM bitcast restrictions on newer versions)
    LLVMValueRef pun_i64_to_f64(LLVMValueRef i64_val);
    LLVMValueRef pun_f64_to_i64(LLVMValueRef f64_val);
    // The container an f64- or i64-carried value names when it is indexed:
    // a number raises the interpreter's error; with `udt` the program types
    // the value as a TYPE, and an instance the runtime made is the pointer.
    LLVMValueRef index_base_ptr(const TypedValue& tv, bool udt = false);
    // A key read on an array cell read as a number that carries cell_vm: a
    // cell storing a VM value reads the key through the bridge, any other
    // cell takes the native path of index_base_ptr. Answers a tagged value,
    // or the kind the leaf hint names.
    TypedValue key_read_on_cell(const TypedValue& cell, LLVMValueRef key,
                                bool want_ptr, int leaf_hint, bool optional);
    // An int index on such a cell: the twin of key_read_on_cell.
    TypedValue idx_read_on_cell(const TypedValue& cell, LLVMValueRef idx, int leaf_hint);
    // A native array gathered at positions that are a VM array (a JSON
    // answer held AS ARRAY): the positions become a native array first.
    LLVMValueRef gather_at_vm_positions(LLVMValueRef arr_ptr, LLVMValueRef idx_handle);

    // Turn a runtime-tagged value into a string pointer, so a slot declared
    // AS STRING keeps its type instead of being retagged by the assignment.
    LLVMValueRef runtime_to_str(LLVMValueRef bits, LLVMValueRef rtag, const char* none_text = "NONE");
    // NONE where a pointer of the given kind is expected: the literal empty
    // text, never freed; for an array a zeroed array header in this call's
    // frame, which the call only reads and nobody frees; a null pointer for
    // any other kind.
    LLVMValueRef none_pointer_arg(PtrParam kind);
    LLVMValueRef runtime_slot_text(const TypedValue& v);
    LLVMValueRef slot_text_is_made(LLVMValueRef rtag);
    // A value of any kind as the bits and the tag of a runtime-tagged slot.
    std::pair<LLVMValueRef, LLVMValueRef> to_tagged_bits(const TypedValue& v);
    // The key a value names in a map: a number, a truth value or a date
    // names its text, a runtime-tagged value decides by its tag. made is an
    // i32: 0 the key is kept, 1 a native text to drop, 2 a bridge text.
    // Whether a tagged key is a text, native or held by a VM value.
    LLVMValueRef key_is_text(const TypedValue& k);
    LLVMValueRef map_key_text(const TypedValue& k, LLVMValueRef& made);
    void drop_map_key_text(LLVMValueRef key, LLVMValueRef made);
    // Releases an array cell read as a map key once the write is done.
    void drop_cell_key(const TypedValue& cell);
    TypedValue codegen_builtin_via_vm(const Expr& expr, const std::string& upper);
    TypedValue variant_vm_answer(LLVMValueRef bits, LLVMValueRef tag);
    bool variant_fresh_text(const TypedValue& rhs, const Expr* src);
    static bool variant_boxable(int t) {
        return t == JD_TAG_I64 || t == JD_TAG_F64 || t == JD_TAG_DATE || t == JD_TAG_BOOL ||
               t == JD_TAG_STR || t == JD_TAG_ARR || t == JD_TAG_NATIVE_MAP;
    }

    // Emit object file and link
    bool emit_object_file(const std::string& obj_path);
    bool link_executable(const std::string& obj_path,
                         const std::string& exe_path,
                         const std::string& res_path = "");

    // If <source_path>.props exists, generate a Win32 .res with VERSIONINFO
    // (and optionally an icon). Returns the .res path, or empty string if
    // no props file was found / generation failed.
    std::string generate_version_resource(const std::string& source_path,
                                          const std::string& obj_path);
    // "Subsystem = Windows" in the .props: link a GUI exe, no console window.
    bool gui_subsystem = false;
};

// RAII scope guards for the transient codegen-hint members. A guard saves
// the current value on construction, sets the new value, and restores the
// saved value on destruction. This makes it impossible for an inner codegen
// recursion to leak a hint back to an outer frame (the bug class that
// produced the m_want_leaf_tag and m_want_ptr_result segfaults).
struct ScopedLeafTag {
    LLVMCodegen* gen;
    int saved;
    ScopedLeafTag(LLVMCodegen* g, int new_val)
        : gen(g), saved(g->m_want_leaf_tag) { gen->m_want_leaf_tag = new_val; }
    ~ScopedLeafTag() { gen->m_want_leaf_tag = saved; }
    ScopedLeafTag(const ScopedLeafTag&) = delete;
    ScopedLeafTag& operator=(const ScopedLeafTag&) = delete;
};

// The key read whose NONE is refused, set for one scope, restored when it ends.
struct ScopedNoneRefused {
    LLVMCodegen* gen;
    const Expr* saved_expr;
    const char* saved_word;
    ScopedNoneRefused(LLVMCodegen* g, const Expr* e, const char* w)
        : gen(g), saved_expr(g->m_none_refused_expr), saved_word(g->m_none_refused_word) {
        gen->m_none_refused_expr = e;
        gen->m_none_refused_word = w;
    }
    ~ScopedNoneRefused() { gen->m_none_refused_expr = saved_expr; gen->m_none_refused_word = saved_word; }
    ScopedNoneRefused(const ScopedNoneRefused&) = delete;
    ScopedNoneRefused& operator=(const ScopedNoneRefused&) = delete;
};

// A bool hint member set for one scope, restored when it ends.
struct ScopedFlag {
    bool& flag;
    bool saved;
    ScopedFlag(bool& f, bool new_val) : flag(f), saved(f) { flag = new_val; }
    ~ScopedFlag() { flag = saved; }
    ScopedFlag(const ScopedFlag&) = delete;
    ScopedFlag& operator=(const ScopedFlag&) = delete;
};

// The other arm of a branch opened mid-statement: when the scope ends, the
// block it finished in falls through to `after`, where code goes on.
struct ScopedJoin {
    LLVMCodegen* gen;
    LLVMBasicBlockRef after;
    ScopedJoin(LLVMCodegen* g, LLVMBasicBlockRef a) : gen(g), after(a) {}
    ~ScopedJoin() {
        LLVMBasicBlockRef cur = LLVMGetInsertBlock(gen->builder);
        if (cur && !LLVMGetBasicBlockTerminator(cur)) LLVMBuildBr(gen->builder, after);
        LLVMPositionBuilderAtEnd(gen->builder, after);
    }
    ScopedJoin(const ScopedJoin&) = delete;
    ScopedJoin& operator=(const ScopedJoin&) = delete;
};

// Sets whether the expressions codegen'd in this scope hand their value to a
// holder that does not count (see LLVMCodegen::rc_escape).
struct ScopedRcEscape {
    LLVMCodegen* gen;
    int saved;
    ScopedRcEscape(LLVMCodegen* g, bool escapes)
        : gen(g), saved(g->rc_escape) { gen->rc_escape = escapes ? 1 : 0; }
    ~ScopedRcEscape() { gen->rc_escape = saved; }
    ScopedRcEscape(const ScopedRcEscape&) = delete;
    ScopedRcEscape& operator=(const ScopedRcEscape&) = delete;
};

// Names the + expression whose join may answer an array (m_array_join).
struct ScopedArrayJoin {
    LLVMCodegen* gen;
    const Expr* saved;
    ScopedArrayJoin(LLVMCodegen* g, const Expr* e)
        : gen(g), saved(g->m_array_join) { gen->m_array_join = e; }
    ~ScopedArrayJoin() { gen->m_array_join = saved; }
    ScopedArrayJoin(const ScopedArrayJoin&) = delete;
    ScopedArrayJoin& operator=(const ScopedArrayJoin&) = delete;
};

struct ScopedPtrResult {
    LLVMCodegen* gen;
    bool saved;
    ScopedPtrResult(LLVMCodegen* g, bool new_val)
        : gen(g), saved(g->m_want_ptr_result) { gen->m_want_ptr_result = new_val; }
    ~ScopedPtrResult() { gen->m_want_ptr_result = saved; }
    ScopedPtrResult(const ScopedPtrResult&) = delete;
    ScopedPtrResult& operator=(const ScopedPtrResult&) = delete;
};

#endif // LLVM_CODEGEN
