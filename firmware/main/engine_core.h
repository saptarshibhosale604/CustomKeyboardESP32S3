#pragma once
// Phase 4: key engine core. A line-by-line port of the Pi's main.py MainLoop / HandleLayerXPress /
// HandleLayerXHold / HandleLayerXRelease / SwitchLayer / UpdateKeyboardGamingLayer, quirks included
// (see "Known deviations" in CustomKeyboard_ESP32S3_Phases.md for what is deliberately NOT fixed yet).
//
// No ESP-IDF includes: the host test (tools/test_engine_host.c) compiles this file as is.
// Usage: ckb_engine_set_key() for every matrix event (the Pi's `now` set), then ckb_engine_scan()
// once per event and once per millisecond (one iteration of the Pi's MainLoop).
//
// Implemented in Phase 4: KEY, MODIFIER (hold), ONE_SHOT_MOD, ONE_HANDED_MOD, LAYER_*, gaming layer.
// FUNCTION / SHORTCUT / PRINT / SPECIAL / MEDIA / MOUSE / FK / ACTION / DROPPED cells are recognised
// (a long one still swallows the tap, like on the Pi) but only log "not implemented yet".
#include <stdbool.h>
#include <stdint.h>

#define CKB_ENGINE_ROWS            4
#define CKB_ENGINE_COLS            10

#define CKB_LONG_PRESS_MS          300   // main.py longPressTime = 0.3
#define CKB_LAYER_SWITCH_DELAY_MS  100   // main.py layerSwitchDelay = 0.1 (sleep in SwitchLayer); here a
                                         // non-blocking freeze of the scan. 0 = off.
#define CKB_TEMP_CHANGE_LAYER      5     // main.py tempChangeLayerNumber

typedef struct {
    void (*kbd)(void *ctx, const uint8_t report[8]);   // one keyboard HID report (Keyboard._send_report)
    void (*log)(void *ctx, const char *line);          // optional, one line without newline
    void *ctx;
} ckb_out_t;

typedef struct ckb_engine {
    ckb_out_t out;

    uint32_t t;                 // time of the scan being processed (ms)
    bool     frozen;            // SwitchLayer's sleep: scans are skipped until frozen_until
    uint32_t frozen_until;

    // main.py state
    uint8_t  layer;             // currentLayer
    uint8_t  active_mods;       // activeModifiers
    uint8_t  fallback_layer;    // fallBackLayerNumber
    bool     is_modifier_hold;  // isModifierHold
    bool     one_handed_mode;   // oneHandedMode
    bool     temp_layer_up;     // tempLayerUp
    bool     temp01_active;     // isLayerTempLayerUp01Active
    bool     temp02_active;     // isLayerTempLayerUp02Active

    bool     now[CKB_ENGINE_ROWS][CKB_ENGINE_COLS];          // physical key state (set by events)
    bool     pressed[CKB_ENGINE_ROWS][CKB_ENGINE_COLS];      // `pressed`: as of the last normal-layer scan
    bool     long_sent[CKB_ENGINE_ROWS][CKB_ENGINE_COLS];    // longSent
    uint32_t press_time[CKB_ENGINE_ROWS][CKB_ENGINE_COLS];   // pressTime

    // gaming layer (UpdateKeyboardGamingLayer)
    bool     game_state[CKB_ENGINE_ROWS][CKB_ENGINE_COLS];   // matrixStateGamingLayer
    bool     game_active;       // the gaming branch ran last
    bool     game_report_valid; // last_game_report is what the host currently sees
    uint8_t  last_game_report[8];
} ckb_engine_t;

void    ckb_engine_init(ckb_engine_t *e, const ckb_out_t *out);
void    ckb_engine_set_key(ckb_engine_t *e, uint8_t row, uint8_t col, bool down);
void    ckb_engine_scan(ckb_engine_t *e, uint32_t now_ms);
uint8_t ckb_engine_layer(const ckb_engine_t *e);
