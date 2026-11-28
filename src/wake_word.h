#pragma once
// On-device wake-word detector: ESPHome's microWakeWord runtime, without ESPHome.
//
// 16 kHz mono int16 audio goes through the micro speech frontend (40 log-mel features per
// featureStepMs), the features stream into a microWakeWord TFLite model a stride at a time,
// and the model's uint8 probability is averaged over a sliding window and compared with the
// model's cutoff. The pipeline, its constants and the detection rule follow ESPHome's
// micro_wake_word component (micro_wake_word.cpp, streaming_model.cpp,
// preprocessor_settings.h); wake_word.cpp cites the lines it mirrors.
//
// Memory: the tensor arena, the interpreter, the op resolver and the resource-variable
// arena are allocated in PSRAM by begin(). The frontend allocates its own tables: the
// window, FFT and PCAN buffers in PSRAM (esp-micro-speech-features asks for it), and about
// 1.4 KB in internal RAM, the filterbank weights and noise estimate it callocs (two 632-byte
// arrays and 160 bytes for 40 channels at 16 kHz). feed() does not allocate.
//
// Not thread-safe: call begin/feed/reset/end/stats from one task. feed() runs the model on
// the caller's stack.
//
// Device only. On the desktop simulator every call is a no-op that reports failure.

#include <stddef.h>
#include <stdint.h>

namespace wake_word {

struct Model {
    const uint8_t *tflite;   // TFLite flatbuffer, 16-byte aligned, must outlive begin()..end()
    size_t len;
    float cutoff;            // manifest probability_cutoff, 0..1
    int slidingWindow;       // manifest sliding_window_size
    int featureStepMs;       // manifest feature_step_size
    size_t arenaSize;        // manifest tensor_arena_size (a starting point; begin() grows it if needed)
    const char *name;
};

// Allocate everything in PSRAM, set up the frontend and the interpreter. Calling it again
// tears the previous model down first. false (and a "[wake]" Serial line) on failure, in
// which case nothing stays allocated.
bool begin(const Model &m);

// 16 kHz mono int16. Runs the frontend per feature step and the model each time a stride's
// worth of features is in. Returns true when the sliding-window average crosses the cutoff;
// the window is then cleared, so one utterance triggers once. Allocation-free.
bool feed(const int16_t *pcm16k, size_t n);

// Clear the frontend, the model's streaming state and the probability window, and restart
// the post-reset cool-off (ESPHome's MIN_SLICES_BEFORE_DETECTION). Stats are kept.
void reset();

// Free everything begin() allocated. Safe to call when not begun.
void end();

bool active();

struct Stats {
    uint32_t invokes;         // model invocations since begin()
    uint32_t lastInvokeUs;
    uint32_t maxInvokeUs;
    uint32_t frontendUs;      // total time spent in the frontend since begin()
    float lastProbability;    // most recent model output, 0..1
    float maxProbability;     // highest model output since begin()
    size_t arenaUsed;         // interpreter->arena_used_bytes()
    // Beyond the minimum, for benchmarking:
    uint32_t totalInvokeUs;   // sum of invoke times, for an average
    uint32_t features;        // feature slices produced by the frontend since begin()
    uint32_t detections;      // times feed() returned true since begin()
    size_t arenaSize;         // tensor arena actually allocated
    int stride;               // features per invoke (the model's input dims[1])
};
Stats stats();

}  // namespace wake_word
