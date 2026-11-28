#pragma once
// Which aircraft are "worth looking up for", and why. Portable (no Arduino, no LVGL), so the
// host test can hold the rules still; main.cpp owns the banner, the sound and the timing.
//
// Order matters: an emergency outranks everything else the same aircraft might also be.
// Ported from Techtobi83/orb-os 2.24.0 (032fdc016a).
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "config.h"

enum SpecialKind {
    SPECIAL_NONE = 0,
    SPECIAL_EMERGENCY,   // squawk 7700 / 7600 / 7500: the urgent sound, a red border
    SPECIAL_TYPE,        // a rare type: A380, An-124, Beluga, Dreamlifter, 747, B-52 ...
    SPECIAL_RESCUE,      // German air rescue, "Christoph nn", callsign CHXnn
    SPECIAL_MILITARY,    // the feed's military flag
    SPECIAL_LOW,         // a low pass: below SPECIAL_LOW_FT within SPECIAL_LOW_KM of home
};

struct SpecialType { const char *icao; const char *label; };
// ICAO type designators. Short on purpose: each should be a genuine "come and look".
static const SpecialType SPECIAL_TYPES[] = {
    { "A388", "Airbus A380" },  { "A124", "Antonov An-124" }, { "A225", "Antonov An-225" },
    { "BLCF", "Dreamlifter" },  { "A3ST", "Airbus Beluga" },  { "A337", "Beluga XL" },
    { "B741", "Boeing 747" },   { "B742", "Boeing 747" },     { "B743", "Boeing 747" },
    { "B744", "Boeing 747" },   { "B748", "Boeing 747-8" },   { "B52",  "B-52" },
    { "C5M",  "C-5 Galaxy" },   { "A400", "Airbus A400M" },   { "C17",  "C-17" },
    { "U2",   "U-2" },          { "E3TF", "AWACS" },          { "E3CF", "AWACS" },
};

// `type` and `flight` may be empty, never null. `label` gets the banner's first line.
inline SpecialKind special_classify(int squawk, const char *type, const char *flight,
                                    bool military, bool onGround, float altBaroFt,
                                    double distKm, char *label, size_t n) {
    if (n) label[0] = 0;
    switch (squawk) {
        case 7700: snprintf(label, n, "EMERGENCY 7700");     return SPECIAL_EMERGENCY;
        case 7600: snprintf(label, n, "RADIO FAILURE 7600"); return SPECIAL_EMERGENCY;
        case 7500: snprintf(label, n, "HIJACK 7500");        return SPECIAL_EMERGENCY;
        default: break;
    }
    for (const SpecialType &t : SPECIAL_TYPES)
        if (type[0] && strcmp(type, t.icao) == 0) { snprintf(label, n, "%s", t.label); return SPECIAL_TYPE; }
    if (strncmp(flight, "CHX", 3) == 0) { snprintf(label, n, "Rescue helicopter"); return SPECIAL_RESCUE; }
    if (military) { snprintf(label, n, "Military"); return SPECIAL_MILITARY; }
    if (!onGround && !isnan(altBaroFt) && altBaroFt > 0 && altBaroFt < SPECIAL_LOW_FT
        && distKm <= SPECIAL_LOW_KM) {
        snprintf(label, n, "Low pass %d ft", (int)altBaroFt);
        return SPECIAL_LOW;
    }
    return SPECIAL_NONE;
}
