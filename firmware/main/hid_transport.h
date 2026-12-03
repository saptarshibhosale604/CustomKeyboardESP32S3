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

// Non-blocking send used by the engine task (Phase 4).
typedef enum {
    HID_SEND_OK = 0,       // report handed to TinyUSB
    HID_SEND_BUSY,         // endpoint busy: keep the report and try again
    HID_SEND_NOT_MOUNTED,  // host not enumerated / unplugged: drop the report
    HID_SEND_ERROR,        // bad channel or length: drop the report
} hid_send_result_t;

hid_send_result_t hid_try_send(hid_channel_t ch, const uint8_t *report, uint8_t len);

// Press + release one key (test helper; real code will use hid_send directly).
bool hid_keyboard_tap(uint8_t modifiers, uint8_t keycode);
