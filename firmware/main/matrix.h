#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#ifdef __cplusplus
extern "C" {
#endif

// Matrix dimensions (from Phase 0 decision)
#define MATRIX_ROWS 4
#define MATRIX_COLS 10

// Key event structure
typedef struct {
    uint8_t row;        // 0-3
    uint8_t col;        // 0-9
    bool pressed;       // true = press, false = release
    uint32_t timestamp; // ms since boot (xTaskGetTickCount * portTICK_PERIOD_MS)
} key_event_t;

// Initialize matrix hardware and start scanner task
// Returns the queue handle to receive key_event_t
QueueHandle_t matrix_init(void);

// For testing: manually trigger a scan (not used in normal operation)
void matrix_scan_once(void);

#ifdef __cplusplus
}
#endif