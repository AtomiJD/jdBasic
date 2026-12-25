#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <cstdlib>
#include "ast.h"
#include "bytecode.h"

struct CompilerScope {
    Chunk chunk;
    std::unordered_map<std::string, uint16_t> locals;
    // Names registered as FUNC/SUB parameters. Used to reject DIM that would
    // silently alias a parameter (BASIC is case-insensitive, so `DIM v` inside
    // FUNC F(V) overwrites the param - caught the user twice in 4d benches).
    std::unordered_set<std::string> params;
    // Parameters that may hold a function reference: AS VARIANT or no type.
    std::unordered_set<std::string> ref_params;
    // STATIC DIM <name> registers the name here with its persistent slot
    // index (separate namespace from `locals`). Subsequent reads/writes of
    // the name inside this function emit LOAD_STATIC / STORE_STATIC.
    std::unordered_map<std::string, uint16_t> statics;
    bool is_function = false;
    VarType return_type = VarType::NONE;
    // A FUNC whose name ends in $ or that is declared AS STRING.
    bool returns_text = false;
    // The FUNC being compiled; null in a SUB, a LAMBDA and the main code.
    const Stmt* func = nullptr;
};

class Compiler {
public:
    Compiler();

    // Refuse undeclared names in files that say OPTION "EXPLICIT".
    bool enforce_explicit = true;

    // Compile a program: returns the main chunk and function prototypes
    // main_source_file is set on the main chunk for debugger source mapping
    void compile(const std::vector<StmtPtr>& program, const std::string& main_source_file = "");

    Chunk& main_chunk() { return scopes[0].chunk; }
    std::vector<FuncProto>& functions() { return funcs; }

    // Type names this compilation registered. The REPL merges them into the
    // VM so a TYPE declared by one chunk is still known to the next.
    const std::unordered_set<std::string>& types() const { return user_types; }

    // Seed from a previous compilation, so `DIM x AS T` resolves against a
    // TYPE that an earlier chunk declared.
    void seed_types(const std::unordered_set<std::string>& t) {
        user_types.insert(t.begin(), t.end());
    }

    // Seed with the globals a VM already holds, so a FUNC in a chunk that
    // runs on it (EXECUTE, EVAL, a REPL line) reads and writes those globals
    // the way a FUNC in a single file reads the file's own. Names starting
    // with "__" are the compiler's own temporaries (a FOR EACH's iterator
    // and state, a pipe's value): a FUNC keeps its own.
    void seed_globals(const std::unordered_map<std::string, uint16_t>& names) {
        for (const auto& kv : names)
            if (kv.first.compare(0, 2, "__") != 0) known_globals.insert(kv.first);
    }

    // The globals declared with DIM at the top level: this compilation's,
    // and those of earlier chunks on the same VM.
    const std::unordered_set<std::string>& declared_globals() const { return dim_globals; }
    void seed_declared_globals(const std::unordered_set<std::string>& names) {
        dim_globals.insert(names.begin(), names.end());
    }

private:
    std::vector<CompilerScope> scopes;
    std::vector<FuncProto> funcs;

    // Label tracking for GOTO
    std::unordered_map<std::string, size_t> label_positions;
    std::vector<std::pair<std::string, size_t>> unresolved_gotos; // label, patch_addr

    // Global variable names (for name-based lookup)
    std::unordered_map<std::string, uint16_t> globals;

    // Known user-defined type names (for DIM AS TypeName)
    std::unordered_set<std::string> user_types;
    // Every SUB and FUNC of the program being compiled, with the file it
    // stands in, and the file of the SUB or FUNC being compiled.
    std::unordered_map<std::string, std::string> program_funcs;
    std::string fn_source;
    bool calls_through_param(const std::string& name);

    // Type method registries (qualified "TypeName.INIT" / "TypeName.DISPOSE").
    // Used to decide whether DIM emits an INIT call and whether the runtime
    // dispose hook should fire for a given object.
    std::unordered_set<std::string> type_inits;
    // Subset of type_inits where INIT takes no user parameters - i.e. SUB INIT().
    // DIM auto-calls INIT only when this entry is present (or when the user
    // passes constructor args explicitly), preserving back-compat for code
    // that DIMs and then calls obj.INIT(args) manually.
    std::unordered_set<std::string> type_init_zero_arg;
    std::unordered_set<std::string> type_disposes;

    // Known global variable names (collected before function compilation)
    std::unordered_set<std::string> known_globals;
    // The subset declared with DIM at the top level.
    std::unordered_set<std::string> dim_globals;
    // Makes every FOR / FOR EACH counter in a FUNC or SUB body a local of
    // the function from its first statement on, unless the body declares it
    // STATIC or the name is dotted (a module variable named in full).
    void register_loop_locals(const std::vector<StmtPtr>& body);
    // Names declared AS STRING without the sigil, so INPUT keeps text in them.
    std::unordered_set<std::string> string_typed_vars;
    // Names last declared AS STRING (not AS DATE): a date stored in them becomes text.
    std::unordered_set<std::string> text_typed_vars;
    // Globals declared AS STRING, known before FUNC bodies compile.
    std::unordered_set<std::string> text_typed_globals;
    // Names ending in $ that were declared with a type that is not text
    // (AS VARIANT, AS MAP, a number, a date): in this scope, and the globals.
    std::unordered_set<std::string> other_typed_vars;
    // Parameters of the FUNC or SUB being compiled that are text.
    std::unordered_set<std::string> text_param_vars;
    void emit_text_params(const std::vector<Param>& params, int line);
    std::unordered_set<std::string> other_typed_globals;
    // A text variable: a name ending in $ or declared AS STRING.
    bool is_text_name(const std::string& name) const;
    // NONE stored into a text variable becomes the empty text.
    void emit_none_to_text(const std::string& name, int line);
    // A date stored into a text variable (a $ name or one in text_typed_vars) becomes text.
    void emit_date_to_text(const std::string& name, int line);
    // Names last declared AS MAP, and the globals among them.
    std::unordered_set<std::string> map_typed_vars;
    std::unordered_set<std::string> map_typed_globals;
    // Names last declared as a number kind or BOOLEAN, and the globals among
    // them, each with the value type of its kind.
    std::unordered_map<std::string, uint8_t> number_typed_vars;
    std::unordered_map<std::string, uint8_t> number_typed_globals;
    // A CAST that refuses NONE for a slot of the number kind kind_byte (0: no number slot).
    void emit_number_guard(uint8_t kind_byte, int line);
    // A store into a variable declared AS STRING refuses a channel marker,
    // one into AS MAP or a number kind refuses NONE.
    void emit_kind_guard(const std::string& name, int line);
    // Names last declared AS INTEGER (parameters included), and the globals among them.
    std::unordered_set<std::string> int_typed_vars;
    std::unordered_set<std::string> int_typed_globals;
    bool is_int_name(const std::string& name) const;
    // A floating-point number stored into a variable declared AS INTEGER drops its fraction.
    void emit_int_store(const std::string& name, int line);
    // At the start of a FUNC or SUB: a parameter AS INTEGER drops the fraction it was handed.
    void emit_int_params(const std::vector<Param>& params, int line);

    // JDB_TYPE_TRACE=<file>: every store, parameter and RETURN also hands
    // its value to __TYPETRACE, which writes the kind it holds
    // (tools/jdb_type_dims.jdb reads the file).
    bool type_trace = std::getenv("JDB_TYPE_TRACE") != nullptr;
    std::string trace_file;
    std::string trace_scope;
    std::string trace_main_file;
    void emit_type_trace(const std::string& kind, const std::string& scope,
                         const std::string& name, int line);

    // Loop context for EXITFOR/CONTINUFOR etc.
    struct LoopCtx {
        size_t continue_addr = 0;         // where CONTINUE jumps (for DO loops)
        std::vector<size_t> break_patches; // addresses to patch for EXIT
        std::vector<size_t> continue_patches; // addresses to patch for CONTINUE
        bool is_for;                      // FOR vs DO
        size_t nest_depth = 0;            // entries of `nest` open when the loop began
    };
    std::vector<LoopCtx> loop_stack;
    // The loop an EXIT or CONTINUE statement acts on: the innermost loop of
    // the kind it names, or the innermost loop when none of that kind is open.
    LoopCtx& loop_target(const Stmt& stmt);
    struct SwitchCtx {
        std::vector<size_t> exit_patches; // EXITSWITCH jumps to the ENDSWITCH
        size_t nest_depth = 0;            // entries of `nest` open inside the SWITCH
    };
    std::vector<SwitchCtx> switch_stack;

    // Where a jump out of blocks goes: the loop or SWITCH it leaves (an index
    // into loop_stack or switch_stack) or out of the function.
    struct ExitTarget {
        enum Kind { BREAK, CONTINUE, LEAVE_SWITCH, RETURN_VALUE, RETURN_NONE } kind = BREAK;
        size_t index = 0;
        std::string value_slot;           // RETURN_VALUE: the hidden variable its answer waits in
    };
    // The blocks open in the function being compiled, outermost first. An
    // exit leaves them innermost first: a SWITCH pops its value, a TRY body
    // drops its handler, a FINALLY of a TRY without CATCH passes its held
    // error on, and a TRY body or CATCH with a FINALLY stops the exit there:
    // the exit pushes its number and jumps to FINALLY, and after FINALLY that
    // number picks the code that goes on with the exit.
    struct NestEntry {
        enum Kind { SWITCH_VALUE, TRY_BODY, TRY_CATCH, TRY_FINALLY } kind = SWITCH_VALUE;
        bool has_finally = false;
        bool passes_on = false;           // TRY ... FINALLY without CATCH
        bool has_selector = false;        // the exit number waits on the stack during FINALLY
        std::vector<ExitTarget> pending;  // exit k + 1 is pending[k]
        std::vector<size_t> finally_jumps;
    };
    std::vector<NestEntry> nest;
    size_t exit_depth(const ExitTarget& ex) const;
    // Whether leaving the entries above `to` runs or passes on through a FINALLY.
    bool exit_meets_finally(size_t to) const;
    // Leaves the open blocks down to the target and jumps there or returns.
    // A RETURN_VALUE that waits at a TRY moves its answer into a hidden
    // variable of that TRY level, so a RETURN inside its FINALLY cannot
    // overwrite it.
    void emit_exit(const ExitTarget& ex, int line);
    void emit_hidden_store(const std::string& name, int line);
    void emit_hidden_load(const std::string& name, int line);

    CompilerScope& current_scope();
    Chunk& current_chunk();
    uint16_t resolve_var(const std::string& name);
    uint16_t resolve_local(const std::string& name);  // force local (for LET/DIM in functions)
    uint16_t resolve_global(const std::string& name);
    bool should_use_global(const std::string& name) const;

    // Statements
    void compile_stmt(const Stmt& stmt);
    void compile_let(const Stmt& stmt);
    void compile_dim(const Stmt& stmt);
    void compile_assign(const Stmt& stmt);
    void compile_index_assign(const Stmt& stmt);
    // The owner of an assignment target: a member AS a user type that is
    // empty on the way gets its instance.
    void compile_write_owner(const Expr& owner);
    void compile_print(const Stmt& stmt);
    void compile_input(const Stmt& stmt);
    void compile_goto(const Stmt& stmt);
    void compile_label(const Stmt& stmt);
    void compile_if(const Stmt& stmt);
    void compile_do_loop(const Stmt& stmt);
    void compile_for(const Stmt& stmt);
    void compile_return(const Stmt& stmt);
    void compile_sub(const Stmt& stmt);
    void compile_function(const Stmt& stmt);
    // Pushes what a FUNC answers when it ends without a value: at its end,
    // at a bare RETURN and at EXITFUNC.
    void emit_declared_zero(const Stmt& fn, int line);
    // A bare RETURN or EXITFUNC: a FUNC answers that zero, a SUB returns.
    void emit_bare_return(int line);
    void compile_expr_stmt(const Stmt& stmt);
    void compile_destructure(const Stmt& stmt);

    // Expressions
    void compile_expr(const Expr& expr);
    void compile_binary(const Expr& expr);
    void compile_unary(const Expr& expr);
    void compile_call(const Expr& expr);

    // Global variable collection (pre-scan)
    void collect_globals(const std::vector<StmtPtr>& program);
    void collect_globals_stmt(const Stmt& stmt);
    void collect_globals_expr(const Expr& expr);

    // Helpers
    void emit_constant(Value val, int line);
    size_t emit_jump(OpCode op, int line);
    void patch_jump(size_t addr);
    void resolve_labels();

    // Variable load/store dispatch - checks `statics` first so STATIC slots
    // route through LOAD_STATIC/STORE_STATIC. Falls through to the existing
    // global-vs-local logic otherwise. Mirrors the pre-existing inline
    // pattern at the caller, just centralises the static check.
    bool is_static_name(const std::string& name) const;
    void emit_var_load(const std::string& name, int line);
    void emit_var_store(const std::string& name, int line, bool prefer_local);
};
