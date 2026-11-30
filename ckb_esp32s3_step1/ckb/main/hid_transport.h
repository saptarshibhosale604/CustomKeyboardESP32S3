#pragma once
// Replaces Utils/HIDTransport on the Pi: one place that turns
// "channel + raw report bytes" into a USB HID report.
// Report layouts are identical to the Pi's /dev/hidg* writes, minus the report ID,
// which TinyUSB prepends.
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    HID_CH_KEYBOARD = 0,   // 8 bytes: [mods][reserved][k1..k6]
    HID_CH_MOUSE,          // 5 bytes: [buttons][x][y][wheel][pan]
    HID_CH_MEDIA,          // 2 bytes: bit mask (little endian)
} hid_channel_t;

// Send one report. Waits up to timeout_ms for the endpoint to be free.
bool hid_send(hid_channel_t ch, const uint8_t *report, uint8_t len, uint32_t timeout_ms);

// Press + release one key (test helper; real code will use hid_send directly).
bool hid_keyboard_tap(uint8_t modifiers, uint8_t keycode);
