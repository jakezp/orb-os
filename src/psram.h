#pragma once
// Memory for a buffer that has no business in internal RAM. Internal RAM is what WiFi,
// lwIP and TLS run out of (about 30 KB was left free with Steam Punk and the Assistant),
// while PSRAM has megabytes to spare. A static array lands in internal RAM, so a big
// buffer that is not on a DMA or interrupt path is made here instead, once, and kept.
//
// Falls back to the ordinary heap when there is no PSRAM (or in the desktop simulator),
// so a caller only has to handle nullptr, never a second kind of memory.
#include <stddef.h>
#include <stdlib.h>
#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

inline void *psram_calloc(size_t n) {
#if defined(ESP_PLATFORM)
    if (void *p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM)) return p;
#endif
    return calloc(1, n);
}

// A T that lives in PSRAM for the life of the program: `static T &x = psram_static<T>();`
// Constructed once, never destroyed (like any other static the firmware never tears down).
#include <new>
template <class T> T &psram_static() {
    static T *p = new (psram_calloc(sizeof(T))) T();
    return *p;
}
