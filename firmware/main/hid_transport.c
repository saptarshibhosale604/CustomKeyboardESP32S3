#include "hid_transport.h"
#include "hid_report_desc.h"
#include "tusb.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const uint8_t k_report_id[] = {
    [HID_CH_KEYBOARD] = HID_REPORT_ID_KEYBOARD,
    [HID_CH_MOUSE]    = HID_REPORT_ID_MOUSE,
    [HID_CH_MEDIA]    = HID_REPORT_ID_MEDIA,
};
static const uint8_t k_report_len[] = {
    [HID_CH_KEYBOARD] = 8,
    [HID_CH_MOUSE]    = 5,
    [HID_CH_MEDIA]    = 2,
};

bool hid_send(hid_channel_t ch, const uint8_t *report, uint8_t len, uint32_t timeout_ms)
{
    if (ch > HID_CH_MEDIA || report == NULL || len != k_report_len[ch]) {
        return false;
    }
    if (!tud_mounted()) {
        return false;
    }
    TickType_t start = xTaskGetTickCount();
    while (!tud_hid_ready()) {
        if ((xTaskGetTickCount() - start) >= pdMS_TO_TICKS(timeout_ms)) {
            return false;
        }
        vTaskDelay(1);
    }
    return tud_hid_report(k_report_id[ch], report, len);
}

hid_send_result_t hid_try_send(hid_channel_t ch, const uint8_t *report, uint8_t len)
{
    if (ch > HID_CH_MEDIA || report == NULL || len != k_report_len[ch]) {
        return HID_SEND_ERROR;
    }
    if (!tud_mounted()) {
        return HID_SEND_NOT_MOUNTED;
    }
    if (!tud_hid_ready()) {
        return HID_SEND_BUSY;
    }
    return tud_hid_report(k_report_id[ch], report, len) ? HID_SEND_OK : HID_SEND_BUSY;
}

bool hid_keyboard_tap(uint8_t modifiers, uint8_t keycode)
{
    uint8_t down[8] = { modifiers, 0, keycode, 0, 0, 0, 0, 0 };
    uint8_t up[8]   = { 0 };
    if (!hid_send(HID_CH_KEYBOARD, down, sizeof down, 50)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(20));          // key held ~20 ms
    return hid_send(HID_CH_KEYBOARD, up, sizeof up, 50);
}
