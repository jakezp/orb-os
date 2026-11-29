#include "assistant.h"
#include <string.h>
#include <stdio.h>

#if defined(ARDUINO)
#include <Arduino.h>
#include <esp_heap_caps.h>
#include "audio.h"
#include "dave_link.h"
#include "app_shell.h"
#include "wake_word.h"
#include "wake_model_hey_jarvis.h"   // the stock stand-in
#include "wake_model_hey_dave.h"     // the owner's own "hey dave" (tools/gen_wake_model.py, hey_dave.json)
#include "wake_test_clip.h"          // ?orb wake test
#include "listen_chunks.h"

#include <Preferences.h>
#include <freertos/idf_additions.h>

namespace {

using assistant::Stage;

constexpr int      SR            = 16000;
constexpr int      MAX_REC_S     = 15;
constexpr int      FRAME         = 480;                 // 30 ms
constexpr uint32_t NO_SPEECH_MS  = 6000;                // give up if nothing is said
constexpr uint32_t END_PAUSE_MS  = 1200;                // a pause this long ends the question
constexpr int      MIN_SPEECH_MS = 210;

struct Texts { char q[300]; char a[1200]; char status[96]; };

portMUX_TYPE  s_mux = portMUX_INITIALIZER_UNLOCKED;
volatile Stage s_stage = Stage::Unpaired;
volatile int   s_level = 0;
volatile uint32_t s_version = 1;
volatile bool  s_stop = false;          // end the recording / stop speaking
volatile bool  s_open = false;
float          s_maxRms = 0;            // loudest 30 ms frame of the last recording, for the log
bool           s_fresh = true;          // next question starts a new conversation
volatile bool  s_volChanged = false;    // turned while speaking: saved once the answer ends
volatile int   s_voiceVol = 100;        // spoken answers' own volume (NVS "avol"), not the alert volume
volatile bool  s_wakeOn = true;         // NVS "wake"
volatile bool  s_woke = false;          // the word was heard; loop() opens the Assistant
volatile bool  s_byWake = false;        // this question was started by the wake word
volatile bool  s_followUp = false;      // listening again straight after an answer, no word needed
volatile bool  s_saveVol = false;       // the voice volume changed: loop() writes it (flash, internal stack)
constexpr uint32_t FOLLOW_UP_MS = 5000; // how long it waits for a follow-up before going quiet
volatile uint32_t s_quietUntil = 0;     // no listening until then (the Orb's own voice is fading)
TaskHandle_t   s_wakeTask = nullptr;
volatile bool  s_wakeTesting = false;   // the self-test owns the detector
volatile int   s_wakeGain = 1;          // NVS "wgain": software gain on the wake word's audio only
// Which word wakes it, NVS "wmodel": 0 Hey Jarvis (the stock model), 1 Hey Dave (trained
// 2026-11-29). Jarvis stays the default until Dave's has proved it does not fire on ordinary
// speech: in its first test it woke on 7 of 8 sentences read by a Mac voice, and every false
// wake sends what the room says next to Dave. Chosen at boot; `?orb wake model` saves and restarts.
const wake_word::Model *const MODELS[] = { &wake_word::kHeyJarvis, &wake_word::kHeyDave };
int s_modelIdx = 0;
#define WAKE_MODEL (*MODELS[s_modelIdx])
// Dry run, `?orb wake dry on`: detections are logged and counted but wake nothing, so a model
// can be tried against real speech without opening the Assistant. Not saved.
volatile bool s_wakeDry = false;
Texts         *s_t = nullptr;            // PSRAM
TaskHandle_t   s_task = nullptr;
enum class Cmd : uint8_t { None, Listen, Ping };
volatile Cmd   s_cmd = Cmd::None;
volatile int   s_returnTo = -1;         // the app the wake word interrupted; back there once it rests
volatile uint32_t s_restAt = 0;         // when the conversation went quiet (0 = not resting)
constexpr uint32_t RETURN_AFTER_MS = 4000;
volatile bool  s_listenNext = false;    // a question asked while a ping was running: run it after

// Providers Dave offers, as it names them, and what the screen calls them.
struct Provider { const char *id; const char *name; };
const Provider ALL[] = { { "antigravity", "Gemini" }, { "chatgpt", "ChatGPT" }, { "claude", "Claude" } };
bool s_has[3] = { true, true, false };
int  s_provider = 0;

void bump() { ++s_version; }
void set_stage(Stage st) { s_stage = st; bump(); }
void set_text(char *dst, size_t cap, const char *src) {
    portENTER_CRITICAL(&s_mux);
    snprintf(dst, cap, "%s", src ? src : "");
    portEXIT_CRITICAL(&s_mux);
    bump();
}
void status(const char *fmt, ...) {
    char b[sizeof(Texts::status)];
    va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a);
    set_text(s_t->status, sizeof(s_t->status), b);
}
void fail(const char *msg) { status("%s", msg); set_stage(Stage::Error); Serial.printf("[assist] %s\n", msg); }

uint8_t *ps(size_t n) { return (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

// A JSON string field, unescaped, with the typographic characters the fonts lack folded to
// ASCII (Dave's models like curly quotes and dashes). Enough JSON for Dave's flat replies.
bool json_text(const uint8_t *body, size_t len, const char *key, char *out, size_t cap) {
    char pat[32]; snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *b = (const char *)body, *end = b + len;
    const size_t pl = strlen(pat);
    for (const char *p = b; p + pl <= end; ++p) {
        if (memcmp(p, pat, pl)) continue;
        p += pl;
        size_t n = 0;
        auto put = [&](const char *s) { while (*s && n + 1 < cap) out[n++] = *s++; };
        while (p < end && *p != '"' && n + 1 < cap) {
            unsigned c = (unsigned char)*p;
            if (c == '\\' && p + 1 < end) {
                const char e = p[1]; p += 2;
                if (e == 'u' && p + 4 <= end) {
                    char h[5] = { p[0], p[1], p[2], p[3], 0 }; p += 4;
                    const unsigned u = (unsigned)strtoul(h, nullptr, 16);
                    if (u < 0x80) { char s[2] = { (char)u, 0 }; put(s); }
                    else if (u == 0x2018 || u == 0x2019) put("'");
                    else if (u == 0x201C || u == 0x201D) put("\"");
                    else if (u == 0x2013 || u == 0x2014) put("-");
                    else if (u == 0x2026) put("...");
                    else if (u == 0x00B0) put(" deg");
                    else put("?");
                } else { char s[2] = { e == 'n' ? ' ' : e == 't' ? ' ' : e, 0 }; put(s); }
                continue;
            }
            // Raw UTF-8 (JSONSerialization does not escape it): the common three-byte marks.
            if (c == 0xE2 && p + 2 < end && (unsigned char)p[1] == 0x80) {
                const unsigned t = (unsigned char)p[2];
                p += 3;
                if (t == 0x98 || t == 0x99) put("'");
                else if (t == 0x9C || t == 0x9D) put("\"");
                else if (t == 0x93 || t == 0x94) put("-");
                else if (t == 0xA6) put("...");
                else put("?");
                continue;
            }
            if (c >= 0x80) {                                 // other non-ASCII: skip the sequence
                int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
                p += 1 + extra;
                put("?");
                continue;
            }
            out[n++] = *p++;
        }
        out[n] = '\0';
        return true;
    }
    return false;
}

int json_int(const uint8_t *body, size_t len, const char *key) {
    char pat[32]; snprintf(pat, sizeof(pat), "\"%s\":", key);
    const size_t pl = strlen(pat);
    for (size_t k = 0; k + pl < len; ++k)
        if (!memcmp(body + k, pat, pl)) return atoi((const char *)body + k + pl);
    return 0;
}

void save_voice_volume() {
    Preferences p; p.begin("capsuleradar", false); p.putInt("avol", s_voiceVol); p.end();
}

void parse_providers(const uint8_t *body, size_t len) {
    const char *b = (const char *)body;
    for (int i = 0; i < 3; ++i) {
        char pat[24]; snprintf(pat, sizeof(pat), "\"%s\"", ALL[i].id);
        s_has[i] = false;
        for (size_t k = 0; k + strlen(pat) <= len; ++k) if (!memcmp(b + k, pat, strlen(pat))) { s_has[i] = true; break; }
    }
    char def[24] = "";
    if (json_text(body, len, "provider", def, sizeof(def)))
        for (int i = 0; i < 3; ++i) if (!strcmp(def, ALL[i].id) && s_has[i]) s_provider = i;
    if (!s_has[s_provider]) for (int i = 0; i < 3; ++i) if (s_has[i]) { s_provider = i; break; }
    bump();
}

void le(uint8_t *h, int off, uint32_t v, int n) { for (int i = 0; i < n; ++i) h[off + i] = (v >> (8 * i)) & 0xff; }

// ---- streaming the question while it is asked ----
// Dave recognises speech as it arrives, so the question is sent while it is spoken: from 400 ms
// before the speech began, a chunk whenever 400 ms has piled up, then /ask carries the rest
// (usually nothing: the pause that ends a question is streamed while it is being waited out).
//
// The recorder must never wait on the network (the mic's DMA holds 64 ms), so a small task of
// its own does the sending, reading the recording buffer behind the recorder. Its stack is
// internal RAM, because lwIP asserts if TCP runs on a PSRAM stack, and it exists only while a
// question is being heard. If it cannot start, or anything fails (an older Dave answers the
// first request 404), the recording is still whole and goes as one WAV, as before.
constexpr uint32_t UPLINK_STACK = 6144;
constexpr size_t   UPLINK_MIN_INTERNAL = 28 * 1024;   // what WiFi and lwIP must keep
constexpr uint32_t UPLINK_REQ_MS = 3000;

struct Uplink {
    const int16_t *pcm = nullptr;
    volatile int  start = -1;        // first sample to send; -1 until speech starts
    volatile int  recorded = 0;      // samples in the buffer so far
    volatile bool ended = false;     // the recorder is done: send nothing more, /ask has the rest
    volatile bool failed = false;
    volatile bool done = true;       // the task has finished (or never ran); the fields below are settled
    char     id[24] = "";
    int      chunks = 0;             // chunks Dave has taken
    int      sent = 0;               // absolute sample index Dave has up to
    uint32_t bytes = 0, openMs = 0, sendMs = 0, slowMs = 0;
    int      status = 0;             // the request that failed, if one did
    uint32_t stackFree = 0;          // the task's stack high-water mark, bytes
};
Uplink s_up;

void uplink_task(void *) {
    Uplink &u = s_up;
    while (u.start < 0 && !u.ended) vTaskDelay(pdMS_TO_TICKS(15));
    if (u.start >= 0) {
        uint32_t t = millis();
        uint8_t *r = nullptr; size_t n = 0;
        int st = dave_link::request("POST", "/orb/v1/listen", nullptr, 0, nullptr, &r, &n, UPLINK_REQ_MS);
        u.openMs = millis() - t;
        if (st != 200 || !json_text(r, n, "id", u.id, sizeof(u.id)) || !u.id[0]) { u.failed = true; u.status = st; u.id[0] = 0; }
        dave_link::release(r);
        u.sent = u.start;
        while (!u.failed && !u.ended) {
            const int k = listen_chunks::next(u.sent, u.recorded);
            if (k == 0) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
            char path[64];
            snprintf(path, sizeof(path), "/orb/v1/listen/%s/%d", u.id, u.chunks);
            t = millis();
            st = dave_link::request("POST", path, (const uint8_t *)(u.pcm + u.sent), (size_t)k * 2,
                                    "audio/L16;rate=16000", nullptr, nullptr, UPLINK_REQ_MS);
            const uint32_t took = millis() - t;
            if (st != 200) { u.failed = true; u.status = st; break; }
            u.sendMs += took; if (took > u.slowMs) u.slowMs = took;
            u.sent += k; u.bytes += (uint32_t)k * 2; ++u.chunks;
        }
    }
    u.stackFree = uxTaskGetStackHighWaterMark(nullptr);
    u.done = true;              // last: run_question may reuse s_up from here on
    vTaskDelete(nullptr);
}

// Start streaming the recording in `pcm`, if there is room for the task. False: record as before.
bool uplink_begin(const int16_t *pcm) {
    if (!s_up.done) return false;     // cannot happen (uplink_end waits), but never share s_up
    s_up = Uplink();
    s_up.pcm = pcm;
    const size_t internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (internal < UPLINK_MIN_INTERNAL + UPLINK_STACK) {
        Serial.printf("[assist] not streaming: %u B internal RAM free\n", (unsigned)internal);
        return false;
    }
    s_up.done = false;
    if (xTaskCreatePinnedToCore(uplink_task, "uplink", UPLINK_STACK, nullptr, 1, nullptr, 0) != pdPASS) {
        s_up.done = true;
        return false;
    }
    return true;
}

// The recording is over: wait for the uploader to finish the chunk in flight. It never waits
// on anything but its own request, whose timeouts bound this; the buffer must outlive it.
void uplink_end() {
    s_up.ended = true;
    const uint32_t t = millis();
    uint32_t said = 0;
    while (!s_up.done) {
        vTaskDelay(pdMS_TO_TICKS(5));
        if (millis() - t > 5000 * (said + 1)) { ++said; Serial.println("[assist] still waiting for the uploader"); }
    }
}

// ---- one question, start to finish ----
void run_question() {
    const int cap = SR * MAX_REC_S;
    uint8_t *wav = ps(44 + (size_t)cap * 2);
    if (!wav) { fail("Not enough memory to listen."); return; }
    int16_t *pcm = (int16_t *)(wav + 44);
    if (!audio_mic_enable(true)) { heap_caps_free(wav); fail("The microphone didn't start."); return; }
    if (s_followUp) audio_play(AUDIO_WIND);   // the same "I'm listening" tick the wake word gets
    // Tell Dave a question is coming, so it can open the model's session (seconds, when it has
    // gone cold) and wake its speech while we listen. Dave answers at once and does the work in
    // the background; on the LAN this takes tens of ms, and under a second if Dave is away. It
    // runs in the tick's dead time when there is one, and the mic's buffer covers the rest.
    const uint32_t tw = millis();
    {
        char warm[64];
        snprintf(warm, sizeof(warm), "/orb/v1/warm?provider=%s%s", ALL[s_provider].id, s_fresh ? "&new=1" : "");
        const int ws = dave_link::quickPost(warm, 600);
        Serial.printf("[assist] warm-up %d in %lu ms\n", ws, (unsigned long)(millis() - tw));
    }
    if (s_byWake || s_followUp) {              // past the tick, stale samples dropped
        const uint32_t spent = millis() - tw;
        if (spent < 180) vTaskDelay(pdMS_TO_TICKS(180 - spent));
        audio_mic_enable(false); audio_mic_enable(true);
    }
    // A streamed question takes a request per chunk: have the counters for them reserved now,
    // while nothing is being recorded (tick() writes flash, which briefly stalls both cores).
    dave_link::reserveAhead(48);
    const bool streaming = uplink_begin(pcm);
    set_stage(Stage::Listening);
    status("Listening...");
    set_text(s_t->q, sizeof(s_t->q), "");
    set_text(s_t->a, sizeof(s_t->a), "");
    s_stop = false;

    // Voice activity. The room level is the QUIETEST 30 ms frame of the last 1.5 s: the gaps
    // between words fall back near it even mid-sentence, so speech cannot drag it up. (An
    // average did: on 2026-11-29 it climbed from the room's 9 to 78-113 during a question, the
    // quieter words fell under the bar, and a 0.9 s dip cut the question off.) Speech must
    // clear 3x the room to start and only 2x to carry on, and 1.2 s of quiet ends it.
    s_maxRms = 0;
    constexpr int WIN = 50;                       // 1.5 s of frames
    float recent[WIN]; int filled = 0, at = 0;
    float floor = 0;
    bool spoke = false; uint32_t speechMs = 0, quietMs = 0, elapsed = 0;
    int got = 0;
    int firstLoud = -1;                           // where the speech that counted began
    while (got + FRAME <= cap && !s_stop && s_open) {
        const int n = audio_mic_read(pcm + got, FRAME, 200);
        if (n <= 0) continue;
        double sum = 0;
        for (int i = 0; i < n; ++i) sum += (double)pcm[got + i] * pcm[got + i];
        const float rms = sqrtf((float)(sum / n));
        if (rms > s_maxRms) s_maxRms = rms;
        got += n; elapsed += 30;
        s_up.recorded = got;
        recent[at] = rms; at = (at + 1) % WIN; if (filled < WIN) ++filled;
        floor = recent[0];
        for (int i = 1; i < filled; ++i) if (recent[i] < floor) floor = recent[i];
        const float startBar = fmaxf(floor * 3.0f, 120.0f);
        const float holdBar  = fmaxf(floor * 2.0f, 80.0f);
        s_level = (int)fminf(100.0f, rms / 30.0f);
        bump();
        if (!spoke) {
            if (rms > startBar) {
                if (speechMs == 0) firstLoud = got - n;
                speechMs += 30;
                if (speechMs >= MIN_SPEECH_MS) { spoke = true; s_up.start = listen_chunks::start(firstLoud); }
            }
        } else if (rms > holdBar) {
            speechMs += 30; quietMs = 0;
        } else {
            quietMs += 30;
            if (quietMs >= END_PAUSE_MS) break;
        }
        if (!spoke && elapsed >= (s_followUp ? FOLLOW_UP_MS : NO_SPEECH_MS)) break;
    }
    // When the speaking stopped: the pause that ended it is not part of the answer's wait, but
    // the person heard it as one, so the timing log counts from here.
    const uint32_t pauseMs = (spoke && quietMs >= END_PAUSE_MS) ? quietMs : 0;
    // Send the question, not the room. The 1.2 s of quiet that ended it and the wait before it
    // began are a third of the recording, and every byte has to cross WiFi before Dave can start
    // listening. Keep 400 ms before the first loud frame and 300 ms after the last.
    // (Streaming, the uploader has sent most of it already; the lead is trimmed only for a WAV.)
    int lead = 0;
    if (spoke) {
        if (quietMs > 300) { const int cut = (int)((quietMs - 300) * SR / 1000); if (cut < got) got -= cut; }
        lead = listen_chunks::start(firstLoud);
        if (lead >= got) lead = 0;
    }
    const uint32_t speechEnd = millis() - pauseMs;
    if (streaming) uplink_end();                  // a chunk may be in flight; the buffer must outlast it
    const bool viaStream = streaming && spoke && !s_up.failed && s_up.id[0];
    if (streaming && spoke)
        Serial.printf("[assist] streamed %d chunk(s), %lu B: open %lu ms, sending %lu ms (slowest %lu), stack free %lu B%s\n",
                      s_up.chunks, (unsigned long)s_up.bytes, (unsigned long)s_up.openMs, (unsigned long)s_up.sendMs,
                      (unsigned long)s_up.slowMs, (unsigned long)s_up.stackFree, viaStream ? "" : ", failed: sending the WAV");
    if (streaming && s_up.failed) Serial.printf("[assist] stream request failed: %d\n", s_up.status);
    auto trim_lead = [&]() {
        if (lead > 0) { memmove(pcm, pcm + lead, (size_t)(got - lead) * 2); got -= lead; lead = 0; }
    };
    if (!s_wakeOn) audio_mic_enable(false);
    s_level = 0;
    s_byWake = false;
    Serial.printf("[assist] heard %d samples, loudest frame %.0f, floor %.0f, speech %lu ms, %s\n",
                  got, s_maxRms, floor, (unsigned long)speechMs, spoke ? "spoke" : "silent");
    if (!s_open) { heap_caps_free(wav); return; }   // (a stream left open on Dave expires in a minute)
    // Nothing said in the follow-up window: the conversation simply rests. Not an error.
    if (!spoke && !s_stop && s_followUp) { heap_caps_free(wav); s_followUp = false; status(""); set_stage(Stage::Answered); return; }
    s_followUp = false;
    if (!spoke && !s_stop) { heap_caps_free(wav); fail("I didn't hear anything. Push to try again."); return; }

    set_stage(Stage::Thinking);
    status("Thinking...");
    char target[128];
    uint8_t *reply = nullptr; size_t rlen = 0;
    const uint32_t t0 = millis();
    int st = 0;
    int tailBytes = -1;                           // -1: sent as a WAV
    if (viaStream) {
        // The chunks Dave already has, and what is left after them, which ends the question.
        const int tail = listen_chunks::tail(s_up.sent, got);
        tailBytes = tail * 2;
        snprintf(target, sizeof(target), "/orb/v1/ask?listen=%s&chunks=%d&provider=%s%s&stream=1", s_up.id, s_up.chunks,
                 ALL[s_provider].id, s_fresh ? "&new=1" : "");
        st = dave_link::request("POST", target, (const uint8_t *)(pcm + s_up.sent), (size_t)tail * 2,
                                "audio/L16;rate=16000", &reply, &rlen, 90000);
        if (st == 412) {                          // Dave lost the session: send it all after all
            Serial.println("[assist] 412 on the streamed question: sending the WAV");
            dave_link::release(reply); reply = nullptr; rlen = 0;
            tailBytes = -1;
        }
    }
    if (tailBytes < 0) {
        // WAV header in front of the samples, then off to Dave.
        trim_lead();
        memcpy(wav, "RIFF", 4); le(wav, 4, 36 + got * 2, 4); memcpy(wav + 8, "WAVEfmt ", 8);
        le(wav, 16, 16, 4); le(wav, 20, 1, 2); le(wav, 22, 1, 2); le(wav, 24, SR, 4); le(wav, 28, SR * 2, 4);
        le(wav, 32, 2, 2); le(wav, 34, 16, 2); memcpy(wav + 36, "data", 4); le(wav, 40, got * 2, 4);
        snprintf(target, sizeof(target), "/orb/v1/ask?provider=%s%s&stream=1", ALL[s_provider].id, s_fresh ? "&new=1" : "");
        st = dave_link::request("POST", target, wav, 44 + (size_t)got * 2, "audio/wav", &reply, &rlen, 90000);
    }
    const dave_link::Timing askT = dave_link::lastTiming();
    const uint32_t tReply = millis();
    heap_caps_free(wav);
    Serial.printf("[assist] %d after %lu ms (%s)\n", st, (unsigned long)(tReply - t0),
                  tailBytes >= 0 ? "streamed" : "WAV");
    if (!s_open) { dave_link::release(reply); return; }
    char q[sizeof(Texts::q)] = "", a[sizeof(Texts::a)] = "", err[160] = "", clip[24] = "";
    int reply_parts = 0;
    if (reply) {
        json_text(reply, rlen, "question", q, sizeof(q));
        json_text(reply, rlen, "answer", a, sizeof(a));
        json_text(reply, rlen, "error", err, sizeof(err));
        json_text(reply, rlen, "audio", clip, sizeof(clip));
        reply_parts = json_int(reply, rlen, "parts");
        Serial.printf("[assist] dave: stt %d (live %d, %d chunk(s), %d ms of audio), first text %d, llm %d ms\n",
                      json_int(reply, rlen, "stt"), json_int(reply, rlen, "live"), json_int(reply, rlen, "chunks"),
                      json_int(reply, rlen, "audioMs"), json_int(reply, rlen, "firstText"), json_int(reply, rlen, "llm"));
    }
    dave_link::release(reply);
    if (q[0]) set_text(s_t->q, sizeof(s_t->q), q);
    if (st == 422) { fail("I didn't catch that. Push to try again."); return; }
    if (st == -401) { fail("Dave doesn't know this Orb any more. Push to pair again."); dave_link::forget(); set_stage(Stage::Unpaired); return; }
    if (st < 0) { fail(dave_link::lastError()[0] ? dave_link::lastError() : "Can't reach Dave."); return; }
    if (st != 200) { fail(err[0] ? err : "Dave couldn't answer."); return; }
    s_fresh = false;
    set_text(s_t->a, sizeof(s_t->a), a);
    if (!clip[0]) { status(""); set_stage(Stage::Answered); return; }

    // The spoken answer, a part at a time: part k plays while part k+1 is fetched, so the Orb
    // starts talking as soon as Dave has voiced the first part. A streamed answer ("parts":-1)
    // is still being written when this starts: its parts come until a signed 204, and the
    // final text after them. An older Dave sends a part count, or one clip with none.
    const int parts = reply_parts;
    const bool streamed = parts < 0;
    auto fetch = [&](int k, uint8_t **buf, size_t *n) -> int {
        char path[64];
        if (parts != 0) snprintf(path, sizeof(path), "/orb/v1/audio/%s/%d", clip, k);
        else snprintf(path, sizeof(path), "/orb/v1/audio/%s", clip);
        const int vs = dave_link::request("GET", path, nullptr, 0, nullptr, buf, n, 50000);
        if (vs == 200 && *buf && *n >= 2) return 200;
        dave_link::release(*buf); *buf = nullptr; *n = 0;
        if (vs != 204) Serial.printf("[assist] voice part %d: %d\n", k, vs);
        return vs == 200 ? -1 : vs;
    };
    // The answer's text from Dave (streamed answers): wait = until the model is done.
    auto update_text = [&](bool wait) {
        char path[64];
        snprintf(path, sizeof(path), "/orb/v1/answer/%s%s", clip, wait ? "" : "?wait=0");
        uint8_t *r = nullptr; size_t n = 0;
        const int as = dave_link::request("GET", path, nullptr, 0, nullptr, &r, &n, wait ? 30000 : 4000);
        char *t = (char *)ps(sizeof(Texts::a));           // PSRAM: the dave task's stack is small
        if (as == 200 && r && t && json_text(r, n, "answer", t, sizeof(Texts::a)) && t[0]) set_text(s_t->a, sizeof(s_t->a), t);
        if (wait && as == 200 && r) {
            Serial.printf("[assist] dave: llm %d, tts0 %d, first part %d ms, %d part(s)\n", json_int(r, n, "llm"),
                          json_int(r, n, "tts0"), json_int(r, n, "firstPart"), json_int(r, n, "parts"));
        }
        if (t) heap_caps_free(t);
        dave_link::release(r);
    };
    const int total = parts > 0 ? parts : 1;
    uint8_t *cur = nullptr, *next = nullptr; size_t curLen = 0, nextLen = 0;
    const uint32_t tv = millis();
    if (fetch(0, &cur, &curLen) != 200) {
        if (streamed) update_text(false);
        status(""); set_stage(Stage::Answered); return;
    }
    const uint32_t tPart = millis();
    Serial.printf("[assist] first voice part after %lu ms; %s\n", (unsigned long)(tPart - tv), streamed ? "streamed" : "fixed parts");
    bool timed = false;
    set_stage(Stage::Speaking);
    status("");
    s_stop = false;
    audio_set_voice_level(s_voiceVol);
    for (int k = 0; cur; ++k) {
        audio_play_pcm_mono(cur, curLen, true);
        if (!timed) {
            // The first sound, and where every millisecond before it went, measured from the
            // end of speech: the pause that ended the question, then the request (connect,
            // upload, Dave's work, reading the reply), then the first part's fetch.
            for (int i = 0; i < 50 && !audio_pcm_started(); ++i) vTaskDelay(pdMS_TO_TICKS(2));
            const uint32_t heard = audio_pcm_started() ? audio_pcm_started() : millis();
            Serial.printf("[assist] timing from speech end: pause %lu, request at %lu (%s%d B, connect %lu, upload %lu, dave %lu, read %lu), "
                          "reply at %lu, first part at %lu, first sound at %lu ms\n",
                          (unsigned long)pauseMs, (unsigned long)(t0 - speechEnd),
                          tailBytes >= 0 ? "streamed, tail " : "WAV ", tailBytes >= 0 ? tailBytes : got * 2,
                          (unsigned long)askT.connect, (unsigned long)askT.upload, (unsigned long)askT.wait, (unsigned long)askT.read,
                          (unsigned long)(tReply - speechEnd), (unsigned long)(tPart - speechEnd), (unsigned long)(heard - speechEnd));
            timed = true;
        }
        // While this one plays: the next part, and for a streamed answer the text so far.
        if ((streamed || k + 1 < total) && !s_stop) {
            // (Only while it is still playing, so the text never delays the next part.)
            if (fetch(k + 1, &next, &nextLen) == 200 && streamed && audio_pcm_playing(cur)) update_text(false);
        }
        const uint32_t until = millis() + (uint32_t)(curLen / 32) + 3000;
        while (audio_pcm_playing(cur) && !s_stop && s_open && millis() < until) vTaskDelay(pdMS_TO_TICKS(20));
        audio_release_pcm(cur);
        dave_link::release(cur);
        cur = next; curLen = nextLen; next = nullptr; nextLen = 0;
        if (s_stop || !s_open) break;
    }
    dave_link::release(cur);
    audio_set_voice_level(-1);
    // The whole answer on screen, once the model is done (at once if it was stopped).
    if (streamed && s_open) update_text(!s_stop);
    s_quietUntil = millis() + 1200;
    if (s_volChanged) { s_volChanged = false; s_saveVol = true; }
    // Heard all the way through (not stopped with a push, screen still up): listen once more,
    // so "how far is it from Cape Town?" needs neither the word nor a push.
    if (!s_stop && s_open) s_followUp = true;
    if (s_open) set_stage(Stage::Answered);
}

// One command, run on dave_link's worker (see command()). Ping, or a question and its follow-ups.
void assist_job() {
    const Cmd c = s_cmd;
    if (c == Cmd::Ping) {
        uint8_t *r = nullptr; size_t n = 0;
        int st = dave_link::request("GET", "/orb/v1/ping", nullptr, 0, nullptr, &r, &n, 6000);
        // The first connection after the WiFi comes up can stall; one more try before
        // telling anyone Dave is away.
        if (st < 0 && st != -401) { dave_link::release(r); r = nullptr; vTaskDelay(pdMS_TO_TICKS(500));
                                    st = dave_link::request("GET", "/orb/v1/ping", nullptr, 0, nullptr, &r, &n, 6000); }
        if (st == 200 && r) parse_providers(r, n);
        else if (st == -401) { dave_link::forget(); set_stage(Stage::Unpaired); status("Push to pair with Dave."); }   // forget() only flags the NVS wipe
        else if (s_stage == Stage::Idle && !s_listenNext) status("Dave isn't answering right now.");
        dave_link::release(r);
    }
    if (c == Cmd::Listen || (c == Cmd::Ping && s_listenNext && s_stage != Stage::Unpaired)) {
        s_listenNext = false;
        s_cmd = Cmd::Listen;
        run_question();
        while (s_followUp && s_open && s_stage == Stage::Answered) run_question();
        s_followUp = false;
        s_restAt = millis();
    }
    s_cmd = Cmd::None;
}

// The Assistant has no task of its own: its work runs on dave_link's worker, the one task that
// talks to Dave. (It had an 8 KB task; moving that stack to PSRAM to save internal RAM tripped
// lwIP's assert that TCP never runs on a PSRAM stack, 2026-11-29.)
void command(Cmd c) {
    if (c == Cmd::Listen && s_cmd == Cmd::Ping) { s_listenNext = true; return; }   // straight after the ping
    if (s_cmd != Cmd::None) return;            // one at a time
    s_cmd = c;
    if (!dave_link::post(assist_job)) {
        s_cmd = Cmd::None;
        if (c == Cmd::Listen) fail("Dave is busy. Try again in a moment.");
    }
}

void resolve_stage() {
    // Called from the screen's timer via stage(): follow dave_link while pairing.
    if (s_stage == Stage::Pairing) {
        const auto st = dave_link::state();
        if (st == dave_link::State::Paired) { set_stage(Stage::Idle); status("Push or tap, then ask."); command(Cmd::Ping); }
        else if (st == dave_link::State::Failed) { fail(dave_link::lastError()); s_stage = Stage::Unpaired; bump(); }
    }
}

// The always-on listener. Reads 30 ms frames and feeds the detector, except while the Assistant
// is using the microphone or the speaker; the detector is reset on the way back so nothing
// half-heard before the pause can complete a match after it.
bool busy_for_wake() {
    if (s_wakeTesting) return true;
    const Stage st = s_stage;
    return (s_open && (st == Stage::Listening || st == Stage::Thinking || st == Stage::Speaking)) ||
           s_cmd != Cmd::None || (int32_t)(millis() - s_quietUntil) < 0;
}

void wake_task(void *) {
    static int16_t frame[FRAME];
    bool paused = true;
    for (;;) {
        if (!s_wakeOn || !wake_word::active() || busy_for_wake()) {
            if (!paused) { wake_word::reset(); paused = true; }
            vTaskDelay(pdMS_TO_TICKS(60));
            continue;
        }
        if (paused) { audio_mic_enable(true); paused = false; }
        const int n = audio_mic_read(frame, FRAME, 200);
        if (n <= 0) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        if (busy_for_wake()) continue;
        if (s_wakeGain > 1) {
            const int g = s_wakeGain;
            for (int i = 0; i < n; ++i) { const int v = frame[i] * g; frame[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v; }
        }
        if (wake_word::feed(frame, (size_t)n)) {
            Serial.printf("[wake] \"%s\" (p=%.2f)%s\n", WAKE_MODEL.name, wake_word::stats().lastProbability,
                          s_wakeDry ? " dry run, ignored" : "");
            if (!s_wakeDry) s_woke = true;
            s_quietUntil = millis() + 1500;    // one utterance, one question
        }
    }
}

}  // namespace

void assistant::begin() {
    { Preferences p; p.begin("capsuleradar", true); s_wakeOn = p.getBool("wake", true); s_wakeGain = p.getInt("wgain", 1);
      s_modelIdx = p.getInt("wmodel", 0); p.end(); }
    if (s_modelIdx < 0 || s_modelIdx >= (int)(sizeof(MODELS) / sizeof(MODELS[0]))) s_modelIdx = 0;
    if (!wake_word::begin(WAKE_MODEL)) { Serial.println("[wake] detector did not start; push or tap still works"); return; }
    audio_mic_enable(true);
    // Stack in PSRAM: internal RAM is what the WiFi and lwIP buffers live on, and this task
    // never touches flash (no NVS), which is the one thing a PSRAM-stack task must not do.
    // Priority 4, above the flight feed's JSON parsing (1): the microphone's DMA holds only
    // 64 ms, and at equal priority a long parse let it overflow, dropping ~9% of the audio in
    // chunks that break words apart (measured 91 of 100 features a second, never a detection).
    if (xTaskCreatePinnedToCoreWithCaps(wake_task, "wake", 6144, nullptr, 4, &s_wakeTask, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
        xTaskCreatePinnedToCore(wake_task, "wake", 6144, nullptr, 4, &s_wakeTask, 0);
    Serial.printf("[wake] listening for \"%s\" (%s)\n", WAKE_MODEL.name, s_wakeOn ? "on" : "off");
}

void assistant::tick() {
    if (s_saveVol) { s_saveVol = false; save_voice_volume(); }
    // Opened by the wake word and now resting: go back to whatever was on screen before.
    if (s_returnTo >= 0 && s_restAt && s_cmd == Cmd::None &&
        (s_stage == Stage::Answered || s_stage == Stage::Error || s_stage == Stage::Idle) &&
        millis() - s_restAt > RETURN_AFTER_MS) {
        const int back = s_returnTo;
        s_returnTo = -1; s_restAt = 0;
        if (app_shell::index() == app_shell::APP_ASSISTANT) app_shell::selectApp(back);
    }
    if (!s_woke) return;
    s_woke = false;
    // From any screen: the Assistant comes up and starts listening, as if pushed.
    if (app_shell::index() != app_shell::APP_ASSISTANT) {
        s_returnTo = app_shell::index();
        app_shell::selectApp(app_shell::APP_ASSISTANT);
    }
    s_restAt = 0;
    if (!dave_link::paired() || s_stage == Stage::Unpaired) return;      // the screen says to pair
    if (s_stage == Stage::Idle || s_stage == Stage::Answered || s_stage == Stage::Error) {
        audio_play(AUDIO_WIND);       // a short tick: "I'm listening"
        s_byWake = true;
        command(Cmd::Listen);
    }
}

void assistant::setWake(bool on) {
    s_wakeOn = on;
    Preferences p; p.begin("capsuleradar", false); p.putBool("wake", on); p.end();
    if (!on && !s_open) audio_mic_enable(false);
}
bool assistant::wakeSelfTest(char *out, size_t cap) {
    if (!wake_word::active()) { snprintf(out, cap, "{\"ok\":false,\"error\":\"detector not running\"}"); return false; }
    s_wakeTesting = true;
    vTaskDelay(pdMS_TO_TICKS(300));          // let the listener finish its frame and pause
    wake_word::reset();
    const wake_word::Stats before = wake_word::stats();
    const size_t n = sizeof(kWakeTestClip) / sizeof(kWakeTestClip[0]);
    float maxp = 0; int fired = 0;
    for (size_t i = 0; i < n; i += FRAME) {
        const size_t k = (n - i) < (size_t)FRAME ? (n - i) : (size_t)FRAME;
        if (wake_word::feed(kWakeTestClip + i, k)) ++fired;
        const float p = wake_word::stats().lastProbability;
        if (p > maxp) maxp = p;
    }
    const wake_word::Stats after = wake_word::stats();
    wake_word::reset();
    s_wakeTesting = false;
    snprintf(out, cap, "{\"ok\":true,\"samples\":%u,\"features\":%lu,\"invokes\":%lu,\"maxProbability\":%.3f,\"detections\":%d}",
             (unsigned)n, (unsigned long)(after.features - before.features), (unsigned long)(after.invokes - before.invokes), maxp, fired);
    return fired > 0;
}

void assistant::pauseWake(bool on) { s_wakeTesting = on; if (on) vTaskDelay(pdMS_TO_TICKS(300)); }

void assistant::setWakeGain(int g) {
    s_wakeGain = g < 1 ? 1 : g > 32 ? 32 : g;
    Preferences p; p.begin("capsuleradar", false); p.putInt("wgain", s_wakeGain); p.end();
    wake_word::reset();
}
int assistant::wakeGain() { return s_wakeGain; }

bool assistant::wakeOn() { return s_wakeOn && wake_word::active(); }
bool assistant::wakeAvailable() { return wake_word::active(); }
int  assistant::voiceVolume() { return s_voiceVol; }
void assistant::setVoiceVolume(int pct, bool save) {
    s_voiceVol = pct < 5 ? 5 : pct > 100 ? 100 : pct;
    if (save) s_saveVol = true;       // loop() writes it in tick()
}
bool assistant::setWakeModel(int idx) {
    if (idx < 0 || idx >= (int)(sizeof(MODELS) / sizeof(MODELS[0]))) return false;
    Preferences p; p.begin("capsuleradar", false); p.putInt("wmodel", idx); p.end();   // loop() only
    return true;
}
int  assistant::wakeModel() { return s_modelIdx; }
void assistant::setWakeDry(bool on) { s_wakeDry = on; }
bool assistant::wakeDry() { return s_wakeDry; }

const char *assistant::wakeWord() {
    // "hey_jarvis" -> "Hey Jarvis"
    static char b[32];
    size_t n = 0; bool up = true;
    for (const char *p = WAKE_MODEL.name; *p && n + 1 < sizeof(b); ++p) {
        const char c = *p == '_' ? ' ' : *p;
        b[n++] = up && c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
        up = c == ' ';
    }
    b[n] = 0;
    return b;
}

void assistant::open() {
    if (!s_t) { s_t = (Texts *)ps(sizeof(Texts)); if (s_t) memset(s_t, 0, sizeof(Texts)); }
    if (!s_t) return;
    // (no task of its own: see command())
    s_open = true;
    s_fresh = true;
    { Preferences p; p.begin("capsuleradar", true); s_voiceVol = p.getInt("avol", 100); p.end(); }
    set_text(s_t->q, sizeof(s_t->q), "");
    set_text(s_t->a, sizeof(s_t->a), "");
    if (dave_link::paired()) { set_stage(Stage::Idle); status("Push or tap, then ask."); command(Cmd::Ping); }
    else { set_stage(Stage::Unpaired); status("Push to pair with Dave."); }
}

void assistant::close() {
    s_restAt = 0;
    s_returnTo = -1;      // left by hand (or by the return itself): nothing to go back to
    s_open = false;
    s_stop = true;
}

void assistant::press() {
    if (!s_t) return;
    s_returnTo = -1;      // a person is using it: stay
    switch (s_stage) {
    case Stage::Unpaired:
        if (dave_link::startPairing("Orb")) { set_stage(Stage::Pairing); status("Looking for Dave..."); }
        break;
    case Stage::Pairing: break;
    case Stage::Listening: s_stop = true; break;            // done talking
    case Stage::Thinking: break;                            // it is on its way
    case Stage::Speaking: s_stop = true; break;             // that's enough
    case Stage::Idle: case Stage::Answered: case Stage::Error:
        if (!dave_link::paired()) { set_stage(Stage::Unpaired); status("Push to pair with Dave."); break; }
        if (s_cmd == Cmd::None) command(Cmd::Listen);
        break;
    }
}

void assistant::turn(int dir) {
    s_returnTo = -1;
    // While it talks, the knob is a volume knob, like a radio's.
    if (s_stage == Stage::Speaking) {
        const int v = s_voiceVol + (dir > 0 ? 5 : -5);
        s_voiceVol = v < 5 ? 5 : v > 100 ? 100 : v;
        audio_set_voice_level(s_voiceVol);
        s_volChanged = true;
        if (s_t) status("Voice %d%%", s_voiceVol);
        return;
    }
    if (s_stage != Stage::Idle && s_stage != Stage::Answered && s_stage != Stage::Error) return;
    for (int k = 0; k < 3; ++k) {
        s_provider = (s_provider + (dir > 0 ? 1 : 2)) % 3;
        if (s_has[s_provider]) break;
    }
    s_fresh = true;   // a different model has not heard the conversation so far
    if (s_t) status("Ask %s.", ALL[s_provider].name);
}

assistant::Stage assistant::stage() { resolve_stage(); return s_stage; }
int assistant::level() { return s_level; }
const char *assistant::providerName() { return ALL[s_provider].name; }
uint32_t assistant::version() { return s_version; }
void assistant::texts(char *q, size_t qn, char *a, size_t an, char *st, size_t sn) {
    if (!s_t) { if (qn) q[0] = 0; if (an) a[0] = 0; if (sn) st[0] = 0; return; }
    portENTER_CRITICAL(&s_mux);
    snprintf(q, qn, "%s", s_t->q); snprintf(a, an, "%s", s_t->a); snprintf(st, sn, "%s", s_t->status);
    portEXIT_CRITICAL(&s_mux);
}

#else   // the simulator: a screen that explains itself

namespace {
uint32_t s_v = 1;
// simDemo(): which stage the stand-in shows, so the simulator can photograph every look the
// screen has. 0 is the stand-in's own default (Error, explaining itself).
int s_demo = 0;
}
void assistant::simDemo(int which) { s_demo = which; ++s_v; }
void assistant::begin() {}
bool assistant::wakeSelfTest(char *json, size_t cap) { if (cap) json[0] = 0; return false; }
void assistant::setWakeGain(int) {}
void assistant::pauseWake(bool) {}
int assistant::wakeGain() { return 1; }
void assistant::tick() {}
void assistant::setWake(bool) {}

bool assistant::wakeOn() { return false; }
bool assistant::wakeAvailable() { return false; }
namespace { int s_simVoice = 100; }
int  assistant::voiceVolume() { return s_simVoice; }
void assistant::setVoiceVolume(int pct, bool) { s_simVoice = pct < 5 ? 5 : pct > 100 ? 100 : pct; }
const char *assistant::wakeWord() { return ""; }
bool assistant::setWakeModel(int) { return false; }
int  assistant::wakeModel() { return 0; }
void assistant::setWakeDry(bool) {}
bool assistant::wakeDry() { return false; }
void assistant::open() { ++s_v; }
void assistant::close() {}
void assistant::press() {}
void assistant::turn(int) {}
assistant::Stage assistant::stage() {
    switch (s_demo) {
    case 1:  return Stage::Idle;
    case 2:  return Stage::Listening;
    case 3:  return Stage::Answered;
    case 4:  return Stage::Unpaired;
    default: return Stage::Error;
    }
}
int assistant::level() { return s_demo == 2 ? 70 : 0; }
const char *assistant::providerName() { return "Gemini"; }
uint32_t assistant::version() { return s_v; }
void assistant::texts(char *q, size_t qn, char *a, size_t an, char *st, size_t sn) {
    if (qn) q[0] = 0;
    if (an) a[0] = 0;
    switch (s_demo) {
    case 1: snprintf(st, sn, "%s", "Ready"); break;
    case 2: snprintf(st, sn, "%s", "Listening..."); break;
    case 3:
        snprintf(q, qn, "%s", "How far away is the Moon tonight, and is it waxing or waning?");
        snprintf(a, an, "%s", "Tonight the Moon is about 384,000 kilometres away, a little closer than "
                              "average. It is waxing: a little more of it is lit each night until the "
                              "full Moon at the end of the week, when it rises around sunset and stays "
                              "up all night. Look for it low in the east after dark.");
        snprintf(st, sn, "%s", "Gemini answered");
        break;
    case 4: snprintf(st, sn, "%s", "Not paired with Dave yet"); break;
    default: snprintf(st, sn, "%s", "The Assistant talks to Dave on the Orb itself."); break;
    }
}

#endif
