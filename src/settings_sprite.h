// Decodes the Launch Kit "custom" Settings layers (PNG bytes embedded in
// custom_settings_plate.h / custom_settings_overlay.h) once into PSRAM buffers
// — same pattern as radar_sprite.h/menu_sprite.h. See settings_sprite.cpp.
#pragma once
#include <lvgl.h>

const lv_img_dsc_t *settings_custom_plate();     // 466x466 opaque RGB565 background, or nullptr
const lv_img_dsc_t *settings_custom_overlay();   // 466x466 RGB565+alpha CRT+glass layer, or nullptr
void settings_sprite_release();                  // free decoded PSRAM buffers; next call re-decodes

// Two screens show these layers now: Settings, and the Assistant, which has no art slot of its
// own and borrows Settings'. Each says when it starts and stops showing them, and the buffers
// are freed only when the LAST holder drops. Without this, Settings being evicted (its
// destroy() releases) while the Assistant was on screen would free the pixels under the
// Assistant's plate. Drop is idempotent per holder, so a destroy() after an onExit is free.
enum : unsigned { SETTINGS_SPRITE_SETTINGS = 1u, SETTINGS_SPRITE_ASSISTANT = 2u };
void settings_sprite_hold(unsigned holder);
void settings_sprite_drop(unsigned holder);
