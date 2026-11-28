// Run from the repository root (C++17 host compiler):
// g++ -std=c++17 -Isrc tests/route_retry_test.cpp src/route.cpp -o /tmp/route_retry && /tmp/route_retry
// The retry policy for a failed route lookup (route_failed / route_pending in route.cpp):
// a failure backs off 5 s, 15 s, 45 s, then gives up; an answer is final.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "route.h"

int main() {
    char c[12], f[40], t[40];
    uint32_t now = 1000;

    route_request("DLH123");
    assert(route_pending(c, sizeof(c), now) && strcmp(c, "DLH123") == 0);
    assert(!route_failed("DLH123", now));              // 1st failure: wait 5 s
    assert(!route_pending(c, sizeof(c), now + 4999));
    assert(route_pending(c, sizeof(c), now + 5000));
    now += 5000;
    assert(!route_failed("DLH123", now));              // 2nd: wait 15 s
    assert(!route_pending(c, sizeof(c), now + 14999));
    assert(route_pending(c, sizeof(c), now + 15000));
    now += 15000;
    assert(!route_failed("DLH123", now));              // 3rd: wait 45 s
    assert(!route_pending(c, sizeof(c), now + 44999));
    assert(route_pending(c, sizeof(c), now + 45000));
    now += 45000;
    assert(route_failed("DLH123", now));               // 4th failure: give up
    assert(!route_pending(c, sizeof(c), now + 1000000));
    assert(route_get("DLH123", f, sizeof(f), t, sizeof(t)) && !f[0] && !t[0]);

    // A different callsign starts its own count and is due at once.
    route_request("BAW9");
    assert(route_pending(c, sizeof(c), now) && strcmp(c, "BAW9") == 0);
    assert(!route_failed("BAW9", now));
    // Selecting another aircraft meanwhile is not held up by BAW9's backoff.
    route_request("AFR1");
    assert(route_pending(c, sizeof(c), now) && strcmp(c, "AFR1") == 0);
    route_store("AFR1", "CDG", "JFK");
    assert(route_get("AFR1", f, sizeof(f), t, sizeof(t)) && strcmp(f, "CDG") == 0);
    // Back to BAW9 straight away: its backoff still holds, then it is due.
    route_request("BAW9");
    assert(!route_pending(c, sizeof(c), now + 1000));
    assert(route_pending(c, sizeof(c), now + 5000));
    now += 5000;
    // Success after a failure clears the count.
    assert(!route_failed("BAW9", now));
    route_store("BAW9", "LHR", "MAD");
    assert(!route_pending(c, sizeof(c), now));

    // millis() wrap: a retry scheduled across the wrap still waits.
    route_request("EZY7");
    const uint32_t nearWrap = 0xFFFFF000u;
    assert(!route_failed("EZY7", nearWrap));
    assert(!route_pending(c, sizeof(c), nearWrap + 4000));   // wrapped, 4 s in
    assert(route_pending(c, sizeof(c), nearWrap + 5000));

    puts("route_retry_test: ok");
    return 0;
}
