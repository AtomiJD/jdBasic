#include "forms.h"
#include "vm.h"
#include "value.h"
#include "image_meta.h"

#if defined(FORMS) && defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <commdlg.h>
#include <winspool.h>
#include <richedit.h>
#include <richole.h>
#include <tom.h>
#include <shellapi.h>
#include <wincodec.h>
#include <dwmapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <stdexcept>
#include <string>
#include <set>
#include <unordered_set>
#include <vector>

// gdiplus.h uses min and max, which NOMINMAX takes away.
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "winspool.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "msimg32.lib")

// Main-script directory, defined in main.cpp; relative .jdform paths
// resolve against it like the graphics asset loaders do.
extern std::string g_base_dir;

namespace {

// ── Handle registry ─────────────────────────────────────────────
// Forms and controls share one integer handle space. A control's Win32
// dialog-item id equals its jdBasic handle, so WM_COMMAND can map back.

struct FormsItem {
    HWND        hwnd = nullptr;
    std::string name;           // uppercase, used to build event names
    std::string kind;           // FORM, MDIFRAME, MDICHILD, BUTTON, MENU, ...
    int         form = 0;       // owning form handle (0 for a top-level form)
    HWND        mdi_client = nullptr;   // MDIFRAME only
    HACCEL      haccel = nullptr;       // forms with menu accelerators
    HWND        buddy = nullptr;        // UPDOWN's edit companion
};

std::map<int, FormsItem>  g_items;
std::map<HWND, int>       g_byhwnd;
int                       g_next_handle = 1;
int                       g_open_forms  = 0;
HFONT                     g_font        = nullptr;
VM*                       g_vm          = nullptr;
HWND                      g_last_form   = nullptr;
int                       g_dpi         = 96;

// Script-facing coordinates are logical 96-DPI units; the system message
// font comes back scaled to the system DPI, so the layout has to scale
// with it or every control clips on a >100% display.
int px(int logical) { return MulDiv(logical, g_dpi, 96); }
int lg(int device)  { return MulDiv(device, 96, g_dpi); }

struct PendingEvent {
    std::string name;
    Value       info;
};
std::deque<PendingEvent> g_evq;

// ── String helpers ──────────────────────────────────────────────

std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

std::string upname(const std::string& s) {
    std::string r = s;
    std::transform(r.begin(), r.end(), r.begin(),
                   [](unsigned char c) { return (char)std::toupper(c); });
    return r;
}

std::string value_text(const Value& v) {
    switch (v.type) {
        case ValueType::STRING:  return v.as_string()->data;
        case ValueType::BOOLEAN: return v.to_bool() ? "TRUE" : "FALSE";
        case ValueType::NONE:    return "";
        default: {
            double d = v.to_double();
            if (d == (double)(int64_t)d) return std::to_string((int64_t)d);
            char buf[32];
            snprintf(buf, sizeof(buf), "%g", d);
            return buf;
        }
    }
}

// Resolve a data-file path: as given first, then against the script dir.
std::string resolve_data_path(const std::string& path) {
    if (path.empty()) return path;
    if (GetFileAttributesW(widen(path).c_str()) != INVALID_FILE_ATTRIBUTES) return path;
    if (!g_base_dir.empty()) {
        std::string alt = g_base_dir + "/" + path;
        if (GetFileAttributesW(widen(alt).c_str()) != INVALID_FILE_ATTRIBUTES) return alt;
    }
    return path;
}

bool is_rich_hwnd(HWND h);
std::wstring edit_wtext(HWND h);

std::string get_hwnd_text(HWND h) {
    if (is_rich_hwnd(h)) return narrow(edit_wtext(h));
    int len = GetWindowTextLengthW(h);
    if (len <= 0) return std::string();
    std::wstring w(len + 1, 0);
    len = GetWindowTextW(h, &w[0], len + 1);
    w.resize(len > 0 ? len : 0);
    return narrow(w);
}

// ── Registry access ─────────────────────────────────────────────

FormsItem& item_of(int handle, const char* who) {
    auto it = g_items.find(handle);
    if (it == g_items.end())
        throw std::runtime_error(std::string(who) + ": unknown forms handle " + std::to_string(handle));
    return it->second;
}

HICON app_icon() {
    static HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
    return icon;
}

bool is_form_kind(const std::string& kind) {
    return kind == "FORM" || kind == "MDIFRAME" || kind == "MDICHILD";
}

FormsItem& form_of(int handle, const char* who) {
    FormsItem& f = item_of(handle, who);
    if (!is_form_kind(f.kind))
        throw std::runtime_error(std::string(who) + ": handle " + std::to_string(handle) + " is not a form");
    return f;
}

// ── Event queue ─────────────────────────────────────────────────
// Events are queued from the WndProc and dispatched from FORM.RUN /
// FORM.DOEVENTS on the VM thread, after DispatchMessage returns. Only
// events somebody registered a handler for are queued, so an unpumped
// window cannot grow the queue without bound.

void queue_event(const std::string& ctl_name, const char* event, Value info) {
    if (!g_vm) return;
    std::string name = ctl_name + "_" + event;
    if (!g_vm->event_handlers.count(name)) return;
    g_evq.push_back({std::move(name), std::move(info)});
}

Value info_map(const FormsItem& it) {
    Value m = Value::make_object();
    m.as_object()->set("name", Value::make_string(it.name));
    m.as_object()->set("handle", Value::make_i64(g_byhwnd.count(it.hwnd) ? g_byhwnd[it.hwnd] : 0));
    return m;
}

// Defined further down with the control subclass they mostly serve; the form
// WndProc needs them too.
void queue_key(const FormsItem& it, const char* ev, int code);
void queue_mouse(const FormsItem& it, const char* ev, int button, LPARAM lp);
void queue_drop(const FormsItem& it, HDROP drop);

void drain_events() {
    while (!g_evq.empty()) {
        PendingEvent ev = std::move(g_evq.front());
        g_evq.pop_front();
        g_vm->event_raise(ev.name, {ev.info});
    }
}

// Tooltip text per toolbar-button handle (TTN_GETDISPINFO lookup).
std::map<int, std::string> g_tooltips;

// Per-control GDI resources, freed in the destroy cascade.
std::map<int, HBRUSH>  g_shape_brushes;   // SHAPE fill
std::map<int, int>     g_shape_colors;    // SHAPE fill as 0xRRGGBB
std::set<HWND>         g_shape_held;      // SHAPEs holding the mouse (left button down)
std::map<int, HBITMAP> g_pictures;        // PICTURE bitmaps

// Appearance a control carries beyond its text. Windows asks the *parent*
// for a child's colours (WM_CTLCOLOR*), which is why these live here and not
// in the control: the form's WndProc answers out of these maps.
std::map<int, int>     g_fore;        // FORECOLOR as 0xRRGGBB
std::map<int, int>     g_back;        // BACKCOLOR as 0xRRGGBB
std::map<int, HBRUSH>  g_back_brush;  // the brush WM_CTLCOLOR* hands back
std::set<int>          g_accepts_tab;   // edit fields where Tab types a tab
std::map<int, int>     g_tab_width;     // edit field -> tab width in characters
std::set<int>          g_rich_nowrap;   // rich edits with word wrap off
std::map<int, HFONT>   g_fonts;       // per-control FONT
std::map<int, Value>   g_tags;        // TAG, whatever the program puts there
std::map<int, std::string> g_ctl_tips;  // TOOLTIP text
std::map<int, HWND>    g_tip_wnd;     // one tooltip window per form
std::map<int, HCURSOR> g_cursors;     // CURSOR

COLORREF rgb_to_colorref(int rgb) {
    return RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
}

// A font from { "name", "size", "bold", "italic", "underline", "strike" };
// anything absent stays at the system UI font, so setting only "bold" works.
HFONT make_font(const Value& spec) {
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    LOGFONTW lf = ncm.lfMessageFont;
    if (spec.type == ValueType::OBJECT) {
        auto* o = spec.as_object();
        if (Value* v = o->get("name")) {
            std::wstring w = widen(v->to_string());
            wcsncpy_s(lf.lfFaceName, LF_FACESIZE, w.c_str(), _TRUNCATE);
        }
        if (Value* v = o->get("size"))      lf.lfHeight = -MulDiv((int)v->to_int(), g_dpi, 72);
        if (Value* v = o->get("bold"))      lf.lfWeight = v->to_bool() ? FW_BOLD : FW_NORMAL;
        if (Value* v = o->get("italic"))    lf.lfItalic = v->to_bool() ? 1 : 0;
        if (Value* v = o->get("underline")) lf.lfUnderline = v->to_bool() ? 1 : 0;
        if (Value* v = o->get("strike"))    lf.lfStrikeOut = v->to_bool() ? 1 : 0;
    }
    return CreateFontIndirectW(&lf);
}

// Answers a WM_CTLCOLOR* out of the maps above. False means the control has
// no colours of its own and the caller should carry on as before.
bool ctl_color(HDC hdc, HWND ctl, LRESULT& out);

// Swap one style bit group on a live control and make it repaint.
void restyle(HWND h, DWORD clear, DWORD set) {
    LONG_PTR s = GetWindowLongPtrW(h, GWL_STYLE);
    s = (s & ~(LONG_PTR)clear) | (LONG_PTR)set;
    SetWindowLongPtrW(h, GWL_STYLE, s);
    SetWindowPos(h, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    InvalidateRect(h, nullptr, TRUE);
}

// One tooltip window per form, created the first time a control wants one.
HWND tip_window(int frm, HWND form_hwnd) {
    auto it = g_tip_wnd.find(frm);
    if (it != g_tip_wnd.end() && IsWindow(it->second)) return it->second;
    HWND tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                               WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                               CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                               form_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    g_tip_wnd[frm] = tip;
    return tip;
}

// Tree nodes live outside the FormsItem registry: ids share the handle
// space, the maps tie them to their HTREEITEM and owning tree control.
struct TreeNode { HTREEITEM hitem; int tree; };
std::map<int, TreeNode>   g_tree_nodes;
std::map<HTREEITEM, int>  g_nodes_by_item;

// Tab-page membership: tab handle -> page index -> control handles.
std::map<int, std::map<int, std::vector<int>>> g_tab_pages;

// Append one row to a report listview: an array fills the subitems,
// a scalar becomes column 0.
void lv_add_row(HWND lv, const Value& row) {
    int idx = (int)SendMessageW(lv, LVM_GETITEMCOUNT, 0, 0);
    LVITEMW item = {};
    item.mask = LVIF_TEXT;
    item.iItem = idx;
    if (row.type == ValueType::ARRAY) {
        auto& cells = row.as_array()->elements;
        std::wstring c0 = widen(cells.empty() ? std::string() : value_text(cells[0]));
        item.pszText = (LPWSTR)c0.c_str();
        SendMessageW(lv, LVM_INSERTITEMW, 0, (LPARAM)&item);
        for (size_t i = 1; i < cells.size(); i++) {
            std::wstring ci = widen(value_text(cells[i]));
            LVITEMW sub = {};
            sub.iSubItem = (int)i;
            sub.pszText = (LPWSTR)ci.c_str();
            SendMessageW(lv, LVM_SETITEMTEXTW, idx, (LPARAM)&sub);
        }
    } else {
        std::wstring c0 = widen(value_text(row));
        item.pszText = (LPWSTR)c0.c_str();
        SendMessageW(lv, LVM_INSERTITEMW, 0, (LPARAM)&item);
    }
}

std::string lv_cell_text(HWND lv, int row, int col) {
    wchar_t buf[512] = L"";
    LVITEMW item = {};
    item.iSubItem = col;
    item.pszText = buf;
    item.cchTextMax = 511;
    SendMessageW(lv, LVM_GETITEMTEXTW, row, (LPARAM)&item);
    return narrow(buf);
}

std::string tv_item_text(HWND tv, HTREEITEM hitem) {
    wchar_t buf[512] = L"";
    TVITEMW item = {};
    item.mask = TVIF_TEXT;
    item.hItem = hitem;
    item.pszText = buf;
    item.cchTextMax = 511;
    SendMessageW(tv, TVM_GETITEMW, 0, (LPARAM)&item);
    return narrow(buf);
}

// Show the current page's controls, hide every other page's.
void apply_tab_visibility(int tab_handle) {
    auto pit = g_tab_pages.find(tab_handle);
    if (pit == g_tab_pages.end()) return;
    auto tit = g_items.find(tab_handle);
    if (tit == g_items.end()) return;
    int cur = (int)SendMessageW(tit->second.hwnd, TCM_GETCURSEL, 0, 0);
    for (auto& [page, ctls] : pit->second)
        for (int ch : ctls) {
            auto cit = g_items.find(ch);
            if (cit != g_items.end() && cit->second.hwnd) {
                ShowWindow(cit->second.hwnd, page == cur ? SW_SHOW : SW_HIDE);
                if (cit->second.buddy)
                    ShowWindow(cit->second.buddy, page == cur ? SW_SHOW : SW_HIDE);
            }
        }
}

double systime_to_epoch(const SYSTEMTIME& st) {
    struct tm t = {};
    t.tm_year = st.wYear - 1900;
    t.tm_mon = st.wMonth - 1;
    t.tm_mday = st.wDay;
    t.tm_hour = st.wHour;
    t.tm_min = st.wMinute;
    t.tm_sec = st.wSecond;
    t.tm_isdst = -1;
    return (double)mktime(&t);
}

SYSTEMTIME epoch_to_systime(double epoch) {
    time_t tt = (time_t)epoch;
    struct tm local = {};
    localtime_s(&local, &tt);
    SYSTEMTIME st = {};
    st.wYear = (WORD)(local.tm_year + 1900);
    st.wMonth = (WORD)(local.tm_mon + 1);
    st.wDay = (WORD)local.tm_mday;
    st.wHour = (WORD)local.tm_hour;
    st.wMinute = (WORD)local.tm_min;
    st.wSecond = (WORD)local.tm_sec;
    return st;
}

// ---- PICTURE: the decoded picture and how it is shown ------------------------

// A PICTURE keeps its picture decoded at full size, turned the way it is
// displayed. "stretch" hands Windows one bitmap scaled to the control, as
// PICTURE always did; "fit" and "zoom" are painted here, from the full
// picture or from a copy scaled to the current factor when shrinking.
// How FORM.DRAW and FORM.PREVIEW draw a shape.
struct DrawStyle {
    uint32_t color = 0;
    double width = 2;
    bool has_fill = false;
    uint32_t fill = 0;
    int alpha = 255;
    bool dash = false;
    std::wstring text;
    std::wstring font = L"Segoe UI";
    double size = 24;
    bool bold = false;
};

struct PicView {
    HBITMAP full = nullptr;     // premultiplied BGRA, top-down
    uint32_t* bits = nullptr;
    int w = 0, h = 0;
    std::string mode = "STRETCH";
    double zoom = 1.0;
    double sx = 0, sy = 0;      // picture pixel at the top-left in "zoom"
    HBITMAP scaled = nullptr;   // the picture at cache_scale, for scale < 1
    double cache_scale = 0;
    // Drawn on since `scaled` was made: painted straight from `full` until
    // the drawing pauses and the timer makes a new scaled copy.
    bool stale = false;
    std::string pre_shape;      // FORM.PREVIEW, "" for none
    std::vector<double> pre_points;
    DrawStyle pre_style;
};
const UINT_PTR kPicRescaleTimer = 0x5EED;
std::map<int, PicView> g_picviews;
const double kPicMaxPixels = 100000000.0;

void picview_drop_cache(PicView& v) {
    if (v.scaled) DeleteObject(v.scaled);
    v.scaled = nullptr;
    v.cache_scale = 0;
}

void picview_free(PicView& v) {
    picview_drop_cache(v);
    if (v.full) DeleteObject(v.full);
    v.full = nullptr;
    v.bits = nullptr;
    v.w = v.h = 0;
    v.stale = false;
}

HBITMAP new_dib(int w, int h, uint32_t** bits) {
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* p = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &p, nullptr, 0);
    if (!b || !p) { if (b) DeleteObject(b); return nullptr; }
    *bits = (uint32_t*)p;
    return b;
}

// Decodes `path` into v at full size, upright; false when it cannot be read
// or holds more than kPicMaxPixels.
bool picview_load(const std::string& path, PicView& v) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* fac = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&fac))))
        return false;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    std::vector<uint32_t> raw;
    UINT w = 0, h = 0;
    bool ok = false;
    do {
        if (FAILED(fac->CreateDecoderFromFilename(widen(path).c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnDemand, &dec))) break;
        if (FAILED(dec->GetFrame(0, &frame))) break;
        if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) break;
        if ((double)w * (double)h > kPicMaxPixels) break;
        if (FAILED(fac->CreateFormatConverter(&conv))) break;
        if (FAILED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA,
                                    WICBitmapDitherTypeNone, nullptr, 0.0,
                                    WICBitmapPaletteTypeCustom))) break;
        try {
            raw.resize((size_t)w * h);
        } catch (const std::bad_alloc&) {
            break;
        }
        ok = SUCCEEDED(conv->CopyPixels(nullptr, w * 4, (UINT)(raw.size() * 4), (BYTE*)raw.data()));
    } while (false);
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    fac->Release();
    if (!ok) return false;

    int orientation = 1;
    jdb_image::Bytes file;
    if (jdb_image::read_file(path, file)) orientation = jdb_image::jpeg_orientation(file);
    int dw = orientation >= 5 ? (int)h : (int)w;
    int dh = orientation >= 5 ? (int)w : (int)h;
    uint32_t* bits = nullptr;
    HBITMAP full = new_dib(dw, dh, &bits);
    if (!full) return false;
    jdb_image::orient_pixels(raw.data(), (int)w, (int)h, orientation, bits, dw, dh);
    picview_free(v);
    v.full = full;
    v.bits = bits;
    v.w = dw;
    v.h = dh;
    v.sx = v.sy = 0;
    return true;
}

// The picture scaled to w x h by WIC (Fant averages when shrinking).
HBITMAP picview_scaled(const PicView& v, int w, int h) {
    if (!v.full || w <= 0 || h <= 0) return nullptr;
    IWICImagingFactory* fac = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&fac))))
        return nullptr;
    IWICBitmap* src = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    HBITMAP out = nullptr;
    uint32_t* bits = nullptr;
    do {
        if (FAILED(fac->CreateBitmapFromMemory((UINT)v.w, (UINT)v.h, GUID_WICPixelFormat32bppPBGRA,
                                               (UINT)v.w * 4, (UINT)v.w * 4 * (UINT)v.h,
                                               (BYTE*)v.bits, &src))) break;
        if (FAILED(fac->CreateBitmapScaler(&scaler))) break;
        if (FAILED(scaler->Initialize(src, (UINT)w, (UINT)h,
                                      (w < v.w || h < v.h) ? WICBitmapInterpolationModeFant
                                                           : WICBitmapInterpolationModeCubic))) break;
        out = new_dib(w, h, &bits);
        if (!out) break;
        if (FAILED(scaler->CopyPixels(nullptr, (UINT)w * 4, (UINT)w * 4 * (UINT)h, (BYTE*)bits))) {
            DeleteObject(out);
            out = nullptr;
        }
    } while (false);
    if (scaler) scaler->Release();
    if (src) src->Release();
    fac->Release();
    return out;
}

// Where the picture lies in a control of cw x ch device pixels: shown at
// `scale`, its pixel (ix, iy) at (ox + ix * scale, oy + iy * scale). In
// "zoom" the scroll position is kept within the picture here.
void picview_geometry(PicView& v, int cw, int ch, double& scale, double& ox, double& oy) {
    if (v.w <= 0 || v.h <= 0) { scale = 1; ox = oy = 0; return; }
    if (v.mode == "FIT") scale = std::min(1.0, std::min((double)cw / v.w, (double)ch / v.h));
    else scale = v.zoom;
    if (scale <= 0) scale = 1;
    double dw = v.w * scale, dh = v.h * scale;
    if (v.mode != "ZOOM" || dw <= cw) {
        if (v.mode == "ZOOM") v.sx = 0;
        ox = (cw - dw) / 2;
    } else {
        v.sx = std::max(0.0, std::min(v.sx, v.w - cw / scale));
        ox = -v.sx * scale;
    }
    if (v.mode != "ZOOM" || dh <= ch) {
        if (v.mode == "ZOOM") v.sy = 0;
        oy = (ch - dh) / 2;
    } else {
        v.sy = std::max(0.0, std::min(v.sy, v.h - ch / scale));
        oy = -v.sy * scale;
    }
}

void gdiplus_ready() {
    static ULONG_PTR token = 0;
    if (token) return;
    Gdiplus::GdiplusStartupInput in;
    Gdiplus::GdiplusStartup(&token, &in, nullptr);
}

// Draws one FORM.DRAW shape on `g`, whose units are picture pixels. The
// number of points has been checked for the shape.
void draw_shape(Gdiplus::Graphics& g, const std::string& shape, const std::vector<double>& p,
                const DrawStyle& st);

// A shape that is not opaque is drawn opaque into a layer of its own, which
// goes on `g` at st.alpha as a whole, so outline, fill and an arrow's head
// do not darken where they overlap.
void draw_shape_layer(Gdiplus::Graphics& g, const std::string& shape, const std::vector<double>& p,
                      const DrawStyle& st) {
    using namespace Gdiplus;
    double x0 = p[0], y0 = p[1], x1 = p[0], y1 = p[1];
    for (size_t i = 0; i + 1 < p.size(); i += 2) {
        x0 = std::min(x0, p[i]); x1 = std::max(x1, p[i]);
        y0 = std::min(y0, p[i + 1]); y1 = std::max(y1, p[i + 1]);
    }
    double pad = st.width + std::max(10.0, st.width * 4) + 4;
    if (shape == "text") {
        FontFamily family(st.font.c_str());
        FontFamily fallback(L"Segoe UI");
        Font font(family.IsAvailable() ? &family : &fallback, (REAL)st.size,
                  st.bold ? FontStyleBold : FontStyleRegular, UnitPixel);
        RectF box;
        g.MeasureString(st.text.c_str(), (INT)st.text.size(), &font, PointF((REAL)p[0], (REAL)p[1]), &box);
        x1 = std::max(x1, (double)box.GetRight());
        y1 = std::max(y1, (double)box.GetBottom());
    }
    x0 = std::floor(x0 - pad); y0 = std::floor(y0 - pad);
    x1 = std::ceil(x1 + pad); y1 = std::ceil(y1 + pad);
    // Only the part over the picture or the control is needed.
    RectF clip;
    g.GetVisibleClipBounds(&clip);
    x0 = std::max(x0, std::floor((double)clip.X));
    y0 = std::max(y0, std::floor((double)clip.Y));
    x1 = std::min(x1, std::ceil((double)clip.GetRight()));
    y1 = std::min(y1, std::ceil((double)clip.GetBottom()));
    if (x1 <= x0 || y1 <= y0 || (x1 - x0) * (y1 - y0) > kPicMaxPixels) return;
    Bitmap layer((INT)(x1 - x0), (INT)(y1 - y0), PixelFormat32bppPARGB);
    {
        Graphics lg(&layer);
        lg.TranslateTransform((REAL)-x0, (REAL)-y0);
        DrawStyle opaque = st;
        opaque.alpha = 255;
        draw_shape(lg, shape, p, opaque);
    }
    ColorMatrix cm = { { {1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0},
                         {0, 0, 0, (REAL)(st.alpha / 255.0), 0}, {0, 0, 0, 0, 1} } };
    ImageAttributes ia;
    ia.SetColorMatrix(&cm);
    g.SetInterpolationMode(InterpolationModeNearestNeighbor);
    g.DrawImage(&layer, RectF((REAL)x0, (REAL)y0, (REAL)(x1 - x0), (REAL)(y1 - y0)),
                0, 0, (REAL)(x1 - x0), (REAL)(y1 - y0), UnitPixel, &ia);
}

void draw_shape(Gdiplus::Graphics& g, const std::string& shape, const std::vector<double>& p,
                const DrawStyle& st) {
    using namespace Gdiplus;
    if (st.alpha < 255) {
        if (st.alpha > 0) draw_shape_layer(g, shape, p, st);
        return;
    }
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    auto col = [&](uint32_t rgb) {
        return Color((BYTE)st.alpha, (BYTE)((rgb >> 16) & 255), (BYTE)((rgb >> 8) & 255), (BYTE)(rgb & 255));
    };
    Pen pen(col(st.color), (REAL)st.width);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    pen.SetLineJoin(LineJoinRound);
    if (st.dash) {
        pen.SetDashStyle(DashStyleDash);
        pen.SetDashCap(DashCapRound);
    }
    SolidBrush ink(col(st.color));
    if (shape == "line") {
        std::vector<PointF> pts;
        for (size_t i = 0; i + 1 < p.size(); i += 2) pts.emplace_back((REAL)p[i], (REAL)p[i + 1]);
        bool dot = true;
        for (auto& q : pts) dot = dot && q.X == pts[0].X && q.Y == pts[0].Y;
        if (st.width <= 0) return;
        if (dot) {
            REAL r = (REAL)(st.width / 2);
            g.FillEllipse(&ink, pts[0].X - r, pts[0].Y - r, 2 * r, 2 * r);
        } else {
            g.DrawLines(&pen, pts.data(), (INT)pts.size());
        }
    } else if (shape == "arrow") {
        double dx = p[2] - p[0], dy = p[3] - p[1];
        double len = std::sqrt(dx * dx + dy * dy);
        if (len < 1e-9) return;
        double ux = dx / len, uy = dy / len;
        double head = std::max(10.0, st.width * 4);
        double half = head * 0.55;
        double bx = p[2] - ux * head, by = p[3] - uy * head;
        if (len > head && st.width > 0) {
            pen.SetEndCap(LineCapFlat);
            g.DrawLine(&pen, (REAL)p[0], (REAL)p[1], (REAL)(bx + ux * 1), (REAL)(by + uy * 1));
        }
        PointF tri[3] = {
            PointF((REAL)p[2], (REAL)p[3]),
            PointF((REAL)(bx - uy * half), (REAL)(by + ux * half)),
            PointF((REAL)(bx + uy * half), (REAL)(by - ux * half)) };
        g.FillPolygon(&ink, tri, 3);
    } else if (shape == "rect" || shape == "ellipse") {
        REAL x = (REAL)std::min(p[0], p[2]), y = (REAL)std::min(p[1], p[3]);
        REAL w = (REAL)std::fabs(p[2] - p[0]), h = (REAL)std::fabs(p[3] - p[1]);
        if (shape == "rect") {
            pen.SetLineJoin(LineJoinMiter);
            if (st.has_fill) {
                SolidBrush fill(col(st.fill));
                g.FillRectangle(&fill, x, y, w, h);
            }
            if (st.width > 0) g.DrawRectangle(&pen, x, y, w, h);
        } else {
            if (st.has_fill) {
                SolidBrush fill(col(st.fill));
                g.FillEllipse(&fill, x, y, w, h);
            }
            if (st.width > 0) g.DrawEllipse(&pen, x, y, w, h);
        }
    } else if (shape == "text") {
        if (st.text.empty()) return;
        FontFamily family(st.font.c_str());
        FontFamily fallback(L"Segoe UI");
        const FontFamily* use = family.IsAvailable() ? &family : &fallback;
        Font font(use, (REAL)st.size, st.bold ? FontStyleBold : FontStyleRegular, UnitPixel);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        g.DrawString(st.text.c_str(), (INT)st.text.size(), &font, PointF((REAL)p[0], (REAL)p[1]), &ink);
    }
}

void picview_paint(HWND hwnd, int handle, PicView& v) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    int cw = rc.right, ch = rc.bottom;
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP canvas = CreateCompatibleBitmap(hdc, std::max(1, cw), std::max(1, ch));
    HGDIOBJ old_canvas = SelectObject(mem, canvas);
    auto bb = g_back_brush.find(handle);
    FillRect(mem, &rc, bb != g_back_brush.end() ? bb->second : GetSysColorBrush(COLOR_BTNFACE));
    if (v.full) {
        double scale, ox, oy;
        picview_geometry(v, cw, ch, scale, ox, oy);
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        HDC src = CreateCompatibleDC(hdc);
        if (scale < 1.0 && v.stale) {
            int sw = std::max(1, (int)std::lround(v.w * scale));
            int sh = std::max(1, (int)std::lround(v.h * scale));
            HGDIOBJ o = SelectObject(src, v.full);
            AlphaBlend(mem, (int)std::lround(ox), (int)std::lround(oy), sw, sh, src, 0, 0, v.w, v.h, bf);
            SelectObject(src, o);
        } else if (scale < 1.0) {
            int sw = std::max(1, (int)std::lround(v.w * scale));
            int sh = std::max(1, (int)std::lround(v.h * scale));
            if (!v.scaled || v.cache_scale != scale) {
                picview_drop_cache(v);
                v.scaled = picview_scaled(v, sw, sh);
                v.cache_scale = scale;
            }
            if (v.scaled) {
                HGDIOBJ o = SelectObject(src, v.scaled);
                AlphaBlend(mem, (int)std::lround(ox), (int)std::lround(oy), sw, sh, src, 0, 0, sw, sh, bf);
                SelectObject(src, o);
            }
        } else {
            // Only the part of the picture inside the control is drawn.
            int x0 = std::max(0, (int)std::floor(-ox / scale));
            int y0 = std::max(0, (int)std::floor(-oy / scale));
            int x1 = std::min(v.w, (int)std::ceil((cw - ox) / scale));
            int y1 = std::min(v.h, (int)std::ceil((ch - oy) / scale));
            if (x1 > x0 && y1 > y0) {
                HGDIOBJ o = SelectObject(src, v.full);
                AlphaBlend(mem, (int)std::lround(ox + x0 * scale), (int)std::lround(oy + y0 * scale),
                           (int)std::lround((x1 - x0) * scale), (int)std::lround((y1 - y0) * scale),
                           src, x0, y0, x1 - x0, y1 - y0, bf);
                SelectObject(src, o);
            }
        }
        DeleteDC(src);
        if (!v.pre_shape.empty()) {
            gdiplus_ready();
            Gdiplus::Graphics g(mem);
            g.TranslateTransform((Gdiplus::REAL)ox, (Gdiplus::REAL)oy);
            g.ScaleTransform((Gdiplus::REAL)scale, (Gdiplus::REAL)scale);
            draw_shape(g, v.pre_shape, v.pre_points, v.pre_style);
        }
    }
    BitBlt(hdc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old_canvas);
    DeleteObject(canvas);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

// The bitmap "stretch" hands the control: the picture scaled to it.
void picview_apply_stretch(int handle, PicView& v) {
    HWND hwnd = g_items[handle].hwnd;
    RECT rc;
    GetClientRect(hwnd, &rc);
    HBITMAP bmp = picview_scaled(v, std::max(1, (int)rc.right), std::max(1, (int)rc.bottom));
    auto old = g_pictures.find(handle);
    if (old != g_pictures.end()) DeleteObject(old->second);
    if (bmp) g_pictures[handle] = bmp; else g_pictures.erase(handle);
    SendMessageW(hwnd, STM_SETIMAGE, IMAGE_BITMAP, (LPARAM)bmp);
}

// Loads `path` into the PICTURE `handle` and shows it in its mode; an empty
// path leaves the control empty.
bool picture_load(int handle, const std::string& path) {
    PicView& v = g_picviews[handle];
    if (path.empty()) {
        picview_free(v);
        SendMessageW(g_items[handle].hwnd, STM_SETIMAGE, IMAGE_BITMAP, 0);
        auto old = g_pictures.find(handle);
        if (old != g_pictures.end()) { DeleteObject(old->second); g_pictures.erase(old); }
        InvalidateRect(g_items[handle].hwnd, nullptr, TRUE);
        return true;
    }
    if (!picview_load(path, v)) return false;
    if (v.mode == "STRETCH") picview_apply_stretch(handle, v);
    InvalidateRect(g_items[handle].hwnd, nullptr, TRUE);
    return true;
}

bool picture_viewing(int handle) {
    auto it = g_picviews.find(handle);
    return it != g_picviews.end() && it->second.mode != "STRETCH";
}

// The picture pixel under device point (x, y) of a PICTURE.
void picture_image_point(int handle, int x, int y, double& ix, double& iy) {
    PicView& v = g_picviews[handle];
    RECT rc;
    GetClientRect(g_items[handle].hwnd, &rc);
    if (v.mode == "STRETCH") {
        ix = v.w > 0 && rc.right > 0 ? x * (double)v.w / rc.right : 0;
        iy = v.h > 0 && rc.bottom > 0 ? y * (double)v.h / rc.bottom : 0;
        return;
    }
    double scale, ox, oy;
    picview_geometry(v, rc.right, rc.bottom, scale, ox, oy);
    ix = (x - ox) / scale;
    iy = (y - oy) / scale;
}

// ---- PICTURE: drawing, pixels, undo and saving ------------------------------

// Shows the picture of `handle` again after its pixels changed.
void picture_changed(int handle, PicView& v) {
    HWND hwnd = g_items[handle].hwnd;
    if (v.scaled) {
        v.stale = true;
        SetTimer(hwnd, kPicRescaleTimer, 300, nullptr);
    }
    if (v.mode == "STRETCH") picview_apply_stretch(handle, v);
    InvalidateRect(hwnd, nullptr, FALSE);
}

// Makes `full` (w x h, premultiplied) the picture of v.
void picview_adopt(PicView& v, HBITMAP full, uint32_t* bits, int w, int h) {
    picview_free(v);
    v.full = full;
    v.bits = bits;
    v.w = w;
    v.h = h;
    v.sx = v.sy = 0;
}

PicView& drawable_picture(int handle, const char* who) {
    FormsItem& it = item_of(handle, who);
    if (it.kind != "PICTURE")
        throw std::runtime_error(std::string(who) + ": handle " + std::to_string(handle) + " is not a PICTURE");
    PicView& v = g_picviews[handle];
    if (!v.full)
        throw std::runtime_error(std::string(who) + ": the PICTURE holds no picture");
    return v;
}

struct PicSnap {
    int w = 0, h = 0;
    std::vector<uint32_t> px;
};
struct PicHistory {
    std::deque<PicSnap> undo, redo;
    size_t bytes = 0;
};
std::map<int, PicHistory> g_pichistory;
const size_t kHistorySteps = 50;
const size_t kHistoryBytes = (size_t)512 << 20;

void history_clear(int handle) { g_pichistory.erase(handle); }

// A copy of the picture of v; false when the memory is not there.
bool picview_snap(const PicView& v, PicSnap& s) {
    s.w = v.w;
    s.h = v.h;
    try {
        if (v.full) s.px.assign(v.bits, v.bits + (size_t)v.w * v.h);
        else s.px.clear();
    } catch (const std::bad_alloc&) {
        return false;
    }
    return true;
}

void history_trim(PicHistory& hs) {
    while (hs.undo.size() + hs.redo.size() > kHistorySteps || hs.bytes > kHistoryBytes) {
        std::deque<PicSnap>& from = !hs.undo.empty() ? hs.undo : hs.redo;
        if (from.empty()) break;
        PicSnap& oldest = !hs.undo.empty() ? from.front() : from.back();
        hs.bytes -= oldest.px.size() * 4;
        if (!hs.undo.empty()) from.pop_front(); else from.pop_back();
    }
}

// Puts snapshot s back into the PICTURE `handle`.
void history_restore(int handle, PicView& v, const PicSnap& s) {
    if (s.w <= 0 || s.h <= 0 || s.px.empty()) {
        picview_free(v);
        InvalidateRect(g_items[handle].hwnd, nullptr, TRUE);
        return;
    }
    uint32_t* bits = nullptr;
    HBITMAP full = new_dib(s.w, s.h, &bits);
    if (!full) throw std::runtime_error("FORM.HISTORY: not enough memory for the picture");
    std::copy(s.px.begin(), s.px.end(), bits);
    picview_adopt(v, full, bits, s.w, s.h);
    picture_changed(handle, v);
}

// Steps from `from` to `to`: the picture now goes onto `to`, the newest of
// `from` is shown. False when `from` is empty.
bool history_step(int handle, PicHistory& hs, bool back) {
    std::deque<PicSnap>& from = back ? hs.undo : hs.redo;
    std::deque<PicSnap>& to = back ? hs.redo : hs.undo;
    if (from.empty()) return false;
    PicView& v = g_picviews[handle];
    PicSnap now;
    if (!picview_snap(v, now))
        throw std::runtime_error("FORM.HISTORY: not enough memory for the step");
    PicSnap target = std::move(from.back());
    from.pop_back();
    hs.bytes -= target.px.size() * 4;
    hs.bytes += now.px.size() * 4;
    to.push_back(std::move(now));
    history_restore(handle, v, target);
    history_trim(hs);
    return true;
}

// The numbers of an array (nested arrays read row by row) or a tensor.
void value_numbers(const Value& v, std::vector<double>& out) {
    if (v.type == ValueType::TENSOR) {
        auto* t = v.as_tensor();
        out.insert(out.end(), t->data.begin(), t->data.end());
    } else if (v.type == ValueType::ARRAY) {
        for (auto& el : v.as_array()->elements) value_numbers(el, out);
    } else {
        out.push_back(v.to_double());
    }
}

const Value* map_field(const Value& m, const char* key) {
    if (m.type != ValueType::OBJECT) return nullptr;
    for (auto& [k, val] : m.as_object()->fields)
        if (_stricmp(k.c_str(), key) == 0) return &val;
    return nullptr;
}

// The shape and points of a FORM.DRAW or FORM.PREVIEW call, checked.
void draw_args(const std::vector<Value>& args, const char* who, std::string& shape,
               std::vector<double>& pts, DrawStyle& st) {
    shape = value_text(args[1]);
    for (auto& c : shape) c = (char)tolower((unsigned char)c);
    if (shape.empty()) return;
    value_numbers(args[2], pts);
    for (double d : pts)
        if (!std::isfinite(d)) throw std::runtime_error(std::string(who) + ": a point is not a number");
    size_t need = shape == "text" ? 2 : 4;
    if (shape != "line" && shape != "arrow" && shape != "rect" && shape != "ellipse" && shape != "text")
        throw std::runtime_error(std::string(who) + ": the shape is \"line\", \"arrow\", \"rect\", \"ellipse\" or \"text\"");
    if (pts.size() < need || (shape == "line" && pts.size() % 2 != 0))
        throw std::runtime_error(std::string(who) + ": \"" + shape + "\" takes " +
                                 (shape == "line" ? "pairs of coordinates, two points or more"
                                  : shape == "text" ? "the point [x, y]" : "the points [x1, y1, x2, y2]"));
    if (args.size() < 4) return;
    const Value& m = args[3];
    if (m.type != ValueType::OBJECT)
        throw std::runtime_error(std::string(who) + ": style is a map");
    if (auto* f = map_field(m, "color")) st.color = (uint32_t)f->to_int() & 0xFFFFFF;
    if (auto* f = map_field(m, "width")) st.width = std::max(0.0, std::min(1000.0, f->to_double()));
    if (auto* f = map_field(m, "fill")) { st.has_fill = true; st.fill = (uint32_t)f->to_int() & 0xFFFFFF; }
    if (auto* f = map_field(m, "alpha")) st.alpha = (int)std::max<int64_t>(0, std::min<int64_t>(255, f->to_int()));
    if (auto* f = map_field(m, "dash")) st.dash = f->to_bool();
    if (auto* f = map_field(m, "text")) st.text = widen(value_text(*f));
    if (auto* f = map_field(m, "font")) st.font = widen(value_text(*f));
    if (auto* f = map_field(m, "size")) st.size = std::max(1.0, std::min(2000.0, f->to_double()));
    if (auto* f = map_field(m, "bold")) st.bold = f->to_bool();
}

// The picture written to `path` as PNG, JPEG or BMP by its extension,
// without metadata; false when it cannot be written.
bool picview_save(const PicView& v, const std::string& path) {
    size_t dot = path.find_last_of('.');
    std::string ext = dot == std::string::npos ? "" : path.substr(dot);
    for (auto& c : ext) c = (char)tolower((unsigned char)c);
    GUID container;
    bool keep_alpha = false;
    if (ext == ".png") { container = GUID_ContainerFormatPng; keep_alpha = true; }
    else if (ext == ".jpg" || ext == ".jpeg") container = GUID_ContainerFormatJpeg;
    else if (ext == ".bmp") container = GUID_ContainerFormatBmp;
    else return false;
    std::vector<uint32_t> out;
    try {
        out.resize((size_t)v.w * v.h);
    } catch (const std::bad_alloc&) {
        return false;
    }
    for (size_t i = 0; i < out.size(); i++) {
        uint32_t p = v.bits[i];
        uint32_t a = p >> 24, r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
        if (keep_alpha) {
            if (a == 0) { out[i] = 0; continue; }
            if (a < 255) {
                r = std::min(255u, (r * 255 + a / 2) / a);
                g = std::min(255u, (g * 255 + a / 2) / a);
                b = std::min(255u, (b * 255 + a / 2) / a);
            }
            out[i] = (a << 24) | (r << 16) | (g << 8) | b;
        } else {
            r = std::min(255u, r + 255 - a);
            g = std::min(255u, g + 255 - a);
            b = std::min(255u, b + 255 - a);
            out[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* fac = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&fac))))
        return false;
    std::wstring wpath = widen(path);
    IWICBitmap* bmp = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;
    bool opened = false, ok = false;
    do {
        if (FAILED(fac->CreateBitmapFromMemory((UINT)v.w, (UINT)v.h, GUID_WICPixelFormat32bppBGRA,
                                               (UINT)v.w * 4, (UINT)(out.size() * 4),
                                               (BYTE*)out.data(), &bmp))) break;
        if (FAILED(fac->CreateStream(&stream))) break;
        if (FAILED(stream->InitializeFromFilename(wpath.c_str(), GENERIC_WRITE))) break;
        opened = true;
        if (FAILED(fac->CreateEncoder(container, nullptr, &enc))) break;
        if (FAILED(enc->Initialize(stream, WICBitmapEncoderNoCache))) break;
        if (FAILED(enc->CreateNewFrame(&frame, &props))) break;
        if (container == GUID_ContainerFormatJpeg && props) {
            PROPBAG2 opt = {};
            opt.pstrName = (LPOLESTR)L"ImageQuality";
            VARIANT q;
            VariantInit(&q);
            q.vt = VT_R4;
            q.fltVal = 0.92f;
            props->Write(1, &opt, &q);
        }
        if (FAILED(frame->Initialize(props))) break;
        if (FAILED(frame->SetSize((UINT)v.w, (UINT)v.h))) break;
        WICPixelFormatGUID fmt = keep_alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
        if (FAILED(frame->SetPixelFormat(&fmt))) break;
        if (FAILED(frame->WriteSource(bmp, nullptr))) break;
        if (FAILED(frame->Commit())) break;
        ok = SUCCEEDED(enc->Commit());
    } while (false);
    if (props) props->Release();
    if (frame) frame->Release();
    if (enc) enc->Release();
    if (stream) stream->Release();
    if (bmp) bmp->Release();
    fac->Release();
    if (!ok && opened) DeleteFileW(wpath.c_str());
    return ok;
}

HWND toolbar_of(int form_handle) {
    for (auto& [h, it] : g_items)
        if (it.kind == "TOOLBAR" && it.form == form_handle) return it.hwnd;
    return nullptr;
}

HWND statusbar_of(int form_handle) {
    for (auto& [h, it] : g_items)
        if (it.kind == "STATUSBAR" && it.form == form_handle) return it.hwnd;
    return nullptr;
}

// Bring a freshly shown form in front of the launching editor/terminal.
// SetForegroundWindow alone is refused when another process holds the
// foreground, so ride the topmost toggle to the top of the z-order first.
void bring_to_front(HWND hwnd) {
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetForegroundWindow(hwnd);
}

// Re-flow a form after a resize or a bar change: the toolbar sizes itself
// along the top, the status bar along the bottom, and an MDI frame's
// client area fills what is left between them.
void layout_form(int handle) {
    FormsItem& f = g_items[handle];
    HWND tb = toolbar_of(handle);
    HWND sb = statusbar_of(handle);
    if (tb) SendMessageW(tb, TB_AUTOSIZE, 0, 0);
    if (sb) SendMessageW(sb, WM_SIZE, 0, 0);
    if (f.kind == "MDIFRAME" && f.mdi_client) {
        int top = 0, bottom = 0;
        RECT r;
        if (tb) { GetWindowRect(tb, &r); top = r.bottom - r.top; }
        if (sb) { GetWindowRect(sb, &r); bottom = r.bottom - r.top; }
        RECT cr;
        GetClientRect(f.hwnd, &cr);
        MoveWindow(f.mdi_client, 0, top, cr.right, cr.bottom - top - bottom, TRUE);
    }
}

void set_app_dark_menus(bool dark);

LRESULT form_default_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto hit = g_byhwnd.find(hwnd);
    if (hit != g_byhwnd.end()) {
        FormsItem& it = g_items[hit->second];
        if (it.kind == "MDIFRAME")
            return DefFrameProcW(hwnd, it.mdi_client, msg, wParam, lParam);
        if (it.kind == "MDICHILD")
            return DefMDIChildProcW(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ── Dark menu bar and status bar ────────────────────────────────
// Windows draws neither dark. The menu bar is painted through the
// undocumented WM_UAHDRAWMENU / WM_UAHDRAWMENUITEM messages DefWindowProc
// sends for it; the status bar paints itself in statusbar_proc.

std::set<int> g_dark_forms;
std::set<int> g_show_maximized;   // hidden forms whose placement says maximized

// The rectangle moved, and shrunk where it has to be, so that it lies within
// the work area of the monitor it overlaps most, or of the nearest one.
RECT fit_to_monitors(RECT r) {
    MONITORINFO mi = { sizeof(mi) };
    if (!GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi)) return r;
    const RECT& wa = mi.rcWork;
    int w = (std::min)((int)(r.right - r.left), (int)(wa.right - wa.left));
    int h = (std::min)((int)(r.bottom - r.top), (int)(wa.bottom - wa.top));
    int x = (std::max)((int)wa.left, (std::min)((int)r.left, (int)wa.right - w));
    int y = (std::max)((int)wa.top, (std::min)((int)r.top, (int)wa.bottom - h));
    return RECT{ x, y, x + w, y + h };
}

int show_command(int handle) {
    return g_show_maximized.erase(handle) ? SW_SHOWMAXIMIZED : SW_SHOW;
}

const COLORREF DARK_BAR_BACK = RGB(0x2B, 0x2B, 0x2B);
const COLORREF DARK_BAR_HOT  = RGB(0x41, 0x41, 0x41);
const COLORREF DARK_BAR_DOWN = RGB(0x50, 0x50, 0x50);
const COLORREF DARK_BAR_TEXT = RGB(0xE0, 0xE0, 0xE0);
const COLORREF DARK_BAR_GRAY = RGB(0x80, 0x80, 0x80);
const COLORREF DARK_BAR_LINE = RGB(0x45, 0x45, 0x45);

const UINT WM_UAHDRAWMENU     = 0x0091;
const UINT WM_UAHDRAWMENUITEM = 0x0092;

struct UahMenu { HMENU hmenu; HDC hdc; DWORD flags; };
struct UahMenuItem {
    int position;
    DWORD metrics[8];
    DWORD popup_metrics[5];
};
struct UahDrawMenuItem { DRAWITEMSTRUCT dis; UahMenu um; UahMenuItem umi; };

bool form_is_dark(HWND hwnd) {
    auto hit = g_byhwnd.find(hwnd);
    return hit != g_byhwnd.end() && g_dark_forms.count(hit->second) != 0;
}

void fill_solid(HDC dc, const RECT& rc, COLORREF c) {
    HBRUSH br = CreateSolidBrush(c);
    FillRect(dc, &rc, br);
    DeleteObject(br);
}

// The one-pixel light line Windows leaves between menu bar and client area.
void paint_menu_line(HWND hwnd) {
    MENUBARINFO mbi = { sizeof(mbi) };
    if (!GetMenu(hwnd) || !GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi)) return;
    RECT client, win;
    GetClientRect(hwnd, &client);
    MapWindowPoints(hwnd, nullptr, (POINT*)&client, 2);
    GetWindowRect(hwnd, &win);
    OffsetRect(&client, -win.left, -win.top);
    RECT line = client;
    line.bottom = line.top;
    line.top--;
    HDC dc = GetWindowDC(hwnd);
    fill_solid(dc, line, DARK_BAR_BACK);
    ReleaseDC(hwnd, dc);
}

// True when the message was a dark form's menu-bar paint and is answered.
bool dark_menu_message(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& out) {
    if (msg != WM_UAHDRAWMENU && msg != WM_UAHDRAWMENUITEM &&
        msg != WM_NCPAINT && msg != WM_NCACTIVATE) return false;
    if (!form_is_dark(hwnd)) return false;

    if (msg == WM_UAHDRAWMENU) {
        UahMenu* um = (UahMenu*)lParam;
        MENUBARINFO mbi = { sizeof(mbi) };
        if (!GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi)) return false;
        RECT win;
        GetWindowRect(hwnd, &win);
        RECT bar = mbi.rcBar;
        OffsetRect(&bar, -win.left, -win.top);
        fill_solid(um->hdc, bar, DARK_BAR_BACK);
        out = TRUE;
        return true;
    }

    if (msg == WM_UAHDRAWMENUITEM) {
        UahDrawMenuItem* d = (UahDrawMenuItem*)lParam;
        wchar_t label[256] = {};
        MENUITEMINFOW mii = { sizeof(mii) };
        mii.dwTypeData = label;
        mii.cch = 255;
        mii.fMask = MIIM_STRING | MIIM_FTYPE | MIIM_BITMAP;
        if (!GetMenuItemInfoW(d->um.hmenu, d->umi.position, TRUE, &mii) ||
            (mii.fType & MFT_BITMAP) || mii.hbmpItem)
            return false;   // bitmap items (MDI child buttons) keep the system drawing
        UINT st = d->dis.itemState;
        COLORREF back = DARK_BAR_BACK;
        if (st & (ODS_SELECTED | ODS_CHECKED)) back = DARK_BAR_DOWN;
        else if (st & ODS_HOTLIGHT) back = DARK_BAR_HOT;
        fill_solid(d->um.hdc, d->dis.rcItem, back);
        UINT fmt = DT_CENTER | DT_SINGLELINE | DT_VCENTER;
        if (st & ODS_NOACCEL) fmt |= DT_HIDEPREFIX;
        SetBkMode(d->um.hdc, TRANSPARENT);
        SetTextColor(d->um.hdc, (st & (ODS_GRAYED | ODS_DISABLED | ODS_INACTIVE))
                                    ? DARK_BAR_GRAY : DARK_BAR_TEXT);
        DrawTextW(d->um.hdc, label, -1, &d->dis.rcItem, fmt);
        out = TRUE;
        return true;
    }

    out = form_default_proc(hwnd, msg, wParam, lParam);
    paint_menu_line(hwnd);
    return true;
}

LRESULT CALLBACK statusbar_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                UINT_PTR, DWORD_PTR form_hwnd) {
    if ((msg == WM_PAINT || msg == WM_ERASEBKGND) && form_is_dark((HWND)form_hwnd)) {
        if (msg == WM_ERASEBKGND) return 1;
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT all;
        GetClientRect(hwnd, &all);
        fill_solid(dc, all, DARK_BAR_BACK);
        HFONT font = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
        HGDIOBJ old_font = font ? SelectObject(dc, font) : nullptr;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, DARK_BAR_TEXT);
        int parts = (int)SendMessageW(hwnd, SB_GETPARTS, 0, 0);
        for (int i = 0; i < parts; i++) {
            RECT rc;
            if (!SendMessageW(hwnd, SB_GETRECT, i, (LPARAM)&rc)) continue;
            int len = LOWORD(SendMessageW(hwnd, SB_GETTEXTLENGTHW, i, 0));
            std::wstring w(len + 1, 0);
            SendMessageW(hwnd, SB_GETTEXTW, i, (LPARAM)&w[0]);
            w.resize(len);
            RECT text_rc = rc;
            text_rc.left += 6;
            DrawTextW(dc, w.c_str(), -1, &text_rc,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            if (i < parts - 1) {
                RECT sep = { rc.right - 1, rc.top + 3, rc.right, rc.bottom - 3 };
                fill_solid(dc, sep, DARK_BAR_LINE);
            }
        }
        if (old_font) SelectObject(dc, old_font);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, statusbar_proc, 1);
    return DefSubclassProc(hwnd, msg, wp, lp);
}

// ── Window class / WndProc ──────────────────────────────────────

LRESULT CALLBACK form_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    LRESULT dark_out = 0;
    if (dark_menu_message(hwnd, msg, wParam, lParam, dark_out)) return dark_out;
    switch (msg) {
        case WM_ACTIVATE: {
            auto hit = g_byhwnd.find(hwnd);
            if (hit != g_byhwnd.end())
                queue_event(g_items[hit->second].name,
                            LOWORD(wParam) == WA_INACTIVE ? "DEACTIVATE" : "ACTIVATE",
                            info_map(g_items[hit->second]));
            break;
        }

        case WM_COMMAND: {
            HWND ctl = (HWND)lParam;
            if (!ctl) {
                // menu item or accelerator: the command id is the handle
                auto mit = g_items.find((int)LOWORD(wParam));
                if (mit != g_items.end() && mit->second.kind == "MENU") {
                    queue_event(mit->second.name, "CLICK", info_map(mit->second));
                    return 0;
                }
                // not ours: a maximized MDI child's caption buttons arrive
                // here as system command ids - DefFrameProc must see them
                break;
            }
            auto hit = g_byhwnd.find(ctl);
            if (hit == g_byhwnd.end()) break;
            FormsItem& it = g_items[hit->second];
            int code = HIWORD(wParam);

            if (it.kind == "TOOLBAR") {
                auto bit = g_items.find((int)LOWORD(wParam));
                if (bit != g_items.end() && bit->second.kind == "TOOLBTN") {
                    Value m = info_map(bit->second);
                    if (SendMessageW(ctl, TB_ISBUTTONCHECKED, LOWORD(wParam), 0))
                        m.as_object()->set("checked", Value::make_bool(true));
                    queue_event(bit->second.name, "CLICK", m);
                }
                return 0;
            }

            if (it.kind == "BUTTON" && code == BN_CLICKED) {
                queue_event(it.name, "CLICK", info_map(it));
            } else if ((it.kind == "CHECKBOX" || it.kind == "RADIO") && code == BN_CLICKED) {
                Value m = info_map(it);
                m.as_object()->set("checked",
                    Value::make_bool(SendMessageW(ctl, BM_GETCHECK, 0, 0) == BST_CHECKED));
                queue_event(it.name, "CLICK", m);
            } else if ((it.kind == "TEXTBOX" || it.kind == "RICHTEXT") && code == EN_CHANGE) {
                Value m = info_map(it);
                m.as_object()->set("text", Value::make_string(get_hwnd_text(ctl)));
                queue_event(it.name, "CHANGE", m);
            } else if (it.kind == "LISTBOX" && (code == LBN_SELCHANGE || code == LBN_DBLCLK)) {
                int idx = (int)SendMessageW(ctl, LB_GETCURSEL, 0, 0);
                Value m = info_map(it);
                m.as_object()->set("index", Value::make_i64(idx));
                if (idx >= 0) {
                    int len = (int)SendMessageW(ctl, LB_GETTEXTLEN, idx, 0);
                    std::wstring w(len + 1, 0);
                    SendMessageW(ctl, LB_GETTEXT, idx, (LPARAM)&w[0]);
                    w.resize(len);
                    m.as_object()->set("text", Value::make_string(narrow(w)));
                }
                queue_event(it.name, code == LBN_DBLCLK ? "DBLCLICK" : "CLICK", m);
            } else if (it.kind == "UPDOWN" && code == EN_CHANGE) {
                Value m = info_map(it);
                m.as_object()->set("value",
                    Value::make_i64((int)SendMessageW(it.hwnd, UDM_GETPOS32, 0, 0)));
                queue_event(it.name, "CHANGE", m);
            } else if (it.kind == "COMBO" && code == CBN_SELCHANGE) {
                int idx = (int)SendMessageW(ctl, CB_GETCURSEL, 0, 0);
                Value m = info_map(it);
                m.as_object()->set("index", Value::make_i64(idx));
                if (idx >= 0) {
                    int len = (int)SendMessageW(ctl, CB_GETLBTEXTLEN, idx, 0);
                    std::wstring w(len + 1, 0);
                    SendMessageW(ctl, CB_GETLBTEXT, idx, (LPARAM)&w[0]);
                    w.resize(len);
                    m.as_object()->set("text", Value::make_string(narrow(w)));
                }
                queue_event(it.name, "CHANGE", m);
            }
            return 0;
        }

        case WM_DROPFILES: {
            auto hit = g_byhwnd.find(hwnd);
            if (hit != g_byhwnd.end()) queue_drop(g_items[hit->second], (HDROP)wParam);
            else DragFinish((HDROP)wParam);
            return 0;
        }

        case WM_TIMER: {
            auto it = g_items.find((int)wParam);
            if (it != g_items.end() && it->second.kind == "TIMER")
                queue_event(it->second.name, "TICK", info_map(it->second));
            return 0;
        }

        case WM_SIZE: {
            auto hit = g_byhwnd.find(hwnd);
            if (hit != g_byhwnd.end()) {
                FormsItem& it = g_items[hit->second];
                Value m = info_map(it);
                m.as_object()->set("width", Value::make_i64(lg(LOWORD(lParam))));
                m.as_object()->set("height", Value::make_i64(lg(HIWORD(lParam))));
                queue_event(it.name, "RESIZE", m);
                if (it.kind == "MDIFRAME") {
                    // own layout (toolbar strip + client below it) - skip
                    // DefFrameProc, which would size the client full-height
                    layout_form(hit->second);
                    return 0;
                }
                if (toolbar_of(hit->second) || statusbar_of(hit->second))
                    layout_form(hit->second);
            }
            // fall through: DefMDIChildProc maintains the maximized state
            break;
        }

        case WM_NOTIFY: {
            NMHDR* nm = (NMHDR*)lParam;
            if (!nm) break;
            if (nm->code == TTN_GETDISPINFOW) {
                NMTTDISPINFOW* di = (NMTTDISPINFOW*)lParam;
                auto tit = g_tooltips.find((int)di->hdr.idFrom);
                if (tit != g_tooltips.end()) {
                    std::wstring w = widen(tit->second);
                    wcsncpy(di->szText, w.c_str(), 79);
                    di->szText[79] = 0;
                }
                return 0;
            }
            auto hit = g_byhwnd.find(nm->hwndFrom);
            if (hit == g_byhwnd.end()) break;
            FormsItem& it = g_items[hit->second];

            if (it.kind == "LISTVIEW") {
                if (nm->code == LVN_ITEMCHANGED) {
                    NMLISTVIEW* lv = (NMLISTVIEW*)lParam;
                    if ((lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED)) {
                        Value m = info_map(it);
                        m.as_object()->set("index", Value::make_i64(lv->iItem));
                        m.as_object()->set("text",
                            Value::make_string(lv_cell_text(nm->hwndFrom, lv->iItem, 0)));
                        queue_event(it.name, "CLICK", m);
                    }
                } else if (nm->code == NM_DBLCLK) {
                    NMITEMACTIVATE* ia = (NMITEMACTIVATE*)lParam;
                    if (ia->iItem >= 0) {
                        Value m = info_map(it);
                        m.as_object()->set("index", Value::make_i64(ia->iItem));
                        m.as_object()->set("text",
                            Value::make_string(lv_cell_text(nm->hwndFrom, ia->iItem, 0)));
                        queue_event(it.name, "DBLCLICK", m);
                    }
                }
                return 0;
            }
            if (it.kind == "TREEVIEW") {
                if (nm->code == TVN_SELCHANGEDW) {
                    NMTREEVIEWW* tv = (NMTREEVIEWW*)lParam;
                    auto nit = g_nodes_by_item.find(tv->itemNew.hItem);
                    Value m = info_map(it);
                    m.as_object()->set("node",
                        Value::make_i64(nit != g_nodes_by_item.end() ? nit->second : 0));
                    m.as_object()->set("text",
                        Value::make_string(tv_item_text(nm->hwndFrom, tv->itemNew.hItem)));
                    queue_event(it.name, "CLICK", m);
                } else if (nm->code == NM_DBLCLK) {
                    HTREEITEM sel = (HTREEITEM)SendMessageW(nm->hwndFrom, TVM_GETNEXTITEM,
                                                            TVGN_CARET, 0);
                    if (sel) {
                        auto nit = g_nodes_by_item.find(sel);
                        Value m = info_map(it);
                        m.as_object()->set("node",
                            Value::make_i64(nit != g_nodes_by_item.end() ? nit->second : 0));
                        m.as_object()->set("text",
                            Value::make_string(tv_item_text(nm->hwndFrom, sel)));
                        queue_event(it.name, "DBLCLICK", m);
                    }
                }
                return 0;
            }
            if (it.kind == "TABS" && nm->code == TCN_SELCHANGE) {
                apply_tab_visibility(hit->second);
                Value m = info_map(it);
                m.as_object()->set("index",
                    Value::make_i64((int)SendMessageW(nm->hwndFrom, TCM_GETCURSEL, 0, 0)));
                queue_event(it.name, "CHANGE", m);
                return 0;
            }
            if (it.kind == "DATETIME" && nm->code == DTN_DATETIMECHANGE) {
                NMDATETIMECHANGE* dc = (NMDATETIMECHANGE*)lParam;
                Value m = info_map(it);
                if (dc->dwFlags == GDT_VALID)
                    m.as_object()->set("value",
                        Value::make_f64(systime_to_epoch(dc->st)));
                queue_event(it.name, "CHANGE", m);
                return 0;
            }
            break;
        }

        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)wParam;
            LRESULT own;
            if (ctl_color(hdc, (HWND)lParam, own)) return own;
            auto sit = g_byhwnd.find((HWND)lParam);
            if (sit != g_byhwnd.end() && g_items[sit->second].kind == "SHAPE") {
                auto bit = g_shape_brushes.find(sit->second);
                if (bit != g_shape_brushes.end()) return (LRESULT)bit->second;
            }
            SetBkMode(hdc, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }

        case WM_HSCROLL:
        case WM_VSCROLL: {
            HWND ctl = (HWND)lParam;
            if (!ctl) break;
            auto sit = g_byhwnd.find(ctl);
            if (sit != g_byhwnd.end() && g_items[sit->second].kind == "SLIDER") {
                FormsItem& it = g_items[sit->second];
                Value m = info_map(it);
                m.as_object()->set("value",
                    Value::make_i64((int)SendMessageW(ctl, TBM_GETPOS, 0, 0)));
                queue_event(it.name, "CHANGE", m);
            }
            return 0;
        }

        // Windows asks the parent for a child's colours, so this is where a
        // control's FORECOLOR and BACKCOLOR are answered. A themed push button
        // draws itself and ignores the answer - same as VB6, where a button
        // needed Style = Graphical before BackColor did anything.
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLORLISTBOX: {
            LRESULT own;
            if (ctl_color((HDC)wParam, (HWND)lParam, own)) return own;
            break;
        }

        case WM_ERASEBKGND: {
            auto hit2 = g_byhwnd.find(hwnd);
            if (hit2 != g_byhwnd.end()) {
                auto bb = g_back_brush.find(hit2->second);
                if (bb != g_back_brush.end()) {
                    RECT rc;
                    GetClientRect(hwnd, &rc);
                    FillRect((HDC)wParam, &rc, bb->second);
                    return 1;
                }
            }
            break;
        }

        case WM_MOUSEWHEEL: {
            // The wheel goes to the focus and climbs to the form; a picture
            // under the pointer that is looked at gets it instead.
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            HWND under = WindowFromPoint(pt);
            auto uh = g_byhwnd.find(under);
            if (uh != g_byhwnd.end() && g_items[uh->second].kind == "PICTURE" &&
                picture_viewing(uh->second) && under != hwnd) {
                SendMessageW(under, WM_MOUSEWHEEL, wParam, lParam);
                return 0;
            }
            break;
        }

        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_MOUSEMOVE: {
            auto hit = g_byhwnd.find(hwnd);
            if (hit != g_byhwnd.end()) {
                FormsItem& it = g_items[hit->second];
                int btn = (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) ? 2
                        : (msg == WM_MOUSEMOVE) ? 0 : 1;
                const char* ev = (msg == WM_MOUSEMOVE) ? "MOUSEMOVE"
                    : (msg == WM_LBUTTONUP || msg == WM_RBUTTONUP) ? "MOUSEUP" : "MOUSEDOWN";
                queue_mouse(it, ev, btn, lParam);
            }
            break;
        }

        case WM_CLOSE: {
            // The one event that cannot be queued. A handler has to run while
            // the window is still there: it may want to read its own fields
            // before saving them, and it may want to refuse outright. Setting
            // e[0]{"cancel"} keeps the form open, which is what VB6 spelled
            // Form_QueryUnload(Cancel).
            auto hit = g_byhwnd.find(hwnd);
            if (hit != g_byhwnd.end()) {
                FormsItem& f = g_items[hit->second];
                std::string handler = f.name + "_UNLOAD";
                if (g_vm && g_vm->event_handlers.count(handler)) {
                    Value info = info_map(f);
                    info.as_object()->set("cancel", Value::make_bool(false));
                    g_vm->event_raise(handler, { info });
                    Value* c = info.as_object()->get("cancel");
                    if (c && c->to_bool()) return 0;
                }
            }
            DestroyWindow(hwnd);
            return 0;
        }

        case WM_DESTROY: {
            auto hit = g_byhwnd.find(hwnd);
            if (hit != g_byhwnd.end()) {
                int form_handle = hit->second;
                bool counts = g_items[form_handle].kind != "MDICHILD";
                // Transitive cascade: a dying MDI frame takes its children,
                // and each child takes its own controls and menu items.
                std::unordered_set<int> dying = { form_handle };
                bool grew = true;
                while (grew) {
                    grew = false;
                    for (auto& [h2, it2] : g_items)
                        if (!dying.count(h2) && dying.count(it2.form) && is_form_kind(it2.kind)) {
                            dying.insert(h2);
                            grew = true;
                        }
                }
                for (auto it = g_items.begin(); it != g_items.end();) {
                    if (dying.count(it->first) || dying.count(it->second.form)) {
                        if (is_form_kind(it->second.kind) && it->second.haccel)
                            DestroyAcceleratorTable(it->second.haccel);
                        g_tooltips.erase(it->first);
                        auto bru = g_shape_brushes.find(it->first);
                        if (bru != g_shape_brushes.end()) {
                            DeleteObject(bru->second);
                            g_shape_brushes.erase(bru);
                        }
                        auto pic = g_pictures.find(it->first);
                        if (pic != g_pictures.end()) {
                            DeleteObject(pic->second);
                            g_pictures.erase(pic);
                        }
                        auto pview = g_picviews.find(it->first);
                        if (pview != g_picviews.end()) {
                            picview_free(pview->second);
                            g_picviews.erase(pview);
                        }
                        history_clear(it->first);
                        auto bb2 = g_back_brush.find(it->first);
                        if (bb2 != g_back_brush.end()) {
                            DeleteObject(bb2->second);
                            g_back_brush.erase(bb2);
                        }
                        auto fnt = g_fonts.find(it->first);
                        if (fnt != g_fonts.end()) {
                            DeleteObject(fnt->second);
                            g_fonts.erase(fnt);
                        }
                        g_fore.erase(it->first);
                        g_back.erase(it->first);
                        g_dark_forms.erase(it->first);
                        g_tags.erase(it->first);
                        g_ctl_tips.erase(it->first);
                        g_cursors.erase(it->first);
                        auto tw = g_tip_wnd.find(it->first);
                        if (tw != g_tip_wnd.end()) {
                            if (IsWindow(tw->second)) DestroyWindow(tw->second);
                            g_tip_wnd.erase(tw);
                        }
                        if (it->second.buddy) g_byhwnd.erase(it->second.buddy);
                        if (it->second.hwnd && it->second.kind != "TOOLBTN")
                            g_byhwnd.erase(it->second.hwnd);
                        g_shape_held.erase(it->second.hwnd);
                        g_tab_pages.erase(it->first);
                        for (auto nit = g_tree_nodes.begin(); nit != g_tree_nodes.end();) {
                            if (nit->second.tree == it->first) {
                                g_nodes_by_item.erase(nit->second.hitem);
                                nit = g_tree_nodes.erase(nit);
                            } else {
                                ++nit;
                            }
                        }
                        it = g_items.erase(it);
                    } else {
                        ++it;
                    }
                }
                set_app_dark_menus(!g_dark_forms.empty());
                // No PostQuitMessage: FORM.RUN and FORM.DOEVENTS re-check
                // g_open_forms after every dispatch, and a queued WM_QUIT
                // would leak into whichever message loop runs next. MDI
                // children never count toward the open-form total.
                if (counts && --g_open_forms < 0) g_open_forms = 0;
            }
            return 0;
        }
    }
    return form_default_proc(hwnd, msg, wParam, lParam);
}

const wchar_t* FORM_CLASS = L"JDBForm";

void ensure_class() {
    static bool done = false;
    if (done) return;

    // Compiled .exes carry no application manifest, so common-controls v6
    // (visual styles) would never activate. shell32 ships a v6 manifest
    // as resource 124 - activate it for this thread and leave it active.
    // Redundant but harmless when the host exe is already manifested.
    ACTCTXW ac = { sizeof(ac) };
    wchar_t sysdir[MAX_PATH];
    std::wstring shell;
    if (GetSystemDirectoryW(sysdir, MAX_PATH)) {
        shell = std::wstring(sysdir) + L"\\shell32.dll";
        ac.lpSource = shell.c_str();
        ac.lpResourceName = MAKEINTRESOURCEW(124);
        ac.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID;
        HANDLE actx = CreateActCtxW(&ac);
        if (actx != INVALID_HANDLE_VALUE) {
            ULONG_PTR cookie = 0;
            ActivateActCtx(actx, &cookie);
        }
    }

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);

    HDC screen = GetDC(nullptr);
    if (screen) {
        g_dpi = GetDeviceCaps(screen, LOGPIXELSX);
        if (g_dpi <= 0) g_dpi = 96;
        ReleaseDC(nullptr, screen);
    }

    WNDCLASSW wc = {};
    wc.lpfnWndProc   = form_wndproc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.hCursor       = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    // No class icon: each form sets its own, so a fixed dialog can show none.
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = FORM_CLASS;
    RegisterClassW(&wc);

    WNDCLASSW cc = wc;
    cc.hIcon = app_icon();
    cc.lpszClassName = L"JDBMDIChild";
    RegisterClassW(&cc);

    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
        g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    done = true;
}

// ── Creation helpers ────────────────────────────────────────────

// Defined in the loader section below; every creation path binds the
// <NAME>_<EVENT> handlers that exist in the program, VB6-style.
void bind_handlers(const std::string& ctl_name, const std::string& kind);

// ── Control subclass: focus, keyboard, mouse ────────────────────
// A Win32 control keeps these messages to itself - WM_SETFOCUS, WM_CHAR and
// the mouse buttons never reach the parent - so without a subclass none of
// this vocabulary can be offered at all. queue_event drops anything nobody
// has a handler for, so an unused control costs one map lookup per message.

void queue_mods(Value& m) {
    m.as_object()->set("shift", Value::make_bool((GetKeyState(VK_SHIFT)   & 0x8000) != 0));
    m.as_object()->set("ctrl",  Value::make_bool((GetKeyState(VK_CONTROL) & 0x8000) != 0));
    m.as_object()->set("alt",   Value::make_bool((GetKeyState(VK_MENU)    & 0x8000) != 0));
}

void queue_key(const FormsItem& it, const char* ev, int code) {
    Value m = info_map(it);
    m.as_object()->set("key", Value::make_i64(code));
    queue_mods(m);
    queue_event(it.name, ev, std::move(m));
}

void queue_mouse(const FormsItem& it, const char* ev, int button, LPARAM lp) {
    Value m = info_map(it);
    m.as_object()->set("button", Value::make_i64(button));
    // logical units, like every other coordinate the FORM API takes
    m.as_object()->set("x", Value::make_i64(lg((int)(short)LOWORD(lp))));
    m.as_object()->set("y", Value::make_i64(lg((int)(short)HIWORD(lp))));
    if (it.kind == "PICTURE") {
        auto hit = g_byhwnd.find(it.hwnd);
        if (hit != g_byhwnd.end() && picture_viewing(hit->second)) {
            double ix, iy;
            picture_image_point(hit->second, (short)LOWORD(lp), (short)HIWORD(lp), ix, iy);
            m.as_object()->set("imagex", Value::make_f64(ix));
            m.as_object()->set("imagey", Value::make_f64(iy));
        }
    }
    queue_mods(m);
    queue_event(it.name, ev, std::move(m));
}

// Files dropped from Explorer: the paths, plus where they landed in logical
// units of the window that took them.
void queue_drop(const FormsItem& it, HDROP drop) {
    Value files = Value::make_array();
    UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < n; i++) {
        UINT len = DragQueryFileW(drop, i, nullptr, 0);
        std::wstring w(len + 1, 0);
        DragQueryFileW(drop, i, &w[0], len + 1);
        w.resize(len);
        files.as_array()->elements.push_back(Value::make_string(narrow(w)));
    }
    POINT pt = {};
    DragQueryPoint(drop, &pt);
    DragFinish(drop);
    Value m = info_map(it);
    m.as_object()->set("files", files);
    m.as_object()->set("x", Value::make_i64(lg(pt.x)));
    m.as_object()->set("y", Value::make_i64(lg(pt.y)));
    queue_mods(m);
    queue_event(it.name, "DROPFILES", std::move(m));
}

LRESULT CALLBACK ctl_sub_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                              UINT_PTR, DWORD_PTR) {
    auto hit = g_byhwnd.find(hwnd);
    if (hit != g_byhwnd.end() && g_items[hit->second].kind == "PICTURE") {
        int handle = hit->second;
        FormsItem& it = g_items[handle];
        bool viewing = picture_viewing(handle);
        switch (msg) {
            case WM_SIZE: {
                auto pv = g_picviews.find(handle);
                if (pv != g_picviews.end() && pv->second.full) {
                    if (viewing) InvalidateRect(hwnd, nullptr, FALSE);
                    else picview_apply_stretch(handle, pv->second);
                }
                break;
            }
            case WM_TIMER:
                if (wp == kPicRescaleTimer) {
                    KillTimer(hwnd, kPicRescaleTimer);
                    PicView& pv = g_picviews[handle];
                    pv.stale = false;
                    picview_drop_cache(pv);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                break;
            case WM_NCHITTEST:
                // A STATIC lets the mouse through to the form; a picture
                // that is looked at takes it.
                if (viewing) return HTCLIENT;
                break;
            case WM_ERASEBKGND:
                if (viewing) return 1;
                break;
            case WM_PAINT:
                if (viewing) {
                    picview_paint(hwnd, handle, g_picviews[handle]);
                    return 0;
                }
                break;
            case WM_GETDLGCODE:
                if (viewing) return DLGC_WANTARROWS | DLGC_WANTCHARS;
                break;
            case WM_LBUTTONDOWN:
            case WM_RBUTTONDOWN:
                if (viewing) {
                    SetFocus(hwnd);
                    if (msg == WM_LBUTTONDOWN) {
                        g_shape_held.insert(hwnd);
                        SetCapture(hwnd);
                    }
                }
                break;
            case WM_LBUTTONUP:
                if (g_shape_held.erase(hwnd)) {
                    queue_mouse(it, "MOUSEUP", 1, lp);
                    if (GetCapture() == hwnd) ReleaseCapture();
                    return 0;
                }
                break;
            case WM_LBUTTONDBLCLK:
                if (viewing) {
                    queue_mouse(it, "DBLCLICK", 1, lp);
                    return 0;
                }
                break;
            case WM_MOUSEWHEEL:
                if (viewing) {
                    POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
                    // With the focus here and the pointer over another
                    // picture that is looked at, the wheel is that one's.
                    HWND under = WindowFromPoint(pt);
                    auto uh = g_byhwnd.find(under);
                    if (under != hwnd && uh != g_byhwnd.end() &&
                        g_items[uh->second].kind == "PICTURE" && picture_viewing(uh->second))
                        return SendMessageW(under, WM_MOUSEWHEEL, wp, lp);
                    ScreenToClient(hwnd, &pt);
                    Value m = info_map(it);
                    m.as_object()->set("delta", Value::make_f64(GET_WHEEL_DELTA_WPARAM(wp) / (double)WHEEL_DELTA));
                    m.as_object()->set("x", Value::make_i64(lg(pt.x)));
                    m.as_object()->set("y", Value::make_i64(lg(pt.y)));
                    double ix, iy;
                    picture_image_point(handle, pt.x, pt.y, ix, iy);
                    m.as_object()->set("imagex", Value::make_f64(ix));
                    m.as_object()->set("imagey", Value::make_f64(iy));
                    queue_mods(m);
                    queue_event(it.name, "MOUSEWHEEL", std::move(m));
                    return 0;
                }
                break;
            default: break;
        }
    }
    if (hit != g_byhwnd.end()) {
        FormsItem& it = g_items[hit->second];
        switch (msg) {
            case WM_SETFOCUS:    queue_event(it.name, "GOTFOCUS", info_map(it)); break;
            case WM_KILLFOCUS:   queue_event(it.name, "LOSTFOCUS", info_map(it)); break;
            case WM_KEYDOWN:     queue_key(it, "KEYDOWN", (int)wp); break;
            case WM_KEYUP:       queue_key(it, "KEYUP", (int)wp); break;
            case WM_LBUTTONDOWN:
                // A shape keeps the mouse while the button is down, so it can
                // be dragged (a splitter bar) past the controls beside it.
                if (it.kind == "SHAPE") {
                    g_shape_held.insert(hwnd);
                    SetCapture(hwnd);
                }
                queue_mouse(it, "MOUSEDOWN", 1, lp);
                break;
            case WM_LBUTTONUP:
                g_shape_held.erase(hwnd);
                queue_mouse(it, "MOUSEUP", 1, lp);
                if (it.kind == "SHAPE" && GetCapture() == hwnd) ReleaseCapture();
                break;
            case WM_CAPTURECHANGED:
                // The mouse was taken away mid-drag (a dialog, Alt+Tab): the
                // drag ends where the pointer is, as if the button came up.
                if (g_shape_held.erase(hwnd)) {
                    POINT pt;
                    GetCursorPos(&pt);
                    ScreenToClient(hwnd, &pt);
                    queue_mouse(it, "MOUSEUP", 1, MAKELPARAM((WORD)(short)pt.x, (WORD)(short)pt.y));
                }
                break;
            case WM_RBUTTONDOWN: queue_mouse(it, "MOUSEDOWN", 2, lp); break;
            case WM_RBUTTONUP:   queue_mouse(it, "MOUSEUP", 2, lp); break;
            case WM_MOUSEMOVE:   queue_mouse(it, "MOUSEMOVE", 0, lp); break;
            case WM_GETDLGCODE:
                if (g_accepts_tab.count(hit->second)) {
                    LRESULT code = DefSubclassProc(hwnd, msg, wp, lp);
                    MSG* m = (MSG*)lp;
                    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                    if (m && m->message == WM_KEYDOWN && m->wParam == VK_TAB && !ctrl)
                        code |= DLGC_WANTMESSAGE;
                    return code | DLGC_WANTTAB;
                }
                break;
            case WM_CHAR:
                // A rich edit inside a dialog keeps a plain Tab for focus
                // moves; typed into the text here, it stays undoable.
                if (wp == L'\t' && g_accepts_tab.count(hit->second) &&
                    !(GetKeyState(VK_CONTROL) & 0x8000)) {
                    queue_key(it, "KEYPRESS", (int)wp);
                    SendMessageW(hwnd, EM_REPLACESEL, TRUE, (LPARAM)L"\t");
                    return 0;
                }
                queue_key(it, "KEYPRESS", (int)wp);
                break;
            case WM_DROPFILES:   queue_drop(it, (HDROP)wp); return 0;
            case WM_SETCURSOR: {
                auto cur = g_cursors.find(hit->second);
                if (cur != g_cursors.end()) {
                    SetCursor(cur->second);
                    return TRUE;
                }
                break;
            }
            default: break;
        }
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

bool ctl_color(HDC hdc, HWND ctl, LRESULT& out) {
    auto cit = g_byhwnd.find(ctl);
    if (cit == g_byhwnd.end()) return false;
    int ch = cit->second;
    auto f = g_fore.find(ch);
    auto b = g_back.find(ch);
    if (f == g_fore.end() && b == g_back.end()) return false;
    if (f != g_fore.end()) SetTextColor(hdc, rgb_to_colorref(f->second));
    if (b != g_back.end()) {
        SetBkColor(hdc, rgb_to_colorref(b->second));
        out = (LRESULT)g_back_brush[ch];
        return true;
    }
    // colour on the text only: let whatever is behind the control show through
    SetBkMode(hdc, TRANSPARENT);
    auto fb = g_back_brush.find(g_items[ch].form);
    out = (LRESULT)(fb != g_back_brush.end() ? fb->second : GetSysColorBrush(COLOR_BTNFACE));
    return true;
}

int store_item(HWND hwnd, const std::string& name, const std::string& kind, int form) {
    int h = g_next_handle++;
    g_items[h] = { hwnd, upname(name), kind, form };
    if (hwnd) g_byhwnd[hwnd] = h;
    return h;
}

int create_control(int frm, const std::string& name, const wchar_t* cls,
                   const std::string& text, DWORD style, DWORD exstyle,
                   int x, int y, int w, int h, const std::string& kind) {
    FormsItem& f = form_of(frm, ("FORM." + kind).c_str());
    int handle = g_next_handle;   // reserved below by store_item
    HWND ctl = CreateWindowExW(exstyle, cls, widen(text).c_str(),
                               WS_CHILD | WS_VISIBLE | style,
                               px(x), px(y), px(w), px(h), f.hwnd,
                               (HMENU)(INT_PTR)handle,
                               GetModuleHandleW(nullptr), nullptr);
    if (!ctl)
        throw std::runtime_error("FORM." + kind + ": CreateWindow failed for '" + name + "'");
    if (g_font) SendMessageW(ctl, WM_SETFONT, (WPARAM)g_font, TRUE);
    int stored = store_item(ctl, name, kind, frm);
    SetWindowSubclass(ctl, ctl_sub_proc, 1, 0);
    bind_handlers(g_items[stored].name, kind);
    return stored;
}

int do_create_form(const std::string& title, int cw, int ch, const std::string& name,
                   bool mdi_frame = false) {
    ensure_class();
    int dcw = px(cw), dch = px(ch);
    RECT rc = { 0, 0, dcw, dch };
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;

    HWND hwnd = CreateWindowExW(0, FORM_CLASS, widen(title).c_str(),
                                WS_OVERLAPPEDWINDOW,
                                (sw - ww) / 2, (sh - wh) / 2, ww, wh,
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!hwnd) throw std::runtime_error("FORM.CREATE: CreateWindow failed");
    if (HICON icon = app_icon()) {
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
    }

    // AdjustWindowRect assumes 96-DPI frame metrics, which undersizes the
    // client area on a scaled display - measure and correct exactly.
    RECT cr;
    GetClientRect(hwnd, &cr);
    int dw = dcw - (cr.right - cr.left), dh = dch - (cr.bottom - cr.top);
    if (dw != 0 || dh != 0) {
        RECT wr;
        GetWindowRect(hwnd, &wr);
        SetWindowPos(hwnd, nullptr, 0, 0,
                     wr.right - wr.left + dw, wr.bottom - wr.top + dh,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    g_open_forms++;
    g_last_form = hwnd;
    int handle = store_item(hwnd, name, mdi_frame ? "MDIFRAME" : "FORM", 0);
    bind_handlers(g_items[handle].name, g_items[handle].kind);
    if (mdi_frame) {
        CLIENTCREATESTRUCT ccs = { nullptr, 50000 };
        g_items[handle].mdi_client = CreateWindowExW(
            0, L"MDICLIENT", nullptr,
            WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | MDIS_ALLCHILDSTYLES,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)1,
            GetModuleHandleW(nullptr), &ccs);
        RECT cr2;
        GetClientRect(hwnd, &cr2);
        MoveWindow(g_items[handle].mdi_client, 0, 0, cr2.right, cr2.bottom, TRUE);
    }
    return handle;
}

int do_create_child(int frame, const std::string& title, int cw, int ch,
                    const std::string& name) {
    FormsItem& f = item_of(frame, "FORM.CHILD");
    if (f.kind != "MDIFRAME" || !f.mdi_client)
        throw std::runtime_error("FORM.CHILD: handle " + std::to_string(frame) +
                                 " is not an MDI frame (use FORM.MDI)");
    HWND hwnd = CreateWindowExW(WS_EX_MDICHILD, L"JDBMDIChild", widen(title).c_str(),
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, px(cw), px(ch),
                                f.mdi_client, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!hwnd) throw std::runtime_error("FORM.CHILD: CreateWindow failed");
    int handle = store_item(hwnd, name, "MDICHILD", frame);
    bind_handlers(g_items[handle].name, "MDICHILD");
    queue_event(g_items[handle].name, "LOAD", info_map(g_items[handle]));
    return handle;
}

int arg_int(const std::vector<Value>& args, size_t i) { return (int)args[i].to_int(); }

std::string arg_str(const std::vector<Value>& args, size_t i, const char* who) {
    if (args[i].type != ValueType::STRING)
        throw std::runtime_error(std::string(who) + ": argument " + std::to_string(i + 1) + " must be a string");
    return args[i].as_string()->data;
}

// ── Message pumping ─────────────────────────────────────────────

// Pump one message, returns FALSE on WM_QUIT. Menu accelerators and the
// MDI system keys (Ctrl+F4/F6) go first; Tab/arrow navigation then runs
// through IsDialogMessage against the active MDI child or the top-level
// window the message belongs to.
bool pump_one(MSG& msg) {
    if (msg.message == WM_QUIT) return false;
    HWND root = GetAncestor(msg.hwnd, GA_ROOT);
    auto rit = root ? g_byhwnd.find(root) : g_byhwnd.end();
    if (rit != g_byhwnd.end()) {
        FormsItem& rf = g_items[rit->second];
        if (rf.kind == "MDIFRAME" && rf.mdi_client &&
            TranslateMDISysAccel(rf.mdi_client, &msg)) return true;
        if (rf.haccel && TranslateAcceleratorW(root, rf.haccel, &msg)) return true;
        HWND dlg = root;
        if (rf.kind == "MDIFRAME" && rf.mdi_client) {
            HWND active = (HWND)SendMessageW(rf.mdi_client, WM_MDIGETACTIVE, 0, 0);
            if (active) dlg = active;
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return true;
    }
    if (!root || !IsDialogMessageW(root, &msg)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

// ── INPUTBOX$ modal dialog ──────────────────────────────────────

struct InputBoxState {
    HWND edit = nullptr;
    bool done = false;
    bool ok   = false;
};
InputBoxState* g_ibox = nullptr;

LRESULT CALLBACK inputbox_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_COMMAND && g_ibox) {
        int id = LOWORD(wParam);
        if (id == IDOK)     { g_ibox->ok = true;  g_ibox->done = true; return 0; }
        if (id == IDCANCEL) { g_ibox->ok = false; g_ibox->done = true; return 0; }
    }
    if (msg == WM_CLOSE && g_ibox) { g_ibox->ok = false; g_ibox->done = true; return 0; }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

std::string run_inputbox(const std::string& prompt, const std::string& title,
                         const std::string& deflt) {
    ensure_class();
    static bool cls_done = false;
    if (!cls_done) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc   = inputbox_wndproc;
        wc.hInstance     = GetModuleHandleW(nullptr);
        wc.hCursor       = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"JDBInputBox";
        RegisterClassW(&wc);
        cls_done = true;
    }

    HWND owner = g_last_form && IsWindow(g_last_form) ? g_last_form : nullptr;
    const int W = 380, H = 150;
    RECT rc = { 0, 0, px(W), px(H) };
    AdjustWindowRectEx(&rc, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME);
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;

    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"JDBInputBox", widen(title).c_str(),
                               WS_CAPTION | WS_SYSMENU | WS_POPUP,
                               (sw - ww) / 2, (sh - wh) / 2, ww, wh,
                               owner, nullptr, GetModuleHandleW(nullptr), nullptr);

    HINSTANCE inst = GetModuleHandleW(nullptr);
    HWND lbl  = CreateWindowExW(0, L"STATIC", widen(prompt).c_str(),
                                WS_CHILD | WS_VISIBLE,
                                px(12), px(12), px(W - 24), px(40),
                                dlg, nullptr, inst, nullptr);
    HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", widen(deflt).c_str(),
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                px(12), px(60), px(W - 24), px(24),
                                dlg, nullptr, inst, nullptr);
    HWND okb  = CreateWindowExW(0, L"BUTTON", L"OK",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                px(W - 180), px(100), px(80), px(26),
                                dlg, (HMENU)IDOK, inst, nullptr);
    HWND cnb  = CreateWindowExW(0, L"BUTTON", L"Cancel",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                px(W - 92), px(100), px(80), px(26),
                                dlg, (HMENU)IDCANCEL, inst, nullptr);
    if (g_font)
        for (HWND h : { lbl, edit, okb, cnb })
            SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);

    if (owner) EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(edit);
    SendMessageW(edit, EM_SETSEL, 0, -1);

    InputBoxState st;
    st.edit = edit;
    g_ibox = &st;
    MSG msg;
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) { st.ok = true;  st.done = true; continue; }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { st.ok = false; st.done = true; continue; }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    g_ibox = nullptr;

    std::string result = st.ok ? get_hwnd_text(edit) : std::string();
    if (owner) { EnableWindow(owner, TRUE); SetForegroundWindow(owner); }
    DestroyWindow(dlg);
    return result;
}

// ── Property access ─────────────────────────────────────────────

void reset_items(HWND h, const std::string& kind, const Value& arr) {
    UINT reset = kind == "COMBO" ? CB_RESETCONTENT : LB_RESETCONTENT;
    UINT add   = kind == "COMBO" ? CB_ADDSTRING    : LB_ADDSTRING;
    SendMessageW(h, reset, 0, 0);
    if (arr.type != ValueType::ARRAY) return;
    for (auto& el : arr.as_array()->elements)
        SendMessageW(h, add, 0, (LPARAM)widen(value_text(el)).c_str());
}

// ── Edit-control text surface (TEXTBOX, RICHTEXT) ───────────────
// SELSTART/SELLENGTH count UTF-8 bytes of the TEXT property, the same units
// LEN/INSTR/MID$ use, so a position found in the text addresses the control.
// TEXT always carries CRLF line breaks. An EDIT counts both characters of a
// CRLF in its positions, a rich edit counts one, so control positions go
// through w_to_cpos/cpos_to_w on the way in and out.

bool is_edit_kind(const std::string& kind) {
    return kind == "TEXTBOX" || kind == "RICHTEXT";
}


bool is_rich_hwnd(HWND h) {
    wchar_t cls[32] = {};
    GetClassNameW(h, cls, 32);
    return wcscmp(cls, L"RICHEDIT50W") == 0;
}

// A rich edit counts a paragraph break as one position and keeps its text
// with CR alone. RichMap is the text as the control stores it (GT_RAWTEXT:
// one character per position, U+FFFC for a picture) with CRLF breaks and,
// for every index into it, the control position. Hyperlink fields and
// tables would put their structure characters into that text, so the
// formatting surface makes links with the link effect alone and a program
// lays tables out with tabs.
struct RichMap {
    std::wstring vis;              // the text, CRLF breaks
    std::vector<LONG> cp;          // vis index -> control position (size vis+1)
};

RichMap rich_map(HWND h) {
    RichMap m;
    GETTEXTLENGTHEX gl = { GTL_NUMCHARS | GTL_PRECISE, 1200 };
    LONG n = (LONG)SendMessageW(h, EM_GETTEXTLENGTHEX, (WPARAM)&gl, 0);
    std::wstring raw(n + 1, 0);
    GETTEXTEX gt = { (DWORD)((n + 1) * sizeof(wchar_t)), 4 /* GT_RAWTEXT */, 1200, nullptr, nullptr };
    raw.resize((size_t)SendMessageW(h, EM_GETTEXTEX, (WPARAM)&gt, (LPARAM)&raw[0]));
    m.vis.reserve(raw.size() + raw.size() / 16);
    m.cp.reserve(raw.size() + raw.size() / 16 + 1);
    for (LONG i = 0; i < (LONG)raw.size(); i++) {
        m.cp.push_back(i);
        m.vis.push_back(raw[i]);
        if (raw[i] == L'\r') { m.cp.push_back(i); m.vis.push_back(L'\n'); }
    }
    m.cp.push_back((LONG)raw.size());
    return m;
}

// vis index -> control position; the LF of a CRLF maps to the CR's position.
LONG rich_vis_to_cp(const RichMap& m, size_t i) {
    if (i >= m.cp.size()) i = m.cp.size() - 1;
    if (i > 0 && i < m.vis.size() && m.vis[i] == L'\n' && m.vis[i - 1] == L'\r') return m.cp[i] + 1;
    return m.cp[i];
}

// control position -> vis index: the first visible character at or after it.
size_t rich_cp_to_vis(const RichMap& m, LONG c) {
    auto it = std::lower_bound(m.cp.begin(), m.cp.end() - 1, c);
    return (size_t)(it - m.cp.begin());
}

std::wstring edit_wtext(HWND h) {
    if (is_rich_hwnd(h)) return rich_map(h).vis;
    int len = GetWindowTextLengthW(h);
    std::wstring w(len + 1, 0);
    if (len > 0) len = GetWindowTextW(h, &w[0], len + 1);
    w.resize(len > 0 ? len : 0);
    return w;
}

int64_t u16_to_u8(const std::wstring& w, size_t pos) {
    if (pos > w.size()) pos = w.size();
    return (int64_t)narrow(w.substr(0, pos)).size();
}

size_t u8_to_u16(const std::wstring& w, int64_t pos) {
    std::string s = narrow(w);
    if (pos < 0) pos = 0;
    if (pos > (int64_t)s.size()) pos = (int64_t)s.size();
    while (pos > 0 && pos < (int64_t)s.size() && ((unsigned char)s[pos] & 0xC0) == 0x80) pos--;
    return widen(s.substr(0, (size_t)pos)).size();
}

DWORD w_to_cpos(bool rich, const std::wstring& w, size_t wpos) {
    if (!rich) return (DWORD)wpos;
    if (wpos > w.size()) wpos = w.size();
    DWORD c = 0;
    for (size_t i = 0; i < wpos; i++, c++)
        if (w[i] == L'\r' && i + 1 < wpos && w[i + 1] == L'\n') i++;
    return c;
}

size_t cpos_to_w(bool rich, const std::wstring& w, DWORD cpos) {
    if (!rich) return cpos > w.size() ? w.size() : cpos;
    size_t i = 0;
    for (DWORD c = 0; c < cpos && i < w.size(); c++)
        i += (w[i] == L'\r' && i + 1 < w.size() && w[i + 1] == L'\n') ? 2 : 1;
    return i;
}

// The selection as indices into the TEXT string (UTF-16).
void edit_getsel(const FormsItem& it, const std::wstring& w, size_t& a, size_t& b) {
    DWORD ca = 0, cb = 0;
    SendMessageW(it.hwnd, EM_GETSEL, (WPARAM)&ca, (LPARAM)&cb);
    if (it.kind == "RICHTEXT") {
        RichMap m = rich_map(it.hwnd);
        a = rich_cp_to_vis(m, (LONG)ca);
        b = rich_cp_to_vis(m, (LONG)cb);
        return;
    }
    a = cpos_to_w(false, w, ca);
    b = cpos_to_w(false, w, cb);
}

void edit_setsel(const FormsItem& it, const std::wstring& w, size_t a, size_t b) {
    if (it.kind == "RICHTEXT") {
        RichMap m = rich_map(it.hwnd);
        SendMessageW(it.hwnd, EM_SETSEL, rich_vis_to_cp(m, a), rich_vis_to_cp(m, b));
    } else {
        SendMessageW(it.hwnd, EM_SETSEL, w_to_cpos(false, w, a), w_to_cpos(false, w, b));
    }
    SendMessageW(it.hwnd, EM_SCROLLCARET, 0, 0);
}

// Tab stops every n characters. Both controls read EM_SETTABSTOPS in dialog
// units, four to an average character; a plain-text rich edit refuses
// paragraph formats, so this is the one message that works for both.
void apply_tab_width(const FormsItem& it, int handle) {
    auto tw = g_tab_width.find(handle);
    if (tw == g_tab_width.end()) return;
    int du = (tw->second > 0 ? tw->second : 8) * 4;
    SendMessageW(it.hwnd, EM_SETTABSTOPS, 1, (LPARAM)&du);
    InvalidateRect(it.hwnd, nullptr, TRUE);
}

// An EDIT fixes word wrap and selection hiding at creation, so changing
// either rebuilds the window under the same handle, carrying text,
// selection, font and flags.
void edit_rebuild(int handle, FormsItem& it, LONG_PTR style) {
    HWND old = it.hwnd;
    if (style == GetWindowLongPtrW(old, GWL_STYLE)) return;
    HWND parent = GetParent(old);
    RECT rc;
    GetWindowRect(old, &rc);
    MapWindowPoints(nullptr, parent, (POINT*)&rc, 2);
    std::wstring text = edit_wtext(old);
    size_t a, b;
    edit_getsel(it, text, a, b);
    bool focused = GetFocus() == old;
    BOOL modified = (BOOL)SendMessageW(old, EM_GETMODIFY, 0, 0);
    LRESULT limit = SendMessageW(old, EM_GETLIMITTEXT, 0, 0);
    HFONT font = (HFONT)SendMessageW(old, WM_GETFONT, 0, 0);
    HWND ctl = CreateWindowExW((DWORD)GetWindowLongPtrW(old, GWL_EXSTYLE), L"EDIT",
                               text.c_str(), (DWORD)style,
                               rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                               parent, (HMENU)(INT_PTR)GetDlgCtrlID(old),
                               GetModuleHandleW(nullptr), nullptr);
    if (!ctl) throw std::runtime_error("FORM.SET: could not rebuild '" + it.name + "'");
    SendMessageW(ctl, WM_SETFONT, (WPARAM)font, FALSE);
    SendMessageW(ctl, EM_SETLIMITTEXT, (WPARAM)limit, 0);
    SendMessageW(ctl, EM_SETMODIFY, modified, 0);
    SetWindowPos(ctl, old, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    g_byhwnd.erase(old);
    it.hwnd = ctl;
    g_byhwnd[ctl] = handle;
    SetWindowSubclass(ctl, ctl_sub_proc, 1, 0);
    DestroyWindow(old);
    apply_tab_width(it, handle);
    if (focused) SetFocus(ctl);
    edit_setsel(it, text, a, b);
}

// ── Dark mode ───────────────────────────────────────────────────
// The caption goes dark through DWM; scroll bars and other themed parts of
// the child controls follow the Explorer dark theme. The menu bar and the
// status bar of a dark form are painted here (dark_menu_message,
// statusbar_proc); drop-down menus follow uxtheme's app-wide mode, dark
// while any form is dark.

void set_app_dark_menus(bool dark) {
    static HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    // ordinal 135: SetPreferredAppMode (AllowDarkModeForApp before 1903),
    // 2 = ForceDark; ordinal 136: FlushMenuThemes
    using SetMode = int (WINAPI*)(int);
    using Flush = void (WINAPI*)();
    auto set_mode = (SetMode)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    auto flush = (Flush)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    if (set_mode) set_mode(dark ? 2 : 0);
    if (flush) flush();
}

void set_dark_mode(int handle, HWND h, bool dark) {
    BOOL on = dark ? TRUE : FALSE;
    // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE; builds before 20H1 used 19
    if (FAILED(DwmSetWindowAttribute(h, 20, &on, sizeof(on))))
        DwmSetWindowAttribute(h, 19, &on, sizeof(on));
    if (dark) g_dark_forms.insert(handle); else g_dark_forms.erase(handle);
    set_app_dark_menus(!g_dark_forms.empty());
    for (HWND c = GetWindow(h, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        SetWindowTheme(c, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        // A list view's column header has a dark theme of its own.
        wchar_t cls[32] = {};
        GetClassNameW(c, cls, 32);
        if (wcscmp(cls, WC_LISTVIEWW) != 0) continue;
        HWND hdr = (HWND)SendMessageW(c, LVM_GETHEADER, 0, 0);
        if (hdr) SetWindowTheme(hdr, dark ? L"DarkMode_ItemsView" : L"Explorer", nullptr);
    }
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                 SWP_NOACTIVATE | SWP_FRAMECHANGED);
    DrawMenuBar(h);
    RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
}

// ── Printing ────────────────────────────────────────────────────
// Plain text on the printer the way Notepad does it: the page setup's
// margins, the title centred in the top margin, "Page n" in the bottom one,
// long lines wrapped at the margin and tabs expanded to every 8th column.

HGLOBAL g_print_devmode = nullptr;
HGLOBAL g_print_devnames = nullptr;
RECT g_print_margins = { 750, 1000, 750, 1000 };   // thousandths of an inch

HWND dialog_owner() {
    HWND a = GetActiveWindow();
    if (a) return a;
    return g_last_form && IsWindow(g_last_form) ? g_last_form : nullptr;
}

bool do_page_setup() {
    PAGESETUPDLGW psd = { sizeof(psd) };
    psd.hwndOwner = dialog_owner();
    psd.hDevMode = g_print_devmode;
    psd.hDevNames = g_print_devnames;
    psd.Flags = PSD_INTHOUSANDTHSOFINCHES | PSD_MARGINS;
    psd.rtMargin = g_print_margins;
    if (!PageSetupDlgW(&psd)) return false;
    g_print_devmode = psd.hDevMode;
    g_print_devnames = psd.hDevNames;
    g_print_margins = psd.rtMargin;
    return true;
}

std::wstring expand_tabs(const std::wstring& line) {
    std::wstring out;
    for (wchar_t c : line) {
        if (c == L'\t') { do out.push_back(L' '); while (out.size() % 8); }
        else out.push_back(c);
    }
    return out;
}

// Splits one source line into pieces that fit `width` device units,
// breaking after the last space where there is one.
std::vector<std::wstring> wrap_line(HDC dc, const std::wstring& line, int width) {
    std::vector<std::wstring> out;
    std::wstring rest = line;
    while (true) {
        int fit = 0;
        SIZE sz;
        GetTextExtentExPointW(dc, rest.c_str(), (int)rest.size(), width, &fit, nullptr, &sz);
        if (fit >= (int)rest.size()) { out.push_back(rest); break; }
        if (fit <= 0) fit = 1;
        size_t cut = rest.rfind(L' ', fit - 1);
        size_t take = (cut != std::wstring::npos && cut > 0) ? cut + 1 : (size_t)fit;
        out.push_back(rest.substr(0, take));
        rest = rest.substr(take);
    }
    return out;
}

HDC printer_dc(const std::wstring& printer, bool& cancelled) {
    cancelled = false;
    if (!printer.empty())
        return CreateDCW(L"WINSPOOL", printer.c_str(), nullptr, nullptr);
    PRINTDLGEXW pd = { sizeof(pd) };
    pd.hwndOwner = dialog_owner();
    pd.hDevMode = g_print_devmode;
    pd.hDevNames = g_print_devnames;
    pd.Flags = PD_RETURNDC | PD_NOPAGENUMS | PD_NOSELECTION | PD_NOCURRENTPAGE;
    pd.nStartPage = START_PAGE_GENERAL;
    if (FAILED(PrintDlgExW(&pd)) || pd.dwResultAction != PD_RESULT_PRINT) {
        if (pd.hDC) DeleteDC(pd.hDC);
        cancelled = true;
        return nullptr;
    }
    g_print_devmode = pd.hDevMode;
    g_print_devnames = pd.hDevNames;
    return pd.hDC;
}

// The area inside the page setup's margins in twips, for the printer and
// paper of the last page setup or print dialog, else the default printer;
// A4 when there is no printer at all.
std::pair<int, int> print_area_twips() {
    int pagew = 8268, pageh = 11693;    // thousandths of an inch
    HDC dc = nullptr;
    DEVMODEW* dm = g_print_devmode ? (DEVMODEW*)GlobalLock(g_print_devmode) : nullptr;
    if (g_print_devnames) {
        auto* dn = (DEVNAMES*)GlobalLock(g_print_devnames);
        if (dn) {
            const wchar_t* base = (const wchar_t*)dn;
            dc = CreateDCW(base + dn->wDriverOffset, base + dn->wDeviceOffset, nullptr, dm);
            GlobalUnlock(g_print_devnames);
        }
    }
    if (!dc) {
        DWORD n = 0;
        GetDefaultPrinterW(nullptr, &n);
        if (n) {
            std::wstring name(n, L'\0');
            if (GetDefaultPrinterW(&name[0], &n)) {
                name.resize(wcslen(name.c_str()));
                dc = CreateDCW(L"WINSPOOL", name.c_str(), nullptr, nullptr);
            }
        }
    }
    if (dm) GlobalUnlock(g_print_devmode);
    if (dc) {
        int dpx = GetDeviceCaps(dc, LOGPIXELSX), dpy = GetDeviceCaps(dc, LOGPIXELSY);
        if (dpx > 0 && dpy > 0) {
            pagew = MulDiv(GetDeviceCaps(dc, PHYSICALWIDTH), 1000, dpx);
            pageh = MulDiv(GetDeviceCaps(dc, PHYSICALHEIGHT), 1000, dpy);
        }
        DeleteDC(dc);
    }
    int w = pagew - g_print_margins.left - g_print_margins.right;
    int h = pageh - g_print_margins.top - g_print_margins.bottom;
    return { std::max(0, MulDiv(w, 1440, 1000)), std::max(0, MulDiv(h, 1440, 1000)) };
}

bool do_print(const std::string& text, const std::string& title, const Value& font,
              const std::string& printer, const std::string& outfile) {
    bool cancelled = false;
    HDC dc = printer_dc(widen(printer), cancelled);
    if (!dc) {
        if (cancelled) return false;
        throw std::runtime_error("FORM.PRINT: no printer '" + printer + "'");
    }
    int dpx = GetDeviceCaps(dc, LOGPIXELSX), dpy = GetDeviceCaps(dc, LOGPIXELSY);
    int offx = GetDeviceCaps(dc, PHYSICALOFFSETX), offy = GetDeviceCaps(dc, PHYSICALOFFSETY);
    int pagew = GetDeviceCaps(dc, PHYSICALWIDTH), pageh = GetDeviceCaps(dc, PHYSICALHEIGHT);
    int left = MulDiv(g_print_margins.left, dpx, 1000) - offx;
    int right = pagew - MulDiv(g_print_margins.right, dpx, 1000) - offx;
    int top = MulDiv(g_print_margins.top, dpy, 1000) - offy;
    int bottom = pageh - MulDiv(g_print_margins.bottom, dpy, 1000) - offy;

    LOGFONTW lf = {};
    std::wstring face = L"Consolas";
    int size = 10;
    if (font.type == ValueType::OBJECT) {
        auto* o = font.as_object();
        if (Value* f = o->get("name")) face = widen(value_text(*f));
        if (Value* z = o->get("size")) size = (int)z->to_int();
        if (Value* b = o->get("bold")) lf.lfWeight = b->to_bool() ? FW_BOLD : FW_NORMAL;
        if (Value* i = o->get("italic")) lf.lfItalic = i->to_bool() ? 1 : 0;
    }
    wcsncpy(lf.lfFaceName, face.c_str(), LF_FACESIZE - 1);
    lf.lfHeight = -MulDiv(size, dpy, 72);
    HFONT hf = CreateFontIndirectW(&lf);
    HGDIOBJ old_font = SelectObject(dc, hf);
    TEXTMETRICW tm = {};
    GetTextMetricsW(dc, &tm);
    int line_h = tm.tmHeight + tm.tmExternalLeading;

    std::vector<std::wstring> lines;
    std::wstring all = widen(text);
    size_t pos = 0;
    while (pos <= all.size()) {
        size_t nl = all.find(L'\n', pos);
        std::wstring one = all.substr(pos, nl == std::wstring::npos ? std::wstring::npos : nl - pos);
        if (!one.empty() && one.back() == L'\r') one.pop_back();
        for (auto& piece : wrap_line(dc, expand_tabs(one), right - left)) lines.push_back(piece);
        if (nl == std::wstring::npos) break;
        pos = nl + 1;
    }

    std::wstring wtitle = widen(title.empty() ? "Untitled" : title);
    std::wstring wout = widen(outfile);
    DOCINFOW di = { sizeof(di) };
    di.lpszDocName = wtitle.c_str();
    di.lpszOutput = wout.empty() ? nullptr : wout.c_str();
    if (StartDocW(dc, &di) <= 0) {
        SelectObject(dc, old_font);
        DeleteObject(hf);
        DeleteDC(dc);
        throw std::runtime_error("FORM.PRINT: the printer refused the document");
    }
    int per_page = std::max(1, (bottom - top) / line_h);
    int pages = std::max(1, (int)((lines.size() + per_page - 1) / per_page));
    SetTextAlign(dc, TA_LEFT | TA_TOP);
    for (int pg = 0; pg < pages; pg++) {
        StartPage(dc);
        SelectObject(dc, hf);
        SetTextAlign(dc, TA_CENTER | TA_TOP);
        TextOutW(dc, (left + right) / 2, std::max(0, top / 2 - line_h / 2),
                 wtitle.c_str(), (int)wtitle.size());
        std::wstring foot = L"Page " + std::to_wstring(pg + 1);
        TextOutW(dc, (left + right) / 2, bottom + (pageh - offy - bottom) / 2 - line_h,
                 foot.c_str(), (int)foot.size());
        SetTextAlign(dc, TA_LEFT | TA_TOP);
        for (int i = 0; i < per_page; i++) {
            size_t idx = (size_t)pg * per_page + i;
            if (idx >= lines.size()) break;
            TextOutW(dc, left, top + i * line_h, lines[idx].c_str(), (int)lines[idx].size());
        }
        EndPage(dc);
    }
    EndDoc(dc);
    SelectObject(dc, old_font);
    DeleteObject(hf);
    DeleteDC(dc);
    return true;
}

// Prints a RICHTEXT's formatted content: the page setup's margins, the
// title centred at the top and "Page n" at the bottom as FORM.PRINT puts
// them, the text laid out by the control itself (EM_FORMATRANGE), so
// fonts, colours, tables and pictures print the way they are shown.
bool do_print_rich(HWND rt, const std::string& title, const std::string& printer,
                   const std::string& outfile) {
    bool cancelled = false;
    HDC dc = printer_dc(widen(printer), cancelled);
    if (!dc) {
        if (cancelled) return false;
        throw std::runtime_error("FORM.PRINTRICH: no printer '" + printer + "'");
    }
    int dpx = GetDeviceCaps(dc, LOGPIXELSX), dpy = GetDeviceCaps(dc, LOGPIXELSY);
    int offx = GetDeviceCaps(dc, PHYSICALOFFSETX), offy = GetDeviceCaps(dc, PHYSICALOFFSETY);
    int pagew = GetDeviceCaps(dc, PHYSICALWIDTH), pageh = GetDeviceCaps(dc, PHYSICALHEIGHT);
    int left = MulDiv(g_print_margins.left, dpx, 1000) - offx;
    int right = pagew - MulDiv(g_print_margins.right, dpx, 1000) - offx;
    int top = MulDiv(g_print_margins.top, dpy, 1000) - offy;
    int bottom = pageh - MulDiv(g_print_margins.bottom, dpy, 1000) - offy;

    LOGFONTW lf = {};
    wcsncpy(lf.lfFaceName, L"Segoe UI", LF_FACESIZE - 1);
    lf.lfHeight = -MulDiv(9, dpy, 72);
    HFONT hf = CreateFontIndirectW(&lf);
    HGDIOBJ old_font = SelectObject(dc, hf);
    TEXTMETRICW tm = {};
    GetTextMetricsW(dc, &tm);
    int line_h = tm.tmHeight + tm.tmExternalLeading;

    std::wstring wtitle = widen(title.empty() ? "Untitled" : title);
    std::wstring wout = widen(outfile);
    DOCINFOW di = { sizeof(di) };
    di.lpszDocName = wtitle.c_str();
    di.lpszOutput = wout.empty() ? nullptr : wout.c_str();
    if (StartDocW(dc, &di) <= 0) {
        SelectObject(dc, old_font);
        DeleteObject(hf);
        DeleteDC(dc);
        throw std::runtime_error("FORM.PRINTRICH: the printer refused the document");
    }
    auto twips_x = [&](int v) { return MulDiv(v, 1440, dpx); };
    auto twips_y = [&](int v) { return MulDiv(v, 1440, dpy); };
    FORMATRANGE fr = {};
    fr.hdc = dc;
    fr.hdcTarget = dc;
    fr.rcPage = { 0, 0, twips_x(pagew), twips_y(pageh) };
    GETTEXTLENGTHEX gl = { GTL_NUMCHARS | GTL_PRECISE, 1200 };
    LONG total = (LONG)SendMessageW(rt, EM_GETTEXTLENGTHEX, (WPARAM)&gl, 0);
    LONG next = 0;
    int pg = 0;
    do {
        StartPage(dc);
        SelectObject(dc, hf);
        SetTextAlign(dc, TA_CENTER | TA_TOP);
        TextOutW(dc, (left + right) / 2, std::max(0, top / 2 - line_h / 2),
                 wtitle.c_str(), (int)wtitle.size());
        std::wstring foot = L"Page " + std::to_wstring(++pg);
        TextOutW(dc, (left + right) / 2, bottom + (pageh - offy - bottom) / 2 - line_h,
                 foot.c_str(), (int)foot.size());
        SetTextAlign(dc, TA_LEFT | TA_TOP);
        fr.rc = { twips_x(left), twips_y(top), twips_x(right), twips_y(bottom) };
        fr.chrg.cpMin = next;
        fr.chrg.cpMax = -1;
        LONG after = (LONG)SendMessageW(rt, EM_FORMATRANGE, TRUE, (LPARAM)&fr);
        EndPage(dc);
        // a page that takes nothing (a picture taller than the page) ends it
        if (after <= next) break;
        next = after;
    } while (next < total);
    SendMessageW(rt, EM_FORMATRANGE, FALSE, 0);
    EndDoc(dc);
    SelectObject(dc, old_font);
    DeleteObject(hf);
    DeleteDC(dc);
    return true;
}

// ── Form border styles (VB6 BorderStyle) ────────────────────────
// 0 None, 1 Fixed Single, 2 Sizable, 3 Fixed Dialog, 4 Fixed ToolWindow,
// 5 Sizable ToolWindow.

const DWORD FORM_STYLE_MASK = WS_CAPTION | WS_SYSMENU | WS_THICKFRAME |
                              WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_POPUP | WS_BORDER;
const DWORD FORM_EXSTYLE_MASK = WS_EX_DLGMODALFRAME | WS_EX_TOOLWINDOW | WS_EX_WINDOWEDGE;

void border_styles(int bs, DWORD& style, DWORD& ex) {
    switch (bs) {
        case 0: style = WS_POPUP; ex = 0; break;
        case 1: style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX; ex = 0; break;
        case 3: style = WS_CAPTION | WS_SYSMENU; ex = WS_EX_DLGMODALFRAME; break;
        case 4: style = WS_CAPTION | WS_SYSMENU; ex = WS_EX_TOOLWINDOW; break;
        case 5: style = WS_CAPTION | WS_SYSMENU | WS_THICKFRAME; ex = WS_EX_TOOLWINDOW; break;
        default: style = WS_OVERLAPPEDWINDOW & FORM_STYLE_MASK; ex = WS_EX_WINDOWEDGE; break;
    }
}

int border_style_of(HWND h) {
    LONG_PTR s = GetWindowLongPtrW(h, GWL_STYLE), ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if (s & WS_POPUP) return 0;
    bool sizable = (s & WS_THICKFRAME) != 0;
    if (ex & WS_EX_TOOLWINDOW) return sizable ? 5 : 4;
    if (sizable) return 2;
    if (ex & WS_EX_DLGMODALFRAME) return 3;
    return 1;
}

// Swaps the frame and keeps the client area the size it was.
void set_border_style(HWND h, int bs) {
    RECT cr;
    GetClientRect(h, &cr);
    DWORD style, ex;
    border_styles(bs, style, ex);
    LONG_PTR s = GetWindowLongPtrW(h, GWL_STYLE), e = GetWindowLongPtrW(h, GWL_EXSTYLE);
    SetWindowLongPtrW(h, GWL_STYLE, (s & ~(LONG_PTR)FORM_STYLE_MASK) | style);
    SetWindowLongPtrW(h, GWL_EXSTYLE, (e & ~(LONG_PTR)FORM_EXSTYLE_MASK) | ex);
    // A fixed dialog shows no caption icon.
    HICON icon = bs == 3 ? nullptr : app_icon();
    SendMessageW(h, WM_SETICON, ICON_SMALL, (LPARAM)icon);
    SendMessageW(h, WM_SETICON, ICON_BIG, (LPARAM)icon);
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                 SWP_NOACTIVATE | SWP_FRAMECHANGED);
    RECT now, wr;
    GetClientRect(h, &now);
    GetWindowRect(h, &wr);
    int dw = (cr.right - cr.left) - (now.right - now.left);
    int dh = (cr.bottom - cr.top) - (now.bottom - now.top);
    if (dw != 0 || dh != 0)
        SetWindowPos(h, nullptr, 0, 0, wr.right - wr.left + dw, wr.bottom - wr.top + dh,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void rich_set_options(HWND h, bool on, LPARAM opt) {
    SendMessageW(h, EM_SETOPTIONS, on ? ECOOP_OR : ECOOP_AND, on ? opt : ~opt);
}

// ── Rich text formatting (the VB6 RichTextBox surface) ──────────
// SEL* properties read and write the character and paragraph format of the
// selection; a property the selection does not hold uniformly reads NONE,
// as VB6 answers Null. Indents are in twips, font sizes in points, colours
// RGB with -1 for the automatic colour.

int colorref_to_rgb(COLORREF c) {
    return (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c);
}

CHARFORMAT2W rich_sel_cf(HWND h) {
    CHARFORMAT2W cf = {};
    cf.cbSize = sizeof(cf);
    SendMessageW(h, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    return cf;
}

PARAFORMAT2 rich_sel_pf(HWND h) {
    PARAFORMAT2 pf = {};
    pf.cbSize = sizeof(pf);
    SendMessageW(h, EM_GETPARAFORMAT, 0, (LPARAM)&pf);
    return pf;
}

DWORD CALLBACK rich_out_cb(DWORD_PTR cookie, LPBYTE buf, LONG n, LONG* done) {
    ((std::string*)cookie)->append((const char*)buf, (size_t)n);
    *done = n;
    return 0;
}

std::string rich_stream_out(HWND h, bool selection) {
    std::string out;
    EDITSTREAM es = {};
    es.dwCookie = (DWORD_PTR)&out;
    es.pfnCallback = rich_out_cb;
    SendMessageW(h, EM_STREAMOUT, SF_RTF | (selection ? SFF_SELECTION : 0), (LPARAM)&es);
    return out;
}

// Replaces the whole text (resetting undo) or the selection (one undo step).
// Text that does not start with {\rtf goes in as plain UTF-8.
void rich_set_rtf(HWND h, const std::string& rtf, bool selection) {
    SETTEXTEX st = { (DWORD)(selection ? ST_SELECTION | ST_KEEPUNDO : ST_DEFAULT), CP_UTF8 };
    SendMessageW(h, EM_SETTEXTEX, (WPARAM)&st, (LPARAM)rtf.c_str());
}

const DWORD RICH_RUN_MASK = CFM_BOLD | CFM_ITALIC | CFM_UNDERLINE | CFM_STRIKEOUT |
                            CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_BACKCOLOR | CFM_LINK;

int pf_bullet(const PARAFORMAT2& pf) {
    if (pf.wNumbering == PFN_BULLET) return 1;
    if (pf.wNumbering == 0) return 0;
    return 2;
}

bool rich_get_format(HWND h, const std::string& prop, Value& out) {
    static const std::map<std::string, std::pair<DWORD, DWORD>> flags = {
        {"SELBOLD", {CFM_BOLD, CFE_BOLD}}, {"SELITALIC", {CFM_ITALIC, CFE_ITALIC}},
        {"SELUNDERLINE", {CFM_UNDERLINE, CFE_UNDERLINE}},
        {"SELSTRIKETHRU", {CFM_STRIKEOUT, CFE_STRIKEOUT}}, {"SELLINK", {CFM_LINK, CFE_LINK}},
    };
    auto fl = flags.find(prop);
    if (fl != flags.end()) {
        CHARFORMAT2W cf = rich_sel_cf(h);
        out = (cf.dwMask & fl->second.first) ? Value::make_bool((cf.dwEffects & fl->second.second) != 0)
                                              : Value::make_none();
        return true;
    }
    if (prop == "SELFONTNAME" || prop == "SELFONTSIZE" || prop == "SELCOLOR" ||
        prop == "SELBACKCOLOR") {
        CHARFORMAT2W cf = rich_sel_cf(h);
        if (prop == "SELFONTNAME") {
            out = (cf.dwMask & CFM_FACE) ? Value::make_string(narrow(cf.szFaceName)) : Value::make_none();
        } else if (prop == "SELFONTSIZE") {
            out = (cf.dwMask & CFM_SIZE) ? Value::make_f64(cf.yHeight / 20.0) : Value::make_none();
        } else if (prop == "SELCOLOR") {
            if (!(cf.dwMask & CFM_COLOR)) out = Value::make_none();
            else out = Value::make_i64((cf.dwEffects & CFE_AUTOCOLOR) ? -1 : colorref_to_rgb(cf.crTextColor));
        } else {
            if (!(cf.dwMask & CFM_BACKCOLOR)) out = Value::make_none();
            else out = Value::make_i64((cf.dwEffects & CFE_AUTOBACKCOLOR) ? -1 : colorref_to_rgb(cf.crBackColor));
        }
        return true;
    }
    if (prop == "SELBULLET" || prop == "SELNUMBERSTART" || prop == "SELINDENT" ||
        prop == "SELHANGINGINDENT" || prop == "SELALIGNMENT") {
        PARAFORMAT2 pf = rich_sel_pf(h);
        if (prop == "SELBULLET") {
            out = (pf.dwMask & PFM_NUMBERING) ? Value::make_i64(pf_bullet(pf)) : Value::make_none();
        } else if (prop == "SELNUMBERSTART") {
            out = (pf.dwMask & PFM_NUMBERINGSTART) ? Value::make_i64(pf.wNumberingStart) : Value::make_none();
        } else if (prop == "SELINDENT") {
            out = (pf.dwMask & PFM_STARTINDENT) ? Value::make_i64(pf.dxStartIndent) : Value::make_none();
        } else if (prop == "SELHANGINGINDENT") {
            out = (pf.dwMask & PFM_OFFSET) ? Value::make_i64(pf.dxOffset) : Value::make_none();
        } else {
            out = (pf.dwMask & PFM_ALIGNMENT) ? Value::make_i64(pf.wAlignment > 0 ? pf.wAlignment - 1 : 0)
                                              : Value::make_none();
        }
        return true;
    }
    if (prop == "TEXTRTF" || prop == "SELRTF") {
        out = Value::make_string(rich_stream_out(h, prop == "SELRTF"));
        return true;
    }
    return false;
}

bool rich_set_format(HWND h, const std::string& prop, const Value& v) {
    static const std::map<std::string, std::pair<DWORD, DWORD>> flags = {
        {"SELBOLD", {CFM_BOLD, CFE_BOLD}}, {"SELITALIC", {CFM_ITALIC, CFE_ITALIC}},
        {"SELUNDERLINE", {CFM_UNDERLINE, CFE_UNDERLINE}},
        {"SELSTRIKETHRU", {CFM_STRIKEOUT, CFE_STRIKEOUT}}, {"SELLINK", {CFM_LINK, CFE_LINK}},
    };
    CHARFORMAT2W cf = {};
    cf.cbSize = sizeof(cf);
    auto fl = flags.find(prop);
    if (fl != flags.end()) {
        cf.dwMask = fl->second.first;
        cf.dwEffects = v.to_bool() ? fl->second.second : 0;
    } else if (prop == "SELFONTNAME") {
        cf.dwMask = CFM_FACE;
        wcsncpy(cf.szFaceName, widen(value_text(v)).c_str(), LF_FACESIZE - 1);
    } else if (prop == "SELFONTSIZE") {
        cf.dwMask = CFM_SIZE;
        cf.yHeight = (LONG)(v.to_double() * 20.0 + 0.5);
    } else if (prop == "SELCOLOR") {
        cf.dwMask = CFM_COLOR;
        if (v.to_int() < 0) cf.dwEffects = CFE_AUTOCOLOR;
        else cf.crTextColor = rgb_to_colorref((int)v.to_int());
    } else if (prop == "SELBACKCOLOR") {
        cf.dwMask = CFM_BACKCOLOR;
        if (v.to_int() < 0) cf.dwEffects = CFE_AUTOBACKCOLOR;
        else cf.crBackColor = rgb_to_colorref((int)v.to_int());
    } else if (prop == "TEXTRTF") {
        rich_set_rtf(h, value_text(v), false);
        SendMessageW(h, EM_SETMODIFY, FALSE, 0);
        return true;
    } else if (prop == "SELRTF") {
        rich_set_rtf(h, value_text(v), true);
        return true;
    } else {
        PARAFORMAT2 pf = {};
        pf.cbSize = sizeof(pf);
        if (prop == "SELBULLET") {
            int64_t b = v.to_int();
            pf.dwMask = PFM_NUMBERING | PFM_NUMBERINGSTYLE | PFM_NUMBERINGSTART;
            pf.wNumbering = b == 1 ? PFN_BULLET : b >= 2 ? PFN_ARABIC : 0;
            pf.wNumberingStyle = PFNS_PERIOD;
            pf.wNumberingStart = rich_sel_pf(h).wNumberingStart;
            if (pf.wNumberingStart == 0) pf.wNumberingStart = 1;
        } else if (prop == "SELNUMBERSTART") {
            pf.dwMask = PFM_NUMBERINGSTART;
            pf.wNumberingStart = (WORD)v.to_int();
        } else if (prop == "SELINDENT") {
            pf.dwMask = PFM_STARTINDENT;
            pf.dxStartIndent = (LONG)v.to_int();
        } else if (prop == "SELHANGINGINDENT") {
            pf.dwMask = PFM_OFFSET;
            pf.dxOffset = (LONG)v.to_int();
        } else if (prop == "SELALIGNMENT") {
            pf.dwMask = PFM_ALIGNMENT;
            pf.wAlignment = (WORD)(v.to_int() + 1);
        } else {
            return false;
        }
        SendMessageW(h, EM_SETPARAFORMAT, 0, (LPARAM)&pf);
        return true;
    }
    SendMessageW(h, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    return true;
}

// Freezes redraw and events while a reader moves the selection around, and
// puts selection, scroll position, events and redraw back on every way out.
struct RichQuiet {
    HWND h;
    CHARRANGE keep = {};
    POINT scroll = {};
    LRESULT mask = 0;
    explicit RichQuiet(HWND hwnd) : h(hwnd) {
        SendMessageW(h, EM_EXGETSEL, 0, (LPARAM)&keep);
        SendMessageW(h, EM_GETSCROLLPOS, 0, (LPARAM)&scroll);
        mask = SendMessageW(h, EM_SETEVENTMASK, 0, 0);
        SendMessageW(h, WM_SETREDRAW, FALSE, 0);
    }
    ~RichQuiet() {
        SendMessageW(h, EM_EXSETSEL, 0, (LPARAM)&keep);
        SendMessageW(h, EM_SETSCROLLPOS, 0, (LPARAM)&scroll);
        SendMessageW(h, WM_SETREDRAW, TRUE, 0);
        SendMessageW(h, EM_SETEVENTMASK, 0, mask);
        InvalidateRect(h, nullptr, TRUE);
    }
    RichQuiet(const RichQuiet&) = delete;
    RichQuiet& operator=(const RichQuiet&) = delete;
};

// RUNS: the text (or the selection, when one is made) cut into stretches of
// equal character format inside one paragraph; a paragraph break is a run
// of its own, and so is an embedded object. Offsets are UTF-8 bytes of TEXT,
// like SELSTART. Each run carries its paragraph's format too. The selection,
// the scroll position and the event mask are put back afterwards.
Value rich_runs(HWND h) {
    RichMap m = rich_map(h);
    const std::wstring& w = m.vis;
    std::vector<int64_t> u8(w.size() + 1, 0);
    for (size_t i = 0; i < w.size(); i++) {
        wchar_t c = w[i];
        int n = c < 0x80 ? 1 : c < 0x800 ? 2 : (c >= 0xD800 && c < 0xDC00) ? 4 : (c >= 0xDC00 && c < 0xE000) ? 0 : 3;
        u8[i + 1] = u8[i] + n;
    }

    RichQuiet quiet(h);
    const CHARRANGE& keep = quiet.keep;

    size_t from = 0, to = w.size();
    if (keep.cpMax > keep.cpMin) {
        from = rich_cp_to_vis(m, keep.cpMin);
        to = rich_cp_to_vis(m, keep.cpMax);
    }
    auto select = [&](LONG a, LONG b) {
        CHARRANGE cr = { a, b };
        SendMessageW(h, EM_EXSETSEL, 0, (LPARAM)&cr);
    };
    // vis indices [i, k) as a control range
    auto uniform = [&](size_t i, size_t k) {
        select(m.cp[i], m.cp[k - 1] + 1);
        return (rich_sel_cf(h).dwMask & RICH_RUN_MASK) == RICH_RUN_MASK;
    };

    ITextDocument* tdoc = nullptr;
    IRichEditOle* ole = nullptr;
    SendMessageW(h, EM_GETOLEINTERFACE, 0, (LPARAM)&ole);
    if (ole) {
        ole->QueryInterface(__uuidof(ITextDocument), (void**)&tdoc);
        ole->Release();
    }
    struct TomRelease {
        ITextDocument*& d;
        ~TomRelease() { if (d) d->Release(); }
    } tom_release{tdoc};

    Value runs = Value::make_array();
    PARAFORMAT2 pf = {};
    size_t para_start = (size_t)-1;
    int64_t para = (int64_t)std::count(w.begin(), w.begin() + from, L'\r');

    size_t i = from;
    while (i < to) {
        size_t ps = i;
        while (ps > 0 && w[ps - 1] != L'\n') ps--;
        if (ps != para_start) {
            select(m.cp[ps], m.cp[ps]);
            pf = rich_sel_pf(h);
            para_start = ps;
        }
        wchar_t c = w[i];
        bool is_break = c == L'\r' || c == L'\n';
        bool is_object = c == 0xFFFC;
        size_t j;
        if (is_break) {
            j = (c == L'\r' && i + 1 < w.size() && w[i + 1] == L'\n') ? i + 2 : i + 1;
        } else if (is_object) {
            j = i + 1;
        } else {
            size_t lim = i + 1;
            while (lim < to && w[lim] != L'\r' && w[lim] != 0xFFFC && m.cp[lim] == m.cp[lim - 1] + 1) lim++;
            size_t good = i + 1, step = 1;
            ITextRange* tr = nullptr;
            if (tdoc && SUCCEEDED(tdoc->Range(m.cp[i], m.cp[i], &tr)) && tr) {
                // TOM knows where the character format changes; no probing
                long moved = 0, end = 0;
                tr->MoveEnd(tomCharFormat, 1, &moved);
                tr->GetEnd(&end);
                tr->Release();
                size_t k = rich_cp_to_vis(m, (LONG)end);
                good = std::max(i + 1, std::min(lim, k));
                step = 0;
            }
            while (step > 0 && good < lim) {
                size_t t = std::min(lim, good + step);
                if (uniform(i, t)) { good = t; step *= 2; continue; }
                size_t lo = good, hi = t;
                while (hi - lo > 1) {
                    size_t mid = lo + (hi - lo) / 2;
                    if (uniform(i, mid)) lo = mid; else hi = mid;
                }
                good = lo;
                break;
            }
            j = good;
        }
        select(m.cp[i], m.cp[j - 1] + 1);
        CHARFORMAT2W cf = rich_sel_cf(h);
        Value r = Value::make_object();
        auto* o = r.as_object();
        o->set("start", Value::make_i64(u8[i]));
        o->set("length", Value::make_i64(u8[j] - u8[i]));
        o->set("text", Value::make_string(narrow(w.substr(i, j - i))));
        o->set("para", Value::make_i64(para));
        o->set("bold", Value::make_bool((cf.dwEffects & CFE_BOLD) != 0));
        o->set("italic", Value::make_bool((cf.dwEffects & CFE_ITALIC) != 0));
        o->set("underline", Value::make_bool((cf.dwEffects & CFE_UNDERLINE) != 0));
        o->set("strike", Value::make_bool((cf.dwEffects & CFE_STRIKEOUT) != 0));
        o->set("font", Value::make_string(narrow(cf.szFaceName)));
        o->set("size", Value::make_f64(cf.yHeight / 20.0));
        o->set("color", Value::make_i64((cf.dwEffects & CFE_AUTOCOLOR) ? -1 : colorref_to_rgb(cf.crTextColor)));
        o->set("backcolor", Value::make_i64((cf.dwEffects & CFE_AUTOBACKCOLOR) ? -1 : colorref_to_rgb(cf.crBackColor)));
        o->set("link", Value::make_bool((cf.dwEffects & CFE_LINK) != 0 && !is_break));
        o->set("object", Value::make_bool(is_object));
        o->set("bullet", Value::make_i64(pf_bullet(pf)));
        o->set("number_start", Value::make_i64(pf.wNumberingStart));
        o->set("indent", Value::make_i64(pf.dxStartIndent));
        o->set("hanging", Value::make_i64(pf.dxOffset));
        o->set("align", Value::make_i64(pf.wAlignment > 0 ? pf.wAlignment - 1 : 0));
        o->set("table", Value::make_bool((pf.wEffects & PFE_TABLE) != 0));
        runs.as_array()->elements.push_back(r);
        if (is_break) para++;
        i = j;
    }
    return runs;
}

bool edit_set_prop(int handle, FormsItem& it, const std::string& prop, const Value& v) {
    HWND h = it.hwnd;
    bool rich = it.kind == "RICHTEXT";
    if (prop == "SELSTART") {
        std::wstring w = edit_wtext(h);
        size_t p = u8_to_u16(w, v.to_int());
        edit_setsel(it, w, p, p);
    } else if (prop == "SELLENGTH") {
        std::wstring w = edit_wtext(h);
        size_t a, b;
        edit_getsel(it, w, a, b);
        edit_setsel(it, w, a, u8_to_u16(w, u16_to_u8(w, a) + v.to_int()));
    } else if (prop == "SELTEXT") {
        SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)widen(value_text(v)).c_str());
    } else if (prop == "UNDO") {
        if (v.to_bool()) SendMessageW(h, EM_UNDO, 0, 0);
    } else if (prop == "REDO") {
        if (v.to_bool() && rich) SendMessageW(h, EM_REDO, 0, 0);
    } else if (prop == "CUT") {
        if (v.to_bool()) SendMessageW(h, WM_CUT, 0, 0);
    } else if (prop == "COPY") {
        if (v.to_bool()) SendMessageW(h, WM_COPY, 0, 0);
    } else if (prop == "PASTE") {
        if (v.to_bool()) SendMessageW(h, WM_PASTE, 0, 0);
    } else if (prop == "MODIFIED") {
        SendMessageW(h, EM_SETMODIFY, v.to_bool() ? TRUE : FALSE, 0);
    } else if (prop == "ACCEPTSTAB") {
        if (v.to_bool()) g_accepts_tab.insert(handle); else g_accepts_tab.erase(handle);
    } else if (prop == "TABWIDTH") {
        g_tab_width[handle] = (int)v.to_int();
        apply_tab_width(it, handle);
    } else if (prop == "MARGIN") {
        int m = px((int)v.to_int());
        if (m < 0) m = 0;
        SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(m, m));
        InvalidateRect(h, nullptr, TRUE);
    } else if (prop == "WORDWRAP" && rich) {
        // NULL target device: 0 wraps at the window edge, 1 never wraps
        SendMessageW(h, EM_SETTARGETDEVICE, 0, v.to_bool() ? 0 : 1);
        rich_set_options(h, !v.to_bool(), ECO_AUTOHSCROLL);
        if (v.to_bool()) g_rich_nowrap.erase(handle); else g_rich_nowrap.insert(handle);
    } else if (prop == "WORDWRAP") {
        LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
        if (!(style & ES_MULTILINE)) return true;
        if (v.to_bool()) style &= ~(LONG_PTR)(ES_AUTOHSCROLL | WS_HSCROLL);
        else             style |= ES_AUTOHSCROLL | WS_HSCROLL;
        edit_rebuild(handle, it, style);
    } else if (prop == "HIDESELECTION" && rich) {
        rich_set_options(h, !v.to_bool(), ECO_NOHIDESEL);
    } else if (prop == "HIDESELECTION") {
        LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
        if (v.to_bool()) style &= ~(LONG_PTR)ES_NOHIDESEL;
        else             style |= ES_NOHIDESEL;
        edit_rebuild(handle, it, style);
    } else if (prop == "MAXLENGTH" && rich) {
        int64_t n = v.to_int();
        SendMessageW(h, EM_EXLIMITTEXT, 0, (LPARAM)(n > 0 ? n : 0x7FFFFFFE));
    } else if (prop == "PLAINTEXT" && rich) {
        // the text mode only changes on an empty control
        std::wstring keep = edit_wtext(h);
        SetWindowTextW(h, L"");
        WPARAM mode = v.to_bool() ? (TM_PLAINTEXT | TM_MULTILEVELUNDO | TM_MULTICODEPAGE)
                                  : (TM_RICHTEXT | TM_MULTILEVELUNDO | TM_MULTICODEPAGE);
        SendMessageW(h, EM_SETTEXTMODE, mode, 0);
        SetWindowTextW(h, keep.c_str());
        SendMessageW(h, EM_SETMODIFY, FALSE, 0);
    } else if (prop == "ZOOM" && rich) {
        int64_t z = v.to_int();
        if (z == 100) SendMessageW(h, EM_SETZOOM, 0, 0);
        else          SendMessageW(h, EM_SETZOOM, (WPARAM)z, 100);
    } else if (prop == "SPELLCHECK" && rich) {
        LRESULT lang = SendMessageW(h, EM_GETLANGOPTIONS, 0, 0);
        lang = v.to_bool() ? (lang | IMF_SPELLCHECKING) : (lang & ~IMF_SPELLCHECKING);
        SendMessageW(h, EM_SETLANGOPTIONS, 0, lang);
        const WPARAM ctf = SES_USECTF | SES_CTFALLOWEMBED | SES_CTFALLOWSMARTTAG |
                           SES_CTFALLOWPROOFING;
        SendMessageW(h, EM_SETEDITSTYLE, v.to_bool() ? ctf : 0, ctf);
    } else if (prop == "DROPFILES" && rich) {
        // Rich edit is an OLE drop target of its own and would refuse a file;
        // without it the window takes Explorer drops as WM_DROPFILES.
        if (v.to_bool()) RevokeDragDrop(h);
        DragAcceptFiles(h, v.to_bool() ? TRUE : FALSE);
    } else if (prop == "BACKCOLOR" && rich) {
        SendMessageW(h, EM_SETBKGNDCOLOR, 0, (LPARAM)rgb_to_colorref((int)v.to_int()));
        return false;   // the generic path records it for GET
    } else if (prop == "FORECOLOR" && rich) {
        CHARFORMAT2W cf = {};
        cf.cbSize = sizeof(cf);
        cf.dwMask = CFM_COLOR;
        cf.crTextColor = rgb_to_colorref((int)v.to_int());
        SendMessageW(h, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
        SendMessageW(h, EM_SETCHARFORMAT, SCF_DEFAULT, (LPARAM)&cf);
        return false;
    } else if (rich && rich_set_format(h, prop, v)) {
        return true;
    } else {
        return false;
    }
    return true;
}

bool edit_get_prop(int handle, FormsItem& it, const std::string& prop, Value& out) {
    HWND h = it.hwnd;
    bool rich = it.kind == "RICHTEXT";
    if (prop == "SELSTART" || prop == "SELLENGTH" || prop == "SELTEXT") {
        std::wstring w = edit_wtext(h);
        size_t a, b;
        edit_getsel(it, w, a, b);
        if (prop == "SELSTART") out = Value::make_i64(u16_to_u8(w, a));
        else if (prop == "SELLENGTH") out = Value::make_i64(u16_to_u8(w, b) - u16_to_u8(w, a));
        else out = Value::make_string(narrow(w.substr(a, b - a)));
    } else if (prop == "MARGIN") {
        out = Value::make_i64(lg((int)LOWORD(SendMessageW(h, EM_GETMARGINS, 0, 0))));
    } else if (prop == "CANUNDO") {
        out = Value::make_bool(SendMessageW(h, EM_CANUNDO, 0, 0) != 0);
    } else if (prop == "CANREDO") {
        out = Value::make_bool(rich && SendMessageW(h, EM_CANREDO, 0, 0) != 0);
    } else if (prop == "MODIFIED") {
        out = Value::make_bool(SendMessageW(h, EM_GETMODIFY, 0, 0) != 0);
    } else if (prop == "ACCEPTSTAB") {
        out = Value::make_bool(g_accepts_tab.count(handle) != 0);
    } else if (prop == "TABWIDTH") {
        auto tw = g_tab_width.find(handle);
        out = Value::make_i64(tw != g_tab_width.end() ? tw->second : 8);
    } else if (prop == "WORDWRAP" && rich) {
        out = Value::make_bool(g_rich_nowrap.count(handle) == 0);
    } else if (prop == "WORDWRAP") {
        LONG_PTR s = GetWindowLongPtrW(h, GWL_STYLE);
        out = Value::make_bool((s & ES_MULTILINE) && !(s & ES_AUTOHSCROLL));
    } else if (prop == "HIDESELECTION" && rich) {
        out = Value::make_bool((SendMessageW(h, EM_GETOPTIONS, 0, 0) & ECO_NOHIDESEL) == 0);
    } else if (prop == "HIDESELECTION") {
        out = Value::make_bool((GetWindowLongPtrW(h, GWL_STYLE) & ES_NOHIDESEL) == 0);
    } else if (prop == "PLAINTEXT" && rich) {
        out = Value::make_bool((SendMessageW(h, EM_GETTEXTMODE, 0, 0) & TM_PLAINTEXT) != 0);
    } else if (prop == "ZOOM" && rich) {
        int num = 0, den = 0;
        SendMessageW(h, EM_GETZOOM, (WPARAM)&num, (LPARAM)&den);
        out = Value::make_i64(den > 0 && num > 0 ? MulDiv(num, 100, den) : 100);
    } else if (prop == "SPELLCHECK" && rich) {
        out = Value::make_bool((SendMessageW(h, EM_GETLANGOPTIONS, 0, 0) & IMF_SPELLCHECKING) != 0);
    } else if (prop == "RUNS" && rich) {
        out = rich_runs(h);
    } else if (rich && rich_get_format(h, prop, out)) {
    } else if (prop == "LINECOUNT" || prop == "CARETLINE" || prop == "CARETCOL") {
        // Lines of the text, not of the display: a wrapped line counts once.
        std::wstring w = edit_wtext(h);
        size_t a, b;
        edit_getsel(it, w, a, b);
        if (prop == "LINECOUNT") {
            out = Value::make_i64((int64_t)std::count(w.begin(), w.end(), L'\n') + 1);
        } else if (prop == "CARETLINE") {
            out = Value::make_i64((int64_t)std::count(w.begin(), w.begin() + b, L'\n') + 1);
        } else {
            size_t nl_at = b > 0 ? w.rfind(L'\n', b - 1) : std::wstring::npos;
            size_t start = nl_at == std::wstring::npos ? 0 : nl_at + 1;
            out = Value::make_i64((int64_t)(b - start) + 1);
        }
    } else {
        return false;
    }
    return true;
}

void set_prop(int handle, FormsItem& it, const std::string& prop, const Value& v, const char* who) {
    if (is_edit_kind(it.kind) && edit_set_prop(handle, it, prop, v)) return;
    if (it.kind == "MENU") {
        FormsItem& f = form_of(it.form, who);
        HMENU bar = GetMenu(f.hwnd);
        if (prop == "ENABLED") {
            EnableMenuItem(bar, handle, MF_BYCOMMAND | (v.to_bool() ? MF_ENABLED : MF_GRAYED));
        } else if (prop == "CHECKED") {
            CheckMenuItem(bar, handle, MF_BYCOMMAND | (v.to_bool() ? MF_CHECKED : MF_UNCHECKED));
        } else if (prop == "TEXT") {
            ModifyMenuW(bar, handle, MF_BYCOMMAND | MF_STRING, handle,
                        widen(value_text(v)).c_str());
            DrawMenuBar(f.hwnd);
        } else if (prop == "VALUE") {
            if (v.to_bool())
                SendMessageW(f.hwnd, WM_COMMAND, MAKEWPARAM(handle, 0), 0);
        } else {
            throw std::runtime_error(std::string(who) + ": unknown property '" + prop +
                                     "' for MENU");
        }
        return;
    }

    if (it.kind == "TOOLBTN") {
        if (prop == "ENABLED") {
            SendMessageW(it.hwnd, TB_ENABLEBUTTON, handle, MAKELPARAM(v.to_bool() ? 1 : 0, 0));
        } else if (prop == "CHECKED") {
            SendMessageW(it.hwnd, TB_CHECKBUTTON, handle, MAKELPARAM(v.to_bool() ? 1 : 0, 0));
        } else if (prop == "VALUE") {
            if (v.to_bool())
                SendMessageW(GetParent(it.hwnd), WM_COMMAND, MAKEWPARAM(handle, 0),
                             (LPARAM)it.hwnd);
        } else {
            throw std::runtime_error(std::string(who) + ": unknown property '" + prop +
                                     "' for TOOLBTN");
        }
        return;
    }

    if (it.kind == "STATUSBAR") {
        if (prop == "TEXT") {
            if (v.type == ValueType::ARRAY) {
                auto& els = v.as_array()->elements;
                for (size_t i = 0; i < els.size(); i++)
                    SendMessageW(it.hwnd, SB_SETTEXTW, i,
                                 (LPARAM)widen(value_text(els[i])).c_str());
            } else {
                SendMessageW(it.hwnd, SB_SETTEXTW, 0,
                             (LPARAM)widen(value_text(v)).c_str());
            }
            return;
        }
        if (prop == "VISIBLE") {
            ShowWindow(it.hwnd, v.to_bool() ? SW_SHOW : SW_HIDE);
            layout_form(it.form);
            return;
        }
        throw std::runtime_error(std::string(who) + ": unknown property '" + prop +
                                 "' for STATUSBAR");
    }

    bool is_list = it.kind == "LISTBOX" || it.kind == "COMBO";
    HWND h = it.hwnd;

    if (prop == "MAXIMIZED" && is_form_kind(it.kind)) {
        if (it.kind == "MDICHILD") {
            FormsItem& frame = item_of(it.form, who);
            SendMessageW(frame.mdi_client, v.to_bool() ? WM_MDIMAXIMIZE : WM_MDIRESTORE,
                         (WPARAM)h, 0);
        } else {
            ShowWindow(h, v.to_bool() ? SW_MAXIMIZE : SW_RESTORE);
        }
        return;
    }

    if (prop == "PLACEMENT" && it.kind == "FORM") {
        int x, y, w, hh, zoomed;
        std::string s = v.to_string();
        if (sscanf(s.c_str(), "%d,%d,%d,%d,%d", &x, &y, &w, &hh, &zoomed) != 5) return;
        if (w < 120 || hh < 80) return;
        WINDOWPLACEMENT wp = { sizeof(wp) };
        GetWindowPlacement(h, &wp);
        wp.rcNormalPosition = fit_to_monitors(RECT{ x, y, x + w, y + hh });
        if (IsWindowVisible(h)) {
            wp.showCmd = zoomed ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        } else {
            wp.showCmd = SW_HIDE;
            if (zoomed) g_show_maximized.insert(handle); else g_show_maximized.erase(handle);
        }
        SetWindowPlacement(h, &wp);
        return;
    }

    if (prop == "TOPMOST" && is_form_kind(it.kind)) {
        SetWindowPos(h, v.to_bool() ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE);
        return;
    }

    if (prop == "DROPFILES") {
        DragAcceptFiles(h, v.to_bool() ? TRUE : FALSE);
        return;
    }

    if (prop == "DARKMODE" && is_form_kind(it.kind)) {
        set_dark_mode(handle, h, v.to_bool());
        return;
    }

    if (prop == "BORDERSTYLE" && it.kind == "FORM") {
        int bs = (int)v.to_int();
        if (bs < 0 || bs > 5)
            throw std::runtime_error(std::string(who) + ": BORDERSTYLE must be 0..5");
        set_border_style(h, bs);
        return;
    }

    // An owned form stays above its owner, minimises with it and has no
    // taskbar button of its own. 0 makes it free-standing again.
    if (prop == "OWNER" && it.kind == "FORM") {
        int oh = (int)v.to_int();
        HWND owner = nullptr;
        if (oh != 0) {
            FormsItem& o = form_of(oh, who);
            if (o.hwnd == h)
                throw std::runtime_error(std::string(who) + ": a form cannot own itself");
            owner = o.hwnd;
        }
        SetWindowLongPtrW(h, GWLP_HWNDPARENT, (LONG_PTR)owner);
        return;
    }

    if (prop == "TEXT") {
        SetWindowTextW(h, widen(value_text(v)).c_str());
    } else if (prop == "ENABLED") {
        EnableWindow(h, v.to_bool());
    } else if (prop == "VISIBLE") {
        ShowWindow(h, v.to_bool() ? SW_SHOW : SW_HIDE);
    } else if (prop == "CHECKED") {
        SendMessageW(h, BM_SETCHECK, v.to_bool() ? BST_CHECKED : BST_UNCHECKED, 0);
    } else if (prop == "ITEMS" && is_list) {
        reset_items(h, it.kind, v);
    } else if (prop == "ADDITEM" && is_list) {
        SendMessageW(h, it.kind == "COMBO" ? CB_ADDSTRING : LB_ADDSTRING,
                     0, (LPARAM)widen(value_text(v)).c_str());
    } else if (prop == "CLEAR" && is_list) {
        SendMessageW(h, it.kind == "COMBO" ? CB_RESETCONTENT : LB_RESETCONTENT, 0, 0);
    } else if (prop == "SELINDEX" && is_list) {
        SendMessageW(h, it.kind == "COMBO" ? CB_SETCURSEL : LB_SETCURSEL,
                     (WPARAM)v.to_int(), 0);
    } else if (prop == "VALUE" && it.kind == "BUTTON") {
        if (v.to_bool()) SendMessageW(h, BM_CLICK, 0, 0);
    } else if (prop == "VALUE" && it.kind == "PROGRESS") {
        SendMessageW(h, PBM_SETPOS, (WPARAM)v.to_int(), 0);
    } else if (prop == "VALUE" && it.kind == "SLIDER") {
        SendMessageW(h, TBM_SETPOS, TRUE, (LPARAM)v.to_int());
    } else if (prop == "VALUE" && it.kind == "UPDOWN") {
        SendMessageW(h, UDM_SETPOS32, 0, (LPARAM)v.to_int());
    } else if (prop == "MAX" && it.kind == "PROGRESS") {
        SendMessageW(h, PBM_SETRANGE32, 0, (LPARAM)v.to_int());
    } else if (prop == "MAX" && it.kind == "SLIDER") {
        SendMessageW(h, TBM_SETRANGEMAX, TRUE, (LPARAM)v.to_int());
    } else if (prop == "MIN" && it.kind == "SLIDER") {
        SendMessageW(h, TBM_SETRANGEMIN, TRUE, (LPARAM)v.to_int());
    } else if ((prop == "MIN" || prop == "MAX") && it.kind == "UPDOWN") {
        int lo = 0, hi = 0;
        SendMessageW(h, UDM_GETRANGE32, (WPARAM)&lo, (LPARAM)&hi);
        if (prop == "MIN") lo = (int)v.to_int(); else hi = (int)v.to_int();
        SendMessageW(h, UDM_SETRANGE32, lo, hi);
    } else if (prop == "FORECOLOR") {
        g_fore[handle] = (int)v.to_int();
        // A list view draws its own rows and takes its colours by message.
        if (it.kind == "LISTVIEW")
            SendMessageW(h, LVM_SETTEXTCOLOR, 0, (LPARAM)rgb_to_colorref((int)v.to_int()));
        InvalidateRect(h, nullptr, TRUE);
    } else if (prop == "BACKCOLOR") {
        auto old = g_back_brush.find(handle);
        if (old != g_back_brush.end()) DeleteObject(old->second);
        int rgb = (int)v.to_int();
        if (it.kind == "LISTVIEW") {
            SendMessageW(h, LVM_SETBKCOLOR, 0, (LPARAM)rgb_to_colorref(rgb));
            SendMessageW(h, LVM_SETTEXTBKCOLOR, 0, (LPARAM)rgb_to_colorref(rgb));
        }
        g_back[handle] = rgb;
        g_back_brush[handle] = CreateSolidBrush(rgb_to_colorref(rgb));
        InvalidateRect(h, nullptr, TRUE);
    } else if (prop == "FONT") {
        auto old = g_fonts.find(handle);
        if (old != g_fonts.end()) DeleteObject(old->second);
        HFONT hf = make_font(v);
        g_fonts[handle] = hf;
        SendMessageW(h, WM_SETFONT, (WPARAM)hf, TRUE);
        if (it.buddy) SendMessageW(it.buddy, WM_SETFONT, (WPARAM)hf, TRUE);
        if (is_edit_kind(it.kind)) apply_tab_width(it, handle);
        InvalidateRect(h, nullptr, TRUE);
    } else if (prop == "TAG") {
        g_tags[handle] = v;
    } else if (prop == "TOOLTIP") {
        std::string text = v.to_string();
        g_ctl_tips[handle] = text;
        HWND fh = g_items.count(it.form) ? g_items[it.form].hwnd : h;
        HWND tip = tip_window(it.form ? it.form : handle, fh);
        if (tip) {
            std::wstring w = widen(text);
            TTTOOLINFOW ti = { sizeof(ti) };
            ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            ti.hwnd = fh;
            ti.uId = (UINT_PTR)h;
            ti.lpszText = (LPWSTR)w.c_str();
            SendMessageW(tip, TTM_DELTOOLW, 0, (LPARAM)&ti);
            SendMessageW(tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
        }
    } else if (prop == "ALIGN") {
        std::string a = upname(v.to_string());
        bool edit = (it.kind == "TEXTBOX" || it.kind == "RICHTEXT");
        DWORD all = edit ? (ES_LEFT | ES_CENTER | ES_RIGHT) : (SS_LEFT | SS_CENTER | SS_RIGHT);
        DWORD want = edit ? ES_LEFT : SS_LEFT;
        if (a == "CENTER") want = edit ? ES_CENTER : SS_CENTER;
        else if (a == "RIGHT") want = edit ? ES_RIGHT : SS_RIGHT;
        restyle(h, all, want);
    } else if (prop == "MAXLENGTH") {
        SendMessageW(h, EM_SETLIMITTEXT, (WPARAM)v.to_int(), 0);
    } else if (prop == "PASSWORD") {
        // an empty string or FALSE turns it back into a plain field
        std::string s = (v.type == ValueType::STRING) ? v.as_string()->data : "";
        wchar_t ch = 0;
        if (!s.empty()) ch = widen(s)[0];
        else if (v.type != ValueType::STRING && v.to_bool()) ch = L'*';
        SendMessageW(h, EM_SETPASSWORDCHAR, (WPARAM)ch, 0);
        InvalidateRect(h, nullptr, TRUE);
    } else if (prop == "LOCKED") {
        SendMessageW(h, EM_SETREADONLY, (WPARAM)(v.to_bool() ? TRUE : FALSE), 0);
    } else if (prop == "TABSTOP") {
        restyle(h, WS_TABSTOP, v.to_bool() ? WS_TABSTOP : 0);
    } else if (prop == "TABINDEX") {
        // Tab order in Win32 is the sibling z-order. Position 0 means first.
        int want = (int)v.to_int();
        std::vector<HWND> sibs;
        for (HWND s = GetWindow(GetParent(h), GW_CHILD); s; s = GetWindow(s, GW_HWNDNEXT))
            if (s != h) sibs.push_back(s);
        if (want <= 0) {
            SetWindowPos(h, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        } else {
            size_t after = (size_t)want - 1;
            if (after >= sibs.size()) after = sibs.empty() ? 0 : sibs.size() - 1;
            if (!sibs.empty())
                SetWindowPos(h, sibs[after], 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    } else if (prop == "CURSOR") {
        std::string c = upname(v.to_string());
        LPCWSTR id = (LPCWSTR)IDC_ARROW;
        if (c == "WAIT" || c == "HOURGLASS") id = (LPCWSTR)IDC_WAIT;
        else if (c == "HAND") id = (LPCWSTR)IDC_HAND;
        else if (c == "IBEAM" || c == "TEXT") id = (LPCWSTR)IDC_IBEAM;
        else if (c == "CROSS") id = (LPCWSTR)IDC_CROSS;
        else if (c == "SIZEALL") id = (LPCWSTR)IDC_SIZEALL;
        else if (c == "SIZEWE") id = (LPCWSTR)IDC_SIZEWE;
        else if (c == "SIZENS") id = (LPCWSTR)IDC_SIZENS;
        else if (c == "NO") id = (LPCWSTR)IDC_NO;
        g_cursors[handle] = LoadCursorW(nullptr, id);
    } else if (prop == "COLOR" && it.kind == "SHAPE") {
        int rgb = (int)v.to_int();
        auto old = g_shape_brushes.find(handle);
        if (old != g_shape_brushes.end()) DeleteObject(old->second);
        g_shape_colors[handle] = rgb;
        g_shape_brushes[handle] = CreateSolidBrush(rgb_to_colorref(rgb));
        InvalidateRect(h, nullptr, TRUE);
    } else if (prop == "PICTURE" && it.kind == "PICTURE") {
        std::string path = resolve_data_path(value_text(v));
        if (!picture_load(handle, path))
            throw std::runtime_error(std::string(who) + ": cannot load image '" + path + "'");
    } else if (it.kind == "PICTURE" &&
               (prop == "SCALEMODE" || prop == "ZOOM" || prop == "SCROLLX" || prop == "SCROLLY")) {
        PicView& pv = g_picviews[handle];
        std::string was = pv.mode;
        if (prop == "SCALEMODE") {
            std::string m = value_text(v);
            for (auto& c : m) c = (char)toupper((unsigned char)c);
            if (m != "STRETCH" && m != "FIT" && m != "ZOOM")
                throw std::runtime_error(std::string(who) + ": SCALEMODE is \"stretch\", \"fit\" or \"zoom\"");
            pv.mode = m;
        } else if (prop == "ZOOM") {
            double z = v.to_double();
            if (!(z >= 0.01 && z <= 32))
                throw std::runtime_error(std::string(who) + ": ZOOM is between 0.01 and 32");
            pv.zoom = z;
            pv.mode = "ZOOM";
        } else if (prop == "SCROLLX") {
            pv.sx = v.to_double();
        } else {
            pv.sy = v.to_double();
        }
        if (pv.mode != was) {
            if (pv.mode == "STRETCH") {
                picview_drop_cache(pv);
                if (pv.full) picview_apply_stretch(handle, pv);
            } else if (was == "STRETCH") {
                SendMessageW(h, STM_SETIMAGE, IMAGE_BITMAP, 0);
                auto old = g_pictures.find(handle);
                if (old != g_pictures.end()) { DeleteObject(old->second); g_pictures.erase(old); }
            }
        }
        RECT rc;
        GetClientRect(h, &rc);
        double scale, ox, oy;
        if (pv.mode != "STRETCH") picview_geometry(pv, rc.right, rc.bottom, scale, ox, oy);
        InvalidateRect(h, nullptr, FALSE);
    } else if (prop == "TEXT" && it.kind == "UPDOWN") {
        SetWindowTextW(it.buddy, widen(value_text(v)).c_str());
    } else if (prop == "COLUMNS" && it.kind == "LISTVIEW") {
        while (SendMessageW(h, LVM_DELETECOLUMN, 0, 0)) {}
        if (v.type == ValueType::ARRAY) {
            auto& cols = v.as_array()->elements;
            for (size_t i = 0; i < cols.size(); i++) {
                std::string text;
                int width = 100;
                if (cols[i].type == ValueType::OBJECT) {
                    const Value* tv2 = cols[i].as_object()->get("text");
                    const Value* wv = cols[i].as_object()->get("width");
                    if (tv2) text = value_text(*tv2);
                    if (wv) width = (int)wv->to_int();
                } else {
                    text = value_text(cols[i]);
                }
                std::wstring wt = widen(text);
                LVCOLUMNW col = {};
                col.mask = LVCF_TEXT | LVCF_WIDTH;
                col.pszText = (LPWSTR)wt.c_str();
                col.cx = px(width);
                SendMessageW(h, LVM_INSERTCOLUMNW, i, (LPARAM)&col);
            }
        }
    } else if (prop == "ITEMS" && it.kind == "LISTVIEW") {
        SendMessageW(h, LVM_DELETEALLITEMS, 0, 0);
        if (v.type == ValueType::ARRAY)
            for (auto& row : v.as_array()->elements) lv_add_row(h, row);
    } else if (prop == "ADDITEM" && it.kind == "LISTVIEW") {
        lv_add_row(h, v);
    } else if (prop == "CLEAR" && it.kind == "LISTVIEW") {
        SendMessageW(h, LVM_DELETEALLITEMS, 0, 0);
    } else if (prop == "SELINDEX" && it.kind == "LISTVIEW") {
        LVITEMW item = {};
        item.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        item.state = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageW(h, LVM_SETITEMSTATE, (WPARAM)v.to_int(), (LPARAM)&item);
    } else if (prop == "CLEAR" && it.kind == "TREEVIEW") {
        SendMessageW(h, TVM_DELETEITEM, 0, (LPARAM)TVI_ROOT);
        for (auto nit = g_tree_nodes.begin(); nit != g_tree_nodes.end();) {
            if (nit->second.tree == handle) {
                g_nodes_by_item.erase(nit->second.hitem);
                nit = g_tree_nodes.erase(nit);
            } else {
                ++nit;
            }
        }
    } else if (prop == "SELNODE" && it.kind == "TREEVIEW") {
        auto nit = g_tree_nodes.find((int)v.to_int());
        if (nit != g_tree_nodes.end())
            SendMessageW(h, TVM_SELECTITEM, TVGN_CARET, (LPARAM)nit->second.hitem);
    } else if (prop == "EXPAND" && it.kind == "TREEVIEW") {
        auto nit = g_tree_nodes.find((int)v.to_int());
        if (nit != g_tree_nodes.end())
            SendMessageW(h, TVM_EXPAND, TVE_EXPAND, (LPARAM)nit->second.hitem);
    } else if (prop == "SELINDEX" && it.kind == "TABS") {
        SendMessageW(h, TCM_SETCURSEL, (WPARAM)v.to_int(), 0);
        apply_tab_visibility(handle);
    } else if (prop == "VALUE" && it.kind == "DATETIME") {
        SYSTEMTIME st = epoch_to_systime(v.to_double());
        SendMessageW(h, DTM_SETSYSTEMTIME, GDT_VALID, (LPARAM)&st);
    } else if (prop == "FOCUS") {
        SetFocus(h);
    } else if (prop == "INTERVAL" && it.kind == "TIMER") {
        FormsItem& f = form_of(it.form, who);
        int ms = (int)v.to_int();
        if (ms > 0) SetTimer(f.hwnd, handle, ms, nullptr);
        else        KillTimer(f.hwnd, handle);
    } else if (prop == "X" || prop == "Y" || prop == "WIDTH" || prop == "HEIGHT") {
        RECT rc;
        GetWindowRect(h, &rc);
        POINT tl = { rc.left, rc.top };
        HWND parent = GetParent(h);
        if (parent) ScreenToClient(parent, &tl);
        int x = tl.x, y = tl.y, w = rc.right - rc.left, hh = rc.bottom - rc.top;
        int n = px((int)v.to_int());
        if (prop == "X") x = n; else if (prop == "Y") y = n;
        else if (prop == "WIDTH") w = n; else hh = n;
        MoveWindow(h, x, y, w, hh, TRUE);
        // A label redraws only what it newly covers, so its old centred or
        // right-aligned text stayed where it was.
        InvalidateRect(h, nullptr, TRUE);
    } else {
        throw std::runtime_error(std::string(who) + ": unknown property '" + prop +
                                 "' for " + it.kind);
    }
}

Value get_prop(int handle, FormsItem& it, const std::string& prop, const char* who) {
    Value edit_out;
    if (is_edit_kind(it.kind) && edit_get_prop(handle, it, prop, edit_out)) return edit_out;
    if (it.kind == "PICTURE" &&
        (prop == "SCALEMODE" || prop == "ZOOM" || prop == "SCROLLX" || prop == "SCROLLY" ||
         prop == "SCALE" || prop == "IMAGEWIDTH" || prop == "IMAGEHEIGHT" ||
         prop == "CENTERX" || prop == "CENTERY")) {
        PicView& pv = g_picviews[handle];
        if (prop == "CENTERX" || prop == "CENTERY") {
            RECT crc;
            GetClientRect(it.hwnd, &crc);
            double ix, iy;
            picture_image_point(handle, crc.right / 2, crc.bottom / 2, ix, iy);
            return Value::make_f64(prop == "CENTERX" ? ix : iy);
        }
        if (prop == "IMAGEWIDTH") return Value::make_i64(pv.w);
        if (prop == "IMAGEHEIGHT") return Value::make_i64(pv.h);
        if (prop == "ZOOM") return Value::make_f64(pv.zoom);
        if (prop == "SCALEMODE") {
            std::string m = pv.mode;
            for (auto& c : m) c = (char)tolower((unsigned char)c);
            return Value::make_string(m);
        }
        RECT rc;
        GetClientRect(it.hwnd, &rc);
        if (pv.mode == "STRETCH") {
            if (prop == "SCALE") return Value::make_f64(pv.w > 0 ? (double)rc.right / pv.w : 1.0);
            return Value::make_f64(prop == "SCROLLX" ? pv.sx : pv.sy);
        }
        double scale, ox, oy;
        picview_geometry(pv, rc.right, rc.bottom, scale, ox, oy);
        if (prop == "SCALE") return Value::make_f64(scale);
        return Value::make_f64(prop == "SCROLLX" ? pv.sx : pv.sy);
    }
    if (it.kind == "MENU") {
        if (prop == "NAME") return Value::make_string(it.name);
        if (prop == "KIND") return Value::make_string(it.kind);
        FormsItem& f = form_of(it.form, who);
        UINT state = GetMenuState(GetMenu(f.hwnd), handle, MF_BYCOMMAND);
        if (prop == "CHECKED") return Value::make_bool((state & MF_CHECKED) != 0);
        if (prop == "ENABLED") return Value::make_bool((state & (MF_GRAYED | MF_DISABLED)) == 0);
        throw std::runtime_error(std::string(who) + ": unknown property '" + prop +
                                 "' for MENU");
    }

    if (it.kind == "TOOLBTN") {
        if (prop == "NAME") return Value::make_string(it.name);
        if (prop == "KIND") return Value::make_string(it.kind);
        if (prop == "ENABLED")
            return Value::make_bool(SendMessageW(it.hwnd, TB_ISBUTTONENABLED, handle, 0) != 0);
        if (prop == "CHECKED")
            return Value::make_bool(SendMessageW(it.hwnd, TB_ISBUTTONCHECKED, handle, 0) != 0);
        throw std::runtime_error(std::string(who) + ": unknown property '" + prop +
                                 "' for TOOLBTN");
    }

    if (it.kind == "STATUSBAR" && prop == "TEXT") {
        int len = (int)LOWORD(SendMessageW(it.hwnd, SB_GETTEXTLENGTHW, 0, 0));
        std::wstring w(len + 1, 0);
        SendMessageW(it.hwnd, SB_GETTEXTW, 0, (LPARAM)&w[0]);
        w.resize(len);
        return Value::make_string(narrow(w));
    }

    bool is_list = it.kind == "LISTBOX" || it.kind == "COMBO";
    HWND h = it.hwnd;

    if (prop == "MAXIMIZED" && is_form_kind(it.kind))
        return Value::make_bool(IsZoomed(h) != 0);
    if (prop == "PLACEMENT" && it.kind == "FORM") {
        WINDOWPLACEMENT wp = { sizeof(wp) };
        GetWindowPlacement(h, &wp);
        const RECT& r = wp.rcNormalPosition;
        bool zoomed = !IsWindowVisible(h) ? g_show_maximized.count(handle) != 0
                    : IsIconic(h) ? (wp.flags & WPF_RESTORETOMAXIMIZED) != 0 : IsZoomed(h) != 0;
        char buf[96];
        snprintf(buf, sizeof(buf), "%d,%d,%d,%d,%d", (int)r.left, (int)r.top,
                 (int)(r.right - r.left), (int)(r.bottom - r.top), zoomed ? 1 : 0);
        return Value::make_string(buf);
    }
    if (prop == "DARKMODE" && is_form_kind(it.kind))
        return Value::make_bool(g_dark_forms.count(handle) != 0);
    if (prop == "BORDERSTYLE" && it.kind == "FORM")
        return Value::make_i64(border_style_of(h));
    if (prop == "OWNER" && it.kind == "FORM") {
        HWND owner = (HWND)GetWindowLongPtrW(h, GWLP_HWNDPARENT);
        auto oit = owner ? g_byhwnd.find(owner) : g_byhwnd.end();
        return Value::make_i64(oit != g_byhwnd.end() ? oit->second : 0);
    }
    if (prop == "TOPMOST" && is_form_kind(it.kind))
        return Value::make_bool((GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
    if (prop == "VALUE" && it.kind == "PROGRESS")
        return Value::make_i64((int)SendMessageW(h, PBM_GETPOS, 0, 0));
    if (prop == "VALUE" && it.kind == "SLIDER")
        return Value::make_i64((int)SendMessageW(h, TBM_GETPOS, 0, 0));
    if (prop == "VALUE" && it.kind == "UPDOWN")
        return Value::make_i64((int)SendMessageW(h, UDM_GETPOS32, 0, 0));
    if (prop == "FORECOLOR") {
        auto f = g_fore.find(handle);
        return Value::make_i64(f == g_fore.end() ? -1 : f->second);
    }
    if (prop == "BACKCOLOR") {
        auto b = g_back.find(handle);
        return Value::make_i64(b == g_back.end() ? -1 : b->second);
    }
    if (prop == "TAG") {
        auto t = g_tags.find(handle);
        return t == g_tags.end() ? Value::make_none() : t->second;
    }
    if (prop == "TOOLTIP") {
        auto t = g_ctl_tips.find(handle);
        return Value::make_string(t == g_ctl_tips.end() ? "" : t->second);
    }
    if (prop == "MAXLENGTH")
        return Value::make_i64((int64_t)SendMessageW(h, EM_GETLIMITTEXT, 0, 0));
    if (prop == "LOCKED")
        return Value::make_bool((GetWindowLongPtrW(h, GWL_STYLE) & ES_READONLY) != 0);
    if (prop == "TABSTOP")
        return Value::make_bool((GetWindowLongPtrW(h, GWL_STYLE) & WS_TABSTOP) != 0);
    if (prop == "DROPFILES")
        return Value::make_bool((GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_ACCEPTFILES) != 0);
    if (prop == "COLOR" && it.kind == "SHAPE") {
        auto cit = g_shape_colors.find(handle);
        return Value::make_i64(cit != g_shape_colors.end() ? cit->second : 0);
    }
    if (prop == "TEXT" && it.kind == "UPDOWN")
        return Value::make_string(get_hwnd_text(it.buddy));
    if (it.kind == "LISTVIEW") {
        if (prop == "COUNT")
            return Value::make_i64((int)SendMessageW(h, LVM_GETITEMCOUNT, 0, 0));
        if (prop == "SELINDEX")
            return Value::make_i64((int)SendMessageW(h, LVM_GETNEXTITEM, (WPARAM)-1,
                                                     LVNI_SELECTED));
        if (prop == "SELTEXT") {
            int sel = (int)SendMessageW(h, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
            return Value::make_string(sel >= 0 ? lv_cell_text(h, sel, 0) : "");
        }
    }
    if (it.kind == "TREEVIEW") {
        if (prop == "COUNT")
            return Value::make_i64((int)SendMessageW(h, TVM_GETCOUNT, 0, 0));
        if (prop == "SELNODE") {
            HTREEITEM sel = (HTREEITEM)SendMessageW(h, TVM_GETNEXTITEM, TVGN_CARET, 0);
            auto nit = sel ? g_nodes_by_item.find(sel) : g_nodes_by_item.end();
            return Value::make_i64(nit != g_nodes_by_item.end() ? nit->second : 0);
        }
        if (prop == "SELTEXT") {
            HTREEITEM sel = (HTREEITEM)SendMessageW(h, TVM_GETNEXTITEM, TVGN_CARET, 0);
            return Value::make_string(sel ? tv_item_text(h, sel) : "");
        }
    }
    if (it.kind == "TABS") {
        if (prop == "SELINDEX")
            return Value::make_i64((int)SendMessageW(h, TCM_GETCURSEL, 0, 0));
        if (prop == "COUNT")
            return Value::make_i64((int)SendMessageW(h, TCM_GETITEMCOUNT, 0, 0));
    }
    if (prop == "VALUE" && it.kind == "DATETIME") {
        SYSTEMTIME st = {};
        if (SendMessageW(h, DTM_GETSYSTEMTIME, 0, (LPARAM)&st) == GDT_VALID)
            return Value::make_f64(systime_to_epoch(st));
        return Value::make_f64(0);
    }
    if (prop == "TEXT")    return Value::make_string(get_hwnd_text(h));
    if (prop == "ENABLED") return Value::make_bool(IsWindowEnabled(h) != 0);
    if (prop == "VISIBLE") return Value::make_bool(IsWindowVisible(h) != 0);
    if (prop == "CHECKED")
        return Value::make_bool(SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED);
    if (prop == "NAME") return Value::make_string(it.name);
    if (prop == "KIND") return Value::make_string(it.kind);
    if (prop == "HWND") return Value::make_i64((int64_t)(intptr_t)h);
    if (prop == "SELINDEX" && is_list)
        return Value::make_i64((int)SendMessageW(h, it.kind == "COMBO" ? CB_GETCURSEL : LB_GETCURSEL, 0, 0));
    if (prop == "COUNT" && is_list)
        return Value::make_i64((int)SendMessageW(h, it.kind == "COMBO" ? CB_GETCOUNT : LB_GETCOUNT, 0, 0));
    if (prop == "SELTEXT" && is_list) {
        UINT getsel = it.kind == "COMBO" ? CB_GETCURSEL : LB_GETCURSEL;
        UINT gettextlen = it.kind == "COMBO" ? CB_GETLBTEXTLEN : LB_GETTEXTLEN;
        UINT gettext = it.kind == "COMBO" ? CB_GETLBTEXT : LB_GETTEXT;
        int idx = (int)SendMessageW(h, getsel, 0, 0);
        if (idx < 0) return Value::make_string("");
        int len = (int)SendMessageW(h, gettextlen, idx, 0);
        std::wstring w(len + 1, 0);
        SendMessageW(h, gettext, idx, (LPARAM)&w[0]);
        w.resize(len);
        return Value::make_string(narrow(w));
    }
    if (prop == "X" || prop == "Y" || prop == "WIDTH" || prop == "HEIGHT") {
        RECT rc;
        GetWindowRect(h, &rc);
        if (prop == "WIDTH")  return Value::make_i64(lg(rc.right - rc.left));
        if (prop == "HEIGHT") return Value::make_i64(lg(rc.bottom - rc.top));
        POINT tl = { rc.left, rc.top };
        HWND parent = GetParent(h);
        if (parent) ScreenToClient(parent, &tl);
        return Value::make_i64(lg(prop == "X" ? tl.x : tl.y));
    }
    throw std::runtime_error(std::string(who) + ": unknown property '" + prop +
                             "' for " + it.kind);
}

// ── .jdform loader ──────────────────────────────────────────────
// The file is JSON: { "version": 1, "form": {...}, "controls": [...] }.
// Controls are created in file order; a "properties" map on an entry is
// applied through the same FORM.SET path afterwards. Handlers named
// <NAME>_<EVENT> that exist in the program are bound automatically.

const Value* jf_get(const Value& obj, const std::string& key) {
    if (obj.type != ValueType::OBJECT) return nullptr;
    return obj.as_object()->get(key);
}

std::string jf_str(const Value& obj, const std::string& key, const std::string& where,
                   const char* deflt = nullptr) {
    const Value* v = jf_get(obj, key);
    if (!v || v->type == ValueType::NONE) {
        if (deflt) return deflt;
        throw std::runtime_error("FORM.LOAD: " + where + ": missing key \"" + key + "\"");
    }
    if (v->type != ValueType::STRING)
        throw std::runtime_error("FORM.LOAD: " + where + ": key \"" + key + "\" must be a string");
    return v->as_string()->data;
}

int jf_int(const Value& obj, const std::string& key, const std::string& where,
           bool required = true, int deflt = 0) {
    const Value* v = jf_get(obj, key);
    if (!v || v->type == ValueType::NONE) {
        if (!required) return deflt;
        throw std::runtime_error("FORM.LOAD: " + where + ": missing key \"" + key + "\"");
    }
    if (v->type == ValueType::STRING || v->type == ValueType::ARRAY ||
        v->type == ValueType::OBJECT)
        throw std::runtime_error("FORM.LOAD: " + where + ": key \"" + key + "\" must be a number");
    return (int)v->to_int();
}

// ── Menu bar builder ────────────────────────────────────────────
// Spec: array of maps. Keys: "text" (required, "-" = separator, "&" marks
// the Alt accelerator), "name" (makes the item clickable -> NAME_CLICK),
// "key" ("Ctrl+O", "F5", ... - real accelerator + right-aligned hint),
// "items" (submenu array).

bool parse_accel_key(const std::string& spec, WORD& fVirt, WORD& vk) {
    fVirt = FVIRTKEY;
    vk = 0;
    std::string token;
    std::vector<std::string> parts;
    for (char ch : spec + "+") {
        if (ch == '+') {
            if (!token.empty()) parts.push_back(upname(token));
            token.clear();
        } else {
            token += ch;
        }
    }
    if (parts.empty()) return false;
    for (size_t i = 0; i + 1 < parts.size(); i++) {
        if (parts[i] == "CTRL" || parts[i] == "CONTROL") fVirt |= FCONTROL;
        else if (parts[i] == "SHIFT") fVirt |= FSHIFT;
        else if (parts[i] == "ALT") fVirt |= FALT;
        else return false;
    }
    const std::string& k = parts.back();
    static const std::map<std::string, WORD> named = {
        {"DEL", VK_DELETE}, {"DELETE", VK_DELETE}, {"INS", VK_INSERT},
        {"INSERT", VK_INSERT}, {"HOME", VK_HOME}, {"END", VK_END},
        {"PGUP", VK_PRIOR}, {"PGDN", VK_NEXT}, {"LEFT", VK_LEFT},
        {"RIGHT", VK_RIGHT}, {"UP", VK_UP}, {"DOWN", VK_DOWN},
        {"ESC", VK_ESCAPE}, {"TAB", VK_TAB}, {"ENTER", VK_RETURN},
        {"RETURN", VK_RETURN}, {"SPACE", VK_SPACE}, {"BACK", VK_BACK},
        {"PLUS", VK_OEM_PLUS}, {"MINUS", VK_OEM_MINUS}, {"ADD", VK_ADD},
        {"SUBTRACT", VK_SUBTRACT}
    };
    auto nit = named.find(k);
    if (nit != named.end()) { vk = nit->second; return true; }
    if (k.size() == 1 && ((k[0] >= 'A' && k[0] <= 'Z') || (k[0] >= '0' && k[0] <= '9'))) {
        vk = (WORD)k[0];
        return true;
    }
    if (k.size() >= 2 && k[0] == 'F') {
        int fn = atoi(k.c_str() + 1);
        if (fn >= 1 && fn <= 12) { vk = (WORD)(VK_F1 + fn - 1); return true; }
    }
    return false;
}

void build_menu_level(HMENU parent, const Value& arr, int frm,
                      std::vector<ACCEL>& accels, const char* who);

void build_menu_entry(HMENU parent, const Value& entry, int frm,
                      std::vector<ACCEL>& accels, const char* who) {
    if (entry.type == ValueType::STRING && entry.as_string()->data == "-") {
        AppendMenuW(parent, MF_SEPARATOR, 0, nullptr);
        return;
    }
    if (entry.type != ValueType::OBJECT)
        throw std::runtime_error(std::string(who) + ": each menu entry must be a map or \"-\"");
    const Value* tv = jf_get(entry, "text");
    if (!tv || tv->type != ValueType::STRING)
        throw std::runtime_error(std::string(who) + ": a menu entry needs a \"text\" string");
    std::string text = tv->as_string()->data;
    if (text == "-") {
        AppendMenuW(parent, MF_SEPARATOR, 0, nullptr);
        return;
    }
    const Value* items = jf_get(entry, "items");
    if (items) {
        if (items->type != ValueType::ARRAY)
            throw std::runtime_error(std::string(who) + ": menu \"items\" must be an array");
        HMENU sub = CreatePopupMenu();
        build_menu_level(sub, *items, frm, accels, who);
        AppendMenuW(parent, MF_POPUP | MF_STRING, (UINT_PTR)sub, widen(text).c_str());
        return;
    }
    UINT_PTR id = 0;
    const Value* name = jf_get(entry, "name");
    if (name && name->type == ValueType::STRING) {
        id = (UINT_PTR)store_item(nullptr, name->as_string()->data, "MENU", frm);
    }
    const Value* kv = jf_get(entry, "key");
    std::string key = kv && kv->type == ValueType::STRING ? kv->as_string()->data : "";
    if (!key.empty()) {
        WORD fVirt, vk;
        if (!parse_accel_key(key, fVirt, vk))
            throw std::runtime_error(std::string(who) + ": bad accelerator \"" + key + "\"");
        if (id) accels.push_back({ (BYTE)fVirt, vk, (WORD)id });
        text += "\t" + key;
    }
    AppendMenuW(parent, MF_STRING, id, widen(text).c_str());
}

void build_menu_level(HMENU parent, const Value& arr, int frm,
                      std::vector<ACCEL>& accels, const char* who) {
    for (auto& entry : arr.as_array()->elements)
        build_menu_entry(parent, entry, frm, accels, who);
}

void set_form_menu(int frm, const Value& spec, const char* who) {
    FormsItem& f = form_of(frm, who);
    if (spec.type != ValueType::ARRAY)
        throw std::runtime_error(std::string(who) + ": the menu spec must be an array");

    // rebuild from scratch: drop this form's previous menu items + table
    for (auto it = g_items.begin(); it != g_items.end();) {
        if (it->second.kind == "MENU" && it->second.form == frm) it = g_items.erase(it);
        else ++it;
    }
    if (f.haccel) { DestroyAcceleratorTable(f.haccel); f.haccel = nullptr; }

    std::vector<ACCEL> accels;
    HMENU bar = CreateMenu();
    try {
        build_menu_level(bar, spec, frm, accels, who);
    } catch (...) {
        DestroyMenu(bar);
        throw;
    }
    HMENU old = GetMenu(f.hwnd);
    SetMenu(f.hwnd, bar);
    if (old) DestroyMenu(old);
    DrawMenuBar(f.hwnd);
    if (!accels.empty())
        f.haccel = CreateAcceleratorTableW(accels.data(), (int)accels.size());
}

// ── Popup (context) menu ────────────────────────────────────────
// Same spec as the menu bar, so a context menu is written the way a menu is.
// The items register as ordinary MENU handles, which means WM_COMMAND already
// knows how to dispatch them; the handles from the previous popup on this form
// are dropped first so repeatedly opening one does not accumulate them.
std::map<int, std::vector<int>> g_popup_items;

void show_popup_menu(int frm, const Value& spec, bool at_point, int lx, int ly,
                     const char* who) {
    FormsItem& f = form_of(frm, who);
    if (spec.type != ValueType::ARRAY)
        throw std::runtime_error(std::string(who) + ": the menu spec must be an array");

    for (int h : g_popup_items[frm]) g_items.erase(h);
    g_popup_items[frm].clear();

    std::vector<ACCEL> accels;              // a popup has no accelerator table
    HMENU pop = CreatePopupMenu();
    int first = g_next_handle;
    try {
        build_menu_level(pop, spec, frm, accels, who);
    } catch (...) {
        DestroyMenu(pop);
        throw;
    }
    for (int h = first; h < g_next_handle; h++)
        if (g_items.count(h)) g_popup_items[frm].push_back(h);
    for (int h : g_popup_items[frm]) bind_handlers(g_items[h].name, "MENU");

    POINT pt;
    if (at_point) {
        pt.x = px(lx);
        pt.y = px(ly);
        ClientToScreen(f.hwnd, &pt);
    } else {
        GetCursorPos(&pt);
    }
    // Without TPM_RETURNCMD Windows posts WM_COMMAND to the form, which is the
    // path a menu-bar click already takes.
    SetForegroundWindow(f.hwnd);
    TrackPopupMenu(pop, TPM_LEFTALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, f.hwnd, nullptr);
    DestroyMenu(pop);
}

// ── Toolbar builder ─────────────────────────────────────────────
// Spec: array of maps ("-" = separator). Keys: "name" (required ->
// NAME_CLICK), "text" (tooltip), "icon" (stock icon name), "check"
// (toggle button). Icons come from the common-control standard bitmap.

int stock_icon_index(const std::string& icon) {
    static const std::map<std::string, int> stock = {
        {"CUT", STD_CUT}, {"COPY", STD_COPY}, {"PASTE", STD_PASTE},
        {"UNDO", STD_UNDO}, {"REDO", STD_REDOW}, {"DELETE", STD_DELETE},
        {"NEW", STD_FILENEW}, {"OPEN", STD_FILEOPEN}, {"SAVE", STD_FILESAVE},
        {"PRINTPRE", STD_PRINTPRE}, {"PROPERTIES", STD_PROPERTIES},
        {"HELP", STD_HELP}, {"FIND", STD_FIND}, {"REPLACE", STD_REPLACE},
        {"PRINT", STD_PRINT}
    };
    auto it = stock.find(upname(icon));
    return it == stock.end() ? -1 : it->second;
}

int do_create_toolbar(int frm, const std::string& name, const Value& spec,
                      const char* who) {
    FormsItem& f = form_of(frm, who);
    if (spec.type != ValueType::ARRAY)
        throw std::runtime_error(std::string(who) + ": the toolbar spec must be an array");
    if (toolbar_of(frm))
        throw std::runtime_error(std::string(who) + ": the form already has a toolbar");

    HWND tb = CreateWindowExW(0, TOOLBARCLASSNAMEW, nullptr,
                              WS_CHILD | WS_VISIBLE | TBSTYLE_FLAT | TBSTYLE_TOOLTIPS | CCS_TOP,
                              0, 0, 0, 0, f.hwnd, nullptr,
                              GetModuleHandleW(nullptr), nullptr);
    if (!tb) throw std::runtime_error(std::string(who) + ": toolbar creation failed");
    SendMessageW(tb, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    TBADDBITMAP ab = { HINST_COMMCTRL, IDB_STD_SMALL_COLOR };
    SendMessageW(tb, TB_ADDBITMAP, 0, (LPARAM)&ab);

    std::vector<TBBUTTON> btns;
    for (auto& entry : spec.as_array()->elements) {
        TBBUTTON b = {};
        if (entry.type == ValueType::STRING && entry.as_string()->data == "-") {
            b.fsStyle = BTNS_SEP;
            btns.push_back(b);
            continue;
        }
        if (entry.type != ValueType::OBJECT)
            throw std::runtime_error(std::string(who) + ": each toolbar entry must be a map or \"-\"");
        const Value* nv = jf_get(entry, "name");
        if (!nv || nv->type != ValueType::STRING)
            throw std::runtime_error(std::string(who) + ": a toolbar button needs a \"name\"");
        int id = store_item(nullptr, nv->as_string()->data, "TOOLBTN", frm);
        g_items[id].hwnd = tb;   // buttons act through their toolbar window

        const Value* tv = jf_get(entry, "text");
        if (tv && tv->type == ValueType::STRING)
            g_tooltips[id] = tv->as_string()->data;

        int icon = STD_PROPERTIES;
        const Value* iv = jf_get(entry, "icon");
        if (iv && iv->type == ValueType::STRING) {
            icon = stock_icon_index(iv->as_string()->data);
            if (icon < 0)
                throw std::runtime_error(std::string(who) + ": unknown icon \"" +
                                         iv->as_string()->data + "\"");
        }
        const Value* cv = jf_get(entry, "check");
        b.iBitmap = icon;
        b.idCommand = id;
        b.fsState = TBSTATE_ENABLED;
        b.fsStyle = (BYTE)(cv && cv->to_bool() ? BTNS_CHECK : BTNS_BUTTON);
        btns.push_back(b);
    }
    SendMessageW(tb, TB_ADDBUTTONS, btns.size(), (LPARAM)btns.data());
    int handle = store_item(tb, name, "TOOLBAR", frm);
    layout_form(frm);
    return handle;
}

// ── Status bar builder ──────────────────────────────────────────
// Parts: an array of widths in logical units (-1 = stretch to the right
// edge); anything else creates a single full-width part.

int do_create_statusbar(int frm, const std::string& name, const Value& parts,
                        const char* who) {
    FormsItem& f = form_of(frm, who);
    if (statusbar_of(frm))
        throw std::runtime_error(std::string(who) + ": the form already has a status bar");

    HWND sb = CreateWindowExW(0, STATUSCLASSNAMEW, nullptr,
                              WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP | CCS_BOTTOM,
                              0, 0, 0, 0, f.hwnd, nullptr,
                              GetModuleHandleW(nullptr), nullptr);
    if (!sb) throw std::runtime_error(std::string(who) + ": status bar creation failed");
    if (g_font) SendMessageW(sb, WM_SETFONT, (WPARAM)g_font, TRUE);

    std::vector<int> edges;
    if (parts.type == ValueType::ARRAY && !parts.as_array()->elements.empty()) {
        int x = 0;
        for (auto& el : parts.as_array()->elements) {
            int w = (int)el.to_int();
            if (w < 0) { edges.push_back(-1); break; }
            x += px(w);
            edges.push_back(x);
        }
    } else {
        edges.push_back(-1);
    }
    SendMessageW(sb, SB_SETPARTS, edges.size(), (LPARAM)edges.data());
    SetWindowSubclass(sb, statusbar_proc, 1, (DWORD_PTR)f.hwnd);

    int handle = store_item(sb, name, "STATUSBAR", frm);
    layout_form(frm);
    return handle;
}

// Event names a control kind can fire; used for automatic handler binding.
const std::vector<const char*>& events_of(const std::string& kind) {
    // Focus, keyboard and mouse ride on every control that can take input, so
    // a .jdform binds them without an ON the way the rest already works.
#define JDF_INPUT_EV "GOTFOCUS", "LOSTFOCUS", "KEYDOWN", "KEYUP", "KEYPRESS", \
                     "MOUSEDOWN", "MOUSEUP", "MOUSEMOVE", "DROPFILES"
    static const std::vector<const char*> form_ev  = { "LOAD", "UNLOAD", "RESIZE",
                                                       "ACTIVATE", "DEACTIVATE",
                                                       "MOUSEDOWN", "MOUSEUP", "MOUSEMOVE",
                                                       "DROPFILES" };
    static const std::vector<const char*> click_ev = { "CLICK", JDF_INPUT_EV };
    static const std::vector<const char*> text_ev  = { "CHANGE", JDF_INPUT_EV };
    static const std::vector<const char*> list_ev  = { "CLICK", "DBLCLICK", JDF_INPUT_EV };
    static const std::vector<const char*> tick_ev  = { "TICK" };
    static const std::vector<const char*> mouse_ev = { "MOUSEDOWN", "MOUSEUP", "MOUSEMOVE" };
    static const std::vector<const char*> pic_ev   = { "DBLCLICK", "MOUSEWHEEL", JDF_INPUT_EV };
    static const std::vector<const char*> none_ev  = {};
#undef JDF_INPUT_EV
    if (is_form_kind(kind)) return form_ev;
    if (kind == "BUTTON" || kind == "CHECKBOX" || kind == "RADIO" ||
        kind == "MENU" || kind == "TOOLBTN") return click_ev;
    if (kind == "TEXTBOX" || kind == "COMBO" || kind == "SLIDER" ||
        kind == "UPDOWN" || kind == "TABS" || kind == "DATETIME" ||
        kind == "RICHTEXT")  return text_ev;
    if (kind == "LISTBOX" || kind == "LISTVIEW" || kind == "TREEVIEW") return list_ev;
    if (kind == "TIMER")    return tick_ev;
    if (kind == "SHAPE")    return mouse_ev;
    if (kind == "PICTURE")  return pic_ev;
    return none_ev;
}

void bind_handlers(const std::string& ctl_name, const std::string& kind) {
    for (const char* ev : events_of(kind)) {
        std::string handler = ctl_name + "_" + ev;
        // Native mode (a user_event_dispatch is installed): the compiled
        // handler bodies are invisible to this bridge VM, so bind every
        // candidate - the exe-side trampoline drops events for which no
        // SUB was registered.
        if (g_vm->user_event_dispatch) {
            g_vm->event_on(handler, handler);
            continue;
        }
        if (!g_vm->is_native(handler) && g_vm->function_exists(handler))
            g_vm->event_on(handler, handler);
    }
}

void load_controls(int frm, const Value& doc, const std::string& path) {
    const Value* controls = jf_get(doc, "controls");
    if (controls && controls->type != ValueType::ARRAY)
        throw std::runtime_error("FORM.LOAD: " + path + ": \"controls\" must be an array");
    if (!controls) return;

    auto& elems = controls->as_array()->elements;
    for (size_t i = 0; i < elems.size(); i++) {
        std::string where = "controls[" + std::to_string(i) + "]";
        const Value& c = elems[i];
        if (c.type != ValueType::OBJECT)
            throw std::runtime_error("FORM.LOAD: " + where + ": must be an object");

        std::string type = upname(jf_str(c, "type", where));
        std::string name = jf_str(c, "name", where);
        where += " (" + name + ")";
        std::string text = jf_str(c, "text", where, "");
        int x = jf_int(c, "x", where, type != "TIMER");
        int y = jf_int(c, "y", where, type != "TIMER");
        int w = jf_int(c, "w", where, type != "TIMER");
        int h = jf_int(c, "h", where, type != "TIMER");

        int handle;
        if (type == "BUTTON") {
            handle = create_control(frm, name, L"BUTTON", text,
                                    BS_PUSHBUTTON | WS_TABSTOP, 0, x, y, w, h, "BUTTON");
        } else if (type == "LABEL") {
            handle = create_control(frm, name, L"STATIC", text, SS_LEFT, 0,
                                    x, y, w, h, "LABEL");
        } else if (type == "TEXTBOX") {
            bool multi = jf_int(c, "multiline", where, false) != 0;
            DWORD style = multi
                ? ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP
                : ES_AUTOHSCROLL | WS_TABSTOP;
            handle = create_control(frm, name, L"EDIT", text, style, WS_EX_CLIENTEDGE,
                                    x, y, w, h, "TEXTBOX");
        } else if (type == "CHECKBOX") {
            handle = create_control(frm, name, L"BUTTON", text,
                                    BS_AUTOCHECKBOX | WS_TABSTOP, 0, x, y, w, h, "CHECKBOX");
        } else if (type == "RADIO") {
            DWORD style = BS_AUTORADIOBUTTON | WS_TABSTOP;
            if (jf_int(c, "new_group", where, false) != 0) style |= WS_GROUP;
            handle = create_control(frm, name, L"BUTTON", text, style, 0,
                                    x, y, w, h, "RADIO");
        } else if (type == "FRAME") {
            handle = create_control(frm, name, L"BUTTON", text, BS_GROUPBOX, 0,
                                    x, y, w, h, "FRAME");
        } else if (type == "LISTBOX") {
            handle = create_control(frm, name, L"LISTBOX", "",
                                    LBS_NOTIFY | WS_VSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE,
                                    x, y, w, h, "LISTBOX");
        } else if (type == "COMBO") {
            handle = create_control(frm, name, L"COMBOBOX", "",
                                    CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0,
                                    x, y, w, h + 240, "COMBO");
        } else if (type == "TIMER") {
            FormsItem& f = form_of(frm, "FORM.LOAD");
            handle = store_item(nullptr, name, "TIMER", frm);
            int ms = jf_int(c, "interval", where, false);
            if (ms > 0) SetTimer(f.hwnd, handle, ms, nullptr);
        } else if (type == "LINE") {
            bool vert = jf_int(c, "vertical", where, false) != 0;
            handle = create_control(frm, name, L"STATIC", "",
                                    vert ? SS_ETCHEDVERT : SS_ETCHEDHORZ, 0,
                                    x, y, vert ? 2 : w, vert ? h : 2, "LINE");
        } else if (type == "SHAPE") {
            handle = create_control(frm, name, L"STATIC", "", SS_NOTIFY, 0,
                                    x, y, w, h, "SHAPE");
            int rgb = jf_int(c, "color", where, false, 0x808080);
            g_shape_colors[handle] = rgb;
            g_shape_brushes[handle] = CreateSolidBrush(rgb_to_colorref(rgb));
        } else if (type == "PICTURE") {
            handle = create_control(frm, name, L"STATIC", "",
                                    SS_BITMAP | SS_CENTERIMAGE | WS_CLIPSIBLINGS, 0, x, y, w, h, "PICTURE");
            std::string ppath = resolve_data_path(jf_str(c, "picture", where, ""));
            if (!ppath.empty() && !picture_load(handle, ppath))
                throw std::runtime_error("FORM.LOAD: " + where +
                                         ": cannot load image \"" + ppath + "\"");
        } else if (type == "PROGRESS") {
            handle = create_control(frm, name, PROGRESS_CLASSW, "", 0, 0,
                                    x, y, w, h, "PROGRESS");
            SendMessageW(g_items[handle].hwnd, PBM_SETRANGE32, 0,
                         jf_int(c, "max", where, false, 100));
        } else if (type == "SLIDER") {
            bool vert = jf_int(c, "vertical", where, false) != 0;
            handle = create_control(frm, name, TRACKBAR_CLASSW, "",
                                    TBS_AUTOTICKS | WS_TABSTOP | (vert ? TBS_VERT : TBS_HORZ),
                                    0, x, y, w, h, "SLIDER");
            SendMessageW(g_items[handle].hwnd, TBM_SETRANGEMAX, TRUE,
                         jf_int(c, "max", where, false, 100));
        } else if (type == "UPDOWN") {
            handle = (int)g_vm->call_function("FORM.UPDOWN", {
                Value::make_i64(frm), Value::make_string(name),
                Value::make_i64(x), Value::make_i64(y),
                Value::make_i64(w), Value::make_i64(h),
                Value::make_i64(jf_int(c, "min", where, false, 0)),
                Value::make_i64(jf_int(c, "max", where, false, 100)) }).to_int();
        } else if (type == "LISTVIEW") {
            handle = (int)g_vm->call_function("FORM.LISTVIEW", {
                Value::make_i64(frm), Value::make_string(name),
                Value::make_i64(x), Value::make_i64(y),
                Value::make_i64(w), Value::make_i64(h) }).to_int();
        } else if (type == "TREEVIEW") {
            handle = (int)g_vm->call_function("FORM.TREEVIEW", {
                Value::make_i64(frm), Value::make_string(name),
                Value::make_i64(x), Value::make_i64(y),
                Value::make_i64(w), Value::make_i64(h) }).to_int();
        } else if (type == "TABS") {
            const Value* titles = jf_get(c, "titles");
            handle = (int)g_vm->call_function("FORM.TABS", {
                Value::make_i64(frm), Value::make_string(name),
                Value::make_i64(x), Value::make_i64(y),
                Value::make_i64(w), Value::make_i64(h),
                titles ? *titles : Value::make_array() }).to_int();
        } else if (type == "DATETIME") {
            handle = (int)g_vm->call_function("FORM.DATETIME", {
                Value::make_i64(frm), Value::make_string(name),
                Value::make_i64(x), Value::make_i64(y),
                Value::make_i64(w), Value::make_i64(h) }).to_int();
        } else if (type == "RICHTEXT") {
            handle = (int)g_vm->call_function("FORM.RICHTEXT", {
                Value::make_i64(frm), Value::make_string(name),
                Value::make_i64(x), Value::make_i64(y),
                Value::make_i64(w), Value::make_i64(h) }).to_int();
            std::string text0 = jf_str(c, "text", where, "");
            if (!text0.empty())
                SetWindowTextW(g_items[handle].hwnd, widen(text0).c_str());
        } else {
            throw std::runtime_error("FORM.LOAD: " + where + ": unknown type \"" + type + "\"");
        }

        const Value* props = jf_get(c, "properties");
        if (props) {
            if (props->type != ValueType::OBJECT)
                throw std::runtime_error("FORM.LOAD: " + where + ": \"properties\" must be an object");
            for (auto& [pkey, pval] : props->as_object()->fields) {
                try {
                    set_prop(handle, g_items[handle], upname(pkey), pval, "FORM.LOAD");
                } catch (const std::exception& e) {
                    throw std::runtime_error("FORM.LOAD: " + where + ": property \"" +
                                             pkey + "\": " + e.what());
                }
            }
        }

        // "tab": "<tabs name>", "page": n puts the control on a tab page
        const Value* tabref = jf_get(c, "tab");
        if (tabref && tabref->type == ValueType::STRING) {
            std::string tname = upname(tabref->as_string()->data);
            int page = jf_int(c, "page", where, false, 0);
            int tabh = 0;
            for (auto& [h2, it2] : g_items)
                if (it2.kind == "TABS" && it2.form == frm && it2.name == tname) {
                    tabh = h2;
                    break;
                }
            if (!tabh)
                throw std::runtime_error("FORM.LOAD: " + where + ": unknown tab \"" +
                                         tabref->as_string()->data + "\"");
            g_tab_pages[tabh][page].push_back(handle);
            apply_tab_visibility(tabh);
        }

        bind_handlers(g_items[handle].name, g_items[handle].kind);
    }
}

int load_jdform(const std::string& path, int mdi_parent) {
    // Resolve like the graphics loaders: as given first, then against the
    // script's own directory.
    std::string resolved = path;
    DWORD attr = GetFileAttributesW(widen(resolved).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES && !g_base_dir.empty()) {
        std::string alt = g_base_dir + "/" + path;
        if (GetFileAttributesW(widen(alt).c_str()) != INVALID_FILE_ATTRIBUTES)
            resolved = alt;
    }

    Value text = g_vm->call_function("TXTREADER$", { Value::make_string(resolved) });
    Value doc  = g_vm->call_function("JSON.PARSE$", { text });
    if (doc.type != ValueType::OBJECT)
        throw std::runtime_error("FORM.LOAD: " + path + ": top level must be a JSON object");

    int version = jf_int(doc, "version", "top level");
    if (version != 1)
        throw std::runtime_error("FORM.LOAD: " + path + ": unsupported version " +
                                 std::to_string(version) + " (this runtime reads version 1)");

    const Value* fdef = jf_get(doc, "form");
    if (!fdef || fdef->type != ValueType::OBJECT)
        throw std::runtime_error("FORM.LOAD: " + path + ": missing \"form\" object");

    std::string fname = upname(jf_str(*fdef, "name", "form"));
    const Value* mv = jf_get(*fdef, "mdi");
    int frm;
    if (mdi_parent != 0) {
        frm = do_create_child(mdi_parent, jf_str(*fdef, "title", "form", ""),
                              jf_int(*fdef, "width", "form"),
                              jf_int(*fdef, "height", "form"), fname);
    } else {
        frm = do_create_form(jf_str(*fdef, "title", "form", ""),
                             jf_int(*fdef, "width", "form"),
                             jf_int(*fdef, "height", "form"), fname,
                             mv && mv->to_bool());
    }
    // Optional fixed position for a top-level form; centered otherwise.
    if (mdi_parent == 0 && (jf_get(*fdef, "x") || jf_get(*fdef, "y"))) {
        SetWindowPos(g_items[frm].hwnd, nullptr,
                     px(jf_int(*fdef, "x", "form", false, 0)),
                     px(jf_int(*fdef, "y", "form", false, 0)),
                     0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    // A bad control entry must not leave the half-built (still invisible)
    // form behind - it would count as open forever.
    try {
        bind_handlers(fname, g_items[frm].kind);
        // The form takes the same "properties" object its controls do, so a
        // background colour or a cursor is written where everything else is.
        const Value* fprops = jf_get(*fdef, "properties");
        if (fprops) {
            if (fprops->type != ValueType::OBJECT)
                throw std::runtime_error("FORM.LOAD: form: \"properties\" must be an object");
            for (auto& [pkey, pval] : fprops->as_object()->fields) {
                try {
                    set_prop(frm, g_items[frm], upname(pkey), pval, "FORM.LOAD");
                } catch (const std::exception& e) {
                    throw std::runtime_error(std::string("FORM.LOAD: form: property \"") +
                                             pkey + "\": " + e.what());
                }
            }
        }
        const Value* menu = jf_get(*fdef, "menu");
        if (menu) {
            set_form_menu(frm, *menu, "FORM.LOAD");
            for (auto& [h, it] : g_items)
                if (it.kind == "MENU" && it.form == frm)
                    bind_handlers(it.name, "MENU");
        }
        const Value* toolbar = jf_get(*fdef, "toolbar");
        if (toolbar) {
            do_create_toolbar(frm, fname + "_TB", *toolbar, "FORM.LOAD");
            for (auto& [h, it] : g_items)
                if (it.kind == "TOOLBTN" && it.form == frm)
                    bind_handlers(it.name, "TOOLBTN");
        }
        const Value* statusbar = jf_get(*fdef, "statusbar");
        if (statusbar && statusbar->to_bool())
            do_create_statusbar(frm, fname + "_SB", *statusbar, "FORM.LOAD");
        load_controls(frm, doc, path);
    } catch (...) {
        DestroyWindow(g_items[frm].hwnd);
        throw;
    }
    return frm;
}

} // namespace

// ── Registration ────────────────────────────────────────────────

void register_forms_builtins(VM& vm) {
    if (!vm.runs_task) g_vm = &vm;

    // FORM.CREATE(title$, width, height, [name$]) -> handle
    vm.register_native("FORM.CREATE", 3, 4, [](const std::vector<Value>& args) -> Value {
        std::string name = args.size() > 3 ? arg_str(args, 3, "FORM.CREATE")
                                           : "FORM" + std::to_string(g_next_handle);
        return Value::make_i64(do_create_form(arg_str(args, 0, "FORM.CREATE"),
                                              arg_int(args, 1), arg_int(args, 2), name));
    });

    // FORM.BUTTON(frm, name$, caption$, x, y, w, h) -> handle
    vm.register_native("FORM.BUTTON", 7, 7, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.BUTTON"), L"BUTTON",
            arg_str(args, 2, "FORM.BUTTON"), BS_PUSHBUTTON | WS_TABSTOP, 0,
            arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), arg_int(args, 6), "BUTTON"));
    });

    // FORM.LABEL(frm, name$, caption$, x, y, w, h) -> handle
    vm.register_native("FORM.LABEL", 7, 7, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.LABEL"), L"STATIC",
            arg_str(args, 2, "FORM.LABEL"), SS_LEFT, 0,
            arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), arg_int(args, 6), "LABEL"));
    });

    // FORM.TEXTBOX(frm, name$, text$, x, y, w, h, [multiline]) -> handle
    vm.register_native("FORM.TEXTBOX", 7, 8, [](const std::vector<Value>& args) -> Value {
        DWORD style = ES_AUTOHSCROLL | WS_TABSTOP;
        if (args.size() > 7 && args[7].to_bool())
            style = ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP;
        return Value::make_i64(create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.TEXTBOX"), L"EDIT",
            arg_str(args, 2, "FORM.TEXTBOX"), style, WS_EX_CLIENTEDGE,
            arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), arg_int(args, 6), "TEXTBOX"));
    });

    // FORM.CHECKBOX(frm, name$, caption$, x, y, w, h) -> handle
    vm.register_native("FORM.CHECKBOX", 7, 7, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.CHECKBOX"), L"BUTTON",
            arg_str(args, 2, "FORM.CHECKBOX"), BS_AUTOCHECKBOX | WS_TABSTOP, 0,
            arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), arg_int(args, 6), "CHECKBOX"));
    });

    // FORM.RADIO(frm, name$, caption$, x, y, w, h, [new_group]) -> handle
    vm.register_native("FORM.RADIO", 7, 8, [](const std::vector<Value>& args) -> Value {
        DWORD style = BS_AUTORADIOBUTTON | WS_TABSTOP;
        if (args.size() > 7 && args[7].to_bool()) style |= WS_GROUP;
        return Value::make_i64(create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.RADIO"), L"BUTTON",
            arg_str(args, 2, "FORM.RADIO"), style, 0,
            arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), arg_int(args, 6), "RADIO"));
    });

    // FORM.FRAME(frm, name$, caption$, x, y, w, h) -> handle
    vm.register_native("FORM.FRAME", 7, 7, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.FRAME"), L"BUTTON",
            arg_str(args, 2, "FORM.FRAME"), BS_GROUPBOX, 0,
            arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), arg_int(args, 6), "FRAME"));
    });

    // FORM.LISTBOX(frm, name$, x, y, w, h) -> handle
    vm.register_native("FORM.LISTBOX", 6, 6, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.LISTBOX"), L"LISTBOX", "",
            LBS_NOTIFY | WS_VSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE,
            arg_int(args, 2), arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), "LISTBOX"));
    });

    // FORM.COMBO(frm, name$, x, y, w, h) -> handle
    vm.register_native("FORM.COMBO", 6, 6, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.COMBO"), L"COMBOBOX", "",
            CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0,
            // the Win32 combo height covers the closed box plus the open
            // drop-down list, so give the list room below the visible part
            arg_int(args, 2), arg_int(args, 3), arg_int(args, 4), arg_int(args, 5) + 240, "COMBO"));
    });

    // FORM.TIMER(frm, name$, interval_ms) -> handle  (0 = created disabled)
    vm.register_native("FORM.TIMER", 3, 3, [](const std::vector<Value>& args) -> Value {
        FormsItem& f = form_of(arg_int(args, 0), "FORM.TIMER");
        std::string name = arg_str(args, 1, "FORM.TIMER");
        int ms = arg_int(args, 2);
        int handle = store_item(nullptr, name, "TIMER", arg_int(args, 0));
        bind_handlers(g_items[handle].name, "TIMER");
        if (ms > 0) SetTimer(f.hwnd, handle, ms, nullptr);
        return Value::make_i64(handle);
    });

    // FORM.MDI(title$, width, height, [name$]) -> handle  MDI frame window
    vm.register_native("FORM.MDI", 3, 4, [](const std::vector<Value>& args) -> Value {
        std::string name = args.size() > 3 ? arg_str(args, 3, "FORM.MDI")
                                           : "MDI" + std::to_string(g_next_handle);
        return Value::make_i64(do_create_form(arg_str(args, 0, "FORM.MDI"),
                                              arg_int(args, 1), arg_int(args, 2),
                                              name, true));
    });

    // FORM.CHILD(frame, title$, width, height, [name$]) -> handle
    vm.register_native("FORM.CHILD", 4, 5, [](const std::vector<Value>& args) -> Value {
        std::string name = args.size() > 4 ? arg_str(args, 4, "FORM.CHILD")
                                           : "CHILD" + std::to_string(g_next_handle);
        return Value::make_i64(do_create_child(arg_int(args, 0),
                                               arg_str(args, 1, "FORM.CHILD"),
                                               arg_int(args, 2), arg_int(args, 3), name));
    });

    // FORM.MENU(frm, spec)  build/replace the form's menu bar; every item
    // with a name dispatches NAME_CLICK, handlers are bound automatically
    vm.register_native("FORM.MENU", 2, 2, [](const std::vector<Value>& args) -> Value {
        int frm = arg_int(args, 0);
        set_form_menu(frm, args[1], "FORM.MENU");
        for (auto& [h, it] : g_items)
            if (it.kind == "MENU" && it.form == frm)
                bind_handlers(it.name, "MENU");
        return Value::make_none();
    });

    // FORM.POPUP(frm, spec, [x], [y])  context menu; without coordinates it
    // opens where the mouse is, which is what a right-click handler wants
    vm.register_native("FORM.POPUP", 2, 4, [](const std::vector<Value>& args) -> Value {
        int frm = arg_int(args, 0);
        bool at_point = args.size() >= 4;
        int x = at_point ? arg_int(args, 2) : 0;
        int y = at_point ? arg_int(args, 3) : 0;
        show_popup_menu(frm, args[1], at_point, x, y, "FORM.POPUP");
        return Value::make_none();
    });

    // FORM.TOOLBAR(frm, name$, spec) -> handle  flat icon toolbar along the
    // top; buttons dispatch NAME_CLICK, handlers are bound automatically
    vm.register_native("FORM.TOOLBAR", 3, 3, [](const std::vector<Value>& args) -> Value {
        int frm = arg_int(args, 0);
        int handle = do_create_toolbar(frm, arg_str(args, 1, "FORM.TOOLBAR"),
                                       args[2], "FORM.TOOLBAR");
        for (auto& [h, it] : g_items)
            if (it.kind == "TOOLBTN" && it.form == frm)
                bind_handlers(it.name, "TOOLBTN");
        return Value::make_i64(handle);
    });

    // FORM.STATUSBAR(frm, name$, [part_widths]) -> handle  status bar along
    // the bottom; TEXT takes a string (part 0) or an array (all parts)
    vm.register_native("FORM.STATUSBAR", 2, 3, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(do_create_statusbar(
            arg_int(args, 0), arg_str(args, 1, "FORM.STATUSBAR"),
            args.size() > 2 ? args[2] : Value::make_none(), "FORM.STATUSBAR"));
    });

    // FORM.LOAD(path$, [mdi_frame]) -> handle  instantiate a .jdform file
    // (as an MDI child of mdi_frame if given) and bind every
    // <NAME>_<EVENT> handler that exists in the program
    vm.register_native("FORM.LOAD", 1, 2, [](const std::vector<Value>& args) -> Value {
        int parent = args.size() > 1 ? arg_int(args, 1) : 0;
        return Value::make_i64(load_jdform(arg_str(args, 0, "FORM.LOAD"), parent));
    });

    // FORM.FIND(frm, name$) -> handle  look up a control by name (0 if absent)
    vm.register_native("FORM.FIND", 2, 2, [](const std::vector<Value>& args) -> Value {
        int frm = arg_int(args, 0);
        form_of(frm, "FORM.FIND");
        std::string name = upname(arg_str(args, 1, "FORM.FIND"));
        for (auto& [h, it] : g_items)
            if (it.form == frm && it.name == name) return Value::make_i64(h);
        return Value::make_i64(0);
    });

    // FORM.LINE(frm, name$, x, y, length, [vertical]) -> handle
    // The classic etched divider.
    vm.register_native("FORM.LINE", 5, 6, [](const std::vector<Value>& args) -> Value {
        bool vert = args.size() > 5 && args[5].to_bool();
        int len = arg_int(args, 4);
        return Value::make_i64(create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.LINE"), L"STATIC", "",
            vert ? SS_ETCHEDVERT : SS_ETCHEDHORZ, 0,
            arg_int(args, 2), arg_int(args, 3),
            vert ? 2 : len, vert ? len : 2, "LINE"));
    });

    // FORM.SHAPE(frm, name$, x, y, w, h, [rgb]) -> handle  filled rectangle
    vm.register_native("FORM.SHAPE", 6, 7, [](const std::vector<Value>& args) -> Value {
        int handle = create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.SHAPE"), L"STATIC", "",
            SS_NOTIFY, 0,
            arg_int(args, 2), arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), "SHAPE");
        int rgb = args.size() > 6 ? (int)args[6].to_int() : 0x808080;
        g_shape_colors[handle] = rgb;
        g_shape_brushes[handle] = CreateSolidBrush(rgb_to_colorref(rgb));
        InvalidateRect(g_items[handle].hwnd, nullptr, TRUE);
        return Value::make_i64(handle);
    });

    // FORM.PICTURE(frm, name$, path$, x, y, w, h) -> handle
    // PNG/JPG/BMP via WIC, scaled to the control size.
    vm.register_native("FORM.PICTURE", 7, 7, [](const std::vector<Value>& args) -> Value {
        int handle = create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.PICTURE"), L"STATIC", "",
            SS_BITMAP | SS_CENTERIMAGE | WS_CLIPSIBLINGS, 0,
            arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), arg_int(args, 6), "PICTURE");
        std::string path = resolve_data_path(arg_str(args, 2, "FORM.PICTURE"));
        if (!picture_load(handle, path))
            throw std::runtime_error("FORM.PICTURE: cannot load image '" + path + "'");
        return Value::make_i64(handle);
    });

    // FORM.NEWIMAGE(pic, w, h, [rgb=$FFFFFF]): an empty picture.
    vm.register_native("FORM.NEWIMAGE", 3, 4, [](const std::vector<Value>& args) -> Value {
        int handle = arg_int(args, 0);
        FormsItem& it = item_of(handle, "FORM.NEWIMAGE");
        if (it.kind != "PICTURE")
            throw std::runtime_error("FORM.NEWIMAGE: handle " + std::to_string(handle) + " is not a PICTURE");
        int64_t w = args[1].to_int(), h = args[2].to_int();
        if (w < 1 || h < 1 || (double)w * (double)h > kPicMaxPixels)
            throw std::runtime_error("FORM.NEWIMAGE: the size is at least 1 x 1 and at most 100 million pixels");
        uint32_t rgb = args.size() > 3 ? (uint32_t)args[3].to_int() & 0xFFFFFF : 0xFFFFFF;
        uint32_t* bits = nullptr;
        HBITMAP full = new_dib((int)w, (int)h, &bits);
        if (!full) throw std::runtime_error("FORM.NEWIMAGE: not enough memory for the picture");
        std::fill(bits, bits + (size_t)w * h, 0xFF000000u | rgb);
        PicView& v = g_picviews[handle];
        picview_adopt(v, full, bits, (int)w, (int)h);
        picture_changed(handle, v);
        return Value::make_none();
    });

    // FORM.DRAW(pic, shape$, points, [style]): draws into the picture.
    vm.register_native("FORM.DRAW", 3, 4, [](const std::vector<Value>& args) -> Value {
        int handle = arg_int(args, 0);
        PicView& v = drawable_picture(handle, "FORM.DRAW");
        std::string shape;
        std::vector<double> pts;
        DrawStyle st;
        draw_args(args, "FORM.DRAW", shape, pts, st);
        if (shape.empty()) throw std::runtime_error("FORM.DRAW: the shape is \"line\", \"arrow\", \"rect\", \"ellipse\" or \"text\"");
        gdiplus_ready();
        {
            Gdiplus::Bitmap target(v.w, v.h, v.w * 4, PixelFormat32bppPARGB, (BYTE*)v.bits);
            Gdiplus::Graphics g(&target);
            draw_shape(g, shape, pts, st);
            g.Flush(Gdiplus::FlushIntentionSync);
        }
        picture_changed(handle, v);
        return Value::make_none();
    });

    // FORM.PREVIEW(pic, shape$, points, [style]): a shape over the picture.
    vm.register_native("FORM.PREVIEW", 3, 4, [](const std::vector<Value>& args) -> Value {
        int handle = arg_int(args, 0);
        FormsItem& it = item_of(handle, "FORM.PREVIEW");
        if (it.kind != "PICTURE")
            throw std::runtime_error("FORM.PREVIEW: handle " + std::to_string(handle) + " is not a PICTURE");
        std::string shape;
        std::vector<double> pts;
        DrawStyle st;
        draw_args(args, "FORM.PREVIEW", shape, pts, st);
        PicView& v = g_picviews[handle];
        if (!shape.empty() && !v.full)
            throw std::runtime_error("FORM.PREVIEW: the PICTURE holds no picture");
        v.pre_shape = shape;
        v.pre_points = std::move(pts);
        v.pre_style = st;
        InvalidateRect(it.hwnd, nullptr, FALSE);
        return Value::make_none();
    });

    // FORM.PIXELS(pic, x, y, w, h) -> rows of $RRGGBB
    vm.register_native("FORM.PIXELS", 5, 5, [](const std::vector<Value>& args) -> Value {
        PicView& v = drawable_picture(arg_int(args, 0), "FORM.PIXELS");
        int64_t x0 = std::llround(args[1].to_double()), y0 = std::llround(args[2].to_double());
        int64_t x1 = x0 + std::llround(args[3].to_double()), y1 = y0 + std::llround(args[4].to_double());
        x0 = std::max<int64_t>(0, x0);
        y0 = std::max<int64_t>(0, y0);
        x1 = std::min<int64_t>(v.w, x1);
        y1 = std::min<int64_t>(v.h, y1);
        Value rows = Value::make_array();
        if (x1 <= x0 || y1 <= y0) return rows;
        auto& out = rows.as_array()->elements;
        out.reserve((size_t)(y1 - y0));
        for (int64_t y = y0; y < y1; y++) {
            Value row = Value::make_array();
            auto& cells = row.as_array()->elements;
            cells.reserve((size_t)(x1 - x0));
            const uint32_t* line = v.bits + (size_t)y * v.w;
            for (int64_t x = x0; x < x1; x++) {
                uint32_t p = line[x];
                uint32_t a = p >> 24, r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
                if (a == 0) {
                    r = g = b = 0;
                } else if (a < 255) {
                    r = std::min(255u, (r * 255 + a / 2) / a);
                    g = std::min(255u, (g * 255 + a / 2) / a);
                    b = std::min(255u, (b * 255 + a / 2) / a);
                }
                cells.push_back(Value::make_f64((double)((r << 16) | (g << 8) | b)));
            }
            out.push_back(std::move(row));
        }
        return rows;
    });

    // FORM.SETPIXELS(pic, x, y, pixels): rows of $RRGGBB, opaque.
    vm.register_native("FORM.SETPIXELS", 4, 4, [](const std::vector<Value>& args) -> Value {
        int handle = arg_int(args, 0);
        PicView& v = drawable_picture(handle, "FORM.SETPIXELS");
        int64_t x0 = std::llround(args[1].to_double()), y0 = std::llround(args[2].to_double());
        const Value& px = args[3];
        auto put_row = [&](int64_t y, const std::vector<double>& row) {
            if (y < 0 || y >= v.h) return;
            uint32_t* line = v.bits + (size_t)y * v.w;
            for (size_t i = 0; i < row.size(); i++) {
                int64_t x = x0 + (int64_t)i;
                if (x < 0 || x >= v.w) continue;
                line[x] = 0xFF000000u | ((uint32_t)(int64_t)row[i] & 0xFFFFFF);
            }
        };
        if (px.type == ValueType::TENSOR && px.as_tensor()->shape.size() == 2) {
            auto* t = px.as_tensor();
            size_t rh = t->shape[0], rw = t->shape[1];
            std::vector<double> row(rw);
            for (size_t r = 0; r < rh; r++) {
                std::copy(t->data.begin() + r * rw, t->data.begin() + (r + 1) * rw, row.begin());
                put_row(y0 + (int64_t)r, row);
            }
        } else if (px.type == ValueType::ARRAY) {
            auto& rows = px.as_array()->elements;
            for (size_t r = 0; r < rows.size(); r++) {
                if (rows[r].type != ValueType::ARRAY && rows[r].type != ValueType::TENSOR)
                    throw std::runtime_error("FORM.SETPIXELS: pixels is a matrix of $RRGGBB values");
                std::vector<double> row;
                value_numbers(rows[r], row);
                put_row(y0 + (int64_t)r, row);
            }
        } else {
            throw std::runtime_error("FORM.SETPIXELS: pixels is a matrix of $RRGGBB values");
        }
        picture_changed(handle, v);
        return Value::make_none();
    });

    // FORM.HISTORY(pic, action$) -> boolean: undo and redo of the picture.
    vm.register_native("FORM.HISTORY", 2, 2, [](const std::vector<Value>& args) -> Value {
        int handle = arg_int(args, 0);
        FormsItem& it = item_of(handle, "FORM.HISTORY");
        if (it.kind != "PICTURE")
            throw std::runtime_error("FORM.HISTORY: handle " + std::to_string(handle) + " is not a PICTURE");
        std::string action = value_text(args[1]);
        for (auto& c : action) c = (char)tolower((unsigned char)c);
        if (action == "checkpoint") {
            PicView& v = drawable_picture(handle, "FORM.HISTORY");
            PicHistory& hs = g_pichistory[handle];
            PicSnap s;
            if (!picview_snap(v, s))
                throw std::runtime_error("FORM.HISTORY: not enough memory for the step");
            hs.bytes += s.px.size() * 4;
            hs.undo.push_back(std::move(s));
            for (auto& r : hs.redo) hs.bytes -= r.px.size() * 4;
            hs.redo.clear();
            history_trim(hs);
            return Value::make_bool(true);
        }
        if (action == "undo" || action == "redo") {
            auto hs = g_pichistory.find(handle);
            if (hs == g_pichistory.end()) return Value::make_bool(false);
            return Value::make_bool(history_step(handle, hs->second, action == "undo"));
        }
        if (action == "canundo" || action == "canredo") {
            auto hs = g_pichistory.find(handle);
            if (hs == g_pichistory.end()) return Value::make_bool(false);
            return Value::make_bool(action == "canundo" ? !hs->second.undo.empty() : !hs->second.redo.empty());
        }
        if (action == "clear") {
            history_clear(handle);
            return Value::make_bool(true);
        }
        throw std::runtime_error("FORM.HISTORY: the action is \"checkpoint\", \"undo\", \"redo\", \"canundo\", \"canredo\" or \"clear\"");
    });

    // FORM.SAVEIMAGE(pic, path$) -> boolean: PNG, JPEG or BMP, no metadata.
    vm.register_native("FORM.SAVEIMAGE", 2, 2, [](const std::vector<Value>& args) -> Value {
        PicView& v = drawable_picture(arg_int(args, 0), "FORM.SAVEIMAGE");
        return Value::make_bool(picview_save(v, arg_str(args, 1, "FORM.SAVEIMAGE")));
    });

    // FORM.PROGRESS(frm, name$, x, y, w, h) -> handle  (range 0..100)
    vm.register_native("FORM.PROGRESS", 6, 6, [](const std::vector<Value>& args) -> Value {
        int handle = create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.PROGRESS"), PROGRESS_CLASSW, "",
            0, 0,
            arg_int(args, 2), arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), "PROGRESS");
        SendMessageW(g_items[handle].hwnd, PBM_SETRANGE32, 0, 100);
        return Value::make_i64(handle);
    });

    // FORM.SLIDER(frm, name$, x, y, w, h, [max=100], [vertical]) -> handle
    vm.register_native("FORM.SLIDER", 6, 8, [](const std::vector<Value>& args) -> Value {
        bool vert = args.size() > 7 && args[7].to_bool();
        int handle = create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.SLIDER"), TRACKBAR_CLASSW, "",
            TBS_AUTOTICKS | WS_TABSTOP | (vert ? TBS_VERT : TBS_HORZ), 0,
            arg_int(args, 2), arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), "SLIDER");
        int maxv = args.size() > 6 ? (int)args[6].to_int() : 100;
        SendMessageW(g_items[handle].hwnd, TBM_SETRANGEMAX, TRUE, maxv);
        return Value::make_i64(handle);
    });

    // FORM.UPDOWN(frm, name$, x, y, w, h, [min=0], [max=100]) -> handle
    // A numeric edit with spin arrows.
    vm.register_native("FORM.UPDOWN", 6, 8, [](const std::vector<Value>& args) -> Value {
        int frm = arg_int(args, 0);
        FormsItem& f = form_of(frm, "FORM.UPDOWN");
        std::string name = arg_str(args, 1, "FORM.UPDOWN");
        HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"0",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
                                    px(arg_int(args, 2)), px(arg_int(args, 3)),
                                    px(arg_int(args, 4)), px(arg_int(args, 5)),
                                    f.hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!edit) throw std::runtime_error("FORM.UPDOWN: edit creation failed");
        if (g_font) SendMessageW(edit, WM_SETFONT, (WPARAM)g_font, TRUE);
        HWND ud = CreateWindowExW(0, UPDOWN_CLASSW, nullptr,
                                  WS_CHILD | WS_VISIBLE | UDS_SETBUDDYINT |
                                  UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_NOTHOUSANDS,
                                  0, 0, 0, 0, f.hwnd, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
        if (!ud) { DestroyWindow(edit); throw std::runtime_error("FORM.UPDOWN: creation failed"); }
        SendMessageW(ud, UDM_SETBUDDY, (WPARAM)edit, 0);
        int lo = args.size() > 6 ? (int)args[6].to_int() : 0;
        int hi = args.size() > 7 ? (int)args[7].to_int() : 100;
        SendMessageW(ud, UDM_SETRANGE32, lo, hi);
        SendMessageW(ud, UDM_SETPOS32, 0, lo);
        int handle = store_item(ud, name, "UPDOWN", frm);
        g_items[handle].buddy = edit;
        g_byhwnd[edit] = handle;   // EN_CHANGE arrives with the buddy hwnd
        bind_handlers(g_items[handle].name, "UPDOWN");
        return Value::make_i64(handle);
    });

    // FORM.LISTVIEW(frm, name$, x, y, w, h) -> handle  report-mode list
    // with full-row select and grid lines; fill via COLUMNS + ITEMS.
    vm.register_native("FORM.LISTVIEW", 6, 6, [](const std::vector<Value>& args) -> Value {
        int handle = create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.LISTVIEW"), WC_LISTVIEWW, "",
            LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP, WS_EX_CLIENTEDGE,
            arg_int(args, 2), arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), "LISTVIEW");
        SendMessageW(g_items[handle].hwnd, LVM_SETEXTENDEDLISTVIEWSTYLE,
                     LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES,
                     LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
        return Value::make_i64(handle);
    });

    // FORM.TREEVIEW(frm, name$, x, y, w, h) -> handle
    vm.register_native("FORM.TREEVIEW", 6, 6, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.TREEVIEW"), WC_TREEVIEWW, "",
            TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS | WS_TABSTOP,
            WS_EX_CLIENTEDGE,
            arg_int(args, 2), arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), "TREEVIEW"));
    });

    // FORM.NODE(tree, parent_node, text$) -> node id  (parent 0 = root)
    vm.register_native("FORM.NODE", 3, 3, [](const std::vector<Value>& args) -> Value {
        FormsItem& it = item_of(arg_int(args, 0), "FORM.NODE");
        if (it.kind != "TREEVIEW")
            throw std::runtime_error("FORM.NODE: handle is not a treeview");
        HTREEITEM parent = TVI_ROOT;
        int pid = arg_int(args, 1);
        if (pid != 0) {
            auto pit = g_tree_nodes.find(pid);
            if (pit == g_tree_nodes.end())
                throw std::runtime_error("FORM.NODE: unknown parent node " + std::to_string(pid));
            parent = pit->second.hitem;
        }
        std::wstring text = widen(arg_str(args, 2, "FORM.NODE"));
        TVINSERTSTRUCTW ins = {};
        ins.hParent = parent;
        ins.hInsertAfter = TVI_LAST;
        ins.item.mask = TVIF_TEXT;
        ins.item.pszText = (LPWSTR)text.c_str();
        HTREEITEM hitem = (HTREEITEM)SendMessageW(it.hwnd, TVM_INSERTITEMW, 0, (LPARAM)&ins);
        if (!hitem) throw std::runtime_error("FORM.NODE: insert failed");
        int id = g_next_handle++;
        g_tree_nodes[id] = { hitem, arg_int(args, 0) };
        g_nodes_by_item[hitem] = id;
        return Value::make_i64(id);
    });

    // FORM.TABS(frm, name$, x, y, w, h, titles) -> handle
    vm.register_native("FORM.TABS", 7, 7, [](const std::vector<Value>& args) -> Value {
        int handle = create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.TABS"), WC_TABCONTROLW, "",
            WS_TABSTOP | WS_CLIPSIBLINGS, 0,
            arg_int(args, 2), arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), "TABS");
        if (args[6].type == ValueType::ARRAY) {
            auto& els = args[6].as_array()->elements;
            for (size_t i = 0; i < els.size(); i++) {
                std::wstring t = widen(value_text(els[i]));
                TCITEMW item = {};
                item.mask = TCIF_TEXT;
                item.pszText = (LPWSTR)t.c_str();
                SendMessageW(g_items[handle].hwnd, TCM_INSERTITEMW, i, (LPARAM)&item);
            }
        }
        return Value::make_i64(handle);
    });

    // FORM.TABPAGE(tab, page, ctl)  assign a control to a tab page;
    // visibility follows the selected tab from then on
    vm.register_native("FORM.TABPAGE", 3, 3, [](const std::vector<Value>& args) -> Value {
        int tab = arg_int(args, 0);
        FormsItem& it = item_of(tab, "FORM.TABPAGE");
        if (it.kind != "TABS")
            throw std::runtime_error("FORM.TABPAGE: handle is not a tab control");
        item_of(arg_int(args, 2), "FORM.TABPAGE");
        g_tab_pages[tab][arg_int(args, 1)].push_back(arg_int(args, 2));
        apply_tab_visibility(tab);
        return Value::make_none();
    });

    // FORM.DATETIME(frm, name$, x, y, w, h) -> handle  date picker
    vm.register_native("FORM.DATETIME", 6, 6, [](const std::vector<Value>& args) -> Value {
        return Value::make_i64(create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.DATETIME"), DATETIMEPICK_CLASSW, "",
            DTS_SHORTDATEFORMAT | WS_TABSTOP, 0,
            arg_int(args, 2), arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), "DATETIME"));
    });

    // FORM.RICHTEXT(frm, name$, x, y, w, h) -> handle  rich edit
    vm.register_native("FORM.RICHTEXT", 6, 6, [](const std::vector<Value>& args) -> Value {
        static bool loaded = false;
        if (!loaded) {
            LoadLibraryW(L"Msftedit.dll");
            loaded = true;
        }
        int handle = create_control(
            arg_int(args, 0), arg_str(args, 1, "FORM.RICHTEXT"), L"RICHEDIT50W", "",
            ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP,
            WS_EX_CLIENTEDGE,
            arg_int(args, 2), arg_int(args, 3), arg_int(args, 4), arg_int(args, 5), "RICHTEXT");
        SendMessageW(g_items[handle].hwnd, EM_SETEVENTMASK, 0, ENM_CHANGE);
        return Value::make_i64(handle);
    });

    // FILEOPEN$([filter$], [title$], [initial_dir$]) -> path ("" = cancel)
    // Filter format: "Text files|*.txt|All files|*.*"
    vm.register_native("FILEOPEN$", 0, 3, [](const std::vector<Value>& args) -> Value {
        std::wstring filter = widen(args.size() > 0 && args[0].type == ValueType::STRING &&
                                    !args[0].as_string()->data.empty()
                                    ? args[0].as_string()->data : "All files|*.*");
        for (auto& c : filter) if (c == L'|') c = L'\0';
        filter.push_back(L'\0');
        std::wstring title = args.size() > 1 ? widen(value_text(args[1])) : L"";
        std::wstring dir   = args.size() > 2 ? widen(value_text(args[2])) : L"";
        wchar_t buf[4096] = L"";
        OPENFILENAMEW ofn = { sizeof(ofn) };
        ofn.hwndOwner = g_last_form && IsWindow(g_last_form) ? g_last_form : nullptr;
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = buf;
        ofn.nMaxFile = 4096;
        if (!title.empty()) ofn.lpstrTitle = title.c_str();
        if (!dir.empty())   ofn.lpstrInitialDir = dir.c_str();
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&ofn)) return Value::make_string("");
        return Value::make_string(narrow(buf));
    });

    // FILESAVE$([filter$], [title$], [default_name$]) -> path ("" = cancel)
    vm.register_native("FILESAVE$", 0, 3, [](const std::vector<Value>& args) -> Value {
        std::wstring filter = widen(args.size() > 0 && args[0].type == ValueType::STRING &&
                                    !args[0].as_string()->data.empty()
                                    ? args[0].as_string()->data : "All files|*.*");
        for (auto& c : filter) if (c == L'|') c = L'\0';
        filter.push_back(L'\0');
        std::wstring title = args.size() > 1 ? widen(value_text(args[1])) : L"";
        wchar_t buf[4096] = L"";
        if (args.size() > 2) {
            std::wstring def = widen(value_text(args[2]));
            wcsncpy(buf, def.c_str(), 4095);
        }
        OPENFILENAMEW ofn = { sizeof(ofn) };
        ofn.hwndOwner = g_last_form && IsWindow(g_last_form) ? g_last_form : nullptr;
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = buf;
        ofn.nMaxFile = 4096;
        if (!title.empty()) ofn.lpstrTitle = title.c_str();
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetSaveFileNameW(&ofn)) return Value::make_string("");
        return Value::make_string(narrow(buf));
    });

    // COLORDIALOG([initial_rgb]) -> 0xRRGGBB, or -1 on cancel
    vm.register_native("COLORDIALOG", 0, 1, [](const std::vector<Value>& args) -> Value {
        static COLORREF custom[16] = {};
        CHOOSECOLORW cc = { sizeof(cc) };
        cc.hwndOwner = g_last_form && IsWindow(g_last_form) ? g_last_form : nullptr;
        cc.lpCustColors = custom;
        cc.Flags = CC_FULLOPEN | CC_ANYCOLOR;
        if (!args.empty()) {
            cc.rgbResult = rgb_to_colorref((int)args[0].to_int());
            cc.Flags |= CC_RGBINIT;
        }
        if (!ChooseColorW(&cc)) return Value::make_i64(-1);
        int rgb = (GetRValue(cc.rgbResult) << 16) |
                  (GetGValue(cc.rgbResult) << 8) | GetBValue(cc.rgbResult);
        return Value::make_i64(rgb);
    });

    // FONTDIALOG$([face$], [size]) -> "face,size,bold,italic" ("" = cancel)
    vm.register_native("FONTDIALOG$", 0, 2, [](const std::vector<Value>& args) -> Value {
        LOGFONTW lf = {};
        HDC dc = GetDC(nullptr);
        int logy = dc ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
        if (dc) ReleaseDC(nullptr, dc);
        std::wstring face = args.size() > 0 ? widen(value_text(args[0])) : L"Segoe UI";
        int size = args.size() > 1 ? (int)args[1].to_int() : 9;
        wcsncpy(lf.lfFaceName, face.c_str(), LF_FACESIZE - 1);
        lf.lfHeight = -MulDiv(size, logy, 72);
        CHOOSEFONTW cf = { sizeof(cf) };
        cf.hwndOwner = g_last_form && IsWindow(g_last_form) ? g_last_form : nullptr;
        cf.lpLogFont = &lf;
        cf.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_NOSCRIPTSEL;
        if (!ChooseFontW(&cf)) return Value::make_string("");
        int pt = MulDiv(-lf.lfHeight, 72, logy);
        std::string out = narrow(lf.lfFaceName) + "," + std::to_string(pt) + "," +
                          (lf.lfWeight >= FW_BOLD ? "1" : "0") + "," +
                          (lf.lfItalic ? "1" : "0");
        return Value::make_string(out);
    });

    // FORM.PAGESETUP() -> TRUE when the page setup was confirmed
    vm.register_native("FORM.PAGESETUP", 0, 0, [](const std::vector<Value>&) -> Value {
        return Value::make_bool(do_page_setup());
    });

    // FORM.PRINTAREA() -> {"width", "height"} in twips inside the margins
    vm.register_native("FORM.PRINTAREA", 0, 0, [](const std::vector<Value>&) -> Value {
        auto wh = print_area_twips();
        Value r = Value::make_object();
        r.as_object()->set("width", Value::make_i64(wh.first));
        r.as_object()->set("height", Value::make_i64(wh.second));
        return r;
    });

    // FORM.PRINT(text$, [title$], [font], [printer$], [outfile$]) -> TRUE when printed
    vm.register_native("FORM.PRINT", 1, 5, [](const std::vector<Value>& args) -> Value {
        std::string title = args.size() > 1 ? value_text(args[1]) : "";
        Value font = args.size() > 2 ? args[2] : Value::make_none();
        std::string printer = args.size() > 3 ? value_text(args[3]) : "";
        std::string outfile = args.size() > 4 ? value_text(args[4]) : "";
        return Value::make_bool(do_print(value_text(args[0]), title, font, printer, outfile));
    });

    // FORM.PRINTRICH(rt, [title$], [printer$], [outfile$]) -> TRUE when printed
    vm.register_native("FORM.PRINTRICH", 1, 4, [](const std::vector<Value>& args) -> Value {
        FormsItem& it = item_of(arg_int(args, 0), "FORM.PRINTRICH");
        if (it.kind != "RICHTEXT")
            throw std::runtime_error("FORM.PRINTRICH: the handle is a " + it.kind + ", not a RICHTEXT");
        std::string title = args.size() > 1 ? value_text(args[1]) : "";
        std::string printer = args.size() > 2 ? value_text(args[2]) : "";
        std::string outfile = args.size() > 3 ? value_text(args[3]) : "";
        return Value::make_bool(do_print_rich(it.hwnd, title, printer, outfile));
    });

    // FORM.SET(handle, prop$, [value])
    vm.register_native("FORM.SET", 2, 3, [](const std::vector<Value>& args) -> Value {
        int handle = arg_int(args, 0);
        FormsItem& it = item_of(handle, "FORM.SET");
        std::string prop = upname(arg_str(args, 1, "FORM.SET"));
        set_prop(handle, it, prop, args.size() > 2 ? args[2] : Value::make_none(), "FORM.SET");
        return Value::make_none();
    });

    // FORM.GET(handle, prop$, [a], [b]) -> value
    // The extra arguments serve cell addressing: FORM.GET(lv, "CELL", row, col)
    vm.register_native("FORM.GET", 2, 4, [](const std::vector<Value>& args) -> Value {
        int handle = arg_int(args, 0);
        FormsItem& it = item_of(handle, "FORM.GET");
        std::string prop = upname(arg_str(args, 1, "FORM.GET"));
        if (prop == "CELL" && it.kind == "LISTVIEW" && args.size() >= 4)
            return Value::make_string(
                lv_cell_text(it.hwnd, arg_int(args, 2), arg_int(args, 3)));
        return get_prop(handle, it, prop, "FORM.GET");
    });

    // FORM.SHOW(frm)  show a (secondary) form and fire its LOAD event
    vm.register_native("FORM.SHOW", 1, 1, [](const std::vector<Value>& args) -> Value {
        FormsItem& f = form_of(arg_int(args, 0), "FORM.SHOW");
        ShowWindow(f.hwnd, show_command(arg_int(args, 0)));
        UpdateWindow(f.hwnd);
        bring_to_front(f.hwnd);
        g_last_form = f.hwnd;
        queue_event(f.name, "LOAD", info_map(f));
        drain_events();
        return Value::make_none();
    });

    // FORM.RUN(frm)  show the form and run the message loop until every
    // form is closed. Events dispatch on this (the VM) thread.
    vm.register_native("FORM.RUN", 1, 1, [](const std::vector<Value>& args) -> Value {
        FormsItem& f = form_of(arg_int(args, 0), "FORM.RUN");
        ShowWindow(f.hwnd, show_command(arg_int(args, 0)));
        UpdateWindow(f.hwnd);
        bring_to_front(f.hwnd);
        g_last_form = f.hwnd;
        queue_event(f.name, "LOAD", info_map(f));
        drain_events();

        MSG msg;
        while (g_open_forms > 0) {
            BOOL r = GetMessageW(&msg, nullptr, 0, 0);
            if (r <= 0) break;
            pump_one(msg);
            drain_events();
        }
        return Value::make_none();
    });

    // FORM.DOEVENTS() -> bool  pump pending messages once; TRUE while any
    // form is still open. For cooperative DO ... LOOP style programs.
    vm.register_native("FORM.DOEVENTS", 0, 0, [](const std::vector<Value>&) -> Value {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (!pump_one(msg)) break;
        }
        drain_events();
        return Value::make_bool(g_open_forms > 0);
    });

    // FORM.CLOSE(frm)
    vm.register_native("FORM.CLOSE", 1, 1, [](const std::vector<Value>& args) -> Value {
        FormsItem& f = form_of(arg_int(args, 0), "FORM.CLOSE");
        // Through WM_CLOSE, not straight to DestroyWindow: closing from code
        // has to run the same UNLOAD - and be refusable by it - as the window
        // cross does. Before this it fired no UNLOAD at all.
        SendMessageW(f.hwnd, WM_CLOSE, 0, 0);
        return Value::make_none();
    });

    // MSGBOX(text$, [flags], [title$]) -> button code (1=OK 2=Cancel 6=Yes 7=No)
    // Flags follow the Win32/VB6 constants: 1=OKCancel 4=YesNo 16=Critical
    // 32=Question 48=Exclamation 64=Information.
    vm.register_native("MSGBOX", 1, 3, [](const std::vector<Value>& args) -> Value {
        std::string text = value_text(args[0]);
        UINT flags = args.size() > 1 ? (UINT)args[1].to_int() : MB_OK;
        std::string title = args.size() > 2 ? value_text(args[2]) : "jdBasic";
        HWND owner = g_last_form && IsWindow(g_last_form) ? g_last_form : nullptr;
        int r = MessageBoxW(owner, widen(text).c_str(), widen(title).c_str(), flags);
        return Value::make_i64(r);
    });

    // INPUTBOX$(prompt$, [title$], [default$]) -> entered text ("" on cancel)
    vm.register_native("INPUTBOX$", 1, 3, [](const std::vector<Value>& args) -> Value {
        std::string prompt = value_text(args[0]);
        std::string title  = args.size() > 1 ? value_text(args[1]) : "jdBasic";
        std::string deflt  = args.size() > 2 ? value_text(args[2]) : "";
        return Value::make_string(run_inputbox(prompt, title, deflt));
    });

    // A form belongs to the program's thread and sends its events to the
    // program's VM, so the VM of an ASYNC FUNC refuses every FORM.* call.
    if (vm.runs_task) {
        for (const auto& name : vm.native_names()) {
            if (name.rfind("FORM.", 0) != 0) continue;
            vm.register_native(name, [name](const std::vector<Value>&) -> Value {
                throw std::runtime_error(name + ": cannot be called in an ASYNC FUNC, as a form belongs to the program's thread");
            });
        }
    }
}

#else // !FORMS || !_WIN32

void register_forms_builtins(VM&) {}

#endif
