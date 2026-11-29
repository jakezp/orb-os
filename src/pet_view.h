#pragma once
// The Pet app's screen. Turn to choose what to do, push (or tap) to do it. The pet itself is
// pet_store; this only draws it. Built lazily like the Assistant: nothing exists until the
// app is first opened, and the art buffer (PSRAM) is taken on enter and given back on exit.
#include <lvgl.h>
#include <stddef.h>

namespace petview {
    lv_obj_t *build();
    void destroy();
    void onEnter();
    void onExit();
    void onPress();
    void onTurn(int delta);
    bool shown();          // the Pet app is the one on screen (pet_store's full-speed rules)
    // For the simulator's self-test.
    const char *selectedAction();
    const char *statusText();
    // What the theme dressed it in this visit, for the self-test: which layers decoded,
    // whether the last creature drawn was the theme's sheet or the compiled art, and which
    // of the six font slots the theme supplied.
    void themeReport(char *out, size_t cap);
}
