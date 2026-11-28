#pragma once
// Touchscreen gestures, mapped onto what the knob already does. Device only.
//
// The Orb was designed knob-first and still is: every screen works from the knob alone, and
// nothing here adds a capability the knob lacks. Touch is a second way to make the same
// inputs, routed through input_router so a screen cannot tell which one it got.
//
//   tap                  -> knob push. On Flight Tracker, a tap on an aircraft opens its
//                           detail card instead, and the next tap anywhere closes it.
//   swipe up             -> rock (opens the app menu). On a screen that scrolls (the menu,
//                           Settings), only a swipe that starts at the bottom edge does this.
//   drag up / down       -> knob turn left / right, one detent per DETENT_PX, on the screens
//                           that scroll.
//
// A touch that lands while the screen is dimmed only wakes it, and is otherwise ignored, so
// a tap in the dark cannot select or change anything.
namespace touch_input {
    void begin();
    // Call every loop pass. screenIdle: the screen is dimmed for inactivity. Returns true
    // when a finger is on the glass or has just lifted, for the caller's wake/idle logic.
    bool poll(bool screenIdle);
    // One line per field, for the /touch diagnostics route.
    void describe(char *out, unsigned cap);
}
