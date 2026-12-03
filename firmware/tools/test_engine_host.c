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
    ckb_out_t o = { .kbd = out_kbd, .log = out_log, .ctx = NULL };
    ckb_engine_init(&E, &o);
    g_nrep = 0;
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
    test_stress_typing();
    test_stress_all_keys();
    printf("\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
