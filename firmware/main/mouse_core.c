// Phase 6: mouse state machine, port of Utils/mouseManager.py. See mouse_core.h.
#include "mouse_core.h"

#include <stddef.h>

static void send(ckb_mouse_t *m, uint8_t buttons, int8_t x, int8_t y, int8_t wheel, int8_t pan)
{
    if (m->report) {
        m->report(m->ctx, buttons, x, y, wheel, pan);
    }
}

// Mouse.move(x, y) / scroll_y / scroll_x: the report carries buttons_state.
static void move_rel(ckb_mouse_t *m, int dx, int dy)       { send(m, m->buttons_state, (int8_t)dx, (int8_t)dy, 0, 0); }
static void scroll_y(ckb_mouse_t *m, int v)                { send(m, m->buttons_state, 0, 0, (int8_t)v, 0); }
static void scroll_x(ckb_mouse_t *m, int v)                { send(m, m->buttons_state, 0, 0, 0, (int8_t)v); }

// Mouse.left_click(release=False) / right_click(release=False) / release()
static void press_button(ckb_mouse_t *m, uint8_t mask)
{
    send(m, mask, 0, 0, 0, 0);
    m->buttons_state = mask;                            // replaces the previous state
}

static void release_buttons(ckb_mouse_t *m)
{
    send(m, 0, 0, 0, 0, 0);
    m->buttons_state = 0;
}

void ckb_mouse_init(ckb_mouse_t *m, ckb_mouse_report_fn report, void *ctx)
{
    *m = (ckb_mouse_t){ 0 };
    m->report = report;
    m->ctx = ctx;
    m->move_step = CKB_MOUSE_MOVE_STEP_DEFAULT;
}

// MouseSpeed(mouseSpeed)
void ckb_mouse_speed(ckb_mouse_t *m, uint8_t level)
{
    switch (level) {
    case 0: m->move_step = CKB_MOUSE_MOVE_STEP_DEFAULT; break;
    case 1: m->move_step = 2;  break;
    case 2: m->move_step = 10; break;
    case 3: m->move_step = 30; break;
    case 4: m->move_step = 50; break;
    default: break;                                     // other values are ignored
    }
}

// Main(cmdInput, cmdStatus)
void ckb_mouse_main(ckb_mouse_t *m, ckb_mouse_cmd_t cmd, bool status, uint32_t now_ms)
{
    if (!m->loop_on) {                                  // start the movement thread
        m->loop_on = true;
        m->action = false;
        m->phase = 0;
        m->last_action = now_ms;
        m->wake_at = now_ms;
    }
    switch (cmd) {
    case CKB_MCMD_CLICK_LEFT:
        m->click_left = status;
        if (status) press_button(m, 0x1); else release_buttons(m);
        break;
    case CKB_MCMD_CLICK_RIGHT:
        m->click_right = status;
        if (status) press_button(m, 0x2); else release_buttons(m);
        break;
    case CKB_MCMD_MOVE_UP:      m->move_up = status;      break;
    case CKB_MCMD_MOVE_DOWN:    m->move_down = status;    break;
    case CKB_MCMD_MOVE_LEFT:    m->move_left = status;    break;
    case CKB_MCMD_MOVE_RIGHT:   m->move_right = status;   break;
    case CKB_MCMD_SCROLL_UP:    m->scroll_up = status;    break;
    case CKB_MCMD_SCROLL_DOWN:  m->scroll_down = status;  break;
    case CKB_MCMD_SCROLL_LEFT:  m->scroll_left = status;  break;
    case CKB_MCMD_SCROLL_RIGHT: m->scroll_right = status; break;
    default: break;
    }
}

// MouseMovementLoop(): one pass of the `while True` body is phases 0..8; a sleep ends the call.
void ckb_mouse_tick(ckb_mouse_t *m, uint32_t now_ms)
{
    if (!m->loop_on || (int32_t)(now_ms - m->wake_at) < 0) {
        return;
    }
    for (;;) {
        switch (m->phase) {
        case 0: if (m->move_left)  { move_rel(m, -(int)m->move_step, 0); m->action = true; } m->phase = 1; break;
        case 1: if (m->move_right) { move_rel(m,  (int)m->move_step, 0); m->action = true; } m->phase = 2; break;
        case 2: if (m->move_down)  { move_rel(m, 0,  (int)m->move_step); m->action = true; } m->phase = 3; break;
        case 3: if (m->move_up)    { move_rel(m, 0, -(int)m->move_step); m->action = true; } m->phase = 4; break;

        case 4: m->phase = 5;
                if (m->scroll_down)  { scroll_y(m, -CKB_MOUSE_SCROLL_STEP); m->action = true; m->wake_at = now_ms + CKB_MOUSE_SCROLL_DELAY_MS; return; }
                break;
        case 5: m->phase = 6;
                if (m->scroll_up)    { scroll_y(m,  CKB_MOUSE_SCROLL_STEP); m->action = true; m->wake_at = now_ms + CKB_MOUSE_SCROLL_DELAY_MS; return; }
                break;
        case 6: m->phase = 7;
                if (m->scroll_left)  { scroll_x(m, -CKB_MOUSE_SCROLL_STEP); m->action = true; m->wake_at = now_ms + CKB_MOUSE_SCROLL_DELAY_MS; return; }
                break;
        case 7: m->phase = 8;
                if (m->scroll_right) { scroll_x(m,  CKB_MOUSE_SCROLL_STEP); m->action = true; m->wake_at = now_ms + CKB_MOUSE_SCROLL_DELAY_MS; return; }
                break;

        default:                                        // end of the iteration
            if (m->action) {
                m->last_action = now_ms;
            } else if ((uint32_t)(now_ms - m->last_action) >= CKB_MOUSE_BREAK_TIME_MS) {
                if (!(m->click_left || m->click_right)) {
                    m->loop_on = false;                 // break: the thread ends
                    return;
                }
            }
            m->action = false;
            m->phase = 0;
            m->wake_at = now_ms + CKB_MOUSE_LOOP_DELAY_MS;
            return;
        }
    }
}

bool ckb_mouse_active(const ckb_mouse_t *m)
{
    return m->click_left || m->click_right || m->move_up || m->move_down || m->move_left || m->move_right ||
           m->scroll_up || m->scroll_down || m->scroll_left || m->scroll_right || m->buttons_state != 0;
}

void ckb_mouse_stop_all(ckb_mouse_t *m)
{
    m->click_left = m->click_right = false;
    m->move_up = m->move_down = m->move_left = m->move_right = false;
    m->scroll_up = m->scroll_down = m->scroll_left = m->scroll_right = false;
    if (m->buttons_state != 0) {
        release_buttons(m);
    }
}
