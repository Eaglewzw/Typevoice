#pragma once

#include <string>

namespace typeless {

enum class HotkeyChoice {
    RightAlt,
    F9,
    F8,
    RightCtrl,
};

class X11Helper {
public:
    X11Helper();
    ~X11Helper();

    bool isAvailable() const { return display_ != nullptr; }
    bool isKeyPressed(HotkeyChoice key) const;
    std::string focusedWindowClass() const;
    bool isFocusedWindowTerminal() const;
    bool sendPaste(bool force_shift_paste = false) const;

private:
    void* display_ = nullptr;  // Display* kept opaque in header to avoid X11 macro pollution
};

}  // namespace typeless
