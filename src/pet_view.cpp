#include "pet_view.h"
#include "pet_store.h"
#include "pet_rules.h"
#include "pet_sprites.h"
#include "theme_style.h"     // pet_style.json, THEME_CAPS 58
#include "theme_font.h"      // font_pet_*.bin
#include "plate_sprite.h"    // pet_plate.png, pet_overlay.png and the sprite sheets
#include "glass_text.h"      // how wide a line may be at its height on the round glass
#include "curved_text.h"     // glow, pills and arcs, on the text canvas
#include "text_tokens.h"
#include "font_ladder.h"
#include "orb_text_case.h"
#include "psram.h"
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
// THEMED SINCE THEME_CAPS 58 (docs/pet.md, "Theming the Pet"). Everything a theme can say
// comes from theme_style::pet(), whose defaults are the exact places, sizes and inks this
// screen drew before, so a theme with no pet_style.json and no pet_* art draws the same
// screen it always did. Layers, back to front: the background colour, pet_plate.png, the
// stage, the bars and the words, the text canvas (only the lines that asked for a glow, a
// pill or a curve), pet_overlay.png.
//
// Memory: the screen is ~25 LVGL objects, built on first open in PSRAM (app_shell's
// orb_lv_ext_depth) and freed when app_shell evicts it. Everything large is taken on enter
// and given back on exit, so the Pet costs nothing while another app is up:
//   the stage canvas            300x170 RGB565   102 KB  always
//   pet_plate.png               466x466 RGB565   424 KB  when the theme ships one (0 if baked)
//   pet_overlay.png             466x466 +alpha   636 KB  when the theme ships one (0 if baked)
//   the text canvas             466x466 +alpha   636 KB  only when a line asks for glow/pill/curve
//   one line's sprite sheet     up to 1.5 MB, typically 18-170 KB, only the line on screen
//   pet_egg / poop / heart      small

namespace {

constexpr int CW = 300, CH = 170;            // the stage canvas
constexpr int SCALE = 9;                     // 16 px art -> 144 px
constexpr int SMALL_SCALE = 4;               // 8 px extras -> 32 px
constexpr int ART_SPAN = 144;                // how large a creature draws, compiled or not
constexpr int SCREEN = 466;
constexpr int STAGE_X = (SCREEN - CW) / 2;   // the stage's left edge on the dial
constexpr float SCREEN_CX = 233.0f, SCREEN_CY = 233.0f;   // the dial centre, what a curved line orbits
constexpr uint32_t FRAME_MS = 200;
constexpr uint32_t MSG_MS = 2600;
constexpr uint32_t HEART_MS = 1500, EAT_MS = 2400, EVOLVE_MS = 3200, ENDING_MS = 7000;
constexpr size_t SHEET_MAX_BYTES = 1600u * 1024u;   // 4x6 cells of 144 px, with alpha
constexpr size_t PROP_MAX_BYTES  = 64u * 64u * 3u;

lv_obj_t   *s_screen = nullptr;
lv_obj_t   *s_plateImg = nullptr, *s_glassImg = nullptr, *s_textCanvas = nullptr;
lv_obj_t   *s_title = nullptr, *s_sub = nullptr, *s_canvas = nullptr;
lv_obj_t   *s_bar[4] = {}, *s_barLbl[4] = {};
lv_obj_t   *s_action = nullptr, *s_dot = nullptr, *s_pos = nullptr, *s_status = nullptr;
lv_timer_t *s_timer = nullptr;
lv_color_t *s_buf = nullptr;                 // the stage's pixels
uint8_t    *s_textBuf = nullptr;             // the text canvas's pixels, when it is wanted
uint32_t    s_textHash = 0;                  // what the text canvas last drew
bool        s_shown = false;

// The theme's art. Each handle decodes on first ask and is given back on exit. The handles
// themselves live in PSRAM (about 400 bytes of internal RAM otherwise, which is what WiFi
// and TLS run out of), made on first use.
struct Art {
    plate_sprite::Plate plate { "pet_plate.png",   "pet_plate" };
    plate_sprite::Plate glass { "pet_overlay.png", "pet_overlay", true };
    plate_sprite::Plate sheet[pet::LINES] = {
        { "pet_ember.png", "pet_ember", true, SHEET_MAX_BYTES },
        { "pet_moss.png",  "pet_moss",  true, SHEET_MAX_BYTES },
        { "pet_tide.png",  "pet_tide",  true, SHEET_MAX_BYTES },
    };
    plate_sprite::Plate egg   { "pet_egg.png",   "pet_egg",   true, SHEET_MAX_BYTES };
    plate_sprite::Plate poop  { "pet_poop.png",  "pet_poop",  true, PROP_MAX_BYTES };
    plate_sprite::Plate heart { "pet_heart.png", "pet_heart", true, PROP_MAX_BYTES };
};
Art &art() { static Art &a = psram_static<Art>(); return a; }
const char *s_lastCreature = "";             // "theme" or "compiled", for the self-test

pet::Action s_list[pet::ACT_COUNT];
int         s_count = 0, s_sel = 0;
uint32_t    s_offered = 0;                   // bitmask of what was on offer last refresh

char        s_msg[72] = "";
uint32_t    s_msgUntil = 0, s_heartUntil = 0, s_eatUntil = 0, s_evolveUntil = 0, s_endStart = 0;
int8_t      s_evolveFrom = 0;
uint32_t    s_frame = 0;
int         s_x = 0, s_dir = 1;
char        s_statusText[96] = "";

const uint32_t BERRY[3] = { 0xE8503A, 0x4F7CF0, 0x58B868 };
const char *const BERRY_NAME[3] = { "red", "blue", "green" };

uint32_t now() { return lv_tick_get(); }
bool before(uint32_t until) { return until && (int32_t)(until - now()) > 0; }

void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(s_msg, sizeof(s_msg), fmt, ap);
    va_end(ap);
    s_msgUntil = now() + MSG_MS;
}

const char *name_of(const pet::State &p) { return pet::formName(p.line, p.stage); }

void show(lv_obj_t *o, bool on) {
    if (!o) return;
    if (on) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    else    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

const theme_style::PetText &slot(int i) { return theme_style::pet().text[i]; }

// The face a slot draws in: the theme's own when it shipped one, the ladder size otherwise.
const lv_font_t *slot_font(int i) {
    if (const lv_font_t *f = theme_font::pet_font(i)) return f;
    return font_ladder(slot(i).size);
}

// A line that wants a glow or a curve is drawn on the text canvas; the rest stay ordinary
// labels, which is what keeps a stock Pet pixel for pixel what it was. A pill on a plain
// line is the label's own background (LVGL blends the words over it). On the canvas it is
// curved_text's, whose "higher opacity wins" compositing drops every glyph pixel fainter
// than the pill: thin letters vanish into an opaque one. So a pill only goes to the canvas
// with a glow, which needs it there anyway.
bool on_canvas(const theme_style::PetText &t) { return t.glow > 0 || t.curved; }
constexpr int PILL_PAD_X = 8, PILL_PAD_Y = 2;   // curved_text's pill padding, so both look alike
bool label_pill(const theme_style::PetText &t) { return t.bgOpa > 0 && !on_canvas(t); }
bool wants_text_canvas() {
    for (int i = 0; i < theme_style::PET_SLOTS; ++i) if (slot(i).show && on_canvas(slot(i))) return true;
    return false;
}

bool themed_art() { return art().plate.buf || art().glass.buf; }

// Lines are fitted inside the glass (glass_text.h) whenever the theme says anything about
// the Pet. The stock screen is not: its title sits 34 px from the top, which is inside the
// panel but outside glass_text's stock radius (207), and fitting it there would cut
// "Cindermane" to "Cinder..." on every Orb that never asked for a theme. Stock keeps the
// layout it always had, pixel for pixel.
bool fitting() {
    if (themed_art() || theme_style::pet().fromTheme) return true;
    for (int i = 0; i < theme_style::PET_SLOTS; ++i) if (theme_font::pet_font(i)) return true;
    return false;
}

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

// A block of a theme's picture, alpha-blended onto whatever is on the stage already.
void blend(int x, int y, int w, int h, lv_color_t c, uint8_t a) {
    if (!s_buf || !a) return;
    if (a == 255) { fill(x, y, w, h, c); return; }
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > CW ? CW : x + w, y1 = y + h > CH ? CH : y + h;
    for (int yy = y0; yy < y1; ++yy) {
        lv_color_t *row = s_buf + yy * CW;
        for (int xx = x0; xx < x1; ++xx) row[xx] = lv_color_mix(c, row[xx], a);
    }
}

// The stage's background: the plate's own pixels where the stage sits over it, so the
// stage is a window onto the picture rather than a black box in front of it. The plate is
// drawn centred, so a plate of another size is offset the same way here.
void paint_backdrop() {
    const theme_style::Pet &pt = theme_style::pet();
    const lv_color_t bg = lv_color_hex(pt.bg);
    const uint8_t *px = art().plate.buf;
    if (!px) { fill(0, 0, CW, CH, bg); return; }
    const int pw = art().plate.dsc.header.w, ph = art().plate.dsc.header.h;
    const int offX = (SCREEN - pw) / 2, offY = (SCREEN - ph) / 2;
    for (int y = 0; y < CH; ++y) {
        lv_color_t *row = s_buf + y * CW;
        const int py = pt.stageY + y - offY;
        for (int x = 0; x < CW; ++x) {
            const int pxx = STAGE_X + x - offX;
            if (py < 0 || py >= ph || pxx < 0 || pxx >= pw) { row[x] = bg; continue; }
            const uint8_t *q = px + ((size_t)py * pw + pxx) * 2;
            lv_color_t c; c.full = (uint16_t)(q[0] | (q[1] << 8));
            row[x] = c;
        }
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

// ---- a theme's sprites --------------------------------------------------------------
//
// A sheet is a grid of square cells, spriteCell px each, read left to right and top to
// bottom; a cell is drawn whole-pixel at the sheet's scale, its bottom centre on the floor.
// docs/pet.md has the layouts. A cell the sheet does not have falls back as documented
// there, and a sheet the theme does not ship is the compiled art.

int sheet_scale() {
    const theme_style::Pet &pt = theme_style::pet();
    if (pt.spriteScale > 0) return pt.spriteScale;
    const int s = ART_SPAN / pt.spriteCell;
    return s < 1 ? 1 : s;
}

// Pixels of one cell, scaled and blended at (ox, oy) on the stage. False when the sheet
// has no such cell.
bool draw_cell(const plate_sprite::Plate &art, int col, int row, int ox, int oy, int scale,
               bool flip, bool dim) {
    const uint8_t *px = art.buf;
    if (!px) return false;
    const int cell = theme_style::pet().spriteCell;
    const int w = art.dsc.header.w, h = art.dsc.header.h;
    if (col < 0 || row < 0 || (col + 1) * cell > w || (row + 1) * cell > h) return false;
    for (int cy = 0; cy < cell; ++cy) {
        const uint8_t *src = px + ((size_t)(row * cell + cy) * w + (size_t)col * cell) * 3;
        for (int cx = 0; cx < cell; ++cx, src += 3) {
            const uint8_t a = src[2];
            if (!a) continue;
            lv_color_t c; c.full = (uint16_t)(src[0] | (src[1] << 8));
            if (dim) c = lv_color_mix(c, lv_color_black(), 102);   // 2/5, as the compiled art dims
            const int dx = flip ? cell - 1 - cx : cx;
            blend(ox + dx * scale, oy + cy * scale, scale, scale, c, a);
        }
    }
    return true;
}

// A single small picture (pet_poop.png, pet_heart.png), whole-pixel scaled up to about the
// 32 px the compiled ones draw at, never down.
int prop_scale(const plate_sprite::Plate &art) {
    const int big = art.dsc.header.w > art.dsc.header.h ? art.dsc.header.w : art.dsc.header.h;
    const int s = big ? 32 / big : 1;
    return s < 1 ? 1 : s;
}
void draw_prop(const plate_sprite::Plate &art, int ox, int oy, bool dim) {
    const uint8_t *px = art.buf;
    if (!px) return;
    const int w = art.dsc.header.w, h = art.dsc.header.h, sc = prop_scale(art);
    for (int y = 0; y < h; ++y) {
        const uint8_t *src = px + (size_t)y * w * 3;
        for (int x = 0; x < w; ++x, src += 3) {
            if (!src[2]) continue;
            lv_color_t c; c.full = (uint16_t)(src[0] | (src[1] << 8));
            if (dim) c = lv_color_mix(c, lv_color_black(), 102);
            blend(ox + x * sc, oy + y * sc, sc, sc, c, src[2]);
        }
    }
}

// The sheet for one line, and only that one: a theme's sheets can be large, and only one
// creature is ever on the stage.
const plate_sprite::Plate *line_sheet(int line) {
    for (int i = 0; i < pet::LINES; ++i) if (i != line) plate_sprite::release(art().sheet[i]);
    if (line < 0 || line >= pet::LINES) return nullptr;
    return plate_sprite::get(art().sheet[line]) ? &art().sheet[line] : nullptr;
}

void render() {
    if (!s_buf || !s_canvas) return;
    const pet::State &p = pet_store::state();
    const theme_style::Pet &pt = theme_style::pet();
    paint_backdrop();

    const int floorY = CH - pt.floorY;            // where feet stand, stage px
    Look lk = {};
    lk.dim = p.sleeping;
    const pet_art::Palette &pal = pet_art::PALETTES[p.line][p.rare ? 1 : 0];
    const int bob = (s_frame & 2) ? 0 : 3;        // a gentle bob
    int span = ART_SPAN, ox = 0, oy = 0;

    if (pet::isEgg(p)) {
        const plate_sprite::Plate *egg = plate_sprite::get(art().egg) ? &art().egg : nullptr;
        if (egg) { span = theme_style::pet().spriteCell * sheet_scale(); }
        const int wob = (s_frame % 6 == 0 && p.eggWarms) ? 3 : 0;   // a wobble once warmed
        ox = (CW - span) / 2 + wob;
        oy = floorY - span;
        bool drew = false;
        if (egg) {
            const int cell = pt.spriteCell;
            const int cols = egg->dsc.header.w / cell, rows = egg->dsc.header.h / cell;
            int col = p.eggWarms < 3 ? p.eggWarms : 3;
            if (col >= cols) col = cols - 1;                       // fewer cracks drawn: the last there is
            const int row = p.eggLine < rows ? p.eggLine : 0;      // one row serves every line
            drew = draw_cell(*egg, col, row, ox, oy, sheet_scale(), false, lk.dim);
        }
        if (!drew) {
            span = ART_SPAN;
            ox = (CW - span) / 2 + wob;
            oy = floorY - span;
            const pet_art::Palette &ep = pet_art::PALETTES[p.eggLine][0];
            draw_sprite(pet_art::EGG, ep, ox, oy, lk);
            for (int w = 0; w < p.eggWarms && w < 3; ++w)
                for (int i = 0; pet_art::EGG_CRACKS[w][i] >= 0 && i < 7; i += 2)
                    fill(ox + pet_art::EGG_CRACKS[w][i + 1] * SCALE, oy + pet_art::EGG_CRACKS[w][i] * SCALE,
                         SCALE, SCALE, lv_color_hex(pet_art::OUTLINE));
        }
        s_lastCreature = drew ? "theme" : "compiled";
    } else {
        int8_t stage = p.stage;
        // Growing up: flicker between the old form and the new one.
        if (before(s_evolveUntil) && (s_frame & 1)) stage = s_evolveFrom;
        const plate_sprite::Plate *sheet = line_sheet(p.line);
        if (sheet) span = pt.spriteCell * sheet_scale();
        ox = (CW - span) / 2 + s_x;
        oy = floorY - span + bob;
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
        bool drew = false;
        if (sheet) {
            // Columns: 0 as it is, 1 eyes shut (a blink, or asleep), 2 mouth open (eating),
            // 3 sad. Rows 0-2 the three forms, 3-5 the same in the rare colouring.
            const int rows = sheet->dsc.header.h / pt.spriteCell;
            int col = lk.eyesShut ? 1 : (lk.mouthOpen ? 2 : (lk.sad ? 3 : 0));
            const int row = stage + ((p.rare && rows >= pet::STAGES * 2) ? pet::STAGES : 0);
            drew = draw_cell(*sheet, col, row, ox, oy, sheet_scale(), lk.flip, lk.dim) ||
                   (col != 0 && draw_cell(*sheet, 0, row, ox, oy, sheet_scale(), lk.flip, lk.dim));
        }
        if (!drew) {
            span = ART_SPAN;
            ox = (p.ending != pet::END_NONE && s_endStart) ? ox : (CW - span) / 2 + s_x;
            oy = floorY - span + bob;
            draw_sprite(pet_art::FORMS[p.line][stage], pal, ox, oy, lk);
        }
        s_lastCreature = drew ? "theme" : "compiled";
        if (before(s_heartUntil) || (p.ending == pet::END_FAREWELL && (s_frame & 2))) {
            const int lift = (s_frame & 1) ? 4 : 0;
            if (plate_sprite::get(art().heart)) {
                // Centred where the compiled heart's centre sits: 8 px in from the creature's
                // right edge, 8 px below its top.
                const int sc = prop_scale(art().heart);
                const int hw = art().heart.dsc.header.w * sc, hh = art().heart.dsc.header.h * sc;
                draw_prop(art().heart, ox + span - 8 - hw / 2, oy + 8 - hh / 2 - lift, false);
            } else {
                draw_small(pet_art::HEART, pet_art::HEART_BODY, 0xFFFFFF, ox + span - 24, oy - 8 - lift, false);
            }
        }
    }
    // Poops, along the floor at the edges, where the creature does not walk over them.
    if (plate_sprite::get(art().poop)) {
        const int sc = prop_scale(art().poop);
        const int w = art().poop.dsc.header.w * sc, h = art().poop.dsc.header.h * sc;
        const int px[3] = { 4, CW - 4 - w, 8 + w };
        for (int i = 0; i < p.poops && i < 3; ++i) draw_prop(art().poop, px[i], floorY + 2 - h, p.sleeping);
    } else {
        static const int POOP_X[3] = { 4, CW - 36, 40 };
        for (int i = 0; i < p.poops && i < 3; ++i)
            draw_small(pet_art::POOP, pet_art::POOP_BODY, pet_art::POOP_LIGHT, POOP_X[i], floorY + 2 - 32, p.sleeping);
    }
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

// ---- laying a line inside the glass ------------------------------------------------
//
// Every line is fitted to the room the round glass leaves at its own height (glass_text.h),
// on the shorter radius when a plate or glass is up, and inside any margins the theme
// stated. A line that does not fit wraps (the lines that may), steps down the compiled
// ladder (a stock face, single lines only), and is cut at a word with "..." last.

constexpr int LADDER[] = { 12, 14, 16, 18, 20, 22, 24, 26, 28, 32, 36, 40, 44, 48 };

struct Band { int L, R; };

// The span a line may use across screen rows y0..y1. capW is the slot's own old width
// (sub 320, status 280), the "work it out" default that a stated left/right margin replaces.
Band band(int y0, int y1, int x, int capW) {
    const theme_style::Pet &pt = theme_style::pet();
    const float gw = glass_text::width(glass_text::radius(themed_art()), (float)(y0 - SCREEN / 2),
                                       (float)(y1 - SCREEN / 2));
    Band b { (int)(SCREEN / 2 - gw / 2), (int)(SCREEN / 2 + gw / 2) };
    const bool stated = pt.marginLeft > 0 || pt.marginRight > 0;
    if (pt.marginLeft > 0 && b.L < pt.marginLeft) b.L = pt.marginLeft;
    if (pt.marginRight > 0 && b.R > SCREEN - pt.marginRight) b.R = SCREEN - pt.marginRight;
    if (!stated && capW > 0) {
        if (b.L < x - capW / 2) b.L = x - capW / 2;
        if (b.R > x + capW / 2) b.R = x + capW / 2;
    }
    return b;
}

// How wide a line anchored at x may be, given where it is anchored.
int room(int align, int x, const Band &b) {
    int w;
    if (align == 0) w = b.R - x;
    else if (align == 2) w = x - b.L;
    else w = 2 * ((x - b.L) < (b.R - x) ? (x - b.L) : (b.R - x));
    return w < 0 ? 0 : w;
}

struct Fit { const lv_font_t *font; int lines; int w; bool fits; };

// The smallest number of lines (up to maxLines) the text fits in at its height, trying
// smaller rungs of the ladder for a single stock line before giving up and cutting.
Fit fit(int i, const char *txt, int x, int y, int maxLines, int capW) {
    const theme_style::PetText &t = slot(i);
    const theme_style::Pet &pt = theme_style::pet();
    if (!fitting()) return { slot_font(i), capW ? maxLines : 1, capW, true };   // the stock layout
    int bottom = pt.marginBottom > 0 ? SCREEN - pt.marginBottom : SCREEN;
    // A line above the stage stops at it: the stage is opaque and drawn over the words, so a
    // second line wrapped down into it would be painted out.
    if (y < pt.stageY && bottom > pt.stageY) bottom = pt.stageY;
    const bool stock = theme_font::pet_font(i) == nullptr;
    const lv_font_t *first = slot_font(i);
    Fit fallback { first, 1, 0, false };
    int rung = -1;
    for (int k = 0; k < (int)(sizeof(LADDER) / sizeof(LADDER[0])); ++k) if (LADDER[k] == t.size) rung = k;
    for (int step = 0; step < 3; ++step) {
        const lv_font_t *f = first;
        if (step > 0) {
            if (!stock || maxLines > 1 || rung - step < 0) break;
            f = font_ladder(LADDER[rung - step]);
        }
        const int lh = lv_font_get_line_height(f);
        for (int n = 1; n <= maxLines; ++n) {
            const int y1 = y + n * lh;
            if (n > 1 && y1 > bottom + 2) break;
            const int w = room(t.align, x, band(y, y1, x, capW));
            if (w < 24) break;
            if (step == 0) { fallback.lines = n; fallback.w = w; }
            lv_point_t sz;
            lv_txt_get_size(&sz, txt, f, 0, 0, n == 1 ? LV_COORD_MAX : w, LV_TEXT_FLAG_NONE);
            if (n == 1 ? sz.x <= w : sz.y <= n * lh) return { f, n, w, true };
        }
    }
    if (fallback.w < 24) fallback.w = 24;
    return fallback;
}

// Cut `text` (in place, cap bytes) at a word with "..." so it fills at most maxLines lines
// of width w. Binary search over the length, as the Assistant does.
void cut_to_fit(char *text, size_t cap, const lv_font_t *f, int w, int maxLines) {
    const int lh = lv_font_get_line_height(f);
    lv_point_t sz;
    auto fits = [&](void) {
        lv_txt_get_size(&sz, text, f, 0, 0, maxLines == 1 ? LV_COORD_MAX : w, LV_TEXT_FLAG_NONE);
        return maxLines == 1 ? sz.x <= w : sz.y <= maxLines * lh;
    };
    if (fits() || cap < 8) return;
    const int n = (int)strlen(text);
    int lo = 0, hi = n < (int)cap - 4 ? n : (int)cap - 4;
    char saved[4];
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        memcpy(saved, text + mid, 4);
        memcpy(text + mid, "...", 4);
        const bool ok = fits();
        memcpy(text + mid, saved, 4);
        if (ok) lo = mid; else hi = mid - 1;
    }
    int keep = lo;
    for (int k = lo; k > lo - 16 && k > 0; --k) if (text[k] == ' ') { keep = k; break; }
    while (keep > 0 && text[keep - 1] == ' ') --keep;
    memcpy(text + keep, "...", 4);
}

// Break `text` into lines no wider than w, joined with '\n', for the text canvas (labels
// wrap themselves). Greedy, at spaces.
void wrap_lines(char *text, size_t cap, const lv_font_t *f, int w) {
    char out[160]; size_t o = 0; out[0] = 0;
    char line[160]; line[0] = 0;
    const char *p = text;
    while (*p) {
        while (*p == ' ') ++p;
        const char *e = p; while (*e && *e != ' ') ++e;
        if (e == p) break;
        char cand[160];
        snprintf(cand, sizeof(cand), "%s%s%.*s", line, line[0] ? " " : "", (int)(e - p), p);
        if (line[0] && lv_txt_get_width(cand, (uint32_t)strlen(cand), f, 0, LV_TEXT_FLAG_NONE) > w) {
            o += (size_t)snprintf(out + o, sizeof(out) - o, "%s%s", o ? "\n" : "", line);
            snprintf(line, sizeof(line), "%.*s", (int)(e - p), p);
        } else {
            snprintf(line, sizeof(line), "%s", cand);
        }
        if (o >= sizeof(out) - 1) break;
        p = e;
    }
    if (line[0] && o < sizeof(out) - 1) snprintf(out + o, sizeof(out) - o, "%s%s", o ? "\n" : "", line);
    snprintf(text, cap, "%s", out);
}

// One line's words and where it goes this frame.
struct Line { int slot; char text[128]; int x, y, maxLines, capW; bool visible; };

// What each label last showed, so a frame where nothing changed touches nothing: setting a
// label's width, mode or place invalidates it even when the value is the same, and the
// old screen only ever set text that had changed. Zeroed on entry to lay everything again.
uint32_t s_labelKey[9] = {};

uint32_t line_key(const Line &ln) {
    uint32_t h = 2166136261u;
    for (const char *c = ln.text; *c; ++c) { h ^= (uint8_t)*c; h *= 16777619u; }
    const int v[4] = { ln.x, ln.y, ln.visible ? 1 : 0, s_textBuf ? 1 : 0 };
    for (int x : v) { h ^= (uint32_t)x; h *= 16777619u; }
    return h ? h : 1u;
}

// Lay one line out as an LVGL label.
void put_label(lv_obj_t *l, const Line &ln, uint32_t &key) {
    if (!l) return;
    const uint32_t k = line_key(ln);
    if (k == key) return;
    key = k;
    const theme_style::PetText &t = slot(ln.slot);
    if (!ln.visible || !t.show || (on_canvas(t) && s_textBuf)) { show(l, false); return; }
    show(l, true);
    char txt[128];
    snprintf(txt, sizeof(txt), "%s", ln.text);
    const Fit f = fit(ln.slot, txt, ln.x, ln.y, ln.maxLines, ln.capW);
    if (!f.fits) cut_to_fit(txt, sizeof(txt), f.font, f.w, f.lines);
    if (lv_obj_get_style_text_font(l, 0) != f.font) lv_obj_set_style_text_font(l, f.font, 0);
    // A line that fits is sized to its words, except the two that always had a box of their
    // own (sub and status, capW): those keep a box, so a centred line lands on the same pixel.
    const bool content = f.lines == 1 && f.fits && (ln.capW == 0 || label_pill(t));   // a pill fits its words
    // A pill's padding sits outside the words, so the box grows by it and moves back by it:
    // the words land where they would without one.
    const int px = label_pill(t) ? PILL_PAD_X : 0, py = label_pill(t) ? PILL_PAD_Y : 0;
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, content ? LV_SIZE_CONTENT : f.w + 2 * px);
    if (strcmp(lv_label_get_text(l), txt) != 0) lv_label_set_text(l, txt);
    if (t.align == 0)      lv_obj_align(l, LV_ALIGN_TOP_LEFT, ln.x - px, ln.y - py);
    else if (t.align == 2) lv_obj_align(l, LV_ALIGN_TOP_RIGHT, ln.x - SCREEN + px, ln.y - py);
    else                   lv_obj_align(l, LV_ALIGN_TOP_MID, ln.x - SCREEN / 2, ln.y - py);
}

// The lines that asked for a glow, a pill or a curve, drawn on the full-dial text canvas
// through curved_text, the same code every other screen's glowing and curved text uses.
// Redrawn only when what it shows changed.
void put_canvas(const Line *lines, int n) {
    if (!s_textBuf || !s_textCanvas) return;
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; ++i) {
        const Line &ln = lines[i];
        const theme_style::PetText &t = slot(ln.slot);
        if (!ln.visible || !t.show || !on_canvas(t)) continue;
        for (const char *c = ln.text; *c; ++c) { h ^= (uint8_t)*c; h *= 16777619u; }
        h ^= (uint32_t)(ln.x * 31 + ln.y + i * 7919); h *= 16777619u;
    }
    if (h == s_textHash) return;
    s_textHash = h;
    memset(s_textBuf, 0, (size_t)SCREEN * SCREEN * 3);
    const curved_text::Target dst { s_textBuf, SCREEN, SCREEN };
    for (int i = 0; i < n; ++i) {
        const Line &ln = lines[i];
        const theme_style::PetText &t = slot(ln.slot);
        if (!ln.visible || !t.show || !on_canvas(t) || !ln.text[0]) continue;
        char txt[160];
        snprintf(txt, sizeof(txt), "%s", ln.text);
        const lv_color_t col = lv_color_hex(t.color), gcol = lv_color_hex(t.glowColor);
        if (t.curved) {
            // Not fitted to a width, an arc has none; held to 140 degrees of its circle so a
            // long line cannot run round past the sides and come back upside down.
            cut_to_fit(txt, sizeof(txt), slot_font(ln.slot), (int)(t.curveR * 2.44f), 1);
            curved_text::draw_arc(dst, slot_font(ln.slot), txt, SCREEN_CX, SCREEN_CY, (float)t.curveR,
                                  t.arcDeg, col, t.glow, gcol, (lv_opa_t)t.opa);
            continue;
        }
        const Fit f = fit(ln.slot, txt, ln.x, ln.y, ln.maxLines, ln.capW);
        if (!f.fits) cut_to_fit(txt, sizeof(txt), f.font, f.w, f.lines);
        if (f.lines > 1) wrap_lines(txt, sizeof(txt), f.font, f.w);
        int rows = 1;
        for (const char *c = txt; *c; ++c) rows += *c == '\n';
        const int lh = lv_font_get_line_height(f.font);
        curved_text::draw_straight(dst, f.font, txt, (float)ln.x, ln.y + rows * lh / 2.0f, col, t.glow, gcol,
                                   t.align, (lv_opa_t)t.opa, curved_text::pill_of(t));
    }
    lv_obj_invalidate(s_textCanvas);
}

// The need bars and their labels' anchors: two rows of two. Defaults reproduce the fixed
// layout exactly: each pair is centred barColGap/2 either side of the middle, the bar's
// left edge 7 px right of that centre, the label ending 8 px before the bar.
int bar_left(int i) {
    const theme_style::Pet &pt = theme_style::pet();
    const int cx = SCREEN / 2 + ((i % 2) ? pt.barColGap / 2 : -pt.barColGap / 2);
    return cx - 7;
}
int bar_row_y(int i) { return theme_style::pet().barsY + (i / 2) * theme_style::pet().barRowGap; }

void layout_bars() {
    const theme_style::Pet &pt = theme_style::pet();
    for (int i = 0; i < 4; ++i) {
        if (!s_bar[i]) continue;
        lv_obj_set_size(s_bar[i], pt.barW, pt.barH);
        lv_obj_set_style_bg_color(s_bar[i], lv_color_hex(pt.barTrack), LV_PART_MAIN);
        lv_obj_set_style_radius(s_bar[i], pt.barRadius, LV_PART_MAIN);
        lv_obj_set_style_radius(s_bar[i], pt.barRadius, LV_PART_INDICATOR);
        lv_obj_align(s_bar[i], LV_ALIGN_TOP_LEFT, bar_left(i), bar_row_y(i) + 2);
    }
    if (s_dot) lv_obj_align(s_dot, LV_ALIGN_TOP_MID, 0, pt.dotY);
}

// The inks, once per entry: a theme does not change while the screen is up, and setting a
// style every frame invalidates the label every frame.
void style_labels() {
    lv_obj_t *const byslot[theme_style::PET_SLOTS] = { s_title, s_sub, nullptr, s_action, s_pos, s_status };
    for (int i = 0; i < theme_style::PET_SLOTS; ++i) {
        const theme_style::PetText &t = slot(i);
        const lv_text_align_t al = t.align == 0 ? LV_TEXT_ALIGN_LEFT : (t.align == 2 ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_CENTER);
        lv_obj_t *one[4] = { byslot[i], nullptr, nullptr, nullptr };
        lv_obj_t **set = i == theme_style::PET_LABELS ? s_barLbl : one;
        for (int k = 0; k < 4; ++k) {
            if (!set[k]) continue;
            lv_obj_set_style_text_color(set[k], lv_color_hex(t.color), 0);
            lv_obj_set_style_text_opa(set[k], (lv_opa_t)t.opa, 0);
            lv_obj_set_style_text_align(set[k], al, 0);
            lv_obj_set_style_text_font(set[k], slot_font(i), 0);
            if (label_pill(t)) {
                lv_obj_set_style_bg_color(set[k], lv_color_hex(t.bg), 0);
                lv_obj_set_style_bg_opa(set[k], (lv_opa_t)t.bgOpa, 0);
                lv_obj_set_style_radius(set[k], t.radius, 0);
                lv_obj_set_style_pad_hor(set[k], PILL_PAD_X, 0);
                lv_obj_set_style_pad_ver(set[k], PILL_PAD_Y, 0);
            }
        }
    }
}

// Words for one slot: the theme's format (fmt) with the tokens below expanded, then ALL
// CAPS if asked. Tokens, for docs/pet.md:
//   {name}   the creature's name, or "Egg"      {level}  its level       {gen}  generation
//   {streak} days of care in a row             {sub}    the whole stock sub-line
//   {action} the chosen action with its "<  >"  {act}    the action alone
//   {pos}    "3 / 9"                            {status} the status line
//   {need}   the need's name (needNames), in the labels slot
void words_for(int i, char *out, size_t cap, const text_tokens::Tok *toks, size_t n) {
    text_tokens::expand(out, cap, slot(i).fmt, toks, n);
    if (slot(i).upper) orb_upper(out);
}

void refresh_words() {
    const pet::State &p = pet_store::state();
    const theme_style::Pet &pt = theme_style::pet();
    char sub[96], action[64], act[40], pos[16], level[8], gen[8], streak[8];
    if (pet::isEgg(p)) snprintf(sub, sizeof(sub), "Generation %u", (unsigned)p.generation);
    else snprintf(sub, sizeof(sub), "Lv %u%s%s", (unsigned)pet::level(p), p.rare ? "  -  rare colours" : "",
                  p.weight > 50 ? "  -  chubby" : "");
    if (p.streak >= 2 && !pet::isEgg(p)) {
        const size_t l = strlen(sub);
        snprintf(sub + l, sizeof(sub) - l, "  -  %u-day streak", (unsigned)p.streak);
    }
    snprintf(level, sizeof(level), "%u", (unsigned)pet::level(p));
    snprintf(gen, sizeof(gen), "%u", (unsigned)p.generation);
    snprintf(streak, sizeof(streak), "%u", (unsigned)p.streak);

    const uint8_t need[4] = { p.fullness, p.joy, p.energy, p.hygiene };
    for (int i = 0; i < 4; ++i) {
        if (!s_bar[i]) continue;
        if (lv_bar_get_value(s_bar[i]) != need[i]) lv_bar_set_value(s_bar[i], need[i], LV_ANIM_OFF);
        const uint32_t c = need[i] >= 50 ? pt.barHigh : (need[i] >= 25 ? pt.barMid : pt.barLow);
        lv_obj_set_style_bg_color(s_bar[i], lv_color_hex(c), LV_PART_INDICATOR);
        show(s_bar[i], pt.barsShow && !pet::isEgg(p));
    }

    act[0] = action[0] = pos[0] = 0;
    if (s_count > 0) {
        const pet::Action a = s_list[s_sel];
        snprintf(act, sizeof(act), "%s", action_label(a, p));
        snprintf(action, sizeof(action), s_count > 1 ? "<   %s   >" : "%s", act);
        const bool berry = a >= pet::ACT_BERRY_RED && a <= pet::ACT_BERRY_GREEN;
        if (berry) lv_obj_set_style_bg_color(s_dot, lv_color_hex(BERRY[a - pet::ACT_BERRY_RED]), 0);
        show(s_dot, berry && pt.dotShow);
        if (s_count > 1) snprintf(pos, sizeof(pos), "%d / %d", s_sel + 1, s_count);
    } else {
        show(s_dot, false);
    }
    compose_status(p, s_statusText, sizeof(s_statusText));

    text_tokens::Tok toks[] = {
        { "name", name_of(p) }, { "level", level }, { "gen", gen }, { "streak", streak },
        { "sub", sub }, { "action", action }, { "act", act }, { "pos", pos },
        { "status", s_statusText }, { "need", "" },
    };
    const size_t nt = sizeof(toks) / sizeof(toks[0]);

    using theme_style::PET_TITLE; using theme_style::PET_SUB; using theme_style::PET_LABELS;
    using theme_style::PET_ACTION; using theme_style::PET_POS; using theme_style::PET_STATUS;
    auto top = [&](int i) { const int y = slot(i).y; return y < pt.marginTop ? pt.marginTop : y; };
    Line lines[9] = {};
    int n = 0;
    auto add = [&](int i, int x, int y, int maxLines, int capW, bool visible) -> Line & {
        Line &ln = lines[n++];
        ln.slot = i; ln.x = x; ln.y = y; ln.maxLines = maxLines; ln.capW = capW; ln.visible = visible;
        words_for(i, ln.text, sizeof(ln.text), toks, nt);
        return ln;
    };
    add(PET_TITLE,  slot(PET_TITLE).x,  top(PET_TITLE),  1, 0,   true);
    add(PET_SUB,    slot(PET_SUB).x,    top(PET_SUB),    2, 320, true);
    add(PET_ACTION, slot(PET_ACTION).x, top(PET_ACTION), 1, 0,   s_count > 0);
    add(PET_POS,    slot(PET_POS).x,    top(PET_POS),    1, 0,   s_count > 1);
    add(PET_STATUS, slot(PET_STATUS).x, top(PET_STATUS), 3, 280, true);
    // The four need labels: anchored 8 px before their bar, by the slot's own alignment.
    const int lw = 58;   // the old label box, so a centred or left label sits where it did
    for (int i = 0; i < 4; ++i) {
        toks[nt - 1].val = pt.needNames[i];
        const int edge = bar_left(i) - 8;
        const int a = slot(PET_LABELS).align;
        const int x = a == 2 ? edge : (a == 1 ? edge - lw / 2 : edge - lw);
        add(PET_LABELS, x, bar_row_y(i) - 2, 1, 0, pt.barsShow && !pet::isEgg(p));
    }
    lv_obj_t *const lbl[9] = { s_title, s_sub, s_action, s_pos, s_status,
                               s_barLbl[0], s_barLbl[1], s_barLbl[2], s_barLbl[3] };
    for (int i = 0; i < n; ++i) put_label(lbl[i], lines[i], s_labelKey[i]);
    put_canvas(lines, n);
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

lv_obj_t *label(lv_obj_t *parent) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, "");
    return l;
}

lv_obj_t *picture(lv_obj_t *parent) {
    lv_obj_t *o = lv_img_create(parent);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    return o;
}

lv_color_t s_dummy[1];   // the canvases' buffer while the real ones are given back

// Take the theme's art for this visit: the plate behind, the glass in front, and the text
// canvas when a line wants one. Every layer is optional and each falls back on its own.
void art_acquire() {
    const theme_style::Pet &pt = theme_style::pet();
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(pt.bg), 0);
    if (const lv_img_dsc_t *d = plate_sprite::get(art().plate)) {
        lv_img_set_src(s_plateImg, d);
        lv_obj_center(s_plateImg);
        show(s_plateImg, true);
    }
    if (const lv_img_dsc_t *d = plate_sprite::get(art().glass)) {
        lv_img_set_src(s_glassImg, d);
        lv_obj_center(s_glassImg);
        show(s_glassImg, true);
    }
    if (wants_text_canvas() && !s_textBuf) {
        s_textBuf = (uint8_t *)heap_caps_malloc((size_t)SCREEN * SCREEN * 3, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_textBuf) {
            memset(s_textBuf, 0, (size_t)SCREEN * SCREEN * 3);
            lv_canvas_set_buffer(s_textCanvas, s_textBuf, SCREEN, SCREEN, LV_IMG_CF_TRUE_COLOR_ALPHA);
            show(s_textCanvas, true);
        } else {
            // Say so: the glowing lines come back as plain labels, which is a design not
            // being honoured, and nothing on the glass would say why.
            printf("[pet] text canvas alloc failed (%u KB); drawing every line plain\n",
                   (unsigned)((size_t)SCREEN * SCREEN * 3 / 1024));
        }
    }
    s_textHash = 0;
    memset(s_labelKey, 0, sizeof(s_labelKey));
}

void art_release() {
    if (s_plateImg) { show(s_plateImg, false); lv_img_set_src(s_plateImg, nullptr); }
    if (s_glassImg) { show(s_glassImg, false); lv_img_set_src(s_glassImg, nullptr); }
    if (s_textCanvas) {
        show(s_textCanvas, false);
        lv_canvas_set_buffer(s_textCanvas, s_dummy, 1, 1, LV_IMG_CF_TRUE_COLOR);
    }
    if (s_textBuf) { heap_caps_free(s_textBuf); s_textBuf = nullptr; }
    plate_sprite::release(art().plate);
    plate_sprite::release(art().glass);
    for (auto &a : art().sheet) plate_sprite::release(a);
    plate_sprite::release(art().egg);
    plate_sprite::release(art().poop);
    plate_sprite::release(art().heart);
    s_textHash = 0;
}

}  // namespace

lv_obj_t *petview::build() {
    if (s_screen) return s_screen;
    s_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(theme_style::pet().bg), 0);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    // Built in stacking order, back to front. Everything is made here, hidden, so it lands
    // in PSRAM with the rest of a lazy screen (orb_lv_ext_depth); onEnter only attaches art.
    s_plateImg = picture(s_screen);
    s_title = label(s_screen);
    s_sub = label(s_screen);

    s_canvas = lv_canvas_create(s_screen);
    lv_canvas_set_buffer(s_canvas, s_dummy, 1, 1, LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_size(s_canvas, CW, CH);
    lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < 4; ++i) {
        s_barLbl[i] = label(s_screen);
        s_bar[i] = lv_bar_create(s_screen);
        lv_bar_set_range(s_bar[i], 0, 100);
        lv_obj_set_style_bg_opa(s_bar[i], LV_OPA_COVER, LV_PART_MAIN);
    }

    s_action = label(s_screen);
    s_dot = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_dot);
    lv_obj_set_size(s_dot, 14, 14);
    lv_obj_set_style_radius(s_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_dot, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_dot, LV_OBJ_FLAG_HIDDEN);
    s_pos = label(s_screen);
    s_status = label(s_screen);

    s_textCanvas = lv_canvas_create(s_screen);
    lv_canvas_set_buffer(s_textCanvas, s_dummy, 1, 1, LV_IMG_CF_TRUE_COLOR);
    lv_obj_clear_flag(s_textCanvas, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(s_textCanvas, 0, 0);
    lv_obj_add_flag(s_textCanvas, LV_OBJ_FLAG_HIDDEN);
    s_glassImg = picture(s_screen);   // last: the glass is over everything

    style_labels();
    layout_bars();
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
    art_release();
}

void petview::destroy() {
    release_art();   // before the screen, which would otherwise delete the images under it
    if (s_screen) { lv_obj_del(s_screen); s_screen = nullptr; }
    // Every pointer into the deleted tree, or the next build() works on freed objects
    // (a missed reset is what crashed Settings on rebuild).
    s_title = s_sub = s_canvas = s_action = s_dot = s_pos = s_status = nullptr;
    s_plateImg = s_glassImg = s_textCanvas = nullptr;
    for (int i = 0; i < 4; ++i) s_bar[i] = s_barLbl[i] = nullptr;
    s_textBuf = nullptr;
    s_textHash = 0;
    memset(s_labelKey, 0, sizeof(s_labelKey));
    s_lastCreature = "";
}

void petview::onEnter() {
    s_shown = true;
    if (s_screen) art_acquire();
    if (!s_buf) s_buf = (lv_color_t *)heap_caps_malloc((size_t)CW * CH * sizeof(lv_color_t),
                                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_canvas) {
        lv_obj_align(s_canvas, LV_ALIGN_TOP_MID, 0, theme_style::pet().stageY);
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

void petview::themeReport(char *out, size_t cap) {
    snprintf(out, cap, "plate=%d glass=%d textCanvas=%d creature=%s fonts=%d%d%d%d%d%d",
             art().plate.buf != nullptr, art().glass.buf != nullptr, s_textBuf != nullptr, s_lastCreature,
             theme_font::pet_font(0) != nullptr, theme_font::pet_font(1) != nullptr,
             theme_font::pet_font(2) != nullptr, theme_font::pet_font(3) != nullptr,
             theme_font::pet_font(4) != nullptr, theme_font::pet_font(5) != nullptr);
}
