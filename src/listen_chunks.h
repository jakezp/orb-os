#pragma once
// How the Assistant streams a question to Dave while it is being asked (the uploader in
// assistant.cpp; the routes are in dave_link.h). Plain arithmetic on sample indexes into the
// recording, so tests/listen_chunks_test.cpp can check it on the host.
//
// The recorder keeps the whole question in one PSRAM buffer, as before; the uploader sends
// stretches of it from `start` while the recorder keeps writing past them, and /ask carries
// whatever is left. Nothing is ever moved inside the buffer while the uploader runs.
namespace listen_chunks {

constexpr int RATE      = 16000;
constexpr int CHUNK     = RATE * 4 / 10;   // send once 400 ms is waiting
constexpr int MAX_CHUNK = RATE;            // catching up: at most 1 s a request (Dave takes 2 s)
constexpr int PREROLL   = RATE * 4 / 10;   // the stream starts 400 ms before the first loud frame

// The first sample worth sending: the room before the speech is not.
inline int start(int firstLoud) { return firstLoud > PREROLL ? firstLoud - PREROLL : 0; }

// How many samples to send now, with `sent` (absolute) already sent and `recorded` in the
// buffer; 0 means wait for more.
inline int next(int sent, int recorded) {
    const int ready = recorded - sent;
    return ready < CHUNK ? 0 : ready > MAX_CHUNK ? MAX_CHUNK : ready;
}

// What /ask carries after the chunks: from `sent` to the trimmed end of the question, or
// nothing if the chunks already went past it (the pause that ended it was being streamed).
inline int tail(int sent, int end) { return end > sent ? end - sent : 0; }

}  // namespace listen_chunks
