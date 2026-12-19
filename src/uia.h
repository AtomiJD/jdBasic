// uia.h - Windows UI Automation for the UIA.* builtins (build flag UIA).
// The elements under a window come back as text, one line per element;
// an element is addressed afterwards by the number its line starts with.
#pragma once
#ifdef JDB_USE_UIA

#include <cstdint>
#include <string>

namespace jdb_uia {

// What an action answers: carried out, not offered by the element, or
// still running in the other program when the wait ended.
constexpr int DONE = 1;
constexpr int REFUSED = 0;
constexpr int PENDING = -1;

// Fields of a line are separated by this byte.
constexpr char FIELD_SEP = '\x01';

// The control view under a window, depth first. One line per element:
// id, depth, role, name, value, states, x, y, width, height, automation
// id, class name. Ids count on over all dumps; an id of an older dump
// names nothing. When max_nodes cut the walk, a last line with id 0 and
// role "more" says so.
// Returns false and fills err when the window cannot be read.
bool dump(intptr_t hwnd, int max_depth, int max_nodes, std::string& out, std::string& err);

// The element at a screen point as one line with depth 0; out stays
// empty when there is none. Its id holds until the next call of at or
// dump.
bool at(int x, int y, std::string& out, std::string& err);

// Carries out an action on an element: invoke, toggle, select, expand,
// collapse, focus, scroll. state is DONE, REFUSED or PENDING.
// Returns false and fills err for an unknown id or action.
bool act(long long id, const std::string& action, int& state, std::string& err);

// Sets the value of an element as typing would. state is REFUSED when
// the element takes no value or is read-only.
bool set_value(long long id, const std::string& text, int& state, std::string& err);

// Releases every element the last dump holds.
void release_all();

} // namespace jdb_uia

class VM;
void register_uia_builtins(VM& vm);

#endif // JDB_USE_UIA
