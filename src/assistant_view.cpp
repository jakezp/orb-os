#include "assistant_view.h"
#include "assistant.h"
#include <stdio.h>
#include <string.h>

namespace {

lv_obj_t   *s_screen = nullptr;
lv_obj_t   *s_provider = nullptr, *s_ring = nullptr, *s_status = nullptr;
lv_obj_t   *s_question = nullptr, *s_answer = nullptr, *s_hint = nullptr;
lv_timer_t *s_timer = nullptr;
uint32_t    s_seen = 0;

const lv_color_t INK  = lv_color_hex(0xEDEFF2);
const lv_color_t DIM  = lv_color_hex(0x8A939D);
const lv_color_t FAINT = lv_color_hex(0x4A525B);

lv_color_t ring_color(assistant::Stage st) {
    switch (st) {
    case assistant::Stage::Listening: return lv_color_hex(0x3DDC84);
    case assistant::Stage::Thinking:  return lv_color_hex(0xF2B134);
    case assistant::Stage::Speaking:  return lv_color_hex(0x4FA3FF);
    case assistant::Stage::Error:     return lv_color_hex(0xFF6A4D);
    case assistant::Stage::Pairing:   return lv_color_hex(0xB48CFF);
    default:                          return FAINT;
    }
}

const char *hint_for(assistant::Stage st) {
    switch (st) {
    case assistant::Stage::Unpaired:  return "push to pair";
    case assistant::Stage::Pairing:   return "approve in Dave on the Mac";
    case assistant::Stage::Listening: return "push when you're done";
    case assistant::Stage::Thinking:  return "";
    case assistant::Stage::Speaking:  return "push to stop · turn for volume";
    default: {
        static char b[64];
        if (assistant::wakeOn()) snprintf(b, sizeof(b), "say \"%s\", or push · turn to switch", assistant::wakeWord());
        else snprintf(b, sizeof(b), "push or tap to ask · turn to switch");
        return b;
    }
    }
}

void refresh(lv_timer_t *) {
    const assistant::Stage st = assistant::stage();
    const uint32_t v = assistant::version();
    // The ring follows the voice every tick while listening and pulses while thinking.
    static uint32_t tick = 0; ++tick;
    lv_coord_t dia = 120;
    if (st == assistant::Stage::Listening) dia = 110 + assistant::level();
    else if (st == assistant::Stage::Thinking) dia = 116 + (lv_coord_t)((tick % 16) < 8 ? (tick % 8) * 3 : (8 - tick % 8) * 3);
    lv_obj_set_size(s_ring, dia, dia);
    lv_obj_align(s_ring, LV_ALIGN_CENTER, 0, -118);
    if (v == s_seen) return;
    s_seen = v;
    lv_obj_set_style_border_color(s_ring, ring_color(st), 0);
    lv_obj_set_style_bg_color(s_ring, ring_color(st), 0);
    lv_obj_set_style_bg_opa(s_ring, st == assistant::Stage::Idle || st == assistant::Stage::Answered ? LV_OPA_TRANSP : LV_OPA_20, 0);
    char q[300], a[1200], status[96];
    assistant::texts(q, sizeof(q), a, sizeof(a), status, sizeof(status));
    lv_label_set_text(s_provider, assistant::providerName());
    lv_label_set_text(s_status, status);
    lv_label_set_text(s_question, q[0] ? q : "");
    lv_label_set_text(s_answer, a);
    lv_label_set_text(s_hint, hint_for(st));
}

lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, lv_coord_t width) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    if (width) { lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_width(l, width); }
    lv_label_set_text(l, "");
    return l;
}

}  // namespace

lv_obj_t *assistview::build() {
    if (s_screen) return s_screen;
    s_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    s_provider = label(s_screen, &lv_font_montserrat_16, DIM, 0);
    lv_obj_align(s_provider, LV_ALIGN_TOP_MID, 0, 40);

    s_ring = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_ring);
    lv_obj_set_style_radius(s_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_ring, 4, 0);
    lv_obj_set_style_border_opa(s_ring, LV_OPA_COVER, 0);
    lv_obj_set_size(s_ring, 120, 120);
    lv_obj_align(s_ring, LV_ALIGN_CENTER, 0, -118);

    s_status = label(s_screen, &lv_font_montserrat_20, INK, 340);
    lv_obj_align(s_status, LV_ALIGN_CENTER, 0, -36);

    s_question = label(s_screen, &lv_font_montserrat_16, DIM, 340);
    lv_obj_align(s_question, LV_ALIGN_CENTER, 0, 6);

    // The answer: wrapped inside the circle, clipped rather than overflowing the bezel. Long
    // answers are heard in full; the screen shows what fits.
    s_answer = label(s_screen, &lv_font_montserrat_20, INK, 360);
    lv_obj_set_height(s_answer, 150);
    lv_obj_align(s_answer, LV_ALIGN_CENTER, 0, 104);

    s_hint = label(s_screen, &lv_font_montserrat_14, FAINT, 280);
    lv_obj_align(s_hint, LV_ALIGN_BOTTOM_MID, 0, -28);
    return s_screen;
}

void assistview::destroy() {
    if (s_timer) { lv_timer_del(s_timer); s_timer = nullptr; }
    if (s_screen) { lv_obj_del(s_screen); s_screen = nullptr; }
    s_provider = s_ring = s_status = s_question = s_answer = s_hint = nullptr;
}

void assistview::onEnter() {
    assistant::open();
    s_seen = 0;
    if (!s_timer) s_timer = lv_timer_create(refresh, 80, nullptr);
    refresh(nullptr);
}

void assistview::onExit() {
    assistant::close();
    if (s_timer) { lv_timer_del(s_timer); s_timer = nullptr; }
}

void assistview::onPress() { assistant::press(); }
void assistview::onTurn(int delta) { if (delta) assistant::turn(delta); }
