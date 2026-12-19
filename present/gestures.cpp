#include "gestures.h"
#include "controls.h"
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <gdiplus.h>
#include <cstring>

namespace present {
namespace {
using namespace Gdiplus;
constexpr wchar_t overlayClass[] = L"ScreenCam.LocalAnnotations.2";
constexpr UINT timerId=1, plainEsc=2, chordEsc=3;
int rounded(float n) { return static_cast<int>(std::lround(n)); }
bool down(int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; }
bool chord() { return down(VK_LCONTROL) && down(VK_LMENU) && !down(VK_RMENU); }

// Both the local layer and the camera use the same supersampled silhouette.
// Inset the gold fill so the dark outside tip starts exactly on the hotspot.
std::shared_ptr<const Raster> makeArrow() {
    constexpr int scale=4, side=arrowExtent*scale;
    auto arrow=std::make_shared<Raster>();
    arrow->width=arrow->height=side;
    arrow->premultiplied.resize(side*side);
    Bitmap bitmap(side,side,side*4,PixelFormat32bppPARGB,
                  reinterpret_cast<BYTE*>(arrow->premultiplied.data()));
    Graphics g(&bitmap);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.ScaleTransform(scale,scale);
    const PointF outer[]={{0,0},{30,23},{18,23},{25,36},{16,40},{10,26},{2,35}};
    const PointF inner[]={{2.3f,4.3f},{24,21},{14.7f,21},{22.2f,35},{17,37.3f},
                          {10.6f,22.3f},{3.7f,30}};
    SolidBrush rim(Color(255,24,27,34)), gold(Color(255,255,217,64));
    g.FillPolygon(&rim,outer,7);
    g.FillPolygon(&gold,inner,7);
    return arrow;
}

// The desktop overlays receive no pointer input and never take focus.
// Only show them if Windows accepts the capture exclusion flag.
class Layer {
    HDC dc = nullptr;
    HBITMAP buffer = nullptr;
    HGDIOBJ old = nullptr;
    int w=0,h=0;
    void release() {
        if (old) SelectObject(dc,old);
        if (buffer) DeleteObject(buffer);
        if (dc) DeleteDC(dc);
        dc=nullptr; buffer=nullptr; old=nullptr; pixels=nullptr;
        w=h=0;
    }
public:
    HWND hwnd=nullptr;
    DWORD* pixels=nullptr;
    ~Layer() {
        if (hwnd) DestroyWindow(hwnd);
        release();
    }
    HRESULT create(void* owner) {
        hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
            WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, overlayClass, L"", WS_POPUP,
            0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),owner);
        if (!hwnd) return HRESULT_FROM_WIN32(GetLastError());
        if (!SetWindowDisplayAffinity(hwnd,WDA_EXCLUDEFROMCAPTURE)) return E_ACCESSDENIED;
        return S_OK;
    }
    void hide(bool drop=false) {
        if (IsWindowVisible(hwnd)) ShowWindow(hwnd,SW_HIDE);
        if (drop) release();
    }
    bool prepare(int width, int height) {
        if (w != width || h != height) {
            release();
            if (width<1 || height<1 || UINT64(width)*height > 40'000'000) return false;
            BITMAPINFO b{};
            b.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            b.bmiHeader.biWidth = width;
            b.bmiHeader.biHeight = -height;
            b.bmiHeader.biPlanes = 1;
            b.bmiHeader.biBitCount = 32;
            dc = CreateCompatibleDC(nullptr);
            if (!dc) return false;
            buffer = CreateDIBSection(dc,&b,DIB_RGB_COLORS,reinterpret_cast<void**>(&pixels),nullptr,0);
            if (!buffer) {release(); return false;}
            old = SelectObject(dc,buffer);
            w=width; h=height;
        }
        std::memset(pixels,0,size_t(w)*h*4);
        return true;
    }
    void show(int left, int top) {
        POINT p{left,top}, zero{};
        SIZE size{w,h};
        BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        if (UpdateLayeredWindow(hwnd,nullptr,&p,&size,dc,&zero,0,&blend,ULW_ALPHA) &&
            !IsWindowVisible(hwnd)) ShowWindow(hwnd,SW_SHOWNOACTIVATE);
    }
    void arrow(POINT tip, const Raster& image, float dpi) {
        int side=rounded(arrowExtent*dpi);
        if (w!=side) {
            if (!prepare(side,side)) return;
            Bitmap src(image.width,image.height,image.width*4,PixelFormat32bppPARGB,
                       reinterpret_cast<BYTE*>(const_cast<DWORD*>(image.premultiplied.data())));
            Bitmap dst(w,h,w*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(pixels));
            Graphics g(&dst);
            g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            g.DrawImage(&src,0,0,w,h);
        }
        show(tip.x,tip.y);
    }
    void ripple(int x, int y, float radius, float dpi, float opacity) {
        int side=2*int(std::ceil(radius + 6*dpi));
        if (!prepare(side,side)) return;
        {
            Bitmap surface(w,h,w*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(pixels));
            Graphics g(&surface);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            const float edge=side*.5f-radius;
            RectF area{edge,edge,radius*2,radius*2};
            Pen outline(Color(BYTE(170*opacity),16,26,25),8.f*dpi);
            Pen color(Color(BYTE(255*opacity),87,255,210),5.6f*dpi);
            g.DrawEllipse(&outline,area);
            g.DrawEllipse(&color,area);
        }
        show(x-side/2,y-side/2);
    }
};

void paintInk(Controls& c) {
    c.inkChanged = false;
    if (c.strokes.empty()) { c.state.ink.reset(); return; }
    // Rasterize once per changed stroke. Keep the CPU layer bounded even on
    // large monitors. The exact same bitmap goes to the GPU and local pen.
    float scale = std::min({1.f,2560.f/c.width,1600.f/c.height});
    int w = std::max(1, rounded(c.width*scale)), h = std::max(1,rounded(c.height*scale));
    auto ink = std::make_shared<Raster>();
    ink->width=w; ink->height=h;
    ink->premultiplied.resize(size_t(w)*h);
    {
        Bitmap surface(w,h,w*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(ink->premultiplied.data()));
        Graphics g(&surface);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        const float thickness=std::max(2.f,4*c.state.dpi*scale);
        Pen shadow(Color(170,38,19,17),thickness+2*scale);
        Pen color(Color(255,255,89,75),thickness);
        for (auto pen : {&shadow,&color}) {
            pen->SetLineCap(LineCapRound,LineCapRound,DashCapRound);
            pen->SetLineJoin(LineJoinRound);
        }
        std::vector<PointF> path;
        for (const auto& stroke : c.strokes) {
            if (stroke.size()<2) continue;
            path.clear();
            for (auto p : stroke) path.emplace_back(p.x*w,p.y*h);
            g.DrawLines(&shadow,path.data(),int(path.size()));
            g.DrawLines(&color,path.data(),int(path.size()));
        }
    }
    c.state.ink=std::move(ink);
}
} // namespace

struct Gestures::Active {
    static inline thread_local Active* instance = nullptr;
    HWND source, panel;
    HMONITOR display;
    Scene& scene;
    HHOOK mouse=nullptr;
    Layer canvas, spot, pulse;
    Controls control;
    RECT rect{};
    bool zoomKeys=false, plainKey=false, chordKey=false, escapeDown=false;
    bool valid=false, redraw=true, lastVisible=false;
    Point prevPointer{-1,-1};
    Active(HWND window,HMONITOR monitor,HWND tray,Scene& shared)
        : source(window),panel(tray),display(monitor),scene(shared) {}

    static LRESULT CALLBACK route(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
        auto self = reinterpret_cast<Active*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if (msg==WM_NCCREATE) {
            self=static_cast<Active*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if (self && msg==WM_TIMER && w==timerId) {
            try { self->tick(); }
            catch (...) { self->control.clear(); self->canvas.hide(true); }
            return 0;
        }
        if (self && msg==WM_HOTKEY && (w==plainEsc || w==chordEsc)) {
            self->control.reset();
            self->redraw=true;
            self->keys(false);
            return 0;
        }
        if (msg==WM_NCHITTEST) return HTTRANSPARENT;
        return DefWindowProcW(hwnd,msg,w,l);
    }

    HRESULT open() {
        if (instance || !scene.changed()) return E_UNEXPECTED;
        WNDCLASSW cls{};
        cls.lpfnWndProc=route;
        cls.hInstance=GetModuleHandleW(nullptr);
        cls.lpszClassName=overlayClass;
        if (!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)
            return HRESULT_FROM_WIN32(GetLastError());
        for (auto layer : {&canvas,&spot,&pulse}) {
            HRESULT hr=layer->create(this);
            if (FAILED(hr)) return hr;
        }
        control.pointer=makeArrow();
        geometry();
        if (!SetTimer(canvas.hwnd,timerId,16,nullptr)) return E_FAIL;
        mouse=SetWindowsHookExW(WH_MOUSE_LL,intercept,cls.hInstance,0);
        if (!mouse) return HRESULT_FROM_WIN32(GetLastError());
        instance=this;
        return S_OK;
    }
    ~Active() {
        if (instance==this) instance=nullptr;
        if (mouse) UnhookWindowsHookEx(mouse);
        if (canvas.hwnd) KillTimer(canvas.hwnd,timerId);
        keys(false);
        scene.update({});
    }

    void keys(bool on) {
        if (zoomKeys==on) return;
        zoomKeys=on;
        if (on) {
            escapeDown=down(VK_ESCAPE);
            plainKey=RegisterHotKey(canvas.hwnd,plainEsc,MOD_NOREPEAT,VK_ESCAPE)!=0;
            chordKey=RegisterHotKey(canvas.hwnd,chordEsc,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,VK_ESCAPE)!=0;
        } else {
            if (plainKey) UnregisterHotKey(canvas.hwnd,plainEsc);
            if (chordKey) UnregisterHotKey(canvas.hwnd,chordEsc);
            plainKey=chordKey=false;
        }
    }
    void geometry() {
        RECT next{};
        if (source) {
            if (!IsWindowVisible(source) || IsIconic(source)) {valid=false; return;}
            if (FAILED(DwmGetWindowAttribute(source,DWMWA_EXTENDED_FRAME_BOUNDS,&next,sizeof(next))) &&
                !GetWindowRect(source,&next)) {valid=false; return;}
        } else {
            MONITORINFO info{sizeof(info)};
            if (!GetMonitorInfoW(display,&info)) {valid=false; return;}
            next=info.rcMonitor;
        }
        valid=!IsRectEmpty(&next);
        if (!valid || EqualRect(&next,&rect)) return;
        rect=next;
        control.width=rect.right-rect.left;
        control.height=rect.bottom-rect.top;
        UINT x=96,y=96;
        if (source) x=GetDpiForWindow(source);
        else GetDpiForMonitor(display,MDT_EFFECTIVE_DPI,&x,&y);
        control.state.dpi=std::max(1.f,x/96.f);
        if (!control.strokes.empty()) control.inkChanged=true;
        prevPointer={-1,-1};
        redraw=true;
    }
    Point relative(POINT pt) const {
        return {float(pt.x-rect.left)/control.width,float(pt.y-rect.top)/control.height};
    }
    bool over(POINT pt) const {
        if (!valid || !PtInRect(&rect,pt)) return false;
        HWND at=GetAncestor(WindowFromPoint(pt),GA_ROOT);
        if (source) return at==source;
        return at!=panel;
    }

    // Only the mouse actions in the selected source are consumed. Modifier
    // state is queried directly, without recording or intercepting typing.
    static LRESULT CALLBACK intercept(int code,WPARAM message,LPARAM l) {
        Active* self=instance;
        if (code==HC_ACTION && self) {
            auto& ctrl=self->control;
            if (message==WM_MOUSEMOVE && !ctrl.left)
                return CallNextHookEx(nullptr,code,message,l);
            const auto& data=*reinterpret_cast<const MSLLHOOKSTRUCT*>(l);
            bool held=chord();
            if (held && message!=WM_MOUSEMOVE) self->geometry();
            bool active=held && self->over(data.pt);
            if (active || ctrl.left || ctrl.right) {
                try {
                    bool eat=ctrl.handle(UINT(message),active,self->relative(data.pt),
                                       short(HIWORD(data.mouseData)),GetTickCount64());
                    if (message==WM_MOUSEWHEEL && active)
                        self->keys(ctrl.target.span<1);
                    if (eat) return 1;
                } catch (...) { ctrl.clear(); }
            }
        }
        return CallNextHookEx(nullptr,code,message,l);
    }

    void localFrame() {
        auto& s=control.state;
        int w=control.width,h=control.height;
        if (!s.ink && s.crop.span==1) {canvas.hide(true);return;}
        if (!canvas.prepare(w,h)) {canvas.hide(true);return;}
        {
            Bitmap bitmap(w,h,w*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(canvas.pixels));
            Graphics g(&bitmap);
            if (s.ink) {
                int iw=s.ink->width,ih=s.ink->height;
                Bitmap ink(iw,ih,iw*4,PixelFormat32bppPARGB,
                           reinterpret_cast<BYTE*>(const_cast<DWORD*>(s.ink->premultiplied.data())));
                g.DrawImage(&ink,0,0,w,h);
            }
            if (s.crop.span<1) {
                float d=s.dpi;
                RectF visible{s.crop.x*w+2*d,s.crop.y*h+2*d,
                              std::max(1.f,s.crop.span*w-4*d),std::max(1.f,s.crop.span*h-4*d)};
                Pen shadow(Color(210,14,40,37),4*d);
                Pen line(Color(255,110,250,208),2*d);
                g.DrawRectangle(&shadow,visible);
                g.DrawRectangle(&line,visible);
            }
        }
        canvas.show(rect.left,rect.top);
    }

    void tick() {
        auto& s=control.state;
        ULONGLONG now=GetTickCount64();
        POINT cursor{};
        bool held=chord();
        if (held || control.left || s.crop.span<1 || s.ink || control.inkChanged || s.ripple>=0)
            geometry();
        bool lit=held && GetCursorPos(&cursor) && over(cursor);
        control.highlight(lit,relative(cursor));
        if (zoomKeys && (!plainKey || !chordKey)) {
            bool escape=down(VK_ESCAPE);
            if (escape && !escapeDown && !(held?chordKey:plainKey)) {
                control.reset();
                redraw=true;
                keys(false);
            }
            escapeDown=escape;
        }
        View previous=s.crop;
        control.advance(now);
        HWND foreground=GetForegroundWindow();
#ifdef SCREENCAM_TEST
        // Simulate presenting the test window without taking focus away
        // from the user's current app.
        foreground=source;
#endif
        bool show=valid && (!source || lit || foreground==source || foreground==panel);
        if (control.inkChanged) {paintInk(control);redraw=true;}
        if (s.crop!=previous || lastVisible!=show) redraw=true;
        lastVisible=show;
        if (redraw) {
            if (show) localFrame();
            else canvas.hide();
            redraw=false;
        }
        if (lit && s.cursor!=prevPointer) spot.arrow(cursor,*s.arrow,s.dpi);
        if (!lit) spot.hide();
        prevPointer=lit ? s.cursor : Point{-1,-1};
        if (show && s.ripple>=0)
            pulse.ripple(rect.left+rounded(s.click.x*control.width),rect.top+rounded(s.click.y*control.height),
                         (9+43*s.ripple)*s.dpi,s.dpi,1-s.ripple);
        else pulse.hide();
        scene.update(s);
    }
};

Gestures::Gestures()=default;
Gestures::~Gestures()=default;
HRESULT Gestures::start(HWND window,HMONITOR display,HWND panel) {
    if (active_) return HRESULT_FROM_WIN32(ERROR_BUSY);
    try {
        auto session=std::make_unique<Active>(window,display,panel,scene);
        HRESULT hr=session->open();
        if (SUCCEEDED(hr)) active_=std::move(session);
        return hr;
    } catch (...) {return E_OUTOFMEMORY;}
}
void Gestures::stop() { active_.reset(); }
#ifdef SCREENCAM_TEST
bool Gestures::testAction(UINT msg, float x, float y, int delta) {
    auto& a = *active_;
    if (msg==WM_SETCURSOR) {
        a.control.highlight(true,{x,y});
        auto& s=a.control.state;
        POINT tip{a.rect.left+rounded(x*a.control.width),a.rect.top+rounded(y*a.control.height)};
        a.spot.arrow(tip,*s.arrow,s.dpi);
        scene.update(s);
        RECT bounds{};
        return IsWindowVisible(a.spot.hwnd) && GetWindowRect(a.spot.hwnd,&bounds)
            && bounds.left==tip.x && bounds.top==tip.y;
    }
    if (msg==WM_HOTKEY) {
        if (!a.zoomKeys || !a.plainKey) return false;
        SendMessageW(a.canvas.hwnd,WM_HOTKEY,plainEsc,0);
        return !a.zoomKeys && !a.plainKey;
    }
    if (msg==WM_NCHITTEST) {
        DWORD affinity=0;
        return IsWindowVisible(a.canvas.hwnd) && GetWindowDisplayAffinity(a.canvas.hwnd,&affinity)
               && affinity==WDA_EXCLUDEFROMCAPTURE;
    }
    bool consumed=a.control.handle(msg,true,{x,y},delta,GetTickCount64());
    if (msg==WM_MOUSEWHEEL) a.keys(a.control.target.span<1);
    a.tick();
    return consumed;
}
#endif
} // namespace present
