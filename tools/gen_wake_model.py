# Generate src/wake_model_<name>.h from a microWakeWord .tflite and its JSON manifest.
#   python3 tools/gen_wake_model.py hey_jarvis.tflite hey_jarvis.json src/wake_model_hey_jarvis.h
# (The array and Model names inside are hey_jarvis-specific; rename them for another model.)
import sys, json, hashlib
tfl, man, out = sys.argv[1:4]
data = open(tfl, "rb").read()
assert data[4:8] == b"TFL3", "not a TFLite flatbuffer"
mj = json.load(open(man))["micro"]
sha = hashlib.sha256(data).hexdigest()
lines = []
for i in range(0, len(data), 16):
    lines.append("    " + ", ".join("0x%02x" % b for b in data[i:i+16]) + ",")
hdr = f"""// hey_jarvis microWakeWord model, embedded for the on-device wake-word detector (wake_word.h).
//
// Source:  github.com/esphome/micro-wake-word-models, models/v2/hey_jarvis.tflite + hey_jarvis.json
//          (author Kevin Ahrendt). {len(data)} bytes, sha256 {sha}.
// Licence: Apache-2.0. Copyright 2024-2026 Open Home Foundation; the repository's NOTICE states
//          the licence covers the trained model weights (.tflite) and their manifests (.json).
//          http://www.apache.org/licenses/LICENSE-2.0
//
// Generated from the two files above by tools/gen_wake_model.py; do not edit by hand. The Model values are the manifest's
// "micro" block.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "wake_word.h"

namespace wake_word {{

// 16-byte aligned like ESPHome's generated model arrays: TFLite Micro reads the flatbuffer in place.
alignas(16) inline const uint8_t kHeyJarvisTflite[{len(data)}] = {{
{chr(10).join(lines)}
}};

inline const Model kHeyJarvis = {{
    kHeyJarvisTflite, sizeof(kHeyJarvisTflite),
    {mj['probability_cutoff']}f,   // probability_cutoff
    {mj['sliding_window_size']},       // sliding_window_size
    {mj['feature_step_size']},      // feature_step_size (ms)
    {mj['tensor_arena_size']},   // tensor_arena_size (bytes)
    "hey_jarvis",
}};

}}  // namespace wake_word
"""
open(out, "w").write(hdr)
