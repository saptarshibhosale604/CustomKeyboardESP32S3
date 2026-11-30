// Step 1: USB HID bring-up on the XIAO ESP32-S3.
// Press the on-board BOOT button (GPIO0) -> the board types a lowercase "a" on the host.
#include <stdbool.h>
#include "esp_log.h"
#include "esp_err.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "usb_descriptors.h"
#include "hid_transport.h"

static const char *TAG = "ckb";

#define BOOT_BUTTON_GPIO   GPIO_NUM_0     // XIAO ESP32-S3 BOOT button, active low
#define HID_KEY_A          0x04           // USB HID usage ID, same as KEY_A in keyboard_keys.py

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

void app_main(void)
{
    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    tusb_cfg.descriptor.device            = &usb_device_desc;
    tusb_cfg.descriptor.string            = usb_string_desc;
    tusb_cfg.descriptor.string_count      = USB_STRING_DESC_COUNT;
    tusb_cfg.descriptor.full_speed_config = usb_config_desc;
    tusb_cfg.event_cb                     = usb_event_cb;
    ESP_ERROR_CHECK(tinyusb_driver_install(&tusb_cfg));

    const gpio_config_t btn = {
        .pin_bit_mask = 1ULL << BOOT_BUTTON_GPIO,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,   // BOOT already has an external pull-up
    };
    ESP_ERROR_CHECK(gpio_config(&btn));

    ESP_LOGI(TAG, "ready: press BOOT to type 'a'");

    bool was_down = false;
    while (true) {
        bool down = (gpio_get_level(BOOT_BUTTON_GPIO) == 0);
        if (down && !was_down) {                       // press edge (10 ms poll = crude debounce)
            if (hid_keyboard_tap(0, HID_KEY_A)) {
                ESP_LOGI(TAG, "sent 'a'");
            } else {
                ESP_LOGW(TAG, "not sent (host not mounted or endpoint busy)");
            }
        }
        was_down = down;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
