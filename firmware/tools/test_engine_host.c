// Host-side tests for main/engine_core.c (Phase 4, no hardware).
// Build + run:  python tools/test_engine.py      (or see the gcc line printed there)
//
// Key positions are looked up in the generated tables (by action type / argument), so the tests
// follow layers.py instead of hard-coding the layout. Expected behaviour = the Pi's main.py.

#define CKB_KEYMAP_WITH_NAMES
#include "keymap_generated.h"
#include "engine_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------------------------
// harness
// ---------------------------------------------------------------------------------------------
typedef struct { uint32_t t; uint8_t r[8]; } rec_t;
static rec_t   g_rep[400000];
static size_t  g_nrep;
static uint32_t g_now;
static int     g_fail, g_checks;
static int     g_verbose;

static void out_kbd(void *ctx, const uint8_t rep[8])
{
    (void)ctx;
    if (g_nrep < sizeof g_rep / sizeof g_rep[0]) {
        g_rep[g_nrep].t = g_now;
        memcpy(g_rep[g_nrep].r, rep, 8);
        g_nrep++;
    }
}

typedef struct { uint32_t t; uint16_t mask; } mrec_t;
static mrec_t  g_med[1000];
static size_t  g_nmed;
static int     g_reboots;
static int     g_mode_requests[2];

static void out_media(void *ctx, uint16_t mask)
{
    (void)ctx;
    if (g_nmed < sizeof g_med / sizeof g_med[0]) { g_med[g_nmed].t = g_now; g_med[g_nmed].mask = mask; g_nmed++; }
}

static void out_reboot(void *ctx) { (void)ctx; g_reboots++; }
static void out_mode(void *ctx, uint8_t mode) { (void)ctx; if (mode < 2) g_mode_requests[mode]++; }

typedef struct { uint32_t t; uint8_t buttons; int8_t x, y, wheel, pan; } ms_t;
static ms_t    g_ms[200000];
static size_t  g_nms;

static void out_mouse(void *ctx, uint8_t buttons, int8_t x, int8_t y, int8_t wheel, int8_t pan)
{
    (void)ctx;
    if (g_nms < sizeof g_ms / sizeof g_ms[0]) {
        g_ms[g_nms] = (ms_t){ g_now, buttons, x, y, wheel, pan };
        g_nms++;
    }
}

static void out_log(void *ctx, const char *line)
{
    (void)ctx;
    if (g_verbose) printf("      | %6u  %s\n", (unsigned)g_now, line);
}

#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        g_checks++;                                                            \
        if (!(cond)) {                                                         \
            g_fail++;                                                          \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                      \
            printf(__VA_ARGS__);                                               \
            printf("\n");                                                      \
        }                                                                      \
    } while (0)

static ckb_engine_t E;

static void reset(void)
{
    ckb_out_t o = { .kbd = out_kbd, .media = out_media, .reboot = out_reboot, .mode = out_mode, .mouse = out_mouse, .log = out_log, .ctx = NULL };
    ckb_engine_init(&E, &o);
    g_nrep = 0;
    g_nmed = 0;
    g_reboots = 0;
    memset(g_mode_requests, 0, sizeof g_mode_requests);
    g_nms = 0;
    g_now = 1000;                       // not 0, like a real uptime
}

// advance simulated time to `t` (absolute ms), scanning every millisecond like the engine task
static void run_until(uint32_t t)
{
    while (g_now < t) {
        g_now++;
        ckb_engine_scan(&E, g_now);
    }
}

static void press(int r, int c)   { ckb_engine_set_key(&E, r, c, true);  ckb_engine_scan(&E, g_now); }
static void release(int r, int c) { ckb_engine_set_key(&E, r, c, false); ckb_engine_scan(&E, g_now); }

// two keys that go down in the same scan (a real simultaneous press)
static void press2(int r1, int c1, int r2, int c2)
{
    ckb_engine_set_key(&E, r1, c1, true);
    ckb_engine_set_key(&E, r2, c2, true);
    ckb_engine_scan(&E, g_now);
}

// press at now, release after `ms`
static void tap_for(int r, int c, uint32_t ms)
{
    press(r, c);
    run_until(g_now + ms);
    release(r, c);
}

// wait out SwitchLayer's freeze
static void settle(void) { run_until(g_now + CKB_LAYER_SWITCH_DELAY_MS + 5); }

static int find(int layer, int is_long, int type, int arg1, int *r, int *c)
{
    for (int i = 0; i < CKB_ROWS; i++)
        for (int j = 0; j < CKB_COLS; j++) {
            const ckb_cell_t *x = is_long ? &ckb_long[layer - 1][i][j] : &ckb_short[layer - 1][i][j];
            if (x->type == type && (arg1 < 0 || x->arg1 == arg1)) { *r = i; *c = j; return 1; }
        }
    return 0;
}

static int rep_is(size_t i, uint8_t mods, uint8_t k0, uint8_t k1)
{
    return i < g_nrep && g_rep[i].r[0] == mods && g_rep[i].r[1] == 0 && g_rep[i].r[2] == k0 &&
           g_rep[i].r[3] == k1 && !g_rep[i].r[4] && !g_rep[i].r[5] && !g_rep[i].r[6] && !g_rep[i].r[7];
}

static void dump(const char *what)
{
    printf("      %s: %zu report(s):", what, g_nrep);
    for (size_t i = 0; i < g_nrep && i < 12; i++)
        printf(" [%u: %02X|%02X,%02X]", (unsigned)g_rep[i].t, g_rep[i].r[0], g_rep[i].r[2], g_rep[i].r[3]);
    printf("\n");
}

#define BEGIN(name) do { printf("- %s\n", name); reset(); } while (0)

// ---------------------------------------------------------------------------------------------
// scenarios
// ---------------------------------------------------------------------------------------------
static void test_short_tap(void)
{
    BEGIN("short tap fires on release: press, release -> press report + zero report");
    int r, c;
    CHECK(find(1, 0, CKB_ACT_KEY, CKB_KEY_Q, &r, &c), "Q not on layer 1");
    press(r, c);
    run_until(g_now + 80);
    CHECK(g_nrep == 0, "nothing may be sent before release (got %zu)", g_nrep);
    release(r, c);
    CHECK(g_nrep == 2 && rep_is(0, 0, CKB_KEY_Q, 0) && rep_is(1, 0, 0, 0), "bad reports");
    if (g_fail) dump("got");
}

static void test_long_fires_while_held(void)
{
    BEGIN("long press fires once at 300 ms while held; release then sends nothing");
    int r, c;
    find(1, 0, CKB_ACT_KEY, CKB_KEY_Q, &r, &c);
    CHECK(ckb_long[0][r][c].type == CKB_ACT_KEY && ckb_long[0][r][c].arg1 == CKB_KEY_1, "Q long should be 1");
    uint32_t t0 = g_now;
    press(r, c);
    run_until(t0 + 299);
    CHECK(g_nrep == 0, "fired too early");
    run_until(t0 + 301);
    CHECK(g_nrep == 2 && rep_is(0, 0, CKB_KEY_1, 0) && rep_is(1, 0, 0, 0), "long report missing");
    CHECK(g_rep[0].t >= t0 + 300 && g_rep[0].t <= t0 + 301, "long fired at +%u ms", (unsigned)(g_rep[0].t - t0));
    run_until(t0 + 900);
    CHECK(g_nrep == 2, "no auto-repeat while held (got %zu)", g_nrep);
    release(r, c);
    CHECK(g_nrep == 2, "release after a long press must send nothing (got %zu)", g_nrep);
    if (g_fail) dump("got");
}

static void test_blank_long_swallows_tap(void)
{
    BEGIN("holding a key whose long cell is blank > 300 ms sends nothing at all (Pi behaviour)");
    int r = -1, c = -1;
    for (int L = 1; L <= 5 && r < 0; L++)             // a plain short key with a blank long cell
        for (int i = 0; i < CKB_ROWS && r < 0; i++)
            for (int j = 0; j < CKB_COLS && r < 0; j++)
                if (ckb_short[L - 1][i][j].type == CKB_ACT_KEY && ckb_long[L - 1][i][j].type == CKB_ACT_NONE) {
                    E.layer = (uint8_t)L; r = i; c = j;
                }
    CHECK(r >= 0, "no such key in the keymap");
    tap_for(r, c, 500);
    CHECK(g_nrep == 0, "expected no reports, got %zu", g_nrep);
    // the same key tapped quickly works
    tap_for(r, c, 50);
    CHECK(g_nrep == 2, "quick tap should type (got %zu)", g_nrep);
}

static void test_home_row_modifier(void)
{
    BEGIN("home-row modifier: hold sends mods; tap during hold carries them; release_keys on release");
    int mr, mc, qr, qc;
    CHECK(find(1, 1, CKB_ACT_MODIFIER, CKB_MOD_LEFT_GUI, &mr, &mc), "LEFT_GUI hold not on layer 1");
    find(1, 0, CKB_ACT_KEY, CKB_KEY_Q, &qr, &qc);
    press(mr, mc);
    run_until(g_now + 310);
    CHECK(g_nrep == 1 && rep_is(0, CKB_MOD_LEFT_GUI, 0, 0), "modifier report missing");
    tap_for(qr, qc, 40);
    CHECK(g_nrep == 3 && rep_is(1, CKB_MOD_LEFT_GUI, CKB_KEY_Q, 0) && rep_is(2, 0, 0, 0),
          "tap during hold must carry the modifier (n=%zu)", g_nrep);
    release(mr, mc);
    CHECK(g_nrep == 4 && rep_is(3, 0, 0, 0), "release must send the zero report (n=%zu)", g_nrep);
    CHECK(E.active_mods == 0 && !E.is_modifier_hold, "state not cleared");
    if (g_fail) dump("got");
}

static void test_layer_up_down_and_freeze(void)
{
    BEGIN("LAYER_UP/DOWN on release; clamping at both ends");
    int ur, uc;
    CHECK(find(1, 0, CKB_ACT_LAYER_UP, -1, &ur, &uc), "no LAYER_UP on layer 1");
    tap_for(ur, uc, 40);
    CHECK(ckb_engine_layer(&E) == 2, "layer should be 2, is %d", ckb_engine_layer(&E));
    int dr, dc;
    for (int L = 1; L <= CKB_MAX_LAYER; L++) {
        if (find(L, 0, CKB_ACT_LAYER_DOWN, -1, &dr, &dc)) {
            reset();
            E.layer = (uint8_t)L;
            tap_for(dr, dc, 40);
            CHECK(ckb_engine_layer(&E) == (L > 1 ? L - 1 : 1), "LAYER_DOWN on layer %d gave %d", L, ckb_engine_layer(&E));
            break;
        }
    }
    reset();                                            // clamp at the top
    E.layer = CKB_MAX_LAYER;
    for (int L = CKB_MAX_LAYER; L >= 1; L--) {
        if (L == CKB_GAMING_LAYER) continue;
        if (find(L, 0, CKB_ACT_LAYER_UP, -1, &ur, &uc)) {
            reset(); E.layer = (uint8_t)L;
            tap_for(ur, uc, 40);
            CHECK(ckb_engine_layer(&E) == (L < CKB_MAX_LAYER ? L + 1 : CKB_MAX_LAYER), "LAYER_UP on layer %d gave %d", L, ckb_engine_layer(&E));
            break;
        }
    }

    BEGIN("SwitchLayer freeze: a tap entirely inside the 100 ms freeze is invisible, the same tap afterwards works");
    // layer 4 (numpad) -> LAYER_DOWN -> layer 3 (plain F keys)
    reset();
    E.layer = 4;
    CHECK(find(4, 0, CKB_ACT_LAYER_DOWN, -1, &dr, &dc), "no LAYER_DOWN on layer 4");
    int kr, kc;
    CHECK(find(3, 0, CKB_ACT_KEY, -1, &kr, &kc), "no plain key on layer 3");
    tap_for(dr, dc, 40);
    CHECK(ckb_engine_layer(&E) == 3, "expected layer 3, is %d", ckb_engine_layer(&E));
    run_until(g_now + 10);
    tap_for(kr, kc, 30);                                // press+release both inside the freeze
    CHECK(g_nrep == 0, "tap during the freeze must be invisible (got %zu reports)", g_nrep);
    run_until(g_now + CKB_LAYER_SWITCH_DELAY_MS + 5);
    tap_for(kr, kc, 30);
    CHECK(g_nrep == 2, "same tap after the freeze must type (got %zu)", g_nrep);

    BEGIN("SwitchLayer freeze: a key pressed inside the freeze and still held afterwards is processed after it");
    reset();
    E.layer = 4;
    tap_for(dr, dc, 40);
    run_until(g_now + 10);
    press(kr, kc);                                      // down during the freeze
    run_until(g_now + CKB_LAYER_SWITCH_DELAY_MS + 5);   // freeze over, still down: press is registered now
    release(kr, kc);
    CHECK(g_nrep == 2, "key held across the end of the freeze must type on release (got %zu)", g_nrep);
}

static void test_layer_change_goto(void)
{
    BEGIN("LAYER_CHANGE_n (tap) jumps and clamps (LAYER_CHANGE_8/9 -> 7)");
    int r = -1, c = -1;
    for (int L = 1; L <= CKB_MAX_LAYER && r < 0; L++)
        for (int i = 0; i < CKB_ROWS && r < 0; i++)
            for (int j = 0; j < CKB_COLS && r < 0; j++)
                if (ckb_short[L - 1][i][j].type == CKB_ACT_LAYER_GOTO && ckb_short[L - 1][i][j].arg1 > CKB_MAX_LAYER) {
                    E.layer = (uint8_t)L; r = i; c = j;
                }
    CHECK(r >= 0, "no out-of-range LAYER_CHANGE in the keymap");
    if (r >= 0) {
        tap_for(r, c, 40);
        CHECK(ckb_engine_layer(&E) == CKB_MAX_LAYER, "expected clamp to %d, got %d", CKB_MAX_LAYER, ckb_engine_layer(&E));
    }
    BEGIN("LAYER_CHANGE_LAYER / BASE / GAMING aliases land on the right layer");
    for (int L = 1; L <= CKB_MAX_LAYER; L++)
        for (int i = 0; i < CKB_ROWS; i++)
            for (int j = 0; j < CKB_COLS; j++) {
                const ckb_cell_t *x = &ckb_short[L - 1][i][j];
                if (x->type != CKB_ACT_LAYER_GOTO || x->arg2 == CKB_LSPELL_NUM) continue;
                int want = x->arg2 == CKB_LSPELL_BASE ? 1 : x->arg2 == CKB_LSPELL_GAMING ? CKB_GAMING_LAYER : CKB_LAYER_CHANGE_LAYER;
                reset();
                E.layer = (uint8_t)L;
                tap_for(i, j, 40);
                CHECK(ckb_engine_layer(&E) == want, "L%d (%d,%d): got layer %d want %d", L, i, j, ckb_engine_layer(&E), want);
            }
}

static void test_temp_layer(void)
{
    BEGIN("LAYER_TEMP_LAYER_UP_01: hold -> temp layer, release -> back to the layer it came from");
    int tr, tc;
    CHECK(find(1, 1, CKB_ACT_LAYER_TEMP, 1, &tr, &tc), "no TEMP_01 on layer 1");
    press(tr, tc);
    run_until(g_now + 305);
    CHECK(ckb_engine_layer(&E) == CKB_TEMP_CHANGE_LAYER, "layer should be %d, is %d", CKB_TEMP_CHANGE_LAYER, ckb_engine_layer(&E));
    settle();
    // type something on the temp layer
    int kr, kc;
    CHECK(find(CKB_TEMP_CHANGE_LAYER, 0, CKB_ACT_KEY, -1, &kr, &kc), "no plain key on the temp layer");
    size_t before = g_nrep;
    tap_for(kr, kc, 40);
    CHECK(g_nrep == before + 2, "tap on the temp layer should type");
    release(tr, tc);
    CHECK(ckb_engine_layer(&E) == 1, "layer should fall back to 1, is %d", ckb_engine_layer(&E));
    CHECK(!E.temp_layer_up, "temp flag not cleared");
}

static void test_one_handed(void)
{
    BEGIN("ONE_HANDED_x (hold): arms the modifier for the next plain key only");
    int hr = -1, hc = -1, hl = 0;
    for (int L = 1; L <= 5 && hr < 0; L++)
        if (find(L, 1, CKB_ACT_ONE_HANDED_MOD, -1, &hr, &hc)) hl = L;
    CHECK(hr >= 0, "no ONE_HANDED cell in the keymap");
    if (hr < 0) return;
    uint8_t mask = ckb_long[hl - 1][hr][hc].arg1;
    E.layer = (uint8_t)hl;
    tap_for(hr, hc, 400);
    CHECK(g_nrep == 0, "arming must not send a report (n=%zu)", g_nrep);
    CHECK(E.active_mods == mask && E.one_handed_mode, "not armed");
    int kr, kc;
    CHECK(find(hl, 0, CKB_ACT_KEY, -1, &kr, &kc), "no plain key on layer %d", hl);
    // pick a plain key that has no long action competing
    tap_for(kr, kc, 40);
    CHECK(g_nrep == 2 && g_rep[0].r[0] == mask, "first key must carry the modifier (n=%zu mods=%02X)", g_nrep, g_nrep ? g_rep[0].r[0] : 0);
    CHECK(E.active_mods == 0 && !E.one_handed_mode, "armed state must be consumed");
    tap_for(kr, kc, 40);
    CHECK(g_nrep == 4 && g_rep[2].r[0] == 0, "second key must not carry it");
}

static void test_gaming_layer(void)
{
    BEGIN("gaming layer: direct key mapping, up to 6 keys, row-major order, report only on change");
    E.layer = CKB_GAMING_LAYER;
    int r1 = -1, c1 = -1, r2 = -1, c2 = -1;
    for (int i = 0; i < CKB_ROWS; i++)
        for (int j = 0; j < CKB_COLS; j++)
            if (ckb_short[CKB_GAMING_LAYER - 1][i][j].type == CKB_ACT_KEY) {
                if (r1 < 0) { r1 = i; c1 = j; } else if (r2 < 0) { r2 = i; c2 = j; }
            }
    CHECK(r2 >= 0, "need two keys on the gaming layer");
    uint8_t k1 = ckb_short[CKB_GAMING_LAYER - 1][r1][c1].arg1, k2 = ckb_short[CKB_GAMING_LAYER - 1][r2][c2].arg1;
    run_until(g_now + 5);
    size_t base = g_nrep;                                   // first scan may emit the initial zero report
    press(r2, c2);                                          // press in reverse order; report is row-major
    press(r1, c1);
    CHECK(g_nrep == base + 2 && rep_is(base, 0, k2, 0) && rep_is(base + 1, 0, k1, k2), "press reports wrong (n=%zu)", g_nrep);
    CHECK(g_rep[base].t == g_now && g_rep[base + 1].t == g_now,
          "gaming reports must be emitted in the same scan as the key press");
    run_until(g_now + 50);
    CHECK(g_nrep == base + 2, "no report while nothing changes (n=%zu)", g_nrep);
    release(r1, c1);
    CHECK(rep_is(g_nrep - 1, 0, k2, 0), "after releasing key 1 only key 2 is held");
    release(r2, c2);
    CHECK(rep_is(g_nrep - 1, 0, 0, 0), "after releasing all, a zero report");
    // 7 keys: only the first 6 are reported
    BEGIN("gaming layer: at most 6 keys per report");
    E.layer = CKB_GAMING_LAYER;
    int n = 0;
    for (int i = 0; i < CKB_ROWS; i++)
        for (int j = 0; j < CKB_COLS; j++)
            if (ckb_short[CKB_GAMING_LAYER - 1][i][j].type == CKB_ACT_KEY && n < 8) { press(i, j); n++; }
    CHECK(n >= 7, "gaming layer has only %d keys", n);
    CHECK(g_rep[g_nrep - 1].r[2 + 5] != 0 && g_rep[g_nrep - 1].r[0] == 0, "6 slots must be filled");
}

static void test_gaming_exit_safety(void)
{
    BEGIN("leaving the gaming layer with keys held ends with a zero report (safety, not in main.py)");
    E.layer = CKB_GAMING_LAYER;
    int kr = -1, kc = -1, ur = -1, uc = -1;
    for (int i = 0; i < CKB_ROWS; i++)
        for (int j = 0; j < CKB_COLS; j++) {
            const ckb_cell_t *x = &ckb_short[CKB_GAMING_LAYER - 1][i][j];
            if (x->type == CKB_ACT_KEY && kr < 0) { kr = i; kc = j; }
            if (x->type == CKB_ACT_LAYER_UP) { ur = i; uc = j; }
        }
    CHECK(kr >= 0 && ur >= 0, "gaming layer needs a key and a LAYER_UP");
    run_until(g_now + 3);
    press(kr, kc);
    press(ur, uc);                                          // LAYER_UP in gaming: switches on press
    CHECK(ckb_engine_layer(&E) == CKB_GAMING_LAYER + 1, "should be on layer %d, is %d", CKB_GAMING_LAYER + 1, ckb_engine_layer(&E));
    run_until(g_now + CKB_LAYER_SWITCH_DELAY_MS + 5);
    CHECK(rep_is(g_nrep - 1, 0, 0, 0), "last report must be zero, key must not stay held");
}


// ---------------------------------------------------------------------------------------------
// Phase 5: FUNCTION / SHORTCUT / MEDIA / ACTION
// ---------------------------------------------------------------------------------------------
// expected taps of a combo straight from the generated tables
static void expect_combo(const ckb_combo_t *cb, uint8_t extra_mods, const char *what)
{
    CHECK(g_nrep == 2u * cb->nsteps, "%s: expected %u reports, got %zu", what, 2u * cb->nsteps, g_nrep);
    for (uint8_t i = 0; i < cb->nsteps && 2u * i + 1 < g_nrep; i++) {
        const ckb_step_t *st = &ckb_combo_steps[cb->first_step + i];
        uint8_t mods = (uint8_t)(st->mods | (i == 0 ? extra_mods : 0));
        CHECK(rep_is(2u * i, mods, st->key, 0) && rep_is(2u * i + 1, 0, 0, 0), "%s: step %u wrong", what, i);
    }
}

static void test_function_and_shortcut_cells(void)
{
    BEGIN("every FUNCTION (tap and hold) and SHORTCUT (tap) cell of the keymap types its combo");
    int n = 0;
    for (int L = 1; L <= CKB_MAX_LAYER; L++) {
        if (L == CKB_GAMING_LAYER) continue;
        for (int i = 0; i < CKB_ROWS; i++)
            for (int j = 0; j < CKB_COLS; j++) {
                const ckb_cell_t *sc = &ckb_short[L - 1][i][j], *lc = &ckb_long[L - 1][i][j];
                if (sc->type == CKB_ACT_FUNCTION || sc->type == CKB_ACT_SHORTCUT) {
                    reset(); E.layer = (uint8_t)L;
                    tap_for(i, j, 40);
                    expect_combo(sc->type == CKB_ACT_FUNCTION ? &ckb_function_combos[sc->arg1] : &ckb_shortcut_combos[sc->arg1],
                                 0, ckb_short_names[L - 1][i][j]);
                    CHECK(E.active_mods == 0, "activeModifiers must be 0 after a combo");
                    n++;
                }
                if (lc->type == CKB_ACT_FUNCTION) {
                    reset(); E.layer = (uint8_t)L;
                    press(i, j);
                    run_until(g_now + 305);
                    expect_combo(&ckb_function_combos[lc->arg1], 0, ckb_long_names[L - 1][i][j]);
                    release(i, j);
                    CHECK(g_nrep == 2u * ckb_function_combos[lc->arg1].nsteps, "release after a long FUNCTION must send nothing");
                    n++;
                }
            }
    }
    CHECK(n >= 8, "only %d combo cells found", n);
    printf("      %d combo cells checked\n", n);
}

static void test_combo_values(void)
{
    BEGIN("known combos: UNDO = Ctrl+Z, ENTER = Shift+Enter, WINDOW_TO_UP = Ctrl+Shift+Tab, WINDOW_TO_LEFT = Win+Ctrl+Left");
    CHECK(CKB_NUM_FUNCTION_COMBOS >= 8 && CKB_NUM_SHORTCUT_COMBOS == 4, "combo counts");
    const ckb_combo_t *c;
    c = &ckb_function_combos[CKB_FUNCTION_UNDO];
    CHECK(c->nsteps == 1 && ckb_combo_steps[c->first_step].mods == CKB_MOD_LEFT_CTRL && ckb_combo_steps[c->first_step].key == CKB_KEY_Z, "UNDO");
    c = &ckb_function_combos[CKB_FUNCTION_ENTER];
    CHECK(c->nsteps == 1 && ckb_combo_steps[c->first_step].mods == CKB_MOD_LEFT_SHIFT && ckb_combo_steps[c->first_step].key == CKB_KEY_ENTER, "ENTER");
    c = &ckb_function_combos[CKB_FUNCTION_CLOSE];
    CHECK(c->nsteps == 1 && ckb_combo_steps[c->first_step].mods == CKB_MOD_LEFT_CTRL && ckb_combo_steps[c->first_step].key == CKB_KEY_W, "CLOSE = Ctrl+W (D15)");
    c = &ckb_shortcut_combos[CKB_SHORTCUT_SWITCH_WINDOW_TO_UP];
    CHECK(c->nsteps == 1 && ckb_combo_steps[c->first_step].mods == (CKB_MOD_LEFT_CTRL | CKB_MOD_LEFT_SHIFT) && ckb_combo_steps[c->first_step].key == CKB_KEY_TAB, "TO_UP");
    c = &ckb_shortcut_combos[CKB_SHORTCUT_SWITCH_WINDOW_TO_LEFT];
    CHECK(c->nsteps == 1 && ckb_combo_steps[c->first_step].mods == (CKB_MOD_LEFT_GUI | CKB_MOD_LEFT_CTRL) && ckb_combo_steps[c->first_step].key == CKB_KEY_LEFT, "TO_LEFT");
}

static void test_combo_with_held_modifier(void)
{
    BEGIN("FUNCTION while a home-row modifier is held: the held modifier is OR-ed in, then activeModifiers = 0 (Pi)");
    int mr, mc, zr, zc;
    CHECK(find(1, 1, CKB_ACT_MODIFIER, CKB_MOD_LEFT_GUI, &mr, &mc), "no LEFT_GUI hold");
    CHECK(find(1, 1, CKB_ACT_FUNCTION, CKB_FUNCTION_UNDO, &zr, &zc), "no UNDO on a long cell of layer 1");
    press(mr, mc);
    run_until(g_now + 310);                              // [GUI]
    size_t base = g_nrep;
    press(zr, zc);
    run_until(g_now + 310);                              // long FUNCTION_UNDO
    CHECK(g_nrep == base + 2 && rep_is(base, CKB_MOD_LEFT_GUI | CKB_MOD_LEFT_CTRL, CKB_KEY_Z, 0) && rep_is(base + 1, 0, 0, 0),
          "expected GUI|CTRL+Z (n=%zu)", g_nrep);
    CHECK(E.active_mods == 0 && E.is_modifier_hold, "activeModifiers cleared, isModifierHold still set (Pi quirk)");
    release(zr, zc);
    release(mr, mc);
    CHECK(rep_is(g_nrep - 1, 0, 0, 0), "everything released at the end");
}

static void test_combo_consumes_armed_modifier(void)
{
    BEGIN("ONE_HANDED armed, then a FUNCTION combo: it carries the armed modifier and consumes it");
    int hr = -1, hc = -1, hl = 0, fr = -1, fc = -1;
    for (int L = 1; L <= 5 && hr < 0; L++)
        if (find(L, 1, CKB_ACT_ONE_HANDED_MOD, -1, &hr, &hc)) hl = L;
    CHECK(hr >= 0, "no ONE_HANDED cell");
    if (hr < 0) return;
    uint8_t mask = ckb_long[hl - 1][hr][hc].arg1;
    int have_fn = 0;
    for (int L = 1; L <= 5 && !have_fn; L++)             // a FUNCTION tap on the same layer, if there is one
        if (L == hl && find(L, 0, CKB_ACT_FUNCTION, -1, &fr, &fc)) have_fn = 1;
    if (!have_fn) { printf("      (no FUNCTION tap cell on layer %d, skipped)\n", hl); return; }
    E.layer = (uint8_t)hl;
    tap_for(hr, hc, 400);
    CHECK(E.active_mods == mask, "not armed");
    tap_for(fr, fc, 40);
    CHECK(g_nrep >= 2 && (g_rep[0].r[0] & mask) == mask, "combo must carry the armed modifier (mods=%02X)", g_nrep ? g_rep[0].r[0] : 0);
    CHECK(E.active_mods == 0, "armed modifier must be consumed");
}

static void test_media_keys(void)
{
    BEGIN("every MEDIA cell: tap sends the consumer bit, then a zero report, nothing on the keyboard channel");
    int n = 0;
    for (int L = 1; L <= CKB_MAX_LAYER; L++) {
        if (L == CKB_GAMING_LAYER) continue;
        for (int i = 0; i < CKB_ROWS; i++)
            for (int j = 0; j < CKB_COLS; j++) {
                const ckb_cell_t *sc = &ckb_short[L - 1][i][j];
                if (sc->type != CKB_ACT_MEDIA) continue;
                reset(); E.layer = (uint8_t)L;
                tap_for(i, j, 40);
                CHECK(g_nmed == 2 && g_med[0].mask == CKB_MEDIA_MASK(sc->arg1) && g_med[1].mask == 0,
                      "%s: media reports wrong (n=%zu mask=%04X)", ckb_short_names[L - 1][i][j], g_nmed, g_nmed ? g_med[0].mask : 0);
                CHECK(g_nrep == 0, "%s: must not touch the keyboard channel", ckb_short_names[L - 1][i][j]);
                n++;
            }
    }
    CHECK(n >= 6, "only %d media cells found", n);
    printf("      %d media cells checked\n", n);
    // spot values (bit order of the report descriptor, see media_keys.py)
    CHECK(CKB_MEDIA_MASK(CKB_MEDIA_VOLUME_UP) == 0x01 && CKB_MEDIA_MASK(CKB_MEDIA_VOLUME_DOWN) == 0x02 &&
          CKB_MEDIA_MASK(CKB_MEDIA_MUTE) == 0x04 && CKB_MEDIA_MASK(CKB_MEDIA_PLAY) == 0x08 &&
          CKB_MEDIA_MASK(CKB_MEDIA_NEXT_TRACK) == 0x20 && CKB_MEDIA_MASK(CKB_MEDIA_PREV_TRACK) == 0x40, "media bit values");
    BEGIN("a media key held for a long time still fires on release only (no long action on a media cell)");
    for (int L = 1; L <= CKB_MAX_LAYER; L++)
        for (int i = 0; i < CKB_ROWS; i++)
            for (int j = 0; j < CKB_COLS; j++)
                if (L != CKB_GAMING_LAYER && ckb_short[L - 1][i][j].type == CKB_ACT_MEDIA && ckb_long[L - 1][i][j].type == CKB_ACT_NONE) {
                    reset(); E.layer = (uint8_t)L;
                    tap_for(i, j, 500);
                    CHECK(g_nmed == 0, "blank long cell: the held media key sends nothing (Pi swallow), got %zu", g_nmed);
                    return;
                }
}


static void test_transport_mode_keys(void)
{
    BEGIN("Layer 7 transport selectors: short tap on row 1 col 0 requests USB; col 1 requests BLE");
    reset();
    E.layer = CKB_LAYER_CHANGE_LAYER;
    tap_for(1, 0, 30);
    CHECK(g_mode_requests[CKB_MODE_USB] == 1, "MODE_USB tap did not request USB mode");
    CHECK(g_mode_requests[CKB_MODE_BT] == 0, "MODE_USB tap also requested BLE mode");

    reset();
    E.layer = CKB_LAYER_CHANGE_LAYER;
    tap_for(1, 1, 30);
    CHECK(g_mode_requests[CKB_MODE_BT] == 1, "MODE_BT tap did not request BLE mode");
    CHECK(g_mode_requests[CKB_MODE_USB] == 0, "MODE_BT tap also requested USB mode");
}

static void test_reboot_and_dropped(void)
{
    BEGIN("ACTION_REBOOT: hold 300 ms restarts once, release sends nothing; ACTION_SHUTDOWN / SSH print are ignored");
    int r, c;
    int L = 0;
    for (int l = 1; l <= CKB_MAX_LAYER && !L; l++)
        if (find(l, 1, CKB_ACT_ACTION, CKB_ACTION_REBOOT, &r, &c)) L = l;
    CHECK(L > 0, "no ACTION_REBOOT in the keymap");
    if (L) {
        reset(); E.layer = (uint8_t)L;
        uint32_t t0 = g_now;
        press(r, c);
        run_until(t0 + 290);
        CHECK(g_reboots == 0, "rebooted too early");
        run_until(t0 + 305);
        CHECK(g_reboots == 1, "reboot count %d", g_reboots);
        run_until(t0 + 900);
        release(r, c);
        CHECK(g_reboots == 1 && g_nrep == 0 && g_nmed == 0, "nothing else may happen");
        reset(); E.layer = (uint8_t)L;
        tap_for(r, c, 100);                              // a tap does not reboot
        CHECK(g_reboots == 0, "a tap must not reboot");
    }
    BEGIN("no quick tap on any key of any layer reboots the board");
    for (int l = 1; l <= CKB_MAX_LAYER; l++)
        for (int i = 0; i < CKB_ROWS; i++)
            for (int j = 0; j < CKB_COLS; j++) {
                reset(); E.layer = (uint8_t)l;
                tap_for(i, j, 40);
                CHECK(g_reboots == 0, "tap on layer %d (%d,%d) rebooted", l, i, j);
            }
    BEGIN("dropped Pi-only entries do nothing");
    int found = 0;
    for (int l = 1; l <= CKB_MAX_LAYER; l++)
        for (int d = 0; d < 2; d++)
            if (find(l, 1, CKB_ACT_DROPPED, d, &r, &c)) {
                reset(); E.layer = (uint8_t)l;
                press(r, c); run_until(g_now + 400); release(r, c);
                CHECK(g_reboots == 0 && g_nrep == 0 && g_nmed == 0, "dropped entry %d on layer %d must do nothing", d, l);
                found++;
            }
    CHECK(found >= 2, "expected both dropped entries in the keymap, found %d", found);
}


// ---------------------------------------------------------------------------------------------
// Phase 6: mouse
// ---------------------------------------------------------------------------------------------
static uint32_t rnd(void);
static int mkey(int arg1, int *r, int *c) { return find(2, 0, CKB_ACT_MOUSE, arg1, r, c); }
static int skey(int level, int *r, int *c) { return find(2, 0, CKB_ACT_MOUSE_SPEED, level, r, c); }

static void count_ms(uint32_t from, uint32_t to, int *n_x, int *n_y, int *n_wheel, int *n_pan)
{
    *n_x = *n_y = *n_wheel = *n_pan = 0;
    for (size_t i = 0; i < g_nms; i++)
        if (g_ms[i].t >= from && g_ms[i].t < to) {
            *n_x += g_ms[i].x != 0; *n_y += g_ms[i].y != 0; *n_wheel += g_ms[i].wheel != 0; *n_pan += g_ms[i].pan != 0;
        }
}

static void test_mouse_move_timing(void)
{
    BEGIN("mouse move: one report of +-10 every 10 ms while held (first one 1 ms after the press); stops on release");
    int r, c;
    CHECK(mkey(CKB_MOUSE_MOVE_RIGHT, &r, &c), "no MOVE_RIGHT on layer 2");
    E.layer = 2;
    uint32_t t0 = g_now;
    press(r, c);
    CHECK(g_nms == 0, "no report in the press scan itself");
    run_until(t0 + 100);
    CHECK(g_nms == 10, "expected 10 reports in 100 ms, got %zu", g_nms);
    for (size_t i = 0; i < g_nms && i < 10; i++)
        CHECK(g_ms[i].t == t0 + 1 + 10 * i && g_ms[i].buttons == 0 && g_ms[i].x == 10 && g_ms[i].y == 0 && g_ms[i].wheel == 0 && g_ms[i].pan == 0,
              "report %zu wrong: t=+%u x=%d", i, (unsigned)(g_ms[i].t - t0), g_ms[i].x);
    run_until(t0 + 500);                                // held for 500 ms: a mouse key has no long action
    CHECK(g_nrep == 0, "a mouse key must not type anything (n=%zu)", g_nrep);
    release(r, c);
    size_t n = g_nms;
    run_until(t0 + 1500);
    CHECK(g_nms == n, "no reports after release (got %zu more)", g_nms - n);
    CHECK(g_nrep == 0, "release of a mouse key must not type");
    CHECK(!E.mouse.loop_on, "loop must end after 0.2 s without action");
    // restart: immediately when the loop was off
    press(r, c);
    run_until(g_now + 1);
    CHECK(g_ms[g_nms - 1].t == g_now && g_nms == n + 1, "restart must report 1 ms after the press");
    release(r, c);
}

static void test_mouse_directions_and_diagonal(void)
{
    BEGIN("each direction has the right sign; a diagonal is TWO reports (X then Y), not one");
    struct { int cmd; int x, y; } d[] = {
        { CKB_MOUSE_MOVE_RIGHT, 10, 0 }, { CKB_MOUSE_MOVE_LEFT, -10, 0 }, { CKB_MOUSE_MOVE_DOWN, 0, 10 }, { CKB_MOUSE_MOVE_UP, 0, -10 } };
    for (int i = 0; i < 4; i++) {
        int r, c;
        reset(); E.layer = 2;
        CHECK(mkey(d[i].cmd, &r, &c), "key missing");
        press(r, c); run_until(g_now + 12); release(r, c);
        CHECK(g_nms >= 1 && g_ms[0].x == d[i].x && g_ms[0].y == d[i].y, "dir %d: got x=%d y=%d", i, g_nms ? g_ms[0].x : 0, g_nms ? g_ms[0].y : 0);
    }
    reset(); E.layer = 2;
    int rr, rc, dr, dc;
    mkey(CKB_MOUSE_MOVE_RIGHT, &rr, &rc); mkey(CKB_MOUSE_MOVE_DOWN, &dr, &dc);
    press2(rr, rc, dr, dc);
    run_until(g_now + 2);
    CHECK(g_nms == 2 && g_ms[0].x == 10 && g_ms[0].y == 0 && g_ms[1].x == 0 && g_ms[1].y == 10 && g_ms[0].t == g_ms[1].t,
          "diagonal = report X then report Y in the same pass (n=%zu)", g_nms);
    release(rr, rc); release(dr, dc);
}

static void test_mouse_speed(void)
{
    BEGIN("MOUSE_SPEED_01/04 set the step while held; releasing resets to the DEFAULT 10");
    int mr, mc, s1r, s1c, s4r, s4c;
    CHECK(mkey(CKB_MOUSE_MOVE_RIGHT, &mr, &mc) && skey(1, &s1r, &s1c) && skey(4, &s4r, &s4c), "keys missing");
    E.layer = 2;
    press(s1r, s1c);
    press(mr, mc);
    run_until(g_now + 25);
    CHECK(g_nms >= 2 && g_ms[0].x == 2, "speed 1 = step 2 (got %d)", g_nms ? g_ms[0].x : 0);
    release(s1r, s1c);
    size_t n = g_nms;
    run_until(g_now + 25);
    CHECK(g_nms > n && g_ms[g_nms - 1].x == 10, "after releasing the speed key the step is 10 (got %d)", g_ms[g_nms - 1].x);
    press(s4r, s4c);
    run_until(g_now + 25);
    CHECK(g_ms[g_nms - 1].x == 50, "speed 4 = step 50 (got %d)", g_ms[g_nms - 1].x);
    release(s4r, s4c);
    // speed 4 held while moving, then 1 pressed on top: last one wins, release goes to 10 (not back to 4)
    press(s4r, s4c); press(s1r, s1c); run_until(g_now + 15);
    CHECK(g_ms[g_nms - 1].x == 2, "last speed key wins");
    release(s1r, s1c); run_until(g_now + 15);
    CHECK(g_ms[g_nms - 1].x == 10, "release goes to the default, not back to speed 4 (got %d)", g_ms[g_nms - 1].x);
    release(s4r, s4c); release(mr, mc);
}

static void test_mouse_scroll(void)
{
    BEGIN("scroll: one report of +-2 every 210 ms (200 ms sleep + 10 ms); signs per direction");
    struct { int cmd; int wheel, pan; } d[] = {
        { CKB_MOUSE_SCROLL_DOWN, -2, 0 }, { CKB_MOUSE_SCROLL_UP, 2, 0 }, { CKB_MOUSE_SCROLL_LEFT, 0, -2 }, { CKB_MOUSE_SCROLL_RIGHT, 0, 2 } };
    for (int i = 0; i < 4; i++) {
        int r, c;
        reset(); E.layer = 2;
        CHECK(mkey(d[i].cmd, &r, &c), "key missing");
        uint32_t t0 = g_now;
        press(r, c);
        run_until(t0 + 430);
        release(r, c);
        CHECK(g_nms == 3, "dir %d: expected 3 reports in 430 ms, got %zu", i, g_nms);
        for (size_t k = 0; k < g_nms && k < 3; k++)
            CHECK(g_ms[k].t == t0 + 1 + 210 * k && g_ms[k].wheel == d[i].wheel && g_ms[k].pan == d[i].pan && g_ms[k].x == 0 && g_ms[k].y == 0,
                  "dir %d report %zu: t=+%u wheel=%d pan=%d", i, k, (unsigned)(g_ms[k].t - t0), g_ms[k].wheel, g_ms[k].pan);
    }
    BEGIN("scroll sleeps stall the whole loop: moving while scrolling reports the move every 210 ms only");
    int mr, mc, sr, sc;
    mkey(CKB_MOUSE_MOVE_RIGHT, &mr, &mc); mkey(CKB_MOUSE_SCROLL_DOWN, &sr, &sc);
    E.layer = 2;
    uint32_t t0 = g_now;
    press2(mr, mc, sr, sc);
    run_until(t0 + 430);
    int nx, ny, nw, np;
    count_ms(0, 0xFFFFFFFF, &nx, &ny, &nw, &np);
    CHECK(nx == 3 && nw == 3, "x reports %d, wheel reports %d (both expected 3)", nx, nw);
    release(mr, mc); release(sr, sc);
}

static void test_mouse_clicks(void)
{
    BEGIN("click: button report at once on press, zero report on release; movement carries the button (drag)");
    int lr, lc, rr, rc, mr, mc;
    CHECK(mkey(CKB_MOUSE_CLICK_LEFT, &lr, &lc) && mkey(CKB_MOUSE_CLICK_RIGHT, &rr, &rc) && mkey(CKB_MOUSE_MOVE_RIGHT, &mr, &mc), "keys");
    E.layer = 2;
    uint32_t t0 = g_now;
    press(lr, lc);
    CHECK(g_nms == 1 && g_ms[0].t == t0 && g_ms[0].buttons == 1 && !g_ms[0].x && !g_ms[0].y, "left press report in the press scan");
    run_until(t0 + 300);
    CHECK(g_nms == 1, "holding a click sends nothing more (n=%zu)", g_nms);
    press(mr, mc);                                      // drag
    run_until(g_now + 25);
    CHECK(g_nms >= 3 && g_ms[g_nms - 1].buttons == 1 && g_ms[g_nms - 1].x == 10, "movement must carry buttons=1");
    release(mr, mc);
    release(lr, lc);
    CHECK(g_ms[g_nms - 1].buttons == 0 && g_ms[g_nms - 1].x == 0, "release sends an all-zero report");
    CHECK(g_nrep == 0, "a click must not type");
    // the loop stays alive while a button is down, even idle for > 0.2 s
    reset(); E.layer = 2;
    press(lr, lc); run_until(g_now + 600);
    CHECK(E.mouse.loop_on, "loop must keep running while a button is held");
    release(lr, lc); run_until(g_now + 500);
    CHECK(!E.mouse.loop_on, "loop ends after the button is released and 0.2 s pass");

    BEGIN("right button pressed while left is down REPLACES the state (left is lost); any release sends zero (Pi)");
    reset(); E.layer = 2;
    press(lr, lc); press(rr, rc);
    CHECK(g_nms == 2 && g_ms[0].buttons == 1 && g_ms[1].buttons == 2, "press reports");
    press(mr, mc);                                      // movement now carries ONLY the right button
    run_until(g_now + 12);
    CHECK(g_ms[g_nms - 1].x == 10 && g_ms[g_nms - 1].buttons == 2, "drag after right-over-left carries buttons=2 (got %d)", g_ms[g_nms - 1].buttons);
    release(mr, mc);
    release(rr, rc);
    CHECK(g_ms[g_nms - 1].buttons == 0 && E.mouse.buttons_state == 0, "releasing right clears everything, left included");
    release(lr, lc);
}

static void test_mouse_independent_of_layer_switch_freeze(void)
{
    BEGIN("the mouse keeps moving while SwitchLayer's sleep freezes the key scan (separate thread on the Pi)");
    int r, c;
    mkey(CKB_MOUSE_MOVE_RIGHT, &r, &c);
    E.layer = 2;
    press(r, c);
    run_until(g_now + 20);
    size_t n = g_nms;
    E.frozen = true; E.frozen_until = g_now + 100;
    run_until(g_now + 100);
    CHECK(g_nms - n >= 9, "mouse must keep reporting during the freeze (got %zu in 100 ms)", g_nms - n);
    release(r, c);
}

static void test_mouse_stuck_safety(void)
{
    BEGIN("safety (not in the Pi): mouse key released after a layer change cannot leave the cursor running");
    int r, c;
    mkey(CKB_MOUSE_MOVE_RIGHT, &r, &c);
    E.layer = 2;
    press(r, c);
    run_until(g_now + 30);
    E.layer = 1;                                        // layer changed while the key is held
    release(r, c);                                      // release looks up layer 1 (Pi quirk): not a mouse cell
    size_t n = g_nms;
    run_until(g_now + 300);
    CHECK(g_nms == n && !ckb_mouse_active(&E.mouse), "mouse must stop when no key is down any more (extra %zu)", g_nms - n);

    reset(); E.layer = 2;
    int lr, lc;
    mkey(CKB_MOUSE_CLICK_LEFT, &lr, &lc);
    press(lr, lc);
    E.layer = 1;
    release(lr, lc);
    CHECK(g_ms[g_nms - 1].buttons == 0 && E.mouse.buttons_state == 0, "stuck button must be released");
}

static void test_mouse_stress(void)
{
    BEGIN("stress (mouse keys on layer 2, 20000 random steps): bounded values, everything stops when released");
    int pos[12][2], np = 0;
    for (int i = 0; i < CKB_ROWS; i++)
        for (int j = 0; j < CKB_COLS; j++) {
            int t = ckb_short[1][i][j].type;
            if (t == CKB_ACT_MOUSE || t == CKB_ACT_MOUSE_SPEED) { pos[np][0] = i; pos[np][1] = j; np++; }
        }
    CHECK(np == 12, "expected 12 mouse keys on layer 2, got %d", np);
    int down[12] = { 0 };
    E.layer = 2;
    for (int step = 0; step < 20000; step++) {
        int k = (int)(rnd() % (uint32_t)np);
        if (down[k]) { release(pos[k][0], pos[k][1]); down[k] = 0; } else { press(pos[k][0], pos[k][1]); down[k] = 1; }
        run_until(g_now + 1 + rnd() % 300);
        if (g_nms > 150000) g_nms = 0;
        if (step % 40 == 39) {
            for (int q = 0; q < np; q++) if (down[q]) { release(pos[q][0], pos[q][1]); down[q] = 0; }
            run_until(g_now + 100);
            size_t n = g_nms;
            run_until(g_now + 500);
            CHECK(g_nms == n && !ckb_mouse_active(&E.mouse), "step %d: mouse still active after releasing everything", step);
            CHECK(g_nms == 0 || g_ms[g_nms - 1].buttons == 0, "step %d: button left pressed", step);
            CHECK(!E.mouse.loop_on, "step %d: loop did not end", step);
            g_nms = 0;
        }
    }
    int bad = 0;
    for (size_t i = 0; i < g_nms; i++)
        if (g_ms[i].x < -50 || g_ms[i].x > 50 || g_ms[i].y < -50 || g_ms[i].y > 50 || g_ms[i].wheel < -2 || g_ms[i].wheel > 2 || g_ms[i].pan < -2 || g_ms[i].pan > 2) bad++;
    CHECK(bad == 0, "%d reports with out-of-range values", bad);
}

// ---------------------------------------------------------------------------------------------
// randomized stress
// ---------------------------------------------------------------------------------------------
static uint32_t rng = 12345u;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static int is_plain_typing_pos(int L, int i, int j)
{
    int s = ckb_short[L - 1][i][j].type, l = ckb_long[L - 1][i][j].type;
    int sok = (s == CKB_ACT_KEY || s == CKB_ACT_NONE);
    int lok = (l == CKB_ACT_KEY || l == CKB_ACT_NONE || l == CKB_ACT_MODIFIER || l == CKB_ACT_ONE_HANDED_MOD ||
               l == CKB_ACT_ONE_SHOT_MOD || l == CKB_ACT_FUNCTION || l == CKB_ACT_SPECIAL || l == CKB_ACT_PRINT);
    return sok && lok;
}


static int find_any(int is_long, int type, int arg1, int *layer, int *r, int *c)
{
    for (int L = 1; L <= CKB_MAX_LAYER; L++)
        if (find(L, is_long, type, arg1, r, c)) { *layer = L; return 1; }
    return 0;
}

static int report_has_key(size_t i, uint8_t key)
{
    if (i >= g_nrep) return 0;
    for (int k = 2; k < 8; k++) if (g_rep[i].r[k] == key) return 1;
    return 0;
}

static void test_phase7_print_special(void)
{
    BEGIN("PRINT combos: long press executes generated print sequence");
    int L, r, c;
    CHECK(find_any(1, CKB_ACT_PRINT, CKB_PRINT_LEFT_ARROW, &L, &r, &c), "PRINT_LEFT_ARROW long cell not found");
    if (find_any(1, CKB_ACT_PRINT, CKB_PRINT_LEFT_ARROW, &L, &r, &c)) {
        reset(); E.layer = (uint8_t)L;
        tap_for(r, c, CKB_LONG_PRESS_MS + 2);
        CHECK(g_nrep == 4, "PRINT_LEFT_ARROW should send two taps (4 reports), got %zu", g_nrep);
        CHECK(g_nrep >= 4 && g_rep[0].r[0] == CKB_MOD_LEFT_SHIFT && g_rep[0].r[2] == CKB_KEY_COMMA,
              "left-arrow first stroke should be Shift+Comma");
        CHECK(g_nrep >= 4 && g_rep[2].r[2] == CKB_KEY_EQUAL, "left-arrow second stroke should be Equal");
    }
    CHECK(find_any(1, CKB_ACT_PRINT, CKB_PRINT_RIGHT_ARROW, &L, &r, &c), "PRINT_RIGHT_ARROW long cell not found");
    if (find_any(1, CKB_ACT_PRINT, CKB_PRINT_RIGHT_ARROW, &L, &r, &c)) {
        reset(); E.layer = (uint8_t)L;
        tap_for(r, c, CKB_LONG_PRESS_MS + 2);
        CHECK(g_nrep == 4, "PRINT_RIGHT_ARROW should send two taps (4 reports), got %zu", g_nrep);
        CHECK(g_nrep >= 4 && g_rep[0].r[2] == CKB_KEY_EQUAL, "right-arrow first stroke should be Equal");
        CHECK(g_nrep >= 4 && g_rep[2].r[0] == CKB_MOD_LEFT_SHIFT && g_rep[2].r[2] == CKB_KEY_PERIOD,
              "right-arrow second stroke should be Shift+Period");
    }

    BEGIN("SPECIAL_GRAVE repeats its configured key 3 times on long press");
    CHECK(find_any(1, CKB_ACT_SPECIAL, CKB_SPECIAL_GRAVE, &L, &r, &c), "SPECIAL_GRAVE long cell not found");
    if (find_any(1, CKB_ACT_SPECIAL, CKB_SPECIAL_GRAVE, &L, &r, &c)) {
        reset(); E.layer = (uint8_t)L;
        tap_for(r, c, CKB_LONG_PRESS_MS + 2);
        CHECK(g_nrep == 6, "SPECIAL_GRAVE should send 3 taps (6 reports), got %zu", g_nrep);
        for (size_t i = 0; i < g_nrep; i += 2)
            CHECK(g_rep[i].r[2] == CKB_KEY_GRAVE && rep_is(i + 1, 0, 0, 0), "repeat %zu is not Grave + release", i / 2);
    }

    BEGIN("SPECIAL_TEST is a no-op; SPECIAL_QUIT_KEYBOARD is safely dropped");
    CHECK(find_any(0, CKB_ACT_SPECIAL, CKB_SPECIAL_TEST, &L, &r, &c), "SPECIAL_TEST short cell not found");
    if (find_any(0, CKB_ACT_SPECIAL, CKB_SPECIAL_TEST, &L, &r, &c)) {
        reset(); E.layer = (uint8_t)L; tap_for(r, c, 20);
        CHECK(g_nrep == 0, "SPECIAL_TEST must not emit HID reports");
    }
    CHECK(find_any(0, CKB_ACT_SPECIAL, CKB_SPECIAL_QUIT_KEYBOARD, &L, &r, &c), "SPECIAL_QUIT_KEYBOARD short cell not found");
    if (find_any(0, CKB_ACT_SPECIAL, CKB_SPECIAL_QUIT_KEYBOARD, &L, &r, &c)) {
        reset(); E.layer = (uint8_t)L; tap_for(r, c, 20);
        CHECK(g_nrep == 0 && ckb_engine_layer(&E) == L, "quit special must be safely ignored on ESP32");
    }
}

static void test_fk_valo_macro(void)
{
    BEGIN("FK_VALO macro: timed phases, typing remains usable, final keyboard/mouse state released");
    int L, r, c;
    CHECK(find_any(0, CKB_ACT_FK, CKB_FK_VALO, &L, &r, &c), "FK_VALO short cell not found");
    if (!find_any(0, CKB_ACT_FK, CKB_FK_VALO, &L, &r, &c)) return;
    reset(); E.layer = (uint8_t)L;
    tap_for(r, c, 20);
    uint32_t start = g_now;
    CHECK(E.macro_phase != 0 && E.macro_key == CKB_KEY_A, "macro did not start holding first key");
    CHECK(g_nrep >= 1 && report_has_key(g_nrep - 1, CKB_KEY_A), "first macro key not reported");

    // A normal key tap while the macro key is held must carry both usages.
    E.layer = 1;
    tap_for(0, 0, 20);                              // Q
    CHECK(g_nrep >= 3 && report_has_key(g_nrep - 2, CKB_KEY_A) && report_has_key(g_nrep - 2, CKB_KEY_Q),
          "ordinary typing did not coexist with the held macro key");
    CHECK(report_has_key(g_nrep - 1, CKB_KEY_A), "macro key was released by ordinary typing");

    run_until(start + 1999);
    CHECK(E.macro_key == CKB_KEY_A, "first key ended before 2 seconds");
    run_until(start + 2000);
    CHECK(E.macro_key == 0 && E.macro_phase != 0, "first key did not release at 2 seconds");
    run_until(start + 3000);
    CHECK(g_nms >= 1 && g_ms[g_nms - 1].buttons == 1, "left click did not start after 1 second wait");
    run_until(start + 3300);
    CHECK(g_ms[g_nms - 1].buttons == 0, "left click did not release after 300 ms");
    run_until(start + 4300);
    CHECK(E.macro_key == CKB_KEY_D, "second macro key did not start after click + 1 second");
    run_until(start + 6299);
    CHECK(E.macro_key == CKB_KEY_D, "second macro key ended before 2 seconds");
    run_until(start + 6300);
    CHECK(E.macro_phase == 0 && E.macro_key == 0, "macro did not complete cleanly");
    CHECK(g_ms[g_nms - 1].buttons == 0, "macro left mouse button pressed");
    CHECK(rep_is(g_nrep - 1, 0, 0, 0), "macro left a keyboard key held");
}

static void test_stress_typing(void)
{
    BEGIN("stress (typing keys on layer 1, 30000 random press/release steps): all released => zero report, layer stays 1");
    int pos[40][2], np = 0;
    for (int i = 0; i < CKB_ROWS; i++)
        for (int j = 0; j < CKB_COLS; j++)
            if (is_plain_typing_pos(1, i, j)) { pos[np][0] = i; pos[np][1] = j; np++; }
    CHECK(np > 20, "too few typing positions (%d)", np);
    int down[40] = { 0 };
    int bad_layer = 0;
    for (int step = 0; step < 30000; step++) {
        int k = (int)(rnd() % (uint32_t)np);
        if (down[k]) { release(pos[k][0], pos[k][1]); down[k] = 0; }
        else         { press(pos[k][0], pos[k][1]);   down[k] = 1; }
        run_until(g_now + 1 + rnd() % 450);
        if (ckb_engine_layer(&E) != 1) bad_layer++;
        if (g_nrep > sizeof g_rep / sizeof g_rep[0] - 100) { g_nrep = 0; }   // keep the buffer bounded
        // releasing everything regularly is what makes the final check meaningful
        if (step % 50 == 49) {
            for (int q = 0; q < np; q++) if (down[q]) { release(pos[q][0], pos[q][1]); down[q] = 0; }
            run_until(g_now + 400);
            CHECK(g_nrep == 0 || rep_is(g_nrep - 1, 0, 0, 0), "step %d: stuck key/modifier after releasing everything", step);
            g_nrep = 0;
        }
    }
    CHECK(bad_layer == 0, "layer left 1 %d times", bad_layer);
}

static void test_stress_all_keys(void)
{
    BEGIN("stress (every key, every layer, 40000 steps): layer stays 1..N, reports stay sane, no crash");
    int down[CKB_ROWS * CKB_COLS] = { 0 };
    int stuck_at_end = 0, rounds = 0;
    for (int step = 0; step < 40000; step++) {
        int idx = (int)(rnd() % (CKB_ROWS * CKB_COLS)), r = idx / CKB_COLS, c = idx % CKB_COLS;
        if (down[idx]) { release(r, c); down[idx] = 0; } else { press(r, c); down[idx] = 1; }
        run_until(g_now + 1 + rnd() % 420);
        uint8_t l = ckb_engine_layer(&E);
        CHECK(l >= 1 && l <= CKB_MAX_LAYER, "layer %d out of range", l);
        for (size_t i = (g_nrep > 40 ? g_nrep - 40 : 0); i < g_nrep; i++)
            CHECK(g_rep[i].r[1] == 0, "reserved byte set");
        if (g_nrep > sizeof g_rep / sizeof g_rep[0] - 100) g_nrep = 0;
        if (step % 100 == 99) {                             // let go of everything and see what is left on the wire
            for (int q = 0; q < CKB_ROWS * CKB_COLS; q++) if (down[q]) { release(q / CKB_COLS, q % CKB_COLS); down[q] = 0; }
            run_until(g_now + 500);
            rounds++;
            if (g_nrep && !rep_is(g_nrep - 1, 0, 0, 0)) stuck_at_end++;
            g_nrep = 0;
        }
    }
    printf("      info: %d of %d release-all rounds ended with a non-zero report (known Pi quirks: layer change\n"
           "            while a modifier/key is held; see 'Known deviations')\n", stuck_at_end, rounds);
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "-v")) g_verbose = 1;
    test_short_tap();
    test_long_fires_while_held();
    test_blank_long_swallows_tap();
    test_home_row_modifier();
    test_layer_up_down_and_freeze();
    test_layer_change_goto();
    test_temp_layer();
    test_one_handed();
    test_gaming_layer();
    test_gaming_exit_safety();
    test_function_and_shortcut_cells();
    test_combo_values();
    test_combo_with_held_modifier();
    test_combo_consumes_armed_modifier();
    test_media_keys();
    test_reboot_and_dropped();
    test_transport_mode_keys();
    test_mouse_move_timing();
    test_mouse_directions_and_diagonal();
    test_mouse_speed();
    test_mouse_scroll();
    test_mouse_clicks();
    test_mouse_independent_of_layer_switch_freeze();
    test_mouse_stuck_safety();
    test_mouse_stress();
    test_phase7_print_special();
    test_fk_valo_macro();
    test_stress_typing();
    test_stress_all_keys();
    printf("\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
