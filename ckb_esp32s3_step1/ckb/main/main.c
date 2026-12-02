// Phase 4: key engine on top of the matrix scanner.
// Scans the 4x10 matrix, resolves every key through the generated keymap (layers, tap vs hold,
// modifiers) and types it. Phase 2's test table and BOOT-button test are gone.
//
// Two builds:
//   HID build   : normal. TinyUSB owns the USB port; keys type for real.
//   Debug build : -DCKB_NO_USB=1. TinyUSB is NOT started; the HID reports and the engine decisions
//                 are logged instead (read them with `idf.py monitor`).

#include "esp_log.h"
#include "esp_err.h"
#include "engine.h"

#ifndef CKB_NO_USB
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "usb_descriptors.h"
#endif

static const char *TAG = "ckb";

#ifndef CKB_NO_USB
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
    ESP_LOGI(TAG, "=== Phase 4: key engine (HID build) ===");
#else
    ESP_LOGI(TAG, "=== Phase 4: key engine (DEBUG build, no USB HID) ===");
#endif

    engine_start();     // matrix scanner + engine task; app_main may return
}
