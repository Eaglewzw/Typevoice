#include "alt_key.h"

namespace typevoice {
namespace {

// Windows invokes a low-level hook on the thread which installed it.
thread_local AltKey* active = nullptr;

bool held(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

void mask_menu() {
    // Plain Alt-up otherwise moves focus to the menu bar. Queue an unassigned
    // virtual key while Alt is down, leaving the physical Alt pair untouched.
    INPUT events[2]{};
    for (auto& e : events) {
        e.type = INPUT_KEYBOARD;
        e.ki.wVk = 0xE8;
    }
    events[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, events, sizeof(INPUT));
}

}  // namespace

bool AltKey::bind(HWND window, UINT vk) {
    unbind();
    if (active || !IsWindow(window) || (vk != VK_LMENU && vk != VK_RMENU && vk != VK_MENU))
        return false;
    hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, hook, GetModuleHandleW(nullptr), 0);
    if (!hook_) return false;
    window_ = window;
    binding_ = vk;
    active = this;
    return true;
}

void AltKey::unbind() {
    if (!hook_) return;
    active = nullptr;
    UnhookWindowsHookEx(hook_);
    hook_ = nullptr;
    window_ = nullptr;
    gesture_ = {};
}

LRESULT CALLBACK AltKey::hook(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && active) {
        const auto& event = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
        if (!(event.flags & LLKHF_INJECTED)) {
            auto& self = *active;
            const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
            UINT key = event.vkCode;
            if (key == VK_MENU) key = event.flags & LLKHF_EXTENDED ? VK_RMENU : VK_LMENU;

            // Prior Ctrl is also how Windows represents AltGr. The asynchronous
            // state still describes the keyboard *before* this hook event.
            const bool modified = !self.gesture_.side && down && (key == VK_LMENU || key == VK_RMENU)
                && (held(VK_CONTROL) || held(VK_SHIFT) || held(VK_LWIN) || held(VK_RWIN) || held(VK_MENU));
            UINT action = self.gesture_.update(self.binding_, key, down, modified);
            if (action) {
                PostMessageW(self.window_, action, 0, 0);
                if (action == kAltPressed) mask_menu();
            }
        }
    }
    // In particular Alt+Tab, Alt+F4 and menu accelerators retain native dispatch.
    return CallNextHookEx(nullptr, code, message, data);
}

}  // namespace typevoice
