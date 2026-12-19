#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "tray.h"
#include "../present/gestures.h"
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <wtsapi32.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "wtsapi32.lib")

#ifdef SCREENCAM_TEST
struct Engine {
    HRESULT Start(HWND, HMONITOR, HWND, UINT, bool, present::Scene*) { return E_NOTIMPL; }
    void Stop() {}
};
#else
#include "../app/engine.h"
#endif

namespace {
using namespace Gdiplus;
using std::wstring;

constexpr int Width = 360, Height = 474, VisibleRows = 5;
constexpr UINT TrayEvent = WM_APP + 31, CaptureError = WM_APP + 32;
constexpr UINT Refresh = 1, RetryIcon = 2;
constexpr ARGB Base = 0xff191b1e, Card = 0xff23262a, Edge = 0xff35383d;
constexpr ARGB Ink = 0xfff4f6f7, Muted = 0xffabb2ba, Mint = 0xff81f0ce;
constexpr ARGB Coral = 0xffff7e79, Dark = 0xff102524;
enum Part { None, More, Screen, WindowTab, Source, Action, Scroll, Hd, Uhd, Help, FirstItem = 10 };
enum class Shape { Monitor, Window, Arrow, Check, Chevron, Stop, Dots };

struct Box {
    float x, y, w, h;
    bool contains(float a, float b) const { return a >= x && a < x+w && b >= y && b < y+h; }
};
constexpr Box menuBtn{310, 12, 32, 32}, tabs{18, 57, 324, 40};
constexpr Box screenTab{21, 60, 158, 34}, windowTab{181, 60, 158, 34};
constexpr Box preview{18, 111, 324, 182}, sourceRow{18, 293, 324, 46};
constexpr Box sourceList{18, 111, 324, 228}, primary{18, 400, 324, 44};
constexpr Box hdBox{18,351,158,36}, uhdBox{184,351,158,36};
constexpr Box footer{10, 444, 340, 28};

void rounded(GraphicsPath& path, Box box, float r) {
    const auto [x,y,w,h] = box;
    const float d = r * 2;
    path.AddArc(x, y, d, d, 180.f, 90.f);
    path.AddArc(x+w-d, y, d, d, 270.f, 90.f);
    path.AddArc(x+w-d, y+h-d, d, d, 0.f, 90.f);
    path.AddArc(x, y+h-d, d, d, 90.f, 90.f);
    path.CloseFigure();
}

// All geometry and text use 96-DPI units. The back buffer is allocated only
// for the duration of a paint, leaving no preview bitmaps in the tray.
struct Canvas {
    Graphics g;
    float scale;

    Canvas(Bitmap& buffer, float ratio) : g(&buffer), scale(ratio) {
        g.SetPageUnit(UnitPixel);
        g.ScaleTransform(scale, scale);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.Clear(Color(Base));
    }

    void tile(Box b, float radius, ARGB color, ARGB outline = 0, float thickness = 1) {
        GraphicsPath p;
        rounded(p, b, radius);
        if (color) {
            SolidBrush brush(color);
            g.FillPath(&brush, &p);
        }
        if (outline) {
            Pen pen(Color(outline), thickness);
            g.DrawPath(&pen, &p);
        }
    }

    void label(const wstring& text, Box b, ARGB color, float size = 14,
               bool strong = false, StringAlignment align = StringAlignmentNear) {
        Font font(strong ? L"Segoe UI Semibold" : L"Segoe UI", size, FontStyleRegular, UnitPixel);
        SolidBrush brush(color);
        StringFormat format;
        format.SetAlignment(align);
        format.SetLineAlignment(StringAlignmentCenter);
        format.SetFormatFlags(StringFormatFlagsNoWrap);
        format.SetTrimming(StringTrimmingEllipsisCharacter);
        g.DrawString(text.c_str(), -1, &font, RectF(b.x,b.y,b.w,b.h), &format, &brush);
    }

    void icon(HICON handle, float x, float y, float side) {
        const auto size = int(std::lround(side * scale));
        HDC dc = g.GetHDC();
        DrawIconEx(dc, int(std::lround(x * scale)), int(std::lround(y * scale)),
                   handle, size, size, 0, nullptr, DI_NORMAL);
        g.ReleaseHDC(dc);
    }

    void dot(float x, float y, float radius, ARGB color) {
        SolidBrush brush(color);
        g.FillEllipse(&brush, x-radius, y-radius, 2*radius, 2*radius);
    }

    void symbol(Shape shape, float x, float y, ARGB color, float side = 18) {
        const auto state = g.Save();
        g.TranslateTransform(x,y);
        g.ScaleTransform(side / 18.f, side / 18.f);
        Pen pen(Color(color), 1.5f);
        pen.SetLineJoin(LineJoinRound);
        pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        switch (shape) {
            case Shape::Monitor:
                tile({1.5f, 2.5f, 15, 10.5f}, 2, 0, color, 1.5f);
                g.DrawLine(&pen, 9, 13, 9, 16);
                g.DrawLine(&pen, 6, 16, 12, 16);
                break;
            case Shape::Window:
                tile({1.5f,2.5f,15,13}, 2, 0, color, 1.5f);
                g.DrawLine(&pen, 1.5f, 6.5f, 16.5f, 6.5f);
                break;
            case Shape::Arrow:
                pen.SetWidth(2);
                g.DrawLine(&pen, 4, 14, 14, 4);
                g.DrawLine(&pen, 5, 4, 14, 4);
                g.DrawLine(&pen, 14, 4, 14, 13);
                break;
            case Shape::Check:
                pen.SetWidth(2);
                g.DrawLine(&pen, 3, 9, 7, 13);
                g.DrawLine(&pen, 7, 13, 15, 5);
                break;
            case Shape::Chevron:
                g.DrawLine(&pen, 4, 7, 9, 12);
                g.DrawLine(&pen, 9, 12, 14, 7);
                break;
            case Shape::Stop:
                tile({2.5f, 2.5f, 13, 13}, 3, color);
                break;
            case Shape::Dots:
                for (int i = 3; i <= 15; i += 6) dot(float(i), 9, 1.5f, color);
                break;
        }
        g.Restore(state);
    }

    // Illustrate the full-screen option without reading the user's desktop.
    // Only the Window tab registers a private DWM thumbnail.
    void landscape() {
        GraphicsPath bounds;
        rounded(bounds, sourceList, 12);
        auto state = g.Save();
        g.SetClip(&bounds);
        g.SetClip(Rect(18,111,324,182), CombineModeIntersect);
        GraphicsPath ellipse;
        ellipse.AddEllipse(0, 76, 360, 250);
        PathGradientBrush bloom(&ellipse);
        bloom.SetCenterColor(Color(0xff1d574d));
        Color edge(0xff121719);
        int count = 1;
        bloom.SetSurroundColors(&edge, &count);
        SolidBrush backdrop(0xff121719);
        g.FillRectangle(&backdrop, 18, 111, 324, 182);
        g.FillEllipse(&bloom, 0, 76, 360, 250);
        for (int i = 0; i < 21; ++i)
            for (int j = 0; j < 11; ++j)
                dot(30.f + 15*i, 127.f + 15*j, 0.8f, 0x3046cfae);

        SolidBrush stand(0xff93aaa9);
        g.FillRectangle(&stand, 169, 247, 22, 12);
        tile({152,258,56,3}, 1.5f, 0xffd4eeea);
        tile({92,141,176,108}, 8, 0xff0f181b, 0xffbbdcd5, 1.6f);
        GraphicsPath display;
        rounded(display, {97,146,166,98}, 4);
        g.SetClip(&display);
        LinearGradientBrush sky(PointF(177,140), PointF(182,250),
                                Color(0xff64bfc1), Color(0xffe6ffcb));
        g.FillPath(&sky, &display);
        dot(218, 173, 21, 0x30fcffd9);
        dot(218, 173, 15, 0xfff4ffde);
        auto ridge = [&](ARGB color, const Point* points, int n) {
            SolidBrush brush(color);
            g.FillPolygon(&brush, points, n);
        };
        Point distant[] = {{95,204},{130,175},{143,180},{151,176},{176,191},{186,187},
                           {208,201},{244,185},{265,196},{265,246},{95,246}};
        Point middle[] = {{95,179},{114,182},{136,196},{155,202},{166,198},{197,211},
                          {231,192},{252,189},{265,180},{265,246},{95,246}};
        Point close[] = {{95,218},{121,210},{137,212},{156,219},{183,224},
                         {216,212},{237,205},{265,191},{265,246},{95,246}};
        ridge(0xff58ada1, distant, ARRAYSIZE(distant));
        ridge(0xff297e78, middle, ARRAYSIZE(middle));
        ridge(0xff175456, close, ARRAYSIZE(close));
        SolidBrush forest(0xff103839);
        g.FillRectangle(&forest, 94, 237, 172, 12);
        for (int i = 0; i < 37; ++i) {
            int x = 95 + i*5;
            int y = 233 - std::abs(17 - i) - ((i*41+i*i) % 13);
            Point tree[] = {{x,y},{x-4,y+12},{x-2,y+11},{x-6,239},{x+6,239},
                            {x+2,y+11},{x+4,y+12}};
            g.FillPolygon(&forest, tree, ARRAYSIZE(tree));
        }
        g.Restore(state);
    }
};

struct Entry {
    HWND window{};
    HMONITOR display{};
    DWORD pid{};
    wstring name;
    wstring resolution;
    HICON icon{}; // Borrowed from the owning window's class.
    bool matches(const Entry& other) const {
        return window == other.window && pid == other.pid && display == other.display;
    }
    explicit operator bool() const { return window || display; }
};

bool eligible(HWND window, DWORD* pid) {
    DWORD cloaked = 0, affinity = 0;
    const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (!IsWindowVisible(window) || IsIconic(window) || (style & WS_EX_TOOLWINDOW) ||
        (GetWindow(window, GW_OWNER) && !(style & WS_EX_APPWINDOW)) ||
        !GetWindowThreadProcessId(window, pid) || *pid == GetCurrentProcessId() ||
        window == GetShellWindow() || !GetWindowTextLengthW(window)) return false;
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    GetWindowDisplayAffinity(window, &affinity);
    return !cloaked && !affinity;
}

BOOL CALLBACK enumerateWindow(HWND window, LPARAM data) {
    auto& entries = *reinterpret_cast<std::vector<Entry>*>(data);
    Entry e;
    if (!eligible(window, &e.pid)) return TRUE;
    wchar_t title[512]{};
    if (!GetWindowTextW(window, title, ARRAYSIZE(title))) return TRUE;
    e.window = window;
    e.name = title;
    e.icon = reinterpret_cast<HICON>(GetClassLongPtrW(window, GCLP_HICONSM));
    if (!e.icon) e.icon = reinterpret_cast<HICON>(GetClassLongPtrW(window, GCLP_HICON));
    entries.push_back(std::move(e));
    return TRUE;
}

BOOL CALLBACK enumerateMonitor(HMONITOR display, HDC, LPRECT, LPARAM data) {
    auto& entries = *reinterpret_cast<std::vector<Entry>*>(data);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(display, &info)) {
        Entry e;
        e.display = display;
        auto& rc = info.rcMonitor;
        e.resolution = std::to_wstring(rc.right - rc.left) + L" \u00D7 " + std::to_wstring(rc.bottom - rc.top);
        const wchar_t* number = wcsrchr(info.szDevice, L'Y');
        e.name = L"Display " + (number && iswdigit(number[1]) ? wstring(number + 1) :
                                std::to_wstring(entries.size() + 1));
        if (info.dwFlags & MONITORINFOF_PRIMARY) entries.insert(entries.begin(), std::move(e));
        else entries.push_back(std::move(e));
    }
    return TRUE;
}

struct Tray {
    HWND hwnd{};
    HINSTANCE instance;
    present::Gestures gestures;
    Engine engine;
    HTHUMBNAIL thumb{};
    HICON logo{}, trayIcon{};
    std::vector<Entry> entries;
    Entry windowChoice, screenChoice;
    bool windowMode{}, live{}, busy{}, picking{}, inMenu{}, keyboard{};
    bool uhd{}, help{};
    int hover{}, pressed{}, focus{Action}, offset{}, row{};
    float scale{1};
    ULONGLONG started{}, lastHide{};
    HRESULT problem{S_OK};
    UINT openMessage = RegisterWindowMessageW(L"ScreenCam.ShowPanel.1");
    UINT explorerStarted = RegisterWindowMessageW(L"TaskbarCreated");
    explicit Tray(HINSTANCE app) : instance(app) {}
    ~Tray() { DestroyIcon(logo); DestroyIcon(trayIcon); }
    Entry& selected() { return windowMode ? windowChoice : screenChoice; }
    bool enabled() { return !busy && (live || selected()); }
    bool canChoose() { return !busy && !live && (windowMode || entries.size() > 1); }
    int px(float x) { return int(std::lround(x * scale)); }

    void loadIcons() {
        auto load = [&](int size) {
            return (HICON)LoadImageW(instance, MAKEINTRESOURCEW(live ? 102 : 101),
                                     IMAGE_ICON, size, size, 0);
        };
        DestroyIcon(logo);
        DestroyIcon(trayIcon);
        logo = load(px(26));
        trayIcon = load(GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem()));
    }

    void mark(Canvas& c, int part, Box b, float radius = 8) {
        if (keyboard && part == focus)
            c.tile(b, radius, 0, Mint, 1.4f);
    }

    void drawEntry(Canvas& c, const Entry& e, Box b, bool choice) {
        const float y = b.y + b.h/2;
        if (e.icon) c.icon(e.icon, b.x+13, y-9, 18);
        else c.symbol(windowMode ? Shape::Window : Shape::Monitor, b.x+13, y-9, Muted);
        const float end = canChoose() ? 40.f : 14.f;
        c.label(e ? e.name : L"Choose a window", {b.x+40, b.y, b.w-42-end-(windowMode?0:105), b.h},
                Ink, 13.5f, true);
        if (!windowMode)
            c.label(e.resolution, {b.x+b.w-end-105, b.y, 105, b.h},
                    Muted, 12.5f, false, StringAlignmentFar);
        if (choice) {
            if (e.matches(selected())) c.symbol(Shape::Check, b.x+b.w-31, y-9, Mint);
        } else if (canChoose()) c.symbol(Shape::Chevron, b.x+b.w-31, y-9, Muted);
    }

    wstring error() const {
        if (problem == E_ACCESSDENIED) return L"Check camera and screen capture permissions.";
        if (problem == REGDB_E_CLASSNOTREG) return L"Run the ScreenCam installer first.";
        if (problem == HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE))
            return L"Window closed or minimized. Choose another.";
        if (problem == HRESULT_FROM_WIN32(ERROR_INVALID_MONITOR_HANDLE))
            return L"Display disconnected. Choose another.";
        wchar_t text[88]{};
        swprintf_s(text, L"Sharing unavailable (0x%08X). Try again.", static_cast<UINT>(problem));
        return text;
    }

    void draw(Bitmap& bitmap) {
        Canvas c(bitmap, scale);
        c.icon(logo, 18, 15, 26);
        c.label(L"ScreenCam", {50,9,142,36}, Ink, 18, true);
        if (live) {
            const auto time = (GetTickCount64() - started)/1000;
            wchar_t duration[32]{};
            swprintf_s(duration, L"Live  %02llu:%02llu", time/60, time%60);
            c.dot(213,28,3.5f,Coral);
            c.label(duration, {222,10,89,35}, Coral, 12.5f, true);
        } else {
            c.dot(249,28,3,FAILED(problem) ? Coral : Mint);
            c.label(FAILED(problem) ? L"Error" : L"Ready", {257,10,55,35}, Muted, 13);
        }
        if (hover == More || inMenu) c.tile(menuBtn, 8, Edge);
        c.symbol(Shape::Dots, 316, 18, Ink, 20);
        mark(c, More, menuBtn);

        c.tile(tabs, 10, 0xff101215);
        auto tab = [&](int id, Box b, const wchar_t* name, bool on, Shape symbol) {
            if (on) c.tile(b, 7, 0xff303438, 0xff3f4449);
            else if (hover == id) c.tile(b, 7, Card);
            const ARGB color = on ? Ink : live ? 0xff777e88 : Muted;
            const float x = b.x + (id == Screen ? 44.f : 40.f);
            c.symbol(symbol, x, b.y+8, on && !live ? Mint : color);
            c.label(name, {x+24,b.y-1,86,b.h}, color, 14, true);
            mark(c, id, b);
        };
        tab(Screen, screenTab, L"Screen", !windowMode, Shape::Monitor);
        tab(WindowTab, windowTab, L"Window", windowMode, Shape::Window);

        if (help) {
            c.tile(sourceList,12,Card,Edge);
            c.label(L"Hold left Ctrl + left Alt", {34,122,290,26},Mint,15,true);
            const wchar_t* gesture[] = {L"Move",L"Scroll",L"Click",L"Left drag",L"Right-click"};
            const wchar_t* result[] = {L"Highlight the cursor",L"Zoom toward the cursor",L"Show a ripple",L"Draw on the picture",L"Clear drawings"};
            for (int i=0;i<5;++i) {
                c.label(gesture[i],{34,154.f+27*i,98,24},Ink,13,true);
                c.label(result[i],{128,154.f+27*i,205,24},Muted,13);
            }
            c.tile({34,294,292,1},.5f,Edge);
            c.label(L"Esc", {34,300,90,30},Ink,13,true);
            c.label(L"Reset zoom at any time", {128,300,205,30},Muted,13);
        } else if (picking) {
            c.tile(sourceList, 12, Card, Edge);
            const int count = int(entries.size());
            for (int i=offset; i<std::min(count, offset+VisibleRows); ++i) {
                Box b{22, 115.f + 44*(i-offset), count > VisibleRows ? 310.f : 316.f, 44};
                if (FirstItem+i == hover || (keyboard && i == row))
                    c.tile(b, 8, 0xff383c40);
                drawEntry(c, entries[i], b, true);
            }
            if (count > VisibleRows) {
                const float unit = 208.f/count;
                c.tile({335, 121+unit*offset, 3, std::max(4.f, unit*VisibleRows)}, 1.5f, 0xff82878d);
            }
        } else {
            c.tile(sourceList, 12, Card);
            if (!windowMode) c.landscape();
            else {
                c.tile({23,116,314,172}, 8, 0xff101215);
                if (!thumb) {
                    c.symbol(Shape::Window, 165, 165, Muted, 30);
                    c.label(selected() ? L"Preview unavailable" : L"Open a window to share it",
                            {18,203,324,26}, Muted, 14, true, StringAlignmentCenter);
                }
            }
            if (hover == Source) c.tile({22,296,316,39},8,0xff35393d);
            c.tile(sourceList, 12, 0, Edge);
            drawEntry(c, selected(), sourceRow, false);
            mark(c, Source, {21,296,318,40});
        }
        auto quality = [&](int id, Box box, bool active, const wchar_t* name, const wchar_t* rate) {
            c.tile(box,9,active ? 0xff203730 : hover==id ? 0xff303438 : Card,
                   active ? 0xff48947f : Edge);
            c.label(name,{box.x+13,box.y,32,box.h},active ? Mint : Muted,14,true);
            c.label(rate,{box.x+41,box.y,110,box.h},active ? Ink : Muted,12.5f);
            mark(c,id,box,9);
        };
        quality(Hd,hdBox,!uhd,L"HD",L"1080p  ·  60 fps");
        quality(Uhd,uhdBox,uhd,L"4K",L"2160p  ·  30 fps");
        const bool idle = !enabled() && !picking && !help;
        const bool hot = hover == Action;
        const ARGB button = picking || (help && !live) ? hot ? Edge : Card : idle ? Edge :
            live ? hot ? 0xffff9691 : Coral : hot ? 0xff9bf8dc : Mint;
        const ARGB legend = picking || (help && !live) ? Ink : idle ? Muted : live ? 0xff391313 : Dark;
        c.tile(primary, 10, button);
        if (pressed == Action && hot) c.tile(primary, 10, 0x21000000);
        const wchar_t* text = help && !live ? L"Back" : picking ? L"Cancel" : busy ? (live ? L"Stopping…" : L"Starting…")
                                                    : live ? L"Stop sharing" : L"Start sharing";
        Box actionText = primary;
        if (!busy && !picking && (!help || live)) {
            c.symbol(live ? Shape::Stop : Shape::Arrow, 119, 413, legend);
            actionText.x += 12;
        }
        c.label(text, actionText, legend, 15, true, StringAlignmentCenter);
        mark(c, Action, {15,397,330,50}, 13);
        const bool failed = FAILED(problem) && !picking && !help;
        c.label(help ? L"Back to preview" : picking ? (windowMode ? L"Choose a window to preview" : L"Choose a display") :
                failed ? error() : L"Left Ctrl + left Alt   ·   Gesture guide  ›", footer,
                failed ? Coral : hover==Help ? Mint : Muted, 12.5f, false, StringAlignmentCenter);
        mark(c,Help,{56,448,248,20},6);
    }

    void invalidate() { InvalidateRect(hwnd, nullptr, FALSE); }
    void releaseThumb() {
        if (thumb) DwmUnregisterThumbnail(thumb);
        thumb = nullptr;
    }
    void fitThumb() {
        SIZE source{};
        if (!thumb || FAILED(DwmQueryThumbnailSourceSize(thumb, &source)) ||
            source.cx <= 0 || source.cy <= 0) return;
        const float fit = std::min(308.f/source.cx, 166.f/source.cy);
        DWM_THUMBNAIL_PROPERTIES props{};
        props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE;
        props.fVisible = TRUE;
        props.rcDestination = {px(180-fit*source.cx/2), px(202-fit*source.cy/2),
                               px(180+fit*source.cx/2), px(202+fit*source.cy/2)};
        DwmUpdateThumbnailProperties(thumb, &props);
    }

    void previewSelected() {
        releaseThumb();
        if (!picking && !help && windowMode && selected() && IsWindowVisible(hwnd)) {
            if (SUCCEEDED(DwmRegisterThumbnail(hwnd, selected().window, &thumb))) fitThumb();
        }
        hover = None;
        invalidate();
    }

    void refresh() {
        entries.clear();
        if (windowMode) EnumWindows(enumerateWindow, reinterpret_cast<LPARAM>(&entries));
        else EnumDisplayMonitors(nullptr, nullptr, enumerateMonitor, reinterpret_cast<LPARAM>(&entries));
        row = 0;
        for (int i=0; i<int(entries.size()); ++i)
            if (selected().matches(entries[i])) row = i;
        selected() = entries.empty() ? Entry{} : entries[row];
        offset = std::max(0, std::min(row, int(entries.size())-VisibleRows));
    }

    void notifyShell(DWORD operation, const wstring& alert = {}) {
        NOTIFYICONDATAW data{sizeof(data)};
        data.hWnd = hwnd;
        data.uID = 1;
        data.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP | NIF_MESSAGE;
        data.uCallbackMessage = TrayEvent;
        data.hIcon = trayIcon;
        wcscpy_s(data.szTip, live ? (windowMode ? L"ScreenCam • Sharing a window"
                                               : L"ScreenCam • Sharing your screen")
                                  : L"ScreenCam • Click to share");
        if (!alert.empty()) {
            data.uFlags |= NIF_INFO;
            data.dwInfoFlags = NIIF_WARNING;
            wcscpy_s(data.szInfoTitle, L"ScreenCam stopped sharing");
            wcsncpy_s(data.szInfo, alert.c_str(), _TRUNCATE);
        }
        if (Shell_NotifyIconW(operation, &data)) {
            KillTimer(hwnd, RetryIcon);
            if (operation == NIM_ADD) {
                data.uVersion = NOTIFYICON_VERSION_4;
                Shell_NotifyIconW(NIM_SETVERSION, &data);
            }
        } else if (operation != NIM_DELETE) {
            SetTimer(hwnd, RetryIcon, 3000, nullptr);
        }
    }

    void position() {
        NOTIFYICONIDENTIFIER icon{sizeof(icon)};
        icon.hWnd = hwnd;
        icon.uID = 1;
        RECT anchor{};
        if (FAILED(Shell_NotifyIconGetRect(&icon, &anchor)) || IsRectEmpty(&anchor)) {
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &anchor, 0);
            anchor.left = anchor.right;
            anchor.top = anchor.bottom;
        }
        HMONITOR display = MonitorFromRect(&anchor, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{sizeof(info)};
        GetMonitorInfoW(display, &info);
        const RECT& work = info.rcWork;
        UINT dpi = 96, dpiY = 96;
        GetDpiForMonitor(display, MDT_EFFECTIVE_DPI, &dpi, &dpiY);
        scale = std::min({dpi/96.f, (work.bottom-work.top-16.f)/Height, (work.right-work.left-16.f)/Width});
        int gap = std::min({px(8), int(work.right-work.left-px(Width))/2, int(work.bottom-work.top-px(Height))/2});
        int w = px(Width), h = px(Height);
        int x = (anchor.left+anchor.right-w)/2;
        int y = work.bottom-h-gap;
        if (anchor.top <= work.top) y = work.top+gap;
        if (anchor.left >= work.right || anchor.right <= work.left) y = (anchor.top+anchor.bottom-h)/2;
        x = std::clamp(x, int(work.left)+gap, int(work.right)-w-gap);
        y = std::clamp(y, int(work.top)+gap, int(work.bottom)-h-gap);
        SetWindowPos(hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        loadIcons();
    }

    void show() {
        if (busy) return;
        position();
        help = picking = keyboard = false;
        focus = Action;
        if (!live) refresh();
        ShowWindow(hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
        previewSelected();
        SetTimer(hwnd, Refresh, 500, nullptr);
    }

    void hide() {
        if (!IsWindowVisible(hwnd)) return;
        lastHide = GetTickCount64();
        KillTimer(hwnd, Refresh);
        releaseThumb();
        entries.clear();
        pressed = None;
        picking = false;
        ShowWindow(hwnd, SW_HIDE);
    }

    void interrupt() {
        // Never resume capture automatically when the user returns.
        hide();
        if (busy) PostMessageW(hwnd, CaptureError, WPARAM(E_ABORT), 0);
        else stop();
    }

    bool validChoice() {
        if (windowMode) {
            DWORD pid = 0;
            return eligible(windowChoice.window, &pid) && pid == windowChoice.pid;
        }
        MONITORINFO info{sizeof(info)};
        return GetMonitorInfoW(screenChoice.display, &info) != FALSE;
    }

    void stop(HRESULT error = S_OK) {
        if (!live || busy) return;
        busy = true;
        invalidate();
        UpdateWindow(hwnd);
        engine.Stop();
        gestures.stop();
        help=false;
        busy = live = false;
        problem = error;
        loadIcons();
        notifyShell(NIM_MODIFY, FAILED(error) && !IsWindowVisible(hwnd) ? this->error() : wstring{});
        if (IsWindowVisible(hwnd)) {
            refresh();
            previewSelected();
        }
    }

    void start() {
        if (!validChoice()) {
            problem = HRESULT_FROM_WIN32(windowMode ? ERROR_INVALID_WINDOW_HANDLE : ERROR_INVALID_MONITOR_HANDLE);
            selected() = {};
            previewSelected();
            return;
        }
        busy = true;
        problem = S_OK;
        invalidate();
        UpdateWindow(hwnd);
        // A previous capture may have posted a late error during shutdown.
        MSG stale{};
        while (PeekMessageW(&stale, hwnd, CaptureError, CaptureError, PM_REMOVE)) {}
        problem = engine.Start(selected().window, selected().display, hwnd, CaptureError,
                               uhd,&gestures.scene);
        if (SUCCEEDED(problem)) problem=gestures.start(selected().window,selected().display,hwnd);
        busy = false;
        if (SUCCEEDED(problem)) {
            started = GetTickCount64();
            live = true;
            loadIcons();
            notifyShell(NIM_MODIFY);
        } else {
            engine.Stop();
            gestures.stop();
            if (!IsWindowVisible(hwnd)) notifyShell(NIM_MODIFY, error());
        }
        invalidate();
    }

    void menu(POINT point) {
        if (busy || inMenu) return;
        inMenu = true;
        invalidate();
        HMENU popup = CreatePopupMenu();
        AppendMenuW(popup, MF_STRING, 1, L"&Open ScreenCam");
        AppendMenuW(popup, MF_STRING, 4, L"&Gesture guide");
        if (live) AppendMenuW(popup, MF_STRING, 2, L"&Stop sharing");
        AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(popup, MF_STRING, 3, live ? L"Stop sharing and e&xit" : L"E&xit ScreenCam");
        SetForegroundWindow(hwnd);
        const int command = TrackPopupMenu(popup, TPM_RIGHTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD,
                                           point.x, point.y, 0, hwnd, nullptr);
        DestroyMenu(popup);
        inMenu = false;
        invalidate();
        PostMessageW(hwnd, WM_NULL, 0, 0);
        if (command == 1) show();
        else if (command == 4) {show(); click(Help);}
        else if (command == 2) stop();
        else if (command == 3) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        else if (GetForegroundWindow() != hwnd) hide();
    }

    void pick(bool open) {
        picking = open;
        keyboard = false;
        focus = Source;
        previewSelected();
    }

    void click(int part) {
        if (busy || inMenu) return;
        if (part == More) {
            POINT p{px(342),px(46)};
            ClientToScreen(hwnd, &p);
            menu(p);
        } else if (part==Help || (help && !live && part==Action)) {
            help=!help;
            focus=help ? Help : Action;
            previewSelected();
        } else if (!live && (part==Hd || part==Uhd)) {
            uhd=part==Uhd;
            focus=part;
            invalidate();
        } else if (part == Action && picking) {
            pick(false);
        } else if (part == Action && enabled()) {
            if (live) stop();
            else start();
        } else if (!live && (part == Screen || part == WindowTab)) {
            windowMode = part == WindowTab;
            help=false;
            problem = S_OK;
            refresh();
            pick(false);
            focus = part;
        } else if (!live && part == Source && !picking && canChoose()) {
            problem = S_OK;
            refresh();
            pick(!entries.empty());
        } else if (picking && part >= FirstItem && part - FirstItem < int(entries.size())) {
            selected() = entries[part-FirstItem];
            pick(false);
            focus = Action;
        }
    }

    int hit(LPARAM lParam) {
        float x = GET_X_LPARAM(lParam)/scale, y = GET_Y_LPARAM(lParam)/scale;
        if (busy) return None;
        if (menuBtn.contains(x,y)) return More;
        if ((enabled() || picking || help) && primary.contains(x,y)) return Action;
        if (!picking && (help || SUCCEEDED(problem)) && footer.contains(x,y)) return Help;
        if (live) return None;
        if (screenTab.contains(x,y)) return Screen;
        if (windowTab.contains(x,y)) return WindowTab;
        if (hdBox.contains(x,y)) return Hd;
        if (uhdBox.contains(x,y)) return Uhd;
        if (help) return None;
        if (picking && sourceList.contains(x,y)) {
            if (x >= 332 && entries.size() > VisibleRows) return Scroll;
            const int index = offset + int((y-115)/44);
            if (index < int(entries.size())) return FirstItem + index;
        }
        if (!picking && canChoose() && (sourceRow.contains(x,y) || preview.contains(x,y))) return Source;
        return None;
    }

    void scroll(int value) {
        if (!picking) return;
        offset = std::clamp(value, 0, std::max(0, int(entries.size())-VisibleRows));
        row = std::clamp(row, offset, offset+VisibleRows-1);
        hover = None;
        invalidate();
    }

    void key(WPARAM code) {
        if (busy) return;
        keyboard = true;
        hover = None;
        if (code == VK_ESCAPE) {
            if (help) click(Help);
            else if (picking) pick(false);
            else hide();
        } else if (picking) {
            if (code == VK_RETURN || code == VK_SPACE) click(FirstItem+row);
            else {
                row = std::clamp(row+(code == VK_UP ? -1 : code == VK_DOWN || code == VK_TAB ? 1 : 0),
                                 0, int(entries.size())-1);
                if (row < offset) scroll(row);
                if (row >= offset + VisibleRows) scroll(row-VisibleRows+1);
            }
        } else if (code == VK_RETURN || code == VK_SPACE) click(focus);
        else if (code == VK_LEFT || code == VK_RIGHT || code == VK_DOWN || code == VK_UP) {
            if (!live && (focus == Screen || focus == WindowTab)) click(windowMode ? Screen : WindowTab);
            else if (!live && (focus==Hd || focus==Uhd)) click(uhd ? Hd : Uhd);
            else if (!live && !help && canChoose()) click(Source);
        } else if (code == VK_TAB) {
            std::vector<int> order{More};
            if (!live) order.push_back(windowMode ? WindowTab : Screen);
            if (!help && canChoose()) order.push_back(Source);
            if (!live) order.push_back(uhd ? Uhd : Hd);
            if (enabled() || help) order.push_back(Action);
            if (help || SUCCEEDED(problem)) order.push_back(Help);
            const auto index = std::find(order.begin(), order.end(), focus) - order.begin();
            focus = order[(index + order.size() + (GetKeyState(VK_SHIFT) < 0 ? -1 : 1)) % order.size()];
        }
        invalidate();
    }

    void tick() {
        if (busy || picking) return;
        if (windowMode && selected()) {
            if (!validChoice()) {
                if (live) stop(HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE));
                else {
                    selected() = {};
                    previewSelected();
                }
                return;
            }
            fitThumb();
        }
        if (live) invalidate();
    }

    LRESULT handle(UINT msg, WPARAM w, LPARAM l) {
        if (msg == openMessage) { show(); return 0; }
        if (msg == explorerStarted) { notifyShell(NIM_ADD); return 0; }
        switch (msg) {
        case TrayEvent:
            if (LOWORD(l) == NIN_SELECT) {
                if (IsWindowVisible(hwnd)) hide();
                else if (GetTickCount64() - lastHide > 250) show();
            } else if (LOWORD(l) == NIN_KEYSELECT || LOWORD(l) == NIN_BALLOONUSERCLICK) show();
            else if (LOWORD(l) == WM_CONTEXTMENU) menu({GET_X_LPARAM(w),GET_Y_LPARAM(w)});
            return 0;
        case CaptureError:
            stop(FAILED(HRESULT(w)) ? HRESULT(w) : E_FAIL);
            return 0;
        case WM_TIMER:
            if (w == Refresh) tick();
            else if (w == RetryIcon) notifyShell(NIM_ADD);
            return 0;
        case WM_DISPLAYCHANGE:
            if (live && !windowMode && !validChoice()) stop(HRESULT_FROM_WIN32(ERROR_INVALID_MONITOR_HANDLE));
            if (IsWindowVisible(hwnd)) show();
            return 0;
        case WM_WTSSESSION_CHANGE:
            if (w == WTS_SESSION_LOCK || w == WTS_CONSOLE_DISCONNECT || w == WTS_REMOTE_DISCONNECT)
                interrupt();
            return 0;
        case WM_POWERBROADCAST:
            if (w == PBT_APMSUSPEND) interrupt();
            return TRUE;
        case WM_QUERYENDSESSION:
            interrupt();
            return TRUE;
        case WM_ENDSESSION:
            if (w) interrupt();
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(w) == WA_INACTIVE && !inMenu) hide();
            return 0;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT events{sizeof(events), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&events);
            int current = hit(l);
            if (current != hover || keyboard) {
                hover = current;
                keyboard = false;
                invalidate();
            }
            SetCursor(LoadCursorW(nullptr, hover ? IDC_HAND : IDC_ARROW));
            if (pressed == Scroll)
                scroll(int((GET_Y_LPARAM(l)/scale-121)*entries.size()/208.f) - VisibleRows/2);
            return 0;
        }
        case WM_MOUSELEAVE: hover = None; invalidate(); return 0;
        case WM_LBUTTONDOWN:
            pressed = hit(l);
            if (pressed == Scroll)
                scroll(int((GET_Y_LPARAM(l)/scale-121)*entries.size()/208.f) - VisibleRows/2);
            if (pressed) SetCapture(hwnd);
            invalidate();
            return 0;
        case WM_LBUTTONUP: {
            const int down = pressed;
            pressed = None;
            if (GetCapture() == hwnd) ReleaseCapture();
            if (down && down == hit(l)) click(down);
            invalidate();
            return 0;
        }
        case WM_CAPTURECHANGED: pressed = None; return 0;
        case WM_MOUSEWHEEL: scroll(offset - GET_WHEEL_DELTA_WPARAM(w)/WHEEL_DELTA); return 0;
        case WM_KEYDOWN: if (!(l & (1<<30)) || w == VK_UP || w == VK_DOWN) key(w); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            {
                Bitmap buffer(px(Width), px(Height), PixelFormat32bppRGB);
                draw(buffer);
                Graphics target(dc);
                target.DrawImage(&buffer, 0, 0, buffer.GetWidth(), buffer.GetHeight());
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CLOSE: if (!busy) DestroyWindow(hwnd); return 0;
        case WM_DESTROY:
            WTSUnRegisterSessionNotification(hwnd);
            KillTimer(hwnd, Refresh);
            KillTimer(hwnd, RetryIcon);
            releaseThumb();
            notifyShell(NIM_DELETE);
            engine.Stop();
            gestures.stop();
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, w, l);
    }

    static LRESULT CALLBACK route(HWND window, UINT msg, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Tray*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<Tray*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->hwnd = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return self ? self->handle(msg, w, l) : DefWindowProcW(window, msg, w, l);
    }

    int run(bool launch) {
        WNDCLASSW cls{};
        cls.hInstance = instance;
        cls.lpszClassName = L"ScreenCam.Tray.1";
        cls.lpfnWndProc = route;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.style = CS_DROPSHADOW;
        if (!RegisterClassW(&cls) ||
            !CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, cls.lpszClassName, L"ScreenCam",
                             WS_POPUP, 0, 0, Width, Height, nullptr, nullptr, instance, this))
            return 1;
        BOOL dark = TRUE;
        DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
        SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
        WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION);
        loadIcons();
        notifyShell(NIM_ADD);
        if (launch) show();
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }
};

struct DrawingSession {
    ULONG_PTR token{};
    DrawingSession() {
        GdiplusStartupInput input;
        GdiplusStartup(&token, &input, nullptr);
    }
    ~DrawingSession() { if (token) GdiplusShutdown(token); }
};
} // namespace

int RunTray(HINSTANCE instance, bool showOnLaunch) {
    DrawingSession session;
    if (!session.token) return 1;
    Tray panel(instance);
    return panel.run(showOnLaunch);
}

#ifdef SCREENCAM_TEST
int CheckTrayInteractions() {
    // Use a message-only window to exercise picker navigation and hit tests
    // without interacting with the desktop, shell or real camera.
    Tray panel(GetModuleHandleW(nullptr));
    panel.hwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0,
                                 HWND_MESSAGE, nullptr, panel.instance, nullptr);
    if (!panel.hwnd) return 10;
    panel.windowMode = true;
    panel.entries.resize(9);
    for (size_t i = 0; i < panel.entries.size(); ++i)
        panel.entries[i].window = reinterpret_cast<HWND>(i+1);
    panel.pick(true);
    for (int i = 0; i < 10; ++i) panel.key(VK_DOWN);
    if (panel.row != 8 || panel.offset != 4) return 11;
    panel.key(VK_RETURN);
    if (panel.live || panel.picking || !panel.selected().matches(panel.entries[8])) return 12;
    panel.pick(true);
    panel.key(VK_UP);
    panel.key(VK_ESCAPE);
    if (panel.picking || !panel.selected().matches(panel.entries[8])) return 13;
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        panel.scale = scale;
        auto at = [&](float x, float y) { return panel.hit(MAKELPARAM(panel.px(x), panel.px(y))); };
        panel.live = false;
        if (at(40,70) != Screen || at(290,70) != WindowTab || at(210,315) != Source) return 14;
        panel.live = true;
        if (at(40,70) != None || at(210,315) != None || at(125,420) != Action || at(88,369)!=None) return 15;
        panel.live=false;
        panel.click(at(220,369));
        if (!panel.uhd) return 17;
        panel.click(at(60,369));
        if (panel.uhd) return 18;
        panel.click(at(170,456));
        if (!panel.help) return 19;
        panel.key(VK_ESCAPE);
        if (panel.help) return 20;
    }
    panel.live = false;
    panel.selected() = {};
    if (panel.enabled()) return 16;
    DestroyWindow(panel.hwnd);
    return 0;
}

int RenderTrayPreview(const wchar_t* path, bool live, bool help) {
    DrawingSession session;
    Tray panel(GetModuleHandleW(nullptr));
    panel.scale = 2;
    panel.live = live;
    panel.uhd = live;
    panel.help = help;
    panel.started = GetTickCount64() - 48'000;
    panel.loadIcons();
    panel.screenChoice.name = L"Display 1";
    panel.screenChoice.resolution = L"2560 \u00D7 1440";
    panel.screenChoice.display = reinterpret_cast<HMONITOR>(1);
    panel.entries.resize(2);
    Bitmap bitmap(Width*2, Height*2, PixelFormat32bppRGB);
    panel.draw(bitmap);
    const CLSID png{0x557cf406, 0x1a04, 0x11d3, {0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
    return bitmap.Save(path, &png) == Ok ? 0 : 1;
}
#endif
