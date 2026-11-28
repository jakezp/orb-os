#pragma once
// The voice Assistant's engine: listen, send the recording to Dave on the home Mac, show and
// speak the answer. Dave does the hearing (Apple's on-device recogniser), the thinking (the
// owner's Antigravity or ChatGPT subscription) and the voice; this side records, signs (via
// dave_link) and plays. The screen is assistant_view.
//
// Threads: the screen (core 1) calls open/close/press/turn and reads the getters; everything
// that waits on the microphone or the network runs on this module's own task on core 0, so a
// slow answer never stalls the scope or the clock.
//
// Device only. The simulator gets a stand-in that says so.
#include <stddef.h>
#include <stdint.h>

namespace assistant {
    enum class Stage : uint8_t {
        Unpaired,    // no Dave yet: a push starts pairing
        Pairing,     // dave_link is finding Dave / showing the code
        Idle,        // ready: a push listens
        Listening,   // recording; stops by itself after a pause, or on a push
        Thinking,    // Dave is hearing and answering
        Speaking,    // playing the answer (the text is up too); a push stops it
        Answered,    // done; the text stays up
        Error,       // the message says what went wrong; a push tries again
    };

    void open();          // the screen came up: a fresh conversation
    void close();         // the screen went away: stop listening/speaking
    void press();         // push or tap
    void turn(int dir);   // switch provider (when not busy)

    Stage       stage();
    int         level();                // microphone level 0..100 while listening
    const char *providerName();         // "Gemini" / "ChatGPT"
    uint32_t    version();              // bumps whenever anything on screen should change
    // Copies of the question, the answer and the status line (ASCII, ready to draw).
    void texts(char *q, size_t qCap, char *a, size_t aCap, char *status, size_t sCap);
}
