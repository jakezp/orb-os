#pragma once
// ES8311 codec + speaker: short alert "pings". Device-only.
//
// Bus discipline: the ES8311 is configured over the shared I2C bus, so audio_begin()
// MUST run on core 1 (setup), like the other I2C devices. Playback afterwards only
// touches the I2S peripheral + the PA GPIO (no I2C), so it runs in its own task.
#include <stdbool.h>

enum AudioCue {
    AUDIO_NEW   = 0,   // new aircraft entered range (soft single beep)
    AUDIO_ALERT = 1,   // emergency / military contact (urgent double beep)
    AUDIO_CHIME = 3,   // top-of-hour clock chime (gentle descending phrase)
    AUDIO_WIND  = 5,   // one detent of winding the clock's mainspring (a short dry tick)
    // 2, 4 and 6..9 are internal (self-test, preview, theme PCM, SD files). Public cues
    // continue from 10.
    AUDIO_SPECIAL   = 10,   // a special aircraft: a sonar ping with its echo
    AUDIO_EMERGENCY = 11,   // an emergency squawk: three quick rising sweeps
    // The Pet app (pet_store.cpp). Short, soft, and automatic as far as mute and night mode are
    // concerned: they go through audio_play() like every other cue, so quiet() silences them.
    AUDIO_PET_CHIRP   = 12, // a warm, a clean, lights: one short blip
    AUDIO_PET_HAPPY   = 13, // fed, played with, loved: two rising notes
    AUDIO_PET_FANFARE = 14, // hatched, grew up, a level, a streak: three rising notes
    AUDIO_PET_SAD     = 15, // not now, or a goodbye: two falling notes
};

bool audio_begin();                 // init ES8311 + I2S + PA + playback task (call on core 1)
#include <stdint.h>
#include <stddef.h>
uint32_t audio_stack_free_bytes();  // bytes of its stack never touched, for /taskmem
bool audio_present();
void audio_set_volume(int pct);     // 0..100 (software amplitude)
void audio_set_muted(bool muted);
// Night mode: every automatic sound silent, exactly like mute, and a spoken answer
// (audio_play_pcm_mono with ignoreMute, the Assistant answering a question somebody asked)
// capped at NIGHT_VOICE_MAX_PCT. Kept apart from mute so the clock never rewrites the
// owner's own mute setting. Every playback path tests both here, in one place.
void audio_set_night(bool night);
void audio_play(AudioCue cue);      // non-blocking: signals the playback task
// Play a caller-owned PCM buffer: 16 kHz, 16-bit, stereo interleaved, the same format the
// built-in chimes are in. Non-blocking. The buffer must outlive the playback, which is why
// theme_audio holds its sounds for as long as the theme is active rather than handing over
// something it is about to free.
// `ignoreMute` is for a preview: picking a chime out of a menu is a deliberate "let me hear
// it", the same reason cue 4 and the self-test ignore mute, and a picker that plays nothing
// because the device is muted is a picker you cannot use.
// `trimPct` scales this one sound against the device volume, 0..100, and 0 plays nothing at
// all rather than writing silence to the speaker. It exists because the clock's tick and the
// hourly chime are the two sounds somebody lives with rather than hears occasionally: an
// aircraft alert is welcome at whatever the volume knob says, and a tick at that level is a
// dripping tap. See audio_set_tick_level.
void audio_play_pcm(const uint8_t *pcm, size_t bytes, bool ignoreMute = false, int trimPct = 100);

// How loud the clock's tick and the hourly chime are, each against the device volume, 0..100.
// Zero is off.
//
// Deliberately low, because a theme that arrives ticking at full volume is one somebody
// switches off rather than turns down, and the quiet version is the one that earns its place
// on a desk. The TICK starts at 20 and the chime at 30: a chime is an event once an hour and
// a tick is a thing in the room all day, so the tick has to be quieter than feels right when
// you are listening for it. Zion's number, after living with it.
void audio_set_tick_level(int pct);
int  audio_tick_level();
void audio_set_chime_level(int pct);
int  audio_chime_level();
// Stop `pcm` if it is playing and WAIT until the playback task has let go of it, so the
// caller can free it. Interrupting alone is not enough: the task can be halfway through a
// chunk when the request to stop arrives, and freeing under it is a use-after-free that would
// surface as noise or a crash rather than as anything obviously about audio. Bounded, so a
// wedged task cannot hang the caller.
void audio_release_pcm(const uint8_t *pcm);
// Mono 16 kHz 16-bit PCM, played on both channels (a spoken answer). Same ownership rules as
// audio_play_pcm: the buffer must outlive the playback; free it after audio_release_pcm().
void audio_play_pcm_mono(const uint8_t *pcm, size_t bytes, bool ignoreMute = false);
// True while `pcm` is queued or playing.
bool audio_pcm_playing(const uint8_t *pcm);
// Play a theme sound round and round with no gap between passes, for a hum rather than a tick
// (clock_style "tickLoop"). Call it every second for as long as it should sound: it stops by
// itself 2.5 s after the last call, or at audio_loop_stop(), quiet(), or any other sound.
// It never cuts into a sound already playing; it starts once that has finished.
void audio_loop_pcm(const uint8_t *pcm, size_t bytes, int trimPct);
void audio_loop_stop();
// millis() when the last mono PCM's first samples went to the codec; 0 while it is queued.
uint32_t audio_pcm_started();
// The level mono playback (spoken answers) uses, 0..100, independent of the alert volume; -1
// follows the device volume. Read per chunk, so a change lands mid-answer.
void audio_set_voice_level(int pct);

// Play raw PCM straight off the SD card, in pieces, without loading it first.
//
// This is what lets a chime be as long as somebody wants. Holding one in memory is what
// created a length limit at all, and on a chip where the clock alone takes two and a half
// megabytes there is no length that would be both generous and safe. A chime rings once an
// hour; the card has an easy time of it.
//
// `preview` means somebody is browsing the picker: it ignores mute, and it is the one thing
// allowed to cut a chime short. Otherwise a chime plays to the end, because an aircraft beep
// arriving at ten past the hour has no business truncating it.
void audio_play_file(const char *path, bool preview = false);
void audio_selftest();              // ~2 s continuous tone for by-ear verification

// Named chime library (real recorded audio, baked into flash — see chime_westminster.h).
// AUDIO_CHIME plays whichever index is currently selected via audio_set_chime().
int         audio_chime_count();          // number of chimes available
const char *audio_chime_name(int idx);    // display name, bounds-checked
int         audio_chime_index();          // currently selected chime
void        audio_set_chime(int idx);     // select active chime (caller persists the index)
void        audio_preview_chime(int idx); // play a specific chime once, ignoring mute (picker UI)

// ---- The microphones (ES7210), for the Assistant --------------------------------
// Off by default: receiving needs a second set of I2S DMA buffers in internal RAM, so the
// Assistant switches the microphones on when it starts listening and off when it is left.
// While on, the speaker still plays as before. Device only.
bool audio_mic_enable(bool on);
bool audio_mic_on();
// Up to maxSamples of 16 kHz, 16-bit mono speech (MIC1). Blocks up to timeoutMs. Returns the
// number of samples read; 0 if the microphones are off or nothing came.
int  audio_mic_read(int16_t *out, int maxSamples, int timeoutMs);

