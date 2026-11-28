#include "pet_view.h"
#include "pet_store.h"
#include "pet_rules.h"
#include "pet_sprites.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#if defined(ARDUINO)
#include <esp_heap_caps.h>
#else
static void *heap_caps_malloc(size_t sz, int) { return malloc(sz); }
static void heap_caps_free(void *p) { free(p); }
#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_8BIT 0
#endif

// The Pet app's screen. Layout on the 466 px dial, top to bottom: the creature's name and
// level, the stage (creature, poops, a heart) on one canvas, four need bars, and the action
// the knob has chosen with a line of status under it.
//
// Memory: the screen is ~20 LVGL objects (internal RAM, built on first open and freed when
// app_shell evicts it). The one large thing is the stage canvas, 300x170 RGB565 = 102 KB,
// taken from PSRAM on enter and given back on exit, so the Pet costs nothing while another
// app is up.

namespace {

constexpr int CW = 300, CH = 170;            // the stage canvas
constexpr int SCALE = 9;                     // 16 px art -> 144 px
constexpr int SMALL_SCALE = 4;               // 8 px extras -> 32 px
constexpr uint32_t FRAME_MS = 200;
constexpr uint32_t MSG_MS = 2600;
constexpr uint32_t HEART_MS = 1500, EAT_MS = 2400, EVOLVE_MS = 3200, ENDING_MS = 7000;

lv_obj_t   *s_screen = nullptr;
lv_obj_t   *s_title = nullptr, *s_sub = nullptr, *s_canvas = nullptr;
lv_obj_t   *s_bar[4] = {}, *s_barLbl[4] = {};
lv_obj_t   *s_action = nullptr, *s_dot = nullptr, *s_pos = nullptr, *s_status = nullptr;
lv_timer_t *s_timer = nullptr;
lv_color_t *s_buf = nullptr;
bool        s_shown = false;

pet::Action s_list[pet::ACT_COUNT];
int         s_count = 0, s_sel = 0;
uint32_t    s_offered = 0;                   // bitmask of what was on offer last refresh

char        s_msg[72] = "";
uint32_t    s_msgUntil = 0, s_heartUntil = 0, s_eatUntil = 0, s_evolveUntil = 0, s_endStart = 0;
int8_t      s_evolveFrom = 0;
uint32_t    s_frame = 0;
int         s_x = 0, s_dir = 1;
char        s_statusText[96] = "";

const lv_color_t INK = lv_color_hex(0xEDEFF2), DIM = lv_color_hex(0x8A939D), FAINT = lv_color_hex(0x4A525B);
const uint32_t BERRY[3] = { 0xE8503A, 0x4F7CF0, 0x58B868 };
const char *const BERRY_NAME[3] = { "red", "blue", "green" };
const char *const NEED_NAME[4] = { "Food", "Joy", "Energy", "Clean" };

uint32_t now() { return lv_tick_get(); }
bool before(uint32_t until) { return until && (int32_t)(until - now()) > 0; }

void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(s_msg, sizeof(s_msg), fmt, ap);
    va_end(ap);
    s_msgUntil = now() + MSG_MS;
}

void set_text(lv_obj_t *l, const char *t) {
    if (l && strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t);
}

const char *name_of(const pet::State &p) { return pet::formName(p.line, p.stage); }

// ---- drawing ------------------------------------------------------------------------

lv_color_t dimmed(uint32_t rgb, bool dim) {
    if (!dim) return lv_color_hex(rgb);
    const uint32_t r = ((rgb >> 16) & 0xFF) * 2 / 5, g = ((rgb >> 8) & 0xFF) * 2 / 5, b = (rgb & 0xFF) * 2 / 5;
    return lv_color_make((uint8_t)r, (uint8_t)g, (uint8_t)b);
}

void fill(int x, int y, int w, int h, lv_color_t c) {
    if (!s_buf) return;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > CW ? CW : x + w, y1 = y + h > CH ? CH : y + h;
    for (int yy = y0; yy < y1; ++yy) {
        lv_color_t *row = s_buf + yy * CW;
        for (int xx = x0; xx < x1; ++xx) row[xx] = c;
    }
}

struct Look { bool eyesShut, mouthOpen, sad, flip, dim; };

void draw_sprite(const char *const *rows, const pet_art::Palette &pal, int ox, int oy, const Look &lk) {
    for (int r = 0; r < pet_art::H; ++r) {
        for (int c = 0; c < pet_art::W; ++c) {
            const int sc = lk.flip ? pet_art::W - 1 - c : c;
            const char k = rows[r][sc];
            uint32_t rgb;
            switch (k) {
            case 'k': rgb = pet_art::OUTLINE; break;
            case 'b': rgb = pal.body; break;
            case 'l': rgb = pal.light; break;
            case 'a': rgb = pal.accent; break;
            case 'y': rgb = pal.tip; break;
            case 'e':
                if (lk.eyesShut) {   // a closed eye: body colour, outlined along its lowest row
                    const bool lowest = r + 1 >= pet_art::H || rows[r + 1][sc] != 'e';
                    rgb = lowest ? pet_art::OUTLINE : pal.body;
                } else rgb = pet_art::EYE;
                break;
            case 'w': rgb = lk.eyesShut ? pal.body : (lk.sad ? pet_art::EYE : pet_art::SHINE); break;
            case 'm': rgb = lk.mouthOpen ? pet_art::OUTLINE : pet_art::MOUTH; break;
            default: continue;
            }
            fill(ox + c * SCALE, oy + r * SCALE, SCALE, SCALE, dimmed(rgb, lk.dim));
        }
    }
}

void draw_small(const char *const *rows, uint32_t body, uint32_t light, int ox, int oy, bool dim) {
    for (int r = 0; r < 8; ++r)
        for (int c = 0; c < 8; ++c) {
            const char k = rows[r][c];
            uint32_t rgb;
            if (k == 'k') rgb = pet_art::OUTLINE;
            else if (k == 'b') rgb = body;
            else if (k == 'l' || k == 'w') rgb = light;
            else continue;
            fill(ox + c * SMALL_SCALE, oy + r * SMALL_SCALE, SMALL_SCALE, SMALL_SCALE, dimmed(rgb, dim));
        }
}

void render() {
    if (!s_buf || !s_canvas) return;
    const pet::State &p = pet_store::state();
    fill(0, 0, CW, CH, lv_color_black());

    const int span = pet_art::W * SCALE;
    int ox = (CW - span) / 2 + s_x;
    int oy = CH - span - 4 + ((s_frame & 2) ? 0 : 3);   // a gentle bob
    Look lk = {};
    lk.dim = p.sleeping;
    const pet_art::Palette &pal = pet_art::PALETTES[p.line][p.rare ? 1 : 0];

    if (pet::isEgg(p)) {
        const pet_art::Palette &ep = pet_art::PALETTES[p.eggLine][0];
        ox = (CW - span) / 2 + ((s_frame % 6 == 0 && p.eggWarms) ? 3 : 0);   // a wobble once warmed
        oy = CH - span - 4;
        draw_sprite(pet_art::EGG, ep, ox, oy, lk);
        for (int w = 0; w < p.eggWarms && w < 3; ++w)
            for (int i = 0; pet_art::EGG_CRACKS[w][i] >= 0 && i < 7; i += 2)
                fill(ox + pet_art::EGG_CRACKS[w][i + 1] * SCALE, oy + pet_art::EGG_CRACKS[w][i] * SCALE,
                     SCALE, SCALE, lv_color_hex(pet_art::OUTLINE));
    } else {
        int8_t stage = p.stage;
        // Growing up: flicker between the old form and the new one.
        if (before(s_evolveUntil) && (s_frame & 1)) stage = s_evolveFrom;
        // An ending: it walks off the stage, happily to the right, or away to the left.
        if (p.ending != pet::END_NONE && s_endStart) {
            const uint32_t t = now() - s_endStart;
            const int walk = (int)(t * (uint32_t)(CW + span) / ENDING_MS / 2);
            const bool away = p.ending == pet::END_RUNAWAY;
            ox = (CW - span) / 2 + (away ? -walk : walk);
            lk.flip = away;
        } else {
            lk.flip = s_dir < 0;
        }
        lk.eyesShut = p.sleeping || (s_frame % 17 == 0);
        lk.sad = pet::mood(p) == pet::MOOD_SAD;
        lk.mouthOpen = before(s_eatUntil) && (s_frame & 1);
        draw_sprite(pet_art::FORMS[p.line][stage], pal, ox, oy, lk);
        if (before(s_heartUntil) || (p.ending == pet::END_FAREWELL && (s_frame & 2)))
            draw_small(pet_art::HEART, pet_art::HEART_BODY, 0xFFFFFF, ox + span - 24, oy - 8 - ((s_frame & 1) ? 4 : 0), false);
    }
    // Poops, along the floor at the edges, where the creature does not walk over them.
    static const int POOP_X[3] = { 4, CW - 36, 40 };
    for (int i = 0; i < p.poops && i < 3; ++i)
        draw_small(pet_art::POOP, pet_art::POOP_BODY, pet_art::POOP_LIGHT, POOP_X[i], CH - 34, p.sleeping);
    lv_obj_invalidate(s_canvas);
}

// ---- the words ----------------------------------------------------------------------

const char *action_label(pet::Action a, const pet::State &p) {
    if (a == pet::ACT_LIGHT) return p.sleeping ? "Lights on" : "Lights off";
    return pet::actionName(a);
}

void refresh_actions() {
    const pet::State &p = pet_store::state();
    const pet::Action keep = (s_count > 0 && s_sel < s_count) ? s_list[s_sel] : pet::ACT_COUNT;
    s_count = pet::actions(p, s_list, pet::ACT_COUNT);
    uint32_t offered = 0;
    for (int i = 0; i < s_count; ++i) offered |= 1u << s_list[i];
    s_sel = 0;
    for (int i = 0; i < s_count; ++i) if (s_list[i] == keep) s_sel = i;
    // Something new to decide (grow up, say goodbye, hatch) is put under the knob at once.
    const uint32_t urgent = (1u << pet::ACT_EVOLVE) | (1u << pet::ACT_GOODBYE) | (1u << pet::ACT_WARM);
    const uint32_t fresh = offered & ~s_offered & urgent;
    for (int i = 0; i < s_count; ++i) if (fresh & (1u << s_list[i])) { s_sel = i; break; }
    s_offered = offered;
}

void compose_status(const pet::State &p, char *out, size_t n) {
    if (before(s_msgUntil)) { snprintf(out, n, "%s", s_msg); return; }
    if (p.ending == pet::END_FAREWELL) { snprintf(out, n, "%s is off to see the world. Thank you!", name_of(p)); return; }
    if (p.ending == pet::END_RUNAWAY)  { snprintf(out, n, "%s ran away...", name_of(p)); return; }
    if (p.ending == pet::END_RELEASE)  { snprintf(out, n, "You let %s go. Bye!", name_of(p)); return; }
    if (pet::isEgg(p))                 { snprintf(out, n, "Warm it to help it hatch"); return; }
    if (pet::wantsToLeave(p))          { snprintf(out, n, "%s wants to leave. Care for it?", name_of(p)); return; }
    if (pet::wantsEvolve(p))           { snprintf(out, n, "%s is ready to grow up", name_of(p)); return; }
    if (pet::wantsFarewell(p))         { snprintf(out, n, "%s has had a full life", name_of(p)); return; }
    if (p.sleeping)                    { snprintf(out, n, "Zz... asleep"); return; }
    if (p.fullness < 25)               { snprintf(out, n, "Hungry"); return; }
    if (p.poops || p.hygiene < 25)     { snprintf(out, n, "Needs a clean"); return; }
    if (p.energy < 25)                 { snprintf(out, n, "Sleepy"); return; }
    if (p.joy < 25)                    { snprintf(out, n, "Bored"); return; }
    snprintf(out, n, "turn to choose, push to do");
}

void refresh_words() {
    const pet::State &p = pet_store::state();
    char b[96];
    set_text(s_title, name_of(p));
    if (pet::isEgg(p)) snprintf(b, sizeof(b), "Generation %u", (unsigned)p.generation);
    else snprintf(b, sizeof(b), "Lv %u%s%s", (unsigned)pet::level(p), p.rare ? "  -  rare colours" : "",
                  p.weight > 50 ? "  -  chubby" : "");
    if (p.streak >= 2 && !pet::isEgg(p)) {
        const size_t l = strlen(b);
        snprintf(b + l, sizeof(b) - l, "  -  %u-day streak", (unsigned)p.streak);
    }
    set_text(s_sub, b);

    const uint8_t need[4] = { p.fullness, p.joy, p.energy, p.hygiene };
    for (int i = 0; i < 4; ++i) {
        if (!s_bar[i]) continue;
        if (lv_bar_get_value(s_bar[i]) != need[i]) lv_bar_set_value(s_bar[i], need[i], LV_ANIM_OFF);
        const uint32_t c = need[i] >= 50 ? 0x58B868 : (need[i] >= 25 ? 0xE8A23C : 0xE8503A);
        lv_obj_set_style_bg_color(s_bar[i], lv_color_hex(c), LV_PART_INDICATOR);
        if (pet::isEgg(p)) lv_obj_add_flag(s_bar[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(s_bar[i], LV_OBJ_FLAG_HIDDEN);
        if (pet::isEgg(p)) lv_obj_add_flag(s_barLbl[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(s_barLbl[i], LV_OBJ_FLAG_HIDDEN);
    }

    if (s_count > 0) {
        const pet::Action a = s_list[s_sel];
        snprintf(b, sizeof(b), s_count > 1 ? "<   %s   >" : "%s", action_label(a, p));
        set_text(s_action, b);
        const bool berry = a >= pet::ACT_BERRY_RED && a <= pet::ACT_BERRY_GREEN;
        if (berry) {
            lv_obj_set_style_bg_color(s_dot, lv_color_hex(BERRY[a - pet::ACT_BERRY_RED]), 0);
            lv_obj_clear_flag(s_dot, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_dot, LV_OBJ_FLAG_HIDDEN);
        }
        snprintf(b, sizeof(b), "%d / %d", s_sel + 1, s_count);
        set_text(s_pos, s_count > 1 ? b : "");
    } else {
        set_text(s_action, "");
        set_text(s_pos, "");
        lv_obj_add_flag(s_dot, LV_OBJ_FLAG_HIDDEN);
    }
    compose_status(p, s_statusText, sizeof(s_statusText));
    set_text(s_status, s_statusText);
}

// What happened, in words, and the transient looks that go with it.
void show_events(uint16_t ev, pet::Action a, int8_t stageBefore) {
    const pet::State &p = pet_store::state();
    if (ev & pet::EV_HEART) s_heartUntil = now() + HEART_MS;
    if (ev & pet::EV_EAT)   s_eatUntil = now() + EAT_MS;
    if (ev & pet::EV_BYE)   s_endStart = now();
    if (ev & pet::EV_EVOLVE) {
        s_evolveFrom = stageBefore;
        s_evolveUntil = now() + EVOLVE_MS;
        say("%s grew into %s!", pet::formName(p.line, stageBefore), name_of(p));
    } else if (ev & pet::EV_HATCH)   say("Hatched! Say hi to %s", name_of(p));
    else if (ev & pet::EV_STREAK)    say("%u days of care in a row!", (unsigned)p.streak);
    else if (ev & pet::EV_LOVED)     say("It loves the %s berry!", BERRY_NAME[a - pet::ACT_BERRY_RED]);
    else if (ev & pet::EV_EAT)       say(a == pet::ACT_TREAT ? "Yum, a treat!" : "Munch munch");
    else if (ev & pet::EV_PLAY)      say("Wheee!");
    else if (ev & pet::EV_CLEAN)     say("All clean");
    else if (ev & pet::EV_SLEEP)     say("Good night");
    else if (ev & pet::EV_WAKE)      say("Good morning!");
    else if (ev & pet::EV_TAP)       say("It wobbles...");
    else if (ev & pet::EV_MISTAKE)   say("%s felt neglected", name_of(p));
    else if (ev & pet::EV_LEVEL)     say("Level %u!", (unsigned)pet::level(p));
    else if ((ev & pet::EV_HEART) && a == pet::ACT_STAY) say("Alright, a while longer");
    else if (ev & pet::EV_DENY) {
        if (p.sleeping)                         say("Shh, it's asleep");
        else if (a == pet::ACT_PLAY)            say("Too tired to play");
        else if (a >= pet::ACT_BERRY_RED && a <= pet::ACT_BERRY_GREEN) say("It's full");
        else                                    say("Not now");
    }
}

void tick(lv_timer_t *) {
    ++s_frame;
    const pet::State &p = pet_store::state();
    // Ticks from the store (a hatch, a level) since last time.
    if (const uint16_t ev = pet_store::takeEvents()) show_events(ev, pet::ACT_COUNT, p.stage > 0 ? p.stage - 1 : 0);
    // A goodbye started from outside (the web) still gets played.
    if (p.ending != pet::END_NONE && !s_endStart) s_endStart = now();
    if (p.ending != pet::END_NONE && s_endStart && (uint32_t)(now() - s_endStart) >= ENDING_MS) {
        pet_store::finishEnding();
        s_endStart = 0;
        say("A new egg appeared");
    }
    // Wander while awake and content; stay put when sad, eating or asleep.
    if (!pet::isEgg(p) && !p.sleeping && p.ending == pet::END_NONE && !before(s_eatUntil) &&
        pet::mood(p) == pet::MOOD_HAPPY && (s_frame % 2 == 0)) {
        s_x += 4 * s_dir;
        if (s_x > 60 || s_x < -60) s_dir = -s_dir;
    }
    refresh_actions();
    refresh_words();
    render();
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

lv_color_t s_dummy[1];   // the canvas's buffer while the real one is given back

}  // namespace

lv_obj_t *petview::build() {
    if (s_screen) return s_screen;
    s_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    s_title = label(s_screen, &lv_font_montserrat_24, INK, 0);
    lv_obj_align(s_title, LV_ALIGN_TOP_MID, 0, 34);
    s_sub = label(s_screen, &lv_font_montserrat_14, DIM, 320);
    lv_obj_align(s_sub, LV_ALIGN_TOP_MID, 0, 66);

    s_canvas = lv_canvas_create(s_screen);
    lv_canvas_set_buffer(s_canvas, s_dummy, 1, 1, LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_size(s_canvas, CW, CH);
    lv_obj_align(s_canvas, LV_ALIGN_TOP_MID, 0, 88);
    lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);

    // Need bars: two rows of two, inside the circle.
    for (int i = 0; i < 4; ++i) {
        const int col = i % 2, row = i / 2;
        const lv_coord_t cx = col ? 80 : -80, y = 270 + row * 30;
        s_barLbl[i] = label(s_screen, &lv_font_montserrat_14, DIM, 58);
        lv_obj_set_style_text_align(s_barLbl[i], LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_text(s_barLbl[i], NEED_NAME[i]);
        lv_obj_align(s_barLbl[i], LV_ALIGN_TOP_MID, cx - 44, y - 2);
        s_bar[i] = lv_bar_create(s_screen);
        lv_obj_set_size(s_bar[i], 80, 10);
        lv_bar_set_range(s_bar[i], 0, 100);
        lv_obj_set_style_bg_color(s_bar[i], lv_color_hex(0x2A2E34), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_bar[i], LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(s_bar[i], 5, LV_PART_MAIN);
        lv_obj_set_style_radius(s_bar[i], 5, LV_PART_INDICATOR);
        lv_obj_align(s_bar[i], LV_ALIGN_TOP_MID, cx + 33, y + 2);
    }

    s_action = label(s_screen, &lv_font_montserrat_26, INK, 0);
    lv_obj_align(s_action, LV_ALIGN_TOP_MID, 0, 338);
    s_dot = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_dot);
    lv_obj_set_size(s_dot, 14, 14);
    lv_obj_set_style_radius(s_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_dot, LV_OPA_COVER, 0);
    lv_obj_align(s_dot, LV_ALIGN_TOP_MID, 0, 324);
    lv_obj_add_flag(s_dot, LV_OBJ_FLAG_HIDDEN);
    s_pos = label(s_screen, &lv_font_montserrat_12, FAINT, 0);
    lv_obj_align(s_pos, LV_ALIGN_TOP_MID, 0, 372);
    s_status = label(s_screen, &lv_font_montserrat_16, DIM, 280);
    lv_obj_align(s_status, LV_ALIGN_TOP_MID, 0, 392);
    return s_screen;
}

// Give back the timer and the art. Not onExit(): app_shell evicts a screen that is not shown,
// and a goodbye started from the web while it was off screen must still wait to be seen.
static void release_art() {
    s_shown = false;
    if (s_timer) { lv_timer_del(s_timer); s_timer = nullptr; }
    if (s_canvas) {
        lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);
        lv_canvas_set_buffer(s_canvas, s_dummy, 1, 1, LV_IMG_CF_TRUE_COLOR);
    }
    if (s_buf) { heap_caps_free(s_buf); s_buf = nullptr; }
}

void petview::destroy() {
    release_art();
    if (s_screen) { lv_obj_del(s_screen); s_screen = nullptr; }
    s_title = s_sub = s_canvas = s_action = s_dot = s_pos = s_status = nullptr;
    for (int i = 0; i < 4; ++i) s_bar[i] = s_barLbl[i] = nullptr;
}

void petview::onEnter() {
    s_shown = true;
    if (!s_buf) s_buf = (lv_color_t *)heap_caps_malloc((size_t)CW * CH * sizeof(lv_color_t),
                                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_canvas) {
        if (s_buf) {
            lv_canvas_set_buffer(s_canvas, s_buf, CW, CH, LV_IMG_CF_TRUE_COLOR);
            lv_obj_clear_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);   // no PSRAM: words and bars still work
        }
    }
    s_msgUntil = 0;
    s_offered = 0;
    if (!s_timer) s_timer = lv_timer_create(tick, FRAME_MS, nullptr);
    tick(nullptr);
}

void petview::onExit() {
    // Leaving mid-goodbye: it has been seen, so it is over rather than paused. The next egg
    // is waiting on return.
    if (s_endStart && pet_store::state().ending != pet::END_NONE) pet_store::finishEnding();
    s_endStart = 0;
    release_art();
}

void petview::onPress() {
    if (s_count <= 0 || s_sel >= s_count) return;
    const pet::Action a = s_list[s_sel];
    const int8_t stageBefore = pet_store::state().stage;
    const uint16_t ev = pet_store::act(a);
    show_events(ev, a, stageBefore);
    refresh_actions();
    refresh_words();
    render();
}

void petview::onTurn(int delta) {
    if (s_count <= 0 || !delta) return;
    s_sel = ((s_sel + delta) % s_count + s_count) % s_count;
    s_msgUntil = 0;   // a turn is a new question; the last answer can go
    refresh_words();
}

bool petview::shown() { return s_shown; }
const char *petview::selectedAction() {
    return (s_count > 0 && s_sel < s_count) ? action_label(s_list[s_sel], pet_store::state()) : "";
}
const char *petview::statusText() { return s_statusText; }
