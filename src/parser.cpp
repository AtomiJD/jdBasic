#include "parser.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include "lexer.h"
#include "jdb_stack.h"
#include "builtin_sigs.h"

// Nesting is bounded by the stack that is left, not by a fixed count, so
// a deep but legal program parses wherever the stack allows it.
static void check_parse_depth(int line) {
    if (jdb_stack::low())
        throw std::runtime_error("Parse error at line " + std::to_string(line) +
                                 ": the program nests too deeply");
}

Parser::Parser(std::vector<Token> t) : ring(std::move(t)), count(ring.size()) {}
Parser::Parser(Lexer& lx) : ring(128), lexer(&lx) {}

// Token number i, fetched from the lexer if the window does not reach it
// yet. Without a lexer the stream ends on its last token, the EOF.
const Token& Parser::at(size_t i) {
    if (lexer) {
        while (base + count <= i) {
            if (count == ring.size()) {
                // One line wants more than the ring holds: twice the
                // room, the tokens laid out from the front again.
                std::vector<Token> wider(ring.size() * 2);
                for (size_t k = 0; k < count; k++)
                    wider[k] = std::move(ring[(head + k) % ring.size()]);
                ring.swap(wider);
                head = 0;
            }
            ring[(head + count) % ring.size()] = lexer->next();
            count++;
        }
    } else if (i >= base + count) {
        i = base + count - 1;
    }
    return ring[(head + (i - base)) % ring.size()];
}

// Drops tokens the parser can no longer come back to: everything more
// than eight behind pos and below the statement's hold.
void Parser::trim() {
    if (!lexer) return;
    size_t keep = pos > 8 ? pos - 8 : 0;
    if (hold < keep) keep = hold;
    while (base < keep) {
        head = (head + 1) % ring.size();
        base++;
        count--;
    }
}

const Token& Parser::current() { return at(pos); }
const Token& Parser::peek_at(size_t offset) { return at(pos + offset); }

Token Parser::advance() {
    Token t = at(pos);
    if (t.type != TokenType::EOF_TOKEN) pos++;
    if (recording) {
        if (!recording->empty()) *recording += " ";
        *recording += t.value;
    }
    trim();
    return t;
}

bool Parser::check(TokenType type) { return current().type == type; }

bool Parser::match(TokenType type) {
    if (check(type)) { advance(); return true; }
    return false;
}

Token Parser::expect(TokenType type, const std::string& msg, int opened_line) {
    if (check(type)) return advance();
    // At end of input the missing token is always "on the last line", which
    // tells the reader nothing. Where the block opened does.
    if (opened_line > 0 && check(TokenType::EOF_TOKEN))
        throw std::runtime_error("Parse error at line " + std::to_string(opened_line) +
            ": the block opened here is never closed - expected " + msg);
    throw std::runtime_error("Parse error at line " + std::to_string(current().line) +
        ": expected " + msg + ", got '" + current().value + "'");
}

Token Parser::expect_decl_name(const std::string& msg) {
    if (check(TokenType::IDENTIFIER) && builtin_is_reserved_constant(current().value))
        throw std::runtime_error("Parse error at line " + std::to_string(current().line) +
            ": expected " + msg + ", got '" + current().value +
            "', a built-in constant - choose another name");
    return expect(TokenType::IDENTIFIER, msg);
}

void Parser::skip_newlines() {
    while (check(TokenType::NEWLINE)) advance();
}

bool Parser::args_written_as_call() {
    if (!check(TokenType::LPAREN)) return false;
    int depth = 0;
    bool comma = false;
    for (size_t k = 0;; k++) {
        TokenType t = peek_at(k).type;
        if (t == TokenType::EOF_TOKEN || t == TokenType::NEWLINE) return false;
        if (t == TokenType::LPAREN || t == TokenType::LBRACKET || t == TokenType::LBRACE) {
            depth++;
        } else if (t == TokenType::RPAREN || t == TokenType::RBRACKET || t == TokenType::RBRACE) {
            if (--depth == 0) {
                TokenType after = peek_at(k + 1).type;
                return comma && (after == TokenType::NEWLINE || after == TokenType::EOF_TOKEN ||
                                 after == TokenType::COLON);
            }
        } else if (t == TokenType::COMMA && depth == 1) {
            comma = true;
        }
    }
}

bool Parser::call_chain_assign_ahead() {
    // k indexes from the current NAME token; returns k past the group that
    // opens at k, or 0 when the line ends inside it.
    auto skip_group = [&](size_t k) -> size_t {
        int depth = 0;
        for (;; k++) {
            TokenType t = peek_at(k).type;
            if (t == TokenType::EOF_TOKEN || t == TokenType::NEWLINE) return 0;
            if (t == TokenType::LPAREN || t == TokenType::LBRACKET || t == TokenType::LBRACE) {
                depth++;
            } else if (t == TokenType::RPAREN || t == TokenType::RBRACKET || t == TokenType::RBRACE) {
                if (--depth == 0) return k + 1;
            }
        }
    };
    size_t k = skip_group(1);
    if (k == 0) return false;
    bool stepped = false;
    while (true) {
        TokenType t = peek_at(k).type;
        if (t == TokenType::PLACEHOLDER) {
            TokenType n = peek_at(k + 1).type;
            if (n != TokenType::LBRACKET && n != TokenType::LBRACE && n != TokenType::DOT) break;
            t = n;
            k++;
        }
        if (t == TokenType::LBRACKET || t == TokenType::LBRACE) {
            k = skip_group(k);
            if (k == 0) return false;
        } else if (t == TokenType::DOT) {
            TokenType f = peek_at(k + 1).type;
            if (f == TokenType::EOF_TOKEN || f == TokenType::NEWLINE) return false;
            k += 2;
            if (peek_at(k).type == TokenType::LPAREN) {
                k = skip_group(k);
                if (k == 0) return false;
            }
        } else {
            break;
        }
        stepped = true;
    }
    return stepped && peek_at(k).type == TokenType::ASSIGN;
}

bool Parser::index_chain_assign_ahead() {
    size_t k = 0;
    for (;;) {
        TokenType t = peek_at(k).type;
        if (t == TokenType::LBRACKET || t == TokenType::LBRACE) {
            int depth = 0;
            for (;; k++) {
                TokenType g = peek_at(k).type;
                if (g == TokenType::EOF_TOKEN || g == TokenType::NEWLINE) return false;
                if (g == TokenType::LPAREN || g == TokenType::LBRACKET || g == TokenType::LBRACE) {
                    depth++;
                } else if (g == TokenType::RPAREN || g == TokenType::RBRACKET || g == TokenType::RBRACE) {
                    if (--depth == 0) { k++; break; }
                }
            }
        } else if (t == TokenType::DOT && k > 0) {
            TokenType f = peek_at(k + 1).type;
            if (f == TokenType::EOF_TOKEN || f == TokenType::NEWLINE) return false;
            k += 2;
        } else {
            break;
        }
    }
    return k > 0 && peek_at(k).type == TokenType::ASSIGN;
}

StmtPtr Parser::make_expr_index_assign(ExprPtr container, ExprPtr index, ExprPtr val, int line) {
    // DESTRUCTURE with a body runs its statements in order on both backends,
    // and the native pre-pass leaves `__destr_*` temps to the LET itself.
    std::string tmp = "__destr_target_" + std::to_string(expr_target_seq++);
    auto s = std::make_unique<Stmt>();
    s->kind = StmtKind::DESTRUCTURE;
    s->line = line;
    s->body.push_back(make_let(tmp, VarType::NONE, std::move(container), line));
    std::vector<ExprPtr> chain;
    chain.push_back(std::move(index));
    s->body.push_back(make_index_assign(tmp, std::move(chain), std::move(val), line));
    return s;
}

void Parser::expect_newline() {
    if (!check(TokenType::NEWLINE) && !check(TokenType::EOF_TOKEN) &&
        !check(TokenType::COLON) && !check(TokenType::ELSE)) {
        throw std::runtime_error("Parse error at line " + std::to_string(current().line) +
            ": expected end of statement, got '" + current().value + "'");
    }
    if (check(TokenType::NEWLINE) || check(TokenType::COLON)) advance();
    // Note: ELSE is NOT consumed here - the IF parser handles it
}

bool Parser::is_type_token(TokenType t) const {
    return t >= TokenType::TY_BOOLEAN && t <= TokenType::TY_ANY;
}

VarType Parser::parse_type() {
    last_udt_name.clear();
    last_type_variant = false;
    // MAP as alias for OBJECT
    if (current().type == TokenType::IDENTIFIER && current().value == "MAP") {
        advance();
        return VarType::OBJECT;
    }
    // DATE - runtime stores dates as strings (CVDATE returns char*).
    // Without this branch `FUNC X() AS DATE` would fall into the UDT
    // catch-all below and silently get treated as OBJECT/VM_HANDLE.
    if (current().type == TokenType::IDENTIFIER && current().value == "DATE") {
        advance();
        return VarType::STRING;
    }
    // VARIANT holds any value: what a declaration without AS declares. A
    // type name only here, so a variable may still be called variant.
    if (current().type == TokenType::IDENTIFIER && current().value == "VARIANT") {
        advance();
        last_type_variant = true;
        return VarType::NONE;
    }
    // User-defined type names (any unrecognized IDENTIFIER in type context).
    // Recorded rather than trusted: validate_type_refs() rejects the ones that
    // never get a TYPE declaration, so a typo cannot silently become an empty
    // OBJECT.
    if (current().type == TokenType::IDENTIFIER && !is_type_token(current().type)) {
        record_type_ref(current().value, current().line);
        last_udt_name = advance().value;
        return VarType::OBJECT; // UDTs are objects
    }
    if (!is_type_token(current().type)) {
        throw std::runtime_error("Parse error at line " + std::to_string(current().line) +
            ": expected type name, got '" + current().value + "'");
    }
    VarType vt = token_to_vartype(advance().type);
    // Handle ARRAY OF <type>
    if (vt == VarType::ARRAY && check(TokenType::OF)) {
        advance(); // skip OF
        // The element type will be stored separately
    }
    return vt;
}

// ── Parse program ────────────────────────────────────────────

void Parser::record_type_ref(const std::string& name, int line) {
    if (!name.empty()) udt_type_refs.emplace_back(name, line);
}

namespace {
std::string upper_copy(const std::string& s) {
    std::string u = s;
    std::transform(u.begin(), u.end(), u.begin(), ::toupper);
    return u;
}

// A TYPE inside an imported module reaches this list under its rewritten name:
// `MODULE.Type` when exported, `__MODULE__Type` when not. Record the bare name
// as well, since that is what a reference inside the module itself still says.
void collect_type_decls(const std::vector<StmtPtr>& stmts,
                        std::unordered_set<std::string>& out) {
    for (const auto& s : stmts) {
        if (!s) continue;
        if (s->kind == StmtKind::TYPE_DECL && !s->func_name.empty()) {
            std::string n = upper_copy(s->func_name);
            out.insert(n);
            size_t dot = n.rfind('.');
            if (dot != std::string::npos) out.insert(n.substr(dot + 1));
            size_t us = n.rfind("__");
            if (us != std::string::npos && us + 2 < n.size())
                out.insert(n.substr(us + 2));
        }
        collect_type_decls(s->body, out);
        collect_type_decls(s->catch_body(), out);
        collect_type_decls(s->finally_body(), out);
        for (const auto& br : s->branches) collect_type_decls(br.body, out);
    }
}
}  // namespace

// An identifier in type position is only legal if some TYPE declares it. The
// check runs over the finished program rather than at the point of use, so a
// type may be declared below its first use or come from an imported module.
// A dotted MODULE.TypeName is validated on its last segment, which is the name
// the module declares.
void Parser::validate_type_refs(const std::vector<StmtPtr>& stmts) {
    if (udt_type_refs.empty()) return;
    std::unordered_set<std::string> declared;
    for (const auto& t : predeclared_types) declared.insert(upper_copy(t));
    collect_type_decls(stmts, declared);
    for (const auto& ref : udt_type_refs) {
        std::string name = ref.first;
        size_t dot = name.rfind('.');
        if (dot != std::string::npos) name = name.substr(dot + 1);
        if (declared.count(upper_copy(name))) continue;
        throw std::runtime_error("Parse error at line " + std::to_string(ref.second) +
            ": unknown type '" + ref.first + "'. Declare it with TYPE " + ref.first +
            " ... ENDTYPE, or use a built-in type.");
    }
}

std::vector<StmtPtr> Parser::parse() {
    std::vector<StmtPtr> stmts;
    skip_newlines();
    while (owes_statement() || !check(TokenType::EOF_TOKEN)) {
        if (!owes_statement() && check(TokenType::IMPORT_KW)) {
            auto imported = parse_import();
            for (auto& s : imported) stmts.push_back(std::move(s));
        } else {
            auto s = parse_statement();
            // Tag with current source file if not already set (imports set their own)
            if (s && !s->file && !current_source_file.empty()) {
                s->file = file_ref();
                for (auto& child : s->body) {
                    if (child && !child->file)
                        child->file = file_ref();
                }
            }
            stmts.push_back(std::move(s));
        }
        skip_newlines();
    }
    validate_type_refs(stmts);
    validate_unique_procs(stmts);
    if (!is_module) validate_module_load_order(stmts);
    return stmts;
}

// Modules run their top-level code in the order the IMPORTs reach them, so
// of two modules that import each other the one imported second runs first.
// A top-level read of a variable or CONST of another module, made before
// any top-level statement has set it, would see nothing there yet; it is
// refused when the program loads. Reads inside a FUNC, a SUB or a LAMBDA run
// later and are not checked.
void Parser::validate_module_load_order(const std::vector<StmtPtr>& stmts) {
    struct FirstWrite { size_t at; const Stmt* stmt; };
    std::unordered_map<std::string, FirstWrite> first_write;
    auto is_proc = [](const Stmt& s) {
        return s.kind == StmtKind::FUNCTION || s.kind == StmtKind::SUB ||
               s.kind == StmtKind::TYPE_DECL;
    };
    std::function<void(const Stmt&, size_t)> collect = [&](const Stmt& s, size_t at) {
        if (is_proc(s)) return;
        if ((s.kind == StmtKind::LET || s.kind == StmtKind::DIM ||
             s.kind == StmtKind::ASSIGN) &&
            s.var_name.find('.') != std::string::npos)
            first_write.emplace(upper_copy(s.var_name), FirstWrite{at, &s});
        for (auto& b : s.body) if (b) collect(*b, at);
        for (auto& br : s.branches)
            for (auto& b : br.body) if (b) collect(*b, at);
        for (auto& c : s.catch_body()) if (c) collect(*c, at);
        for (auto& f : s.finally_body()) if (f) collect(*f, at);
    };
    for (size_t i = 0; i < stmts.size(); i++)
        if (stmts[i]) collect(*stmts[i], i);
    if (first_write.empty()) return;

    auto base_name = [](const std::string& path) {
        size_t sep = path.find_last_of("/\\");
        return sep == std::string::npos ? path : path.substr(sep + 1);
    };
    auto check_name = [&](const std::string& name, const Stmt& reader, size_t at) {
        auto it = first_write.find(upper_copy(name));
        if (it == first_write.end() || it->second.at <= at) return;
        // A module reading its own variable early is its own business.
        const Stmt& writer = *it->second.stmt;
        if (reader.source_file() == writer.source_file()) return;
        std::string where = reader.source_file().empty()
            ? std::string("the program") : base_name(reader.source_file());
        throw std::runtime_error(
            "Parse error at line " + std::to_string(reader.line) + ": " + where +
            " reads " + name + " while it loads, but " + name + " is set only at line " +
            std::to_string(writer.line) + " of " + base_name(writer.source_file()) +
            ", which runs later (the modules import each other). Read it inside a FUNC"
            " or SUB, or set it before that module's IMPORT line.");
    };
    std::function<void(const Expr&, const Stmt&, size_t)> walk_expr =
        [&](const Expr& e, const Stmt& reader, size_t at) {
            if (e.kind == ExprKind::LAMBDA_EXPR) return;
            if (e.kind == ExprKind::VARIABLE && e.str_val.find('.') != std::string::npos)
                check_name(e.str_val, reader, at);
            if (e.kind == ExprKind::MEMBER_ACCESS && e.left &&
                e.left->kind == ExprKind::VARIABLE &&
                e.left->str_val.find('.') == std::string::npos)
                check_name(e.left->str_val + "." + e.str_val, reader, at);
            if (e.left) walk_expr(*e.left, reader, at);
            if (e.right) walk_expr(*e.right, reader, at);
            for (auto& a : e.args) if (a) walk_expr(*a, reader, at);
        };
    std::function<void(const Stmt&, size_t)> walk_stmt = [&](const Stmt& s, size_t at) {
        if (is_proc(s)) return;
        if (s.expr) walk_expr(*s.expr, s, at);
        if (s.end_expr) walk_expr(*s.end_expr, s, at);
        if (s.step_expr) walk_expr(*s.step_expr, s, at);
        if (s.loop_cond) walk_expr(*s.loop_cond, s, at);
        for (auto& e : s.print_exprs) if (e) walk_expr(*e, s, at);
        for (auto& e : s.index_chain) if (e) walk_expr(*e, s, at);
        for (auto& e : s.ctor_args()) if (e) walk_expr(*e, s, at);
        for (auto& br : s.branches) {
            if (br.condition) walk_expr(*br.condition, s, at);
            for (auto& [lo, hi] : br.case_labels) {
                if (lo) walk_expr(*lo, s, at);
                if (hi) walk_expr(*hi, s, at);
            }
            for (auto& b : br.body) if (b) walk_stmt(*b, at);
        }
        for (auto& b : s.body) if (b) walk_stmt(*b, at);
        for (auto& c : s.catch_body()) if (c) walk_stmt(*c, at);
        for (auto& f : s.finally_body()) if (f) walk_stmt(*f, at);
    };
    for (size_t i = 0; i < stmts.size(); i++)
        if (stmts[i]) walk_stmt(*stmts[i], i);
}

// Names ignore case, so a second FUNC or SUB of the same name in one file
// (`IsWordChar` and `ISWORDCHAR`) is the same procedure defined twice, and
// the two backends would each pick another one. Methods count per TYPE.
void Parser::validate_unique_procs(const std::vector<StmtPtr>& stmts) {
    if (later_definition_wins) return;
    std::unordered_map<std::string, int> first_line;
    auto check = [&](const Stmt& s) {
        std::string key = s.source_file() + "|" + upper_copy(s.func_name);
        auto it = first_line.find(key);
        if (it == first_line.end()) { first_line[key] = s.line; return; }
        throw std::runtime_error("Parse error at line " + std::to_string(s.line) + ": " +
            (s.kind == StmtKind::SUB ? "SUB " : "FUNC ") + s.func_name +
            " is defined a second time; the first is at line " + std::to_string(it->second) +
            " (names ignore case) - rename one of them");
    };
    for (const auto& s : stmts) {
        if (!s) continue;
        if (s->kind == StmtKind::FUNCTION || s->kind == StmtKind::SUB) check(*s);
        if (s->kind == StmtKind::TYPE_DECL)
            for (const auto& m : s->body)
                if (m && (m->kind == StmtKind::FUNCTION || m->kind == StmtKind::SUB)) check(*m);
    }
}

// ── Numeric literals ─────────────────────────────────────────

// The value of a whole-number literal. One that does not fit INTEGER is a
// parse error that names the literal and its line.
static int64_t int_literal_value(const Token& t) {
    errno = 0;
    char* end = nullptr;
    long long v = std::strtoll(t.value.c_str(), &end, 10);
    if (errno == ERANGE || !end || *end != '\0')
        throw std::runtime_error("Parse error at line " + std::to_string(t.line) +
            ": the number " + t.value + " is out of range for INTEGER");
    return (int64_t)v;
}

// The value of a literal with a fraction or an exponent. One above the
// range of DOUBLE, or one with digits that rounds to zero, is a parse error.
static double float_literal_value(const Token& t) {
    char* end = nullptr;
    double v = std::strtod(t.value.c_str(), &end);
    bool overflow = v == HUGE_VAL || v == -HUGE_VAL;
    bool underflow = false;
    if (v == 0.0) {
        for (char ch : t.value) {
            if (ch == 'e' || ch == 'E') break;
            if (ch >= '1' && ch <= '9') { underflow = true; break; }
        }
    }
    if (overflow || underflow)
        throw std::runtime_error("Parse error at line " + std::to_string(t.line) +
            ": the number " + t.value + " is out of range for DOUBLE");
    return v;
}

// A statement that ends in a member name, as in obj.Show, calls that
// method without arguments: the same call as obj.Show().
static ExprPtr call_bare_member(ExprPtr e, int ln) {
    if (!e || e->kind != ExprKind::MEMBER_ACCESS) return e;
    auto call = std::make_unique<Expr>();
    call->kind = ExprKind::CALL;
    call->func_name = "__METHOD__";
    call->left = std::move(e);
    call->line = ln;
    return call;
}

// ── Statements ───────────────────────────────────────────────


// The keywords that can follow END as a block terminator. Each of those forms
// is consumed by the parser for that block, so seeing one here is an error
// rather than the start of an exit-status expression.
static bool is_block_closer(TokenType t) {
    return t == TokenType::IF || t == TokenType::SUB || t == TokenType::FUNCTION ||
           t == TokenType::TYPE_KW || t == TokenType::SWITCH || t == TokenType::TRY ||
           t == TokenType::ENUM;
}
StmtPtr Parser::parse_statement() {
    check_parse_depth(current().line);
    // A statement never comes back to a position before its own start.
    hold = (size_t)-1;
    // Drain any synthesised statements queued from a previous call (e.g.
    // multi-variable DIM `DIM a, b, c` which expands into 3 separate stmts).
    if (!pending_stmts.empty()) {
        auto s = std::move(pending_stmts.front());
        pending_stmts.erase(pending_stmts.begin());
        return s;
    }
    switch (current().type) {
        case TokenType::LET:     return parse_let();
        case TokenType::DIM:     return parse_dim();
        case TokenType::STATIC_KW: {
            // STATIC DIM <decl>[, <decl>...] inside FUNC/SUB body.
            // Each declared slot persists across calls; init runs once,
            // guarded at the line. Top-level STATIC is rejected.
            int ln = current().line;
            advance(); // STATIC
            if (!check(TokenType::DIM)) {
                throw std::runtime_error("Line " + std::to_string(ln) +
                    ": expected DIM after STATIC");
            }
            advance(); // DIM
            StmtPtr first = parse_dim_clause(ln);
            first->is_static = true;
            while (match(TokenType::COMMA)) {
                auto more = parse_dim_clause(ln);
                more->is_static = true;
                pending_stmts.push_back(std::move(more));
            }
            expect_newline();
            return first;
        }
        case TokenType::CONST_KW: return parse_const();
        case TokenType::PRINT:   return parse_print();
        case TokenType::INPUT:   return parse_input();
        case TokenType::GOTO:    return parse_goto();
        case TokenType::IF:      return parse_if();
        case TokenType::SUB:     return parse_sub();
        case TokenType::FUNCTION:return parse_function();
        case TokenType::ASYNC: {
            advance(); // ASYNC
            if (check(TokenType::FUNCTION)) {
                auto s = parse_function();
                // Mark as async - compiler will set is_async on the FuncProto
                s->is_async_func = true;
                return s;
            }
            throw std::runtime_error("Parse error: expected FUNC after ASYNC");
        }
        case TokenType::DO:      return parse_do_loop();
        case TokenType::WHILE:   return parse_while_wend();
        case TokenType::FOR:     return parse_for();
        case TokenType::THIS_KW: {
            // THIS.field = expr (inside TYPE methods)
            int ln = current().line;
            size_t this_pos = pos;
            mark(this_pos);
            advance(); // THIS
            expect(TokenType::DOT, "'.'");
            std::string field = advance().value; // accept any token as field
            // THIS.member[i] = v, THIS.member{key} = v, THIS.a.b = v: THIS
            // heads the target as a variable name does.
            if (check(TokenType::LBRACKET) || check(TokenType::LBRACE) || check(TokenType::DOT)) {
                pos = this_pos;
                return parse_ident_stmt();
            }
            if (check(TokenType::ASSIGN)) {
                advance(); // =
                ExprPtr val = parse_expr();
                expect_newline();
                // Compile as INDEX_ASSIGN on THIS with string key
                std::vector<ExprPtr> chain;
                chain.push_back(make_string_lit(field, ln));
                return make_index_assign("THIS", std::move(chain), std::move(val), ln);
            }
            if (check(TokenType::LPAREN)) {
                // THIS.method(args) - shouldn't be common but handle it
                advance();
                std::vector<ExprPtr> args;
                if (!check(TokenType::RPAREN)) {
                    args.push_back(parse_expr());
                    while (match(TokenType::COMMA)) args.push_back(parse_expr());
                }
                expect(TokenType::RPAREN, "')'");
                auto expr = make_call("THIS." + field, std::move(args), ln);
                expect_newline();
                return make_expr_stmt(std::move(expr), ln);
            }
            // THIS.Method without parentheses calls the method
            expect_newline();
            return make_expr_stmt(make_call("THIS." + field, {}, ln), ln);
        }
        case TokenType::TYPE_KW: {
            int ln = current().line;
            advance(); // TYPE
            std::string type_name = expect(TokenType::IDENTIFIER, "type name").value;
            expect_newline();
            skip_newlines();
            auto s = std::make_unique<Stmt>();
            s->kind = StmtKind::TYPE_DECL;
            s->func_name = type_name;
            s->line = ln;
            while (owes_statement() || !check(TokenType::ENDTYPE) && !check(TokenType::EOF_TOKEN)) {
                if (check(TokenType::SUB) || check(TokenType::FUNCTION)) {
                    // Method: prepend THIS as implicit first parameter
                    auto method = parse_statement(); // parses SUB or FUNCTION
                    // Rename: Method → TypeName.Method
                    method->func_name = type_name + "." + method->func_name;
                    // Insert THIS as first parameter
                    Param this_param; this_param.name = "THIS"; this_param.type = VarType::OBJECT;
                    method->ext().params.insert(method->ext().params.begin(), std::move(this_param));
                    s->body.push_back(std::move(method));
                } else if (check(TokenType::DIM) && peek_at(1).type != TokenType::IDENTIFIER &&
                           peek_at(2).type == TokenType::AS) {
                    advance(); // DIM
                    continue;  // the keyword after it is reported below
                } else if (check(TokenType::IDENTIFIER) ||
                           (check(TokenType::DIM) && peek_at(1).type == TokenType::IDENTIFIER)) {
                    // Member declaration: [DIM] Name [AS Type]
                    match(TokenType::DIM);
                    Stmt::TypeMember mem;
                    mem.name = advance().value;
                    if (match(TokenType::AS)) {
                        // AS DATE parses to STRING; the name keeps it apart.
                        bool as_date = check(TokenType::IDENTIFIER) && current().value == "DATE";
                        mem.type = parse_type();
                        mem.type_name = as_date ? std::string("DATE") : last_udt_name;
                    } else {
                        mem.type = VarType::NONE;
                    }
                    s->ext().type_members.push_back(std::move(mem));
                    expect_newline();
                } else if (peek_at(1).type == TokenType::AS) {
                    throw std::runtime_error("Parse error at line " + std::to_string(current().line) +
                        ": '" + current().value + "' is a keyword and cannot name a member of TYPE " +
                        type_name + " - choose another name");
                } else {
                    throw std::runtime_error("Parse error at line " + std::to_string(current().line) +
                        ": unexpected '" + current().value + "' in TYPE " + type_name +
                        " (a member is 'Name AS Type', a method SUB or FUNC)");
                }
                skip_newlines();
            }
            expect(TokenType::ENDTYPE, "'ENDTYPE'", ln);
            expect_newline();
            return s;
        }
        case TokenType::SWITCH: {
            int ln = current().line;
            advance(); // SWITCH
            auto s = std::make_unique<Stmt>();
            s->kind = StmtKind::SWITCH_STMT;
            s->expr = parse_expr(); // the switch expression
            s->line = ln;
            expect_newline();
            skip_newlines();

            // Collect CASE / DEFAULT branches until ENDSWITCH
            while (!check(TokenType::ENDSWITCH) && !check(TokenType::EOF_TOKEN)) {
                if (check(TokenType::CASE)) {
                    advance(); // CASE
                    IfBranch branch;
                    // Multi-case: comma-separated values, each optionally a TO range.
                    //   CASE 1, 3, 5
                    //   CASE 10 TO 19
                    //   CASE 1, 5 TO 9, 12
                    do {
                        ExprPtr low = parse_expr();
                        ExprPtr high;
                        if (check(TokenType::TO)) {
                            advance(); // TO
                            high = parse_expr();
                        }
                        branch.case_labels.emplace_back(std::move(low), std::move(high));
                    } while (match(TokenType::COMMA));
                    expect_newline();
                    skip_newlines();
                    while (owes_statement() || !check(TokenType::CASE) && !check(TokenType::DEFAULT) &&
                           !check(TokenType::ENDSWITCH) && !check(TokenType::EOF_TOKEN)) {
                        branch.body.push_back(parse_statement());
                        skip_newlines();
                    }
                    s->branches.push_back(std::move(branch));
                } else if (check(TokenType::DEFAULT)) {
                    advance(); // DEFAULT
                    expect_newline();
                    skip_newlines();
                    IfBranch branch; // condition is nullptr = default
                    while (owes_statement() || !check(TokenType::CASE) && !check(TokenType::DEFAULT) &&
                           !check(TokenType::ENDSWITCH) && !check(TokenType::EOF_TOKEN)) {
                        branch.body.push_back(parse_statement());
                        skip_newlines();
                    }
                    s->branches.push_back(std::move(branch));
                } else {
                    throw std::runtime_error("Parse error at line " + std::to_string(current().line) +
                        ": expected CASE, DEFAULT, or ENDSWITCH");
                }
            }
            expect(TokenType::ENDSWITCH, "'ENDSWITCH'", ln);
            expect_newline();
            return s;
        }
        case TokenType::RETURN:  return parse_return();
        case TokenType::CALL: {
            // CALL SubName(args) - parse as expression statement
            int ln = current().line;
            advance(); // CALL
            ExprPtr expr = parse_expr();
            expect_newline();
            return make_expr_stmt(std::move(expr), ln);
        }
        case TokenType::THROW_KW: {
            int ln = current().line;
            advance(); // THROW
            ExprPtr msg;
            if (!check(TokenType::NEWLINE) && !check(TokenType::EOF_TOKEN) && !check(TokenType::COLON)) {
                msg = parse_expr();
            }
            expect_newline();
            auto s = std::make_unique<Stmt>();
            s->kind = StmtKind::THROW_STMT;
            s->expr = std::move(msg);
            s->line = ln;
            return s;
        }
        case TokenType::TRY: {
            int ln = current().line;
            advance(); // TRY
            expect_newline();
            skip_newlines();
            auto s = std::make_unique<Stmt>();
            s->kind = StmtKind::TRY_CATCH;
            s->line = ln;

            // TRY body
            while (owes_statement() || !check(TokenType::CATCH) && !check(TokenType::FINALLY) &&
                   !check(TokenType::ENDTRY) && !check(TokenType::EOF_TOKEN)) {
                s->body.push_back(parse_statement());
                skip_newlines();
            }

            // CATCH block (optional)
            if (check(TokenType::CATCH)) {
                advance(); // CATCH
                s->ext().has_catch = true;
                expect_newline();
                skip_newlines();
                while (owes_statement() || !check(TokenType::FINALLY) && !check(TokenType::ENDTRY) && !check(TokenType::EOF_TOKEN)) {
                    s->ext().catch_body.push_back(parse_statement());
                    skip_newlines();
                }
            }

            // FINALLY block (optional)
            if (check(TokenType::FINALLY)) {
                advance(); // FINALLY
                s->ext().has_finally = true;
                expect_newline();
                skip_newlines();
                while (owes_statement() || !check(TokenType::ENDTRY) && !check(TokenType::EOF_TOKEN)) {
                    s->ext().finally_body.push_back(parse_statement());
                    skip_newlines();
                }
            }

            expect(TokenType::ENDTRY, "'ENDTRY'", ln);
            // A FINALLY without CATCH ends by passing the error on; a GOTO
            // in it would leave without doing so, and a label in it would let
            // a GOTO enter it without the error it passes on.
            if (s->finally_passes_error()) {
                std::function<void(const Stmt&)> no_goto = [&](const Stmt& st) {
                    if (st.kind == StmtKind::GOTO)
                        throw std::runtime_error("Parse error at line " + std::to_string(st.line) +
                            ": GOTO inside the FINALLY of a TRY without CATCH");
                    if (st.kind == StmtKind::LABEL)
                        throw std::runtime_error("Parse error at line " + std::to_string(st.line) +
                            ": a label inside the FINALLY of a TRY without CATCH");
                    for (auto& b : st.body) if (b) no_goto(*b);
                    for (auto& b : st.catch_body()) if (b) no_goto(*b);
                    for (auto& b : st.finally_body()) if (b) no_goto(*b);
                    for (auto& br : st.branches) for (auto& b : br.body) if (b) no_goto(*b);
                };
                for (auto& b : s->finally_body()) if (b) no_goto(*b);
            }
            expect_newline();
            return s;
        }
        case TokenType::ENUM: {
            int ln = current().line;
            advance(); // ENUM
            std::string enum_name = expect(TokenType::IDENTIFIER, "enum name").value;
            expect_newline();
            skip_newlines();
            auto s = std::make_unique<Stmt>();
            s->kind = StmtKind::ENUM_DECL;
            s->func_name = enum_name;
            s->line = ln;
            int64_t next_val = 0;
            while (!check(TokenType::ENDENUM) && !check(TokenType::EOF_TOKEN)) {
                // Accept any word token as member name - including BASIC
                // keywords like DEFAULT, IF, THEN, etc. ENUM members live in
                // their own namespace (Enum.Member), so there's no clash.
                std::string member;
                {
                    auto& tok = current();
                    if (tok.type == TokenType::IDENTIFIER ||
                        (!tok.value.empty() && (std::isalpha((unsigned char)tok.value[0]) ||
                                                tok.value[0] == '_'))) {
                        member = advance().value;
                    } else {
                        member = expect(TokenType::IDENTIFIER, "enum member").value;
                    }
                }
                if (match(TokenType::ASSIGN)) {
                    // Explicit value
                    if (check(TokenType::INTEGER_LIT)) {
                        next_val = int_literal_value(advance());
                    } else if (check(TokenType::MINUS)) {
                        advance();
                        Token digits_tok = expect(TokenType::INTEGER_LIT, "integer");
                        const std::string& digits = digits_tok.value;
                        errno = 0;
                        char* end = nullptr;
                        unsigned long long mag = std::strtoull(digits.c_str(), &end, 10);
                        if (errno == 0 && end && *end == '\0' && mag == 9223372036854775808ULL)
                            next_val = INT64_MIN;
                        else
                            next_val = -int_literal_value(digits_tok);
                    }
                }
                s->ext().enum_members.push_back({member, next_val});
                next_val++;
                expect_newline();
                skip_newlines();
            }
            expect(TokenType::ENDENUM, "'ENDENUM'", ln);
            expect_newline();
            return s;
        }
        case TokenType::CLS_KW: {
            int ln = current().line; advance();
            auto s = std::make_unique<Stmt>(); s->kind = StmtKind::CLS_STMT; s->line = ln;
            // Optional color args: CLS r, g, b
            if (!check(TokenType::NEWLINE) && !check(TokenType::EOF_TOKEN) && !check(TokenType::COLON)) {
                s->print_exprs.push_back(parse_expr());
                while (match(TokenType::COMMA)) s->print_exprs.push_back(parse_expr());
            }
            expect_newline(); return s;
        }
        case TokenType::SLEEP_KW: {
            int ln = current().line; advance();
            auto s = std::make_unique<Stmt>(); s->kind = StmtKind::SLEEP_STMT; s->line = ln;
            s->expr = parse_expr(); expect_newline(); return s;
        }
        case TokenType::STOP_KW: {
            int ln = current().line; advance();
            auto s = std::make_unique<Stmt>(); s->kind = StmtKind::STOP_STMT; s->line = ln;
            expect_newline(); return s;
        }
        case TokenType::END: {
            // END alone = exit program; END IF/SUB/FUNCTION handled elsewhere
            if (peek_at(1).type == TokenType::NEWLINE || peek_at(1).type == TokenType::EOF_TOKEN ||
                peek_at(1).type == TokenType::COLON) {
                int ln = current().line; advance();
                auto s = std::make_unique<Stmt>(); s->kind = StmtKind::END_STMT; s->line = ln;
                expect_newline(); return s;
            }
            // END <expr> - the process exit status. A block-closing keyword
            // never reaches here (those are consumed by their own parser), so
            // anything else on the line is the status expression.
            if (!is_block_closer(peek_at(1).type)) {
                int ln = current().line; advance();
                auto s = std::make_unique<Stmt>(); s->kind = StmtKind::END_STMT; s->line = ln;
                s->expr = parse_expr();
                expect_newline(); return s;
            }
            throw std::runtime_error("Parse error at line " + std::to_string(current().line) +
                ": unexpected 'END'");
        }
        case TokenType::LOCATE_KW: {
            int ln = current().line; advance();
            auto s = std::make_unique<Stmt>(); s->kind = StmtKind::LOCATE_STMT; s->line = ln;
            s->print_exprs.push_back(parse_expr());
            expect(TokenType::COMMA, "','");
            s->print_exprs.push_back(parse_expr());
            expect_newline(); return s;
        }
        case TokenType::COLOR_KW: {
            int ln = current().line; advance();
            auto s = std::make_unique<Stmt>(); s->kind = StmtKind::COLOR_STMT; s->line = ln;
            s->print_exprs.push_back(parse_expr());
            expect(TokenType::COMMA, "','");
            s->print_exprs.push_back(parse_expr());
            expect_newline(); return s;
        }
        case TokenType::CURSOR_KW: {
            int ln = current().line; advance();
            auto s = std::make_unique<Stmt>(); s->kind = StmtKind::CURSOR_STMT; s->line = ln;
            s->expr = parse_expr(); expect_newline(); return s;
        }
        case TokenType::OPTION_KW: {
            int ln = current().line; advance();
            auto s = std::make_unique<Stmt>(); s->kind = StmtKind::OPTION_STMT; s->line = ln;
            // Accept both OPTION "EXPLICIT" (string) and the classic bare
            // OPTION EXPLICIT / OPTION STRICT. Normalize the bare keyword to a
            // string literal so the codegen + lint option pre-pass (which match
            // string literals) recognize it, and so the bare keyword is not
            // walked as an undeclared identifier reference.
            if (check(TokenType::STRING_LIT)) {
                s->expr = parse_expr();
            } else if (!check(TokenType::NEWLINE) && !check(TokenType::COLON) &&
                       !check(TokenType::EOF_TOKEN)) {
                s->expr = make_string_lit(advance().value, ln);
            }
            expect_newline(); return s;
        }
        case TokenType::EXITFOR: case TokenType::EXITDO: case TokenType::EXITFUNC: {
            int ln = current().line;
            bool is_func = (current().type == TokenType::EXITFUNC);
            char loop_kind = current().type == TokenType::EXITFOR ? 'F'
                           : current().type == TokenType::EXITDO ? 'D' : 0;
            advance();
            auto s = std::make_unique<Stmt>(); s->kind = StmtKind::EXIT_LOOP;
            s->line = ln; s->is_while = is_func; // reuse: is_while=true means EXITFUNC
            s->loop_kind = loop_kind;
            expect_newline(); return s;
        }
        case TokenType::EXITSWITCH: {
            int ln = current().line; advance();
            auto s = std::make_unique<Stmt>(); s->kind = StmtKind::EXIT_SWITCH; s->line = ln;
            expect_newline(); return s;
        }
        case TokenType::CONTINUEFOR: case TokenType::CONTINUEDO: {
            int ln = current().line;
            char loop_kind = current().type == TokenType::CONTINUEFOR ? 'F' : 'D';
            advance();
            auto s = std::make_unique<Stmt>(); s->kind = StmtKind::CONTINUE_LOOP; s->line = ln;
            s->loop_kind = loop_kind;
            expect_newline(); return s;
        }
        case TokenType::HELP_KW: {
            // HELP [topic] - topic can be any token (keyword, identifier, string)
            int ln = current().line;
            advance(); // HELP
            ExprPtr arg;
            if (!check(TokenType::NEWLINE) && !check(TokenType::EOF_TOKEN) && !check(TokenType::COLON)) {
                if (check(TokenType::STRING_LIT)) {
                    // HELP "topic"
                    arg = make_string_lit(advance().value, ln);
                } else {
                    // HELP UNTIL / HELP PRINT / HELP FOR etc. - take raw token value as string
                    arg = make_string_lit(advance().value, ln);
                }
            }
            expect_newline();
            // Compile as: HELP() or HELP("topic")
            std::vector<ExprPtr> args;
            if (arg) args.push_back(std::move(arg));
            auto call = make_call("HELP", std::move(args), ln);
            return make_expr_stmt(std::move(call), ln);
        }
        // DECLARE FUNC name LIB "dll" ALIAS "export" (params) AS type
        case TokenType::DECLARE_KW: {
            int ln = current().line;
            advance(); // DECLARE
            bool is_func = check(TokenType::FUNCTION);
            if (!is_func && !check(TokenType::SUB))
                throw std::runtime_error("Parse error at line " + std::to_string(ln) + ": expected FUNC or SUB after DECLARE");
            advance(); // FUNC/SUB

            std::string name = expect_decl_name("function name").value;

            // LIB "dllname"
            if (current().value != "LIB")
                throw std::runtime_error("Parse error at line " + std::to_string(ln) + ": expected LIB");
            advance();
            std::string dll = expect(TokenType::STRING_LIT, "DLL name").value;

            // ALIAS "exportname"
            std::string alias = name;
            if (current().value == "ALIAS") {
                advance();
                alias = expect(TokenType::STRING_LIT, "alias name").value;
            }

            // Parameter list
            expect(TokenType::LPAREN, "'('");
            std::vector<ExprPtr> param_types_arr;
            std::vector<ExprPtr> param_names_arr;
            if (!check(TokenType::RPAREN)) {
                do {
                    std::string pname = expect_decl_name("param name").value;
                    expect(TokenType::AS, "'AS'");
                    std::string ptype;
                    if (current().value == "RETURN") {
                        ptype = "RETURN"; advance();
                    } else if (current().value == "INTEGER" || current().type == TokenType::TY_INT64 || current().type == TokenType::TY_INT32) {
                        ptype = "INTEGER"; advance();
                    } else if (current().value == "STRING" || current().type == TokenType::TY_STRING) {
                        ptype = "STRING"; advance();
                    } else if (current().value == "ARRAY" || current().type == TokenType::TY_ARRAY) {
                        ptype = "ARRAY"; advance();
                    } else {
                        ptype = advance().value;
                        std::transform(ptype.begin(), ptype.end(), ptype.begin(), ::toupper);
                        if (ptype == "FLOAT64") ptype = "DOUBLE";
                    }
                    param_names_arr.push_back(make_string_lit(pname, ln));
                    param_types_arr.push_back(make_string_lit(ptype, ln));
                } while (match(TokenType::COMMA));
            }
            expect(TokenType::RPAREN, "')'");

            // AS return_type
            std::string ret_type = is_func ? "INTEGER" : "VOID";
            if (match(TokenType::AS)) {
                if (current().value == "ARRAY" || current().type == TokenType::TY_ARRAY) {
                    ret_type = "ARRAY"; advance();
                } else if (current().value == "INTEGER" || current().type == TokenType::TY_INT64 || current().type == TokenType::TY_INT32) {
                    ret_type = "INTEGER"; advance();
                } else if (current().value == "STRING" || current().type == TokenType::TY_STRING) {
                    ret_type = "STRING"; advance();
                } else {
                    ret_type = advance().value;
                    std::transform(ret_type.begin(), ret_type.end(), ret_type.begin(), ::toupper);
                    if (ret_type == "FLOAT64") ret_type = "DOUBLE";
                }
            }
            expect_newline();

            // Compile as: __FFI_DECLARE(name, dll, alias, [param_types], [param_names], ret_type)
            std::vector<ExprPtr> args;
            args.push_back(make_string_lit(name, ln));
            args.push_back(make_string_lit(dll, ln));
            args.push_back(make_string_lit(alias, ln));
            args.push_back(make_array_literal(std::move(param_types_arr), ln));
            args.push_back(make_array_literal(std::move(param_names_arr), ln));
            args.push_back(make_string_lit(ret_type, ln));
            auto call = make_call("__FFI_DECLARE", std::move(args), ln);
            return make_expr_stmt(std::move(call), ln);
        }
        // Module statements (inside module files)
        case TokenType::MODULE_KW: {
            // MODULE MODNAME - declaration, skip
            int ln = current().line; advance();
            if (check(TokenType::IDENTIFIER)) advance(); // module name
            expect_newline();
            // Return a no-op expr statement
            return make_expr_stmt(make_int_lit(0, ln), ln);
        }
        case TokenType::EXPORT_KW: {
            // EXPORT FUNC/SUB/TYPE/DIM - parse the statement, mark as exported
            advance(); // EXPORT
            if (check(TokenType::MODULE_KW)) {
                // EXPORT MODULE MODNAME - just a declaration, skip
                int ln = current().line;
                advance(); // MODULE
                if (check(TokenType::IDENTIFIER)) advance();
                expect_newline();
                return make_expr_stmt(make_int_lit(0, ln), ln);
            }
            auto stmt = parse_statement();
            if (stmt->kind == StmtKind::FUNCTION || stmt->kind == StmtKind::SUB ||
                stmt->kind == StmtKind::TYPE_DECL ||
                stmt->kind == StmtKind::DIM || stmt->kind == StmtKind::LET) {
                // AS DATE is recorded only in the label of the DIM
                if (stmt->kind == StmtKind::DIM && upper_copy(stmt->label) == "DATE")
                    stmt->exported_date = true;
                else
                    stmt->label = "__EXPORT__";
            }
            return stmt;
        }
        // Event statements
        case TokenType::ON_KW: {
            // ON "event" CALL HandlerName
            int ln = current().line;
            advance(); // ON
            ExprPtr event_name = parse_expr();
            expect(TokenType::CALL, "'CALL'");
            std::string handler = expect(TokenType::IDENTIFIER, "handler name").value;
            bool funcref = match(TokenType::AT);
            expect_newline();
            std::vector<ExprPtr> args;
            args.push_back(std::move(event_name));
            args.push_back(make_string_lit(handler, ln));
            args.back()->is_funcref_lit = funcref;
            auto call = make_call("__EVENT_ON", std::move(args), ln);
            return make_expr_stmt(std::move(call), ln);
        }
        case TokenType::RAISEEVENT_KW: {
            // RAISEEVENT "event", data1, data2, ...
            // becomes __EVENT_RAISE("event", [data1, data2, ...]): the
            // literal is the array the handler receives, so every element
            // keeps its own kind on both backends.
            int ln = current().line;
            advance(); // RAISEEVENT
            std::vector<ExprPtr> args;
            args.push_back(parse_expr()); // event name
            auto data = std::make_unique<Expr>();
            data->kind = ExprKind::ARRAY_LITERAL;
            data->line = ln;
            while (match(TokenType::COMMA)) data->args.push_back(parse_expr());
            args.push_back(std::move(data));
            expect_newline();
            auto call = make_call("__EVENT_RAISE", std::move(args), ln);
            return make_expr_stmt(std::move(call), ln);
        }
        // Graphics statements - parse args, compile as native calls
        case TokenType::SCREEN_KW: case TokenType::SCREENFLIP_KW:
        case TokenType::DRAWCOLOR_KW: case TokenType::SETFONT_KW:
        case TokenType::PSET_KW: case TokenType::LINE_KW:
        case TokenType::RECT_KW: case TokenType::CIRCLE_KW:
        case TokenType::ELLIPSE_KW: case TokenType::ROUNDED_RECT_KW:
        case TokenType::CIRCLE_SECTOR_KW: case TokenType::TEXT_KW:
        case TokenType::PLOTRAW_KW: case TokenType::TOGGLE_FULLSCREEN_KW: {
            int ln = current().line;
            std::string cmd = current().value;
            advance();
            if (args_written_as_call())
                throw std::runtime_error("Parse error at line " + std::to_string(ln) +
                    ": " + cmd + " is a statement - its arguments take no brackets: " +
                    cmd + " a, b");
            std::vector<ExprPtr> args;
            if (!check(TokenType::NEWLINE) && !check(TokenType::EOF_TOKEN) && !check(TokenType::COLON)) {
                args.push_back(parse_expr());
                while (match(TokenType::COMMA)) args.push_back(parse_expr());
            }
            expect_newline();
            auto call = make_call(cmd, std::move(args), ln);
            return make_expr_stmt(std::move(call), ln);
        }
        case TokenType::IDENTIFIER: return parse_ident_stmt();
        case TokenType::LBRACKET: {
            // Destructuring: [t0, t1, ...] = expr
            // Targets may be plain variables ([A, B] = [B, A]) OR indexed
            // lvalues ([arr[i], arr[j]] = [...], [m{k1}, m{k2}] = [...]),
            // which makes in-place array/map swaps a one-liner.
            int ln = current().line;
            advance(); // [
            std::vector<ExprPtr> targets;
            targets.push_back(parse_expr());
            while (match(TokenType::COMMA)) targets.push_back(parse_expr());
            expect(TokenType::RBRACKET, "']'");
            expect(TokenType::ASSIGN, "'='");
            ExprPtr val = parse_expr();
            expect_newline();

            bool all_simple = true;
            for (auto& t : targets) {
                if (t->kind == ExprKind::VARIABLE) continue;
                if (t->kind == ExprKind::INDEX) { all_simple = false; continue; }
                throw std::runtime_error("Parse error at line " + std::to_string(ln) +
                    ": destructuring target must be a variable or an indexed element");
            }

            auto s = std::make_unique<Stmt>();
            s->kind = StmtKind::DESTRUCTURE;
            s->line = ln;

            if (all_simple) {
                // Fast path (unchanged): plain variable targets.
                for (auto& t : targets) s->ext().destruct_vars.push_back(t->str_val);
                s->expr = std::move(val);
                return s;
            }

            // Indexed / mixed targets: desugar into temps + per-target stores
            // so the RHS is evaluated ONCE, up front (swap-safe), and each
            // store reuses the existing ASSIGN / INDEX_ASSIGN paths.
            static int destr_seq = 0;
            std::vector<ExprPtr> rvals;
            if (val->kind == ExprKind::ARRAY_LITERAL &&
                val->args.size() == targets.size()) {
                // [t..] = [e0, e1, ...] - capture each element in its OWN typed
                // temp. Keeps a string element a string (a temp array would make
                // the element reads runtime-tagged, and `strarr[i] = <rt-str>`
                // mis-coerces via jdb_val on the native path).
                for (size_t i = 0; i < val->args.size(); i++) {
                    std::string t = "__destr_" + std::to_string(destr_seq++);
                    s->body.push_back(make_let(t, VarType::NONE,
                                               std::move(val->args[i]), ln));
                    rvals.push_back(make_var(t, ln));
                }
            } else {
                // [t..] = <array expression> - one temp array, indexed per target.
                std::string tmp = "__destr_" + std::to_string(destr_seq++);
                s->body.push_back(make_let(tmp, VarType::NONE, std::move(val), ln));
                for (size_t i = 0; i < targets.size(); i++)
                    rvals.push_back(make_index(make_var(tmp, ln),
                                               make_int_lit((int64_t)i, ln), ln));
            }
            for (size_t i = 0; i < targets.size(); i++) {
                if (targets[i]->kind == ExprKind::VARIABLE) {
                    s->body.push_back(make_let(targets[i]->str_val, VarType::NONE,
                                               std::move(rvals[i]), ln));
                    continue;
                }
                // INDEX target → flatten container[i0][i1]... to base var + chain
                // (covers a[i], m{k} since both parse to ExprKind::INDEX, plus
                // nested a[i][j]).
                std::vector<ExprPtr> chain;
                ExprPtr node = std::move(targets[i]);
                while (node->kind == ExprKind::INDEX) {
                    chain.push_back(std::move(node->right));
                    node = std::move(node->left);
                }
                if (node->kind != ExprKind::VARIABLE)
                    throw std::runtime_error("Parse error at line " + std::to_string(ln) +
                        ": destructuring index target must have a variable base");
                std::reverse(chain.begin(), chain.end());
                s->body.push_back(make_index_assign(node->str_val, std::move(chain),
                                                     std::move(rvals[i]), ln));
            }
            return s;
        }
        default:
            throw std::runtime_error("Parse error at line " + std::to_string(current().line) +
                ": unexpected token '" + current().value + "'");
    }
}

StmtPtr Parser::parse_let() {
    int ln = current().line;
    advance(); // LET
    std::string name = expect_decl_name("variable name").value;
    VarType vt = VarType::NONE;

    if (match(TokenType::AS)) {
        vt = parse_type();
    }

    expect(TokenType::ASSIGN, "'='");
    ExprPtr val = parse_expr();
    expect_newline();
    return make_let(name, vt, std::move(val), ln);
}

// Parse a single DIM clause (one variable). The DIM keyword has already
// been consumed by parse_dim(); this just handles the
//   <name>[ '[' shape ']' ] [ AS Type ] [ '=' expr ]
// part. Used by parse_dim() in a comma loop so that
//   DIM a, b, c                      → 3 statements
//   DIM x AS INTEGER, y AS STRING    → 2 statements with their own types
// all work without affecting each other.
StmtPtr Parser::parse_dim_clause(int ln) {
    std::string name = expect_decl_name("variable name").value;
    VarType vt = VarType::NONE;
    VarType et = VarType::NONE;
    std::string udt_name;

    // Constructor args. Declared at the outer scope so the trailing
    // `s->ctor_args = std::move(ctor_args)` sees them. Populated only
    // inside the `if (match(AS))` branch when the type is a UDT.
    std::vector<ExprPtr> ctor_args;

    // Classic-BASIC array form: DIM A[20], DIM M[5,3], DIM A[20] AS INTEGER
    ExprPtr val;
    if (check(TokenType::LBRACKET)) {
        advance(); // [
        std::vector<ExprPtr> dims;
        if (!check(TokenType::RBRACKET)) {
            dims.push_back(parse_expr());
            while (match(TokenType::COMMA)) dims.push_back(parse_expr());
        }
        expect(TokenType::RBRACKET, "']'");

        auto shape = std::make_unique<Expr>();
        shape->kind = ExprKind::ARRAY_LITERAL;
        shape->args = std::move(dims);
        shape->line = ln;

        auto call = std::make_unique<Expr>();
        call->kind = ExprKind::CALL;
        call->func_name = "ZEROS";
        call->args.push_back(std::move(shape));
        call->line = ln;

        val = std::move(call);
        vt = VarType::ARRAY;
    }

    bool as_variant = false;
    if (match(TokenType::AS)) {
        if (current().type == TokenType::IDENTIFIER && current().value == "REACT") {
            advance();
        }
        as_variant = current().type == TokenType::IDENTIFIER && current().value == "VARIANT";
        if (current().type == TokenType::IDENTIFIER && current().value != "MAP" && !as_variant) {
            udt_name = current().value;
            // Allow dotted type names: MODULE.TypeName
            while (peek_at(1).type == TokenType::DOT) {
                // Check: ident DOT ident
                size_t saved = pos;
                mark(saved);
                advance(); // consume first ident
                if (check(TokenType::DOT)) {
                    advance(); // consume dot
                    if (current().type == TokenType::IDENTIFIER) {
                        udt_name += "." + current().value;
                    } else {
                        pos = saved; break;
                    }
                } else {
                    pos = saved; break;
                }
            }
        }
        VarType type_after_as = parse_type();

        // Constructor args: `DIM x AS T(a, b)` (scalar) or
        // `DIM arr[N] AS T(vec1, vec2)` (per-element vectors).
        // Only valid when the type is a UDT.
        if (!udt_name.empty() && check(TokenType::LPAREN)) {
            advance(); // (
            if (!check(TokenType::RPAREN)) {
                ctor_args.push_back(parse_expr());
                while (match(TokenType::COMMA)) ctor_args.push_back(parse_expr());
            }
            expect(TokenType::RPAREN, "')' after constructor arguments");
        }
        // STRICT-mode friendly syntax: `DIM arr AS T[]` declares a typed
        // empty array. Element type is T (with udt_name if T is a UDT).
        // Equivalent to `DIM arr[0] AS T` but without the size expression.
        bool has_array_suffix = false;
        if (check(TokenType::LBRACKET) && peek_at(1).type == TokenType::RBRACKET) {
            advance(); // [
            advance(); // ]
            has_array_suffix = true;
        }
        if (has_array_suffix) {
            et = type_after_as;
            vt = VarType::ARRAY;
            if (!val) {
                if (et == VarType::OBJECT && !udt_name.empty()) {
                    // UDT-typed empty array: route through __MAKE_UDT_ARRAY__
                    // with shape [0] so native codegen sees the element type
                    // and sets up a correctly-tagged empty JdbArray.
                    auto shape = std::make_unique<Expr>();
                    shape->kind = ExprKind::ARRAY_LITERAL;
                    shape->line = ln;
                    shape->args.push_back(make_int_lit(0, ln));

                    auto call = std::make_unique<Expr>();
                    call->kind = ExprKind::CALL;
                    call->func_name = "__MAKE_UDT_ARRAY__";
                    call->args.push_back(std::move(shape));
                    call->args.push_back(make_string_lit(udt_name, ln));
                    call->line = ln;
                    val = std::move(call);
                } else {
                    // Non-UDT typed empty array: plain `[]` literal is fine -
                    // JdbArray* of length 0, element type tracked statically
                    // in codegen's type env (added in Phase 2).
                    auto lit = std::make_unique<Expr>();
                    lit->kind = ExprKind::ARRAY_LITERAL;
                    lit->line = ln;
                    val = std::move(lit);
                }
            }
        } else if (vt == VarType::ARRAY && val) {
            et = type_after_as;
            // The cells of an array of texts start as the empty text, those of
            // an array of truth values as FALSE.
            if ((et == VarType::STRING || et == VarType::BOOLEAN) && udt_name.empty() &&
                val->kind == ExprKind::CALL && val->func_name == "ZEROS" && val->args.size() == 1) {
                auto start = std::make_unique<Expr>();
                start->kind = ExprKind::ARRAY_LITERAL;
                start->line = ln;
                start->args.push_back(et == VarType::STRING ? make_string_lit("", ln)
                                                            : make_bool_lit(false, ln));
                val->func_name = "RESHAPE";
                val->args.insert(val->args.begin(), std::move(start));
            }
            if (et == VarType::OBJECT && !udt_name.empty()) {
                if (val->kind == ExprKind::CALL && val->func_name == "ZEROS") {
                    val->func_name = "__MAKE_UDT_ARRAY__";
                    auto type_lit = make_string_lit(udt_name, ln);
                    val->args.push_back(std::move(type_lit));
                    // Append per-element ctor vectors as additional args.
                    // Runtime walks arr leaves and calls INIT(slot, vec1[i], vec2[i], ...).
                    for (auto& a : ctor_args) val->args.push_back(std::move(a));
                    ctor_args.clear();
                }
            }
        } else {
            vt = type_after_as;
            if (vt == VarType::ARRAY && is_type_token(current().type)) {
                et = token_to_vartype(advance().type);
            }
        }
    }

    if (match(TokenType::ASSIGN)) {
        val = parse_expr();
    }
    // `DIM x AS VARIANT` without a value starts as NONE: it holds nothing yet.
    if (as_variant && !val) val = make_var("NONE", ln);
    // `DIM x AS DYNAMIC` without a value is `DIM x AS DYNAMIC = []`.
    if (vt == VarType::ANY && !val) {
        auto lit = std::make_unique<Expr>();
        lit->kind = ExprKind::ARRAY_LITERAL;
        lit->line = ln;
        val = std::move(lit);
    }

    auto s = std::make_unique<Stmt>();
    s->kind = StmtKind::DIM;
    s->var_name = name;
    s->var_type = vt;
    s->declares_variant = as_variant;
    s->elem_type = et;
    s->label = udt_name;
    s->expr = std::move(val);
    s->ext().ctor_args = std::move(ctor_args);
    s->line = ln;
    return s;
}

StmtPtr Parser::parse_dim() {
    int ln = current().line;
    advance(); // DIM

    // Parse first declaration. Each clause has its own type / initializer
    // so `DIM a AS INTEGER, b AS STRING` declares an int and a string.
    StmtPtr first = parse_dim_clause(ln);

    // Comma-separated additional declarations are queued for the next
    // parse_statement() calls.
    while (match(TokenType::COMMA)) {
        pending_stmts.push_back(parse_dim_clause(ln));
    }
    expect_newline();
    return first;
}

StmtPtr Parser::parse_const() {
    int ln = current().line;
    advance(); // CONST
    // CONST name = value
    std::string name = expect_decl_name("constant name").value;
    expect(TokenType::ASSIGN, "'=' after constant name");
    auto val = parse_expr();
    expect_newline();
    auto s = std::make_unique<Stmt>();
    s->kind = StmtKind::LET;
    s->line = ln;
    s->var_name = name;
    s->expr = std::move(val);
    s->is_const = true;
    return s;
}

StmtPtr Parser::parse_print() {
    int ln = current().line;
    advance(); // PRINT

    auto s = std::make_unique<Stmt>();
    s->kind = StmtKind::PRINT;
    s->print_newline = true;
    s->line = ln;

    if (!check(TokenType::NEWLINE) && !check(TokenType::EOF_TOKEN) && !check(TokenType::COLON)) {
        s->print_exprs.push_back(parse_expr());
        s->print_seps.push_back(0); // no separator before first item

        while (check(TokenType::SEMICOLON) || check(TokenType::COMMA)) {
            int sep = (current().type == TokenType::COMMA) ? 1 : 2;
            advance(); // consume separator

            // Trailing separator at end of statement?
            if (check(TokenType::NEWLINE) || check(TokenType::EOF_TOKEN) || check(TokenType::COLON)) {
                // Trailing comma or semicolon = suppress newline
                s->print_newline = false;
                break;
            }
            s->print_exprs.push_back(parse_expr());
            s->print_seps.push_back(sep);
        }
    }
    expect_newline();
    return s;
}

StmtPtr Parser::parse_input() {
    int ln = current().line;
    advance(); // INPUT

    auto s = std::make_unique<Stmt>();
    s->kind = StmtKind::INPUT;
    s->line = ln;
    s->print_newline = false; // becomes true when "," separator is used

    // Forms supported:
    //   INPUT var$                - no prompt
    //   INPUT prompt_expr ; var$  - prompt without "? " suffix
    //   INPUT prompt_expr , var$  - prompt with "? " suffix
    // The prompt may be any expression (string literal, variable, call, ...).
    // We parse one expression first; if a separator follows, the expression
    // was the prompt and the next identifier is the variable. Otherwise the
    // expression itself must have been a bare identifier, and that's the var.
    ExprPtr first = parse_expr();

    if (check(TokenType::SEMICOLON) || check(TokenType::COMMA)) {
        s->print_newline = check(TokenType::COMMA);
        advance(); // consume separator
        s->expr = std::move(first); // prompt expression
        s->var_name = expect_decl_name("variable name").value;
    } else {
        // No prompt: the expression must be a bare variable.
        if (!first || first->kind != ExprKind::VARIABLE) {
            throw std::runtime_error("Parse error at line " + std::to_string(ln) +
                ": INPUT expects a variable name (or prompt; var / prompt, var)");
        }
        if (builtin_is_reserved_constant(first->str_val))
            throw std::runtime_error("Parse error at line " + std::to_string(ln) +
                ": expected variable name, got '" + first->str_val +
                "', a built-in constant - choose another name");
        s->var_name = first->str_val;
    }
    expect_newline();
    return s;
}

StmtPtr Parser::parse_goto() {
    int ln = current().line;
    advance(); // GOTO
    std::string label = expect(TokenType::IDENTIFIER, "label name").value;
    expect_newline();
    return make_goto(label, ln);
}

StmtPtr Parser::parse_if() {
    int ln = current().line;
    advance(); // IF

    auto s = std::make_unique<Stmt>();
    s->kind = StmtKind::IF;
    s->line = ln;

    // First branch: IF condition THEN
    IfBranch first;
    first.condition = parse_expr();
    expect(TokenType::THEN, "'THEN'");

    // One-liner IF: IF cond THEN stmt [:stmt...] [ELSE stmt [:stmt...]]
    if (!check(TokenType::NEWLINE) && !check(TokenType::EOF_TOKEN)) {
        bool saved_inline = in_inline_if_;
        in_inline_if_ = true;
        // parse_statement() calls expect_newline() which consumes ':'.
        // So after each statement, check if we're still on the same line
        // and if the next token continues the one-liner body.
        while (true) {
            if (!owes_statement() &&
                (check(TokenType::ELSE) || check(TokenType::NEWLINE) || check(TokenType::EOF_TOKEN))) break;
            first.body.push_back(parse_statement());
            // A queued statement belongs to this branch, whatever the tokens
            // after it say - the line has already moved on.
            if (owes_statement()) continue;
            // parse_statement consumed ':' via expect_newline - check if still on same line
            if (current().line != ln) break;
            if (check(TokenType::ELSE)) break;
            if (check(TokenType::NEWLINE) || check(TokenType::EOF_TOKEN)) break;
        }
        s->branches.push_back(std::move(first));

        // Optional ELSE on same line
        if (check(TokenType::ELSE) && current().line == ln) {
            advance(); // ELSE
            IfBranch else_branch;
            while (true) {
                if (!owes_statement() &&
                    (check(TokenType::NEWLINE) || check(TokenType::EOF_TOKEN))) break;
                else_branch.body.push_back(parse_statement());
                if (owes_statement()) continue;
                if (current().line != ln) break;
                if (check(TokenType::NEWLINE) || check(TokenType::EOF_TOKEN)) break;
            }
            s->branches.push_back(std::move(else_branch));
        }
        in_inline_if_ = saved_inline;
        // Don't expect END IF for one-liners
        return s;
    }

    expect_newline();
    skip_newlines();

    // Helper: check for end-of-if-block tokens
    auto is_end_if = [this]() {
        return check(TokenType::ENDIF_KW) || (check(TokenType::END) && peek_at(1).type == TokenType::IF);
    };

    // Collect body until ELSEIF, ELSE, or END IF / ENDIF
    while (owes_statement() || !check(TokenType::ELSEIF) && !check(TokenType::ELSE) && !is_end_if() && !check(TokenType::EOF_TOKEN)) {
        first.body.push_back(parse_statement());
        skip_newlines();
    }
    s->branches.push_back(std::move(first));

    // ELSEIF branches
    while (check(TokenType::ELSEIF)) {
        advance(); // ELSEIF
        IfBranch branch;
        branch.condition = parse_expr();
        expect(TokenType::THEN, "'THEN'");
        expect_newline();
        skip_newlines();
        while (owes_statement() || !check(TokenType::ELSEIF) && !check(TokenType::ELSE) && !is_end_if() && !check(TokenType::EOF_TOKEN)) {
            branch.body.push_back(parse_statement());
            skip_newlines();
        }
        s->branches.push_back(std::move(branch));
    }

    // ELSE branch
    if (match(TokenType::ELSE)) {
        expect_newline();
        skip_newlines();
        IfBranch else_branch;
        while (owes_statement() || !is_end_if() && !check(TokenType::EOF_TOKEN)) {
            else_branch.body.push_back(parse_statement());
            skip_newlines();
        }
        s->branches.push_back(std::move(else_branch));
    }

    if (match(TokenType::ENDIF_KW)) { /* single keyword */ }
    else { expect(TokenType::END, "'ENDIF'", ln); expect(TokenType::IF, "'IF'"); }
    expect_newline();
    return s;
}

std::vector<Param> Parser::parse_params() {
    std::vector<Param> params;
    expect(TokenType::LPAREN, "'('");
    bool seen_default = false;
    if (!check(TokenType::RPAREN)) {
        do {
            Param p;
            p.name = expect_decl_name("parameter name").value;
            if (match(TokenType::AS)) {
                p.as_date = check(TokenType::IDENTIFIER) && current().value == "DATE";
                p.type = parse_type();
                p.type_name = last_udt_name;
                p.as_variant = last_type_variant;
            }
            if (match(TokenType::ASSIGN)) {
                p.default_value = parse_expr();
                seen_default = true;
            } else if (seen_default) {
                // Otherwise a call could not say which argument it meant:
                // the ones it gives are matched left to right, so every
                // parameter after the first optional one has to be optional
                // as well.
                throw std::runtime_error("Parameter '" + p.name +
                    "' has no default but follows one that does - "
                    "optional parameters come last");
            }
            params.push_back(std::move(p));
        } while (match(TokenType::COMMA));
    }
    expect(TokenType::RPAREN, "')'");
    return params;
}

StmtPtr Parser::parse_sub() {
    int ln = current().line;
    advance(); // SUB
    std::string name = expect_decl_name("sub name").value;

    auto s = std::make_unique<Stmt>();
    s->kind = StmtKind::SUB;
    s->func_name = name;
    s->line = ln;
    s->ext().params = parse_params();
    expect_newline();
    skip_newlines();

    while (owes_statement() || !(check(TokenType::END) && peek_at(1).type == TokenType::SUB) &&
           !check(TokenType::ENDSUB) && !check(TokenType::EOF_TOKEN)) {
        s->body.push_back(parse_statement());
        skip_newlines();
    }

    if (match(TokenType::ENDSUB)) { /* single keyword */ }
    else { expect(TokenType::END, "'ENDSUB'", ln); expect(TokenType::SUB, "'SUB'"); }
    expect_newline();
    return s;
}

StmtPtr Parser::parse_function() {
    int ln = current().line;
    advance(); // FUNCTION
    std::string name = expect_decl_name("function name").value;

    auto s = std::make_unique<Stmt>();
    s->kind = StmtKind::FUNCTION;
    s->func_name = name;
    s->line = ln;
    s->ext().params = parse_params();

    if (match(TokenType::AS)) {
        s->returns_date = check(TokenType::IDENTIFIER) && current().value == "DATE";
        s->return_type = parse_type();
        s->declares_variant = last_type_variant;
        if (!last_udt_name.empty()) s->ext().return_udt = last_udt_name;
    }
    expect_newline();
    skip_newlines();

    while (owes_statement() || !(check(TokenType::END) && peek_at(1).type == TokenType::FUNCTION) &&
           !check(TokenType::ENDFUNC) && !check(TokenType::EOF_TOKEN)) {
        s->body.push_back(parse_statement());
        skip_newlines();
    }

    if (match(TokenType::ENDFUNC)) { /* single keyword */ }
    else { expect(TokenType::END, "'ENDFUNC'", ln); expect(TokenType::FUNCTION, "'FUNCTION'"); }
    expect_newline();
    return s;
}

StmtPtr Parser::parse_do_loop() {
    int ln = current().line;
    advance(); // DO

    auto s = std::make_unique<Stmt>();
    s->kind = StmtKind::DO_LOOP;
    s->line = ln;
    s->is_while = true;
    s->cond_at_top = false;

    // DO WHILE expr / DO UNTIL expr
    if (check(TokenType::WHILE) || check(TokenType::UNTIL)) {
        s->cond_at_top = true;
        s->is_while = check(TokenType::WHILE);
        advance();
        s->loop_cond = parse_expr();
    }
    expect_newline();
    skip_newlines();

    // Body
    while (owes_statement() || !check(TokenType::LOOP) && !check(TokenType::EOF_TOKEN)) {
        s->body.push_back(parse_statement());
        skip_newlines();
    }

    expect(TokenType::LOOP, "'LOOP'", ln);

    // LOOP WHILE expr / LOOP UNTIL expr
    if (!s->cond_at_top && (check(TokenType::WHILE) || check(TokenType::UNTIL))) {
        s->is_while = check(TokenType::WHILE);
        advance();
        s->loop_cond = parse_expr();
    }
    expect_newline();
    return s;
}

// WHILE expr ... WEND, the same loop as DO WHILE expr ... LOOP.
StmtPtr Parser::parse_while_wend() {
    int ln = current().line;
    advance(); // WHILE

    auto s = std::make_unique<Stmt>();
    s->kind = StmtKind::DO_LOOP;
    s->line = ln;
    s->is_while = true;
    s->cond_at_top = true;
    s->loop_cond = parse_expr();
    expect_newline();
    skip_newlines();

    while (owes_statement() || !check(TokenType::WEND) && !check(TokenType::EOF_TOKEN)) {
        s->body.push_back(parse_statement());
        skip_newlines();
    }

    expect(TokenType::WEND, "'WEND'", ln);
    expect_newline();
    return s;
}

StmtPtr Parser::parse_for() {
    int ln = current().line;
    advance(); // FOR

    // FOR EACH var IN collection
    if (check(TokenType::EACH)) {
        advance(); // EACH
        std::string var = expect_decl_name("loop variable").value;
        // FOR EACH i, x IN arr / FOR EACH k, v IN map: the first name takes
        // the index or key, the second the element or value.
        std::string second;
        if (match(TokenType::COMMA))
            second = expect_decl_name("second loop variable").value;
        expect(TokenType::IN, "'IN'");
        auto s = std::make_unique<Stmt>();
        s->kind = StmtKind::FOR_EACH;
        if (second.empty()) {
            s->var_name = var;
        } else {
            s->label = var;
            s->var_name = second;
        }
        s->expr = parse_expr(); // collection
        s->line = ln;
        if (check(TokenType::NEWLINE) || check(TokenType::COLON)) advance();
        skip_newlines();
        while (owes_statement() || !check(TokenType::NEXT) && !check(TokenType::EOF_TOKEN)) {
            s->body.push_back(parse_statement());
            skip_newlines();
        }
        expect(TokenType::NEXT, "'NEXT'", ln);
        if (check(TokenType::IDENTIFIER)) advance();
        expect_newline();
        return s;
    }

    std::string var = expect_decl_name("loop variable").value;
    expect(TokenType::ASSIGN, "'='");
    ExprPtr start_expr = parse_expr();
    expect(TokenType::TO, "'TO'");
    if (check(TokenType::NEWLINE) || check(TokenType::COLON) || check(TokenType::EOF_TOKEN)) {
        throw std::runtime_error("Parse error at line " + std::to_string(ln) +
            ": FOR is missing its end value after TO");
    }
    ExprPtr end_val = parse_expr();
    ExprPtr step_val;
    if (match(TokenType::STEP)) {
        step_val = parse_expr();
    }

    auto s = std::make_unique<Stmt>();
    s->kind = StmtKind::FOR_LOOP;
    s->var_name = var;
    s->expr = std::move(start_expr);
    s->end_expr = std::move(end_val);
    s->step_expr = std::move(step_val);
    s->line = ln;

    // Consume newline or colon after FOR header
    if (check(TokenType::NEWLINE) || check(TokenType::COLON)) advance();

    // Collect body until NEXT
    skip_newlines();
    while (owes_statement() || !check(TokenType::NEXT) && !check(TokenType::EOF_TOKEN)) {
        s->body.push_back(parse_statement());
        skip_newlines();
    }

    expect(TokenType::NEXT, "'NEXT'", ln);
    // Optional variable name after NEXT
    if (check(TokenType::IDENTIFIER)) advance();
    expect_newline();
    return s;
}

StmtPtr Parser::parse_return() {
    int ln = current().line;
    advance(); // RETURN
    ExprPtr val;
    if (!check(TokenType::NEWLINE) && !check(TokenType::EOF_TOKEN)) {
        val = parse_expr();
    }
    expect_newline();
    return make_return(std::move(val), ln);
}

StmtPtr Parser::parse_ident_stmt() {
    int ln = current().line;
    std::string name = current().value;

    // ── Built-in commands callable as statements (no parens needed) ──
    // CD, PWD, MKDIR, KILL, DIR, TRON, TROFF, DUMP - must also be usable as
    // function calls (e.g. PRINT PWD()), so only match here when NOT followed
    // by '(', '=', '.', ':', '->'.
    {
        std::string upper = name;
        for (auto& c : upper) c = std::toupper((unsigned char)c);
        bool is_builtin_cmd = (upper == "CD" || upper == "PWD" || upper == "MKDIR" ||
                               upper == "KILL" || upper == "DIR" || upper == "TRON" ||
                               upper == "TROFF" || upper == "DUMP");
        if (is_builtin_cmd) {
            TokenType nt = peek_at(1).type;
            bool is_call_or_lvalue = (nt == TokenType::LPAREN || nt == TokenType::ASSIGN ||
                                      nt == TokenType::DOT || nt == TokenType::COLON ||
                                      nt == TokenType::ARROW);
            if (!is_call_or_lvalue) {
                advance(); // consume command name
                std::vector<ExprPtr> args;
                if (!check(TokenType::NEWLINE) && !check(TokenType::EOF_TOKEN) && !check(TokenType::COLON)) {
                    args.push_back(parse_expr());
                    while (match(TokenType::COMMA)) args.push_back(parse_expr());
                }
                expect_newline();
                auto call = make_call(upper, std::move(args), ln);
                // CD and PWD return the path - print it for the user
                if (upper == "CD" || upper == "PWD") {
                    auto s = std::make_unique<Stmt>();
                    s->kind = StmtKind::PRINT;
                    s->print_newline = true;
                    s->line = ln;
                    s->print_exprs.push_back(std::move(call));
                    s->print_seps.push_back(0);
                    return s;
                }
                return make_expr_stmt(std::move(call), ln);
            }
        }
    }

    // NONE and NULL are the absent value, never a variable: a store into one
    // would make the name read the stored value. The other built-in constants
    // raise "Cannot assign to constant" when the store runs.
    if (builtin_is_none_name(name) && builtin_is_reserved_constant(name) &&
        (peek_at(1).type == TokenType::ASSIGN || peek_at(1).type == TokenType::ARROW))
        throw std::runtime_error("Parse error at line " + std::to_string(ln) +
            ": cannot assign to '" + name + "', a built-in constant - choose another name");

    // Label: identifier followed by ':'. Not inside a one-liner IF body, where
    // `THEN Sub : ...` is a no-args call followed by the ':' separator.
    if (peek_at(1).type == TokenType::COLON && !in_inline_if_) {
        advance(); // identifier
        advance(); // :
        if (check(TokenType::NEWLINE)) advance();
        return make_label(name, ln);
    }

    // Reactive assignment: var -> expr
    if (peek_at(1).type == TokenType::ARROW) {
        advance(); // identifier
        advance(); // ->
        // The formula's text, as the tokens of the expression.
        std::string formula;
        recording = &formula;
        ExprPtr val = parse_expr();
        recording = nullptr;
        expect_newline();
        auto s = std::make_unique<Stmt>();
        s->kind = StmtKind::REACT_ASSIGN;
        s->var_name = name;
        s->label = formula; // formula string for DUMP/re-eval
        s->expr = std::move(val);
        return s;
    }

    // Assignment: identifier = expr
    if (peek_at(1).type == TokenType::ASSIGN) {
        advance(); // identifier
        advance(); // =
        ExprPtr val = parse_expr();
        expect_newline();
        return make_assign(name, std::move(val), ln);
    }

    // Dotted chain: obj.x.y.method(args).prop = value
    // Build the full LHS expression, then check for = at the end
    if (peek_at(1).type == TokenType::DOT) {
        advance(); // consume identifier
        ExprPtr lhs = make_var(name, ln);

        // First, try to collect a pure dotted name for simple function calls
        // Peek ahead: if it's all dots+idents ending in (, it's a simple dotted call
        {
            std::string dotted = name;
            size_t saved = pos;
            mark(saved);
            bool pure_dots = true;
            bool call_taken = false;
            while (check(TokenType::DOT)) {
                advance();
                // Accept any word token after dot (identifiers AND keywords like TEXT, END, etc.)
                TokenType nt = current().type;
                if (nt != TokenType::IDENTIFIER && nt != TokenType::EOF_TOKEN &&
                    nt != TokenType::NEWLINE && !current().value.empty() &&
                    std::isalpha(current().value[0])) {
                    // It's a keyword used as a member name - accept it
                    dotted += "." + advance().value;
                } else if (nt == TokenType::IDENTIFIER) {
                    dotted += "." + advance().value;
                } else {
                    pure_dots = false; break;
                }
            }
            if (pure_dots && check(TokenType::LPAREN)) {
                // Only commit to method-call form when the '(' sits
                // IMMEDIATELY after the identifier (no whitespace). A
                // space between the name and the paren means the '('
                // is grouping the first argument of an imperative call
                // - e.g. 'TURTLE.SETPOS (x+1), (y+1)' should parse as
                // SETPOS with two args, not as 'SETPOS((x+1))' followed
                // by stray ', (y+1)'.
                Token prev_name = at(pos - 1);
                Token lpar_tok  = at(pos);
                // Lexer stores Token.col as the column AFTER the last
                // consumed character (i.e. where the next char will
                // land). Adjacency therefore means lpar.col equals
                // prev.col + lpar's own width - no whitespace between.
                bool paren_is_adjacent =
                    (lpar_tok.line == prev_name.line &&
                     lpar_tok.col  == prev_name.col + (int)lpar_tok.value.size());
                if (paren_is_adjacent) {
                    // Simple dotted function call: HTTP.SETHEADER(...)
                    advance(); // (
                    std::vector<ExprPtr> args;
                    if (!check(TokenType::RPAREN)) {
                        args.push_back(parse_expr());
                        while (match(TokenType::COMMA)) args.push_back(parse_expr());
                    }
                    expect(TokenType::RPAREN, "')'");
                    // If chain continues (.field, [idx], {key}), fall through to chain parser
                    if (check(TokenType::DOT) || check(TokenType::LBRACKET) || check(TokenType::LBRACE)) {
                        // The call is the head of the chain; the chain
                        // parser continues from here, without rewinding.
                        lhs = make_call(dotted, std::move(args), ln);
                        pure_dots = false;
                        call_taken = true;
                    } else {
                        auto call = make_call(dotted, std::move(args), ln);
                        expect_newline();
                        return make_expr_stmt(std::move(call), ln);
                    }
                }
                // else: fall through to the imperative-call branch below,
                // which already accepts LPAREN as the start of the first
                // bare argument.
            }
            if (pure_dots && check(TokenType::ASSIGN)) {
                // Simple dotted assignment: obj.field = val
                advance(); // =
                auto val = parse_expr();
                expect_newline();
                return make_assign(dotted, std::move(val), ln);
            }
            if (pure_dots && check(TokenType::ARROW)) {
                // Dotted reactive assignment: obj.field -> expr
                advance(); // ->
                std::string formula;
                recording = &formula;
                ExprPtr val = parse_expr();
                recording = nullptr;
                expect_newline();
                auto s = std::make_unique<Stmt>();
                s->kind = StmtKind::REACT_ASSIGN;
                s->var_name = dotted;
                s->label = formula;
                s->expr = std::move(val);
                return s;
            }
            // Indexed assignment through a dotted name: MOD.ARR[i, j][k]{key} = val,
            // obj.member[i] = val, obj.member{key} = val.
            // Disambiguates against the no-parens dotted call `MOD.FN [arr]`
            // by peeking past the matching `]` for an `=`. Emits the same
            // shape as the local `name[i, j] = val` path so module-rename
            // and codegen_index_assign treat it identically.
            bool mod_target = imported_modules.count(dotted.substr(0, dotted.find('.'))) > 0;
            if (pure_dots && (check(TokenType::LBRACKET) || check(TokenType::LBRACE))) {
                // Scan past the [..] / {..} groups; only a module target takes more than one.
                size_t la = pos;
                int depth = 0;
                for (;;) {
                    TokenType lt = at(la).type;
                    if (lt == TokenType::LBRACKET || lt == TokenType::LBRACE) depth++;
                    else if (lt == TokenType::RBRACKET || lt == TokenType::RBRACE) {
                        depth--;
                        if (depth == 0) {
                            la++;
                            TokenType nx = at(la).type;
                            if (mod_target && (nx == TokenType::LBRACKET || nx == TokenType::LBRACE)) continue;
                            break;
                        }
                    } else if (lt == TokenType::NEWLINE ||
                               lt == TokenType::EOF_TOKEN) break;
                    la++;
                }
                if (depth == 0 && at(la).type == TokenType::ASSIGN) {
                    std::vector<ExprPtr> simple_chain;
                    do {
                        bool is_brace = check(TokenType::LBRACE);
                        advance(); // [ or {
                        simple_chain.push_back(parse_expr());
                        if (!is_brace)
                            while (match(TokenType::COMMA))
                                simple_chain.push_back(parse_expr());
                        expect(is_brace ? TokenType::RBRACE : TokenType::RBRACKET,
                               is_brace ? "'}'" : "']'");
                    } while (mod_target && (check(TokenType::LBRACKET) || check(TokenType::LBRACE)));
                    advance(); // =
                    ExprPtr val = parse_expr();
                    expect_newline();
                    return make_index_assign(dotted, std::move(simple_chain),
                                             std::move(val), ln);
                }
            }
            // A longer target (obj.member{a}{b} = val, obj.list[i].field = val)
            // is built by the chain parser below.
            bool chain_assign = pure_dots && !mod_target &&
                (check(TokenType::LBRACKET) || check(TokenType::LBRACE)) &&
                index_chain_assign_ahead();
            // Check if this is a module function call or a method call on a variable.
            // Module calls have known prefixes (multiple dots or known module names).
            // Single-dot names like "q.INIT" could be method calls on local vars.
            // Heuristic: if the dotted name has only ONE dot and the first part is
            // lowercase or matches a known local/param, treat as method chain.
            bool likely_method_call = false;
            if (pure_dots) {
                size_t dot_count = 0;
                for (char ch : dotted) if (ch == '.') dot_count++;
                if (dot_count == 1) {
                    // Single dot: check if first part could be a variable
                    // Variables: lowercase start, or known in current scope
                    std::string first_part = dotted.substr(0, dotted.find('.'));
                    // If it's a short name (< 4 chars) and doesn't look like a module,
                    // it's likely a variable
                    static const char* short_namespaces[] = {
                        "AI", "GL", "OS", "FX", "PY", "FS", "SD", "IR"};
                    bool short_namespace = false;
                    for (const char* ns : short_namespaces)
                        if (first_part == ns) short_namespace = true;
                    bool looks_like_module = (first_part.length() >= 3) || short_namespace;
                    // Check if it matches known module-style prefixes
                    if (looks_like_module) {
                        // Known modules/namespaces are typically UPPERCASE
                        bool all_upper = true;
                        for (char ch : first_part) {
                            if (ch != '_' && !std::isupper((unsigned char)ch) && !std::isdigit((unsigned char)ch))
                                all_upper = false;
                        }
                        if (!all_upper) likely_method_call = true;
                    } else {
                        likely_method_call = true;
                    }
                }
            }

            // No-parens dotted call (only for module-style calls, not method calls)
            if (pure_dots && !likely_method_call && !chain_assign) {
                TokenType nt = current().type;
                if (nt == TokenType::STRING_LIT || nt == TokenType::INTEGER_LIT ||
                    nt == TokenType::FLOAT_LIT || nt == TokenType::TRUE_KW ||
                    nt == TokenType::FALSE_KW || nt == TokenType::LBRACKET ||
                    nt == TokenType::LBRACE || nt == TokenType::IDENTIFIER ||
                    nt == TokenType::MINUS || nt == TokenType::LPAREN ||
                    nt == TokenType::NOT || nt == TokenType::THIS_KW) {
                    std::vector<ExprPtr> args;
                    args.push_back(parse_expr());
                    while (match(TokenType::COMMA)) args.push_back(parse_expr());
                    auto call = make_call(dotted, std::move(args), ln);
                    expect_newline();
                    return make_expr_stmt(std::move(call), ln);
                }
            }
            if (pure_dots &&
                (check(TokenType::NEWLINE) || check(TokenType::EOF_TOKEN) || check(TokenType::COLON))) {
                // A dotted name that ends the statement is a call without arguments:
                // SOUND.INIT, obj.Show, o.Show.
                std::vector<ExprPtr> no_args;
                auto call = make_call(dotted, std::move(no_args), ln);
                expect_newline();
                return make_expr_stmt(std::move(call), ln);
            }
            // Fall through to chain parser (handles method calls on objects)
            if (!call_taken) pos = saved;
        }

        // Build chain with parse_postfix-like logic (for complex chains with method calls)
        while (true) {
            if (check(TokenType::DOT)) {
                advance(); // .
                std::string field = advance().value; // accept any token as field
                if (check(TokenType::LPAREN)) {
                    // .method(args)
                    auto member = std::make_unique<Expr>();
                    member->kind = ExprKind::MEMBER_ACCESS;
                    member->str_val = field;
                    member->left = std::move(lhs);
                    member->line = ln;
                    advance(); // (
                    std::vector<ExprPtr> args;
                    if (!check(TokenType::RPAREN)) {
                        args.push_back(parse_expr());
                        while (match(TokenType::COMMA)) args.push_back(parse_expr());
                    }
                    expect(TokenType::RPAREN, "')'");
                    auto call = std::make_unique<Expr>();
                    call->kind = ExprKind::CALL;
                    call->func_name = "__METHOD__";
                    call->left = std::move(member);
                    call->args = std::move(args);
                    call->line = ln;
                    lhs = std::move(call);
                } else {
                    // Check if this is a no-parens method call: obj.method arg1, arg2
                    // Only if followed by an expression token (not newline/colon/assign/dot)
                    TokenType nt = current().type;
                    bool has_args = (nt == TokenType::STRING_LIT || nt == TokenType::INTEGER_LIT ||
                        nt == TokenType::FLOAT_LIT || nt == TokenType::TRUE_KW ||
                        nt == TokenType::FALSE_KW || nt == TokenType::LBRACKET ||
                        nt == TokenType::LBRACE || nt == TokenType::IDENTIFIER ||
                        nt == TokenType::MINUS || nt == TokenType::LPAREN ||
                        nt == TokenType::NOT || nt == TokenType::THIS_KW);
                    // [..] or {..} that ends in `=` is the rest of the target
                    if ((nt == TokenType::LBRACKET || nt == TokenType::LBRACE) &&
                        index_chain_assign_ahead())
                        has_args = false;
                    // But NOT if followed by another dot (chain continues) or assign
                    if (has_args && nt != TokenType::DOT && !check(TokenType::ASSIGN)) {
                        // No-parens method call: obj.method arg1, arg2
                        auto member = std::make_unique<Expr>();
                        member->kind = ExprKind::MEMBER_ACCESS;
                        member->str_val = field;
                        member->left = std::move(lhs);
                        member->line = ln;
                        std::vector<ExprPtr> args;
                        args.push_back(parse_expr());
                        while (match(TokenType::COMMA)) args.push_back(parse_expr());
                        auto call = std::make_unique<Expr>();
                        call->kind = ExprKind::CALL;
                        call->func_name = "__METHOD__";
                        call->left = std::move(member);
                        call->args = std::move(args);
                        call->line = ln;
                        expect_newline();
                        return make_expr_stmt(std::move(call), ln);
                    }
                    auto member = std::make_unique<Expr>();
                    member->kind = ExprKind::MEMBER_ACCESS;
                    member->str_val = field;
                    member->left = std::move(lhs);
                    member->line = ln;
                    lhs = std::move(member);
                }
            } else if (check(TokenType::LBRACKET) || check(TokenType::LBRACE)) {
                bool brace = check(TokenType::LBRACE);
                advance();
                auto idx = parse_expr();
                // Multi-dim read: C[a, b, c] expands to C[a][b][c]
                if (!brace && check(TokenType::COMMA)) {
                    while (match(TokenType::COMMA)) {
                        lhs = make_index(std::move(lhs), std::move(idx), ln);
                        idx = parse_expr();
                    }
                }
                if (brace) expect(TokenType::RBRACE, "'}'");
                else expect(TokenType::RBRACKET, "']'");
                lhs = make_index(std::move(lhs), std::move(idx), ln);
            } else break;
        }

        // Check for assignment: lhs = expr
        if (check(TokenType::ASSIGN)) {
            advance(); // =
            ExprPtr val = parse_expr();
            expect_newline();

            // If LHS ends with MEMBER_ACCESS, compile as: eval obj, push val, SET_FIELD
            if (lhs->kind == ExprKind::MEMBER_ACCESS) {
                // Create a special statement: expr.field = val
                // Reuse INDEX_ASSIGN: compile lhs->left, then INDEX_SET with string key
                auto s = std::make_unique<Stmt>();
                s->kind = StmtKind::EXPR_STMT; // We'll handle this specially
                // Actually, create an expression that does the set
                // Simplest: emit as inline bytecode via a new stmt kind
                // Let's use a trick: make it an EXPR_STMT with a special "set" expression
                // For now, use MEMBER_ACCESS + assignment
                s->kind = StmtKind::INDEX_ASSIGN;
                s->line = ln;
                s->expr = std::move(val);
                // We need to store the object expression and field name
                // Store object expr in print_exprs[0] and field in label
                s->label = lhs->str_val; // field name
                s->print_exprs.push_back(std::move(lhs->left)); // object expression
                return s;
            }
            // If LHS ends with INDEX, compile as: eval container, idx, val, INDEX_SET
            if (lhs->kind == ExprKind::INDEX) {
                // A container reached through a call (MOD.F(x){k},
                // obj.m()[i]) is written through a temp, as NAME(args)[i] is.
                bool through_call = false;
                for (const Expr* e = lhs->left.get(); e; e = e->left.get())
                    if (e->kind == ExprKind::CALL) { through_call = true; break; }
                if (through_call)
                    return make_expr_index_assign(std::move(lhs->left), std::move(lhs->right),
                                                  std::move(val), ln);
                auto s = std::make_unique<Stmt>();
                s->kind = StmtKind::INDEX_ASSIGN;
                s->line = ln;
                s->expr = std::move(val);
                s->label = "__INDEX__";
                s->print_exprs.push_back(std::move(lhs->left)); // container
                s->print_exprs.push_back(std::move(lhs->right)); // index
                return s;
            }
            // Fallback: shouldn't happen
            throw std::runtime_error("Cannot assign to expression at line " + std::to_string(ln));
        }

        expect_newline();
        return make_expr_stmt(call_bare_member(std::move(lhs), ln), ln);
    }

    // Index/field assignment: identifier[i1]{i2}.field[i3]... = expr
    // Supports any combination of [ ], { }, and .field after the leading
    // identifier so things like `Tracks[i].Name = "x"` parse correctly.
    if (peek_at(1).type == TokenType::LBRACKET ||
        peek_at(1).type == TokenType::LBRACE) {
        advance(); // identifier
        // First index/brace step (we know there's at least one [ or {).
        // Track whether the chain so far is a *pure* index chain (only
        // [..]/{...} on the leading var) - that lets us still emit the
        // optimised make_index_assign for the simple case.
        std::vector<ExprPtr> simple_chain;
        ExprPtr chain_expr; // populated as soon as we see a `.` or another mixed step
        bool pure_index = true;

        auto into_expr = [&]() {
            if (chain_expr) return;
            chain_expr = make_var(name, ln);
            for (auto& idx : simple_chain)
                chain_expr = make_index(std::move(chain_expr), std::move(idx), ln);
            simple_chain.clear();
        };

        while (true) {
            if (check(TokenType::LBRACKET) || check(TokenType::LBRACE)) {
                bool is_brace = check(TokenType::LBRACE);
                advance(); // [ or {
                ExprPtr first_idx = parse_expr();
                // Multi-dim shortcut: arr[a, b, c] → arr[a][b][c]
                std::vector<ExprPtr> these_indices;
                these_indices.push_back(std::move(first_idx));
                if (!is_brace) {
                    while (match(TokenType::COMMA))
                        these_indices.push_back(parse_expr());
                }
                if (is_brace) expect(TokenType::RBRACE, "'}'");
                else expect(TokenType::RBRACKET, "']'");

                if (pure_index) {
                    for (auto& i : these_indices)
                        simple_chain.push_back(std::move(i));
                } else {
                    for (auto& i : these_indices)
                        chain_expr = make_index(std::move(chain_expr), std::move(i), ln);
                }
            } else if (check(TokenType::DOT)) {
                pure_index = false;
                into_expr(); // collapse simple_chain into chain_expr
                advance(); // .
                std::string field = advance().value; // accept any token as field
                auto member = std::make_unique<Expr>();
                member->kind = ExprKind::MEMBER_ACCESS;
                member->str_val = field;
                member->left = std::move(chain_expr);
                member->line = ln;
                // Method call: arr[i].method(args) - wrap the MEMBER_ACCESS in
                // a __METHOD__ CALL. Mirrors parse_postfix's handling but at
                // statement scope so `cs[1].BUMP(5)` parses as a statement.
                if (check(TokenType::LPAREN)) {
                    advance(); // (
                    std::vector<ExprPtr> args;
                    if (!check(TokenType::RPAREN)) {
                        args.push_back(parse_expr());
                        while (match(TokenType::COMMA)) args.push_back(parse_expr());
                    }
                    expect(TokenType::RPAREN, "')'");
                    auto call = std::make_unique<Expr>();
                    call->kind = ExprKind::CALL;
                    call->func_name = "__METHOD__";
                    call->left = std::move(member);
                    call->args = std::move(args);
                    call->line = ln;
                    chain_expr = std::move(call);
                } else {
                    chain_expr = std::move(member);
                }
            } else {
                break;
            }
        }

        if (check(TokenType::ASSIGN)) {
            advance(); // =
            ExprPtr val = parse_expr();
            expect_newline();
            if (pure_index) {
                return make_index_assign(name, std::move(simple_chain),
                                         std::move(val), ln);
            }
            // Mixed chain - last node decides how to assign
            if (chain_expr->kind == ExprKind::MEMBER_ACCESS) {
                auto s = std::make_unique<Stmt>();
                s->kind = StmtKind::INDEX_ASSIGN;
                s->line = ln;
                s->expr = std::move(val);
                s->label = chain_expr->str_val; // field name
                s->print_exprs.push_back(std::move(chain_expr->left));
                return s;
            }
            if (chain_expr->kind == ExprKind::INDEX) {
                auto s = std::make_unique<Stmt>();
                s->kind = StmtKind::INDEX_ASSIGN;
                s->line = ln;
                s->expr = std::move(val);
                s->label = "__INDEX__";
                s->print_exprs.push_back(std::move(chain_expr->left));
                s->print_exprs.push_back(std::move(chain_expr->right));
                return s;
            }
            throw std::runtime_error("Cannot assign to expression at line " + std::to_string(ln));
        }

        // Expression statement, not an assignment
        if (pure_index) into_expr();
        expect_newline();
        return make_expr_stmt(call_bare_member(std::move(chain_expr), ln), ln);
    }

    // Function call with parens: NAME(args)
    if (peek_at(1).type == TokenType::LPAREN) {
        // NAME(args)[i] = v, NAME(args){k} = v: an assignment into the
        // container the call returns; a target ending in .field or a method
        // call is refused. Scanned ahead on tokens alone, so an ordinary
        // call statement is parsed once.
        if (call_chain_assign_ahead()) {
            ExprPtr target = parse_primary();
            expect(TokenType::ASSIGN, "'='");
            ExprPtr val = parse_expr();
            expect_newline();
            if (target->kind != ExprKind::INDEX || target->optional)
                throw std::runtime_error("Cannot assign to expression at line " + std::to_string(ln) +
                    ": a target that starts with a call must end in [index] or {key}");
            return make_expr_index_assign(std::move(target->left), std::move(target->right),
                                          std::move(val), ln);
        }
        // Fall through to parse_expr which handles Name(args)
        ExprPtr expr = parse_expr();
        expect_newline();
        return make_expr_stmt(std::move(expr), ln);
    }

    // No-parens procedure call: NAME arg1, arg2, ...
    // Classic BASIC style: TXTWRITER "file", "content"
    {
        TokenType next = peek_at(1).type;
        if (next == TokenType::STRING_LIT || next == TokenType::INTEGER_LIT ||
            next == TokenType::FLOAT_LIT || next == TokenType::TRUE_KW ||
            next == TokenType::FALSE_KW || next == TokenType::LBRACKET ||
            next == TokenType::LBRACE || next == TokenType::IDENTIFIER ||
            next == TokenType::MINUS || next == TokenType::NOT) {
            advance(); // consume the identifier
            std::vector<ExprPtr> args;
            args.push_back(parse_expr());
            while (match(TokenType::COMMA)) args.push_back(parse_expr());
            auto call = make_call(name, std::move(args), ln);
            expect_newline();
            return make_expr_stmt(std::move(call), ln);
        }
    }

    // Bare identifier: a no-args SUB/FUNC call (LIST, VARS, HELP, CLS, ...).
    // Terminated by end-of-statement: NEWLINE/EOF, or - inside a one-liner IF -
    // ELSE or the ':' separator (so `IF c THEN Sub : x` / `THEN Sub ELSE x` call
    // Sub instead of evaluating it as a discarded expression).
    if (peek_at(1).type == TokenType::NEWLINE || peek_at(1).type == TokenType::EOF_TOKEN ||
        peek_at(1).type == TokenType::ELSE ||
        (in_inline_if_ && peek_at(1).type == TokenType::COLON)) {
        advance(); // consume identifier
        std::vector<ExprPtr> no_args;
        auto call = make_call(name, std::move(no_args), ln);
        expect_newline();
        return make_expr_stmt(std::move(call), ln);
    }

    // Expression statement (fallback)
    ExprPtr expr = parse_expr();
    expect_newline();
    return make_expr_stmt(std::move(expr), ln);
}

// ── Expressions ──────────────────────────────────────────────

ExprPtr Parser::parse_expr() {
    check_parse_depth(current().line);
    auto left = parse_coalesce();
    // Pipe operator: lowest precedence
    while (check(TokenType::PIPE)) {
        int ln = current().line;
        advance(); // |>
        auto right = parse_or();
        auto pipe = std::make_unique<Expr>();
        pipe->chain_depth = chain_depth_over(left, right, ln);
        pipe->kind = ExprKind::PIPE_EXPR;
        pipe->left = std::move(left);
        pipe->right = std::move(right);
        pipe->line = ln;
        left = std::move(pipe);
    }
    return left;
}

// ?? binds looser than everything but the pipe, so `a{"k"} ?? b + 1`

// $"text {{ expr }} text" becomes text + FORMAT$("{}", expr) + text.
// Nothing new exists at runtime: this is an ordinary concatenation, which
// is why it compiles as well as it interprets.
//
// FORMAT$ rather than STR$ or a bare +, because both of those broadcast
// over an array: STR$([1,2,3]) is an array of three strings and "n=" +
// [1,2] is ["n=1", "n=2"], where the string wanted "n=[1, 2]". FORMAT$
// takes its argument whole and renders arrays, maps and NONE the way
// PRINT does.
//
// The closing braces are found by counting, not by searching: an
// expression may contain a map access, and `{{ m{"k"} }}` ends at the
// last two braces rather than the first pair it meets. Quotes are
// skipped for the same reason.
ExprPtr Parser::parse_interp_string(const std::string& raw, int line) {
    std::vector<ExprPtr> parts;
    std::string literal;

    auto flush_literal = [&]() {
        if (literal.empty()) return;
        parts.push_back(make_string_lit(literal, line));
        literal.clear();
    };

    size_t i = 0;
    while (i < raw.size()) {
        if (raw[i] == '{' && i + 1 < raw.size() && raw[i + 1] == '{') {
            size_t start = i + 2;
            size_t j = start;
            int depth = 0;
            bool in_str = false;
            bool closed = false;
            while (j < raw.size()) {
                char c = raw[j];
                if (in_str) {
                    if (c == '"') in_str = false;
                    j++;
                    continue;
                }
                if (c == '"') { in_str = true; j++; continue; }
                if (c == '{') { depth++; j++; continue; }
                if (c == '}') {
                    if (depth > 0) { depth--; j++; continue; }
                    if (j + 1 < raw.size() && raw[j + 1] == '}') { closed = true; break; }
                }
                j++;
            }
            if (!closed)
                throw std::runtime_error("Interpolated string: '{{' at line " +
                    std::to_string(line) + " has no matching '}}'");

            std::string src = raw.substr(start, j - start);
            flush_literal();

            // The piece is ordinary jdBasic source, so it is read by an
            // ordinary lexer and parser rather than by a second grammar.
            Lexer sub_lexer(src);
            Parser sub_parser(sub_lexer);
            ExprPtr inner = sub_parser.parse_expr();

            auto call = std::make_unique<Expr>();
            call->kind = ExprKind::CALL;
            call->func_name = "FORMAT$";
            call->line = line;
            call->args.push_back(make_string_lit("{}", line));
            call->args.push_back(std::move(inner));
            parts.push_back(std::move(call));

            i = j + 2;
            continue;
        }
        literal += raw[i++];
    }
    flush_literal();

    if (parts.empty()) return make_string_lit("", line);
    ExprPtr out = std::move(parts[0]);
    for (size_t k = 1; k < parts.size(); k++)
        out = make_binary(TokenType::PLUS, std::move(out), std::move(parts[k]), line);
    return out;
}
// reads the way it looks. Right-associative, which lets a chain of
// fallbacks be written as a chain: first ?? second ?? last.
ExprPtr Parser::parse_coalesce() {
    auto left = parse_or();
    if (check(TokenType::COALESCE)) {
        int ln = current().line;
        advance();
        auto right = parse_coalesce();
        return make_binary(TokenType::COALESCE, std::move(left), std::move(right), ln);
    }
    return left;
}

ExprPtr Parser::parse_or() {
    auto left = parse_and();
    while (check(TokenType::OR) || check(TokenType::ORELSE)) {
        int ln = current().line;
        TokenType op = advance().type;
        auto right = parse_and();
        left = make_binary(op, std::move(left), std::move(right), ln);
    }
    return left;
}

ExprPtr Parser::parse_and() {
    auto left = parse_not();
    while (check(TokenType::AND) || check(TokenType::ANDALSO)) {
        int ln = current().line;
        TokenType op = advance().type;
        auto right = parse_not();
        left = make_binary(op, std::move(left), std::move(right), ln);
    }
    return left;
}

ExprPtr Parser::parse_not() {
    check_parse_depth(current().line);
    if (check(TokenType::NOT)) {
        int ln = current().line;
        advance();
        auto operand = parse_not();
        return make_unary(TokenType::NOT, std::move(operand), ln);
    }
    return parse_bor();
}

ExprPtr Parser::parse_bor() {
    auto left = parse_xor();
    while (check(TokenType::BOR)) {
        int ln = current().line;
        advance();
        auto right = parse_xor();
        left = make_binary(TokenType::BOR, std::move(left), std::move(right), ln);
    }
    return left;
}

ExprPtr Parser::parse_xor() {
    auto left = parse_band();
    while (check(TokenType::XOR) || check(TokenType::BXOR)) {
        int ln = current().line;
        advance();
        auto right = parse_band();
        left = make_binary(TokenType::XOR, std::move(left), std::move(right), ln);
    }
    return left;
}

ExprPtr Parser::parse_band() {
    auto left = parse_comparison();
    while (check(TokenType::BAND)) {
        int ln = current().line;
        advance();
        auto right = parse_comparison();
        left = make_binary(TokenType::BAND, std::move(left), std::move(right), ln);
    }
    return left;
}

ExprPtr Parser::parse_comparison() {
    auto left = parse_shift();
    while (check(TokenType::GT) || check(TokenType::LT) || check(TokenType::GE) ||
           check(TokenType::LE) || check(TokenType::NE) || check(TokenType::ASSIGN) ||
           check(TokenType::IN) ||
           // Classic-BASIC infix NOT: `IF x NOT y` means `IF x <> y`.
           // Must peek ahead to distinguish from `NOT expr` (unary prefix)
           // - only treat as binary when the NEXT token is a primary
           // (literal, identifier, LPAREN, ...), not THEN / NEWLINE / EOF.
           (check(TokenType::NOT) &&
            peek_at(1).type != TokenType::THEN &&
            peek_at(1).type != TokenType::NEWLINE &&
            peek_at(1).type != TokenType::EOF_TOKEN &&
            peek_at(1).type != TokenType::AND &&
            peek_at(1).type != TokenType::OR)) {
        int ln = current().line;
        TokenType op = current().type;
        // NOT → treat as <>
        if (op == TokenType::NOT) op = TokenType::NE;
        advance();
        auto right = parse_shift();
        left = make_binary(op, std::move(left), std::move(right), ln);
    }
    return left;
}

// SHL / SHR - C-style precedence: looser than additive, tighter than
// comparison. So `1 + 2 SHL 3` is `(1+2) SHL 3` = 24 and
// `5 BAND 3 SHL 1` is `5 BAND (3 SHL 1)` = 4. The function form
// `SHL(x, n)` / `SHR(x, n)` still works (registered as natives in vm.cpp)
// since the lexer matches keywords ahead of identifiers, but the call-site
// parser only routes via natives when the token is not consumed here.
ExprPtr Parser::parse_shift() {
    auto left = parse_addition();
    while (check(TokenType::SHL) || check(TokenType::SHR)) {
        int ln = current().line;
        TokenType op = advance().type;
        auto right = parse_addition();
        left = make_binary(op, std::move(left), std::move(right), ln);
    }
    return left;
}

ExprPtr Parser::parse_addition() {
    auto left = parse_multiplication();
    while (check(TokenType::PLUS) || check(TokenType::MINUS)) {
        int ln = current().line;
        TokenType op = advance().type;
        auto right = parse_multiplication();
        left = make_binary(op, std::move(left), std::move(right), ln);
    }
    return left;
}

ExprPtr Parser::parse_multiplication() {
    auto left = parse_power();
    while (check(TokenType::STAR) || check(TokenType::SLASH) ||
           check(TokenType::BACKSLASH) || check(TokenType::MOD) ||
           (check(TokenType::IDENTIFIER) && peek_at(1).type == TokenType::AT)) {
        int ln = current().line;
        // Function-as-operator: expr FUNCNAME@ expr → FUNCNAME(left, right)
        if (check(TokenType::IDENTIFIER) && peek_at(1).type == TokenType::AT) {
            std::string fn = advance().value; // IDENTIFIER
            advance(); // @
            auto right = parse_power();
            std::vector<ExprPtr> args;
            args.push_back(std::move(left));
            args.push_back(std::move(right));
            left = make_call(fn, std::move(args), ln);
        } else {
            TokenType op = advance().type;
            auto right = parse_power();
            left = make_binary(op, std::move(left), std::move(right), ln);
        }
    }
    return left;
}

ExprPtr Parser::parse_power() {
    check_parse_depth(current().line);
    auto left = parse_unary();
    if (check(TokenType::CARET)) {
        int ln = current().line;
        advance();
        auto right = parse_power(); // right-associative
        left = make_binary(TokenType::CARET, std::move(left), std::move(right), ln);
    }
    return left;
}

ExprPtr Parser::parse_unary() {
    check_parse_depth(current().line);
    if (check(TokenType::MINUS)) {
        int ln = current().line;
        advance();
        // -9223372036854775808 is the lowest INTEGER; the digits alone do not fit
        if (check(TokenType::INTEGER_LIT) && peek_at(1).type != TokenType::CARET) {
            const std::string& digits = current().value;
            errno = 0;
            char* end = nullptr;
            unsigned long long mag = std::strtoull(digits.c_str(), &end, 10);
            if (errno == 0 && end && *end == '\0' && mag == 9223372036854775808ULL) {
                advance();
                return make_int_lit(INT64_MIN, ln);
            }
        }
        // ^ binds tighter than the minus in front of it: -2 ^ 2 is -(2 ^ 2).
        auto operand = parse_power();
        return make_unary(TokenType::MINUS, std::move(operand), ln);
    }
    if (check(TokenType::BNOT)) {
        int ln = current().line;
        advance();
        auto operand = parse_unary();
        return make_unary(TokenType::BNOT, std::move(operand), ln);
    }
    return parse_primary();
}

ExprPtr Parser::parse_primary() {
    int ln = current().line;

    // Boolean literals
    if (match(TokenType::TRUE_KW))  return make_bool_lit(true, ln);
    if (match(TokenType::FALSE_KW)) return make_bool_lit(false, ln);

    // Integer literal
    if (check(TokenType::INTEGER_LIT)) {
        int64_t val = int_literal_value(advance());
        return make_int_lit(val, ln);
    }

    // Float literal
    if (check(TokenType::FLOAT_LIT)) {
        double val = float_literal_value(advance());
        return make_float_lit(val, ln);
    }

    // String literal
    if (check(TokenType::STRING_LIT)) {
        return make_string_lit(advance().value, ln);
    }

    // Interpolated string: $"text {{ expr }} text"
    if (check(TokenType::INTERP_STRING)) {
        return parse_interp_string(advance().value, ln);
    }

    // Parenthesized expression
    if (match(TokenType::LPAREN)) {
        auto expr = parse_expr();
        expect(TokenType::RPAREN, "')'");
        return parse_postfix(std::move(expr));
    }

    // Array literal [a, b, c]
    if (match(TokenType::LBRACKET)) {
        std::vector<ExprPtr> elems;
        if (!check(TokenType::RBRACKET)) {
            elems.push_back(parse_expr());
            while (match(TokenType::COMMA)) {
                elems.push_back(parse_expr());
            }
        }
        expect(TokenType::RBRACKET, "']'");
        auto arr = make_array_literal(std::move(elems), ln);
        // Allow postfix ops directly on the literal: ["a","b"][0], [1,2].method()
        return parse_postfix(std::move(arr));
    }

    // AWAIT expr → call AWAIT(expr)
    if (check(TokenType::AWAIT_KW)) {
        advance();
        auto arg = parse_unary();
        std::vector<ExprPtr> args;
        args.push_back(std::move(arg));
        return make_call("AWAIT", std::move(args), ln);
    }

    // Placeholder ? (for pipe operator)
    if (check(TokenType::PLACEHOLDER)) {
        advance();
        auto e = std::make_unique<Expr>();
        e->kind = ExprKind::PLACEHOLDER_EXPR;
        e->line = ln;
        return e;
    }

    // Lambda: lambda [USE(captures)] params -> body
    if (check(TokenType::LAMBDA)) {
        advance(); // LAMBDA
        auto e = std::make_unique<Expr>();
        e->kind = ExprKind::LAMBDA_EXPR;
        e->line = ln;

        // Optional USE(captures)
        if (check(TokenType::USE)) {
            advance(); // USE
            expect(TokenType::LPAREN, "'('");
            e->lambda_captures.push_back(expect(TokenType::IDENTIFIER, "capture var").value);
            while (match(TokenType::COMMA))
                e->lambda_captures.push_back(expect(TokenType::IDENTIFIER, "capture var").value);
            expect(TokenType::RPAREN, "')'");
        }

        // Parameters
        e->lambda_params.push_back(expect_decl_name("parameter").value);
        while (match(TokenType::COMMA))
            e->lambda_params.push_back(expect_decl_name("parameter").value);

        expect(TokenType::ARROW, "'->'");
        e->right = parse_expr(); // body expression
        return e;
    }

    // THIS keyword → variable with postfix member access
    if (check(TokenType::THIS_KW)) {
        advance();
        auto expr = make_var("THIS", ln);
        return parse_postfix(std::move(expr));
    }

    // SHL / SHR as function call - keeps the legacy `SHL(x, n)` syntax
    // working alongside the new infix `x SHL n`. The lexer always emits
    // a keyword token; here we route to the registered native if the next
    // token is `(`.
    if ((check(TokenType::SHL) || check(TokenType::SHR)) &&
        peek_at(1).type == TokenType::LPAREN) {
        std::string name = (current().type == TokenType::SHL) ? "SHL" : "SHR";
        advance(); // SHL/SHR
        advance(); // (
        std::vector<ExprPtr> args;
        if (!check(TokenType::RPAREN)) {
            args.push_back(parse_expr());
            while (match(TokenType::COMMA)) args.push_back(parse_expr());
        }
        expect(TokenType::RPAREN, "')'");
        return make_call(name, std::move(args), ln);
    }

    // Map literal: {"key": value, ...}
    if (check(TokenType::LBRACE)) {
        advance(); // {
        auto e = std::make_unique<Expr>();
        e->kind = ExprKind::MAP_LITERAL;
        e->line = ln;
        if (!check(TokenType::RBRACE)) {
            // Parse key: value pairs
            do {
                std::string key = expect(TokenType::STRING_LIT, "map key string").value;
                expect(TokenType::COLON, "':'");
                e->map_keys.push_back(key);
                e->args.push_back(parse_expr());
            } while (match(TokenType::COMMA));
        }
        expect(TokenType::RBRACE, "'}'");
        return e;
    }

    // Identifier (variable or function call)
    if (check(TokenType::IDENTIFIER)) {
        std::string name = advance().value;

        // Dotted name: Enum.Member, MAP.FUNC, GUI.TEXT, GUI.INPUT etc.
        // Accept keywords after dot (they're valid member/function names)
        while (check(TokenType::DOT)) {
            auto& next = peek_at(1);
            if (next.type == TokenType::IDENTIFIER ||
                (next.type != TokenType::EOF_TOKEN && next.type != TokenType::NEWLINE &&
                 !next.value.empty() && std::isalpha(next.value[0]))) {
                advance(); // .
                name += "." + advance().value;
            } else break;
        }
        if (name.find('.') != std::string::npos) {
            // Fall through to check for function call or variable
        }

        // Function reference: name@
        if (check(TokenType::AT)) {
            advance(); // @
            return make_funcref_lit(name, ln);
        }

        // Function call: name(args) or Dotted.Name(args)
        if (check(TokenType::LPAREN)) {
            advance(); // (
            std::vector<ExprPtr> args;
            if (!check(TokenType::RPAREN)) {
                args.push_back(parse_expr());
                while (match(TokenType::COMMA)) {
                    args.push_back(parse_expr());
                }
            }
            expect(TokenType::RPAREN, "')'");
            auto expr = make_call(name, std::move(args), ln);
            return parse_postfix(std::move(expr));
        }

        auto expr = make_var(name, ln);
        return parse_postfix(std::move(expr));
    }

    throw std::runtime_error("Parse error at line " + std::to_string(ln) +
        ": unexpected token '" + current().value + "'");
}

// ── Module import ───────────────────────────────────────────────

#include "jdb_module_path.h"
#include <iostream>
#include "lexer.h"

// IMPORT A, B, C imports each module in turn, as three IMPORT lines would.
std::vector<StmtPtr> Parser::parse_import() {
    int ln = current().line;
    advance(); // IMPORT
    std::vector<StmtPtr> all;
    do {
        std::string module_name = expect(TokenType::IDENTIFIER, "module name").value;
        auto part = import_module(module_name, ln);
        for (auto& s : part) all.push_back(std::move(s));
    } while (match(TokenType::COMMA));
    expect_newline();
    return all;
}

// The names of the modules imported so far, for the renaming below.
static thread_local std::unordered_set<std::string> t_module_names;

std::vector<StmtPtr> Parser::import_module(const std::string& module_name, int ln) {
    // Circular import check
    if (imported_modules.count(module_name))
        return {}; // already imported, skip
    imported_modules.insert(module_name);
    t_module_names = imported_modules;

    // Read the module file
    if (!file_reader) {
        throw std::runtime_error("Parse error at line " + std::to_string(ln) +
            ": IMPORT not available (no file reader)");
    }
    auto [source, module_file_path] = file_reader(module_name);
    if (source.empty()) {
        throw std::runtime_error("Parse error at line " + std::to_string(ln) +
            ": cannot load module '" + module_name + "'");
    }

    // A file named after the module, sitting beside the script, is read in
    // place of the shipped library of that name - and the library's functions
    // are then simply missing. Name both files.
    std::string hidden = jdb_modpath::shadowed_library_path(module_name, module_file_path);
    if (!hidden.empty()) {
        if (!current_source_file.empty())
            std::cerr << "warning at " << current_source_file << ":" << ln << ": ";
        else
            std::cerr << "warning at line " << ln << ": ";
        std::cerr << "IMPORT " << module_name << " read " << module_file_path
                  << " and not the library " << hidden
                  << ", so nothing the library defines exists under this name."
                  << std::endl;
    }

    // Lex + parse the module file
    Lexer mod_lexer(source);
    Parser mod_parser(mod_lexer);
    mod_parser.file_reader = file_reader;
    mod_parser.imported_modules = imported_modules; // share import set
    // -c holds for a module of a module too.
    mod_parser.strict_module_writes = strict_module_writes;
    mod_parser.is_module = true;
    mod_parser.current_source_file = module_file_path; // propagate file path
    auto mod_file_ref = std::make_shared<const std::string>(module_file_path);
#ifdef __EMSCRIPTEN__
    // The page marks the line of an error in its editor, so it has to know
    // that the line belongs to a module.
    std::vector<StmtPtr> mod_stmts;
    try {
        mod_stmts = mod_parser.parse();
    } catch (const jdError& e) {
        if (!e.file.empty()) throw;
        const std::string base = module_file_path.substr(module_file_path.find_last_of("/\\") + 1);
        throw jdError(e.code, base + ": " + e.what(), e.line, base);
    } catch (const std::exception& e) {
        const std::string base = module_file_path.substr(module_file_path.find_last_of("/\\") + 1);
        throw jdError(ErrCode::SYNTAX_ERROR, base + ": " + e.what(), 0, base);
    }
#else
    auto mod_stmts = mod_parser.parse();
#endif
    // Propagate any new imports back
    imported_modules = mod_parser.imported_modules;
    for (auto u : mod_lexer.alias_uses()) {
        u.file = module_file_path;
        module_alias_uses.push_back(std::move(u));
    }
    for (auto& u : mod_parser.module_alias_uses) module_alias_uses.push_back(u);

    // Separate: statements from sub-imports (already renamed) vs own module stmts
    // Sub-imported stmts were inserted at the beginning by recursive parse_import()
    // Own module code starts after all sub-imports are processed.
    // Strategy: Track which stmts are "own" by recording count before sub-parse.
    // Since mod_parser.parse() returns all stmts (sub-imports first, then own),
    // we mark the split point: all FUNC/SUB/LET/DIM whose names don't contain '.'
    // or '__' are own module code.

    // Collect module-defined function names and which are exported
    // Only consider functions whose names are NOT already dotted (from sub-imports)
    std::unordered_set<std::string> exported_funcs;
    std::unordered_set<std::string> exported_vars;
    std::unordered_set<std::string> all_funcs;
    std::unordered_set<std::string> module_vars;

    for (auto& s : mod_stmts) {
        if (mod_parser.imported_stmts.count(s.get())) continue;
        if (s->kind == StmtKind::FUNCTION || s->kind == StmtKind::SUB) {
            // Skip already-renamed functions from sub-imports
            if (s->func_name.find('.') != std::string::npos ||
                s->func_name.substr(0, 2) == "__") continue;
            all_funcs.insert(s->func_name);
            if (s->label == "__EXPORT__") exported_funcs.insert(s->func_name);
        }
        // TYPE_DECL: constructor + methods are functions
        if (s->kind == StmtKind::TYPE_DECL) {
            if (s->func_name.find('.') != std::string::npos) continue;
            // The TYPE creates a constructor function with the same name
            all_funcs.insert(s->func_name);
            if (s->label == "__EXPORT__") exported_funcs.insert(s->func_name);
            // Also rename all methods - they're already named "TypeName.Method"
            for (auto& member : s->body) {
                if (member->kind == StmtKind::FUNCTION || member->kind == StmtKind::SUB) {
                    // member->func_name is already "T_ENTITY.INIT" etc.
                    all_funcs.insert(member->func_name);
                    if (s->label == "__EXPORT__") exported_funcs.insert(member->func_name);
                }
            }
        }
        if (s->kind == StmtKind::LET || s->kind == StmtKind::DIM) {
            if (s->var_name.find('.') == std::string::npos) {
                module_vars.insert(s->var_name);
                if (s->label == "__EXPORT__" || s->exported_date)
                    exported_vars.insert(s->var_name);
            }
        }
        if (s->kind == StmtKind::ASSIGN) {
            if (s->var_name.find('.') == std::string::npos)
                module_vars.insert(s->var_name);
        }
    }

    // The module's own OPTION "EXPLICIT" / "STRICT", the last one in the file
    // winning; the importing program's option does not reach into it.
    bool module_explicit = false;
    for (auto& s : mod_stmts) {
        if (mod_parser.imported_stmts.count(s.get())) continue;
        if (s->kind != StmtKind::OPTION_STMT || !s->expr ||
            s->expr->kind != ExprKind::LITERAL_STRING) continue;
        std::string opt = upper_copy(s->expr->str_val);
        if (opt == "EXPLICIT" || opt == "STRICT") module_explicit = true;
        else if (opt == "EXPLICITOFF" || opt == "NOEXPLICIT" ||
                 opt == "STRICTOFF" || opt == "NOSTRICT") module_explicit = false;
    }

    // A FUNC or SUB in a module that assigns a name it never declared gets a
    // local of that name, never the importing program's global. A module
    // with OPTION "EXPLICIT" of its own, or any module under -c, refuses
    // the assignment instead.
    {
        const bool refuse = strict_module_writes || module_explicit;
        std::function<void(const Stmt&, std::unordered_set<std::string>&)> collect_locals =
            [&](const Stmt& s, std::unordered_set<std::string>& locals) {
                if ((s.kind == StmtKind::DIM || s.kind == StmtKind::LET) &&
                    !s.var_name.empty())
                    locals.insert(s.var_name);
                if (s.kind == StmtKind::FOR_LOOP || s.kind == StmtKind::FOR_EACH) {
                    if (!s.var_name.empty()) locals.insert(s.var_name);
                    if (!s.label.empty()) locals.insert(s.label);
                }
                for (auto& n : s.destruct_vars()) locals.insert(n);
                for (auto& b : s.body) if (b) collect_locals(*b, locals);
                for (auto& br : s.branches)
                    for (auto& b : br.body) if (b) collect_locals(*b, locals);
                for (auto& c : s.catch_body()) if (c) collect_locals(*c, locals);
                for (auto& f : s.finally_body()) if (f) collect_locals(*f, locals);
            };
        std::function<void(const Stmt&, const std::unordered_set<std::string>&,
                           const std::string&, std::vector<std::string>&)> check_writes =
            [&](const Stmt& s, const std::unordered_set<std::string>& locals,
                const std::string& fn_name, std::vector<std::string>& undeclared) {
                // `LET name = value` reads as "let this be", the way module
                // code here introduces a local; a bare `name = value` is the
                // shape that would reach into the caller.
                if (s.kind == StmtKind::ASSIGN && !s.var_name.empty() &&
                    s.var_name.find('.') == std::string::npos) {
                    const std::string& base = s.var_name;
                    if (base.substr(0, 2) != "__" &&
                        !locals.count(base) && !module_vars.count(base) &&
                        !all_funcs.count(base)) {
                        if (refuse)
                            throw std::runtime_error(
                                "Parse error at line " + std::to_string(s.line) +
                                ": module " + module_name + ", " + fn_name +
                                " assigns '" + base + "' without declaring it. Add DIM " +
                                base + " (or declare it at module level).");
                        if (std::find(undeclared.begin(), undeclared.end(), base) ==
                            undeclared.end())
                            undeclared.push_back(base);
                    }
                }
                for (auto& b : s.body) if (b) check_writes(*b, locals, fn_name, undeclared);
                for (auto& br : s.branches)
                    for (auto& b : br.body) if (b) check_writes(*b, locals, fn_name, undeclared);
                for (auto& c : s.catch_body()) if (c) check_writes(*c, locals, fn_name, undeclared);
                for (auto& f : s.finally_body()) if (f) check_writes(*f, locals, fn_name, undeclared);
            };
        for (auto& s : mod_stmts) {
            if (mod_parser.imported_stmts.count(s.get())) continue;
            if (s->kind != StmtKind::FUNCTION && s->kind != StmtKind::SUB) continue;
            if (s->func_name.find('.') != std::string::npos ||
                s->func_name.substr(0, 2) == "__") continue;
            std::unordered_set<std::string> locals;
            for (auto& p : s->params()) locals.insert(p.name);
            for (auto& b : s->body) if (b) collect_locals(*b, locals);
            std::vector<std::string> undeclared;
            for (auto& b : s->body) if (b) check_writes(*b, locals, s->func_name, undeclared);
            if (!undeclared.empty()) s->ext().implicit_locals = std::move(undeclared);
        }
    }

    // Build rename maps
    std::unordered_map<std::string, std::string> func_map;
    for (auto& fn : all_funcs) {
        if (exported_funcs.count(fn))
            func_map[fn] = module_name + "." + fn;
        else
            func_map[fn] = "__" + module_name + "__" + fn;
    }

    std::unordered_map<std::string, std::string> var_map;
    for (auto& v : module_vars) {
        if (exported_vars.count(v))
            var_map[v] = module_name + "." + v;
        else {
            var_map[v] = "__" + module_name + "__" + v;
            // The module's own code may name it `MODULE.name` too.
            var_map[module_name + "." + v] = var_map[v];
        }
    }

    // Apply renames only to own module statements (skip already-renamed sub-imports)
    for (auto& s : mod_stmts) {
        // Skip statements from sub-imports (already have dotted or mangled names)
        bool is_subimport = mod_parser.imported_stmts.count(s.get()) > 0;
        if (s->kind == StmtKind::FUNCTION || s->kind == StmtKind::SUB ||
            s->kind == StmtKind::TYPE_DECL) {
            if (s->func_name.find('.') != std::string::npos ||
                s->func_name.substr(0, 2) == "__")
                is_subimport = true;
        }
        if (s->kind == StmtKind::LET || s->kind == StmtKind::DIM || s->kind == StmtKind::ASSIGN) {
            if ((s->var_name.find('.') != std::string::npos && !var_map.count(s->var_name)) ||
                s->var_name.substr(0, 2) == "__") {
                is_subimport = true;
            }
        }
        if (!is_subimport) {
            module_rename_stmt(*s, func_map, var_map);
            // Tag with module source file recursively (module_rename_stmt
            // already visits every descendant - no separate loop needed).
            module_set_source_file(*s, mod_file_ref);
        }
    }

    for (auto& s : mod_stmts) imported_stmts.insert(s.get());
    return mod_stmts;
}

// ── AST rewriting helpers ───────────────────────────────────────

// Parameters of the module SUB or FUNC being renamed that may hold a
// function reference.
static thread_local std::unordered_set<std::string> t_module_ref_params;
// Those of them the SUB or FUNC calls through, and the names they take.
static thread_local std::unordered_set<std::string> t_module_called_params;
static thread_local std::unordered_set<std::string> t_module_param_renames;

// The new name of `owner.rest` when its owner is a renamed module variable
// or a renamed parameter: a member, a method or a key of what the owner holds.
// An owner that names an imported module stays `MODULE.name`, and a builtin
// such as `MATH.PI` stays the builtin.
static bool renamed_param_owner(std::string& name,
    const std::unordered_map<std::string, std::string>& var_map) {
    size_t dot = name.find('.');
    if (dot == std::string::npos || dot == 0 || builtin_sig(name)) return false;
    std::string owner = name.substr(0, dot);
    if (t_module_names.count(owner)) return false;
    auto it = var_map.find(owner);
    if (it == var_map.end()) return false;
    name = it->second + name.substr(dot);
    return true;
}

void Parser::module_rename_expr(Expr& expr,
    const std::unordered_map<std::string, std::string>& func_map,
    const std::unordered_map<std::string, std::string>& var_map) {

    switch (expr.kind) {
        case ExprKind::VARIABLE: {
            auto it = var_map.find(expr.str_val);
            if (it != var_map.end()) expr.str_val = it->second;
            else renamed_param_owner(expr.str_val, var_map);
            break;
        }
        case ExprKind::LITERAL_STRING: {
            // Funcref literal (`name@`) - rewrite the embedded function
            // name to the module-qualified slot so cross-module dispatch
            // and stored-funcref dispatch both find it via the VM's
            // global lookup. Plain string literals fall through.
            if (expr.is_funcref_lit) {
                auto it = func_map.find(expr.str_val);
                if (it != func_map.end()) expr.str_val = it->second;
            }
            break;
        }
        case ExprKind::CALL: {
            // DIM a[n] AS Type carries the type name as a string argument.
            if (expr.func_name == "__MAKE_UDT_ARRAY__" && expr.args.size() >= 2 &&
                expr.args[1] && expr.args[1]->kind == ExprKind::LITERAL_STRING) {
                auto tit = func_map.find(expr.args[1]->str_val);
                if (tit != func_map.end()) expr.args[1]->str_val = tit->second;
            }
            // Rename function calls to module-defined functions
            auto it = func_map.find(expr.func_name);
            if (it != func_map.end()) {
                if (t_module_ref_params.count(expr.func_name)) {
                    t_module_ref_params.clear();
                    throw std::runtime_error("Line " + std::to_string(expr.line) + ": " + expr.func_name +
                        " is a parameter here and a FUNC or SUB of the program: the call is refused, rename the parameter");
                }
                expr.func_name = it->second;
            } else {
                // Funcref stored in a module-level variable: rewrite the
                // call site to the qualified slot ("MOD.cb" / "__MOD__cb")
                // so the VM's CALL-fallback can find the global. Without
                // this, `cb(x)` inside the module emits CALL "CB" and the
                // VM's `global_names.find("CB")` misses the namespaced
                // entry - every dispatch dies with "Undefined function".
                auto vit = var_map.find(expr.func_name);
                if (vit != var_map.end()) expr.func_name = vit->second;
                else if (!builtin_sig(expr.func_name) && renamed_param_owner(expr.func_name, var_map)) {}
                // A builtin of the parameter's name is the builtin.
                else if (t_module_ref_params.count(expr.func_name) && !builtin_sig(expr.func_name))
                    t_module_called_params.insert(expr.func_name);
            }
            // Recurse into args
            for (auto& a : expr.args) module_rename_expr(*a, func_map, var_map);
            // Recurse into left (for method calls)
            if (expr.left) module_rename_expr(*expr.left, func_map, var_map);
            break;
        }
        case ExprKind::BINARY:
            if (expr.left) module_rename_expr(*expr.left, func_map, var_map);
            if (expr.right) module_rename_expr(*expr.right, func_map, var_map);
            break;
        case ExprKind::UNARY:
            if (expr.right) module_rename_expr(*expr.right, func_map, var_map);
            break;
        case ExprKind::INDEX:
            if (expr.left) module_rename_expr(*expr.left, func_map, var_map);
            if (expr.right) module_rename_expr(*expr.right, func_map, var_map);
            break;
        case ExprKind::ARRAY_LITERAL:
        case ExprKind::MAP_LITERAL:
            for (auto& a : expr.args) module_rename_expr(*a, func_map, var_map);
            break;
        case ExprKind::MEMBER_ACCESS:
            if (expr.left) module_rename_expr(*expr.left, func_map, var_map);
            break;
        case ExprKind::PIPE_EXPR:
        case ExprKind::LAMBDA_EXPR: {
            auto outer_refs = t_module_ref_params;
            for (auto& p : expr.lambda_params) t_module_ref_params.erase(p);
            // The right side of a pipe that is a bare name is called.
            if (expr.kind == ExprKind::PIPE_EXPR && expr.right &&
                expr.right->kind == ExprKind::VARIABLE && !var_map.count(expr.right->str_val) &&
                t_module_ref_params.count(expr.right->str_val) && !builtin_sig(expr.right->str_val))
                t_module_called_params.insert(expr.right->str_val);
            // A parameter of the lambda hides a renamed parameter of the
            // SUB or FUNC around it; a captured one takes its new name.
            const auto* inner = &var_map;
            std::unordered_map<std::string, std::string> narrowed;
            if (!t_module_param_renames.empty()) {
                bool hides = false;
                for (auto& p : expr.lambda_params) hides = hides || t_module_param_renames.count(p);
                if (hides) {
                    narrowed = var_map;
                    for (auto& p : expr.lambda_params)
                        if (t_module_param_renames.count(p)) narrowed.erase(p);
                    inner = &narrowed;
                }
                for (auto& c : expr.lambda_captures) {
                    auto cit = t_module_param_renames.count(c) ? var_map.find(c) : var_map.end();
                    if (cit != var_map.end()) c = cit->second;
                }
            }
            if (expr.left) module_rename_expr(*expr.left, func_map, *inner);
            if (expr.right) module_rename_expr(*expr.right, func_map, *inner);
            t_module_ref_params = std::move(outer_refs);
            break;
        }
        default: break;
    }
}

// Recursively tag every statement and its descendants with a source file.
void Parser::module_set_source_file(Stmt& stmt,
                                    const std::shared_ptr<const std::string>& path) {
    if (!stmt.file) stmt.file = path;
    for (auto& s : stmt.body)         if (s) module_set_source_file(*s, path);
    for (auto& s : stmt.catch_body())   if (s) module_set_source_file(*s, path);
    for (auto& s : stmt.finally_body()) if (s) module_set_source_file(*s, path);
    for (auto& br : stmt.branches)
        for (auto& s : br.body) if (s) module_set_source_file(*s, path);
}

void Parser::module_rename_stmt(Stmt& stmt,
    const std::unordered_map<std::string, std::string>& func_map,
    const std::unordered_map<std::string, std::string>& var_map) {

    // Rename function/sub declarations
    if (stmt.kind == StmtKind::FUNCTION || stmt.kind == StmtKind::SUB) {
        auto it = func_map.find(stmt.func_name);
        if (it != func_map.end()) stmt.func_name = it->second;
        t_module_ref_params.clear();
        t_module_called_params.clear();
        for (auto& p : stmt.params())
            if (p.as_variant || (p.type == VarType::NONE && p.type_name.empty() && p.name.back() != '$'))
                t_module_ref_params.insert(p.name);
        for (auto& p : stmt.ext().params) {
            auto tit = func_map.find(p.type_name);
            if (!p.type_name.empty() && tit != func_map.end()) p.type_name = tit->second;
        }
        if (!stmt.ext().return_udt.empty()) {
            auto rit = func_map.find(stmt.ext().return_udt);
            if (rit != func_map.end()) stmt.ext().return_udt = rit->second;
        }
        // Shadow guard: a SUB/FUNC parameter that has the SAME name as a
        // module-level variable would be silently rewritten to the global's
        // namespaced name by the rename pass below, and the function body's
        // uses of the parameter would resolve to the global instead. The
        // surface symptom is "the param value is ignored and the body sees
        // whatever the global holds" - debugged 2026-05-20 on the DOOM
        // renderer's `DrawWallStrip(tex_name$ AS STRING)` colliding with
        // the module's `DIM tex_name$[...]`. Catch it at parse time.
        for (auto& p : stmt.params()) {
            if (var_map.count(p.name)) {
                throw std::runtime_error("Parse error at line " +
                    std::to_string(stmt.line) +
                    ": parameter '" + p.name + "' in '" + stmt.func_name +
                    "' shadows a module-level variable of the same name; "
                    "rename the parameter to avoid silent name capture.");
            }
        }
    }

    // Rename TYPE declarations: type name + method names
    if (stmt.kind == StmtKind::TYPE_DECL) {
        auto it = func_map.find(stmt.func_name);
        if (it != func_map.end()) {
            stmt.func_name = it->second;
        }
        for (auto& mem : stmt.ext().type_members) {
            auto tit = func_map.find(mem.type_name);
            if (!mem.type_name.empty() && tit != func_map.end()) mem.type_name = tit->second;
        }
        // Methods: their func_name is already "OldType.Method", rename via func_map
        for (auto& member : stmt.body) {
            if (member->kind == StmtKind::FUNCTION || member->kind == StmtKind::SUB) {
                auto mit = func_map.find(member->func_name);
                if (mit != func_map.end()) member->func_name = mit->second;
            }
        }
    }

    // Rename variable declarations + index assigns
    if (stmt.kind == StmtKind::LET || stmt.kind == StmtKind::DIM ||
        stmt.kind == StmtKind::ASSIGN || stmt.kind == StmtKind::INDEX_ASSIGN ||
        stmt.kind == StmtKind::FOR_LOOP || stmt.kind == StmtKind::FOR_EACH) {
        auto it = var_map.find(stmt.var_name);
        if (it != var_map.end()) stmt.var_name = it->second;
        else renamed_param_owner(stmt.var_name, var_map);
    }
    if (stmt.kind == StmtKind::INPUT && t_module_param_renames.count(stmt.var_name)) {
        auto it = var_map.find(stmt.var_name);
        if (it != var_map.end()) stmt.var_name = it->second;
    }
    if (!t_module_param_renames.empty() && stmt.x)
        for (auto& target : stmt.x->destruct_vars) {
            auto it = t_module_param_renames.count(target) ? var_map.find(target) : var_map.end();
            if (it != var_map.end()) target = it->second;
        }
    // FOR EACH k, v IN m keeps the first variable in `label`
    if (stmt.kind == StmtKind::FOR_EACH && !stmt.label.empty()) {
        auto it = var_map.find(stmt.label);
        if (it != var_map.end()) stmt.label = it->second;
    }

    // DIM x AS TypeName - when TypeName is a module-internal type name
    // referenced from within the same module's body, the rename pass
    // would otherwise leave the label unmangled and compile_dim wouldn't
    // recognise it (no entry in user_types under the bare name).
    if (stmt.kind == StmtKind::DIM && !stmt.label.empty()) {
        auto it = func_map.find(stmt.label);
        if (it != func_map.end()) stmt.label = it->second;
    }

    // Rename expressions
    if (stmt.expr) module_rename_expr(*stmt.expr, func_map, var_map);
    if (stmt.end_expr) module_rename_expr(*stmt.end_expr, func_map, var_map);
    if (stmt.step_expr) module_rename_expr(*stmt.step_expr, func_map, var_map);
    if (stmt.loop_cond) module_rename_expr(*stmt.loop_cond, func_map, var_map);
    for (auto& e : stmt.print_exprs) module_rename_expr(*e, func_map, var_map);
    for (auto& e : stmt.index_chain) module_rename_expr(*e, func_map, var_map);
    for (auto& e : stmt.ctor_args()) module_rename_expr(*e, func_map, var_map);

    // Rename in branches (IF/SWITCH).
    // SWITCH multi-case lives in `case_labels` (vector of (low, high)
    // expression pairs), separate from the `condition` slot used by IF
    // and single-value CASE. Without renaming those, `CASE AM_ABS` in a
    // module's SWITCH would keep the unqualified name while the DIM
    // gets namespaced to `__MOD__AM_ABS`, and the comparison silently
    // misses on every iteration.
    for (auto& br : stmt.branches) {
        if (br.condition) module_rename_expr(*br.condition, func_map, var_map);
        for (auto& lbl : br.case_labels) {
            if (lbl.first)  module_rename_expr(*lbl.first,  func_map, var_map);
            if (lbl.second) module_rename_expr(*lbl.second, func_map, var_map);
        }
        for (auto& s : br.body) module_rename_stmt(*s, func_map, var_map);
    }

    // Rename in body (FUNC/SUB/DO/FOR/TRY)
    for (auto& s : stmt.body) module_rename_stmt(*s, func_map, var_map);
    for (auto& s : stmt.catch_body()) module_rename_stmt(*s, func_map, var_map);
    for (auto& s : stmt.finally_body()) module_rename_stmt(*s, func_map, var_map);
    if (stmt.kind == StmtKind::FUNCTION || stmt.kind == StmtKind::SUB) {
        t_module_ref_params.clear();
        // A parameter the body calls through takes a name no FUNC or SUB
        // of the importing program can have, so the call means the
        // parameter on both backends.
        if (!t_module_called_params.empty() && t_module_param_renames.empty() && stmt.x) {
            std::unordered_map<std::string, std::string> renames;
            // A parameter named like a module keeps its name: `NAME.x` is
            // that module's function or variable there.
            auto owns_names = [&](const std::string& owner) {
                if (t_module_names.count(owner)) return true;
                auto begins = [&](const std::string& full) {
                    return full.size() > owner.size() && full[owner.size()] == '.' &&
                           full.compare(0, owner.size(), owner) == 0;
                };
                for (auto& f : func_map) if (begins(f.second)) return true;
                for (auto& v : var_map) if (begins(v.second)) return true;
                return false;
            };
            for (auto& p : stmt.x->params)
                if (t_module_called_params.count(p.name) && !owns_names(p.name)) {
                    renames[p.name] = "__arg__" + p.name;
                    t_module_param_renames.insert(p.name);
                    p.name = renames[p.name];
                }
            t_module_called_params.clear();
            static const std::unordered_map<std::string, std::string> no_funcs;
            for (auto& s : stmt.body) module_rename_stmt(*s, no_funcs, renames);
            t_module_param_renames.clear();
        }
        t_module_called_params.clear();
    }
}

// ── Postfix parsing ─────────────────────────────────────────────

ExprPtr Parser::parse_postfix(ExprPtr expr) {
    // Postfix chain: [idx], {key}, .field, .method(args)
    // Built in a loop like an operator chain, and bounded the same way.
    int depth = expr ? expr->chain_depth : 1;
    while (true) {
        if (++depth > MAX_CHAIN_DEPTH)
            throw std::runtime_error("Parse error at line " + std::to_string(current().line) +
                ": the expression chains more than " + std::to_string(MAX_CHAIN_DEPTH) +
                " accessors");
        // A ? in front of an accessor makes it optional. The same token
        // is the pipe placeholder, but that one stands where an
        // expression begins and this one stands after one, so position
        // tells them apart without either giving ground.
        bool optional = false;
        if (check(TokenType::PLACEHOLDER) &&
            (peek_at(1).type == TokenType::LBRACKET ||
             peek_at(1).type == TokenType::LBRACE ||
             peek_at(1).type == TokenType::DOT)) {
            advance();
            optional = true;
        }
        if (check(TokenType::LBRACKET) || check(TokenType::LBRACE)) {
            int ln = current().line;
            bool is_brace = check(TokenType::LBRACE);
            advance();
            auto idx = parse_expr();
            // Multi-dim read: C[a, b, c] → C[a][b][c]
            if (!is_brace && check(TokenType::COMMA)) {
                while (match(TokenType::COMMA)) {
                    expr = make_index(std::move(expr), std::move(idx), ln);
                    if (optional) { expr->optional = true; optional = false; }
                    idx = parse_expr();
                }
            }
            if (is_brace) expect(TokenType::RBRACE, "'}'");
            else expect(TokenType::RBRACKET, "']'");
            expr = make_index(std::move(expr), std::move(idx), ln);
            if (optional) expr->optional = true;
        }
        else if (check(TokenType::DOT)) {
            int ln = current().line;
            advance(); // .
            std::string field = advance().value; // accept any token as field
            // .method(args) → member access then call
            if (check(TokenType::LPAREN)) {
                // Guarding the lookup would still leave the call, and
                // calling an absent thing is not something ?. can answer.
                if (optional)
                    throw std::runtime_error("?. guards a field, not a method call - "
                        "'" + field + "' is called here, so test the object first");
                // First: get the member (creates the dispatch target)
                auto member = std::make_unique<Expr>();
                member->kind = ExprKind::MEMBER_ACCESS;
                member->str_val = field;
                member->left = std::move(expr);
                member->line = ln;
                // Then: call it with args
                advance(); // (
                std::vector<ExprPtr> args;
                if (!check(TokenType::RPAREN)) {
                    args.push_back(parse_expr());
                    while (match(TokenType::COMMA)) args.push_back(parse_expr());
                }
                expect(TokenType::RPAREN, "')'");
                // Create a CALL expression on the member result
                auto call = std::make_unique<Expr>();
                call->kind = ExprKind::CALL;
                call->func_name = "__METHOD__";
                call->left = std::move(member); // object.method
                call->args = std::move(args);
                call->line = ln;
                expr = std::move(call);
            } else {
                auto member = std::make_unique<Expr>();
                member->kind = ExprKind::MEMBER_ACCESS;
                member->str_val = field;
                member->left = std::move(expr);
                member->line = ln;
                member->optional = optional;
                expr = std::move(member);
            }
        }
        else break;
    }
    if (expr) expr->chain_depth = (std::max)(expr->chain_depth, depth);
    return expr;
}
