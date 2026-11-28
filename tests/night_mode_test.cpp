// Run from the repository root (C++17 host compiler):
// g++ -std=c++17 -Isrc tests/night_mode_test.cpp -o /tmp/night_mode && /tmp/night_mode
#include <assert.h>
#include <stdio.h>
#include "night_mode.h"

int main() {
    // Over midnight, 22 -> 7.
    assert(!night_window_active(21, 22, 7));
    assert(night_window_active(22, 22, 7));
    assert(night_window_active(23, 22, 7));
    assert(night_window_active(0, 22, 7));
    assert(night_window_active(6, 22, 7));
    assert(!night_window_active(7, 22, 7));
    assert(!night_window_active(12, 22, 7));
    // Inside one day, 1 -> 5.
    assert(!night_window_active(0, 1, 5));
    assert(night_window_active(1, 1, 5));
    assert(night_window_active(4, 1, 5));
    assert(!night_window_active(5, 1, 5));
    // Empty window: never.
    for (int h = 0; h < 24; ++h) assert(!night_window_active(h, 3, 3));
    // Brightness: half, floor 8, never brighter than set.
    assert(night_cap_brightness(200) == 100);
    assert(night_cap_brightness(255) == 127);
    assert(night_cap_brightness(20) == 10);
    assert(night_cap_brightness(12) == 8);
    assert(night_cap_brightness(8) == 8);
    assert(night_cap_brightness(5) == 5);
    puts("night_mode_test: ok");
    return 0;
}
