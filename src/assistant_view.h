#pragma once
// The Assistant app's screen: who you are asking, a ring that breathes with your voice, what
// Dave heard and what it answered. Push or tap to talk; turn to switch provider. The engine
// is assistant.cpp. Built lazily: nothing exists until the app is first opened.
#include <lvgl.h>

namespace assistview {
    lv_obj_t *build();
    void destroy();
    void onEnter();
    void onExit();
    void onPress();
    void onTurn(int delta);
}
