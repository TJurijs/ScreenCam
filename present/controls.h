#pragma once
#include "scene.h"

namespace present {
// Keep actions in source coordinates. Releasing the chord freezes the view,
// not the live picture. Annotations belong to this share only.
struct Controls {
    State state;
    std::shared_ptr<const Raster> pointer;
    View target{}, from{};
    ULONGLONG transition=0, pulse=0;
    bool left=false, right=false, dragging=false, inkChanged=false;
    Point pressed{};
    std::vector<std::vector<Point>> strokes;
    size_t count = 0;
    int width=1, height=1;

    void advance(ULONGLONG now) {
        if (state.crop != target)
            state.crop = from.toward(target, float(now-transition)/150.f);
        if (state.ripple >= 0)
            state.ripple = now-pulse >= 480 ? -1.f : float(now-pulse)/480.f;
    }
    void reset() {
        target = from = state.crop = {};
    }
    void highlight(bool on, Point at) {
        if (on) state.cursor = at;
        state.arrow = on ? pointer : nullptr;
    }
    void clear() {
        strokes.clear();
        count = 0;
        dragging = false;
        state.ink.reset();
        inkChanged = true;
    }
    float distance(Point a, Point b) const {
        return std::hypot((a.x-b.x)*width, (a.y-b.y)*height);
    }
    // Return true for a consumed mouse action. A corresponding button-up
    // stays consumed even if the cursor or the modifiers changed mid-drag.
    bool handle(UINT msg, bool enabled, Point p, int delta, ULONGLONG now) {
        if (msg == WM_RBUTTONUP && right) {
            right = false;
            return true;
        }
        if (msg == WM_LBUTTONUP && left) {
            if (enabled && !dragging && distance(pressed,p) < 4*state.dpi) {
                pulse = now;
                state.ripple = 0;
                state.click = p;
            }
            left = dragging = false;
            return true;
        }
        if (!enabled) return false;
        switch (msg) {
        case WM_MOUSEWHEEL:
            if (delta) {
                advance(now);
                transition = now;
                from = state.crop;
                target = target.wheel(p,delta);
            }
            return true;
        case WM_LBUTTONDOWN:
            left = true;
            dragging = false;
            pressed = p;
            return true;
        case WM_RBUTTONDOWN:
            right = true;
            clear();
            return true;
        case WM_MOUSEMOVE:
            if (!left || right) return false;
            if (count >= 32768) return false;
            if (!dragging && distance(pressed,p) >= 4*state.dpi) {
                strokes.push_back({pressed});
                ++count;
                dragging = true;
            }
            if (dragging && distance(strokes.back().back(),p) >= 1.25f*state.dpi) {
                strokes.back().push_back(p);
                ++count;
                inkChanged = true;
            }
            // Let the OS move the real pointer. The application never got
            // the button-down and can't accidentally select the text.
            return false;
        default: return false;
        }
    }
};
} // namespace present
