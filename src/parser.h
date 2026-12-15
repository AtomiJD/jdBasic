#pragma once
#include <vector>
#include <string>
#include <stdexcept>
#include <functional>
#include <unordered_set>
#include <unordered_map>
#include "token.h"
#include "ast.h"
#include "jdb_aliases.h"

class Lexer;

class Parser {
public:
    explicit Parser(std::vector<Token> tokens);
    // Reads tokens from the lexer as it goes, keeping only the current
    // line and a few tokens behind it.
    explicit Parser(Lexer& lexer);
    std::vector<StmtPtr> parse();

    // Module support: callback to read a file
    // Returns {source_code, resolved_file_path}
    using FileReader = std::function<std::pair<std::string, std::string>(const std::string& module_name)>;
    FileReader file_reader;

    // Source file path for the current parse context (set by caller for main file)
    std::string current_source_file;

    // Tracks already-imported modules to prevent circular imports
    std::unordered_set<std::string> imported_modules;

    // Statements this parser received from IMPORTs (at any depth). They are
    // already renamed into their own module's namespace, so the importing
    // module must not rename them again.
    std::unordered_set<const Stmt*> imported_stmts;
    // Old names (jdb_aliases.h) the imported modules used; the main file's
    // own uses are on its lexer.
    std::vector<AliasUse> module_alias_uses;

    // Types the caller already knows about - the VM's registry when a REPL line
    // or an EXECUTE chunk is parsed. Compared upper-cased, like every other
    // identifier.
    std::unordered_set<std::string> predeclared_types;

    // A module FUNC or SUB that assigns a name it never declared gets a local
    // of that name. Under -c (the caller sets this) that is refused, as it is
    // in a module carrying OPTION "EXPLICIT" / "STRICT" of its own.
    bool strict_module_writes = false;
    // Set on the parser of an IMPORTed module; the parser of the program
    // checks the load order of the whole import tree.
    bool is_module = false;
    // A restored workspace replays every input of a session, a FUNC
    // redefined later among them: there the later definition wins instead
    // of a second one being refused (the caller sets this).
    bool later_definition_wins = false;

private:
    // The token window, a ring: token number `base` sits at ring[head],
    // `count` tokens follow it. With a lexer attached the ring fills on
    // demand, drops what lies more than a few tokens behind `pos` - never
    // below `hold`, which a statement sets at a position it may come back
    // to - and doubles only when one line needs more than it holds.
    // Without a lexer it holds the whole stream.
    std::vector<Token> ring;
    size_t head = 0;
    size_t count = 0;
    size_t pos = 0;
    size_t base = 0;
    size_t hold = (size_t)-1;
    Lexer* lexer = nullptr;
    // While set, every token taken by advance() is appended to it.
    std::string* recording = nullptr;

    const Token& at(size_t i);
    void mark(size_t at_pos) { if (at_pos < hold) hold = at_pos; }
    void trim();

    // True while parsing a one-liner IF body (IF c THEN stmt [:stmt] [ELSE ...]).
    // There a bare identifier before ':' or ELSE is a no-args SUB/FUNC call, not
    // a label - labels are meaningless inside an inline IF.
    bool in_inline_if_ = false;

    // Queue of synthesised statements that should be returned by the next
    // parse_statement() calls before any new tokens are consumed. Used to
    // expand `DIM a, b, c` into multiple separate DIM statements.
    std::vector<StmtPtr> pending_stmts;

    // A statement the parser still owes the block it is filling. `DIM a, b, c`
    // reads as one statement and compiles to three, and all three belong where
    // the DIM was written: a body loop that stops on its end token while two
    // are still queued hoists them out of the block, so they run when the
    // block does not.
    bool owes_statement() const { return !pending_stmts.empty(); }

    // Every type name that parsed as an unknown identifier in type position,
    // with the line it appeared on. Checked against the TYPE declarations once
    // the whole program (imports included) has been parsed, so a type may be
    // declared after its use and may live in an imported module.
    std::vector<std::pair<std::string, int>> udt_type_refs;
    void record_type_ref(const std::string& name, int line);
    void validate_type_refs(const std::vector<StmtPtr>& stmts);
    void validate_unique_procs(const std::vector<StmtPtr>& stmts);
    static void validate_module_load_order(const std::vector<StmtPtr>& stmts);

    // Helpers
    const Token& current();
    const Token& peek_at(size_t offset);
    Token advance();
    bool check(TokenType type);
    bool match(TokenType type);
    // opened_line names where a block began. A closing token that is missing
    // at end of input is always reported on the last line, which says nothing;
    // the line the block opened on is what the reader needs.
    Token expect(TokenType type, const std::string& msg, int opened_line = 0);
    // An identifier the program declares (a variable, parameter, constant,
    // loop variable, FUNC or SUB). NONE, NULL, NOTHING and the built-in
    // constants are refused the way a keyword is.
    Token expect_decl_name(const std::string& msg);
    void skip_newlines();
    void expect_newline();
    // TRUE when a statement's argument list was written as a call, as in
    // DRAWCOLOR(1, 2, 3). A single bracketed argument is a grouped
    // expression and stays legal.
    bool args_written_as_call();
    // TRUE when the statement at the current NAME token reads
    // NAME(args) followed by [..], {..} or .field steps and then `=`.
    // Looks at tokens only and consumes none.
    bool call_chain_assign_ahead();
    // TRUE when the tokens from the current `[` or `{` on read as [..],
    // {..} and .field steps followed by `=`: the rest of an assignment
    // target, not the first argument of a call without parentheses.
    // Looks at tokens only and consumes none.
    bool index_chain_assign_ahead();
    // container[index] = val where the container is an expression: the
    // container is held in a temp and written through it, the statements
    // of `t = container` + `t[index] = val`. A map or an array is a
    // reference, so the write lands in the value the expression produced.
    StmtPtr make_expr_index_assign(ExprPtr container, ExprPtr index, ExprPtr val, int line);
    int expr_target_seq = 0;
    bool is_type_token(TokenType t) const;
    VarType parse_type();
    // The user type the last parse_type() saw, empty for a builtin type.
    std::string last_udt_name;
    // The type parse_type read last was VARIANT (which it answers as NONE).
    bool last_type_variant = false;

    // Statements
    StmtPtr parse_statement();
    StmtPtr parse_let();
    StmtPtr parse_dim();
    StmtPtr parse_const();
    StmtPtr parse_dim_clause(int ln);
    StmtPtr parse_print();
    StmtPtr parse_input();
    StmtPtr parse_goto();
    StmtPtr parse_if();
    StmtPtr parse_sub();
    StmtPtr parse_function();
    StmtPtr parse_do_loop();
    StmtPtr parse_while_wend();
    StmtPtr parse_for();
    StmtPtr parse_return();
    StmtPtr parse_ident_stmt();  // assignment, call, label

    // Expressions (precedence climbing)
    ExprPtr parse_expr();
    ExprPtr parse_interp_string(const std::string& raw, int line);
    ExprPtr parse_coalesce();
    ExprPtr parse_or();
    ExprPtr parse_and();
    ExprPtr parse_not();
    ExprPtr parse_bor();
    ExprPtr parse_xor();
    ExprPtr parse_band();
    ExprPtr parse_comparison();
    ExprPtr parse_shift();
    ExprPtr parse_addition();
    ExprPtr parse_multiplication();
    ExprPtr parse_power();
    ExprPtr parse_unary();
    ExprPtr parse_primary();
    ExprPtr parse_postfix(ExprPtr expr);

    std::vector<Param> parse_params();

    // Module support
    std::vector<StmtPtr> parse_import();
    std::vector<StmtPtr> import_module(const std::string& module_name, int ln);

    // AST rewriting for modules
    static void module_rename_expr(Expr& expr,
        const std::unordered_map<std::string, std::string>& func_map,
        const std::unordered_map<std::string, std::string>& var_map);
    static void module_set_source_file(Stmt& stmt,
        const std::shared_ptr<const std::string>& path);
    // current_source_file as one shared string, made when it changes.
    std::shared_ptr<const std::string> file_ref_;
    const std::shared_ptr<const std::string>& file_ref() {
        if (!file_ref_ || *file_ref_ != current_source_file)
            file_ref_ = std::make_shared<const std::string>(current_source_file);
        return file_ref_;
    }
    static void module_rename_stmt(Stmt& stmt,
        const std::unordered_map<std::string, std::string>& func_map,
        const std::unordered_map<std::string, std::string>& var_map);
};
