#pragma once
// Names a program reads or assigns without declaring them anywhere. Shared by
// --lint, which lists them, and by the compiler, which rejects them in a file
// that says OPTION "EXPLICIT". Scopes are flat: a name counts as declared when
// any DIM, LET, parameter, loop variable, lambda parameter, TYPE, ENUM, FUNC or
// SUB in the program introduces it.

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "ast.h"
#include "jdb_stack.h"

// The walks below recurse once per tree level; a tree deeper than the stack
// allows ends in an error instead of a stack overflow.
inline void undeclared_check_depth(const Expr* e) {
    if (jdb_stack::low())
        throw std::runtime_error("Line " + std::to_string(e->line) +
                                 ": the expression nests too deeply");
}

struct UndeclaredRef {
    std::string name;
    int line;
    std::string file;
};

// The files whose OPTION statements leave EXPLICIT switched on.
inline std::set<std::string> explicit_option_files(const std::vector<StmtPtr>& ast) {
    std::set<std::string> files;
    for (auto& s : ast) {
        if (!s || s->kind != StmtKind::OPTION_STMT || !s->expr ||
            s->expr->kind != ExprKind::LITERAL_STRING) continue;
        std::string opt = s->expr->str_val;
        std::transform(opt.begin(), opt.end(), opt.begin(), ::toupper);
        if (opt == "EXPLICIT") files.insert(s->source_file());
        else if (opt == "EXPLICITOFF" || opt == "NOEXPLICIT") files.erase(s->source_file());
    }
    return files;
}

inline std::vector<UndeclaredRef> find_undeclared(
        const std::vector<StmtPtr>& ast,
        const std::function<bool(const std::string&)>& is_builtin,
        std::vector<std::string>* defined_funcs = nullptr) {
    std::set<std::string> declared;
    for (const char* k : {"MATH.PI", "MATH.E", "TRUE", "FALSE", "NULL", "NONE", "VBNEWLINE",
                          "NOTHING", "ERR", "ERL", "ERRMSG$", "STACK$", "THIS"})
        declared.insert(k);

    std::function<void(const Expr*)> collect_expr = [&](const Expr* e) {
        if (!e) return;
        undeclared_check_depth(e);
        if (e->kind == ExprKind::LAMBDA_EXPR) {
            for (auto& p : e->lambda_params) declared.insert(p);
            for (auto& c : e->lambda_captures) declared.insert(c);
        }
        collect_expr(e->left.get());
        collect_expr(e->right.get());
        for (auto& a : e->args) collect_expr(a.get());
    };
    std::function<void(const std::vector<StmtPtr>&)> collect = [&](const std::vector<StmtPtr>& stmts) {
        for (auto& s : stmts) {
            if (!s) continue;
            switch (s->kind) {
                case StmtKind::LET:
                case StmtKind::DIM:
                case StmtKind::REACT_ASSIGN:
                    declared.insert(s->var_name);
                    break;
                case StmtKind::SUB:
                case StmtKind::FUNCTION:
                    declared.insert(s->func_name);
                    if (defined_funcs) defined_funcs->push_back(s->func_name);
                    for (auto& p : s->params()) declared.insert(p.name);
                    break;
                case StmtKind::FOR_LOOP:
                    declared.insert(s->var_name);
                    break;
                case StmtKind::FOR_EACH:
                    declared.insert(s->var_name);
                    if (!s->label.empty()) declared.insert(s->label);
                    break;
                case StmtKind::DESTRUCTURE:
                    for (auto& v : s->destruct_vars()) declared.insert(v);
                    break;
                case StmtKind::TYPE_DECL:
                    declared.insert(s->func_name);
                    break;
                case StmtKind::ENUM_DECL:
                    declared.insert(s->func_name);
                    for (auto& m : s->enum_members()) declared.insert(m.first);
                    break;
                default: break;
            }
            collect_expr(s->expr.get());
            for (auto& pe : s->print_exprs) collect_expr(pe.get());
            for (auto& br : s->branches) collect_expr(br.condition.get());
            collect(s->body);
            collect(s->catch_body());
            collect(s->finally_body());
            for (auto& br : s->branches) collect(br.body);
        }
    };
    collect(ast);

    auto known = [&](const std::string& n) {
        auto dot = n.find('.');
        std::string head = dot == std::string::npos ? n : n.substr(0, dot);
        return declared.count(head) || declared.count(n) || is_builtin(n) || is_builtin(head);
    };

    std::vector<UndeclaredRef> out;
    std::string file;
    std::function<void(const Expr*)> walk_expr = [&](const Expr* e) {
        if (!e) return;
        undeclared_check_depth(e);
        if (e->kind == ExprKind::VARIABLE && !e->str_val.empty() && !known(e->str_val))
            out.push_back({e->str_val, e->line, file});
        walk_expr(e->left.get());
        walk_expr(e->right.get());
        for (auto& a : e->args) walk_expr(a.get());
    };
    std::function<void(const std::vector<StmtPtr>&)> walk = [&](const std::vector<StmtPtr>& stmts) {
        for (auto& s : stmts) {
            if (!s) continue;
            file = s->source_file();
            if ((s->kind == StmtKind::ASSIGN || s->kind == StmtKind::INDEX_ASSIGN) &&
                !s->var_name.empty() && !known(s->var_name))
                out.push_back({s->var_name, s->line, file});
            walk_expr(s->expr.get());
            for (auto& pe : s->print_exprs) walk_expr(pe.get());
            for (auto& ix : s->index_chain) walk_expr(ix.get());
            walk_expr(s->loop_cond.get());
            walk_expr(s->end_expr.get());
            walk_expr(s->step_expr.get());
            for (auto& br : s->branches) walk_expr(br.condition.get());
            walk(s->body);
            walk(s->catch_body());
            walk(s->finally_body());
            for (auto& br : s->branches) walk(br.body);
        }
    };
    walk(ast);
    return out;
}

// Variables, parameters and loop variables whose name is also a builtin's.
// The program still runs - the name shadows nothing the reader can see - but
// a statement-shaped builtin (CD, for one) swallows the line that indexes
// such a variable, and the error that comes back names the index rather than
// the name. The caller decides what counts as a builtin name.
inline std::vector<UndeclaredRef> find_builtin_shadows(
        const std::vector<StmtPtr>& ast,
        const std::function<bool(const std::string&)>& is_builtin_name) {
    std::vector<UndeclaredRef> out;
    std::set<std::string> seen;
    auto note = [&](const std::string& n, int line, const std::string& file) {
        if (n.empty() || !is_builtin_name(n)) return;
        std::string up = n;
        std::transform(up.begin(), up.end(), up.begin(), ::toupper);
        if (!seen.insert(file + "|" + up).second) return;
        out.push_back({ n, line, file });
    };
    std::function<void(const Expr*, int, const std::string&)> walk_expr =
            [&](const Expr* e, int line, const std::string& file) {
        if (!e) return;
        undeclared_check_depth(e);
        if (e->kind == ExprKind::LAMBDA_EXPR)
            for (auto& p : e->lambda_params) note(p, line, file);
        walk_expr(e->left.get(), line, file);
        walk_expr(e->right.get(), line, file);
        for (auto& a : e->args) walk_expr(a.get(), line, file);
    };
    std::function<void(const std::vector<StmtPtr>&)> walk =
            [&](const std::vector<StmtPtr>& stmts) {
        for (auto& s : stmts) {
            if (!s) continue;
            switch (s->kind) {
                case StmtKind::LET:
                case StmtKind::DIM:
                case StmtKind::REACT_ASSIGN:
                case StmtKind::FOR_LOOP:
                    note(s->var_name, s->line, s->source_file());
                    break;
                case StmtKind::FOR_EACH:
                    note(s->var_name, s->line, s->source_file());
                    note(s->label, s->line, s->source_file());
                    break;
                case StmtKind::DESTRUCTURE:
                    for (auto& v : s->destruct_vars()) note(v, s->line, s->source_file());
                    break;
                case StmtKind::SUB:
                case StmtKind::FUNCTION:
                    for (auto& p : s->params()) note(p.name, s->line, s->source_file());
                    break;
                default: break;
            }
            walk_expr(s->expr.get(), s->line, s->source_file());
            for (auto& pe : s->print_exprs) walk_expr(pe.get(), s->line, s->source_file());
            walk(s->body);
            walk(s->catch_body());
            walk(s->finally_body());
            for (auto& br : s->branches) walk(br.body);
        }
    };
    walk(ast);
    return out;
}

// A builtin whose answer the compiler cannot foresee, used where that answer's
// kind decides something. builtin_sigs.h records the kind of every builtin
// whose body answers exactly one; what is left over answers more than one, and
// the native compiler has to pick without knowing. It picks a number. Reported
// by --lint and printed by -c, so the choice is the author's: convert the
// result, or let the error TRY catches say the value did not fit.
//
// A result handed straight to a conversion or a kind test counts as handled,
// and a call whose result is thrown away decides nothing.
// Handlers named by a string where they take a funcref: ON_GET(path$,
// "Name") instead of ON_GET(path$, Name@), and ON "event" CALL Name. The
// string still works; the funcref is the form that says what it is.
inline std::vector<UndeclaredRef> find_string_handlers(const std::vector<StmtPtr>& ast) {
    static const std::map<std::string, size_t> handler_arg = {
        {"HTTP.SERVER.ON_GET", 1}, {"HTTP.SERVER.ON_POST", 1}, {"HTTP.SERVER.ON_NOTFOUND", 0},
        {"NODE.SERVE", 1}, {"TUI.ON", 1}, {"__EVENT_ON", 1},
    };
    std::vector<UndeclaredRef> out;
    std::function<void(const Expr*, int, const std::string&)> walk_expr =
            [&](const Expr* e, int line, const std::string& file) {
        if (!e) return;
        undeclared_check_depth(e);
        if (e->kind == ExprKind::CALL) {
            std::string up = e->func_name;
            std::transform(up.begin(), up.end(), up.begin(), ::toupper);
            auto it = handler_arg.find(up);
            if (it != handler_arg.end() && it->second < e->args.size()) {
                const Expr* a = e->args[it->second].get();
                if (a && a->kind == ExprKind::LITERAL_STRING && !a->is_funcref_lit && !a->str_val.empty())
                    out.push_back({ (up == "__EVENT_ON" ? "CALL " : "") + a->str_val, line, file });
            }
        }
        walk_expr(e->left.get(), line, file);
        walk_expr(e->right.get(), line, file);
        for (auto& a : e->args) walk_expr(a.get(), line, file);
    };
    std::function<void(const std::vector<StmtPtr>&)> walk =
            [&](const std::vector<StmtPtr>& stmts) {
        for (auto& s : stmts) {
            if (!s) continue;
            walk_expr(s->expr.get(), s->line, s->source_file());
            for (auto& pe : s->print_exprs) walk_expr(pe.get(), s->line, s->source_file());
            walk(s->body);
            walk(s->catch_body());
            walk(s->finally_body());
            for (auto& br : s->branches) walk(br.body);
        }
    };
    walk(ast);
    return out;
}

inline std::vector<UndeclaredRef> find_unforeseeable_results(
        const std::vector<StmtPtr>& ast,
        const std::function<bool(const std::string&)>& kind_unrecorded) {
    std::vector<UndeclaredRef> out;
    std::set<std::string> seen;
    static const std::set<std::string> handles_any_kind = {
        "CBOOL", "CDBL", "CINT", "CLNG", "CSNG", "CSTR", "CSTR$", "ISARR",
        "ISBOOL", "ISMAP", "ISNONE", "ISNULL", "ISNUM", "ISSTR", "STR$",
        "TONUM", "TOSTR", "TOSTR$", "TYPEOF", "VAL"
    };
    auto upper_of = [](const std::string& s) {
        std::string up = s;
        std::transform(up.begin(), up.end(), up.begin(), ::toupper);
        return up;
    };
    auto note = [&](const std::string& n, int line, const std::string& file) {
        // A trailing dollar names the kind, whatever the table records, and a
        // double underscore is the parser's own desugaring, not the author's.
        if (n.empty() || n.back() == '$') return;
        if (n.size() >= 2 && n[0] == '_' && n[1] == '_') return;
        std::string up = upper_of(n);
        if (!kind_unrecorded(up)) return;
        if (!seen.insert(up + "@" + file + ":" + std::to_string(line)).second) return;
        out.push_back({ n, line, file });
    };
    std::function<void(const Expr*, int, const std::string&, bool)> walk_expr =
            [&](const Expr* e, int line, const std::string& file, bool value_pos) {
        if (!e) return;
        undeclared_check_depth(e);
        if (e->kind == ExprKind::CALL) {
            if (value_pos) note(e->func_name, line, file);
            bool args_handled = handles_any_kind.count(upper_of(e->func_name)) != 0;
            for (auto& a : e->args) walk_expr(a.get(), line, file, !args_handled);
            walk_expr(e->left.get(), line, file, true);
            walk_expr(e->right.get(), line, file, true);
            return;
        }
        walk_expr(e->left.get(), line, file, true);
        walk_expr(e->right.get(), line, file, true);
        for (auto& a : e->args) walk_expr(a.get(), line, file, true);
    };
    std::function<void(const std::vector<StmtPtr>&)> walk =
            [&](const std::vector<StmtPtr>& stmts) {
        for (auto& s : stmts) {
            if (!s) continue;
            // A bare call is a procedure call: nothing reads the answer.
            bool reads_answer = s->kind != StmtKind::EXPR_STMT;
            walk_expr(s->expr.get(), s->line, s->source_file(), reads_answer);
            for (auto& pe : s->print_exprs) walk_expr(pe.get(), s->line, s->source_file(), true);
            walk(s->body);
            walk(s->catch_body());
            walk(s->finally_body());
            for (auto& br : s->branches) walk(br.body);
        }
    };
    walk(ast);
    return out;
}

// Index reads of a name the program declares only as a text. A text has no
// cells, so -c refuses `word[i]` and points to MID$. Scopes are flat, as
// above: a name counts as a text when every DIM and every parameter of that
// name says AS STRING without dimensions, and nothing else (LET, CONST, a
// loop variable, a lambda parameter, a destructuring target) introduces it.
// A text key in quotes, `word["k"]`, is left to the run.
inline std::vector<UndeclaredRef> find_text_index_reads(const std::vector<StmtPtr>& ast) {
    std::set<std::string> text;
    std::set<std::string> other;
    std::function<void(const Expr*)> collect_expr = [&](const Expr* e) {
        if (!e) return;
        undeclared_check_depth(e);
        if (e->kind == ExprKind::LAMBDA_EXPR) {
            for (auto& p : e->lambda_params) other.insert(p);
            for (auto& c : e->lambda_captures) other.insert(c);
        }
        collect_expr(e->left.get());
        collect_expr(e->right.get());
        for (auto& a : e->args) collect_expr(a.get());
    };
    std::function<void(const std::vector<StmtPtr>&)> collect = [&](const std::vector<StmtPtr>& stmts) {
        for (auto& s : stmts) {
            if (!s) continue;
            switch (s->kind) {
                case StmtKind::DIM: {
                    std::string type_name = s->label;
                    std::transform(type_name.begin(), type_name.end(), type_name.begin(), ::toupper);
                    bool is_text = s->var_type == VarType::STRING && s->elem_type == VarType::NONE &&
                                   !s->declares_variant && !s->exported_date && type_name != "DATE";
                    (is_text ? text : other).insert(s->var_name);
                    break;
                }
                case StmtKind::LET:
                case StmtKind::REACT_ASSIGN:
                case StmtKind::FOR_LOOP:
                    other.insert(s->var_name);
                    break;
                case StmtKind::FOR_EACH:
                    other.insert(s->var_name);
                    if (!s->label.empty()) other.insert(s->label);
                    break;
                case StmtKind::DESTRUCTURE:
                    for (auto& v : s->destruct_vars()) other.insert(v);
                    break;
                case StmtKind::SUB:
                case StmtKind::FUNCTION:
                    for (auto& p : s->params()) {
                        bool is_text = p.type == VarType::STRING && !p.as_date && !p.as_variant;
                        (is_text ? text : other).insert(p.name);
                    }
                    break;
                default: break;
            }
            collect_expr(s->expr.get());
            for (auto& pe : s->print_exprs) collect_expr(pe.get());
            for (auto& ix : s->index_chain) collect_expr(ix.get());
            collect_expr(s->loop_cond.get());
            collect_expr(s->end_expr.get());
            collect_expr(s->step_expr.get());
            for (auto& br : s->branches) collect_expr(br.condition.get());
            collect(s->body);
            collect(s->catch_body());
            collect(s->finally_body());
            for (auto& br : s->branches) collect(br.body);
        }
    };
    collect(ast);

    std::vector<UndeclaredRef> out;
    std::string file;
    std::function<void(const Expr*)> walk_expr = [&](const Expr* e) {
        if (!e) return;
        undeclared_check_depth(e);
        if (e->kind == ExprKind::INDEX && e->left && e->left->kind == ExprKind::VARIABLE &&
            e->right && e->right->kind != ExprKind::LITERAL_STRING &&
            text.count(e->left->str_val) && !other.count(e->left->str_val))
            out.push_back({e->left->str_val, e->line, file});
        walk_expr(e->left.get());
        walk_expr(e->right.get());
        for (auto& a : e->args) walk_expr(a.get());
    };
    std::function<void(const std::vector<StmtPtr>&)> walk = [&](const std::vector<StmtPtr>& stmts) {
        for (auto& s : stmts) {
            if (!s) continue;
            file = s->source_file();
            walk_expr(s->expr.get());
            for (auto& pe : s->print_exprs) walk_expr(pe.get());
            for (auto& ix : s->index_chain) walk_expr(ix.get());
            walk_expr(s->loop_cond.get());
            walk_expr(s->end_expr.get());
            walk_expr(s->step_expr.get());
            for (auto& br : s->branches) {
                walk_expr(br.condition.get());
                for (auto& cl : br.case_labels) {
                    walk_expr(cl.first.get());
                    walk_expr(cl.second.get());
                }
            }
            walk(s->body);
            walk(s->catch_body());
            walk(s->finally_body());
            for (auto& br : s->branches) walk(br.body);
        }
    };
    walk(ast);
    return out;
}
