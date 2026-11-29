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

    // The wake word: a core-0 task listens all the time (except while the Assistant itself is
    // listening, thinking or speaking) and, on the word, opens the Assistant and starts a
    // question. On by default; "wake off" over the cable, or setWake(false), turns it off.
    void begin();         // setup(), after audio and dave_link
    void tick();          // loop(): acts on a detection (switches app; core 1 only)
    void setWake(bool on);
    bool wakeOn();
    const char *wakeWord();
    bool setWakeModel(int idx);   // 0 Hey Jarvis, 1 Hey Dave; saved, takes effect after a restart
    int  wakeModel();             // the one listening now
    void setWakeDry(bool on);     // detections log only (not saved)
    bool wakeDry();   // what to say, e.g. "Hey Jarvis"
    bool wakeAvailable();     // the detector is running (false: setWake has nothing to switch)
    // The spoken answers' own volume, 5..100 (NVS "avol"). The write to flash is deferred to
    // tick() in loop(), the same path a turn during an answer takes.
    int  voiceVolume();
    void setVoiceVolume(int pct, bool save);
    bool wakeSelfTest(char *json, size_t cap);   // a recorded "Hey Jarvis" straight into the detector
    void pauseWake(bool on);  // hold the listener off the microphone (diagnostics)
    void setWakeGain(int g);  // software gain on the wake word's audio (1..32), saved
    int  wakeGain();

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
#if !defined(ARDUINO)
    // Simulator only: which stage the stand-in shows (0 error, 1 idle, 2 listening,
    // 3 answered, 4 unpaired), so --pagesshot can photograph each look of the screen.
    void simDemo(int which);
#endif
}
