#include "engine.h"
#include "../tray/tray.h"
#include <roapi.h>
#include <cwchar>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR args, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE singleton = CreateMutexW(nullptr, FALSE, L"Local\\ScreenCam.Tray.34ADCB99");
    if (!singleton) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        UINT show = RegisterWindowMessageW(L"ScreenCam.ShowPanel.1");
        if (show) PostMessageW(HWND_BROADCAST, show, 0, 0);
        CloseHandle(singleton);
        return 0;
    }
    HRESULT hr = RoInitialize(RO_INIT_SINGLETHREADED);
    if (FAILED(hr)) {
        CloseHandle(singleton);
        return 2;
    }
    int result = RunTray(instance, _wcsicmp(args, L"--tray") != 0);
    RoUninitialize();
    CloseHandle(singleton);
    return result;
}
