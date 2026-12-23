#pragma once
#include <windows.h>
namespace shoulder {
struct MouseDelta {
    long x{}, y{};
    POINT position{}, baseline{}, center{};
    bool valid{}, recentered{};
};
struct PhysicalMouse {
    HWND window{};
    bool center(POINT &point) {
        // ClientToScreen is DPI virtualized for an unaware thread. Keep the
        // conversion in physical pixels without changing the game's process
        // setting or leaving a different awareness context on its callback.
        auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        RECT rect{};
        bool ok = GetClientRect(window, &rect) && rect.right > rect.left && rect.bottom > rect.top;
        if (ok) {
            point = {(rect.right - rect.left) / 2, (rect.bottom - rect.top) / 2};
            ok = ClientToScreen(window, &point) != FALSE;
        }
        if (previous)
            SetThreadDpiAwarenessContext(previous);
        return ok;
    }
    bool position(POINT &point) { return GetPhysicalCursorPos(&point) != FALSE; }
    bool recenter(POINT point) { return SetPhysicalCursorPos(point.x, point.y) != FALSE; }
};
struct MouseLook {
    POINT baseline{}, center{};
    HWND window{};
    bool valid{};
    void reset() { valid = false; }
    template <class Mouse> MouseDelta sample(Mouse &mouse) {
        MouseDelta result;
        if (!mouse.center(result.center) || !mouse.position(result.position)) {
            reset();
            return result;
        }
        bool continuous = valid && window == mouse.window && center.x == result.center.x &&
                          center.y == result.center.y;
        auto after = result.position;
        if (after.x != result.center.x || after.y != result.center.y) {
            if (!mouse.recenter(result.center) || !mouse.position(after)) {
                reset();
                return result;
            }
            result.recentered = true;
        }
        if (continuous) {
            result.x = result.position.x - baseline.x;
            result.y = result.position.y - baseline.y;
        }
        // Windows can clamp or round a warp. The next sample is relative to
        // the observed position, never the requested center. A stationary
        // cursor therefore produces zero even when recentering is imperfect.
        baseline = after;
        center = result.center;
        window = mouse.window;
        valid = result.valid = true;
        result.baseline = baseline;
        return result;
    }
};
} // namespace shoulder
