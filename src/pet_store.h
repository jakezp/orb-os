#pragma once
// The Pet app's one living pet: its state, its clock, and its place in NVS.
//
// The pet lives whether or not its screen is up. main.cpp (and sim_main.cpp) call loop() on
// every pass of the main loop; it moves the pet on one minute at a time, applies switched-off
// time once the wall clock is known, and writes to NVS no more than once a minute (see
// pet::shouldSave). pet_view.cpp only draws it and turns knob presses into act().
//
// NVS namespace "orbpet" (not "capsuleradar", so Settings and the pet can be reset apart):
//   state  blob, pet::State (versioned; a blob of any other size or version starts a new egg)
//   snd    bool, the Pet sounds toggle (Settings > Sound > Pet sounds), default on
// The simulator keeps the same state in memory only.
#include <stdint.h>
#include "pet_rules.h"

namespace pet_store {
    void begin();
    // Every main-loop pass. `onScreen`: the Pet app is the one showing, so the full-speed
    // rules apply and the pet's sounds may play.
    void loop(bool onScreen);

    const pet::State &state();
    uint16_t act(pet::Action a);   // returns pet::Event bits; plays the sound for them
    void finishEnding();           // the screen has finished the goodbye: lay the next egg
    void release();                // let the current pet go (web), the screen plays the goodbye
    void newEgg();                 // start over with a fresh egg, keeping the streak (web)
    void wipe();                   // forget everything (factory reset)

    // Events from ticks since the last call (a hatch, a level, a mistake), for the screen.
    uint16_t takeEvents();

    bool soundOn();
    void setSound(bool on);
    void previewSound();           // the happy chirp, for Settings when the switch goes on

    // For /pet and the simulator's self-test.
    uint32_t saves();              // NVS writes since boot
    bool clockKnown();             // switched-off time has been applied (or there was none)
    uint32_t today();              // local day number, 0 when the clock is unset
    // Test hook (simulator): move the pet on n minutes now, as if they had passed.
    void advance(uint32_t minutes, bool live);
    // Test hook (simulator --petshot): put a given pet on the screen. Not saved.
    void replaceForTest(const pet::State &s);
}
