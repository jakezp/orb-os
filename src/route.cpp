// Shared route state. std::mutex works on both ESP32 (Arduino/FreeRTOS) and the
// native simulator, so the same code guards the cross-thread access on the device.
#include "route.h"
#include <string.h>
#include <stdio.h>
#include <mutex>

// Retry policy for a failed lookup. Kept here rather than in config.h so the host test can
// include this file alone.
#ifndef ROUTE_RETRY_MAX
#define ROUTE_RETRY_MAX     3        // retries after the first failure, then give up
#endif
#ifndef ROUTE_RETRY_BASE_MS
#define ROUTE_RETRY_BASE_MS 5000UL   // first wait; x3 each time: 5 s, 15 s, 45 s
#endif

static std::mutex s_m;
static char s_want[12]     = "";   // callsign the UI asked about
static char s_doneCall[12] = "";   // callsign the stored result belongs to
static char s_from[40]     = "";
static char s_to[40]       = "";
static char     s_failCall[12] = "";   // callsign the failure count belongs to
static uint8_t  s_fails        = 0;
static uint32_t s_retryAt      = 0;    // millis() before which s_failCall is not due

void route_request(const char *callsign) {
    std::lock_guard<std::mutex> g(s_m);
    snprintf(s_want, sizeof(s_want), "%s", callsign ? callsign : "");
}

bool route_pending(char *callOut, size_t n, uint32_t nowMs) {
    std::lock_guard<std::mutex> g(s_m);
    if (s_want[0] && strcmp(s_want, s_doneCall) != 0) {
        // Signed difference so the test survives millis() wrapping at 49 days.
        if (s_fails && strcmp(s_want, s_failCall) == 0 && (int32_t)(nowMs - s_retryAt) < 0)
            return false;
        snprintf(callOut, n, "%s", s_want);
        return true;
    }
    return false;
}

// Fold UTF-8 Latin accents (á, ñ, ü...) to ASCII so the LVGL font can render them
// (Montserrat has no accented glyphs -> they would show as a missing-glyph box).
static void ascii_fold(const char *in, char *out, size_t n) {
    size_t o = 0;
    for (size_t i = 0; in && in[i] && o + 1 < n;) {
        const unsigned char c = (unsigned char)in[i];
        if (c < 0x80) { out[o++] = in[i++]; continue; }
        if (c == 0xC3 && in[i + 1]) {            // Latin-1 Supplement
            const unsigned char d = (unsigned char)in[i + 1];
            char r;
            if      (d >= 0x80 && d <= 0x85) r = 'A';
            else if (d >= 0xA0 && d <= 0xA5) r = 'a';
            else if (d == 0x87)              r = 'C';
            else if (d == 0xA7)              r = 'c';
            else if (d >= 0x88 && d <= 0x8B) r = 'E';
            else if (d >= 0xA8 && d <= 0xAB) r = 'e';
            else if (d >= 0x8C && d <= 0x8F) r = 'I';
            else if (d >= 0xAC && d <= 0xAF) r = 'i';
            else if (d == 0x91)              r = 'N';
            else if (d == 0xB1)              r = 'n';
            else if (d >= 0x92 && d <= 0x96) r = 'O';
            else if (d >= 0xB2 && d <= 0xB6) r = 'o';
            else if (d >= 0x99 && d <= 0x9C) r = 'U';
            else if (d >= 0xB9 && d <= 0xBC) r = 'u';
            else if (d == 0x9F)              r = 's';   // ß
            else                             r = '?';
            out[o++] = r; i += 2; continue;
        }
        ++i;                                     // other multibyte: skip the sequence
        while ((unsigned char)in[i] >= 0x80 && (unsigned char)in[i] < 0xC0) ++i;
    }
    out[o] = 0;
}

void route_store(const char *callsign, const char *from, const char *to) {
    std::lock_guard<std::mutex> g(s_m);
    snprintf(s_doneCall, sizeof(s_doneCall), "%s", callsign ? callsign : "");
    if (callsign && strcmp(callsign, s_failCall) == 0) { s_failCall[0] = 0; s_fails = 0; }
    ascii_fold(from, s_from, sizeof(s_from));
    ascii_fold(to,   s_to,   sizeof(s_to));
}

bool route_get(const char *callsign, char *from, size_t fn, char *to, size_t tn) {
    std::lock_guard<std::mutex> g(s_m);
    if (callsign && s_doneCall[0] && strcmp(callsign, s_doneCall) == 0) {
        snprintf(from, fn, "%s", s_from);
        snprintf(to, tn, "%s", s_to);
        return true;
    }
    return false;
}

// A FAILED lookup is not an unknown route. Both used to be stored the same way, as an empty
// answer, so an aircraft whose one lookup hit a timeout or a WiFi blip showed no "from -> to"
// line for as long as it stayed selected. Only the service's own empty answer is final now
// (port of Techtobi83/orb-os 2.22.15, with a growing wait instead of a fixed 5 s).
bool route_failed(const char *callsign, uint32_t nowMs) {
    if (!callsign || !callsign[0]) return false;
    bool gaveUp = false;
    {
        std::lock_guard<std::mutex> g(s_m);
        if (strcmp(callsign, s_failCall) != 0) {
            snprintf(s_failCall, sizeof(s_failCall), "%s", callsign);
            s_fails = 0;
        }
        if (s_fails >= ROUTE_RETRY_MAX) {
            gaveUp = true;
        } else {
            uint32_t wait = ROUTE_RETRY_BASE_MS;
            for (uint8_t i = 0; i < s_fails; ++i) wait *= 3;
            ++s_fails;
            s_retryAt = nowMs + wait;
        }
    }
    if (gaveUp) route_store(callsign, "", "");   // stop asking this session
    return gaveUp;
}
