// Run from the repository root (C++17 host compiler):
// g++ -std=c++17 -Isrc tests/special_aircraft_test.cpp -o /tmp/special && /tmp/special
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "special_aircraft.h"

int main() {
    char l[32];
    // Emergencies, and they outrank everything else.
    assert(special_classify(7700, "A388", "CHX12", true, false, 1000, 1, l, sizeof(l)) == SPECIAL_EMERGENCY);
    assert(strcmp(l, "EMERGENCY 7700") == 0);
    assert(special_classify(7600, "", "", false, false, 30000, 50, l, sizeof(l)) == SPECIAL_EMERGENCY);
    assert(special_classify(7500, "", "", false, false, 30000, 50, l, sizeof(l)) == SPECIAL_EMERGENCY);
    assert(strcmp(l, "HIJACK 7500") == 0);
    // Types, exact match only.
    assert(special_classify(1200, "A388", "UAE1", false, false, 38000, 40, l, sizeof(l)) == SPECIAL_TYPE);
    assert(strcmp(l, "Airbus A380") == 0);
    assert(special_classify(1200, "A38", "", false, false, 38000, 40, l, sizeof(l)) == SPECIAL_NONE);
    assert(special_classify(1200, "B52", "", true, false, 38000, 40, l, sizeof(l)) == SPECIAL_TYPE);
    // Rescue callsigns, then military.
    assert(special_classify(-1, "EC35", "CHX29", false, false, 1500, 2, l, sizeof(l)) == SPECIAL_RESCUE);
    assert(special_classify(-1, "", "RCH123", true, false, 30000, 40, l, sizeof(l)) == SPECIAL_MILITARY);
    // Low pass: below 2000 ft, within 5 km, airborne, with a real altitude.
    assert(special_classify(-1, "C172", "N123", false, false, 1500, 4.9, l, sizeof(l)) == SPECIAL_LOW);
    assert(strcmp(l, "Low pass 1500 ft") == 0);
    assert(special_classify(-1, "C172", "N123", false, false, 1500, 5.1, l, sizeof(l)) == SPECIAL_NONE);
    assert(special_classify(-1, "C172", "N123", false, false, 2000, 1, l, sizeof(l)) == SPECIAL_NONE);
    assert(special_classify(-1, "C172", "N123", false, true, 0, 1, l, sizeof(l)) == SPECIAL_NONE);
    assert(special_classify(-1, "C172", "N123", false, false, NAN, 1, l, sizeof(l)) == SPECIAL_NONE);
    // Ordinary traffic.
    assert(special_classify(2000, "B738", "RYR1", false, false, 35000, 30, l, sizeof(l)) == SPECIAL_NONE);
    assert(l[0] == 0);
    puts("special_aircraft_test: ok");
    return 0;
}
