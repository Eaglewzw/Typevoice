#include "alt_key.h"
#include "hud.h"
#include <objidl.h>
#include <gdiplus.h>
#include <cstdio>
#include <initializer_list>

using namespace typevoice;
#define CHECK(test) do { if (!(test)) { std::fprintf(stderr, "Failed: %s\n", #test); return 1; } } while (false)

static HWND overlay_visible() {
    HWND visible = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND hwnd, LPARAM param) -> BOOL {
        wchar_t name[64]{};
        GetClassNameW(hwnd, name, 64);
        if (wcscmp(name, L"Typevoice.Hud") == 0 && IsWindowVisible(hwnd)) {
            *reinterpret_cast<HWND*>(param) = hwnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&visible));
    return visible;
}

// No hooks or simulated system input in tests.
int main() {
    detail::AltGesture gesture;
    constexpr UINT sides[] = {VK_LMENU, VK_RMENU};
    constexpr UINT chords[] = {VK_TAB, VK_F4, 'F', VK_LCONTROL, VK_RSHIFT, VK_ESCAPE};
    for (UINT side : sides) {
        UINT other = side == VK_LMENU ? VK_RMENU : VK_LMENU;
        CHECK(!gesture.update(other, side, true, false));
        CHECK(!gesture.update(other, side, false, false));
        CHECK(!gesture.update(side, side, true, true)); // AltGr, Shift+Alt, etc.
        CHECK(!gesture.update(side, side, false, false));
        for (UINT binding : {side, UINT(VK_MENU)}) {
            CHECK(gesture.update(binding, side, true, false) == kAltPressed);
            CHECK(!gesture.update(binding, side, true, false));
            CHECK(gesture.update(binding, side, false, false) == kAltReleased);
            CHECK(!gesture.update(binding, side, false, false));
            for (UINT chord : chords) {
                CHECK(gesture.update(binding, side, true, false) == kAltPressed);
                CHECK(gesture.update(binding, chord, true, false) == kAltCancelled);
                CHECK(!gesture.update(binding, chord, true, false));
                CHECK(!gesture.update(binding, chord, false, false));
                CHECK(!gesture.update(binding, side, true, false));
                CHECK(!gesture.update(binding, side, false, false));
            }
        }
        CHECK(gesture.update(VK_MENU, side, true, false) == kAltPressed);
        CHECK(gesture.update(VK_MENU, other, true, false) == kAltCancelled);
        CHECK(!gesture.update(VK_MENU, side, false, false));
        CHECK(!gesture.update(VK_MENU, other, false, false));
    }
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    CHECK(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    {
        Hud hud;
        hud.pin(nullptr, 0, false);
        CHECK(!overlay_visible());
        for (auto finish : {Hud::Mode::Processing, Hud::Mode::Done, Hud::Mode::Error}) {
            hud.show(Hud::Mode::Recording);
            HWND indicator = overlay_visible();
            CHECK(indicator);
            RECT rect{};
            CHECK(GetWindowRect(indicator, &rect));
            const UINT dpi = GetDpiForWindow(indicator);
            CHECK(rect.right - rect.left == MulDiv(112, dpi, 96));
            CHECK(rect.bottom - rect.top == MulDiv(52, dpi, 96));
            hud.hide();
            CHECK(!overlay_visible());
            hud.show(finish);
            hud.tick(0);
            CHECK(!overlay_visible());
        }
    }
    Gdiplus::GdiplusShutdown(token);
    return 0;
}
