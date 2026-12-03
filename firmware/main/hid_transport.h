#pragma once
// Common HID transport used by the keyboard engine. USB and BLE share the same
// report IDs and payload layouts from hid_report_desc.h.
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    HID_CH_KEYBOARD = 0,   // 8 bytes: [mods][reserved][k1..k6]
    HID_CH_MOUSE,          // 5 bytes: [buttons][x][y][wheel][pan]
    HID_CH_MEDIA,          // 2 bytes: consumer-control bit mask
} hid_channel_t;

typedef enum {
    HID_MODE_USB = 0,      // default on a fresh device
    HID_MODE_BLE = 1,
} hid_mode_t;

// Initialise the BLE HID device stack. USB is initialised by main.c/TinyUSB.
bool hid_transport_init_ble(void);

// Send one report. Waits up to timeout_ms for the endpoint/notification path.
bool hid_send(hid_channel_t ch, const uint8_t *report, uint8_t len, uint32_t timeout_ms);

typedef enum {
    HID_SEND_OK = 0,
    HID_SEND_BUSY,
    HID_SEND_NOT_MOUNTED,
    HID_SEND_ERROR,
} hid_send_result_t;

hid_send_result_t hid_try_send(hid_channel_t ch, const uint8_t *report, uint8_t len);
bool hid_keyboard_tap(uint8_t modifiers, uint8_t keycode);
