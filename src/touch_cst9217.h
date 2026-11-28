#pragma once
// Minimal Arduino driver for the CST9217 capacitive touch (I2C). Device-only.
// Protocol ported from Waveshare's esp_lcd_touch_cst9217 component.
#include <stdint.h>

bool touch_begin();                       // I2C + hardware reset; logs comms status
bool touch_read(uint16_t *x, uint16_t *y); // true if currently pressed (x,y in screen px)

// Diagnostics for /touch: the last raw 10-byte frame, and how many reads failed on the bus
// (no I2C ACK) versus came back without the 0xAB frame marker.
void touch_debug(uint8_t raw[10], uint32_t *busFails, uint32_t *badFrames, uint32_t *reads);
void touch_debug_good(uint8_t good[10], uint32_t *goodFrames, int *intLevel);
