// Run from the repository root (C++17 host compiler):
// g++ -std=c++17 -Isrc tests/pet_rules_test.cpp src/pet_rules.cpp -o /tmp/pet_rules && /tmp/pet_rules
// The Pet app's rules (pet_rules.h): hatching, needs, the away floor, growing up, the endings,
// the daily streak, and the storage/clock policy pet_store.cpp follows.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "pet_rules.h"

using namespace pet;

static State hatched(uint32_t seed = 1234) {
    State s;
    init(s, seed);
    for (int i = 0; i < 3; ++i) act(s, ACT_WARM, 0);
    assert(!isEgg(s));
    return s;
}

static bool offers(const State &s, Action a) {
    Action list[ACT_COUNT];
    const int n = actions(s, list, ACT_COUNT);
    for (int i = 0; i < n; ++i) if (list[i] == a) return true;
    return false;
}

static void feedWell(State &s) {
    s.fullness = s.joy = s.energy = 90; s.hygiene = 100; s.poops = 0;
}

int main() {
    // A new pet is a valid egg, and the egg hatches after three warms ...
    {
        State s; init(s, 1);
        assert(valid(s) && isEgg(s) && s.generation == 1);
        assert(offers(s, ACT_WARM) && !offers(s, ACT_PLAY));
        assert(act(s, ACT_WARM, 0) == EV_TAP);
        assert(act(s, ACT_WARM, 0) == EV_TAP);
        assert(act(s, ACT_WARM, 0) & EV_HATCH);
        assert(s.stage == 0 && s.raised != 0);
        assert(act(s, ACT_WARM, 0) == EV_DENY);
    }
    // ... or by itself after three minutes, watched or not.
    {
        State s; init(s, 2);
        assert(!(minute(s, false) & EV_HATCH));
        minute(s, false);
        assert(minute(s, false) & EV_HATCH);
    }
    // Live: food falls 2 a minute, and nothing is floored.
    {
        State s = hatched();
        const uint8_t f = s.fullness;
        minute(s, true);
        assert(s.fullness == f - 2);
        for (int i = 0; i < 200; ++i) minute(s, true);
        assert(s.fullness == 0 && s.energy == 0);
        assert(s.careMistakes >= 1);                    // a need hit the bottom while watched
    }
    // Away: the same needs stop at the floor, and a mistake takes six hours on it.
    {
        State s = hatched();
        for (int i = 0; i < 120; ++i) minute(s, false);
        assert(s.fullness == AWAY_FLOOR && s.joy == AWAY_FLOOR && s.energy == AWAY_FLOOR);
        assert(s.careMistakes == 0);
        for (int i = 0; i < AWAY_MISTAKE_MIN; ++i) minute(s, false);
        assert(s.careMistakes == 1);
        assert(s.poops >= 1);                           // one every four hours away
    }
    // Asleep: energy refills, the rest falls slowly and stops high.
    {
        State s = hatched();
        s.energy = 10;
        assert(act(s, ACT_LIGHT, 0) == EV_SLEEP);
        assert(offers(s, ACT_LIGHT) && !offers(s, ACT_PLAY));
        assert(act(s, ACT_PLAY, 0) == EV_DENY);
        for (int i = 0; i < 600; ++i) minute(s, true);
        assert(s.energy == 100 && s.fullness == 30 && s.joy == 35 && s.hygiene == 45);
        assert(s.careMistakes == 0 && !wantsToLeave(s));
        assert(act(s, ACT_LIGHT, 0) == EV_WAKE);
    }
    // Berries: exactly one colour is the favourite, found by feeding.
    {
        State s = hatched();
        int loved = 0;
        for (int c = 0; c < 3; ++c) {
            s.fullness = 20;
            const uint16_t ev = act(s, (Action)(ACT_BERRY_RED + c), 0);
            assert(ev & EV_EAT);
            if (ev & EV_LOVED) { ++loved; assert(s.fullness == 55 && c == s.favourite); }
            else assert(s.fullness == 45);
        }
        assert(loved == 1 && s.favKnown);
        s.fullness = 100;
        assert(act(s, ACT_BERRY_RED, 0) == EV_DENY);   // full
    }
    // Treats put weight on; play takes it off and needs energy.
    {
        State s = hatched();
        act(s, ACT_TREAT, 0);
        assert(s.weight == 12);
        act(s, ACT_PLAY, 0);
        assert(s.weight == 6);
        s.energy = 5;
        assert(act(s, ACT_PLAY, 0) == EV_DENY);
    }
    // Growing up: level 12 for the first form, each mistake a level later, every need >= 40,
    // and never by itself.
    {
        State s = hatched();
        s.ageMinutes = (EVOLVE_LEVEL[0] - 1) * MINUTES_PER_LEVEL - 1;   // level 11
        feedWell(s);
        assert(!canEvolve(s));
        s.ageMinutes += 1;                                            // level 12
        assert(canEvolve(s) && offers(s, ACT_EVOLVE));
        s.careMistakes = 1;
        assert(!canEvolve(s));
        s.ageMinutes += MINUTES_PER_LEVEL;
        assert(canEvolve(s));
        s.joy = 39;
        assert(!canEvolve(s));
        s.joy = 90;
        for (int i = 0; i < 30; ++i) { minute(s, false); feedWell(s); }
        assert(s.stage == 0);                                         // waits for the owner
        // "Not yet" holds it until the next level.
        assert(act(s, ACT_STAY, 0) == EV_HEART && !wantsEvolve(s) && canEvolve(s));
        s.ageMinutes += MINUTES_PER_LEVEL;
        assert(wantsEvolve(s));
        assert(act(s, ACT_EVOLVE, 0) & EV_EVOLVE);
        assert(s.stage == 1);
    }
    // The final form: a happy goodbye after three days, then a new egg, a new generation.
    {
        State s = hatched();
        s.stage = 2;
        feedWell(s);
        s.ageMinutes = FAREWELL_AGE_MIN - 1;
        assert(!canFarewell(s) && !canEvolve(s));
        s.ageMinutes++;
        assert(wantsFarewell(s) && offers(s, ACT_GOODBYE));
        act(s, ACT_STAY, 0);
        assert(!wantsFarewell(s));
        s.ageMinutes += 1440;
        assert(wantsFarewell(s));
        const uint16_t gen = s.generation;
        assert(act(s, ACT_GOODBYE, 0) == EV_BYE);
        assert(s.ending == END_FAREWELL && actions(s, nullptr, 0) == 0);
        assert(minute(s, true) == EV_NONE);                          // time stops for it
        finish(s);
        assert(isEgg(s) && s.ending == END_NONE && s.lastEnd == END_FAREWELL && s.generation == gen + 1);
        assert(valid(s));
    }
    // Running away: an hour at zero while watched, or three days with no care at all. Letting
    // it go is offered last, and any care at all takes the wish away.
    {
        State s = hatched();
        for (int i = 0; i < 300; ++i) minute(s, true);
        assert(wantsToLeave(s));
        Action list[ACT_COUNT];
        const int n = actions(s, list, ACT_COUNT);
        assert(list[n - 1] == ACT_LETGO && list[0] != ACT_LETGO);
        act(s, ACT_CLEAN, 0);
        assert(!wantsToLeave(s));
        State t = hatched();
        for (uint32_t i = 0; i < RUNAWAY_NEGLECT_MIN; ++i) minute(t, false);
        assert(wantsToLeave(t));
        assert(act(t, ACT_LETGO, 0) == EV_BYE && t.lastEnd == END_RUNAWAY);
        finish(t);
        assert(isEgg(t));
    }
    // Switched off: gentle, capped at two weeks, no mistakes, no growing up, no leaving.
    {
        State s = hatched();
        feedWell(s);
        s.ageMinutes = 20 * 60;
        catchUp(s, 30u * 24 * 60);
        assert(s.ageMinutes == 20 * 60 + OFFLINE_CAP_MIN);
        assert(s.fullness == AWAY_FLOOR && s.careMistakes == 0 && s.stage == 0 && !wantsToLeave(s));
        State e; init(e, 9);
        assert(catchUp(e, 10) & EV_HATCH);                           // an egg hatches meanwhile
    }
    // The daily streak: one step per local day, reset by a missed day, nothing without a clock.
    {
        State s = hatched();
        const uint32_t d = days_from_civil(2026, 11, 29);
        assert(days_from_civil(1970, 1, 1) == 0 && days_from_civil(2026, 12, 1) == d + 2);
        assert(days_from_civil(2027, 1, 1) == days_from_civil(2026, 12, 31) + 1);
        act(s, ACT_CLEAN, 0);
        assert(s.streak == 0);
        act(s, ACT_CLEAN, d);     assert(s.streak == 1);
        act(s, ACT_CLEAN, d);     assert(s.streak == 1);
        act(s, ACT_CLEAN, d + 1); assert(s.streak == 2);
        assert(act(s, ACT_CLEAN, d + 2) & EV_STREAK);                 // three days
        act(s, ACT_CLEAN, d + 5); assert(s.streak == 1 && s.bestStreak == 3);
    }
    // Bond can't be farmed in a day.
    {
        State s = hatched();
        for (int i = 0; i < 50; ++i) { s.energy = 100; act(s, ACT_PLAY, 0); }
        assert(s.bond <= BOND_PER_DAY_CAP + 2);
    }
    // New eggs go to a line not fully raised yet.
    {
        State s; init(s, 77);
        s.raised = 0x3F;                                              // lines 0 and 1 complete
        for (int i = 0; i < 20; ++i) { newEgg(s); assert(s.eggLine == 2); }
    }
    // Storage that is not ours, or out of range, is refused.
    {
        State s = hatched();
        State bad = s; bad.version = VERSION + 1; assert(!valid(bad));
        bad = s; bad.fullness = 101; assert(!valid(bad));
        bad = s; bad.line = LINES; assert(!valid(bad));
        bad = s; bad.magic = 0; assert(!valid(bad));
        assert(valid(s));
    }
    // Same seed, same pet: the dice live in the state.
    {
        State a = hatched(42), b = hatched(42);
        for (int i = 0; i < 500; ++i) { minute(a, true); minute(b, true); }
        assert(memcmp(&a, &b, sizeof(State)) == 0);
    }
    // Off time: the wall-clock gap minus what was already ticked; never negative, never
    // without a clock, nothing for a restart.
    {
        const uint32_t t = 1800000000u;
        assert(offlineMinutes(t, 0, 0) == 0);
        assert(offlineMinutes(t, t + 600, 0) == 0);                  // clock went backwards
        assert(offlineMinutes(t + 60, t, 0) == 0);                   // under two minutes
        assert(offlineMinutes(t + 3600, t, 0) == 60);
        assert(offlineMinutes(t + 3600, t, 10) == 50);               // ten already ticked
        assert(offlineMinutes(t + 3600, t, 90) == 0);
    }
    // Saves: an action waits for the minute, ageing alone for ten.
    {
        assert(!shouldSave(DIRTY_NONE, 10u * 60 * 60 * 1000, 0));
        assert(!shouldSave(DIRTY_CHANGED, 59999, 0));
        assert(shouldSave(DIRTY_CHANGED, 60000, 0));
        assert(!shouldSave(DIRTY_AGED, 599999, 0));
        assert(shouldSave(DIRTY_AGED, 600000, 0));
        assert(shouldSave(DIRTY_CHANGED, 30000, 0xFFFFFFFFu - 40000));  // millis wrap
    }
    // Every action has a name; every form has a name.
    for (int a = 0; a < ACT_COUNT; ++a) assert(actionName((Action)a)[0]);
    for (int l = 0; l < LINES; ++l) for (int st = 0; st < STAGES; ++st) assert(formName(l, st)[0] != '?');

    printf("pet_rules_test: all passed\n");
    return 0;
}
