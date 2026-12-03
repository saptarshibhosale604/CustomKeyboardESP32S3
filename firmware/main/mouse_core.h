#pragma once
// Phase 6: mouse state machine. A port of the Pi's Utils/mouseManager.py (Main, MouseSpeed and the
// MouseMovementLoop thread) as a polled state machine; Utils/HIDMouse/mouse.py's buttons_state is
// included. No ESP-IDF includes: tools/test_engine_host.c compiles this file as is.
//
// How the Pi behaves (mirrored on purpose):
//  * A background loop runs while any movement/scroll flag is set (it ends 0.2 s after the last action
//    unless a button is held; the next Main() call starts it again, immediately).
//  * Per iteration, in this order: left, right, down, up (one report each: a diagonal is TWO reports,
//    not one), then scroll_down, scroll_up, scroll_left, scroll_right. After every scroll step the loop
//    sleeps 0.2 s (movement stalls too), after the iteration 10 ms.
//  * Move step = moveStep counts per report (2 / 10 / 30 / 50 = speed 1 / 0,2 / 3 / 4); scroll step 2.
//  * A click press sends the button report at once; movement and scroll reports carry buttons_state (drag).
//    Pressing the right button while the left is down REPLACES the state (left is lost); any button
//    release sends an all-zero state.
//  * MOUSE_SPEED_n sets the move step while the key is held; releasing it resets it to the DEFAULT (10),
//    not to the previous speed.
#include <stdbool.h>
#include <stdint.h>

#define CKB_MOUSE_MOVE_STEP_DEFAULT  10   // moveStepDefault
#define CKB_MOUSE_SCROLL_STEP        2    // scrollStep
#define CKB_MOUSE_LOOP_DELAY_MS      10   // mouseLoopDelay = 0.01
#define CKB_MOUSE_SCROLL_DELAY_MS    200  // mouseScrollDelay = 0.2
#define CKB_MOUSE_BREAK_TIME_MS      200  // breakMouseLoopTime = 0.2

// Same order as the generated CKB_MOUSE_* enum (engine_core.c asserts this).
typedef enum {
    CKB_MCMD_MOVE_UP = 0, CKB_MCMD_MOVE_DOWN, CKB_MCMD_MOVE_LEFT, CKB_MCMD_MOVE_RIGHT,
    CKB_MCMD_SCROLL_UP,   CKB_MCMD_SCROLL_DOWN, CKB_MCMD_SCROLL_LEFT, CKB_MCMD_SCROLL_RIGHT,
    CKB_MCMD_CLICK_LEFT,  CKB_MCMD_CLICK_RIGHT,
} ckb_mouse_cmd_t;

// One relative mouse report: [buttons][x][y][wheel][pan] (Report ID 2).
typedef void (*ckb_mouse_report_fn)(void *ctx, uint8_t buttons, int8_t x, int8_t y, int8_t wheel, int8_t pan);

typedef struct {
    ckb_mouse_report_fn report;
    void *ctx;

    bool click_left, click_right;
    bool move_up, move_down, move_left, move_right;
    bool scroll_up, scroll_down, scroll_left, scroll_right;
    uint8_t move_step;          // moveStep
    uint8_t buttons_state;      // Mouse.buttons_state

    bool     loop_on;           // isMouseMovementLoopOn
    bool     action;            // mouseAction of the running iteration
    uint8_t  phase;             // position inside the iteration (0..8)
    uint32_t wake_at;           // the loop's sleep
    uint32_t last_action;       // lastMouseActionTime
} ckb_mouse_t;

void ckb_mouse_init(ckb_mouse_t *m, ckb_mouse_report_fn report, void *ctx);
void ckb_mouse_main(ckb_mouse_t *m, ckb_mouse_cmd_t cmd, bool status, uint32_t now_ms);  // mouseManager.Main
void ckb_mouse_speed(ckb_mouse_t *m, uint8_t level);                                     // MouseSpeed
void ckb_mouse_tick(ckb_mouse_t *m, uint32_t now_ms);                                    // the loop "thread"

// Not in mouseManager.py: clear every flag and release the buttons. The engine calls it when no key is
// down any more, so a mouse key whose release was looked up on another layer cannot leave the cursor running.
void ckb_mouse_stop_all(ckb_mouse_t *m);
bool ckb_mouse_active(const ckb_mouse_t *m);
