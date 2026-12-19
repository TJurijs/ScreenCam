#pragma once
#include <windows.h>
#include <memory>

class Engine {
public:
    Engine();
    ~Engine();
    HRESULT Start(HWND window, HMONITOR display, HWND notify, UINT failureMessage);
    void Stop();
private:
    struct Session;
    std::unique_ptr<Session> session_;
};
