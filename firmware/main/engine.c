// Phase 4: ESP-IDF glue around engine_core (see engine.h).

#include "engine.h"
#include "engine_core.h"
#include "matrix.h"
#include "hid_transport.h"

#include "esp_log.h"
#include "esp_system.h"
#include "nvs.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

static const char *TAG = "engine";

static ckb_engine_t s_engine;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void engine_log(void *ctx, const char *line)
{
    (void)ctx;
    ESP_LOGI(TAG, "%s", line);
}

#ifndef CKB_NO_USB
// ---- HID build: reports go through a FIFO so that a release is never dropped when the endpoint is busy
#define REPORT_FIFO_DEPTH 128

typedef struct {
    hid_channel_t ch;
    uint8_t       len;
    uint8_t       data[8];
} fifo_entry_t;

static fifo_entry_t s_fifo[REPORT_FIFO_DEPTH];
static uint16_t     s_head, s_count;
static bool         s_warned_unmounted;

static void fifo_push(hid_channel_t ch, const uint8_t *data, uint8_t len)
{
    if (s_count >= REPORT_FIFO_DEPTH) {
        ESP_LOGE(TAG, "report FIFO full, report dropped");
        return;
    }
    fifo_entry_t *e = &s_fifo[(s_head + s_count) % REPORT_FIFO_DEPTH];
    e->ch = ch;
    e->len = len;
    for (uint8_t i = 0; i < len; i++) {
        e->data[i] = data[i];
    }
    s_count++;
}

static void out_kbd(void *ctx, const uint8_t report[8])
{
    (void)ctx;
    fifo_push(HID_CH_KEYBOARD, report, 8);
}

static void out_mouse(void *ctx, uint8_t buttons, int8_t x, int8_t y, int8_t wheel, int8_t pan)
{
    (void)ctx;
    const uint8_t rep[5] = { buttons, (uint8_t)x, (uint8_t)y, (uint8_t)wheel, (uint8_t)pan };
    fifo_push(HID_CH_MOUSE, rep, 5);
}

static void out_media(void *ctx, uint16_t mask)
{
    (void)ctx;
    const uint8_t rep[2] = { (uint8_t)(mask & 0xFF), (uint8_t)(mask >> 8) };   // little endian, like the Pi
    fifo_push(HID_CH_MEDIA, rep, 2);
}

static void drain_reports(void)
{
    while (s_count > 0) {
        hid_send_result_t res = hid_try_send(s_fifo[s_head].ch, s_fifo[s_head].data, s_fifo[s_head].len);
        if (res == HID_SEND_BUSY) {
            return;                                     // try again on the next tick
        }
        if (res == HID_SEND_NOT_MOUNTED && !s_warned_unmounted) {
            ESP_LOGW(TAG, "HID host not connected: reports are dropped");
            s_warned_unmounted = true;
        } else if (res == HID_SEND_OK) {
            s_warned_unmounted = false;
        } else if (res == HID_SEND_ERROR) {
            ESP_LOGE(TAG, "bad report dropped");
        }
        s_head = (uint16_t)((s_head + 1) % REPORT_FIFO_DEPTH);
        s_count--;
    }
}
#else
// ---- Debug build (no USB): show what would be sent
static void out_kbd(void *ctx, const uint8_t report[8])
{
    (void)ctx;
    ESP_LOGI(TAG, "[HID] kbd mods=0x%02X keys=%02X %02X %02X %02X %02X %02X", report[0],
             report[2], report[3], report[4], report[5], report[6], report[7]);
}

static void out_media(void *ctx, uint16_t mask)
{
    (void)ctx;
    ESP_LOGI(TAG, "[HID] media mask=0x%04X", mask);
}

// Mouse movement is ~100 reports/s per direction: log every 20th plain move, all clicks and scrolls.
static void out_mouse(void *ctx, uint8_t buttons, int8_t x, int8_t y, int8_t wheel, int8_t pan)
{
    (void)ctx;
    static uint8_t last_buttons;
    static unsigned n;
    if (buttons != last_buttons || wheel != 0 || pan != 0 || (x == 0 && y == 0) || (++n % 20) == 0) {
        ESP_LOGI(TAG, "[HID] mouse buttons=0x%02X x=%d y=%d wheel=%d pan=%d", buttons, x, y, wheel, pan);
    }
    last_buttons = buttons;
}

static void drain_reports(void) {}
#endif

// ACTION_REBOOT (PiReboot on the Pi): restart the board; the host sees a disconnect and re-enumerates.
static void out_reboot(void *ctx)
{
    (void)ctx;
    ESP_LOGW(TAG, "ACTION_REBOOT: restarting");
    vTaskDelay(pdMS_TO_TICKS(50));                      // let the log line out
    esp_restart();
}

// MODE_USB / MODE_BT are saved in NVS before reboot so the selected transport
// is active from the next boot. A missing/invalid value defaults to USB in main.c.
static void out_mode(void *ctx, uint8_t mode)
{
    (void)ctx;
    if (mode > HID_MODE_BLE) return;

    nvs_handle_t nvs;
    esp_err_t err = nvs_open("ckb", NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs, "hid_mode", mode);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot save HID mode %u: %s; staying in current mode", mode, esp_err_to_name(err));
        return;
    }

    ESP_LOGI(TAG, "HID mode changed to %s; restarting", mode == HID_MODE_USB ? "USB" : "BLE");
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

static void engine_task(void *arg)
{
    QueueHandle_t queue = (QueueHandle_t)arg;
    key_event_t evt;

    ESP_LOGI(TAG, "engine running: long press %d ms, layer switch freeze %d ms",
             CKB_LONG_PRESS_MS, CKB_LAYER_SWITCH_DELAY_MS);

    while (1) {
        // Wake at least every tick (1 ms, CONFIG_FREERTOS_HZ=1000) so long presses fire on time.
        if (xQueueReceive(queue, &evt, 1) == pdTRUE) {
            do {
                ckb_engine_set_key(&s_engine, evt.row, evt.col, evt.pressed);
                ckb_engine_scan(&s_engine, now_ms());
                drain_reports();
            } while (xQueueReceive(queue, &evt, 0) == pdTRUE);
        } else {
            ckb_engine_scan(&s_engine, now_ms());
        }
        drain_reports();
    }
}

void engine_start(void)
{
#if !defined(CKB_NO_USB) && !defined(CKB_ENGINE_VERBOSE)
    // A log line on the 115200-baud UART console blocks the calling task for ~10 ms, which would delay
    // every keystroke. The HID build only logs warnings/errors; the debug build (no USB) logs everything.
    // Add -DCKB_ENGINE_VERBOSE to the HID build to get the engine decisions anyway.
    esp_log_level_set(TAG, ESP_LOG_WARN);
#endif
    QueueHandle_t queue = matrix_init();
    if (!queue) {
        ESP_LOGE(TAG, "matrix init failed, engine not started");
        return;
    }
    const ckb_out_t out = { .kbd = out_kbd, .media = out_media, .reboot = out_reboot, .mode = out_mode, .mouse = out_mouse, .log = engine_log, .ctx = NULL };
    ckb_engine_init(&s_engine, &out);
    xTaskCreate(engine_task, "engine", 4096, queue, 5, NULL);
}
