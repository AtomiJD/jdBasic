#pragma once
// Types that hold each other as members.

#include "ast.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

struct UdtMemberCycle {
    int line = 0;          // of the TYPE the cycle was found from; 0: none
    std::string message;
    const Stmt* type_decl = nullptr;
};

// A new instance constructs its members of other types, so a chain of such
// members that comes back to its first type never ends. A member of the
// type's own kind starts empty and is no link of a chain.
inline UdtMemberCycle find_udt_member_cycle(const std::vector<StmtPtr>& program) {
    std::unordered_map<std::string, const Stmt*> types;
    std::vector<const Stmt*> order;
    // A TYPE may stand inside a block.
    std::function<void(const Stmt&)> collect = [&](const Stmt& s) {
        if (s.kind == StmtKind::TYPE_DECL) {
            if (types.emplace(s.func_name, &s).second) order.push_back(&s);
            return;
        }
        if (s.kind == StmtKind::FUNCTION || s.kind == StmtKind::SUB) return;
        for (auto& b : s.body) if (b) collect(*b);
        for (auto& br : s.branches) for (auto& b : br.body) if (b) collect(*b);
        for (auto& b : s.catch_body()) if (b) collect(*b);
        for (auto& b : s.finally_body()) if (b) collect(*b);
    };
    for (auto& s : program) if (s) collect(*s);

    std::unordered_map<std::string, int> state;  // 1: on the path, 2: done
    std::vector<std::string> path;                // "A.b AS B" per step
    UdtMemberCycle found;
    // No program constructs members this many types deep; the walk stops
    // there with an error of its own.
    const size_t max_depth = 500;
    std::function<bool(const Stmt&)> visit = [&](const Stmt& t) -> bool {
        state[t.func_name] = 1;
        if (path.size() >= max_depth) {
            found.line = t.line;
            found.type_decl = &t;
            found.message = "TYPE " + t.func_name + " sits more than " + std::to_string(max_depth) +
                " types deep in a chain of members";
            return true;
        }
        for (auto& mem : t.type_members()) {
            if (mem.type != VarType::OBJECT || mem.type_name.empty() || mem.type_name == t.func_name) continue;
            auto it = types.find(mem.type_name);
            if (it == types.end()) continue;
            path.push_back(t.func_name + "." + mem.name + " AS " + mem.type_name);
            int st = state[mem.type_name];
            if (st == 1) {
                // The cycle starts where the path first names this type.
                size_t from = 0;
                for (size_t i = 0; i < path.size(); i++)
                    if (path[i].compare(0, mem.type_name.size() + 1, mem.type_name + ".") == 0) { from = i; break; }
                std::string chain;
                for (size_t i = from; i < path.size(); i++) chain += (chain.empty() ? "" : ", ") + path[i];
                found.line = it->second->line;
                found.type_decl = it->second;
                found.message = "TYPE " + mem.type_name + " holds itself through its members (" + chain +
                    "): a new instance would construct them without end. Declare one of them AS VARIANT and set it in INIT";
                return true;
            }
            if (st == 0 && visit(*it->second)) return true;
            path.pop_back();
        }
        state[t.func_name] = 2;
        return false;
    };
    for (const Stmt* t : order)
        if (state[t->func_name] == 0 && visit(*t)) break;
    return found;
}
