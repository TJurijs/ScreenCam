#pragma once

#include <windows.h>
#include <memory>

class FrameWriter;
namespace present { class Scene; }

// Start and Stop must be called on the same COM-initialized UI thread.
// The writer must remain open until Stop returns.
class ScreenCapture final {
public:
    ScreenCapture();
    ~ScreenCapture();
    ScreenCapture(const ScreenCapture&) = delete;
    ScreenCapture& operator=(const ScreenCapture&) = delete;

    // Choose exactly one source. On asynchronous failure the notification's
    // WPARAM is the HRESULT. Stop before releasing the notification window.
    HRESULT Start(HWND window, HMONITOR display, FrameWriter& writer,
                  HWND notify, UINT failureMessage, present::Scene* scene = nullptr);
    void Stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
