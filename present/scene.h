#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <vector>

// Source-normalized coordinates keep ink, camera crop, and local outline
// aligned as a window moves between monitors or changes size.
namespace present {
struct Point {
    float x = 0, y = 0;
    bool operator==(const Point&) const = default;
};
struct View {
    float x = 0, y = 0, span = 1;
    bool operator==(const View&) const = default;

    View wheel(Point anchor, int delta) const {
        float next = std::clamp(span * std::pow(1.25f, -float(delta) / WHEEL_DELTA),
                                1.f / 6.f, 1.f);
        if (next > .9999f) return {};
        return {std::clamp(anchor.x - next * .5f, 0.f, 1.f - next),
                std::clamp(anchor.y - next * .5f, 0.f, 1.f - next), next};
    }
    View toward(View other, float t) const {
        if (t >= 1.f) return other;
        t = 1 - (1-t)*(1-t)*(1-t);
        return {x+(other.x-x)*t, y+(other.y-y)*t, span+(other.span-span)*t};
    }
};
inline constexpr int arrowExtent = 40; // DIPs, with the click point at (0,0).
struct Raster {
    UINT width, height;
    std::vector<DWORD> premultiplied;
};
struct State {
    View crop{};
    Point cursor{}, click{};
    float ripple = -1;   // Lifetime from 0 to 1, negative when inactive.
    float dpi = 1;
    std::shared_ptr<const Raster> ink, arrow;
    bool operator==(const State&) const = default;
};
class Scene {
    std::mutex guard_;
    State state_;
    HANDLE event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
public:
    ~Scene() { if (event_) CloseHandle(event_); }
    HANDLE changed() const { return event_; }
    void update(const State& next) {
        std::lock_guard lock(guard_);
        if (state_ == next) return;
        state_ = next;
        SetEvent(event_);
    }
    State read() {
        std::lock_guard lock(guard_);
        return state_;
    }
};
} // namespace present
