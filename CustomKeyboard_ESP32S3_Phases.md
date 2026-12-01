# CustomKeyboard: Pi 5 -> XIAO ESP32-S3 (ESP-IDF) - Context & Phase Plan

Purpose: a self-contained brief so each phase can be built in its own session.
Keep this file in the repo (e.g. `docs/PHASES.md`) and update Section 7 (status) and Section 9 (decisions) at the end of every session.

---

## 0. How to use this file in a new session

1. Paste Sections 1-6 (context) plus the one phase section you are working on.
2. Attach the files that phase lists under "Load".
3. Start with the kickoff prompt at the end of that phase.
4. At the end of the session, update Section 7 (status), add any new decisions to Section 9, and list any newly found facts under "Verified / unverified".

Rules that apply to every phase:
- `layers.py`, `combos.py` and `keyboard_keys.py` stay the single source of truth for key behaviour. C tables are generated from them, never hand-edited.
- Only one module (the engine/HID task) may call `tud_hid_report()`. Everything else sends events to it.
- No blocking `sleep` in the key path. Waits become timers or state machines.
- Every phase ends with a test on real hardware (or an explicit "host-side only" test if no hardware is needed).

---

## 1. Project context

- Original project: https://github.com/saptarshibhosale604/CustomKeyboard (Python, Raspberry Pi 5 as a USB HID gadget plus a Bluetooth HID path).
  - Github\CustomKeyboard
- It is a programmable 4x10 macro keyboard: matrix scan, short/long press per key, layers, one-shot/hold modifiers, combos/shortcuts, media keys, a software mouse (move/scroll/click with speed levels), a gaming layer and a few macros.
- Goal of this port: the same behaviour on a **Seeed XIAO ESP32-S3**, **USB only** (no BLE, no power optimisation), using **ESP-IDF (`idf.py`) in C** with `esp_tinyusb` (TinyUSB).
- Out of scope: Bluetooth, deep sleep, Wi-Fi, the Pi installer/gadget scripts, absolute-mouse mode, `piSystemActions` shutdown.

---

## 2. Hardware & platform facts

| Item | Value | Status |
|---|---|---|
| Phase 0 Resolution | Row/Column Pin Map (Option A: Edge + Underside pads) | **Rows (Outputs):** GPIO 1, 2, 3, 4 (D0-D3)<br>**Columns (Inputs with Pull-Down):** GPIO 5, 6, 43, 44, 7, 8, 9, 39, 40, 41 (D4-D10 + Underside Pads GPIO39-41) |
| USB | the single USB-C is native USB (GPIO19 = D-, GPIO20 = D+); no UART bridge | verified (Espressif docs) |
| Edge GPIOs | **11** (D0-D10) | verified (Seeed wiki) |
| Extra pads | underside pads incl. GPIO39-GPIO42 | verified (esp32.co.uk summary) - check before soldering |
| BOOT button / user LED | GPIO0 / GPIO21 (LED polarity may be inverted) | from Seeed pages - verify |
| D0-D10 -> GPIO map | D0=1, D1=2, D2=3, D3=4, D4=5, D5=6, D6=43, D7=44, D8=7, D9=8, D10=9 | **from memory - verify against Seeed pinout before wiring** |
| Matrix | 4 rows x 10 columns = **14 lines > 11 edge pins** | verified from `main.py` |
| Electrical (Pi) | rows = outputs driven high, columns = inputs with **pull-down**; 0.5 ms settle per row | read from `main.py` |
| Flash/debug | once TinyUSB owns the USB peripheral the USB-Serial/JTAG port disappears; enter download mode manually (BOOT + RESET). Logs go to UART0 (D6/D7) | verified (Espressif docs) |
| IDF / component | `esp_tinyusb` v2.x API (`tinyusb_config_t.descriptor.*`, `TINYUSB_DEFAULT_CONFIG()`); v1.x uses different field names | user's `idf.py --version` still unknown |

---

## 3. Source behaviour spec (what the Pi code does)

Source files read: `main.py`, `Utils/layers.py`, `combos.py`, `piSystemActions.py`, `mouseManager.py`, `HIDKeyboard/*`, `HIDMedia/*`, `HIDMouse/mouse.py`, `HIDTransport/*`.
**Not read:** `mouseCircle.py`, `truetimeFiller*.py`, `Initialization/*`, `Other/`, `Temp/`.

### 3.1 Timing constants (in `main.py`)
- `scanDelay` = 0.01 s (scan loop period), row settle 0.0005 s per row
- `longPressTime` = 0.3 s
- `layerSwitchDelay` = 0.1 s (a blocking sleep today)
- Mouse: default speed 10; speed table 1->2, 2->10, 3->30, 4->50; scroll step 2; scroll delay 0.2 s; loop runs in a thread

### 3.2 Key model
- `layers.py` holds `LAYER_SHORT_MAP` and `LAYER_LONG_MAP`, each layer a 4x10 grid of **string names** (145 distinct names in total). Includes a numpad layer (L4) and a gaming layer (L6, `L6_SHORT_GAME_01`).
- Names are dispatched **by prefix** in `main.py`:
  `MOUSE_`, `FUNCTION_`, `ACTION_`, `LAYER_`, `SPECIAL_`, `ONE_SHOT_MODIFIER_`, `PRINT_`, `ONE_HANDED_`, `SHORTCUT_`, `FK_`, `MEDIA_`; anything else = plain keyboard key via `keyMap["KEY_" + name]`.
- `keyMap` is built from all globals starting with `KEY_` after `from keyboard_keys import *` and `media_keys import *`.
- Modifiers (`KEY_LEFT_CTRL = 0x01` ...) are **bit masks** for the modifier byte; other `KEY_*` values are HID usage IDs.
- `activeModifiers` is kept as state; a short press on release sends `send_key(activeModifiers, keycode)`.
- `FUNCTION_COMBOS` (in `combos.py`) maps `FUNCTION_*` names to modifier+key combos.
- `FK_VALO` is a macro containing multi-second sleeps; `FUNCTION_PRINT_SSH_CMD` types a string built from the Pi's socket info (drop).
- `ACTION_REBOOT` / `ACTION_SHUTDOWN` in `piSystemActions.py` (ESP: `esp_restart()` / drop).

> **Phase 4 must re-read `main.py` and write the exact press/long-press/one-shot/hold semantics into this section as a spec before coding** (e.g. does a long press fire at the 0.3 s threshold or on release; how layer-hold returns). That detail is not recorded here.

### 3.3 Report formats (identical on ESP32; TinyUSB adds the Report ID)
| Channel | Report ID | Bytes | Layout |
|---|---|---|---|
| Keyboard | 1 | 8 | `[mods][0][k1..k6]` (+ 1-byte LED output report) |
| Mouse | 2 | 5 | `[buttons][x][y][wheel][pan]` |
| Media | 3 | 2 | 16-bit bit mask (8 usages used, see `media_keys.py`) |

Source of the descriptor: `REPORT_DESCRIPTOR` in `Utils/HIDTransport/bluetooth.py` (verified: 169 bytes, balanced).

---

## 4. Target architecture

```
matrix.c  --(key_event_t queue)-->  engine.c  --(hid_send)-->  hid_transport.c  -->  TinyUSB
                                      |  uses
                         keymap_generated.h (from layers.py/combos.py)
                         mouse.c (state machine, ticked by engine)
                         actions.c (restart, media, macros)
```

- `key_event_t { uint8_t row, col; bool pressed; uint32_t t_ms; }`
- Matrix task scans every ~1-2 ms with per-key debounce (not a blocking 10 ms delay).
- Engine task owns all key state, timers (long press, layer switch delay, mouse repeat) and is the only caller of `hid_send`.
- Macros run as sequences of timed steps (no sleeping in the engine task).
- Generated header holds: layer tables as enum/struct `{type, arg1, arg2}` instead of strings, plus key code tables.

Target repo layout:
```
ckb/
  main/ main.c usb_descriptors.c hid_transport.c matrix.[ch] engine.[ch]
        mouse.[ch] actions.[ch] keymap_generated.h hid_report_desc.h
  tools/ gen_report_desc.py gen_keymap.py
  reference/ (copy of original Utils/, main.py - generator input, never edited)
  docs/ PHASES.md
```

---

## 5. Known defects in the source (fix during the port)

1. `BRIGHTNESS_UP`, `BRIGHTNESS_DOWN` (layer 3): not in `keyboard_keys.py` (commented out) and not in the media descriptor -> `KeyError` on the Pi. Either add Consumer usages (Brightness Inc/Dec) to the descriptor or remove the keys.
2. `FUNCTION_CLOSE` (layer 5): not in `FUNCTION_COMBOS` -> `KeyError`.
3. `L4_SHORT` rows 0-2 have 9 entries instead of 10 -> `IndexError` on column 9.
4. Report descriptor has 6-key rollover; the gaming layer may want NKRO (Phase 8).

The generator (Phase 3) must fail the build on 1-3 instead of silently producing a table.

---

## 6. Verified / unverified log

Verified: items marked "verified" in Section 2; descriptor sizes 8/5/2; the 3 key-name defects and the 9-entry rows (run against the real `layers.py`); step 1 C files compile against current TinyUSB master headers with stubbed ESP headers.
Unverified: step 1 has **not** been built with real ESP-IDF or run on the board; `esp_tinyusb` calls are written from the v2 docs; D0-D10 GPIO map; LED polarity.

---

## 7. Status board

| Phase | Title | Status |
|---|---|---|
| 0 | Decisions & hardware | **COMPLETED** (Option A selected: Edge pins D0-D10 + underside pads GPIO39-42 for 14 matrix lines) |
| 1 | USB HID bring-up (BOOT button types `a`) | **VERIFIED & WORKING** (ESP-IDF v5.1, on-device test confirmed XIAO ESP32-S3 types 'a' on BOOT press; fixed TinyUSB suspend callback Kconfig guards and `ESP_ERR_INVALID_STATE` compatibility) |
| 2 | Matrix scanner | **BUILT & COMPILED** (matrix.c/h with 4x10 scan, 2 ms period, 5 ms debounce, FreeRTOS queue; test consumer in main.c sends test keycodes per key position) |
| 3 | Keymap generator + validation | not started (can run in parallel with 2, no hardware needed) |
| 4 | Core engine: typing, long press, modifiers, layers | not started |
| 5 | Media, function combos, system actions | not started |
| 6 | Mouse | not started |
| 7 | Gaming layer, macros, special keys | not started |
| 8 | Hardening & polish | not started |

---

## 8. Phases

### Phase 0 - Decisions & hardware (blocking, no code)
**Goal:** settle what Phases 2+ depend on.
**Decide:**
- **Pin strategy for 14 lines on an 11-pin board.** Options:
  - A. Back pads GPIO39-42 (11 + 4 = 15 lines). No extra parts, fiddly soldering.
  - B. I2C GPIO expander (e.g. MCP23017 on D4/D5) for the 10 columns. It only has pull-ups, so read columns active-low and drive rows low (diode direction flips). `matrix.c` must hide this behind an `ACTIVE_HIGH` option.
  - C. Bigger board variant (check its pin count).
- Which GPIOs go to rows/columns (avoid GPIO3 strapping pin if possible, GPIO0 is BOOT).
- `idf.py --version` and the resolved `esp_tinyusb` version.
**Deliverable:** a pin table appended to Section 2, and the decisions logged below.
**Kickoff prompt:** "Phase 0 of the CustomKeyboard port. Help me choose between pin options A/B/C for a 4x10 matrix on a XIAO ESP32-S3 and produce the final row/column pin table."

### Phase 1 - USB HID bring-up
**State:** **COMPLETED & VERIFIED ON HARDWARE**
**Load:** the step 1 zip/files.
**Tasks:** build, flash, confirm BOOT button types `a`; fix compile errors from esp_tinyusb version differences.
**Acceptance:** `a` appears in a text editor when pressing BOOT on the XIAO ESP32-S3. ✅ **Passed on real hardware.**
**Notes & Fixes Applied:** 
- Guarded `TINYUSB_EVENT_SUSPENDED` and `TINYUSB_EVENT_RESUMED` callbacks with `#ifdef CONFIG_TINYUSB_SUSPEND_CALLBACK` / `#ifdef CONFIG_TINYUSB_RESUME_CALLBACK` for ESP-IDF v5.1 Kconfig compatibility.
- Replaced `ESP_ERR_NOT_ALLOWED` with `ESP_ERR_INVALID_STATE` in `espressif__esp_tinyusb/tinyusb.c` for compatibility with ESP-IDF v5.1 `esp_err.h`.
- Successfully built, flashed, and verified on XIAO ESP32-S3.

### Phase 2 - Matrix scanner
**Goal:** reliable debounced press/release events for all 40 keys.
**Load:** `main.py` (scan function and pin lists), the Phase 0 pin table, step 1 project.
**Tasks:**
1. `matrix.c/h`: configure row outputs and column inputs per the Phase 0 decision; hide polarity/expander behind a small driver interface (`matrix_read_row()`).
2. Scan task every 1-2 ms, per-key debounce (~5 ms), output `key_event_t` to a FreeRTOS queue.
3. Temporary debug consumer in `main.c`: log `(row,col,pressed)` and type a fixed letter per key.
**Acceptance:** each of the 40 positions produces exactly one press and one release event; no ghost events when pressing 3 keys at once (diodes present) ; scan period measured and logged; works with USB attached and idle.
**Pitfalls:** diode direction; expander I2C speed (400 kHz, read both ports in one transfer); GPIO3 strapping; floating columns without pulls.
**Kickoff prompt:** "Phase 2: implement matrix.c for my pin table [paste] with debounce and an event queue; polarity is [active-high pull-down | active-low pull-up]."

**Status: ✅ BUILT & COMPILED**
- `matrix.h` / `matrix.c` created with 4x10 scan (rows: GPIO 1-4/D0-D3, cols: GPIO 5,6,43,44,7,8,9,39,40,41)
- Scan period: 2 ms, Debounce: 5 ms, FreeRTOS queue depth 20
- Test consumer in `main.c` logs events and sends test HID keycodes (different modifiers per row)
- Build successful: `custom_keyboard.bin` 0x3a0f0 bytes (77% free)
- **Next:** Flash and verify on hardware with physical matrix

### Phase 3 - Keymap generator + validation (no hardware)
**Goal:** turn the Python key data into C tables and catch data bugs at build time.
**Load:** `reference/Utils/layers.py`, `combos.py`, `HIDKeyboard/keyboard_keys.py`, `HIDMedia/media_keys.py`, the dispatch-prefix list (Section 3.2).
**Tasks:**
1. `tools/gen_keymap.py` imports the reference modules and emits `keymap_generated.h`: key code tables, layer tables (short/long) of `{action_type, arg1, arg2}`, combo table.
2. Validation (fail the build): grid is 4x10 on every layer; every name resolves; no `KeyError`-style gaps (Section 5 items 1-3).
3. Decide and implement fixes for the 3 defects (document the choice).
4. Host-side test: a small C or Python check that every layer/cell round-trips to the original name.
**Acceptance:** generator output compiles; running it on the current files **reports exactly the known defects**; after fixes it passes clean.
**Pitfalls:** `keyMap` is built from `globals()` (replace with an explicit dict); modifier masks vs usage IDs must stay distinct types.
**Kickoff prompt:** "Phase 3: write tools/gen_keymap.py that converts layers.py/combos.py/keyboard_keys.py to a C header and validates it; here are the files [attach]."

### Phase 4 - Core engine: typing, long press, modifiers, layers
**Goal:** the base typing experience matches the Pi.
**Load:** `main.py` (press/release handlers, layer handling, modifier state), `keymap_generated.h`, `matrix.h`.
**Tasks:**
1. First write the exact semantics into Section 3.2 (long-press trigger point, hold modifiers/home-row mods, one-shot modifiers, layer hold/return, `layerSwitchDelay`).
2. `engine.c`: event consumer, per-key state, timers (use `esp_timer` or a tick in the engine loop), keyboard report builder with up to 6 keys.
3. Cover: plain keys, short vs long (0.3 s), modifier state, `LAYER_*` switching, one-shot modifiers.
**Acceptance:** typing a paragraph is clean; short/long distinction matches the Pi on a list of 10 chosen keys; layers switch and return correctly; no stuck keys after releasing in any order; unplug/replug leaves no stuck state.
**Pitfalls:** key-up for a key pressed on a different layer must release the original code (store the resolved action at press time); sending release when the endpoint is busy (queue, don't drop).
**Kickoff prompt:** "Phase 4: implement engine.c with short/long press, modifiers and layers from this main.py [attach]; first summarise the exact semantics for me to confirm."

### Phase 5 - Media, function combos, system actions
**Goal:** everything that isn't a plain key or the mouse.
**Load:** `combos.py`, `media_keys.py`, `piSystemActions.py`, `keymap_generated.h`, `engine.c`.
**Tasks:** media reports (ID 3), `FUNCTION_*` combos, `SHORTCUT_*`, `ACTION_REBOOT` -> `esp_restart()`, drop shutdown and SSH-print, brightness usages if kept (descriptor change: regenerate `hid_report_desc.h`, change `idProduct`).
**Acceptance:** play/pause, volume, mute, next/prev work in a media player; each function combo produces the expected shortcut; reboot key restarts the board and it re-enumerates.
**Kickoff prompt:** "Phase 5: add media, FUNCTION_COMBOS and system actions to the engine; files attached."

### Phase 6 - Mouse
**Goal:** `mouseManager.py` behaviour without threads.
**Load:** `mouseManager.py`, `HIDMouse/mouse.py`, mouse entries in `layers.py`, `engine.c`.
**Tasks:** `mouse.c` state machine ticked by the engine (direction flags, buttons, scroll with 0.2 s repeat, speed levels 1-4 = 2/10/30/50, default 10); remove `termios`/`threading`/`select`; 5-byte reports on channel 2 with rate limiting to what the endpoint can take.
**Acceptance:** smooth movement in all directions at each speed, diagonal combos, click/drag, vertical and horizontal scroll, no drift after releasing keys.
**Pitfalls:** int8 clamp for x/y; send only when state changed or movement is non-zero; release all buttons on layer change or disconnect.
**Kickoff prompt:** "Phase 6: port mouseManager.py to a polled C state machine; files attached."

### Phase 7 - Gaming layer, macros, special keys
**Goal:** the remaining behaviours (`L6` gaming, `FK_VALO`, `SPECIAL_*`, `ONE_HANDED_*`, `PRINT_*`).
**Load:** `main.py` (those handlers incl. `GetActiveKey`), `layers.py`, `engine.c`.
**Tasks:** gaming-layer direct key mapping (no long-press delay, so it feels instant); macro engine as a list of `{action, delay_ms}` steps run by a timer (no blocking sleeps); `SPECIAL_TEST`; decide per key whether to keep, change or drop.
**Acceptance:** gaming layer has no added latency versus plain keys (measure press->report); macros run without freezing typing on other keys; a macro cannot leave keys stuck.
**Kickoff prompt:** "Phase 7: port the gaming layer and macros; list each special/macro key found in main.py first so I can say keep/drop."

### Phase 8 - Hardening & polish
- NKRO option for the gaming layer (needs a descriptor change).
- Optional TinyUSB CDC interface for logs (adds IAD + second interface; update descriptor and config).
- Watchdog, queue overflow handling, stuck-key safety on USB suspend/detach (`TINYUSB_EVENT_*`).
- Stress test (long typing, rapid layer switching), latency measurement, final README.
- Optional: remote wakeup, LED from host lock state (`tud_hid_set_report_cb`).
**Kickoff prompt:** "Phase 8: review the whole project for stuck keys, queue overflow and suspend/resume handling; here is the code [attach]."

---

## 9. Decision log (append, don't rewrite)

| D6 | Phase 1 compiled and verified on XIAO ESP32-S3 (ESP-IDF v5.1) | 2026-11-30 | Fixed TinyUSB callback Kconfig guards and replaced `ESP_ERR_NOT_ALLOWED` with `ESP_ERR_INVALID_STATE`; on-device test confirmed BOOT button successfully types `a` |
| D7 | Phase 0 locked: Option A selected (Edge pins D0-D10 + Underside pads GPIO39-42) | 2026-11-30 | 15 total available GPIOs assigned for 4 rows and 10 columns |
|---|---|---|---|
| D1 | ESP-IDF C + esp_tinyusb (not CircuitPython) | 2026-11-30 | user already has ESP-IDF set up |
| D2 | USB only; no BLE/power work | 2026-11-30 | user request |
| D3 | One composite HID interface with report IDs 1/2/3, descriptor reused from `bluetooth.py` | 2026-11-30 | already mirrors the Pi layouts |
| D4 | `layers.py` etc. remain source of truth; C generated by script | 2026-11-30 | avoids retyping 145 names, enables validation |
| D5 | Pin strategy: Option A (Edge pins D0-D10 + Underside pads GPIO39-42 for 14 matrix lines) | 2026-11-30 | Provides 15 available GPIOs for 4 rows + 10 columns without requiring external ICs |

## 10. Open questions
- Pin strategy (Phase 0, blocks Phase 2).
- Resolved `esp_tinyusb` version (blocks nothing if v2).
- Keep or drop: brightness keys, `FUNCTION_CLOSE`, `FK_VALO`, `SPECIAL_*`, `ONE_HANDED_*`, `PRINT_*`.
- Do you need keyboard boot-protocol (BIOS/bootloader use)? The composite single-interface descriptor does not support it; would need a separate keyboard interface.

## 11. End-of-session checklist
- [ ] Code builds with `idf.py build`
- [ ] Phase acceptance tests run, results noted
- [ ] Status board updated
- [ ] New facts moved into "Verified / unverified"
- [ ] New decisions appended to the decision log
- [ ] Zip/commit of the project state saved
