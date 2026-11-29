#include "touch_input.h"
// The gesture rules below are shared by the device and the browser simulator
// (tools/build_web.sh), which feeds them the page's mouse or finger through
// touch_input::webPointer() instead of the CST9217. Only where the samples come from, the
// clock, and the panel rotation differ; what a tap, a drag and a swipe mean is this one
// copy, so a gesture that behaves in the browser behaves the same on the glass.
#if defined(ESP_PLATFORM) || defined(__EMSCRIPTEN__)
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "config.h"
#include "input_router.h"
#include "app_shell.h"
#include "radar_view.h"
#include "ui.h"
#include "update_ui.h"
#include "knob_help.h"
#include "wind_notice.h"
#if defined(ESP_PLATFORM)
#include <Arduino.h>
#include "touch_cst9217.h"
#include "display.h"
#else
#include <emscripten.h>
#endif

namespace {

// One I2C read per pass would cost about 1 ms of the loop for nothing: a finger does not
// move far in 15 ms, and gestures are judged over hundreds of them.
constexpr uint32_t POLL_MS      = 15;
// A lift has to be seen twice. touch_read() also returns false on an I2C hiccup, and one
// bad read in the middle of a drag would otherwise end it and fire a tap or swipe.
constexpr int      LIFT_READS   = 2;
constexpr uint32_t TAP_MAX_MS   = 450;
constexpr int      TAP_SLOP_PX  = 18;    // movement still counted as a tap
constexpr int      SWIPE_MIN_PX = 70;    // vertical travel that makes a swipe
constexpr uint32_t SWIPE_MAX_MS = 800;
constexpr int      DETENT_PX    = 38;    // drag distance per knob detent
// "Swipe up for the menu" only counts when it starts in the bottom band of the glass, like a
// phone's home gesture, on every screen. A swipe up anywhere else is a drag, a knob turn,
// so a stray upward drag never leaves the app.
constexpr int      EDGE_BAND_PX = 80;

bool     s_down = false;
bool     s_swallow = false;   // this touch woke the screen; act on none of it
bool     s_edge = false;      // began in the bottom band of the glass
bool     s_moved = false;
bool     s_scrolled = false;
int      s_lifts = 0;
uint32_t s_lastPoll = 0, s_downMs = 0;
int      s_x0 = 0, s_y0 = 0, s_x = 0, s_y = 0, s_yRef = 0;
uint32_t s_taps = 0, s_swipes = 0, s_detents = 0, s_touches = 0;
const char *s_last = "none";

bool scrolling_screen() { return app_shell::browsing() || app_shell::captured(); }

#if defined(ESP_PLATFORM)
uint32_t now_ms() { return millis(); }
bool read_point(uint16_t *x, uint16_t *y) { return touch_read(x, y); }
void note_activity() { display::noteActivity(); }
#else
// The browser build: the page's pointer, as webPointer() last left it, already in the
// 466 px coordinates the UI is drawn in. Read on the same 15 ms poll as the panel. A press
// is latched until one poll has seen it: a trackpad's tap-to-click can go down and up inside
// 15 ms, and a finger on glass never does.
bool     s_webDown = false, s_webLatched = false;
uint16_t s_webX = 0, s_webY = 0;
uint32_t now_ms() { return (uint32_t)emscripten_get_now(); }
bool read_point(uint16_t *x, uint16_t *y) {
    *x = s_webX; *y = s_webY;
    const bool down = s_webDown || s_webLatched;
    s_webLatched = false;
    return down;
}
void note_activity() {}   // the simulator never dims
#endif

// Panel coordinates to the coordinates the UI was drawn in. display::setRotation turns the
// picture clockwise by any angle, so a point on the glass is the drawn point turned the
// same way; turning it back finds what is under the finger.
void to_ui(int &x, int &y) {
#if !defined(ESP_PLATFORM)
    (void)x; (void)y;   // the simulator's picture is never rotated
    return;
#else
    const uint16_t deg = display::rotation();
    if (deg == 0) return;
    const float r = -deg * (float)M_PI / 180.0f;
    const float cx = SCREEN_W / 2.0f, cy = SCREEN_H / 2.0f;
    const float dx = x - cx, dy = y - cy;
    x = (int)lroundf(cx + dx * cosf(r) - dy * sinf(r));
    y = (int)lroundf(cy + dx * sinf(r) + dy * cosf(r));
#endif
}

void on_tap(int x, int y) {
    ++s_taps; s_last = "tap";
    // A notice that wants acknowledging takes the tap, the same as it takes a push.
    if (update_ui::awaitingAck() || knob_help::showing()) { input_router::dispatch(0, true); return; }
    if (ui_touch_card_showing()) { ui_touch_card_hide(); return; }
    if (!scrolling_screen() && !wind_notice::showing() &&
        app_shell::index() == app_shell::APP_FLIGHT) {
        const int hit = radar::hitTest(x, y);
        if (hit >= 0) ui_touch_card_show(hit);
        // Empty sky does nothing, as the push does nothing on this screen.
        return;
    }
    input_router::dispatch(0, true);
}

void on_release(uint32_t now) {
    const int dx = s_x - s_x0, dy = s_y - s_y0;
    const uint32_t held = now - s_downMs;
    if (!s_moved && held <= TAP_MAX_MS) { on_tap(s_x0, s_y0); return; }
    const bool swipeUp = dy <= -SWIPE_MIN_PX && abs(dy) * 2 > abs(dx) * 3 && held <= SWIPE_MAX_MS;
    if (swipeUp && !s_scrolled && s_edge) {
        ++s_swipes; s_last = "swipe up";
        ui_touch_card_hide();
        input_router::openMenu();
    }
}

}  // namespace

void touch_input::begin() {
#if defined(ESP_PLATFORM)
    touch_begin();
#endif
}

bool touch_input::poll(bool screenIdle) {
    // A card left up over anything but the Flight Tracker scope is a card nobody can see
    // to dismiss. Enforced here, every pass, rather than at each way of leaving the screen.
    if (ui_touch_card_showing() &&
        (app_shell::browsing() || app_shell::index() != app_shell::APP_FLIGHT))
        ui_touch_card_hide();

    const uint32_t now = now_ms();
    if (now - s_lastPoll < POLL_MS) return s_down;
    s_lastPoll = now;

    uint16_t rx, ry;
    const bool pressed = read_point(&rx, &ry);
    if (pressed) {
        int x = rx, y = ry;
        to_ui(x, y);
        s_lifts = 0;
        if (!s_down) {
            s_down = true;
            ++s_touches;
            s_swallow = screenIdle;
            s_moved = s_scrolled = false;
            s_downMs = now;
            s_x0 = s_x = x; s_y0 = s_y = s_yRef = y;
            s_edge = y >= SCREEN_H - EDGE_BAND_PX;
            return true;
        }
        s_x = x; s_y = y;
        if (abs(s_x - s_x0) > TAP_SLOP_PX || abs(s_y - s_y0) > TAP_SLOP_PX) s_moved = true;
        // Live scrolling: one detent per DETENT_PX of vertical travel, delivered as the
        // finger moves rather than on lift, so a list follows the finger. Finger up is a
        // turn left, finger down a turn right.
        // Every screen, as the knob works on every screen: a drag is a turn wherever a turn
        // means something (the clock's face, the tracker's selection, the pet...). Only a
        // drag from the bottom band is held back, because that one may be a swipe for the menu.
        if (!s_swallow && !s_edge && abs(s_y - s_y0) > abs(s_x - s_x0)) {
            const int steps = (s_y - s_yRef) / DETENT_PX;
            if (steps != 0) {
                s_yRef += steps * DETENT_PX;
                s_scrolled = true;
                s_detents += abs(steps); s_last = "scroll";
                note_activity();
                input_router::dispatch(steps, false);
            }
        }
        return true;
    }
    if (!s_down) return false;
    if (++s_lifts < LIFT_READS) return true;
    s_down = false;
    if (!s_swallow) on_release(now);
    return true;
}

#if defined(__EMSCRIPTEN__)
void touch_input::webPointer(bool down, int x, int y) {
    if (down && !s_webDown) s_webLatched = true;
    s_webDown = down;
    s_webX = (uint16_t)(x < 0 ? 0 : (x >= SCREEN_W ? SCREEN_W - 1 : x));
    s_webY = (uint16_t)(y < 0 ? 0 : (y >= SCREEN_H ? SCREEN_H - 1 : y));
}
void touch_input::describe(char *out, unsigned cap) {
    snprintf(out, cap, "down %d  at %d,%d (start %d,%d)\n"
             "touches %lu  taps %lu  swipes %lu  detents %lu  last %s\n",
             s_down ? 1 : 0, s_x, s_y, s_x0, s_y0,
             (unsigned long)s_touches, (unsigned long)s_taps, (unsigned long)s_swipes,
             (unsigned long)s_detents, s_last);
}
#else
void touch_input::describe(char *out, unsigned cap) {
    uint8_t raw[10]; uint32_t bus, bad, reads;
    touch_debug(raw, &bus, &bad, &reads);
    uint8_t good[10]; uint32_t goodN; int intLvl;
    touch_debug_good(good, &goodN, &intLvl);
    const int used = snprintf(out, cap,
             "good %lu  INT pin %d\n"
             "last good %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n",
             (unsigned long)goodN, intLvl,
             good[0], good[1], good[2], good[3], good[4], good[5], good[6], good[7], good[8], good[9]);
    if (used < 0 || (unsigned)used >= cap) return;
    out += used; cap -= used;
    snprintf(out, cap,
             "reads %lu  bus-fails %lu  bad-frames %lu\n"
             "raw %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n"
             "down %d  at %d,%d (start %d,%d)\n"
             "touches %lu  taps %lu  swipes %lu  detents %lu  last %s\n",
             (unsigned long)reads, (unsigned long)bus, (unsigned long)bad,
             raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7], raw[8], raw[9],
             s_down ? 1 : 0, s_x, s_y, s_x0, s_y0,
             (unsigned long)s_touches, (unsigned long)s_taps, (unsigned long)s_swipes,
             (unsigned long)s_detents, s_last);
}
#endif

#else
void touch_input::describe(char *out, unsigned cap) { if (cap) out[0] = 0; }
void touch_input::begin() {}
bool touch_input::poll(bool) { return false; }
#endif
