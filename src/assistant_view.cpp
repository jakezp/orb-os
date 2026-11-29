#include "assistant_view.h"
#include "assistant.h"
#include "glass_text.h"        // how wide a line may be at its height on the round glass
#include "settings_sprite.h"   // the theme's Settings plate and glass, borrowed; see below
#include "plate_sprite.h"      // the Assistant's own plate and glass, THEME_CAPS 60
#include "theme_style.h"       // the theme's Settings inks
#include "theme_font.h"        // the theme's Settings faces
#include <math.h>
#include <stdio.h>
#include <string.h>

// THE THEME'S CLOTHES, BORROWED FROM SETTINGS.
//
// The Assistant arrived from a fork as plain LVGL, white on black, and on a themed Orb it was
// the one screen that looked like another device (Zion, Steam Punk, 2026-11-29). A theme has
// no Assistant slot, and adding one is a Studio change as well as a firmware one (see
// docs/adding-a-screen.md). Until it has, the screen wears the Settings design, which is the
// nearest thing a theme says about "a page of text on this Orb": the Settings plate behind,
// the Settings glass in front, the Settings faces and inks for the words. A theme with no
// Settings art leaves the background black, exactly as before.
//
// The layers are decoded by settings_sprite, shared with Settings, and held only while this
// screen is up: taken in onEnter, handed back in onExit (docs/memory.md). The hold is the
// sprite module's own bookkeeping, so neither screen can free pixels the other is showing.
//
// THEME_CAPS 60: a theme may now dress this screen itself, with assistant_plate.png behind,
// assistant_overlay.png in front and assistant_style.json placing the ring and the lines.
// Each layer falls back on its own to the Settings one it borrowed before, so a theme that
// ships only a plate keeps the Settings glass, and a theme that ships nothing looks exactly as
// it did. The positions below are the compiled defaults of theme_style::Assistant.
//
// Every line keeps inside the glass at its own height (glass_text), on the shorter radius
// when a plate paints a bezel: the old fixed 340 and 360 px boxes ran the answer's last lines
// off the round screen, and the provider sat 40 px from the top, under any theme's bezel.

namespace {

lv_obj_t   *s_screen = nullptr;
lv_obj_t   *s_plate = nullptr, *s_glass = nullptr;
lv_obj_t   *s_provider = nullptr, *s_ring = nullptr, *s_status = nullptr;
lv_obj_t   *s_question = nullptr, *s_answer = nullptr, *s_hint = nullptr;
lv_timer_t *s_timer = nullptr;
uint32_t    s_seen = 0;
// Set by layout(), and kept here because lv_obj_get_width() answers from the last layout
// pass, which on the first refresh after a build has not happened yet: every line came out
// as "...".
int         s_answerLines = 1;
lv_coord_t  s_statusW = 200, s_questionW = 200, s_answerW = 200;

// Layout, in px from the screen centre. The ring and the provider inside it at the top, then
// the status line, one line of the question, the answer, and the hint at the foot. The first
// four are the design's (theme_style::Assistant); the defaults are what this screen always used.
int ring_y()       { return theme_style::assistant().ringY; }
int ring_base()    { return theme_style::assistant().ringBase; }
int status_y()     { return theme_style::assistant().statusY; }
int question_top() { return theme_style::assistant().questionTop; }
constexpr int GAP          = 6;

// The Assistant's own art, when the theme ships it.
plate_sprite::Plate s_ownPlate { "assistant_plate.png",   "assistant_plate" };
plate_sprite::Plate s_ownGlass { "assistant_overlay.png", "assistant_overlay", true };
// The theme's face is used for the body when it is body-sized. Faces are baked at one size,
// and a big display face would show a three-word answer; past this it is the compiled 20.
constexpr int BODY_MAX_LH  = 28;

struct Ink { lv_color_t sel, item; lv_opa_t itemOpa; };
Ink ink() {
    const theme_style::Settings &ss = theme_style::settings();
    return { lv_color_hex(ss.selColor), lv_color_hex(ss.itemColor),
             (lv_opa_t)(ss.itemOpa < 140 ? 140 : ss.itemOpa) };   // never fainter than legible
}

bool themed_art() { return s_plate || s_glass; }
float radius() { return glass_text::radius(themed_art()); }
float glass_w(float y0, float y1) { return glass_text::width(radius(), y0, y1); }

const lv_font_t *body_font(const lv_font_t *themed, const lv_font_t *stock) {
    return lv_font_get_line_height(themed) <= BODY_MAX_LH ? themed : stock;
}
int lh(lv_obj_t *l) { return lv_font_get_line_height(lv_obj_get_style_text_font(l, 0)); }

lv_color_t ring_color(assistant::Stage st) {
    switch (st) {
    case assistant::Stage::Listening: return lv_color_hex(0x3DDC84);
    case assistant::Stage::Thinking:  return lv_color_hex(0xF2B134);
    case assistant::Stage::Speaking:  return lv_color_hex(0x4FA3FF);
    case assistant::Stage::Error:     return lv_color_hex(0xFF6A4D);
    case assistant::Stage::Pairing:   return lv_color_hex(0xB48CFF);
    default:                          return ink().item;   // at rest: the theme's own ink
    }
}

// Plain commas rather than a middle dot: neither Montserrat as compiled nor a theme's
// converted face carries U+00B7, and it drew as an empty box.
const char *hint_for(assistant::Stage st) {
    switch (st) {
    case assistant::Stage::Unpaired:  return "push to pair";
    case assistant::Stage::Pairing:   return "approve in Dave on the Mac";
    case assistant::Stage::Listening: return "push when you're done";
    case assistant::Stage::Thinking:  return "";
    case assistant::Stage::Speaking:  return "push to stop, turn for volume";
    default: {
        static char b[64];
        if (assistant::wakeOn()) snprintf(b, sizeof(b), "say \"%s\", or push", assistant::wakeWord());
        else snprintf(b, sizeof(b), "push to ask, turn to switch");
        return b;
    }
    }
}

// Set `text` on a wrapped label of width w, cut at a word with "..." so it fills at most
// maxLines lines. The answer can be 1200 characters and the screen shows four or five lines;
// it used to stop mid-sentence at whatever the box clipped, with nothing to say there was
// more. Binary search over the length, so a long answer costs a dozen measures, once per new
// answer. Works IN the caller's buffer (cap bytes) rather than a copy: a static copy was
// 1.2 KB of internal RAM held for ever, which this device does not have to spare.
void set_fitted(lv_obj_t *l, char *text, size_t cap, lv_coord_t w, int maxLines) {
    const lv_font_t *f = lv_obj_get_style_text_font(l, 0);
    const lv_coord_t maxH = (lv_coord_t)(maxLines * lv_font_get_line_height(f));
    lv_point_t sz;
    lv_txt_get_size(&sz, text, f, 0, 0, w, LV_TEXT_FLAG_NONE);
    if (sz.y <= maxH || cap < 8) { lv_label_set_text(l, text); return; }
    const int n = (int)strlen(text);
    int lo = 0, hi = n < (int)cap - 4 ? n : (int)cap - 4;
    char saved[4];
    while (lo < hi) {   // the longest prefix that fits with "..." after it
        const int mid = (lo + hi + 1) / 2;
        memcpy(saved, text + mid, 4);
        memcpy(text + mid, "...", 4);
        lv_txt_get_size(&sz, text, f, 0, 0, w, LV_TEXT_FLAG_NONE);
        memcpy(text + mid, saved, 4);
        if (sz.y <= maxH) lo = mid; else hi = mid - 1;
    }
    int keep = lo;
    for (int k = lo; k > lo - 24 && k > 0; --k) if (text[k] == ' ') { keep = k; break; }   // at a word
    while (keep > 0 && text[keep - 1] == ' ') --keep;
    memcpy(text + keep, "...", 4);
    lv_label_set_text(l, text);
}

// Where everything goes, for the radius the current art allows. Run on entry (the art is
// taken there) rather than at build.
void layout() {
    const Ink k = ink();
    const float R = radius();
    lv_obj_set_style_text_color(s_provider, k.item, 0);
    lv_obj_align(s_provider, LV_ALIGN_CENTER, 0, ring_y());
    if (theme_style::assistant().providerShow) lv_obj_clear_flag(s_provider, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_provider, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_border_width(s_ring, theme_style::assistant().ringWidth, 0);
    const int STATUS_Y = status_y(), QUESTION_TOP = question_top();

    const int sh = lh(s_status);
    s_statusW = (lv_coord_t)fminf(340.0f, glass_w(STATUS_Y - sh, STATUS_Y + sh));
    lv_obj_set_width(s_status, s_statusW);
    lv_obj_set_style_text_color(s_status, k.sel, 0);
    lv_obj_align(s_status, LV_ALIGN_CENTER, 0, STATUS_Y);

    const int qh = lh(s_question);
    s_questionW = (lv_coord_t)fminf(340.0f, glass_w(QUESTION_TOP, QUESTION_TOP + qh));
    lv_obj_set_width(s_question, s_questionW);
    lv_obj_set_style_text_color(s_question, k.item, 0);
    lv_obj_set_style_text_opa(s_question, k.itemOpa, 0);
    lv_obj_align(s_question, LV_ALIGN_TOP_MID, 0, 233 + QUESTION_TOP);

    // The hint sits as low as its width allows: the lowest line at which the longest hint
    // still fits the glass.
    const int hh = lh(s_hint);
    int hintY = (int)(R - 2 * hh);
    while (hintY > 80 && glass_w(hintY - hh / 2.0f, hintY + hh / 2.0f) < 210.0f) hintY -= 2;
    lv_obj_set_width(s_hint, (lv_coord_t)fminf(300.0f, glass_w(hintY - hh / 2.0f, hintY + hh / 2.0f)));
    lv_obj_set_style_text_color(s_hint, k.item, 0);   // full strength: it is small and it is the instructions
    lv_obj_align(s_hint, LV_ALIGN_CENTER, 0, hintY);

    // The answer fills what is left between the question and the hint, in whole lines.
    const int ah = lh(s_answer);
    const int top = QUESTION_TOP + qh + GAP;
    const int bottom = hintY - hh / 2 - GAP;
    int lines = (bottom - top) / ah;
    if (lines < 1) lines = 1;
    s_answerW = (lv_coord_t)fminf(360.0f, glass_w(top, top + lines * ah));
    lv_obj_set_width(s_answer, s_answerW);
    lv_obj_set_height(s_answer, lines * ah);
    s_answerLines = lines;
    lv_obj_set_style_text_color(s_answer, k.sel, 0);
    lv_obj_align(s_answer, LV_ALIGN_TOP_MID, 0, 233 + top);
}

void refresh(lv_timer_t *) {
    const assistant::Stage st = assistant::stage();
    const uint32_t v = assistant::version();
    // The ring follows the voice every tick while listening and pulses while thinking. Its
    // largest size is held inside the glass, so a loud voice cannot push it into the bezel.
    static uint32_t tick = 0; ++tick;
    const int RING_BASE = ring_base(), RING_Y = ring_y();
    lv_coord_t dia = RING_BASE;
    if (st == assistant::Stage::Listening) dia = RING_BASE - 6 + assistant::level() / 2;
    else if (st == assistant::Stage::Thinking) dia = RING_BASE - 4 + (lv_coord_t)((tick % 16) < 8 ? (tick % 8) * 3 : (8 - tick % 8) * 3);
    // Held inside the glass: the ring's top may come no nearer the rim than 3 px.
    const lv_coord_t maxDia = (lv_coord_t)(2.0f * (radius() + (RING_Y < 0 ? RING_Y : -RING_Y)) - 6.0f);
    if (dia > maxDia) dia = maxDia;
    lv_obj_set_size(s_ring, dia, dia);
    lv_obj_align(s_ring, LV_ALIGN_CENTER, 0, RING_Y);
    if (v == s_seen) return;
    s_seen = v;
    lv_obj_set_style_border_color(s_ring, ring_color(st), 0);
    lv_obj_set_style_bg_color(s_ring, ring_color(st), 0);
    lv_obj_set_style_bg_opa(s_ring, st == assistant::Stage::Idle || st == assistant::Stage::Answered ? LV_OPA_TRANSP : LV_OPA_20, 0);
    char q[300], a[1200], status[96];
    assistant::texts(q, sizeof(q), a, sizeof(a), status, sizeof(status));
    lv_label_set_text(s_provider, assistant::providerName());
    set_fitted(s_status, status, sizeof(status), s_statusW, 2);
    set_fitted(s_question, q, sizeof(q), s_questionW, 1);
    set_fitted(s_answer, a, sizeof(a), s_answerW, s_answerLines);
    lv_label_set_text(s_hint, hint_for(st));
}

lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, 200);
    lv_label_set_text(l, "");
    return l;
}

bool s_artHeld = false;
void art_acquire() {
    const lv_img_dsc_t *ownPlate = plate_sprite::get(s_ownPlate);
    const lv_img_dsc_t *ownGlass = plate_sprite::get(s_ownGlass);
    // Borrow Settings' layers only for what the theme does not ship for this screen.
    if (!ownPlate || !ownGlass) {
        settings_sprite_hold(SETTINGS_SPRITE_ASSISTANT);
        s_artHeld = true;
    }
    if (!s_plate) {
        if (const lv_img_dsc_t *p = ownPlate ? ownPlate : settings_custom_plate()) {
            s_plate = lv_img_create(s_screen);
            lv_img_set_src(s_plate, p);
            lv_obj_center(s_plate);
            lv_obj_move_background(s_plate);
        }
    }
    if (!s_glass) {
        if (const lv_img_dsc_t *g = ownGlass ? ownGlass : settings_custom_overlay()) {
            s_glass = lv_img_create(s_screen);
            lv_img_set_src(s_glass, g);
            lv_obj_center(s_glass);
        }
    }
    if (s_glass) lv_obj_move_foreground(s_glass);
}
void art_release() {
    if (s_plate) { lv_obj_del(s_plate); s_plate = nullptr; }
    if (s_glass) { lv_obj_del(s_glass); s_glass = nullptr; }
    if (s_artHeld) { settings_sprite_drop(SETTINGS_SPRITE_ASSISTANT); s_artHeld = false; }
    plate_sprite::release(s_ownPlate);
    plate_sprite::release(s_ownGlass);
}

}  // namespace

lv_obj_t *assistview::build() {
    if (s_screen) return s_screen;
    s_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    s_ring = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_ring);
    lv_obj_set_style_radius(s_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_ring, 4, 0);
    lv_obj_set_style_border_opa(s_ring, LV_OPA_COVER, 0);
    lv_obj_set_size(s_ring, ring_base(), ring_base());
    lv_obj_align(s_ring, LV_ALIGN_CENTER, 0, ring_y());

    // The provider sits inside the ring, small, in the compiled face: "ChatGPT" has to fit a
    // 96 px circle whatever size the theme's face was baked at.
    s_provider = label(s_screen, &lv_font_montserrat_14);
    lv_label_set_long_mode(s_provider, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_provider, 84 - 16);   // the compiled ring's width, whatever the design's

    s_status   = label(s_screen, body_font(theme_font::settings_sel(), &lv_font_montserrat_20));
    s_question = label(s_screen, body_font(theme_font::settings_item(), &lv_font_montserrat_16));
    s_answer   = label(s_screen, body_font(theme_font::settings_item(), &lv_font_montserrat_20));
    s_hint     = label(s_screen, &lv_font_montserrat_14);
    layout();
    return s_screen;
}

void assistview::destroy() {
    if (s_timer) { lv_timer_del(s_timer); s_timer = nullptr; }
    art_release();   // before the screen, which would otherwise delete the images under it
    if (s_screen) { lv_obj_del(s_screen); s_screen = nullptr; }
    s_provider = s_ring = s_status = s_question = s_answer = s_hint = nullptr;
    s_plate = s_glass = nullptr;
}

void assistview::onEnter() {
    if (s_screen) { art_acquire(); layout(); }
    assistant::open();
    s_seen = 0;
    if (!s_timer) s_timer = lv_timer_create(refresh, 80, nullptr);
    refresh(nullptr);
}

void assistview::onExit() {
    assistant::close();
    if (s_timer) { lv_timer_del(s_timer); s_timer = nullptr; }
    art_release();
}

void assistview::onPress() { assistant::press(); }
void assistview::onTurn(int delta) { if (delta) assistant::turn(delta); }

void assistview::themeReport(char *out, size_t cap) {
    const theme_style::Assistant &a = theme_style::assistant();
    snprintf(out, cap, "plate=%s glass=%s ring=%d@%d provider=%d",
             !s_plate ? "none" : (s_ownPlate.buf ? "own" : "settings"),
             !s_glass ? "none" : (s_ownGlass.buf ? "own" : "settings"),
             s_ring ? (int)lv_obj_get_style_width(s_ring, 0) : 0, a.ringY,
             s_provider ? (int)!lv_obj_has_flag(s_provider, LV_OBJ_FLAG_HIDDEN) : -1);
}
