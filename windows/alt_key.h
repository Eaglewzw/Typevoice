#pragma once

#include <windows.h>

namespace typevoice {

inline constexpr UINT kAltPressed   = WM_APP + 10;
inline constexpr UINT kAltReleased  = WM_APP + 11;
inline constexpr UINT kAltCancelled = WM_APP + 12;

namespace detail {

// A gesture emits Pressed, then exactly one of Released or Cancelled.
// Only an Alt side is retained, never the key that cancelled it.
struct AltGesture {
    UINT side = 0;
    bool cancelled = false;

    UINT update(UINT binding, UINT key, bool down, bool modified) {
        if (!side) {
            if (!down || modified || (key != VK_LMENU && key != VK_RMENU) ||
                (binding != VK_MENU && binding != key)) return 0;
            side = key;
            cancelled = false;
            return kAltPressed;
        }
        if (key == side) {
            if (down) return 0; // Auto-repeat.
            side = 0;
            return cancelled ? 0 : kAltReleased;
        }
        if (!down || cancelled) return 0;
        cancelled = true;
        return kAltCancelled;
    }
};

}  // namespace detail

// Bind and unbind on the message-pumping desktop thread.
class AltKey {
public:
    AltKey() = default;
    AltKey(const AltKey&) = delete;
    AltKey& operator=(const AltKey&) = delete;
    ~AltKey() { unbind(); }

    bool bind(HWND window, UINT vk);
    void unbind();

private:
    static LRESULT CALLBACK hook(int code, WPARAM message, LPARAM data);
    HWND window_ = nullptr;
    HHOOK hook_ = nullptr;
    UINT binding_ = 0;
    detail::AltGesture gesture_;
};

}  // namespace typevoice
