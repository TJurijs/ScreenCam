// Exercises the installed device through the Windows Camera Frame Server.
// Only this process's small color patch may be captured by this test.
#include "engine.h"
#include <roapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <cstdio>
#include <cmath>
#include <thread>
#include <future>
#include <string>

using Microsoft::WRL::ComPtr;
static COLORREF color;
constexpr UINT failureMessage = WM_APP + 33;
constexpr UINT snapMessage = WM_APP + 34;

#define CHECK(x) do { HRESULT _hr = (x); if (FAILED(_hr)) { \
    printf("0x%08lX at %s\n", _hr, #x); return _hr; } } while (0)

static LRESULT CALLBACK Paint(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == snapMessage) {
        // Change shape and color while the reader stays on the same camera.
        for (int step=1; step<=12; ++step) {
            SetWindowPos(window,HWND_BOTTOM,0,0,640-30*step,200+30*step,SWP_NOACTIVATE);
            if (step==12) color = w ? RGB(0,0,255) : RGB(255,0,0);
            RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);
            Sleep(8);
        }
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        HBRUSH brush = CreateSolidBrush(color);
        FillRect(dc, &ps.rcPaint, brush);
        DeleteObject(brush);
        EndPaint(window, &ps);
        return 0;
    }
    if (msg == failureMessage) printf("Capture error 0x%08X\n", (UINT)w);
    return DefWindowProcW(window, msg, w, l);
}

static HRESULT FindDevice(ComPtr<IMFActivate>& matching) {
    matching.Reset();
    ComPtr<IMFAttributes> attrs;
    CHECK(MFCreateAttributes(&attrs, 1));
    CHECK(attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID));
    IMFActivate** list = nullptr;
    UINT32 count = 0;
    CHECK(MFEnumDeviceSources(attrs.Get(), &list, &count));
    for (UINT i=0; i<count; ++i) {
        wchar_t name[256]{}, id[1024]{};
        if (SUCCEEDED(list[i]->GetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, name, 256, nullptr)) &&
            wcsncmp(name, L"ScreenCam ", 10)==0 && wcsstr(name, L"Windows Virtual Camera") &&
            SUCCEEDED(list[i]->GetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, id, 1024, nullptr)) &&
            !_wcsnicmp(id, L"\\\\?\\swd#", 8)) {
            matching = list[i];
        }
        list[i]->Release();
    }
    CoTaskMemFree(list);
    return S_OK;
}

static HRESULT CheckOutput(IMFMediaSource* source, HWND window, bool blue, bool uhd) {
    ComPtr<IMFSourceReader> reader;
    CHECK(MFCreateSourceReaderFromMediaSource(source, nullptr, &reader));
    const DWORD stream = MF_SOURCE_READER_FIRST_VIDEO_STREAM;
    bool selected = false;
    const UINT w=uhd ? 3840 : 1920, h=uhd ? 2160 : 1080;
    const UINT rate=uhd ? 30 : 60;
    for (DWORD i=0; i<128; ++i) {
        ComPtr<IMFMediaType> type;
        if (FAILED(reader->GetNativeMediaType(stream, i, &type))) break;
        GUID subtype{};
        UINT32 width=0, height=0, fps=0, scale=0;
        type->GetGUID(MF_MT_SUBTYPE, &subtype);
        MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height);
        MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &fps, &scale);
        printf("Mode %ux%u %u/%u %08lX\n", width, height, fps, scale, subtype.Data1);
        if (width==w && height==h && fps==rate*scale && subtype==MFVideoFormat_NV12) {
            CHECK(reader->SetCurrentMediaType(stream, nullptr, type.Get()));
            selected = true;
            break;
        }
    }
    if (!selected) return MF_E_INVALIDMEDIATYPE;
    int good = 0;
    ULONGLONG start = 0;
    bool snapped = false;
    for (unsigned i=0; i<240; ++i) {
        ComPtr<IMFSample> sample;
        DWORD flags = 0;
        CHECK(reader->ReadSample(stream, 0, nullptr, &flags, nullptr, &sample));
        if (flags & MF_SOURCE_READERF_ERROR) return E_FAIL;
        if (!sample) continue;
        ComPtr<IMFMediaBuffer> buffer;
        CHECK(sample->ConvertToContiguousBuffer(&buffer));
        BYTE* data = nullptr;
        DWORD bytes = 0;
        CHECK(buffer->Lock(&data,nullptr,&bytes));
        if (bytes < w*h*3/2) {buffer->Unlock(); return MF_E_BUFFERTOOSMALL;}
        int y = data[h/2*w+w/2], u = data[h*5/4*w+w/2], v = data[h*5/4*w+w/2+1];
        int side = data[h/2*w+32], top = data[32*w+w/2];
        CHECK(buffer->Unlock());
        if (i%30==0 || good==1) printf("Frame %u: YUV %d %d %d\n", i, y,u,v);
        if (abs(y-(blue?32:63))>5 || abs(u-(blue?240:102))>5 || abs(v-(blue?118:240))>5) {
            good = 0;
            continue;
        }
        if (snapped) {
            if (abs(side-16)>5 || abs(top-y)>5) continue;
            puts("Verified new color and aspect ratio on the same camera after snap");
            return S_OK;
        }
        if (++good==1) start = GetTickCount64();
        if (good==61) {
            printf("Verified %s for 61 frames at %.1f fps\n", blue?"blue":"red", 60000./(GetTickCount64()-start));
            snapped = true;
            blue = !blue;
            if (!PostMessageW(window,snapMessage,blue,0)) return HRESULT_FROM_WIN32(GetLastError());
        }
    }
    return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
}

static HRESULT CheckDevice(HWND window,bool blue,bool uhd) {
    ComPtr<IMFActivate> device;
    for (int i=0; i<30 && !device; ++i) {
        CHECK(FindDevice(device));
        if (!device) Sleep(100);
    }
    if (!device) return HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED);
    puts("ScreenCam enumerated, opening source");
    ComPtr<IMFMediaSource> source;
    CHECK(device->ActivateObject(IID_PPV_ARGS(&source)));
    auto hr = CheckOutput(source.Get(),window,blue,uhd);
    device->ShutdownObject();
    return hr;
}

static HRESULT Run(HWND window) {
    Engine engine;
    ComPtr<IMFActivate> existing;
    CHECK(FindDevice(existing));
    if (existing) return HRESULT_FROM_WIN32(ERROR_BUSY);
    for (int i=0; i<3; ++i) {
        color = i==1 ? RGB(0,0,255) : RGB(255,0,0);
        SetWindowPos(window,HWND_BOTTOM,24,24,320,180,SWP_NOACTIVATE);
        InvalidateRect(window, nullptr, TRUE);
        UpdateWindow(window);
        printf("Starting session %d\n",i+1);
        CHECK(engine.Start(window, nullptr, window, failureMessage,i==1));
        auto test = std::async(std::launch::async, [window,i]() -> HRESULT {
            CHECK(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
            HRESULT hr = CheckDevice(window,i==1,i==1);
            CoUninitialize();
            return hr;
        });
        auto deadline = GetTickCount64()+20000;
        while (test.wait_for(std::chrono::milliseconds(5))!=std::future_status::ready) {
            MSG msg{};
            while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (GetTickCount64()>deadline) {
                puts("Timed out receiving camera samples");
                ExitProcess(3);
            }
        }
        HRESULT hr = test.get();
        engine.Stop();
        for (int j=0; j<30; ++j) {
            CHECK(FindDevice(existing));
            if (!existing) break;
            Sleep(100);
        }
        if (existing) return E_UNEXPECTED;
        puts("Camera removed");
        CHECK(hr);
    }
    return S_OK;
}

int main() {
    setvbuf(stdout,nullptr,_IONBF,0);
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED)) || FAILED(MFStartup(MF_VERSION))) return 1;
    WNDCLASSW cls{};
    cls.hInstance=GetModuleHandleW(nullptr);
    cls.lpfnWndProc=Paint;
    cls.lpszClassName=L"ScreenCamColorSample";
    RegisterClassW(&cls);
    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE, cls.lpszClassName, L"ScreenCam test",
        WS_POPUP|WS_VISIBLE, 24, 24, 320, 180, nullptr, nullptr, cls.hInstance, nullptr);
    HRESULT hr = window ? Run(window) : E_FAIL;
    if (window) DestroyWindow(window);
    MFShutdown();
    RoUninitialize();
    printf("System test 0x%08lX\n", hr);
    return FAILED(hr) ? 2 : 0;
}
