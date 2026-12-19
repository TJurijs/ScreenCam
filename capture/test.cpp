// Native smoke test. Only the small, solid-color window created here is
// captured. This test never registers or starts a Windows camera device.
#include "capture.h"
#include "../shared/frames.h"
#include <winrt/base.h>
#include <chrono>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

std::atomic<bool> failNextResize{false};

namespace {
constexpr UINT kFailed = WM_APP + 10;
constexpr int kWidth = 1920;
constexpr int kHeight = 1080;
constexpr wchar_t kClass[] = L"CaptureColorTest";
COLORREF fill = RGB(255, 0, 0);
HRESULT failure = S_OK;

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == kFailed) {
        failure = static_cast<HRESULT>(wParam);
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        auto dc = BeginPaint(hwnd, &ps);
        auto brush = CreateSolidBrush(fill);
        FillRect(dc, &ps.rcPaint, brush);
        DeleteObject(brush);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

template<class Condition>
bool waitFor(Condition done) {
    auto start = GetTickCount64();
    do {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (done()) return true;
        if (FAILED(failure)) break;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 30, QS_ALLINPUT);
    } while (GetTickCount64() - start < 6000);
    return false;
}

bool checkFrame(FrameReader& reader, int targetY, int targetU, int targetV, bool narrow) {
    std::vector<BYTE> pixels(kWidth * kHeight * 3 / 2);
    int y = -1, u = -1, v = -1, side = -1, top = -1;
    bool good = waitFor([&] {
        if (!reader.Read(pixels.data(), kWidth, kWidth, kHeight)) return false;
        size_t mid = kWidth * (kHeight / 2) + kWidth / 2;
        size_t chroma = kWidth * (kHeight + kHeight / 4) + kWidth / 2;
        y = pixels[mid];
        u = pixels[chroma];
        v = pixels[chroma + 1];
        side = pixels[kWidth * (kHeight / 2) + 32];
        top = pixels[kWidth * 32 + kWidth / 2];
        return std::abs(y - targetY) <= 3 && std::abs(u - targetU) <= 3 &&
            std::abs(v - targetV) <= 3 && std::abs(side - (narrow ? 16 : targetY)) <= 3 &&
            std::abs(top - (narrow ? targetY : 16)) <= 3;
    });
    std::printf("Center NV12 %d/%d/%d, side %d, top %d. HRESULT 0x%08lX\n",
        y, u, v, side, top, failure);
    return good;
}

// Optional throughput check. Count distinct frames delivered through IPC
// while the test window fades from black to white over two seconds.
void measure(HWND window, FrameReader& reader) {
    std::vector<BYTE> pixels(kWidth * kHeight * 3 / 2);
    auto start = std::chrono::steady_clock::now();
    int previous = -1, changed = 0;
    winrt::handle timer{CreateWaitableTimerExW(nullptr, nullptr,
        CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)};
    winrt::check_bool(bool(timer));
    LARGE_INTEGER due{};
    due.QuadPart = -70'000;
    winrt::check_bool(SetWaitableTimer(timer.get(), &due, 7, nullptr, nullptr, FALSE));
    for (int step = 0; step < 256; ++step) {
        fill = RGB(step, step, step);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        GdiFlush();
        WaitForSingleObject(timer.get(), INFINITE);
        if (!reader.Read(pixels.data(), kWidth, kWidth, kHeight)) continue;
        int y = pixels[kWidth * (kHeight / 2) + kWidth / 2];
        if (previous != y) ++changed;
        previous = y;
    }
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("%d distinct 1080p frames in %.2fs (%.1f fps)\n", changed, seconds, changed / seconds);
}

// Mimic a snap animation with a burst of intermediate sizes followed by
// a static window. Only touch our own window, without sending any keys.
bool snap(HWND window, FrameReader& reader) {
    for (int pass = 0; pass < 10; ++pass) {
        bool narrow = pass % 2 == 0;
        for (int step = 1; step <= 16; ++step) {
            int t = narrow ? step : 16 - step;
            int w = 960 - 36*t, h = 300 + 29*t;
            if (!SetWindowPos(window, HWND_BOTTOM, (pass & 2) ? GetSystemMetrics(SM_CXSCREEN)-w : 0,
                              0, w, h, SWP_NOACTIVATE)) winrt::throw_last_error();
            if (step == 16) fill = narrow ? RGB(255,0,0) : RGB(0,0,255);
            RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            GdiFlush();
            Sleep(pass % 3 == 0 ? 8 : pass % 3 == 1 ? 3 : 12);
        }
        std::printf("Snap %d: ", pass + 1);
        if (!(narrow ? checkFrame(reader, 63, 102, 240, true)
                     : checkFrame(reader, 32, 240, 118, false))) return false;
    }
    return true;
}

int run(bool motion, bool resize) {
    WNDCLASSW cls{};
    cls.lpfnWndProc = WindowProc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = kClass;
    if (!RegisterClassW(&cls)) winrt::throw_last_error();
    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kClass, L"GPU capture test", WS_POPUP,
        24, 24, 240, 180, nullptr, nullptr, cls.hInstance, nullptr);
    if (!window) winrt::throw_last_error();
    ShowWindow(window, SW_SHOWNOACTIVATE);
    UpdateWindow(window);

    GUID channel{};
    winrt::check_hresult(CoCreateGuid(&channel));
    FrameWriter writer;
    winrt::check_hresult(writer.Open(channel));
    FrameReader reader;
    reader.SetChannel(channel);
    ScreenCapture capture;
    if (capture.Start(nullptr, nullptr, writer, window, kFailed) != E_INVALIDARG) return 1;
    winrt::check_hresult(capture.Start(window, nullptr, writer, window, kFailed));
    if (!checkFrame(reader, 63, 102, 240, true)) return 2;

    // Force the transient HRESULT once, then stress real resizes unaided.
    failNextResize = resize;
    fill = RGB(0, 0, 255);
    SetWindowPos(window, nullptr, 0, 0, 320, 100, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(window, nullptr, FALSE);
    UpdateWindow(window);
    if (!checkFrame(reader, 32, 240, 118, false)) return 3;
    if (motion) measure(window, reader);
    if (resize && (failNextResize || !snap(window, reader))) return 6;

    ShowWindow(window, SW_HIDE);
    bool hidden = waitFor([] { return failure == HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE); });
    capture.Stop();
    capture.Stop();
    DestroyWindow(window);
    return hidden ? 0 : 4;
}
} // namespace

int main(int argc, char** argv) {
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        int result = run(argc == 2 && std::strcmp(argv[1], "--motion") == 0,
                         argc == 2 && std::strcmp(argv[1], "--snap") == 0);
        winrt::uninit_apartment();
        std::printf("Capture test result %d\n", result);
        return result;
    } catch (const winrt::hresult_error& e) {
        std::fwprintf(stderr, L"Capture test failed: 0x%08lX %ls\n",
                      static_cast<HRESULT>(e.code()), e.message().c_str());
        return 5;
    }
}
