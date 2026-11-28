#pragma once
// Night mode's two rules, kept apart from main.cpp so the host test can hold them still.
// Portable: no Arduino, no clock. main.cpp asks the clock and feeds the hour in.
//
// While night mode is active (Settings > Display > Night, or /night on the web):
//   - the panel runs at no more than half the owner's brightness (night_cap_brightness),
//     applied in applyBrightness() so idle dimming and face-down sleep still go on top;
//   - every automatic sound is silent (audio_set_night, one test in audio.cpp), and a
//     spoken answer the person asked for plays at no more than NIGHT_VOICE_MAX_PCT.

// Is `hour` (0..23) inside the window [from, to)? A window can run over midnight
// (22 -> 7). from == to is an empty window: never night, rather than all day, so cycling
// the hours on the knob cannot pass through a setting that silences the Orb around the clock.
inline bool night_window_active(int hour, int from, int to) {
    if (from == to) return false;
    if (from < to) return hour >= from && hour < to;
    return hour >= from || hour < to;
}

// Half the owner's level, never below the 8 the Settings slider stops at, and never
// brighter than they set it.
inline int night_cap_brightness(int b) {
    int h = b / 2;
    if (h < 8) h = 8;
    return h < b ? h : b;
}
