#pragma once
// The Pet app's rules: needs, ageing, growing up, and how a life ends. Portable: no Arduino,
// no LVGL, no clock. pet_store.cpp feeds it minutes and actions and keeps it in NVS;
// pet_view.cpp draws it; tests/pet_rules_test.cpp holds the rules still on the host.
//
// WHERE THIS COMES FROM
//
// The rule set is TamaPoke's (github.com/socquique/TamaPoke, Quique Tortosa and the TamaPoke
// contributors), as carried in Lerxtwood/capsule-radar's feature/tamapoke-merge branch, which
// is TamaPoke 1.2 and was published under the MIT licence (TamaPoke moved to CC BY-NC-SA 4.0
// after 1.21). This is a re-implementation from reading that code, not a copy of it: the
// numbers (how fast each need falls, the floors, when a form grows up, the three endings) are
// TamaPoke's, the code is ours.
//
// What is NOT taken: TamaPoke's creatures are Gen-1 Pokemon, named and drawn by Nintendo /
// Game Freak, with animated art from PMD SpriteCollab under CC BY-NC 4.0. None of that is
// reusable here. The three lines below are original creatures with original names, drawn in
// code by pet_sprites.h. TamaPoke's Pokedex, rarity tiers, battle stats, minigames, medals and
// nicknames are not ported either; see docs/pet.md for the list and why.
//
// One deliberate change to the rules, because the Orb is not a toy that sits in your hand:
// TamaPoke ticks its full-speed rules all the time, so its food bar empties in under an hour.
// On an Orb the pet is one app among several and is mostly not on screen. So the full-speed
// ("live") rules apply only while the Pet app is shown, and the rest of the time it runs the
// gentle "away" rules TamaPoke used for time spent switched off: needs fall, but stop at a
// floor, so it is hungry when you come back rather than ruined. Being away for a long time
// still counts against it (one care mistake per six hours a need sits on its floor), and three
// days with no care at all is enough for it to want to leave.
#include <stdint.h>

namespace pet {

constexpr int LINES  = 3;   // three creature lines, each egg -> 3 forms
constexpr int STAGES = 3;

// How a life ended, or is ending.
enum End : uint8_t { END_NONE = 0, END_FAREWELL, END_RUNAWAY, END_RELEASE };

enum Mood : uint8_t { MOOD_HAPPY, MOOD_SAD, MOOD_SLEEPING, MOOD_EGG };

// What the knob can choose. The list on offer depends on the state (actions()).
enum Action : uint8_t {
    ACT_WARM = 0,     // the egg: three warms and it hatches (it hatches by itself after 3 min)
    ACT_BERRY_RED,
    ACT_BERRY_BLUE,
    ACT_BERRY_GREEN,  // one of the three is this pet's favourite, and it is not told which
    ACT_TREAT,        // cheers it up, fills it a little, and puts weight on
    ACT_PLAY,
    ACT_CLEAN,
    ACT_LIGHT,        // put to sleep / wake up
    ACT_EVOLVE,       // offered when it is ready to grow up; growing is never automatic
    ACT_STAY,         // "not yet": decline growing up or saying goodbye, asked again later
    ACT_GOODBYE,      // a final form that has lived its full life (3 days) can leave happily
    ACT_LETGO,        // a pet that wants to leave, after neglect
    ACT_COUNT
};

// What happened, as bits, for the screen and the sound.
enum Event : uint16_t {
    EV_NONE    = 0,
    EV_EAT     = 1 << 0,
    EV_HEART   = 1 << 1,   // it liked that
    EV_LOVED   = 1 << 2,   // the favourite berry (found out now, remembered)
    EV_PLAY    = 1 << 3,
    EV_CLEAN   = 1 << 4,
    EV_HATCH   = 1 << 5,
    EV_EVOLVE  = 1 << 6,
    EV_LEVEL   = 1 << 7,
    EV_DENY    = 1 << 8,   // not now (asleep, an egg, ...)
    EV_BYE     = 1 << 9,   // an ending started
    EV_MISTAKE = 1 << 10,  // a care mistake was counted
    EV_STREAK  = 1 << 11,  // a daily-care streak reached 3, 7, 30 or 100 days
    EV_SLEEP   = 1 << 12,
    EV_WAKE    = 1 << 13,
    EV_TAP     = 1 << 14,  // the egg was warmed
};

// Tunables. Named here, not inline, and the host test reads the same names.
constexpr uint32_t MINUTES_PER_LEVEL  = 60;
constexpr uint8_t  EVOLVE_LEVEL[STAGES - 1] = { 12, 30 };   // stage 0 -> 1, 1 -> 2
constexpr uint8_t  EVOLVE_MIN_NEED    = 40;                 // every need at least this, to grow
constexpr uint32_t FAREWELL_AGE_MIN   = 3u * 24 * 60;       // a final form's full life
constexpr uint32_t EGG_HATCH_MIN      = 3;
constexpr uint8_t  EGG_WARMS          = 3;
constexpr uint8_t  RUNAWAY_ZERO_MIN   = 60;                 // live: an hour with every need at 0
constexpr uint32_t RUNAWAY_NEGLECT_MIN = 3u * 24 * 60;      // or three days with no care at all
constexpr uint32_t OFFLINE_CAP_MIN    = 14u * 24 * 60;      // switched off longer than 2 weeks
constexpr uint8_t  AWAY_FLOOR         = 15;
constexpr uint16_t AWAY_MISTAKE_MIN   = 6 * 60;
constexpr uint8_t  MISTAKE_COOLDOWN   = 30;
constexpr uint8_t  BOND_PER_DAY_CAP   = 8;

// Everything that persists. Plain data, one NVS blob (pet_store.cpp). The layout is
// versioned: bump VERSION when it changes, and a stored blob of any other version is
// treated as absent rather than misread.
struct State {
    uint8_t  magic;            // 'P'
    uint8_t  version;
    // needs, 0..100
    uint8_t  fullness, joy, energy, hygiene;
    uint8_t  poops;            // 0..3 on the floor
    uint8_t  weight;           // 0..100: treats add, play burns
    // who it is
    uint8_t  line;             // 0..LINES-1
    int8_t   stage;            // -1 = egg, else 0..STAGES-1
    uint8_t  rare;             // the rare colouring
    uint8_t  favourite;        // berry 0..2, hidden until fed
    uint8_t  favKnown;
    // the egg it will hatch into, rolled when the egg is laid
    uint8_t  eggLine, eggRare, eggWarms;
    // care
    uint8_t  careMistakes;     // each one holds growing up back a level
    uint8_t  mistakeCooldown;  // live minutes until another can count
    uint8_t  zeroMinutes;      // live minutes with every need at 0
    uint8_t  sleeping;
    uint8_t  bond, bondToday;  // 0..100, slowly, from care
    uint8_t  ending;           // END_* in progress (the screen plays it, then finish())
    uint8_t  lastEnd;          // how the last life ended (changes the next egg's odds)
    uint8_t  evoDeclinedLevel; // "not yet": ask again at the next level
    uint8_t  raised;           // bit (line*3 + stage) for each form ever raised
    uint8_t  raisedRare;
    uint8_t  pad0;
    uint16_t streak, bestStreak;   // days in a row with some care (the owner's, kept across lives)
    uint16_t generation;           // lives so far
    uint16_t awayFloorMin;         // away minutes with some need on its floor
    uint32_t ageMinutes;
    uint32_t farewellDeclinedAge;  // "stay": ask again at this age
    uint32_t neglectMin;           // minutes since the last care of any kind
    uint32_t lastCareDay;          // local day number, 0 = never / clock unset
    uint32_t seenEpoch;            // a wall-clock time this state was current at (0 = never)
    uint32_t sinceSeenMin;         // minutes already applied since seenEpoch (see offlineMinutes)
    uint32_t rng;                  // xorshift32 state, so a restored pet rolls the same dice
};
constexpr uint8_t MAGIC = 'P';
constexpr uint8_t VERSION = 1;

// A fresh state: an egg, first life. `seed` must not be 0 (0 is replaced).
void init(State &s, uint32_t seed);
// A blob read back from storage is fit to use (right magic/version, values in range). A state
// that is not is replaced, never repaired, because a half-right pet is worse than a new egg.
bool valid(const State &s);
// Lay the next egg (after an ending). Keeps the owner's streak and the raised record.
void newEgg(State &s);

inline uint32_t level(const State &s) { return 1 + s.ageMinutes / MINUTES_PER_LEVEL; }
inline bool isEgg(const State &s) { return s.stage < 0; }
uint8_t lowestNeed(const State &s);
Mood mood(const State &s);

// One minute passing. `live` = the Pet app is on screen (full-speed rules); otherwise the
// gentle away rules. Returns the Events that happened.
uint16_t minute(State &s, bool live);
// Time the device was switched off: away rules, capped at OFFLINE_CAP_MIN, never grows it up
// or ends it (that waits for the owner to see it). Returns Events (only EV_HATCH possible).
uint16_t catchUp(State &s, uint32_t minutes);

// Do something. `today` is the local day number (days_from_civil), 0 when the clock is unset,
// which only means the daily streak cannot move.
uint16_t act(State &s, Action a, uint32_t today);
// The ending the screen has finished playing: lay the next egg.
void finish(State &s);

bool canEvolve(const State &s);
bool wantsEvolve(const State &s);    // canEvolve and not declined at this level
bool canFarewell(const State &s);
bool wantsFarewell(const State &s);
bool wantsToLeave(const State &s);   // neglected long enough to run away

// The actions on offer right now, in knob order. Returns the count (<= max).
int actions(const State &s, Action *out, int max);
const char *actionName(Action a);

// Names, original to this firmware.
const char *formName(uint8_t line, int8_t stage);

// Days since 1970-01-01 for a civil date (Howard Hinnant's algorithm). For the daily streak.
inline uint32_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (uint32_t)(era * 146097 + (int)doe - 719468);
}

// Deterministic dice, carried in the state.
uint32_t roll(State &s, uint32_t n);   // 0..n-1

// ---- storage and clock policy (pet_store.cpp), here so the host test can hold it -------

// How much switched-off time to apply, once the wall clock is known.
//
// The state remembers a wall-clock time it was current at (seenEpoch) and how many minutes
// it has been moved on since then (sinceSeenMin), which keeps counting while the clock is
// unset. So whatever happened in between (a reboot with no clock, a session that never got
// NTP, a power cut ten minutes after the last save) the minutes already applied are never
// applied twice: off time is the wall-clock gap minus what was already ticked. A clock that
// went backwards, or a state that has never seen a clock, applies nothing.
inline uint32_t offlineMinutes(uint32_t nowEpoch, uint32_t seenEpoch, uint32_t sinceSeenMin) {
    if (!seenEpoch || nowEpoch <= seenEpoch) return 0;
    const uint32_t elapsed = (nowEpoch - seenEpoch) / 60;
    const uint32_t off = elapsed > sinceSeenMin ? elapsed - sinceSeenMin : 0;
    return off < 2 ? 0 : off;   // a restart's worth of seconds is not worth a catch-up
}

// When to write the state to NVS. Never more than once a minute: something the owner did
// waits for the minute to pass; the pet merely getting older waits ten.
enum Dirty : uint8_t { DIRTY_NONE = 0, DIRTY_AGED = 1, DIRTY_CHANGED = 2 };
constexpr uint32_t SAVE_MIN_GAP_MS = 60u * 1000;
constexpr uint32_t SAVE_AGED_MS    = 10u * 60 * 1000;
inline bool shouldSave(uint8_t dirty, uint32_t nowMs, uint32_t lastSaveMs) {
    const uint32_t gap = nowMs - lastSaveMs;
    if (dirty >= DIRTY_CHANGED) return gap >= SAVE_MIN_GAP_MS;
    if (dirty == DIRTY_AGED)    return gap >= SAVE_AGED_MS;
    return false;
}

}  // namespace pet
