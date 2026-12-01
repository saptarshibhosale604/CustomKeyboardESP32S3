// Phase 2: Matrix Scanner Integration Test
// Scans 4x10 matrix, logs events, and (HID build only) types a test character per key press.
//
// Two builds:
//   HID build   : normal. TinyUSB owns the USB port; keys type test characters.
//   Debug build : -DCKB_NO_USB=1. TinyUSB is NOT started; read logs with `idf.py monitor`.

#include <stdbool.h>
#include "esp_log.h"
#include "esp_err.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "hid_transport.h"
#include "matrix.h"

#ifndef CKB_NO_USB
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "usb_descriptors.h"
#endif

static const char *TAG = "ckb";

#define BOOT_BUTTON_GPIO   GPIO_NUM_0     // XIAO ESP32-S3 BOOT button, active low

#ifndef CKB_NO_USB
// Test keycodes for each position (row determines modifier for variety)
static const uint8_t test_keycodes[MATRIX_ROWS][MATRIX_COLS] = {
    // Row 0: plain keys a-j
    {0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D},
    // Row 1: Shift + k-t (uppercase)
    {0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17},
    // Row 2: Ctrl + u-...
    {0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20, 0x21},
    // Row 3: Alt + ...
    {0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B}
};

static void usb_event_cb(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    switch (event->id) {
    case TINYUSB_EVENT_ATTACHED:  ESP_LOGI(TAG, "USB attached");  break;
    case TINYUSB_EVENT_DETACHED:  ESP_LOGI(TAG, "USB detached");  break;
#ifdef CONFIG_TINYUSB_SUSPEND_CALLBACK
    case TINYUSB_EVENT_SUSPENDED: ESP_LOGI(TAG, "USB suspended"); break;
#endif
#ifdef CONFIG_TINYUSB_RESUME_CALLBACK
    case TINYUSB_EVENT_RESUMED:   ESP_LOGI(TAG, "USB resumed");   break;
#endif
    default: break;
    }
}
#endif // !CKB_NO_USB

// Matrix event consumer task
static void matrix_consumer_task(void *arg)
{
    (void)arg;
    QueueHandle_t queue = matrix_init();
    if (!queue) {
        ESP_LOGE(TAG, "Matrix init failed, consumer exiting");
        vTaskDelete(NULL);
        return;
    }

    key_event_t evt;
    ESP_LOGI(TAG, "Matrix consumer running - press keys on the matrix");

    while (1) {
        if (xQueueReceive(queue, &evt, portMAX_DELAY)) {
            ESP_LOGI(TAG, "Key event: row=%d col=%d %s @ %lu ms",
                     evt.row, evt.col, evt.pressed ? "PRESS" : "RELEASE",
                     (unsigned long)evt.timestamp);

#ifndef CKB_NO_USB
            if (evt.pressed && evt.row < MATRIX_ROWS && evt.col < MATRIX_COLS) {
                uint8_t keycode = test_keycodes[evt.row][evt.col];
                uint8_t mods = 0;

                // Add modifiers based on row for testing variety
                if (evt.row == 1) mods = 0x02;      // Left Shift
                else if (evt.row == 2) mods = 0x01; // Left Ctrl
                else if (evt.row == 3) mods = 0x04; // Left Alt

                if (hid_keyboard_tap(mods, keycode)) {
                    ESP_LOGI(TAG, "  -> Sent keycode 0x%02X with mods 0x%02X", keycode, mods);
                } else {
                    ESP_LOGW(TAG, "  -> Failed to send (host not ready or endpoint busy)");
                }
            }
#endif
        }
    }
}

void app_main(void)
{
#ifndef CKB_NO_USB
    // Initialize TinyUSB HID
    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    tusb_cfg.descriptor.device            = &usb_device_desc;
    tusb_cfg.descriptor.string            = usb_string_desc;
    tusb_cfg.descriptor.string_count      = USB_STRING_DESC_COUNT;
    tusb_cfg.descriptor.full_speed_config = usb_config_desc;
    tusb_cfg.event_cb                     = usb_event_cb;
    ESP_ERROR_CHECK(tinyusb_driver_install(&tusb_cfg));
    ESP_LOGI(TAG, "=== Phase 2: Matrix Scanner Test (HID build) ===");
#else
    ESP_LOGI(TAG, "=== Phase 2: Matrix Scanner Test (DEBUG build, no USB HID) ===");
#endif

    // BOOT button: types 'a' in the HID build, just logs in the debug build
    const gpio_config_t btn = {
        .pin_bit_mask = 1ULL << BOOT_BUTTON_GPIO,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&btn));

    // Start matrix consumer task
    xTaskCreate(matrix_consumer_task, "matrix_consumer", 4096, NULL, 4, NULL);

    bool was_down = false;
    while (true) {
        bool down = (gpio_get_level(BOOT_BUTTON_GPIO) == 0);
        if (down && !was_down) {
#ifndef CKB_NO_USB
            if (hid_keyboard_tap(0, 0x04)) { // 'a'
                ESP_LOGI(TAG, "BOOT: sent 'a'");
            } else {
                ESP_LOGW(TAG, "BOOT: not sent");
            }
#else
            ESP_LOGI(TAG, "BOOT pressed");
#endif
        }
        was_down = down;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
