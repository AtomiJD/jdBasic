// uia.cpp - Windows UI Automation for the UIA.* builtins (build flag UIA).
#ifdef JDB_USE_UIA

#include "uia.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

#include <chrono>
#include <climits>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <stdexcept>
#include <vector>

void install_seh_translator_for_this_thread();

namespace jdb_uia {

namespace {

IUIAutomation* g_automation = nullptr;
IUIAutomationCacheRequest* g_cache = nullptr;
IUIAutomationTreeWalker* g_walker = nullptr;
// The same properties for a whole control view subtree in one call.
IUIAutomationCacheRequest* g_tree_cache = nullptr;
// One caller at a time: compiled ASYNC FUNCs reach the builtins from
// threads of their own.
std::mutex g_mx;
std::vector<IUIAutomationElement*> g_elements;
// Ids count on over all dumps, so an id of an older dump names nothing.
long long g_first_id = 1;
long long g_next_id = 1;
IUIAutomationElement* g_point_element = nullptr;
long long g_point_id = 0;

// How long one action may take before the call returns without it; a
// button whose handler opens a modal dialog does not answer until the
// dialog is closed.
constexpr int ACTION_WAIT_MS = 1500;
// Bounds of one dump, whatever the caller asks for.
constexpr int MAX_DEPTH = 256;
constexpr int MAX_NODES = 100000;
constexpr int DUMP_WAIT_MS = 20000;
// Characters read of a name or value, and of an automation id or class name.
constexpr int TEXT_CHARS = 2000;
constexpr int SHORT_CHARS = 200;

std::string hr_text(const char* what, HRESULT hr) {
    char buf[96];
    snprintf(buf, sizeof(buf), "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
    return buf;
}

std::string to_utf8(const wchar_t* w, int len) {
    if (!w || len <= 0) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, len, out.data(), n, nullptr, nullptr);
    return out;
}

std::string bstr_utf8(BSTR b, int max_chars) {
    if (!b) return {};
    UINT len = SysStringLen(b);
    return to_utf8(b, len > static_cast<UINT>(max_chars) ? max_chars : static_cast<int>(len));
}

// A field must not carry the separator, a line end or another control
// character, C1 controls and the Unicode line separators included.
std::string clean_field(std::string s, size_t max_len = 2000) {
    if (s.size() > max_len) {
        size_t cut = max_len;
        while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
        s.resize(cut);
    }
    for (char& c : s) {
        unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F) c = ' ';
    }
    for (size_t i = 0; i + 1 < s.size(); ++i) {
        unsigned char a = static_cast<unsigned char>(s[i]);
        unsigned char b = static_cast<unsigned char>(s[i + 1]);
        if (a == 0xC2 && b >= 0x80 && b <= 0x9F) {
            s[i] = s[i + 1] = ' ';
        } else if (a == 0xE2 && b == 0x80 && i + 2 < s.size()) {
            unsigned char c3 = static_cast<unsigned char>(s[i + 2]);
            if (c3 == 0xA8 || c3 == 0xA9) s[i] = s[i + 1] = s[i + 2] = ' ';
        }
    }
    return s;
}

const char* role_name(CONTROLTYPEID type) {
    switch (type) {
        case UIA_ButtonControlTypeId:       return "button";
        case UIA_CalendarControlTypeId:     return "calendar";
        case UIA_CheckBoxControlTypeId:     return "checkbox";
        case UIA_ComboBoxControlTypeId:     return "combobox";
        case UIA_EditControlTypeId:         return "textbox";
        case UIA_HyperlinkControlTypeId:    return "link";
        case UIA_ImageControlTypeId:        return "image";
        case UIA_ListItemControlTypeId:     return "item";
        case UIA_ListControlTypeId:         return "list";
        case UIA_MenuControlTypeId:         return "menu";
        case UIA_MenuBarControlTypeId:      return "menubar";
        case UIA_MenuItemControlTypeId:     return "menuitem";
        case UIA_ProgressBarControlTypeId:  return "progressbar";
        case UIA_RadioButtonControlTypeId:  return "radio";
        case UIA_ScrollBarControlTypeId:    return "scrollbar";
        case UIA_SliderControlTypeId:       return "slider";
        case UIA_SpinnerControlTypeId:      return "spinner";
        case UIA_StatusBarControlTypeId:    return "statusbar";
        case UIA_TabControlTypeId:          return "tab";
        case UIA_TabItemControlTypeId:      return "tabitem";
        case UIA_TextControlTypeId:         return "text";
        case UIA_ToolBarControlTypeId:      return "toolbar";
        case UIA_ToolTipControlTypeId:      return "tooltip";
        case UIA_TreeControlTypeId:         return "tree";
        case UIA_TreeItemControlTypeId:     return "treeitem";
        case UIA_CustomControlTypeId:       return "custom";
        case UIA_GroupControlTypeId:        return "group";
        case UIA_ThumbControlTypeId:        return "thumb";
        case UIA_DataGridControlTypeId:     return "grid";
        case UIA_DataItemControlTypeId:     return "cell";
        case UIA_DocumentControlTypeId:     return "document";
        case UIA_SplitButtonControlTypeId:  return "splitbutton";
        case UIA_WindowControlTypeId:       return "window";
        case UIA_PaneControlTypeId:         return "pane";
        case UIA_HeaderControlTypeId:       return "header";
        case UIA_HeaderItemControlTypeId:   return "headeritem";
        case UIA_TableControlTypeId:        return "table";
        case UIA_TitleBarControlTypeId:     return "titlebar";
        case UIA_SeparatorControlTypeId:    return "separator";
        default:                            return "element";
    }
}

bool ensure(std::string& err) {
    thread_local bool com_ready = false;
    if (!com_ready) {
        HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(init) && init != RPC_E_CHANGED_MODE) {
            err = hr_text("CoInitializeEx", init);
            return false;
        }
        com_ready = true;
    }
    if (g_automation) return true;
    HRESULT hr = S_OK;
    hr = CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                          IID_IUIAutomation, reinterpret_cast<void**>(&g_automation));
    if (FAILED(hr) || !g_automation) {
        hr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                              IID_IUIAutomation, reinterpret_cast<void**>(&g_automation));
    }
    if (FAILED(hr) || !g_automation) {
        g_automation = nullptr;
        err = hr_text("UI Automation", hr);
        return false;
    }
    // A program that hangs must not hold the caller.
    IUIAutomation2* two = nullptr;
    if (SUCCEEDED(g_automation->QueryInterface(IID_IUIAutomation2, reinterpret_cast<void**>(&two))) && two) {
        two->put_ConnectionTimeout(3000);
        two->put_TransactionTimeout(5000);
        two->Release();
    }
    hr = g_automation->CreateCacheRequest(&g_cache);
    if (FAILED(hr) || !g_cache) {
        err = hr_text("CreateCacheRequest", hr);
        g_automation->Release();
        g_automation = nullptr;
        return false;
    }
    static const PROPERTYID props[] = {
        UIA_ControlTypePropertyId, UIA_NamePropertyId, UIA_AutomationIdPropertyId,
        UIA_ClassNamePropertyId, UIA_BoundingRectanglePropertyId, UIA_IsEnabledPropertyId,
        UIA_IsOffscreenPropertyId, UIA_IsPasswordPropertyId, UIA_HasKeyboardFocusPropertyId,
        UIA_ValueValuePropertyId, UIA_ValueIsReadOnlyPropertyId, UIA_IsValuePatternAvailablePropertyId,
        UIA_ToggleToggleStatePropertyId, UIA_IsTogglePatternAvailablePropertyId,
        UIA_SelectionItemIsSelectedPropertyId, UIA_IsSelectionItemPatternAvailablePropertyId,
        UIA_ExpandCollapseExpandCollapseStatePropertyId, UIA_IsExpandCollapsePatternAvailablePropertyId,
        UIA_LegacyIAccessibleValuePropertyId,
    };
    for (PROPERTYID p : props) g_cache->AddProperty(p);
    g_cache->put_TreeScope(TreeScope_Element);
    g_cache->put_AutomationElementMode(AutomationElementMode_Full);
    IUIAutomationCondition* control_view = nullptr;
    if (SUCCEEDED(g_automation->CreateCacheRequest(&g_tree_cache)) && g_tree_cache &&
        SUCCEEDED(g_automation->get_ControlViewCondition(&control_view)) && control_view) {
        for (PROPERTYID p : props) g_tree_cache->AddProperty(p);
        g_tree_cache->put_TreeScope(TreeScope_Subtree);
        g_tree_cache->put_TreeFilter(control_view);
        g_tree_cache->put_AutomationElementMode(AutomationElementMode_Full);
    } else if (g_tree_cache) {
        g_tree_cache->Release();
        g_tree_cache = nullptr;
    }
    if (control_view) control_view->Release();
    hr = g_automation->get_ControlViewWalker(&g_walker);
    if (FAILED(hr) || !g_walker) {
        err = hr_text("the control view", hr);
        if (g_tree_cache) g_tree_cache->Release();
        g_tree_cache = nullptr;
        g_cache->Release();
        g_cache = nullptr;
        g_automation->Release();
        g_automation = nullptr;
        return false;
    }
    return true;
}

VARIANT cached(IUIAutomationElement* el, PROPERTYID prop) {
    VARIANT v;
    VariantInit(&v);
    if (FAILED(el->GetCachedPropertyValue(prop, &v))) VariantInit(&v);
    return v;
}

bool cached_bool(IUIAutomationElement* el, PROPERTYID prop) {
    VARIANT v = cached(el, prop);
    bool out = v.vt == VT_BOOL && v.boolVal != VARIANT_FALSE;
    VariantClear(&v);
    return out;
}

int cached_int(IUIAutomationElement* el, PROPERTYID prop, int fallback) {
    VARIANT v = cached(el, prop);
    int out = v.vt == VT_I4 ? v.lVal : fallback;
    VariantClear(&v);
    return out;
}

std::string cached_text(IUIAutomationElement* el, PROPERTYID prop, int max_chars = TEXT_CHARS) {
    VARIANT v = cached(el, prop);
    std::string out = v.vt == VT_BSTR ? bstr_utf8(v.bstrVal, max_chars) : std::string();
    VariantClear(&v);
    return out;
}

// One line for an element whose properties are cached, under the id given.
// window_states are states of the window itself, put before the others.
std::string line_of(IUIAutomationElement* el, int depth, long long id, const std::string& window_states = std::string()) {
    CONTROLTYPEID type = cached_int(el, UIA_ControlTypePropertyId, 0);
    // Anything but a plain "no" counts as a password field.
    VARIANT is_password = cached(el, UIA_IsPasswordPropertyId);
    bool password = !(is_password.vt == VT_BOOL && is_password.boolVal == VARIANT_FALSE);
    VariantClear(&is_password);
    std::string value;
    if (!password) {
        if (cached_bool(el, UIA_IsValuePatternAvailablePropertyId)) value = cached_text(el, UIA_ValueValuePropertyId);
        if (value.empty()) value = cached_text(el, UIA_LegacyIAccessibleValuePropertyId);
    }

    std::string states = window_states;
    auto add_state = [&states](const char* s) {
        if (!states.empty()) states += ' ';
        states += s;
    };
    if (!cached_bool(el, UIA_IsEnabledPropertyId)) add_state("disabled");
    if (cached_bool(el, UIA_IsTogglePatternAvailablePropertyId)) {
        int t = cached_int(el, UIA_ToggleToggleStatePropertyId, -1);
        if (t == ToggleState_On) add_state("checked");
        else if (t == ToggleState_Off) add_state("unchecked");
        else if (t == ToggleState_Indeterminate) add_state("checked=mixed");
    }
    if (cached_bool(el, UIA_IsSelectionItemPatternAvailablePropertyId) &&
        cached_bool(el, UIA_SelectionItemIsSelectedPropertyId)) add_state("selected");
    if (cached_bool(el, UIA_IsExpandCollapsePatternAvailablePropertyId)) {
        int e = cached_int(el, UIA_ExpandCollapseExpandCollapseStatePropertyId, -1);
        if (e == ExpandCollapseState_Expanded || e == ExpandCollapseState_PartiallyExpanded) add_state("expanded");
        else if (e == ExpandCollapseState_Collapsed) add_state("collapsed");
    }
    if (cached_bool(el, UIA_IsValuePatternAvailablePropertyId) &&
        cached_bool(el, UIA_ValueIsReadOnlyPropertyId) && type == UIA_EditControlTypeId) add_state("readonly");
    if (password) add_state("password");
    if (cached_bool(el, UIA_HasKeyboardFocusPropertyId)) add_state("focused");
    if (cached_bool(el, UIA_IsOffscreenPropertyId)) add_state("offscreen");

    long x = 0, y = 0, w = 0, h = 0;
    RECT rc{};
    if (SUCCEEDED(el->get_CachedBoundingRectangle(&rc))) {
        x = rc.left;
        y = rc.top;
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
    }

    std::string out = std::to_string(id);
    auto field = [&out](const std::string& s) {
        out += FIELD_SEP;
        out += s;
    };
    field(std::to_string(depth));
    field(role_name(type));
    field(clean_field(cached_text(el, UIA_NamePropertyId)));
    field(clean_field(value));
    field(states);
    field(std::to_string(x));
    field(std::to_string(y));
    field(std::to_string(w));
    field(std::to_string(h));
    field(clean_field(cached_text(el, UIA_AutomationIdPropertyId, SHORT_CHARS), 200));
    field(clean_field(cached_text(el, UIA_ClassNamePropertyId, SHORT_CHARS), 200));
    return out;
}

struct Walk {
    int max_depth;
    int max_nodes;
    int nodes = 0;
    bool cut = false;
    std::string root_states;
    std::chrono::steady_clock::time_point deadline;
    std::string out;
};

// Walks a subtree that was fetched whole: the children come from the cache.
void walk_cached(IUIAutomationElement* el, int depth, Walk& w) {
    if (w.nodes >= w.max_nodes) {
        w.cut = true;
        return;
    }
    ++w.nodes;
    if (!w.out.empty()) w.out += '\n';
    el->AddRef();
    g_elements.push_back(el);
    w.out += line_of(el, depth, g_next_id++, depth == 0 ? w.root_states : std::string());
    if (depth >= w.max_depth) return;

    IUIAutomationElementArray* kids = nullptr;
    if (FAILED(el->GetCachedChildren(&kids)) || !kids) return;
    int n = 0;
    kids->get_Length(&n);
    for (int i = 0; i < n && !w.cut; ++i) {
        IUIAutomationElement* kid = nullptr;
        if (SUCCEEDED(kids->GetElement(i, &kid)) && kid) {
            walk_cached(kid, depth + 1, w);
            kid->Release();
        }
    }
    kids->Release();
}

void walk(IUIAutomationElement* el, int depth, Walk& w) {
    if (w.nodes >= w.max_nodes || std::chrono::steady_clock::now() >= w.deadline) {
        w.cut = true;
        return;
    }
    ++w.nodes;
    if (!w.out.empty()) w.out += '\n';
    el->AddRef();
    g_elements.push_back(el);
    w.out += line_of(el, depth, g_next_id++, depth == 0 ? w.root_states : std::string());
    if (depth >= w.max_depth) return;

    IUIAutomationElement* kid = nullptr;
    if (FAILED(g_walker->GetFirstChildElementBuildCache(el, g_cache, &kid))) return;
    while (kid) {
        walk(kid, depth + 1, w);
        IUIAutomationElement* next = nullptr;
        if (w.cut || FAILED(g_walker->GetNextSiblingElementBuildCache(kid, g_cache, &next))) next = nullptr;
        kid->Release();
        kid = next;
    }
}

IUIAutomationElement* element_of(long long id, std::string& err) {
    if (id == g_point_id && g_point_element) return g_point_element;
    if (id >= g_first_id && id < g_first_id + static_cast<long long>(g_elements.size())) {
        return g_elements[static_cast<size_t>(id - g_first_id)];
    }
    if (id >= 1 && id < g_next_id) err = "element " + std::to_string(id) + " is from an older dump";
    else err = "no element " + std::to_string(id);
    return nullptr;
}

template <class Pattern>
Pattern* pattern_of(IUIAutomationElement* el, PATTERNID id, REFIID iid) {
    Pattern* p = nullptr;
    if (FAILED(el->GetCurrentPatternAs(id, iid, reinterpret_cast<void**>(&p)))) return nullptr;
    return p;
}

// Runs a call into another program on a thread of its own and waits a
// short time for it. A call still running then goes on by itself.
// Answers DONE or REFUSED when the call ended in time, else PENDING.
template <class Fn>
int run_bounded(IUIAutomationElement* el, Fn fn) {
    el->AddRef();
    auto result = std::make_shared<std::promise<bool>>();
    std::future<bool> ready = result->get_future();
    try {
        std::thread([el, fn, result]() {
            ::install_seh_translator_for_this_thread();
            HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            bool ok = false;
            try {
                ok = fn(el);
            } catch (...) {
                ok = false;
            }
            el->Release();
            if (SUCCEEDED(init)) CoUninitialize();
            result->set_value(ok);
        }).detach();
    } catch (...) {
        el->Release();
        return REFUSED;
    }
    if (ready.wait_for(std::chrono::milliseconds(ACTION_WAIT_MS)) != std::future_status::ready) return PENDING;
    return ready.get() ? DONE : REFUSED;
}

bool legacy_default(IUIAutomationElement* el) {
    auto* legacy = pattern_of<IUIAutomationLegacyIAccessiblePattern>(
        el, UIA_LegacyIAccessiblePatternId, IID_IUIAutomationLegacyIAccessiblePattern);
    if (!legacy) return false;
    bool ok = SUCCEEDED(legacy->DoDefaultAction());
    legacy->Release();
    return ok;
}

} // namespace

namespace {

void release_held() {
    for (IUIAutomationElement* el : g_elements) {
        if (el) el->Release();
    }
    g_elements.clear();
    if (g_point_element) g_point_element->Release();
    g_point_element = nullptr;
    g_point_id = 0;
    g_first_id = g_next_id;
}

} // namespace

void release_all() {
    std::lock_guard<std::mutex> lock(g_mx);
    release_held();
}

bool dump(intptr_t hwnd, int max_depth, int max_nodes, std::string& out, std::string& err) {
    out.clear();
    std::lock_guard<std::mutex> lock(g_mx);
    if (!ensure(err)) return false;
    if (!IsWindow(reinterpret_cast<HWND>(hwnd))) {
        err = "no such window";
        return false;
    }
    if (max_depth < 0) max_depth = 0;
    if (max_depth > MAX_DEPTH) max_depth = MAX_DEPTH;
    if (max_nodes < 1) max_nodes = 1;
    if (max_nodes > MAX_NODES) max_nodes = MAX_NODES;
    release_held();
    IUIAutomationElement* root = nullptr;
    // The whole subtree in one call is many times faster; a program that
    // does not answer it in time is read element by element instead.
    bool whole = false;
    HRESULT hr = E_FAIL;
    if (g_tree_cache) {
        hr = g_automation->ElementFromHandleBuildCache(reinterpret_cast<HWND>(hwnd), g_tree_cache, &root);
        whole = SUCCEEDED(hr) && root;
    }
    if (!whole) {
        if (root) root->Release();
        root = nullptr;
        hr = g_automation->ElementFromHandleBuildCache(reinterpret_cast<HWND>(hwnd), g_cache, &root);
    }
    if (FAILED(hr) || !root) {
        err = hr_text("reading the window", hr);
        return false;
    }
    Walk w{max_depth, max_nodes};
    // The first line says when the window is hidden, minimized or cloaked
    // (kept from the screen by the system, as on another virtual desktop):
    // a hidden window answers little more than its frame.
    HWND window = reinterpret_cast<HWND>(hwnd);
    if (!IsWindowVisible(window)) w.root_states = "hidden";
    if (IsIconic(window)) w.root_states += w.root_states.empty() ? "minimized" : " minimized";
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        w.root_states += w.root_states.empty() ? "cloaked" : " cloaked";
    }
    w.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(DUMP_WAIT_MS);
    if (whole) walk_cached(root, 0, w);
    else walk(root, 0, w);
    root->Release();
    if (w.cut) {
        w.out += '\n';
        w.out += "0";
        w.out += FIELD_SEP;
        w.out += "0";
        w.out += FIELD_SEP;
        w.out += "more";
        for (int i = 0; i < 9; ++i) w.out += FIELD_SEP;
    }
    out = std::move(w.out);
    return true;
}

bool at(int x, int y, std::string& out, std::string& err) {
    out.clear();
    std::lock_guard<std::mutex> lock(g_mx);
    if (!ensure(err)) return false;
    POINT pt{x, y};
    IUIAutomationElement* el = nullptr;
    HRESULT hr = g_automation->ElementFromPointBuildCache(pt, g_cache, &el);
    if (g_point_element) g_point_element->Release();
    g_point_element = nullptr;
    g_point_id = 0;
    if (FAILED(hr) || !el) return true;
    g_point_element = el;
    g_point_id = g_next_id++;
    out = line_of(el, 0, g_point_id);
    return true;
}

bool act(long long id, const std::string& action, int& state, std::string& err) {
    state = REFUSED;
    std::lock_guard<std::mutex> lock(g_mx);
    if (!ensure(err)) return false;
    IUIAutomationElement* el = element_of(id, err);
    if (!el) return false;

    if (action == "invoke") {
        state = run_bounded(el, [](IUIAutomationElement* e) {
            if (auto* p = pattern_of<IUIAutomationInvokePattern>(e, UIA_InvokePatternId, IID_IUIAutomationInvokePattern)) {
                bool ok = SUCCEEDED(p->Invoke());
                p->Release();
                return ok;
            }
            return legacy_default(e);
        });
    } else if (action == "toggle") {
        state = run_bounded(el, [](IUIAutomationElement* e) {
            if (auto* p = pattern_of<IUIAutomationTogglePattern>(e, UIA_TogglePatternId, IID_IUIAutomationTogglePattern)) {
                bool ok = SUCCEEDED(p->Toggle());
                p->Release();
                return ok;
            }
            return legacy_default(e);
        });
    } else if (action == "select") {
        state = run_bounded(el, [](IUIAutomationElement* e) {
            if (auto* p = pattern_of<IUIAutomationSelectionItemPattern>(e, UIA_SelectionItemPatternId, IID_IUIAutomationSelectionItemPattern)) {
                bool ok = SUCCEEDED(p->Select());
                p->Release();
                return ok;
            }
            return false;
        });
    } else if (action == "expand" || action == "collapse") {
        bool expand = action == "expand";
        state = run_bounded(el, [expand](IUIAutomationElement* e) {
            if (auto* p = pattern_of<IUIAutomationExpandCollapsePattern>(e, UIA_ExpandCollapsePatternId, IID_IUIAutomationExpandCollapsePattern)) {
                bool ok = SUCCEEDED(expand ? p->Expand() : p->Collapse());
                p->Release();
                return ok;
            }
            return false;
        });
    } else if (action == "focus") {
        state = run_bounded(el, [](IUIAutomationElement* e) { return SUCCEEDED(e->SetFocus()); });
    } else if (action == "scroll") {
        state = run_bounded(el, [](IUIAutomationElement* e) {
            if (auto* p = pattern_of<IUIAutomationScrollItemPattern>(e, UIA_ScrollItemPatternId, IID_IUIAutomationScrollItemPattern)) {
                bool ok = SUCCEEDED(p->ScrollIntoView());
                p->Release();
                return ok;
            }
            return false;
        });
    } else {
        err = "unknown action \"" + action + "\"";
        return false;
    }
    return true;
}

bool set_value(long long id, const std::string& text, int& state, std::string& err) {
    state = REFUSED;
    std::lock_guard<std::mutex> lock(g_mx);
    if (!ensure(err)) return false;
    IUIAutomationElement* el = element_of(id, err);
    if (!el) return false;

    if (text.size() > static_cast<size_t>(INT_MAX)) {
        err = "the text is too long";
        return false;
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (n <= 0 && !text.empty()) {
        err = "the text cannot be converted";
        return false;
    }
    std::wstring wide(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), n);

    state = run_bounded(el, [wide](IUIAutomationElement* e) {
        BSTR b = SysAllocStringLen(wide.data(), static_cast<UINT>(wide.size()));
        if (!b) return false;
        bool ok = false;
        if (auto* p = pattern_of<IUIAutomationValuePattern>(e, UIA_ValuePatternId, IID_IUIAutomationValuePattern)) {
            BOOL read_only = FALSE;
            p->get_CurrentIsReadOnly(&read_only);
            if (!read_only) ok = SUCCEEDED(p->SetValue(b));
            p->Release();
        } else if (auto* legacy = pattern_of<IUIAutomationLegacyIAccessiblePattern>(
                       e, UIA_LegacyIAccessiblePatternId, IID_IUIAutomationLegacyIAccessiblePattern)) {
            ok = SUCCEEDED(legacy->SetValue(b));
            legacy->Release();
        }
        SysFreeString(b);
        return ok;
    });
    return true;
}

} // namespace jdb_uia


// -- the UIA.* builtins --------------------------------------------------

#include "vm.h"
#include "value.h"

void register_uia_builtins(VM& vm) {
    vm.register_native("UIA.DUMP$", 1, 3, [](const std::vector<Value>& args) -> Value {
        int max_depth = args.size() > 1 ? static_cast<int>(args[1].to_int()) : 40;
        int max_nodes = args.size() > 2 ? static_cast<int>(args[2].to_int()) : 2000;
        std::string out, err;
        if (!jdb_uia::dump(static_cast<intptr_t>(args[0].to_int()), max_depth, max_nodes, out, err)) {
            throw std::runtime_error("UIA.DUMP$: " + err);
        }
        return Value::make_string(out);
    });

    vm.register_native("UIA.AT$", 2, 2, [](const std::vector<Value>& args) -> Value {
        std::string out, err;
        if (!jdb_uia::at(static_cast<int>(args[0].to_int()), static_cast<int>(args[1].to_int()), out, err)) {
            throw std::runtime_error("UIA.AT$: " + err);
        }
        return Value::make_string(out);
    });

    vm.register_native("UIA.ACT", 2, 2, [](const std::vector<Value>& args) -> Value {
        int state = jdb_uia::REFUSED;
        std::string err;
        if (!jdb_uia::act(args[0].to_int(), args[1].to_string(), state, err)) {
            throw std::runtime_error("UIA.ACT: " + err);
        }
        return Value::make_i64(state);
    });

    vm.register_native("UIA.SET", 2, 2, [](const std::vector<Value>& args) -> Value {
        int state = jdb_uia::REFUSED;
        std::string err;
        if (!jdb_uia::set_value(args[0].to_int(), args[1].to_string(), state, err)) {
            throw std::runtime_error("UIA.SET: " + err);
        }
        return Value::make_i64(state);
    });
}

#endif // JDB_USE_UIA
