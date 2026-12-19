#pragma once
#include <windows.h>
#include <memory>
namespace present { class Scene; }

class Engine {
public:
    Engine();
    ~Engine();
    HRESULT Start(HWND window, HMONITOR display, HWND notify, UINT failureMessage,
                  bool uhd = false, present::Scene* scene = nullptr);
    void Stop();
private:
    struct Session;
    std::unique_ptr<Session> session_;
};
