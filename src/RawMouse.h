#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>
namespace shoulder {
struct RawMouseDelta { long x{}, y{}; unsigned packets{}; };
class RawMouseBuffer {
    std::mutex mutex;
    bool active{};
    int64_t x{}, y{};
    unsigned packets{};
    std::unordered_map<HANDLE, POINT> absolute;
public:
    void activate(bool value) {
        std::lock_guard<std::mutex> lock(mutex);
        if (active != value || !value) {
            x = y = packets = 0;
            absolute.clear();
        }
        active = value;
    }
    void push(HANDLE device, const RAWMOUSE &mouse, RECT desktop) {
        std::lock_guard<std::mutex> lock(mutex);
        if (!active)
            return;
        long dx = mouse.lLastX, dy = mouse.lLastY;
        if (mouse.usFlags & MOUSE_MOVE_ABSOLUTE) {
            if (dx < 0 || dx > 65535 || dy < 0 || dy > 65535 || desktop.right <= desktop.left || desktop.bottom <= desktop.top)
                return;
            POINT point{desktop.left + long(int64_t(dx) * (desktop.right - desktop.left - 1) / 65535),
                        desktop.top + long(int64_t(dy) * (desktop.bottom - desktop.top - 1) / 65535)};
            auto previous = absolute.find(device);
            if (previous == absolute.end()) {
                if (absolute.size() < 128)
                    absolute[device] = point;
                return;
            }
            dx = point.x - previous->second.x;
            dy = point.y - previous->second.y;
            previous->second = point;
        }
        x += dx;
        y += dy;
        ++packets;
    }
    RawMouseDelta consume() {
        std::lock_guard<std::mutex> lock(mutex);
        RawMouseDelta result{long(std::clamp<int64_t>(x, -1000000, 1000000)),
                             long(std::clamp<int64_t>(y, -1000000, 1000000)), packets};
        x = y = packets = 0;
        return result;
    }
};
class RawMouseInput {
    HWND window{};
    WNDPROC previous{};
    bool registered{};
    RAWINPUTDEVICE original{};
    bool hadOriginal{};
    inline static RawMouseInput *listener{};
    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
        auto self = listener;
        if (!self || hwnd != self->window)
            return DefWindowProcW(hwnd, message, wparam, lparam);
        auto old = self->previous;
        if (message == WM_INPUT) {
            RAWINPUT raw{};
            UINT size = sizeof(raw);
            auto bytes = GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER));
            if (bytes != UINT(-1) && bytes >= sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE) && raw.header.dwType == RIM_TYPEMOUSE) {
                DWORD pid{};
                GetWindowThreadProcessId(GetForegroundWindow(), &pid);
                if (pid == GetCurrentProcessId()) {
                    RECT desktop{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
                    if (raw.data.mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) {
                        desktop.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
                        desktop.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
                        desktop.right = desktop.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
                        desktop.bottom = desktop.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
                    }
                    self->buffer.push(raw.header.hDevice, raw.data.mouse, desktop);
                }
            }
        }
        if (message == WM_NCDESTROY) {
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(old));
            self->buffer.activate(false);
            if (self->registered) {
                RAWINPUTDEVICE device = self->hadOriginal ? self->original : RAWINPUTDEVICE{1, 2, RIDEV_REMOVE, nullptr};
                RegisterRawInputDevices(&device, 1, sizeof(device));
            }
            self->window = nullptr;
            self->previous = nullptr;
            self->registered = false;
            listener = nullptr;
        }
        // The game receives every original message, including WM_INPUT and its
        // cleanup. No NOLEGACY flag, message consumption or input replacement.
        return CallWindowProcW(old, hwnd, message, wparam, lparam);
    }
public:
    RawMouseBuffer buffer;
    const char *error{};
    bool ready() const { return window && previous; }
    bool attach(HWND gameWindow) {
        if (ready())
            return true;
        UINT count{};
        if (GetRegisteredRawInputDevices(nullptr, &count, sizeof(RAWINPUTDEVICE)) == UINT(-1) || count > 256) {
            error = "Raw Input device enumeration failed";
            return false;
        }
        std::vector<RAWINPUTDEVICE> devices(count);
        if (count && GetRegisteredRawInputDevices(devices.data(), &count, sizeof(RAWINPUTDEVICE)) == UINT(-1)) {
            error = "Raw Input registrations unavailable";
            return false;
        }
        hadOriginal = false;
        for (const auto &device : devices) {
            if (device.usUsagePage != 1 || device.usUsage != 2)
                continue;
            if (hadOriginal) {
                error = "Ambiguous Raw Input mouse registration";
                return false;
            }
            original = device;
            hadOriginal = true;
        }
        window = hadOriginal && original.hwndTarget ? original.hwndTarget : gameWindow;
        DWORD pid{};
        if (!window || GetWindowThreadProcessId(window, &pid) != GetCurrentThreadId() || pid != GetCurrentProcessId()) {
            window = nullptr;
            error = "Raw Input target is not on the current game window thread";
            return false;
        }
        listener = this;
        SetLastError(0);
        previous = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&procedure)));
        if (!previous) {
            window = nullptr;
            listener = nullptr;
            error = "Raw Input window listener installation failed";
            return false;
        }
        if (!hadOriginal || !original.hwndTarget) {
            auto device = hadOriginal ? original : RAWINPUTDEVICE{1, 2, 0, window};
            device.hwndTarget = window;
            if (!RegisterRawInputDevices(&device, 1, sizeof(device))) {
                SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(previous));
                previous = nullptr;
                window = nullptr;
                listener = nullptr;
                error = "Raw Input mouse registration failed";
                return false;
            }
            registered = true;
        }
        error = nullptr;
        return true;
    }
};
} // namespace shoulder
