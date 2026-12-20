#include "x11_helper.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <thread>
#include <vector>

namespace typeless {

namespace {

KeySym toKeySym(HotkeyChoice key) {
    switch (key) {
        case HotkeyChoice::RightAlt:
            return XK_Alt_R;
        case HotkeyChoice::F9:
            return XK_F9;
        case HotkeyChoice::F8:
            return XK_F8;
        case HotkeyChoice::RightCtrl:
            return XK_Control_R;
    }
    return XK_Alt_R;
}

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

int ignoreX11Error(Display*, XErrorEvent*) {
    return 0;
}

}  // namespace

X11Helper::X11Helper() {
    XSetErrorHandler(ignoreX11Error);
    display_ = XOpenDisplay(nullptr);
}

X11Helper::~X11Helper() {
    if (display_) {
        XCloseDisplay(static_cast<Display*>(display_));
        display_ = nullptr;
    }
}

bool X11Helper::isKeyPressed(HotkeyChoice key) const {
    if (!display_) return false;
    auto* dpy = static_cast<Display*>(display_);
    const KeyCode kc = XKeysymToKeycode(dpy, toKeySym(key));
    if (kc == 0) return false;

    char keys[32] = {};
    XQueryKeymap(dpy, keys);
    return (keys[kc / 8] & (1 << (kc % 8))) != 0;
}

std::string X11Helper::focusedWindowClass() const {
    if (!display_) return "";
    auto* dpy = static_cast<Display*>(display_);

    Window focus = None;
    int revert_to = RevertToNone;
    XGetInputFocus(dpy, &focus, &revert_to);
    if (focus == None || focus == PointerRoot) return "";

    Window current = focus;
    for (int depth = 0; depth < 8 && current != None; ++depth) {
        XClassHint hint{};
        if (XGetClassHint(dpy, current, &hint) != 0) {
            std::string cls;
            if (hint.res_class) cls += hint.res_class;
            if (hint.res_name) {
                if (!cls.empty()) cls += "/";
                cls += hint.res_name;
            }
            if (hint.res_class) XFree(hint.res_class);
            if (hint.res_name) XFree(hint.res_name);
            if (!cls.empty()) return toLower(cls);
        }
        Window root = None;
        Window parent = None;
        Window* children = nullptr;
        unsigned int nchildren = 0;
        if (!XQueryTree(dpy, current, &root, &parent, &children, &nchildren)) {
            break;
        }
        if (children) XFree(children);
        if (parent == root || parent == current) break;
        current = parent;
    }
    return "";
}

bool X11Helper::isFocusedWindowTerminal() const {
    const std::string cls = focusedWindowClass();
    if (cls.empty()) return false;
    static const std::vector<std::string> kTerminals = {
        "gnome-terminal", "kitty", "alacritty", "konsole", "terminator",
        "xfce4-terminal", "wezterm", "tilix", "xterm", "urxvt",
        "lxterminal", "mate-terminal", "st-256color", "foot", "sakura",
    };
    for (const auto& term : kTerminals) {
        if (cls.find(term) != std::string::npos) return true;
    }
    return false;
}

bool X11Helper::sendPaste(bool force_shift_paste) const {
    if (!display_) return false;
    auto* dpy = static_cast<Display*>(display_);

    const bool use_shift = force_shift_paste || isFocusedWindowTerminal();
    const KeyCode kc_ctrl = XKeysymToKeycode(dpy, XK_Control_L);
    const KeyCode kc_shift = XKeysymToKeycode(dpy, XK_Shift_L);
    const KeyCode kc_v = XKeysymToKeycode(dpy, XK_v);
    if (kc_ctrl == 0 || kc_v == 0) return false;

    // Release Alt_R / Control_R briefly in case the user is still lifting the PTT key.
    const KeyCode kc_alt_r = XKeysymToKeycode(dpy, XK_Alt_R);
    if (kc_alt_r != 0) {
        XTestFakeKeyEvent(dpy, kc_alt_r, False, CurrentTime);
    }
    XFlush(dpy);
    std::this_thread::sleep_for(std::chrono::milliseconds(15));

    XTestFakeKeyEvent(dpy, kc_ctrl, True, CurrentTime);
    if (use_shift && kc_shift != 0) {
        XTestFakeKeyEvent(dpy, kc_shift, True, CurrentTime);
    }
    XTestFakeKeyEvent(dpy, kc_v, True, CurrentTime);
    XFlush(dpy);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    XTestFakeKeyEvent(dpy, kc_v, False, CurrentTime);
    if (use_shift && kc_shift != 0) {
        XTestFakeKeyEvent(dpy, kc_shift, False, CurrentTime);
    }
    XTestFakeKeyEvent(dpy, kc_ctrl, False, CurrentTime);
    XFlush(dpy);
    return true;
}

}  // namespace typeless
