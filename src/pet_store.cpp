#include "pet_store.h"
#include "orb_time.h"
#include <string.h>
#include <time.h>
#if defined(ARDUINO)
#include <Arduino.h>
#include <Preferences.h>
#include "audio.h"
#else
#include <chrono>
#include <stdio.h>
#endif

// See pet_store.h. The rules are pet_rules.cpp; this file is time, storage and sound.

namespace {

pet::State s_pet;
bool       s_begun = false;
uint32_t   s_lastMinMs = 0;    // the minute clock, on millis: wall-clock jumps cannot move it
uint32_t   s_lastSaveMs = 0;
uint8_t    s_dirty = pet::DIRTY_NONE;
bool       s_clockApplied = false;
bool       s_onScreen = false;
bool       s_sound = true;
uint16_t   s_events = 0;
uint32_t   s_saves = 0;

uint32_t now_ms() {
#if defined(ARDUINO)
    return millis();
#else
    using namespace std::chrono;
    static const auto t0 = steady_clock::now();
    return (uint32_t)duration_cast<milliseconds>(steady_clock::now() - t0).count();
#endif
}

// The wall clock, or 0 while it is unset.
uint32_t now_epoch() {
    struct tm ti;
    if (!orb_local_time(&ti)) return 0;
    return (uint32_t)time(nullptr);
}

uint32_t seed() {
#if defined(ARDUINO)
    return esp_random() | 1u;
#else
    return (uint32_t)time(nullptr) ^ (uint32_t)(uintptr_t)&s_pet ^ now_ms() ^ 0x5bd1e995u;
#endif
}

void mark(uint8_t d) { if (d > s_dirty) s_dirty = d; }

void save() {
    const uint32_t ep = now_epoch();
    // Only a real clock reading may become the reference; with the clock unset the minutes
    // keep counting in sinceSeenMin and the old reference stands.
    if (ep && s_clockApplied) { s_pet.seenEpoch = ep; s_pet.sinceSeenMin = 0; }
#if defined(ARDUINO)
    Preferences p;
    if (p.begin("orbpet", false)) {
        p.putBytes("state", &s_pet, sizeof(s_pet));
        p.end();
    }
#endif
    ++s_saves;
    s_dirty = pet::DIRTY_NONE;
    s_lastSaveMs = now_ms();
}

// One sound per batch of events, the most important one.
void sound_for(uint16_t ev) {
    if (!s_sound || !s_onScreen || !ev) return;
#if defined(ARDUINO)
    if (!audio_present()) return;
    AudioCue c;
    if (ev & (pet::EV_HATCH | pet::EV_EVOLVE | pet::EV_STREAK | pet::EV_LEVEL)) c = AUDIO_PET_FANFARE;
    else if (ev & (pet::EV_BYE | pet::EV_DENY | pet::EV_MISTAKE))              c = AUDIO_PET_SAD;
    else if (ev & (pet::EV_HEART | pet::EV_EAT | pet::EV_PLAY))                c = AUDIO_PET_HAPPY;
    else                                                                       c = AUDIO_PET_CHIRP;
    audio_play(c);   // silent under mute and night mode: audio.cpp's quiet() decides
#endif
}

// Ticks, sounds and how urgently the result wants saving.
void absorb(uint16_t ev, bool fromOwner) {
    s_events |= ev;
    sound_for(ev);
    const uint16_t lasting = pet::EV_HATCH | pet::EV_EVOLVE | pet::EV_MISTAKE | pet::EV_BYE;
    mark(fromOwner || (ev & lasting) ? pet::DIRTY_CHANGED : pet::DIRTY_AGED);
}

}  // namespace

void pet_store::begin() {
    if (s_begun) return;
    s_begun = true;
    bool loaded = false;
#if defined(ARDUINO)
    Preferences p;
    if (p.begin("orbpet", true)) {
        if (p.getBytesLength("state") == sizeof(pet::State)) {
            pet::State tmp;
            p.getBytes("state", &tmp, sizeof(tmp));
            if (pet::valid(tmp)) { s_pet = tmp; loaded = true; }
        }
        s_sound = p.getBool("snd", true);
        p.end();
    }
#endif
    if (!loaded) {
        pet::init(s_pet, seed());
        mark(pet::DIRTY_CHANGED);   // written after the first minute, not during boot
    }
    // A goodbye interrupted by a power cut is over: the next egg is waiting.
    if (s_pet.ending != pet::END_NONE) { pet::finish(s_pet); mark(pet::DIRTY_CHANGED); }
    s_lastMinMs = s_lastSaveMs = now_ms();
#if defined(ARDUINO)
    Serial.printf("[pet] %s: %s gen %u, age %u min, sound %d\n", loaded ? "loaded" : "new egg",
                  pet::formName(s_pet.line, s_pet.stage), (unsigned)s_pet.generation,
                  (unsigned)s_pet.ageMinutes, (int)s_sound);
#endif
}

void pet_store::loop(bool onScreen) {
    if (!s_begun) return;
    s_onScreen = onScreen;
    const uint32_t now = now_ms();

    // Switched-off time, once per boot, as soon as there is a clock to measure it with.
    if (!s_clockApplied) {
        if (const uint32_t ep = now_epoch()) {
            const uint32_t off = pet::offlineMinutes(ep, s_pet.seenEpoch, s_pet.sinceSeenMin);
            if (off) {
                s_events |= pet::catchUp(s_pet, off);
#if defined(ARDUINO)
                Serial.printf("[pet] applied %u min switched off\n", (unsigned)off);
#endif
            }
            const bool first = s_pet.seenEpoch == 0;
            s_pet.seenEpoch = ep;
            s_pet.sinceSeenMin = 0;
            s_clockApplied = true;
            if (off || first) mark(pet::DIRTY_CHANGED);
        }
    }

    while ((uint32_t)(now - s_lastMinMs) >= 60000u) {
        s_lastMinMs += 60000u;
        s_pet.sinceSeenMin++;
        absorb(pet::minute(s_pet, onScreen), false);
    }

    if (pet::shouldSave(s_dirty, now, s_lastSaveMs)) save();
}

const pet::State &pet_store::state() { return s_pet; }

uint16_t pet_store::act(pet::Action a) {
    const uint16_t ev = pet::act(s_pet, a, today());
    absorb(ev, ev != pet::EV_DENY);
    return ev;
}

void pet_store::finishEnding() {
    if (s_pet.ending == pet::END_NONE) return;
    pet::finish(s_pet);
    mark(pet::DIRTY_CHANGED);
}

void pet_store::release() {
    if (pet::isEgg(s_pet) || s_pet.ending != pet::END_NONE) return;
    s_pet.ending = s_pet.lastEnd = pet::END_RELEASE;
    absorb(pet::EV_BYE, true);
}

void pet_store::newEgg() {
    pet::newEgg(s_pet);
    absorb(pet::EV_NONE, true);
}

void pet_store::wipe() {
#if defined(ARDUINO)
    Preferences p;
    if (p.begin("orbpet", false)) { p.clear(); p.end(); }
#endif
    pet::init(s_pet, seed());
    s_dirty = pet::DIRTY_NONE;   // nothing written back until it changes
}

uint16_t pet_store::takeEvents() { const uint16_t e = s_events; s_events = 0; return e; }

bool pet_store::soundOn() { return s_sound; }
void pet_store::setSound(bool on) {
    s_sound = on;
#if defined(ARDUINO)
    Preferences p;
    if (p.begin("orbpet", false)) { p.putBool("snd", on); p.end(); }
#endif
}
void pet_store::previewSound() {
#if defined(ARDUINO)
    if (audio_present()) audio_play(AUDIO_PET_HAPPY);
#endif
}

uint32_t pet_store::saves() { return s_saves; }
bool pet_store::clockKnown() { return s_clockApplied; }

uint32_t pet_store::today() {
    struct tm ti;
    if (!orb_local_time(&ti)) return 0;
    return pet::days_from_civil(ti.tm_year + 1900, (unsigned)ti.tm_mon + 1, (unsigned)ti.tm_mday);
}

void pet_store::advance(uint32_t minutes, bool live) {
    for (uint32_t i = 0; i < minutes; ++i) { s_pet.sinceSeenMin++; absorb(pet::minute(s_pet, live), false); }
}

void pet_store::replaceForTest(const pet::State &s) { if (pet::valid(s)) s_pet = s; }
