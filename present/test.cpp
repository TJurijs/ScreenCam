// Everything here is generated in-process. No desktop capture, real camera,
// simulated keystrokes or synthetic input into another application.
#include "controls.h"
#include "gestures.h"
#include "../capture/capture.h"
#include "../shared/frames.h"
#include <gdiplus.h>
#include <roapi.h>
#include <cstdio>

#define VERIFY(x) do {if (!(x)) {printf("Failed line %d: %s\n",__LINE__,#x);return false;}} while(0)
namespace {
constexpr UINT Failed=WM_APP+10;
bool failure=false;
LRESULT CALLBACK paint(HWND window,UINT message,WPARAM w,LPARAM l) {
    if (message==WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc=BeginPaint(window,&ps);
        RECT left{0,0,320,360},right{320,0,640,360};
        FillRect(dc,&left,(HBRUSH)GetStockObject(BLACK_BRUSH));
        FillRect(dc,&right,(HBRUSH)GetStockObject(WHITE_BRUSH));
        EndPaint(window,&ps);
        return 0;
    }
    if (message==Failed) {failure=true;printf("Capture error %08lX\n",DWORD(w));}
    return DefWindowProcW(window,message,w,l);
}

template<typename F>
bool until(F check, DWORD ms=3000) {
    auto deadline=GetTickCount64()+ms;
    do {
        MSG msg{};
        while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (failure) return false;
        if (check()) return true;
        MsgWaitForMultipleObjects(0,nullptr,FALSE,8,QS_ALLINPUT);
    } while (GetTickCount64()<deadline);
    return false;
}
bool logic() {
    present::Controls c;
    c.width=640;c.height=360;
    VERIFY(!c.handle(WM_LBUTTONDOWN,false,{.3f,.3f},0,12));
    VERIFY(!c.left);
    c.pointer=std::make_shared<present::Raster>();
    c.highlight(true,{.25f,.2f});
    VERIFY(c.state.arrow && c.state.cursor.x==.25f);
    VERIFY(c.handle(WM_MOUSEWHEEL,true,{1,0},WHEEL_DELTA*20,20));
    c.advance(200);
    VERIFY(c.state.crop.span>=1.f/6 && c.state.crop.y==0);
    VERIFY(c.state.crop.x+c.state.crop.span<=1);
    auto hold=c.state.crop;
    c.highlight(false,{});
    c.advance(700);
    VERIFY(!c.state.arrow && c.state.crop==hold);
    VERIFY(c.handle(WM_LBUTTONDOWN,true,{.9f,.1f},0,701));
    VERIFY(c.handle(WM_LBUTTONUP,true,{.9f,.1f},0,702));
    VERIFY(c.state.ripple==0 && !c.inkChanged);
    c.advance(1300);
    VERIFY(c.state.ripple<0);
    VERIFY(c.handle(WM_LBUTTONDOWN,true,{.86f,.1f},0,1301));
    c.handle(WM_MOUSEMOVE,true,{.92f,.1f},0,1302);
    VERIFY(c.handle(WM_LBUTTONUP,false,{.92f,.1f},0,1303));
    VERIFY(c.inkChanged && c.state.ripple<0 && !c.left);
    c.reset();
    VERIFY(c.state.crop.span==1 && c.strokes.size()==1);
    VERIFY(c.handle(WM_RBUTTONDOWN,true,{},0,1310));
    VERIFY(c.handle(WM_RBUTTONUP,false,{},0,1311));
    VERIFY(c.strokes.empty());
    return true;
}

bool run(HWND wnd,bool uhd) {
    present::Gestures gestures;
    GUID key{};
    VERIFY(SUCCEEDED(CoCreateGuid(&key)));
    FrameWriter writer;
    VERIFY(SUCCEEDED(writer.Open(key,uhd)));
    FrameReader reader;
    reader.SetChannel(key,uhd);
    auto profile=writer.profile();
    UINT w=profile.width,h=profile.height;
    std::vector<BYTE> pixels(profile.bytes());
    ScreenCapture capture;
    VERIFY(SUCCEEDED(capture.Start(wnd,nullptr,writer,wnd,Failed,&gestures.scene)));
    HRESULT hr=gestures.start(wnd,nullptr,wnd);
    printf("%u x %u, overlays 0x%08lX\n",w,h,hr);
    VERIFY(SUCCEEDED(hr));
    auto frame=[&]{return reader.Read(pixels.data(),w,w,h);};
    auto y=[&](UINT x){return pixels[h/2*w+x];};
    VERIFY(until([&]{return frame() && y(w/4)<24 && y(w*3/4)>230;}));
    VERIFY(gestures.testAction(WM_MOUSEWHEEL,.25f,.5f,4*WHEEL_DELTA));
    VERIFY(until([&]{return frame() && gestures.scene.read().crop.span<.41f && y(w*3/4)<24;}));
    VERIFY(gestures.testAction(WM_NCHITTEST,0,0));
    // The local-only border sits inside the zoomed rectangle.
    VERIFY(y(w/128)<24 && y(w-w/128)<24);
    VERIFY(gestures.testAction(WM_LBUTTONDOWN,.19f,.5f));
    gestures.testAction(WM_MOUSEMOVE,.30f,.5f);
    VERIFY(gestures.testAction(WM_LBUTTONUP,.30f,.5f));
    auto ink=gestures.scene.read().ink;
    VERIFY(ink);
    auto view=gestures.scene.read().crop;
    printf("Ink %ux%u center %08lX view %.3f,%.3f x%.3f\n",ink->width,ink->height,
       ink->premultiplied[ink->width*(ink->height/2)+ink->width/4],view.x,view.y,view.span);
    if (!until([&]{return frame() && y(w/2)>75 && y(w/2)<185;})) {
        printf("Failed to see ink. Output Y %d, max Y %d\n",y(w/2),
               int(*std::max_element(pixels.begin(),pixels.begin()+w*h)));
        return false;
    }
    VERIFY(gestures.testAction(WM_HOTKEY,0,0));
    VERIFY(until([&]{return frame() && y(w/4)>75 && y(w*3/4)>230;}));
    VERIFY(gestures.testAction(WM_RBUTTONDOWN,.25f,.5f));
    VERIFY(gestures.testAction(WM_RBUTTONUP,.25f,.5f));
    VERIFY(until([&]{return frame() && y(w/4)<24;}));
    VERIFY(gestures.testAction(WM_LBUTTONDOWN,.25f,.5f));
    VERIFY(gestures.testAction(WM_LBUTTONUP,.25f,.5f));
    VERIFY(until([&]{return frame() && *std::max_element(
            pixels.begin()+h/2*w+w/4, pixels.begin()+h/2*w+2*w/5)>85;},480));
    VERIFY(until([&]{return gestures.scene.read().ripple<0;}));
    VERIFY(gestures.testAction(WM_SETCURSOR,.25f,.5f));
    auto pointer=gestures.scene.read();
    VERIFY(pointer.arrow && pointer.cursor==pointer.click);
    gestures.stop();
    // Sample the arrow on the dark half of the source. Its tip must land
    // at the click, with no halo above or to the left, even inside a crop.
    auto arrowAt=[&](UINT x,UINT yPos) {
        auto pixel=[&](int dx,int dy){return pixels[(yPos+dy)*w+x+dx];};
        int d=int(h/1080);
        return frame() && pixel(-2*d,4*d)<24 && pixel(3*d,-2*d)<24 &&
               pixel(d,2*d)>26 && pixel(10*d,18*d)>150 && pixel(36*d,16*d)<24;
    };
    gestures.scene.update(pointer);
    VERIFY(until([&]{return arrowAt(w/4,h/2);}));
    pointer.crop={.0625f,.125f,.5f};
    gestures.scene.update(pointer);
    VERIFY(until([&]{return arrowAt(3*w/8,3*h/4);}));
    gestures.scene.update({});
    VERIFY(until([&]{return frame() && y(w*3/4)>230 &&
        pixels[(3*h/4+18*h/1080)*w+3*w/8+10*h/1080]<24;}));
    puts("Zoom, local frame, ink, Esc, clear, ripple and arrow hotspot passed");
    return true;
}
}

int main() {
    if (!logic()) return 1;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return 2;
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok) return 3;
    WNDCLASSW cls{};
    cls.hInstance=GetModuleHandleW(nullptr);
    cls.lpfnWndProc=paint;
    cls.lpszClassName=L"ScreenCamGesturesTest";
    RegisterClassW(&cls);
    HWND wnd=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,cls.lpszClassName,L"ScreenCam gesture check",WS_POPUP,
        20,20,640,360,nullptr,nullptr,cls.hInstance,nullptr);
    ShowWindow(wnd,SW_SHOWNOACTIVATE);
    UpdateWindow(wnd);
    bool ok=wnd && run(wnd,false) && run(wnd,true);
    DestroyWindow(wnd);
    Gdiplus::GdiplusShutdown(token);
    RoUninitialize();
    return ok ? 0 : 4;
}
