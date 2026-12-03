// Phase 2: Matrix Scanner for 4x10 keyboard on XIAO ESP32-S3
// Row outputs: GPIO 1,2,3,4 (D0-D3)
// Col inputs:  GPIO 5,6,43,44,7,8,9,39,40,41 (D4-D10 + underside pads)
// Electrical: Rows driven HIGH one at a time, columns read with pull-down

#include "matrix.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_timer.h"

static const char *TAG = "matrix";

// Pin mapping from Phase 0 decision (Option A: Edge + Underside pads)
static const gpio_num_t row_pins[MATRIX_ROWS] = {
    GPIO_NUM_1,   // Row 0 -> D0
    GPIO_NUM_2,   // Row 1 -> D1
    GPIO_NUM_3,   // Row 2 -> D2
    GPIO_NUM_4    // Row 3 -> D3
};

static const gpio_num_t col_pins[MATRIX_COLS] = {
    GPIO_NUM_5,   // Col 0 -> D4
    // GPIO_NUM_6,   // Col 1 -> D5 -- this GPIO pin is not working for some reason
    GPIO_NUM_42,   // Col 1 -> Underside pad -- hence changing it to the working GPIO pin
    GPIO_NUM_43,  // Col 2 -> D6
    GPIO_NUM_44,  // Col 3 -> D7
    GPIO_NUM_7,   // Col 4 -> D8
    GPIO_NUM_8,   // Col 5 -> D9
    GPIO_NUM_9,   // Col 6 -> D10
    GPIO_NUM_39,  // Col 7 -> Underside pad
    GPIO_NUM_40,  // Col 8 -> Underside pad
    GPIO_NUM_41   // Col 9 -> Underside pad
};

// Timing configuration
#define DEBOUNCE_MS       5       // ms a reading must stay stable before it is reported
#define SCAN_PERIOD_MS    2       // sleep between full-matrix scans
#define ROW_SETTLE_US     50      // settle time after driving a row (was 500 us on the Pi/Python side)
#define STATS_EVERY_SCANS 2500    // log measured scan period every N scans

// Internal state
static QueueHandle_t s_event_queue = NULL;
static bool     s_key_raw[MATRIX_ROWS][MATRIX_COLS]   = {0};  // last raw reading
static bool     s_key_state[MATRIX_ROWS][MATRIX_COLS] = {0};  // debounced, reported state
static uint32_t s_key_timer[MATRIX_ROWS][MATRIX_COLS] = {0};  // time of last raw change

// Forward declaration
static void matrix_task(void *arg);

QueueHandle_t matrix_init(void)
{
    ESP_LOGI(TAG, "Initializing 4x10 matrix scanner...");

    // Create event queue (depth 20 = enough for rapid typing)
    s_event_queue = xQueueCreate(20, sizeof(key_event_t));
    if (!s_event_queue) {
        ESP_LOGE(TAG, "Failed to create event queue");
        return NULL;
    }

    // Configure row pins as push-pull outputs, default LOW
    for (int r = 0; r < MATRIX_ROWS; r++) {
        gpio_config_t cfg = {
            .pin_bit_mask = 1ULL << row_pins[r],
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE
        };
        ESP_ERROR_CHECK(gpio_config(&cfg));
        gpio_set_level(row_pins[r], 0);
    }

    // Configure column pins as inputs with internal pull-down
    for (int c = 0; c < MATRIX_COLS; c++) {
        gpio_config_t cfg = {
            .pin_bit_mask = 1ULL << col_pins[c],
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_ENABLE,
            .intr_type = GPIO_INTR_DISABLE
        };
        ESP_ERROR_CHECK(gpio_config(&cfg));
    }

    // Start scanner task
    BaseType_t ret = xTaskCreate(
        matrix_task,
        "matrix_scan",
        3072,           // stack size (bytes)
        NULL,
        5,              // priority (above idle)
        NULL
    );
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create matrix task");
        vQueueDelete(s_event_queue);
        s_event_queue = NULL;
        return NULL;
    }

    ESP_LOGI(TAG, "Matrix scanner started (sleep %d ms, debounce %d ms, settle %d us)",
             SCAN_PERIOD_MS, DEBOUNCE_MS, ROW_SETTLE_US);
    return s_event_queue;
}

static void matrix_task(void *arg)
{
    (void)arg;

    // Never let this be 0 ticks (default 100 Hz tick would give 0 for 2 ms).
    TickType_t delay_ticks = pdMS_TO_TICKS(SCAN_PERIOD_MS);
    if (delay_ticks < 1) {
        delay_ticks = 1;
    }

    uint32_t scans = 0;
    int64_t stats_start_us = esp_timer_get_time();

    while (1) {
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);

        for (int r = 0; r < MATRIX_ROWS; r++) {
            gpio_set_level(row_pins[r], 1);
            esp_rom_delay_us(ROW_SETTLE_US);

            for (int c = 0; c < MATRIX_COLS; c++) {
                bool raw = gpio_get_level(col_pins[c]) != 0;

                if (raw != s_key_raw[r][c]) {
                    // Reading changed: remember it and restart the stability timer
                    s_key_raw[r][c] = raw;
                    s_key_timer[r][c] = now_ms;
                } else if (raw != s_key_state[r][c] &&
                           (now_ms - s_key_timer[r][c]) >= DEBOUNCE_MS) {
                    // Stable for DEBOUNCE_MS and different from reported state: emit event
                    s_key_state[r][c] = raw;
                    key_event_t evt = {
                        .row = (uint8_t)r,
                        .col = (uint8_t)c,
                        .pressed = raw,
                        .timestamp = now_ms
                    };
                    // Non-blocking send; drops if the queue is full (handled properly in Phase 8)
                    if (xQueueSend(s_event_queue, &evt, 0) != pdTRUE) {
                        ESP_LOGW(TAG, "Event queue full, dropped r=%d c=%d", r, c);
                    }
                }
            }

            gpio_set_level(row_pins[r], 0);
        }

        // Measured scan period (acceptance criterion: "scan period measured and logged")
        if (++scans >= STATS_EVERY_SCANS) {
            int64_t now_us = esp_timer_get_time();
            ESP_LOGI(TAG, "Scan period: %.2f ms avg over %lu scans",
                     (double)(now_us - stats_start_us) / 1000.0 / (double)scans,
                     (unsigned long)scans);
            scans = 0;
            stats_start_us = now_us;
        }

        // Always block here so the IDLE task can run (feeds the watchdog)
        vTaskDelay(delay_ticks);
    }
}

void matrix_scan_once(void)
{
    // Not used in normal operation; kept for potential debugging
    (void)0;
}
