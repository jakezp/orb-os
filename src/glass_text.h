#pragma once
// How wide a line of text may be at a given height on the round glass.
//
// The screen is a 466 px circle, so the room a line has depends on where it sits: the chord
// of the circle at the line's top or bottom edge, whichever is further from the centre. Every
// label that wraps or is cut to fit asks this, so the rule lives in one place (CLAUDE.md rule
// six) rather than as a hand-typed width beside each label. Those widths were what ran text
// off the glass: 340 px at 124 px above centre, 360 px across the bottom third of the
// Assistant, each right on a bare black screen and wrong inside a themed bezel.
//
// Two radii, because a themed Orb has less glass than a stock one. Stock draws on black to
// the edge, and STOCK_R is the 26 px margin the Settings wheel has always kept. A theme's
// plate paints a bezel round its glass, and the firmware cannot see where that bezel starts:
// Steam Punk's brass ring begins about 180 px out (measured from the simulator's render of
// its settings_plate.png, 2026-11-29), and text sized to the stock radius ran over it.
// THEMED_R is set just inside that and applies whenever a plate or glass layer is up.
#include <math.h>

namespace glass_text {

constexpr float STOCK_R  = 207.0f;   // 233 less the wheel's long-standing 26 px margin
constexpr float THEMED_R = 176.0f;   // inside a themed plate's bezel; see above

inline float radius(bool themedArt) { return themedArt ? THEMED_R : STOCK_R; }

// Widest a centred line may be when it spans y0..y1 (offsets from the screen centre, either
// order). A line that crosses the centre is narrowest at whichever edge is further out.
inline float width(float R, float y0, float y1) {
    const float e = fmaxf(fabsf(y0), fabsf(y1));
    return e >= R ? 0.0f : 2.0f * sqrtf(R * R - e * e);
}

} // namespace glass_text
