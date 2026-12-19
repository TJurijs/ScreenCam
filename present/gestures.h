#pragma once
#include "scene.h"

namespace present {
// Only one controller exists at a time, and only during a live share.
class Gestures {
    struct Active;
    std::unique_ptr<Active> active_;
public:
    Scene scene;
    Gestures();
    ~Gestures();
    HRESULT start(HWND window, HMONITOR display, HWND panel);
    void stop();
#ifdef SCREENCAM_TEST
    // Test harness drives the same state and timer without sending system input.
    bool testAction(UINT message, float x, float y, int delta = 0);
#endif
};
} // namespace present
