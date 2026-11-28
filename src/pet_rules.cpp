#include "pet_rules.h"
#include <string.h>

// See pet_rules.h for where these rules come from and the one place they differ.

namespace pet {
namespace {

uint8_t clamp100(int v) { return (uint8_t)(v < 0 ? 0 : (v > 100 ? 100 : v)); }

// Fall by d, but never below the floor; a value already under it stays where it is.
uint8_t dropTo(uint8_t v, uint8_t d, uint8_t floor) {
    if (v <= floor) return v;
    return (uint8_t)((v - floor > d) ? v - d : floor);
}

uint8_t formBit(uint8_t line, int8_t stage) { return (uint8_t)(1u << (line * STAGES + stage)); }

void addBond(State &s, uint8_t amt) {
    if (s.bondToday >= BOND_PER_DAY_CAP) return;   // bond is earned over days, not farmed
    s.bond = clamp100(s.bond + amt);
    s.bondToday = (uint8_t)(s.bondToday + amt);
}

// The streak and the bond improve the next egg's chance of the rare colouring.
int careBonus(const State &s) {
    const int st = s.streak > 30 ? 30 : s.streak;
    return st / 3 + s.bond / 25;
}

// The first care of each local day moves the owner's streak.
uint16_t registerCare(State &s, uint32_t today) {
    s.neglectMin = 0;
    s.zeroMinutes = 0;
    if (isEgg(s) || today == 0 || today == s.lastCareDay) return EV_NONE;
    if (s.lastCareDay == 0 || today == s.lastCareDay + 1) s.streak++;
    else s.streak = 1;   // a day was missed
    s.lastCareDay = today;
    s.bondToday = 0;
    if (s.streak > s.bestStreak) s.bestStreak = s.streak;
    s.bond = clamp100(s.bond + 4);
    const uint16_t st = s.streak;
    return (st == 3 || st == 7 || st == 30 || st == 100) ? EV_STREAK : EV_NONE;
}

uint16_t hatch(State &s) {
    s.stage = 0;
    s.line = s.eggLine;
    s.rare = s.eggRare;
    s.favourite = (uint8_t)roll(s, 3);
    s.favKnown = 0;
    s.bond = 0;
    s.bondToday = 0;
    s.raised |= formBit(s.line, 0);
    if (s.rare) s.raisedRare |= formBit(s.line, 0);
    return EV_HATCH;
}

// Asleep: energy comes back, the other needs fall about four times slower than awake, and
// stop well above zero. The same whether or not anybody is watching.
void sleepMinute(State &s) {
    s.energy = clamp100(s.energy + 6);
    if (s.weight > 0 && s.ageMinutes % 3 == 0) s.weight--;
    if (s.ageMinutes % 2 == 0) {
        s.fullness = dropTo(s.fullness, 1, 30);
        s.joy = dropTo(s.joy, 1, 35);
    }
    if (s.ageMinutes % 3 == 0) s.hygiene = dropTo(s.hygiene, 1, 45);
    s.zeroMinutes = 0;
}

void countMistake(State &s, uint16_t &ev) {
    s.careMistakes++;
    if (s.bond > 3) s.bond -= 3;
    ev |= EV_MISTAKE;
}

}  // namespace

uint32_t roll(State &s, uint32_t n) {
    uint32_t x = s.rng ? s.rng : 0x9E3779B9u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    s.rng = x;
    return n ? x % n : 0;
}

void init(State &s, uint32_t seed) {
    memset(&s, 0, sizeof(s));
    s.magic = MAGIC;
    s.version = VERSION;
    s.rng = seed ? seed : 0x2545F491u;
    newEgg(s);
}

bool valid(const State &s) {
    return s.magic == MAGIC && s.version == VERSION &&
           s.fullness <= 100 && s.joy <= 100 && s.energy <= 100 && s.hygiene <= 100 &&
           s.weight <= 100 && s.bond <= 100 && s.poops <= 3 &&
           s.line < LINES && s.eggLine < LINES && s.stage >= -1 && s.stage < STAGES &&
           s.favourite < 3 && s.ending <= END_RELEASE && s.lastEnd <= END_RELEASE &&
           s.sleeping <= 1 && s.rng != 0;
}

void newEgg(State &s) {
    // Rare odds first: they read the bond of the life that just ended.
    int odds = (s.lastEnd == END_FAREWELL ? 24 : 48) - careBonus(s);
    if (odds < 8) odds = 8;
    if (s.lastEnd == END_RUNAWAY) odds *= 2;

    // Prefer a line with a form not raised yet, so every creature gets met.
    uint8_t cand[LINES]; int n = 0;
    for (uint8_t l = 0; l < LINES; ++l) {
        const uint8_t all = (uint8_t)(formBit(l, 0) | formBit(l, 1) | formBit(l, 2));
        if ((s.raised & all) != all) cand[n++] = l;
    }
    s.eggLine = n ? cand[roll(s, (uint32_t)n)] : (uint8_t)roll(s, LINES);
    s.eggRare = roll(s, (uint32_t)odds) == 0;
    s.eggWarms = 0;

    s.stage = -1;
    s.line = s.eggLine;
    s.rare = 0;
    s.fullness = 80; s.joy = 80; s.energy = 80; s.hygiene = 100;
    s.poops = 0; s.weight = 0;
    s.careMistakes = 0; s.mistakeCooldown = 0; s.zeroMinutes = 0;
    s.sleeping = 0;
    s.ending = END_NONE;
    s.evoDeclinedLevel = 0;
    s.farewellDeclinedAge = 0;
    s.ageMinutes = 0;
    s.neglectMin = 0;
    s.awayFloorMin = 0;
    s.favKnown = 0;
    s.generation++;
}

uint8_t lowestNeed(const State &s) {
    uint8_t m = s.fullness;
    if (s.joy < m) m = s.joy;
    if (s.energy < m) m = s.energy;
    if (s.hygiene < m) m = s.hygiene;
    return m;
}

Mood mood(const State &s) {
    if (isEgg(s)) return MOOD_EGG;
    if (s.sleeping) return MOOD_SLEEPING;
    if (lowestNeed(s) < 25) return MOOD_SAD;
    return MOOD_HAPPY;
}

uint16_t minute(State &s, bool live) {
    if (s.ending != END_NONE) return EV_NONE;   // time stands still while it says goodbye
    uint16_t ev = EV_NONE;
    s.ageMinutes++;
    if (s.ageMinutes % 1440 == 0) s.bondToday = 0;   // the daily bond cap, even with no clock

    if (isEgg(s)) {
        if (s.ageMinutes >= EGG_HATCH_MIN) ev |= hatch(s);   // left alone, it hatches anyway
        return ev;
    }
    if (s.sleeping) { sleepMinute(s); return ev; }

    if (s.ageMinutes % MINUTES_PER_LEVEL == 0) ev |= EV_LEVEL;
    s.neglectMin++;
    if (s.weight > 0 && s.ageMinutes % 3 == 0) s.weight--;

    if (live) {
        // TamaPoke's full-speed minute.
        s.fullness = clamp100(s.fullness - 2);
        s.energy = clamp100(s.energy - 1 - (s.weight > 50 ? 1 : 0));   // overweight tires faster
        if (s.fullness > 40 && s.poops < 3 && roll(s, 100) < 15) s.poops++;
        s.hygiene = clamp100(s.hygiene - 1 - 4 * s.poops);
        int dJoy = -1;
        if (s.fullness < 30) dJoy -= 2;
        if (s.hygiene < 30) dJoy -= 2;
        s.joy = clamp100(s.joy + dJoy);
        // Letting a need hit the bottom is a care mistake, counted at most every half hour.
        if (s.mistakeCooldown > 0) s.mistakeCooldown--;
        if (lowestNeed(s) <= 10 && s.mistakeCooldown == 0) {
            countMistake(s, ev);
            s.mistakeCooldown = MISTAKE_COOLDOWN;
        }
        if (s.fullness == 0 && s.joy == 0 && s.energy == 0 && s.hygiene == 0) {
            if (s.zeroMinutes < RUNAWAY_ZERO_MIN) s.zeroMinutes++;
        } else {
            s.zeroMinutes = 0;
        }
    } else {
        // Away: the needs fall, but stop at a floor.
        s.fullness = dropTo(s.fullness, 2, AWAY_FLOOR);
        s.energy = dropTo(s.energy, 1, AWAY_FLOOR);
        s.hygiene = dropTo(s.hygiene, 1, AWAY_FLOOR);
        s.joy = dropTo(s.joy, 1, AWAY_FLOOR);
        if (s.ageMinutes % 240 == 0 && s.poops < 3) s.poops++;
        if (lowestNeed(s) <= AWAY_FLOOR) {
            if (++s.awayFloorMin >= AWAY_MISTAKE_MIN) { countMistake(s, ev); s.awayFloorMin = 0; }
        } else {
            s.awayFloorMin = 0;
        }
    }
    return ev;
}

uint16_t catchUp(State &s, uint32_t minutes) {
    if (s.ending != END_NONE) return EV_NONE;
    if (minutes > OFFLINE_CAP_MIN) minutes = OFFLINE_CAP_MIN;
    uint16_t ev = EV_NONE;
    // Switched off is gentler still: TamaPoke counts no mistakes and no neglect for time it
    // was not running, so the away minute's bookkeeping is put back after each one.
    const uint8_t mistakes = s.careMistakes, bond = s.bond;
    const uint32_t neglect = s.neglectMin;
    for (uint32_t i = 0; i < minutes; ++i) ev |= minute(s, false) & EV_HATCH;
    s.careMistakes = mistakes;
    s.bond = bond;
    s.neglectMin = neglect;
    s.awayFloorMin = 0;
    return ev;
}

bool canEvolve(const State &s) {
    if (isEgg(s) || s.sleeping || s.ending != END_NONE || s.stage >= STAGES - 1) return false;
    return level(s) >= (uint32_t)EVOLVE_LEVEL[s.stage] + s.careMistakes &&
           lowestNeed(s) >= EVOLVE_MIN_NEED;
}
bool wantsEvolve(const State &s) { return canEvolve(s) && level(s) > s.evoDeclinedLevel; }

bool canFarewell(const State &s) {
    return !isEgg(s) && !s.sleeping && s.ending == END_NONE && s.stage == STAGES - 1 &&
           s.ageMinutes >= FAREWELL_AGE_MIN;
}
bool wantsFarewell(const State &s) { return canFarewell(s) && s.ageMinutes >= s.farewellDeclinedAge; }

bool wantsToLeave(const State &s) {
    return !isEgg(s) && !s.sleeping && s.ending == END_NONE &&
           (s.zeroMinutes >= RUNAWAY_ZERO_MIN || s.neglectMin >= RUNAWAY_NEGLECT_MIN);
}

int actions(const State &s, Action *out, int max) {
    int n = 0;
    auto put = [&](Action a) { if (n < max) out[n++] = a; };
    if (s.ending != END_NONE) return 0;
    if (isEgg(s)) { put(ACT_WARM); return n; }
    if (s.sleeping) { put(ACT_LIGHT); put(ACT_CLEAN); return n; }
    if (wantsEvolve(s))        { put(ACT_EVOLVE);  put(ACT_STAY); }
    else if (wantsFarewell(s)) { put(ACT_GOODBYE); put(ACT_STAY); }
    put(ACT_BERRY_RED); put(ACT_BERRY_BLUE); put(ACT_BERRY_GREEN);
    put(ACT_TREAT); put(ACT_PLAY); put(ACT_CLEAN); put(ACT_LIGHT);
    // Last, never first: a push should not let it go by accident.
    if (wantsToLeave(s)) put(ACT_LETGO);
    return n;
}

uint16_t act(State &s, Action a, uint32_t today) {
    if (s.ending != END_NONE) return EV_DENY;
    const bool awakePet = !isEgg(s) && !s.sleeping;
    switch (a) {
    case ACT_WARM:
        if (!isEgg(s)) return EV_DENY;
        if (++s.eggWarms >= EGG_WARMS) return hatch(s);
        return EV_TAP;
    case ACT_BERRY_RED: case ACT_BERRY_BLUE: case ACT_BERRY_GREEN: {
        if (!awakePet || s.fullness >= 100) return EV_DENY;
        const uint8_t colour = (uint8_t)(a - ACT_BERRY_RED);
        uint16_t ev = EV_EAT;
        if (colour == s.favourite) {
            s.fullness = clamp100(s.fullness + 35);
            s.joy = clamp100(s.joy + 10);
            s.favKnown = 1;
            addBond(s, 2);
            ev |= EV_LOVED | EV_HEART;
        } else {
            s.fullness = clamp100(s.fullness + 25);
        }
        return ev | registerCare(s, today);
    }
    case ACT_TREAT:
        if (!awakePet) return EV_DENY;
        s.fullness = clamp100(s.fullness + 10);
        s.joy = clamp100(s.joy + 12);
        s.weight = clamp100(s.weight + 12);   // treats show
        return EV_EAT | EV_HEART | registerCare(s, today);
    case ACT_PLAY:
        if (!awakePet || s.energy < 10) return EV_DENY;   // too tired to play
        s.joy = clamp100(s.joy + 25);
        s.energy = clamp100(s.energy - 10);
        s.fullness = clamp100(s.fullness - 5);
        s.weight = clamp100(s.weight - 6);    // play burns some of the treats off
        addBond(s, 2);
        return EV_PLAY | EV_HEART | registerCare(s, today);
    case ACT_CLEAN:
        if (isEgg(s)) return EV_DENY;
        s.poops = 0;
        s.hygiene = 100;
        addBond(s, 1);
        return EV_CLEAN | registerCare(s, today);
    case ACT_LIGHT:
        if (isEgg(s)) return EV_DENY;
        s.sleeping = !s.sleeping;
        s.neglectMin = 0;
        s.zeroMinutes = 0;
        return s.sleeping ? EV_SLEEP : EV_WAKE;
    case ACT_EVOLVE:
        if (!canEvolve(s)) return EV_DENY;
        s.stage++;
        s.raised |= formBit(s.line, s.stage);
        if (s.rare) s.raisedRare |= formBit(s.line, s.stage);
        return EV_EVOLVE | registerCare(s, today);
    case ACT_STAY:
        if (wantsEvolve(s))        { s.evoDeclinedLevel = (uint8_t)(level(s) > 255 ? 255 : level(s)); return EV_HEART; }
        if (wantsFarewell(s))      { s.farewellDeclinedAge = s.ageMinutes + 1440; return EV_HEART; }
        return EV_DENY;
    case ACT_GOODBYE:
        if (!canFarewell(s)) return EV_DENY;
        s.ending = s.lastEnd = END_FAREWELL;
        return EV_BYE;
    case ACT_LETGO:
        if (!wantsToLeave(s)) return EV_DENY;
        s.ending = s.lastEnd = END_RUNAWAY;
        return EV_BYE;
    default:
        return EV_DENY;
    }
}

void finish(State &s) {
    if (s.ending != END_NONE) newEgg(s);
}

const char *actionName(Action a) {
    switch (a) {
    case ACT_WARM:        return "Warm the egg";
    case ACT_BERRY_RED:   return "Red berry";
    case ACT_BERRY_BLUE:  return "Blue berry";
    case ACT_BERRY_GREEN: return "Green berry";
    case ACT_TREAT:       return "Treat";
    case ACT_PLAY:        return "Play";
    case ACT_CLEAN:       return "Clean up";
    case ACT_LIGHT:       return "Lights";
    case ACT_EVOLVE:      return "Grow up!";
    case ACT_STAY:        return "Not yet";
    case ACT_GOODBYE:     return "Say goodbye";
    case ACT_LETGO:       return "Let it go";
    default:              return "";
    }
}

const char *formName(uint8_t line, int8_t stage) {
    static const char *const NAMES[LINES][STAGES] = {
        { "Sparkit",  "Embertail", "Cindermane" },
        { "Sproutle", "Fernback",  "Grovehorn"  },
        { "Bubbit",   "Splashfin", "Tidecrest"  },
    };
    if (line >= LINES) return "?";
    if (stage < 0) return "Egg";
    if (stage >= STAGES) stage = STAGES - 1;
    return NAMES[line][stage];
}

}  // namespace pet
