#pragma once
// The Orb's side of the Dave protocol. Device only.
//
// Dave is a Mac app on the home network that answers questions through the owner's own AI
// subscriptions. This module finds it (Bonjour, _davefamily._tcp), pairs with it, and signs
// every request. The wire format is described at the top of OrbProtocol.swift in the Dave
// repository, and the two must change together:
//
//   pairing   X25519 between a fresh Orb key and Dave's, then HKDF-SHA256 to a 32-byte key K
//             and a four-digit code. Both screens show the code; the owner approves on the Mac
//             only if they match, which is what stops a machine in the middle.
//   requests  HMAC-SHA256(K) over method, target, a strictly increasing counter, the time and
//             a hash of the body. Replies come back signed the same way and are checked.
//   routes    (the full list, statuses and fields are in OrbProtocol.swift)
//             POST /orb/v1/warm?provider=&new=1  as listening starts; answers at once
//             POST /orb/v1/listen  speech has started: {id} of a session to stream it into
//             POST /orb/v1/listen/<id>/<seq>  the next chunk of the recording, raw 16 kHz 16-bit
//                  mono PCM as audio/L16;rate=16000, seq from 0, at most 64000 bytes; anything
//                  but 200 (404 older Dave or unknown id, 409 order, 410 expired, 413 too much)
//                  and the Assistant sends the whole recording instead
//             POST /orb/v1/ask?provider=&new=1&stream=1  the WAV; with stream=1 the reply comes
//                  as soon as part 0 is being voiced: {audio, parts:-1, answer so far}
//             POST /orb/v1/ask?listen=<id>&chunks=<n>&...  a streamed question, with the audio
//                  not yet sent as an audio/L16 body; 412 means send the WAV after all
//             GET  /orb/v1/audio/<id>/<k>  part k as 16 kHz PCM; a signed 204 past the last one
//             GET  /orb/v1/answer/<id>[?wait=0]  the final text once the model is done
//
// K, the device id and the counter live in NVS. The counter is reserved in blocks so it never
// repeats across a reboot without writing flash on every request. The flash write happens in
// tick() (loop), never on the caller's task; a request that finds no reserved counter within
// 2 s fails (-14) rather than reuse one, so a burst of requests (a streamed question) should
// call reserveAhead() first.
//
// Threads: request() and the pairing job do network I/O and block, so they run on the worker
// task this module owns (core 0) or on another core-0 task with an internal-RAM stack (the
// Assistant's uploader). One request is on the wire at a time; the others wait for it. tick()
// is for loop() (core 1): it shows the pairing code and does the deferred NVS writes.
#include <stddef.h>
#include <stdint.h>

namespace dave_link {
    enum class State : uint8_t { Unpaired, Finding, Waiting, Paired, Failed };

    void begin();
    void tick();                       // loop(): the on-screen code during pairing

    State       state();
    bool        paired();
    const char *code();                // the four digits, while Waiting
    const char *lastError();           // plain words, for the screen or /dave
    const char *host();                // "192.168.1.139:8790", once known

    // Start pairing in the background: find Dave, exchange keys, show the code, wait for the
    // owner's approval (five minutes at most). False if a job is already running.
    bool startPairing(const char *deviceName);
    void forget();                     // drop the pairing (and its key) from NVS
    // Where Dave is, when Bonjour cannot see it (a different subnet). "192.168.1.139:8790".
    bool setHost(const char *hostPort);

    // One signed request. Blocks, so never from loop(). Returns the HTTP status, or a negative
    // value when nothing usable came back (no Dave, bad signature, out of memory). On success
    // *out is a PSRAM buffer the caller frees with dave_link::release(); it may be null when
    // the body is empty.
    int  request(const char *method, const char *target, const uint8_t *body, size_t len,
                 const char *contentType, uint8_t **out, size_t *outLen, uint32_t timeoutMs);
    void release(uint8_t *buf);
    // A signed POST with no body whose reply is only checked, never kept, with a short connect
    // (300 ms) and overall limit and no Bonjour retry: for the warm-up as listening starts,
    // which must not hold up the recording. Same thread rules as request().
    int  quickPost(const char *target, uint32_t timeoutMs);
    // Make sure at least `n` (up to 64) counter values are reserved past the current one, so a
    // burst of requests never waits for tick()'s flash write. Any task; returns at once.
    void reserveAhead(uint32_t n);
    // Where the last request's time went, in ms: connect, sending the body, waiting for the
    // reply's first line, reading the reply. For the Assistant's timing log. Shared by every
    // task that makes requests: read it straight after your own, with no other in flight.
    struct Timing { uint32_t connect, upload, wait, read; };
    Timing lastTiming();

    // Run `job` on dave_link's worker (core 0, internal-RAM stack), where request() may be
    // called. False if the worker is already busy. The Assistant's questions run this way.
    bool post(void (*job)());

    // Queue a signed ping on the worker task; the result lands in lastError() / state().
    bool ping();
    const char *lastPing();

    // Recompute fixed vectors from Dave's CryptoKit and compare. Fills `report`; true if all match.
    bool selfTest(char *report, size_t cap);
}
