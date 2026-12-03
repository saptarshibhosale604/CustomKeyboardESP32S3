// Phase 4: key engine core - port of the Pi's main.py. See engine_core.h.
// Function names in the comments (HandleLayerXPress, ...) are the Pi's.
//
// Quirks of main.py that are reproduced ON PURPOSE (listed as "known deviations" in the plan, to be
// fixed later): the release handler looks keys up on the layer active at release time; any long-pressed
// key's release ends a temporary layer; one shared isModifierHold flag and an all-zero release report;
// SwitchLayer freezes the scan for 100 ms; a long press on a blank long cell swallows the tap; the gaming
// layer repeats nothing but `pressed` goes stale while it is active.

#define CKB_KEYMAP_WITH_NAMES          // names are only used for log lines
#include "keymap_generated.h"
#include "engine_core.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

_Static_assert(CKB_ROWS == CKB_ENGINE_ROWS && CKB_COLS == CKB_ENGINE_COLS, "engine and keymap dimensions differ");

#define MOUSE_ORDER_OK(a, b) ((int)(a) == (int)(b))
_Static_assert(MOUSE_ORDER_OK(CKB_MOUSE_MOVE_UP, CKB_MCMD_MOVE_UP) && MOUSE_ORDER_OK(CKB_MOUSE_MOVE_DOWN, CKB_MCMD_MOVE_DOWN) &&
               MOUSE_ORDER_OK(CKB_MOUSE_MOVE_LEFT, CKB_MCMD_MOVE_LEFT) && MOUSE_ORDER_OK(CKB_MOUSE_MOVE_RIGHT, CKB_MCMD_MOVE_RIGHT) &&
               MOUSE_ORDER_OK(CKB_MOUSE_SCROLL_UP, CKB_MCMD_SCROLL_UP) && MOUSE_ORDER_OK(CKB_MOUSE_SCROLL_DOWN, CKB_MCMD_SCROLL_DOWN) &&
               MOUSE_ORDER_OK(CKB_MOUSE_SCROLL_LEFT, CKB_MCMD_SCROLL_LEFT) && MOUSE_ORDER_OK(CKB_MOUSE_SCROLL_RIGHT, CKB_MCMD_SCROLL_RIGHT) &&
               MOUSE_ORDER_OK(CKB_MOUSE_CLICK_LEFT, CKB_MCMD_CLICK_LEFT) && MOUSE_ORDER_OK(CKB_MOUSE_CLICK_RIGHT, CKB_MCMD_CLICK_RIGHT),
               "generated CKB_MOUSE_* order differs from ckb_mouse_cmd_t");

#define LIDX(layer) CKB_LAYER_INDEX(layer)

// ------------------------------------------------------------------------------------------------
// output + logging
// ------------------------------------------------------------------------------------------------
static void logf_(ckb_engine_t *e, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void logf_(ckb_engine_t *e, const char *fmt, ...)
{
    if (!e->out.log) {
        return;
    }
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    e->out.log(e->out.ctx, buf);
}

enum {
    MACRO_IDLE = 0, MACRO_KEY1_DOWN, MACRO_WAIT1, MACRO_CLICK_DOWN, MACRO_WAIT2, MACRO_KEY2_DOWN
};

static void kbd_report(ckb_engine_t *e, const uint8_t rep[8])
{
    if (!e->out.kbd) return;
    uint8_t merged[8];
    memcpy(merged, rep, sizeof merged);
    if (e->macro_key) {
        bool present = false;
        for (int i = 2; i < 8; i++) if (merged[i] == e->macro_key) present = true;
        if (!present) {
            for (int i = 2; i < 8; i++) if (!merged[i]) { merged[i] = e->macro_key; break; }
        }
    }
    e->out.kbd(e->out.ctx, merged);
}

// Keyboard.send_key(modifiers, key): press report, then an all-zero release report.
static void send_key(ckb_engine_t *e, uint8_t mods, uint8_t key)
{
    uint8_t down[8] = { mods, 0, key, 0, 0, 0, 0, 0 };
    uint8_t up[8]   = { 0 };
    kbd_report(e, down);
    kbd_report(e, up);
}

// Media.send_key(mask): consumer report with the key bits, then an all-zero one.
static void media_send_key(ckb_engine_t *e, uint16_t mask)
{
    if (e->out.media) {
        e->out.media(e->out.ctx, mask);
        e->out.media(e->out.ctx, 0);
    }
}

// FUNCTION_* and SHORTCUT_* (main.py): the taps of the combo, the first one with activeModifiers OR-ed in
// (FUNCTION: `activeModifiers |= mod`; SHORTCUT: `current_modifiers = activeModifiers`), then
// `activeModifiers = 0`. oneHandedMode is NOT touched.
static void run_combo(ckb_engine_t *e, const ckb_combo_t *combo)
{
    for (uint8_t i = 0; i < combo->nsteps; i++) {
        const ckb_step_t *st = &ckb_combo_steps[combo->first_step + i];
        send_key(e, (uint8_t)(st->mods | (i == 0 ? e->active_mods : 0)), st->key);
    }
    e->active_mods = 0;
}

// Keyboard.hold_key(modifiers): one report, no release.
static void hold_mods(ckb_engine_t *e, uint8_t mods)
{
    uint8_t rep[8] = { mods, 0, 0, 0, 0, 0, 0, 0 };
    kbd_report(e, rep);
}

// Keyboard.release_keys(): all-zero report.
static void release_keys(ckb_engine_t *e)
{
    uint8_t rep[8] = { 0 };
    kbd_report(e, rep);
}

static const char *name_short(uint8_t layer, int r, int c)
{
    const char *n = ckb_short_names[LIDX(layer)][r][c];
    return n[0] ? n : "-";
}

static const char *name_long(uint8_t layer, int r, int c)
{
    const char *n = ckb_long_names[LIDX(layer)][r][c];
    return n[0] ? n : "-";
}

static uint8_t clamp_layer(int n)
{
    return (uint8_t)(n < 1 ? 1 : (n > CKB_MAX_LAYER ? CKB_MAX_LAYER : n));
}

// SwitchLayer(delta, layerNumber)
static void switch_layer(ckb_engine_t *e, int delta, int layer_number)
{
    if (layer_number != 0) {
        e->layer = clamp_layer(layer_number);
        logf_(e, "[LAYER] Direct switched to layer %d", e->layer);
    } else {
        e->layer = clamp_layer((int)e->layer + delta);
        logf_(e, "[LAYER] Delta switched to layer %d", e->layer);
    }
#if CKB_LAYER_SWITCH_DELAY_MS > 0
    e->frozen = true;                                   // time.sleep(layerSwitchDelay), without blocking
    e->frozen_until = e->t + CKB_LAYER_SWITCH_DELAY_MS;
#endif
}

static void macro_start_valo(ckb_engine_t *e)
{
    if (e->macro_phase != MACRO_IDLE) {
        logf_(e, "[MACRO] FK_VALO ignored: another macro is active");
        return;
    }
    logf_(e, "[MACRO] FK_VALO start");
    e->macro_key = CKB_KEY_A;              // Pi pressedKeys=[4] for 2 seconds
    e->macro_phase = MACRO_KEY1_DOWN;
    e->macro_deadline = e->t + 2000;
    uint8_t zero[8] = {0};
    kbd_report(e, zero);
}

static void macro_tick(ckb_engine_t *e, uint32_t now_ms)
{
    if (e->macro_phase == MACRO_IDLE || (int32_t)(now_ms - e->macro_deadline) < 0) return;
    uint8_t zero[8] = {0};
    switch (e->macro_phase) {
    case MACRO_KEY1_DOWN:
        e->macro_key = 0;
        kbd_report(e, zero);
        e->macro_phase = MACRO_WAIT1;
        e->macro_deadline = now_ms + 1000;
        break;
    case MACRO_WAIT1:
        ckb_mouse_main(&e->mouse, CKB_MCMD_CLICK_LEFT, true, now_ms);
        e->macro_phase = MACRO_CLICK_DOWN;
        e->macro_deadline = now_ms + 300;
        break;
    case MACRO_CLICK_DOWN:
        ckb_mouse_main(&e->mouse, CKB_MCMD_CLICK_LEFT, false, now_ms);
        e->macro_phase = MACRO_WAIT2;
        e->macro_deadline = now_ms + 1000;
        break;
    case MACRO_WAIT2:
        e->macro_key = CKB_KEY_D;          // Pi pressedKeys=[7] for 2 seconds
        kbd_report(e, zero);
        e->macro_phase = MACRO_KEY2_DOWN;
        e->macro_deadline = now_ms + 2000;
        break;
    case MACRO_KEY2_DOWN:
        e->macro_key = 0;
        kbd_report(e, zero);
        e->macro_phase = MACRO_IDLE;
        logf_(e, "[MACRO] FK_VALO complete");
        break;
    default:
        e->macro_key = 0;
        e->macro_phase = MACRO_IDLE;
        kbd_report(e, zero);
        break;
    }
}

static void not_implemented(ckb_engine_t *e, const char *when, uint8_t layer, int r, int c)
{
    logf_(e, "[TODO] %s %s: not implemented yet", when,
          (when[0] == 'L') ? name_long(layer, r, c) : name_short(layer, r, c));
}

// ------------------------------------------------------------------------------------------------
// HandleLayerXPress
// ------------------------------------------------------------------------------------------------
static void handle_press(ckb_engine_t *e, int r, int c)
{
    uint8_t layer = e->layer;
    e->press_time[r][c] = e->t;
    e->long_sent[r][c] = false;

    const ckb_cell_t *s = &ckb_short[LIDX(layer)][r][c];
    logf_(e, "[L%d PRESS] (%d,%d) tap=%s hold=%s activeModifiers=0x%02X", layer, r, c,
          name_short(layer, r, c), name_long(layer, r, c), e->active_mods);

    // MOUSE_SPEED_n -> MouseSpeed(n); any other MOUSE_x -> mouseManager.Main(x, True)
    if (s->type == CKB_ACT_MOUSE_SPEED) {
        logf_(e, "[MOUSE] %s", name_short(layer, r, c));
        ckb_mouse_speed(&e->mouse, s->arg1);
    } else if (s->type == CKB_ACT_MOUSE) {
        logf_(e, "[MOUSE] True: %s", name_short(layer, r, c));
        ckb_mouse_main(&e->mouse, (ckb_mouse_cmd_t)s->arg1, true, e->t);
    }
}

// ------------------------------------------------------------------------------------------------
// HandleLayerXHold
// ------------------------------------------------------------------------------------------------
static void handle_hold(ckb_engine_t *e, int r, int c)
{
    uint8_t layer = e->layer;                           // layerNumber argument, read once

    if (e->long_sent[r][c]) {
        return;
    }
    const ckb_cell_t *s = &ckb_short[LIDX(layer)][r][c];
    if (s->type == CKB_ACT_MOUSE || s->type == CKB_ACT_MOUSE_SPEED) {
        return;                                         // ignored in hold, never stored in longSent
    }
    if ((uint32_t)(e->t - e->press_time[r][c]) < CKB_LONG_PRESS_MS) {
        return;
    }

    const ckb_cell_t *l = &ckb_long[LIDX(layer)][r][c];
    switch (l->type) {
    case CKB_ACT_FUNCTION:
        logf_(e, "[SEND] LONG FUNCTIONAL COMBO %s", name_long(layer, r, c));
        if (l->arg1 < CKB_NUM_FUNCTION_COMBOS) {
            run_combo(e, &ckb_function_combos[l->arg1]);
        }
        e->long_sent[r][c] = true;
        return;

    case CKB_ACT_ACTION:
        logf_(e, "[SEND] LONG ACTION COMBO %s", name_long(layer, r, c));
        e->long_sent[r][c] = true;
        if (l->arg1 == CKB_ACTION_REBOOT && e->out.reboot) {
            e->out.reboot(e->out.ctx);                  // PiReboot() -> esp_restart()
        }
        return;

    case CKB_ACT_DROPPED:                               // ACTION_SHUTDOWN, FUNCTION_PRINT_SSH_CMD: Pi only
        logf_(e, "[DROP] LONG %s: Pi-only, ignored", name_long(layer, r, c));
        e->long_sent[r][c] = true;
        return;

    case CKB_ACT_PRINT:
        logf_(e, "[SEND] LONG PRINT COMBO %s", name_long(layer, r, c));
        if (l->arg1 < CKB_NUM_PRINT_COMBOS) run_combo(e, &ckb_print_combos[l->arg1]);
        e->long_sent[r][c] = true;
        return;

    case CKB_ACT_SPECIAL:
        if (l->arg1 < CKB_NUM_SPECIALS) {
            const ckb_special_t *sp = &ckb_specials[l->arg1];
            if (sp->feature == CKB_SPECF_REPEAT) {
                logf_(e, "[SEND] LONG SPECIAL REPEAT %s x%u", name_long(layer, r, c), sp->count);
                for (uint8_t i = 0; i < sp->count; i++) {
                    send_key(e, e->active_mods, sp->key);
                    e->active_mods = 0;
                }
            } else if (sp->feature == CKB_SPECF_QUIT_KEYBOARD) {
                logf_(e, "[DROP] SPECIAL_QUIT_KEYBOARD: process exit is not applicable on ESP32");
            } else {
                not_implemented(e, "LONG", layer, r, c);
            }
        }
        e->long_sent[r][c] = true;
        return;

    case CKB_ACT_LAYER_UP:                              // returns WITHOUT longSent.add: repeats every scan
        switch_layer(e, +1, 0);
        return;
    case CKB_ACT_LAYER_DOWN:
        switch_layer(e, -1, 0);
        return;

    case CKB_ACT_LAYER_TEMP: {
        uint8_t change_to = CKB_TEMP_CHANGE_LAYER;
        logf_(e, "[HOLD] LONG %s", name_long(layer, r, c));
        if (l->arg1 == 1) {                             // LAYER_TEMP_LAYER_UP_01
            e->fallback_layer = e->layer;
            e->temp_layer_up = true;
            e->temp01_active = true;
        } else {                                        // LAYER_TEMP_LAYER_UP_02 (no fallback is set)
            e->temp_layer_up = true;
            e->temp02_active = true;
        }
        if (e->temp01_active && e->temp02_active) {
            logf_(e, "[LAYER] LONG LAYER_CHANGE_LAYER");
            e->temp_layer_up = false;
            e->temp01_active = false;
            e->temp02_active = false;
            change_to = CKB_LAYER_CHANGE_LAYER;
        }
        switch_layer(e, 0, change_to);
        e->long_sent[r][c] = true;
        return;
    }

    case CKB_ACT_LAYER_GOTO:
        logf_(e, "LAYER_CHANGE_: %s", name_long(layer, r, c));
        switch_layer(e, 0, l->arg1);
        e->long_sent[r][c] = true;
        return;

    case CKB_ACT_ONE_SHOT_MOD:                          // modifier alone, as a tap
        e->active_mods |= l->arg1;
        send_key(e, e->active_mods, CKB_KEY_NONE);
        e->active_mods = 0;
        logf_(e, "[SEND] LONG ONE_SHOT_MODIFIER %s", name_long(layer, r, c));
        e->long_sent[r][c] = true;
        return;

    case CKB_ACT_ONE_HANDED_MOD:                        // arm the modifier for the next plain key
        e->one_handed_mode = true;
        e->active_mods |= l->arg1;
        logf_(e, "[HOLD] MODIFIER %s", name_long(layer, r, c));
        e->long_sent[r][c] = true;
        return;

    case CKB_ACT_MODIFIER:                              // hold the modifier while the key is held
        e->active_mods |= l->arg1;
        logf_(e, "[HOLD] MODIFIER %s", name_long(layer, r, c));
        hold_mods(e, e->active_mods);
        e->is_modifier_hold = true;
        e->long_sent[r][c] = true;
        return;

    case CKB_ACT_KEY:
        logf_(e, "[SEND] LONG %s", name_long(layer, r, c));
        send_key(e, e->active_mods, l->arg1);
        if (e->one_handed_mode) {
            e->active_mods = 0;
            e->one_handed_mode = false;
        }
        e->long_sent[r][c] = true;
        return;

    case CKB_ACT_NONE:                                  // blank long cell: the tap is swallowed too
    default:
        e->long_sent[r][c] = true;                      // (types the generator rejects in a long cell
        return;                                         //  end up here as well)
    }
}

// ------------------------------------------------------------------------------------------------
// HandleLayerXRelease
// ------------------------------------------------------------------------------------------------
static void handle_release(ckb_engine_t *e, int r, int c)
{
    uint8_t layer = e->layer;                           // layerNumber argument, read once
    const ckb_cell_t *s = &ckb_short[LIDX(layer)][r][c];
    const ckb_cell_t *l = &ckb_long[LIDX(layer)][r][c];

    if (e->long_sent[r][c]) {
        if (e->temp_layer_up) {                         // ANY long-sent key's release ends the temp layer
            logf_(e, "[RELEASE] LONG LAYER_TEMP_LAYER_UP_xx");
            uint8_t change_to = e->fallback_layer;
            e->fallback_layer = 1;
            switch_layer(e, 0, change_to);
            e->temp_layer_up = false;
            e->temp01_active = false;
            e->temp02_active = false;
        }
        if (e->is_modifier_hold) {
            if (l->type == CKB_ACT_MODIFIER) {          // long cell of the layer at call time
                logf_(e, "[RELEASE] MODIFIER %s", name_short(layer, r, c));
                release_keys(e);
                e->active_mods = 0;
                e->is_modifier_hold = false;
            }
        }
        return;
    }

    switch (s->type) {
    case CKB_ACT_NONE:
        return;

    case CKB_ACT_SPECIAL:
        if (s->arg1 < CKB_NUM_SPECIALS) {
            const ckb_special_t *sp = &ckb_specials[s->arg1];
            if (sp->feature == CKB_SPECF_TEST) {
                logf_(e, "SPECIAL_TEST");
            } else if (sp->feature == CKB_SPECF_QUIT_KEYBOARD) {
                logf_(e, "[DROP] SPECIAL_QUIT_KEYBOARD: process exit is not applicable on ESP32");
            } else if (sp->feature == CKB_SPECF_CHANGE_TO_LAYER_01) {
                send_key(e, e->active_mods, sp->key);
                e->active_mods = 0;
                switch_layer(e, -1, 0);
            } else if (sp->feature == CKB_SPECF_REPEAT) {
                logf_(e, "[SEND] SHORT SPECIAL REPEAT %s x%u", name_short(layer, r, c), sp->count);
                for (uint8_t i = 0; i < sp->count; i++) {
                    send_key(e, e->active_mods, sp->key);
                    e->active_mods = 0;
                }
            }
        }
        return;

    case CKB_ACT_FUNCTION:
        logf_(e, "[SEND] SHORT FUNCTIONAL COMBO %s", name_short(layer, r, c));
        if (s->arg1 < CKB_NUM_FUNCTION_COMBOS) {
            run_combo(e, &ckb_function_combos[s->arg1]);
        }
        return;

    case CKB_ACT_SHORTCUT:
        logf_(e, "[INFO] SHORT %s", name_short(layer, r, c));
        if (s->arg1 < CKB_NUM_SHORTCUT_COMBOS) {
            run_combo(e, &ckb_shortcut_combos[s->arg1]);
        }
        return;

    case CKB_ACT_MEDIA:                                 // activeModifiers is not involved
        logf_(e, "[SEND] SHORT %s", name_short(layer, r, c));
        media_send_key(e, CKB_MEDIA_MASK(s->arg1));
        return;

    case CKB_ACT_MOUSE_SPEED:                           // release: MouseSpeed(0) = back to the default
        logf_(e, "[MOUSE] release %s", name_short(layer, r, c));
        ckb_mouse_speed(&e->mouse, 0);
        return;

    case CKB_ACT_MOUSE:                                 // release: mouseManager.Main(x, False)
        logf_(e, "[MOUSE] False: %s", name_short(layer, r, c));
        ckb_mouse_main(&e->mouse, (ckb_mouse_cmd_t)s->arg1, false, e->t);
        return;

    case CKB_ACT_FK:
        if (s->arg1 == CKB_FK_VALO) macro_start_valo(e);
        else not_implemented(e, "SHORT", layer, r, c);
        return;

    case CKB_ACT_MODE:
        if (s->arg1 <= CKB_MODE_BT && e->out.mode) {
            logf_(e, "[MODE] request %s", s->arg1 == CKB_MODE_USB ? "USB" : "BLE");
            e->out.mode(e->out.ctx, s->arg1);
        }
        return;

    case CKB_ACT_LAYER_UP:
        switch_layer(e, +1, 0);
        return;
    case CKB_ACT_LAYER_DOWN:
        switch_layer(e, -1, 0);
        return;
    case CKB_ACT_LAYER_GOTO:
        logf_(e, "LAYER_CHANGE_: %s", name_short(layer, r, c));
        switch_layer(e, 0, s->arg1);
        return;

    case CKB_ACT_KEY:
        logf_(e, "[SEND] SHORT %s", name_short(layer, r, c));
        send_key(e, e->active_mods, s->arg1);
        if (e->one_handed_mode) {
            e->active_mods = 0;
            e->one_handed_mode = false;
        }
        return;

    default:                                            // types that are invalid in a short cell
        logf_(e, "[WARN] SHORT %s: invalid in a short cell, ignored", name_short(layer, r, c));
        return;
    }
}

// ------------------------------------------------------------------------------------------------
// UpdateKeyboardGamingLayer
// ------------------------------------------------------------------------------------------------
static void game_report(ckb_engine_t *e, const uint8_t rep[8])
{
    // The Pi writes a report on every loop; the host sees the same state if we only send changes.
    if (e->game_report_valid && memcmp(e->last_game_report, rep, 8) == 0) {
        return;
    }
    memcpy(e->last_game_report, rep, 8);
    e->game_report_valid = true;
    kbd_report(e, rep);
}

static void gaming_update(ckb_engine_t *e)
{
    uint8_t keys[CKB_ENGINE_ROWS * CKB_ENGINE_COLS];
    int n = 0;
    e->game_active = true;

    for (int r = 0; r < CKB_ENGINE_ROWS; r++) {
        for (int c = 0; c < CKB_ENGINE_COLS; c++) {
            bool is_pressed = e->now[r][c];
            if (is_pressed) {
                const ckb_cell_t *s = &ckb_short[LIDX(CKB_GAMING_LAYER)][r][c];
                if (s->type == CKB_ACT_LAYER_UP) {      // return: the rest of the scan is skipped
                    switch_layer(e, +1, 0);
                    return;
                } else if (s->type == CKB_ACT_LAYER_DOWN) {
                    switch_layer(e, -1, 0);
                    return;
                }
                if (s->type == CKB_ACT_KEY && s->arg1 != 0) {   // blank cells would KeyError on the Pi
                    keys[n++] = s->arg1;
                }
            }
            e->game_state[r][c] = is_pressed;
        }
    }

    uint8_t rep[8] = { 0 };                             // Keyboard.hold_key(0, *pressedKeys[:6]) / release_keys()
    for (int i = 0; i < n && i < 6; i++) {
        rep[2 + i] = keys[i];
    }
    game_report(e, rep);
}

// ------------------------------------------------------------------------------------------------
// public API
// ------------------------------------------------------------------------------------------------
void ckb_engine_init(ckb_engine_t *e, const ckb_out_t *out)
{
    memset(e, 0, sizeof *e);
    if (out) {
        e->out = *out;
    }
    ckb_mouse_init(&e->mouse, out ? out->mouse : NULL, out ? out->ctx : NULL);
    e->layer = 1;
    e->fallback_layer = 1;
}

void ckb_engine_set_key(ckb_engine_t *e, uint8_t row, uint8_t col, bool down)
{
    if (row < CKB_ENGINE_ROWS && col < CKB_ENGINE_COLS) {
        e->now[row][col] = down;
    }
}

uint8_t ckb_engine_layer(const ckb_engine_t *e)
{
    return e->layer;
}

// One iteration of MainLoop(). Returns false while SwitchLayer's sleep is on.
static bool scan_keys(ckb_engine_t *e, uint32_t now_ms)
{
    if (e->frozen) {
        if ((int32_t)(now_ms - e->frozen_until) < 0) {
            return false;                               // still "sleeping" in SwitchLayer
        }
        e->frozen = false;
    }

    uint8_t layer = e->layer;
    bool normal = (layer >= 1 && layer < CKB_GAMING_LAYER) || layer == CKB_LAYER_CHANGE_LAYER;

    if (normal) {
        if (e->game_active) {                           // not in main.py: do not leave gaming keys held
            if (e->game_report_valid) {
                uint8_t zero[8] = { 0 };
                if (memcmp(e->last_game_report, zero, 8) != 0) {
                    kbd_report(e, zero);
                }
            }
            e->game_active = false;
            e->game_report_valid = false;
        }

        bool snap[CKB_ENGINE_ROWS][CKB_ENGINE_COLS];    // `now = ScanMatrix()`
        memcpy(snap, e->now, sizeof snap);

        for (int r = 0; r < CKB_ENGINE_ROWS; r++)
            for (int c = 0; c < CKB_ENGINE_COLS; c++)
                if (snap[r][c] && !e->pressed[r][c]) handle_press(e, r, c);
        for (int r = 0; r < CKB_ENGINE_ROWS; r++)
            for (int c = 0; c < CKB_ENGINE_COLS; c++)
                if (snap[r][c]) handle_hold(e, r, c);
        for (int r = 0; r < CKB_ENGINE_ROWS; r++)
            for (int c = 0; c < CKB_ENGINE_COLS; c++)
                if (!snap[r][c] && e->pressed[r][c]) handle_release(e, r, c);

        memcpy(e->pressed, snap, sizeof snap);          // `pressed = now` (only in this branch)
    } else if (layer == CKB_GAMING_LAYER) {
        if (!e->game_active) {
            e->game_report_valid = false;               // force the first gaming report out
        }
        gaming_update(e);
    }
    return true;
}

// One engine step: the mouse "thread" runs on its own clock (the Pi's SwitchLayer sleep does not stop it),
// then one iteration of the key loop.
void ckb_engine_scan(ckb_engine_t *e, uint32_t now_ms)
{
    e->t = now_ms;
    ckb_mouse_tick(&e->mouse, now_ms);
    macro_tick(e, now_ms);                 // continues through layer-switch scan freezes

    if (!scan_keys(e, now_ms)) {
        return;
    }

    // Not in mouseManager.py: with every key up nothing may keep the cursor moving or a button pressed
    // (a mouse key released after a layer change would otherwise look up the wrong cell and never stop it).
    if (ckb_mouse_active(&e->mouse) && e->macro_phase != MACRO_CLICK_DOWN) {
        bool any_down = false;
        for (int r = 0; r < CKB_ENGINE_ROWS; r++)
            for (int c = 0; c < CKB_ENGINE_COLS; c++)
                if (e->now[r][c]) any_down = true;
        if (!any_down) {
            logf_(e, "[MOUSE] no key down: stopping stuck mouse action");
            ckb_mouse_stop_all(&e->mouse);
        }
    }
}
