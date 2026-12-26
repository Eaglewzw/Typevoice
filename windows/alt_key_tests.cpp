#include "alt_key.h"
#include <cstdio>
#include <initializer_list>

using namespace typevoice;
#define CHECK(test) do { if (!(test)) { std::fprintf(stderr, "Failed: %s\n", #test); return 1; } } while (false)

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
    return 0;
}
