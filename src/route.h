#pragma once
// Shared route state (origin -> destination by callsign). Portable: the UI thread
// requests a lookup, a network task fulfils it, the UI reads the result.
#include <stddef.h>
#include <stdint.h>

void route_request(const char *callsign);                     // UI: want a route for this callsign
// task: is a lookup due now? Returns the callsign. A callsign whose last lookup FAILED is
// not due again until its backoff has run out (see route_failed).
bool route_pending(char *callOut, size_t n, uint32_t nowMs);
void route_store(const char *callsign, const char *from, const char *to);  // task/sim: store result
bool route_get(const char *callsign, char *from, size_t fn, char *to, size_t tn); // UI: read result

// task: the lookup for this callsign failed (no WiFi, timeout, HTTP or parse error), as
// opposed to the service answering that it knows no route. The next try waits
// ROUTE_RETRY_BASE_MS, then three times as long each time; after ROUTE_RETRY_MAX retries
// an empty result is stored so the task stops asking this session. Returns true when it
// gave up.
bool route_failed(const char *callsign, uint32_t nowMs);
