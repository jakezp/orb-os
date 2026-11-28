# Wake word ("Hey Dave"): where we are and what's next

Status as of 2026-11-29. Firmware branch `feat/wake-word` (HEAD `2a914eb`), flashed to the
Orb at 192.168.1.129. Dave (Mac mini, `jakezp/Dave` branch `feat/orb-channel` @ `cd20fa1`)
needs no changes for the wake word.

## What works (verified on the Orb)

- **Runtime.** ESPHome's microWakeWord stack, vendored in `lib/`: `esp-tflite-micro` 1.4.1,
  `esp-nn` 1.5.0 and `esp-micro-speech-features` 1.2.3. Each has a `library.json`, and the
  first two have an `orb_pio_build.py` that keeps the Arduino core's older prebuilt copies off
  the link line. Module: `src/wake_word.{h,cpp}`.
- **Cost.** About 5.3 ms per model run every 30 ms, plus 0.6 ms of features every 10 ms:
  roughly 17% of core 0. The arena is 22.6 KB in PSRAM, and internal RAM drops by about 1.1 KB.
  Flash grew by about 260 KB, of which the model is 52 KB and the test clip 108 KB.
- **Pipeline correctness.** `?orb wake test` feeds an embedded "Hey Jarvis" clip (macOS
  Samantha voice, `src/wake_test_clip.h`) straight to the detector. It scores
  **1.000 with 1 detection**, the same as the host build in `/tmp/ww-host`.
- **Listener.** A core-0 task in `src/assistant.cpp` (`wake_task`) runs at priority 4 with a
  6 KB stack in PSRAM. It gets all the audio: ~100 features a second.
  - It is paused while the Assistant is listening, thinking or speaking, and for 1.2 s after
    it speaks.
  - On a detection it sets `s_woke`. `assistant::tick()` in `loop()` then opens the Assistant,
    plays a short tick, and starts a question (`s_byWake`, which skips 180 ms past the tick).
- **Fixes made on the way** (all committed):
  - Mic reads in always-on mode take a mic-only lock (`s_micLock`), not the playback lock. A
    ticking clock had been starving the listener.
  - The listener's priority went from 1 to 4. At 1, flight-feed JSON parsing let the 64 ms mic
    DMA overflow and about 9% of the audio was lost.

## What is NOT verified yet

1. **Detection of a real voice in the room.** Every "live" test so far played through the
   laptop, but the laptop's audio was going to a headset, so the Orb heard nothing. The
   0.000 probabilities from those tests mean nothing.
2. **The end-to-end flow after a detection:** app switch, tick, recording, answer.
3. **False triggers** over a normal day (TV, talking, the Orb's own chimes and ticks).
4. **`?orb micdump`.** It was added and flashed but never run.

## Tomorrow, in order

### 1. Real-voice test with the stand-in word (5 min, needs a quiet room and a person)
Stand 30–50 cm from the Orb on the Clock screen and say **"Hey Jarvis"** four times, a few
seconds apart. Watch over the cable:
```
?orb wake          -> maxProbability, detections, features
```
- **It triggers:** the Assistant opens, ticks, and listens. Ask a question and let it run end
  to end. Then go to step 3.
- **It doesn't trigger:** go to step 2.

### 2. If a real voice doesn't trigger: capture what the Orb hears
```
?orb micdump 3000   (say "Hey Jarvis" during it)
```
It prints `MICDUMP <base64>` lines, then `MICDUMP END`. Decode them to 16 kHz mono 16-bit PCM,
wrap that as a WAV, and run it through the host harness: `/tmp/ww-host/wwtest file.wav`. If
`/tmp` was cleared, rebuild it with `build.sh` against `lib/`.
- **The host detects the captured audio:** the problem is device-side. Suspect feature
  scaling, or the ESP-NN kernels against the reference ones.
- **The host doesn't detect it either:** the problem is acoustic. Check the level (the mic
  gain is 30 dB in `audio.cpp`, ES7210 `GAIN_30DB`), clipping, and whether MIC1 (the left slot)
  is the right microphone. Try `?orb wake gain 2` / `4`, though the frontend's PCAN normally
  makes gain unnecessary.

### 3. Train "hey dave" in Colab (running now: owner)
Notebook: https://colab.research.google.com/github/kahrendt/microWakeWord/blob/main/notebooks/basic_training_notebook.ipynb
- Runtime: T4 GPU.
- `target_word = 'hey_dave'` (or `'hey_dayv'` if the sample sounds off).
- `--max-samples 3000`.
- The other settings stay at the notebook's defaults: `training_steps` 10000, batch 128.
- If the first cell fails on Python 3.10 vs Colab's newer Python, capture the error; the fix is
  a Python 3.10 runtime (condacolab, or pinned packages).
- Output: `trained_models/wakeword/tflite_stream_state_internal_quant/stream_state_internal_quant.tflite`,
  saved to the Desktop.
- Note the notebook's validation and test numbers: accuracy, recall, and false accepts per
  hour. They set the cutoff.

### 4. Put "hey dave" on the Orb
1. Write `hey_dave.json` first (step 5 below, the v2 manifest), then generate the header the way
   it was done for Jarvis. The script takes the model, the manifest and the output path:
   `python3 tools/gen_wake_model.py ~/Desktop/stream_state_internal_quant.tflite hey_dave.json src/wake_model_hey_dave.h`.
   Check the constant name it emits; Jarvis's is `kHeyJarvis`.
2. Its `wake_word::Model` values:
   - `probability_cutoff`: start at **0.97** (the stock models use that), lower it if it's hard
     to trigger;
   - `sliding_window_size` 5;
   - `feature_step_size` 10;
   - `tensor_arena_size`: start at 22860. `begin()` grows it 1.5x/2x if needed; read
     `arenaUsed` from `?orb wake` and set it just above that.
3. In `src/assistant.cpp`, point `WAKE_MODEL` at `wake_word::kHeyDave` and include the new
   header. Drop the Jarvis header, unless we want both on a setting.
4. Record a real "hey dave" (or a few `say` voices: Samantha, Alex, Karen) as a new
   `src/wake_test_clip.h`, so `?orb wake test` keeps meaning something.
5. Write a manifest JSON alongside, in the `esphome/micro-wake-word-models` v2 format, for
   reference.

### 5. Tune and finish
- **Sensitivity:** if it misses, lower the cutoff in steps of 0.02. If it false-triggers, raise
  it or retrain with more samples and stronger negatives (`--max-samples`, `training_steps`).
- **False-trigger soak:** leave it on the Clock for an evening and count unprompted
  `[wake]` lines in the serial log.
- **Self-trigger:** confirm the Orb's own chimes, ticks and spoken answers don't trigger it.
  The listener is paused while speaking plus 1.2 s; chimes aren't covered yet. If they
  trigger it, extend `busy_for_wake()` to "audio playing", which needs an `audio_busy()` in
  `audio.cpp`.
- **UI:**
  - Settings → Assistant → "Wake word" on/off. It's NVS `wake` today, set by `?orb wake on|off`.
  - The Assistant's hint line already says `say "<word>", or push`.
- **Housekeeping:**
  - Decide whether to keep `src/wake_test_clip.h` (108 KB of flash) in release builds, or
    guard it behind a debug flag.
  - Remove `?orb wake gain` if it's never needed.
  - Merge `feat/wake-word` into the main working branch.

## Useful commands (USB serial, `/dev/cu.usbmodem1101`, prefix `?orb `)
| Command | What it does |
|---|---|
| `wake` | detector stats: invokes, timing, features, max probability, detections, arena |
| `wake test` | embedded clip through the live detector (pauses the listener) |
| `wake on` / `wake off` | listener on or off (saved) |
| `wake gain <n>` | software gain on the wake audio only (saved; default 1) |
| `wake bench` | synthetic benchmark; refuses while the listener runs |
| `micdump [ms]` | raw mic audio as base64 lines |
| `mic [ms]` | mic level stats only |
| `app Assistant` / `press` | open the Assistant / press the knob |

Don't play test audio from the laptop at night: it may be going to a headset, or to a sleeping
house.
