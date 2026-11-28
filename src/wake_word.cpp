#include "wake_word.h"

#if defined(ARDUINO)

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <string.h>

#include <new>

#include "frontend.h"
#include "frontend_util.h"
#include "tensorflow/lite/core/c/common.h"
#include "tensorflow/lite/micro/micro_allocator.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/micro/micro_resource_variable.h"
#include "tensorflow/lite/schema/schema_generated.h"

// Citations below are to ESPHome's esphome/components/micro_wake_word, at the revision that pins
// esp-tflite-micro 1.4.1 and esp-nn 1.5.0 (the versions vendored in lib/):
// micro_wake_word.cpp (MWW), streaming_model.cpp/.h (SM), preprocessor_settings.h (PS).

namespace wake_word {
namespace {

// PS: every microWakeWord model is trained on these frontend settings.
constexpr int   kFeatureSize            = 40;      // PREPROCESSOR_FEATURE_SIZE
constexpr int   kFeatureDurationMs      = 30;      // FEATURE_DURATION_MS
constexpr float kFilterbankLowerHz      = 125.0f;
constexpr float kFilterbankUpperHz      = 7500.0f;
constexpr int   kNoiseSmoothingBits     = 10;
constexpr float kNoiseEvenSmoothing     = 0.025f;
constexpr float kNoiseOddSmoothing      = 0.06f;
constexpr float kNoiseMinSignal         = 0.05f;
constexpr float kPcanStrength           = 0.95f;
constexpr float kPcanOffset             = 80.0f;
constexpr int   kPcanGainBits           = 21;
constexpr int   kLogScaleShift          = 6;
constexpr int   kSampleRate             = 16000;

// SM.h: MIN_SLICES_BEFORE_DETECTION, STREAMING_MODEL_VARIABLE_ARENA_SIZE, 20 resource variables.
constexpr int16_t kMinSlicesBeforeDetection = 100;
#ifndef WAKE_WORD_VAR_ARENA_SIZE
#define WAKE_WORD_VAR_ARENA_SIZE 1024   // a host (64-bit) test build needs more; the ESP32 does not
#endif
constexpr size_t  kVarArenaSize             = WAKE_WORD_VAR_ARENA_SIZE;
constexpr int     kMaxResourceVariables     = 20;
constexpr int     kMaxWindow                = 32;

using OpResolver = tflite::MicroMutableOpResolver<20>;

// Everything that lives as long as the model, in one PSRAM block.
struct Engine {
    OpResolver resolver;
    alignas(tflite::MicroInterpreter) uint8_t interpStorage[sizeof(tflite::MicroInterpreter)];
    tflite::MicroInterpreter *interp = nullptr;
    tflite::MicroResourceVariables *mrv = nullptr;
    FrontendState frontend;
    bool frontendReady = false;

    uint8_t *arena = nullptr;
    size_t arenaSize = 0;
    uint8_t *varArena = nullptr;

    int stride = 0;
    int strideStep = 0;
    uint8_t cutoff = 0;          // quantized like ESPHome: int(cutoff * 255)
    int window = 0;
    uint8_t probs[kMaxWindow];
    int lastIndex = 0;
    int16_t ignoreWindows = -kMinSlicesBeforeDetection;
    bool unprocessed = false;
    int8_t features[kFeatureSize];
};

Engine *s_eng = nullptr;
Stats   s_stats;

// SM.cpp register_streaming_ops_(): the op set every microWakeWord model uses.
bool registerOps(OpResolver &r) {
    return r.AddCallOnce() == kTfLiteOk && r.AddVarHandle() == kTfLiteOk && r.AddReshape() == kTfLiteOk &&
           r.AddReadVariable() == kTfLiteOk && r.AddStridedSlice() == kTfLiteOk &&
           r.AddConcatenation() == kTfLiteOk && r.AddAssignVariable() == kTfLiteOk &&
           r.AddConv2D() == kTfLiteOk && r.AddMul() == kTfLiteOk && r.AddAdd() == kTfLiteOk &&
           r.AddMean() == kTfLiteOk && r.AddFullyConnected() == kTfLiteOk && r.AddLogistic() == kTfLiteOk &&
           r.AddQuantize() == kTfLiteOk && r.AddDepthwiseConv2D() == kTfLiteOk &&
           r.AddAveragePool2D() == kTfLiteOk && r.AddMaxPool2D() == kTfLiteOk && r.AddPad() == kTfLiteOk &&
           r.AddPack() == kTfLiteOk && r.AddSplitV() == kTfLiteOk;
}

void destroyInterpreter(Engine &e) {
    if (e.interp) { e.interp->~MicroInterpreter(); e.interp = nullptr; }
    if (e.arena) { heap_caps_free(e.arena); e.arena = nullptr; e.arenaSize = 0; }
}

// The resource variables live in their own small arena (SM.cpp load_model_, lines 40-48), and
// a failed AllocateTensors() leaves them half-used, so they are recreated before every attempt
// (as SM.cpp probe_arena_size_ does after each trial).
bool makeResourceVariables(Engine &e) {
    tflite::MicroAllocator *ma = tflite::MicroAllocator::Create(e.varArena, kVarArenaSize);
    e.mrv = ma ? tflite::MicroResourceVariables::Create(ma, kMaxResourceVariables) : nullptr;
    return e.mrv != nullptr;
}

// SM.cpp probe_arena_size_(): the manifest size, then 1.5x, then 2x, because esp-nn versions
// differ in scratch needs. (ESPHome then shrinks the arena to the used size; with the arena in
// PSRAM that saving is not worth a second round of trial allocations.)
bool allocateInterpreter(Engine &e, const tflite::Model *model, size_t manifestSize) {
    const size_t tries[] = {(manifestSize + 15) & ~size_t(15), (manifestSize * 3 / 2 + 15) & ~size_t(15),
                            (manifestSize * 2 + 15) & ~size_t(15)};
    for (size_t sz : tries) {
        if (!makeResourceVariables(e)) { Serial.println("[wake] resource variables failed"); return false; }
        e.arena = (uint8_t *)heap_caps_aligned_alloc(16, sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!e.arena) { Serial.printf("[wake] no PSRAM for a %u byte arena\n", (unsigned)sz); return false; }
        e.arenaSize = sz;
        e.interp = new (e.interpStorage) tflite::MicroInterpreter(model, e.resolver, e.arena, sz, e.mrv);
        if (e.interp->AllocateTensors() == kTfLiteOk) return true;
        Serial.printf("[wake] arena of %u bytes too small, trying larger\n", (unsigned)sz);
        destroyInterpreter(e);
    }
    return false;
}

// SM.cpp load_model_(), lines 112-136: input [1, stride, 40] int8, output [1, 1] uint8.
bool checkTensors(Engine &e) {
    const TfLiteTensor *in = e.interp->input(0);
    if (!in || in->dims->size != 3 || in->dims->data[0] != 1 || in->dims->data[2] != kFeatureSize ||
        in->type != kTfLiteInt8) {
        Serial.println("[wake] model input is not int8 [1, stride, 40]");
        return false;
    }
    const TfLiteTensor *out = e.interp->output(0);
    if (!out || out->dims->size != 2 || out->dims->data[0] != 1 || out->dims->data[1] != 1 ||
        out->type != kTfLiteUInt8) {
        Serial.println("[wake] model output is not uint8 [1, 1]");
        return false;
    }
    e.stride = in->dims->data[1];
    return e.stride > 0;
}

// SM.cpp reset_probabilities(): empty window, and the cool-off before anything may trigger.
void resetProbabilities(Engine &e) {
    memset(e.probs, 0, sizeof(e.probs));
    e.ignoreWindows = -kMinSlicesBeforeDetection;
}

// MWW generate_features_(), lines 567-588: frontend uint16 (~0..670) to the model's int8 input,
// input = feature * 256 / (25.6 * 26.0) - 128, in integer math with rounding.
void quantizeFeatures(const FrontendOutput &fo, int8_t *dst) {
    constexpr int32_t kScale = 256;
    constexpr int32_t kDiv   = 666;
    for (size_t i = 0; i < fo.size && i < (size_t)kFeatureSize; ++i) {
        int32_t v = (((int32_t)fo.values[i] * kScale) + (kDiv / 2)) / kDiv + INT8_MIN;
        dst[i] = (int8_t)(v < INT8_MIN ? INT8_MIN : (v > INT8_MAX ? INT8_MAX : v));
    }
}

// SM.cpp perform_streaming_inference(), lines 252-283. false only if Invoke() failed.
bool streamFeature(Engine &e) {
    TfLiteTensor *in = e.interp->input(0);
    e.strideStep %= e.stride;
    memcpy(in->data.int8 + kFeatureSize * e.strideStep, e.features, kFeatureSize);
    ++e.strideStep;
    if (e.strideStep >= e.stride) {
        const int64_t t0 = esp_timer_get_time();
        const TfLiteStatus st = e.interp->Invoke();
        const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
        if (st != kTfLiteOk) return false;
        s_stats.invokes++;
        s_stats.lastInvokeUs = us;
        s_stats.totalInvokeUs += us;
        if (us > s_stats.maxInvokeUs) s_stats.maxInvokeUs = us;

        const uint8_t p = e.interp->output(0)->data.uint8[0];
        s_stats.lastProbability = p / 255.0f;
        if (s_stats.lastProbability > s_stats.maxProbability) s_stats.maxProbability = s_stats.lastProbability;
        if (++e.lastIndex >= e.window) e.lastIndex = 0;
        e.probs[e.lastIndex] = p;
        e.unprocessed = true;
    }
    // Counted per feature slice, and only while the newest probability is under the cutoff:
    // after a detection the model must cool off for kMinSlicesBeforeDetection slices.
    if (e.probs[e.lastIndex] < e.cutoff && e.ignoreWindows < 0) ++e.ignoreWindows;
    return true;
}

// SM.cpp WakeWordModel::determine_detected() (lines 376-400) and MWW process_probabilities_()
// (lines 593-623): only on a fresh probability, mean over the window strictly above the
// cutoff, then reset so the same utterance cannot fire again.
bool checkDetected(Engine &e) {
    if (!e.unprocessed || e.ignoreWindows < 0) return false;
    e.unprocessed = false;
    uint32_t sum = 0;
    for (int i = 0; i < e.window; ++i) sum += e.probs[i];
    if (sum <= (uint32_t)e.cutoff * (uint32_t)e.window) return false;
    resetProbabilities(e);
    return true;
}

}  // namespace

void end() {
    if (!s_eng) return;
    Engine &e = *s_eng;
    destroyInterpreter(e);
    if (e.frontendReady) FrontendFreeStateContents(&e.frontend);
    if (e.varArena) heap_caps_free(e.varArena);
    e.~Engine();
    heap_caps_free(s_eng);
    s_eng = nullptr;
}

bool begin(const Model &m) {
    end();
    s_stats = Stats{};

    if (!m.tflite || m.len < 8 || memcmp(m.tflite + 4, "TFL3", 4) != 0) {
        Serial.println("[wake] not a TFLite flatbuffer");
        return false;
    }
    if (m.slidingWindow < 1 || m.slidingWindow > kMaxWindow || m.featureStepMs < 1 || m.cutoff <= 0.0f ||
        m.cutoff >= 1.0f) {
        Serial.println("[wake] bad model parameters");
        return false;
    }
    const tflite::Model *model = tflite::GetModel(m.tflite);
    if (model->version() != TFLITE_SCHEMA_VERSION) {
        Serial.printf("[wake] schema %lu, want %d\n", (unsigned long)model->version(), TFLITE_SCHEMA_VERSION);
        return false;
    }

    void *mem = heap_caps_malloc(sizeof(Engine), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem) { Serial.println("[wake] no PSRAM for the engine"); return false; }
    s_eng = new (mem) Engine();
    Engine &e = *s_eng;

    e.varArena = (uint8_t *)heap_caps_aligned_alloc(16, kVarArenaSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!e.varArena) { Serial.println("[wake] no PSRAM for the variable arena"); end(); return false; }
    if (!registerOps(e.resolver)) { Serial.println("[wake] op registration failed"); end(); return false; }
    if (!allocateInterpreter(e, model, m.arenaSize)) {
        Serial.printf("[wake] %s: AllocateTensors failed up to %u bytes\n", m.name ? m.name : "model",
                      (unsigned)(m.arenaSize * 2));
        end();
        return false;
    }
    if (!checkTensors(e)) { end(); return false; }

    // MWW setup(), lines 105-119.
    FrontendConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.window.size_ms                        = kFeatureDurationMs;
    cfg.window.step_size_ms                   = m.featureStepMs;
    cfg.filterbank.num_channels               = kFeatureSize;
    cfg.filterbank.lower_band_limit           = kFilterbankLowerHz;
    cfg.filterbank.upper_band_limit           = kFilterbankUpperHz;
    cfg.noise_reduction.smoothing_bits        = kNoiseSmoothingBits;
    cfg.noise_reduction.even_smoothing        = kNoiseEvenSmoothing;
    cfg.noise_reduction.odd_smoothing         = kNoiseOddSmoothing;
    cfg.noise_reduction.min_signal_remaining  = kNoiseMinSignal;
    cfg.pcan_gain_control.enable_pcan         = 1;
    cfg.pcan_gain_control.strength            = kPcanStrength;
    cfg.pcan_gain_control.offset              = kPcanOffset;
    cfg.pcan_gain_control.gain_bits           = kPcanGainBits;
    cfg.log_scale.enable_log                  = 1;
    cfg.log_scale.scale_shift                 = kLogScaleShift;
    if (!FrontendPopulateState(&cfg, &e.frontend, kSampleRate)) {
        Serial.println("[wake] frontend allocation failed");
        end();
        return false;
    }
    e.frontendReady = true;

    e.cutoff = (uint8_t)(m.cutoff * 255);   // __init__.py: int(probability_cutoff * 255)
    e.window = m.slidingWindow;
    resetProbabilities(e);

    s_stats.arenaUsed = e.interp->arena_used_bytes();
    s_stats.arenaSize = e.arenaSize;
    s_stats.stride    = e.stride;
    return true;
}

bool feed(const int16_t *pcm, size_t n) {
    if (!s_eng || !pcm) return false;
    Engine &e = *s_eng;
    bool fired = false;
    while (n > 0) {
        size_t used = 0;
        const int64_t t0 = esp_timer_get_time();
        const FrontendOutput fo = FrontendProcessSamples(&e.frontend, pcm, n, &used);
        s_stats.frontendUs += (uint32_t)(esp_timer_get_time() - t0);
        if (used == 0 || used > n) break;   // the frontend always consumes; never spin
        pcm += used;
        n -= used;
        if (fo.size == 0) continue;
        s_stats.features++;
        quantizeFeatures(fo, e.features);
        if (!streamFeature(e)) { Serial.println("[wake] invoke failed"); return fired; }
        if (checkDetected(e)) { fired = true; s_stats.detections++; }
    }
    return fired;
}

void reset() {
    if (!s_eng) return;
    Engine &e = *s_eng;
    FrontendReset(&e.frontend);
    // The model's streaming state lives in resource variables. ResetAll() sets each back to
    // its zero point, the zeros the model's CALL_ONCE init subgraph wrote on the first invoke
    // (CALL_ONCE has no reset hook, so it does not run again). Reset() covers variable
    // tensors and any op with a reset hook.
    if (e.mrv) e.mrv->ResetAll();
    e.interp->Reset();
    memset(e.interp->input(0)->data.int8, 0, (size_t)kFeatureSize * e.stride);
    e.strideStep = 0;
    e.lastIndex = 0;
    e.unprocessed = false;
    resetProbabilities(e);
}

bool active() { return s_eng != nullptr; }

Stats stats() { return s_stats; }

}  // namespace wake_word

#else  // desktop simulator: no TFLite, no detector

namespace wake_word {
bool begin(const Model &) { return false; }
bool feed(const int16_t *, size_t) { return false; }
void reset() {}
void end() {}
bool active() { return false; }
Stats stats() { return Stats{}; }
}  // namespace wake_word

#endif
