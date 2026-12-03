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
| Phase 0 Resolution | Row/Column Pin Map (Option A: Edge + Underside pads) | **Rows (Outputs):** GPIO 1, 2, 3, 4 (D0-D3)<br>**Columns (Inputs with Pull-Down):** GPIO 5, 42, 43, 44, 7, 8, 9, 39, 40, 41 (D4, Underside Pad GPIO42, D6-D10 + Underside Pads GPIO39-41) |
| USB | the single USB-C is native USB (GPIO19 = D-, GPIO20 = D+); no UART bridge | verified (Espressif docs) |
| Edge GPIOs | **11** (D0-D10) | verified (Seeed wiki) |
| Extra pads | underside pads incl. GPIO39-GPIO42 | verified (esp32.co.uk summary) - check before soldering |
| BOOT button / user LED | GPIO0 / GPIO21 (LED polarity may be inverted) | from Seeed pages - verify |
| D0-D10 -> GPIO map | D0=1, D1=2, D2=3, D3=4, D4=5, D5=6, D6=43, D7=44, D8=7, D9=8, D10=9 | **from memory - verify against Seeed pinout before wiring** |
| **Actual Column Pin Map (Phase 2 verified)** | **Col 0:** GPIO 5 (D4)<br>**Col 1:** GPIO 42 (Underside pad - GPIO 6/D5 not working)<br>**Col 2:** GPIO 43 (D6)<br>**Col 3:** GPIO 44 (D7)<br>**Col 4:** GPIO 7 (D8)<br>**Col 5:** GPIO 8 (D9)<br>**Col 6:** GPIO 9 (D10)<br>**Col 7:** GPIO 39 (Underside pad)<br>**Col 8:** GPIO 40 (Underside pad)<br>**Col 9:** GPIO 41 (Underside pad) | **Verified on hardware 2026-12-01** |
| Matrix | 4 rows x 10 columns = **14 lines > 11 edge pins** | verified from `main.py` |
| Electrical (Pi) | rows = outputs driven high, columns = inputs with **pull-down**; 0.5 ms settle per row | read from `main.py` |
| Flash/debug | once TinyUSB owns the USB peripheral the USB-Serial/JTAG port disappears; enter download mode manually (BOOT + RESET). **UART0 (GPIO43/44 = D6/D7) is NOT available for logs: those pins are matrix columns 2 and 3.** Logs are read from a separate no-USB debug build (see Phase 2 notes) | verified (Espressif docs; debug build verified on hardware, D10) |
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

#### 3.2.1 Exact press / hold / release semantics (read from `main.py`, Phase 4; implemented in `engine_core.c`)
- **Loop (`MainLoop`)**: every iteration `now` = set of keys down. In the normal layers (`1 <= layer < gamingLayerNumber`, or `layerChangeLayerNumber`): `Press` for keys in `now - pressed`, then `Hold` for every key in `now`, then `Release` for keys in `pressed - now`, then `pressed = now`, then sleep 10 ms. The handlers get the layer that is `currentLayer` **at call time**. In the gaming layer `UpdateKeyboardGamingLayer` runs instead and `pressed` is NOT updated (it goes stale).
- **Press**: records `pressTime`, clears the key from `longSent`. `MOUSE_*` short names start the mouse action here.
- **Hold** (called every iteration while the key is down): returns if the key is in `longSent` or its short name is `MOUSE_*` (those never get a long action). Once `time - pressTime >= 0.3 s` the **long** cell fires **once, while the key is still held** (not on release):
  - plain key: `send_key(activeModifiers, key)`; if `oneHandedMode` then `activeModifiers = 0`, `oneHandedMode = False`. No auto-repeat.
  - modifier name (home-row mods): `activeModifiers |= mask`, `hold_key(activeModifiers)` (modifier-only report), `isModifierHold = True`.
  - `ONE_HANDED_x`: `oneHandedMode = True`, `activeModifiers |= mask`, nothing sent (armed for the next plain key). `ONE_SHOT_MODIFIER_x`: `activeModifiers |= mask`, `send_key(activeModifiers, 0)`, `activeModifiers = 0`.
  - `LAYER_CHANGE_*`: `SwitchLayer(layer = n)`. `LAYER_TEMP_LAYER_UP_01`: `fallBackLayerNumber = currentLayer`, `tempLayerUp = True`, go to `tempChangeLayerNumber` (5); `_02` sets no fallback; both active together -> `layerChangeLayerNumber` and the flags reset.
  - `FUNCTION_*`, `PRINT_*`, `SPECIAL_* REPEAT` (combos): send the taps, then `activeModifiers = 0`. `ACTION_REBOOT/SHUTDOWN`: act on the Pi, `activeModifiers` untouched.
  - Every branch above adds the key to `longSent`, **including an empty long cell** (so holding a key past 0.3 s whose long cell is blank sends nothing at all, neither long nor short). The only exception: `LAYER_UP` / `LAYER_DOWN` in a long cell do not add to `longSent` and therefore repeat on every iteration (no such cell exists today).
- **Release**: if the key is in `longSent`: (1) if `tempLayerUp` (set by *any* earlier key): go back to `fallBackLayerNumber`, reset it to 1, clear the temp flags; (2) if `isModifierHold` and the long cell **of the layer at call time** is a modifier: `release_keys()` (all-zero report), `activeModifiers = 0`, `isModifierHold = False`; then nothing else. Otherwise the **short** cell fires **on release**: empty -> nothing; `LAYER_UP/DOWN` -> `SwitchLayer(+-1)`; `LAYER_CHANGE_*`; `FUNCTION_*`, `SHORTCUT_*`, `SPECIAL_*` (CAPSLOCK combo: tap then `SwitchLayer(-1)`), `MEDIA_*`, `FK_*`; plain key: `send_key(activeModifiers, key)` then the same `oneHandedMode` reset. A tap is therefore emitted in **release order**.
- **Media / actions**: `MEDIA_*` (short only, never in hold): `Media.send_key(mask)` = consumer report (Report ID 3, 2 bytes little endian, bit N = usage N of the descriptor) immediately followed by an all-zero one; `activeModifiers` is not involved. `FUNCTION_*` / `SHORTCUT_*`: the first tap carries `activeModifiers` (FUNCTION: `|=` the combo modifier; SHORTCUT: `current_modifiers = activeModifiers`), the following taps only their own modifiers, afterwards `activeModifiers = 0` (this also drops a modifier held by a home-row hold) and `oneHandedMode` is NOT reset. `ACTION_REBOOT` (hold only): reboot the Pi; `ACTION_SHUTDOWN` and `FUNCTION_PRINT_SSH_CMD` act on the Pi only.
- **Mouse** (`mouseManager.py`; `MOUSE_*` live in short cells only, hold skips them and they never enter `longSent`): press -> `MouseSpeed(n)` for `MOUSE_SPEED_n`, else `Main(action, True)`; release -> `MouseSpeed(0)` / `Main(action, False)`. `Main` starts the movement thread when it is not running. **Clicks** are sent from `Main` at once (left = buttons `0x01`, right = `0x02`, `buttons_state` is REPLACED, release = all-zero report, so right pressed over left drops the left). **The loop** (own thread, so SwitchLayer's sleep does not stop it) per iteration, in this order: left, right, down, up (one report each: a diagonal is two reports, X then Y), then scroll_down, scroll_up, scroll_left, scroll_right (`wheel`/`pan` = -2/+2) with a **0.2 s sleep after every scroll step**; then a 10 ms sleep. Movement and scroll reports carry `buttons_state` (drag). The loop ends 0.2 s after the last action unless a button is held. Steps: `MouseSpeed` 0 -> 10, 1 -> 2, 2 -> 10, 3 -> 30, 4 -> 50 counts per report; releasing a speed key resets to the default 10, not to the previous speed. Report = `[buttons][x][y][wheel][pan]`, signed bytes, Report ID 2. After every mouse key press/release `main.py` also sleeps 10 ms.
- **`SwitchLayer(delta, layer)`**: `layer != 0` -> `currentLayer = clamp(1..maxLayer, layer)`, else `clamp(currentLayer + delta)`; then **`sleep(layerSwitchDelay = 0.1 s)`** (the whole loop, including scanning, stops).
- **HID reports**: `send_key(mods, key)` = one report `[mods, 0, key, 0...]` immediately followed by an all-zero report; `hold_key(mods, *keys)` = one report; `release_keys()` = all-zero report. No gap between the two reports of a `send_key`.
- **Gaming layer** (`UpdateKeyboardGamingLayer`, short map only, no tap/hold): per scan, in row-major order, a pressed `LAYER_UP/DOWN` calls `SwitchLayer(+-1)` and returns (the rest of the scan is skipped); other keys are collected (first 6) and sent with `hold_key(0, *keys)`, or `release_keys()` when none. A blank cell pressed raises `KeyError` on the Pi.

### 3.2.2 Phase 7 behaviours (implemented in `engine_core.c`)
- **Gaming layer L6:** uses `L6_SHORT_GAME_01` directly; no tap/hold timing. Every scan gathers currently held key usages in row-major order, capped at 6 (the descriptor remains 6KRO). `LAYER_UP/DOWN` are handled immediately and skip the rest of that scan. HID reports are emitted only when the held-key report changes; leaving gaming sends a zero report.
- **`FK_VALO` (short cell, fires on release):** asynchronous sequence matching `Fk_valo()` without blocking the engine: hold usage `0x04` (`A`) for 2000 ms; wait 1000 ms; left mouse click for 300 ms; wait 1000 ms; hold usage `0x07` (`D`) for 2000 ms; release. A second macro request while it is active is ignored. The macro-held key is merged into normal keyboard reports so typing on other keys can continue while it is held. The macro timer continues through layer-switch scan freezes.
- **`PRINT_LEFT_ARROW` / `PRINT_RIGHT_ARROW` (long cells):** execute the generated print-combo steps using the existing combo sender; the key is marked long-sent, so release does not also tap.
- **`SPECIAL_GRAVE` (long cell):** sends its generated repeat feature (three Grave taps). `SPECIAL_TEST` only logs. `SPECIAL_CAPSLOCK`, if placed in a keymap, taps CapsLock then switches down one layer as the Pi handler does. `SPECIAL_QUIT_KEYBOARD` is a safe no-op on ESP32 (there is no process to `sys.exit`).
- **`ONE_HANDED_*`:** already implemented in Phase 4; Phase 7 regression tests retain its existing arm/consume behaviour.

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

**Phase 3 resolution (2026-12-02):** 1-3 are fixed in the Pi source files (D13-D16) and the generator now fails on them. Newly found while writing the generator (none fatal, reported as warnings): (a) the gaming layer has 4 blank cells and the Pi raises `KeyError` if one is pressed (`keyMap['KEY_']`) - the engine must treat blanks as no-ops; (b) `LAYER_CHANGE_8` / `_9` (layer 7) point past `maxLayer = 7` and are clamped to 7 by `SwitchLayer`; (c) `SPECIAL_CAPSLOCK` is named `CHANGE_TO_LAYER_01` but the Pi code does `SwitchLayer(-1)` (one layer down), and it is only handled on tap; (d) a hold on a `MOUSE_*` key is ignored, so a long cell under a mouse key is dead.

---

## 6. Verified / unverified log

Verified: items marked "verified" in Section 2; descriptor sizes 8/5/2; the 3 key-name defects and the 9-entry rows (run against the real `layers.py`); step 1 C files compile against current TinyUSB master headers with stubbed ESP headers.
Verified (Phase 2, user-reported on hardware, 2026-12-01): the matrix scanner works on the physical keyboard in the no-USB debug build (events seen via `idf.py monitor`). Built with ESP-IDF v5.1 (`custom_keyboard.bin` 0x2f9d0 bytes, 81% free). Debounce logic also checked on a host-side simulation (1 press + 1 release per clean press, with contact bounce).
Verified (Phase 3, host-side only, 2026-12-02): `tools/gen_keymap.py` run on the ORIGINAL Pi files reports exactly the 3 known defect classes (6 findings: `BRIGHTNESS_UP`, `BRIGHTNESS_DOWN`, `FUNCTION_CLOSE`, 3 short L4 rows) and nothing else as an error; on the fixed files it passes clean (7 layers, 560 cells, 83 usages, 8 function / 4 shortcut / 2 print / 4 special combos, 7 warnings). `tools/test_gen_keymap.py`: 19 tests pass - every one of the 560 cells round-trips from the emitted header back to its original name, combo tables match an independent reimplementation of the Pi algorithm, the three defects re-injected give exactly the expected findings, ~30 negative cases, CLI exit codes, and the header compiles with host `gcc -std=c11 -Wall -Wextra -Werror` (with and without `CKB_KEYMAP_WITH_NAMES`). The CMake hook was tested in a stub project (good data, bad data -> fatal, missing reference -> warning, option off).
(At that point still NOT verified, resolved by the hardware run below: the CMake hook under the real ESP-IDF, and the xtensa compile.)
Verified (Phase 3 + Phase 2 HID typing, user-reported on hardware, 2026-12-02): both the debug build and the HID build compile with the real xtensa toolchain and ESP-IDF v5.1.2 with `keymap_generated.h` included; the CMake hook runs and validates at configure time (`keymap: keymap_generated.h generated and validated`); the debug-build log shows the correct layer-1 names for (0,0) `Q`/`1`, (1,0) `A`/`LEFT_GUI`, (2,0) `Z`/`FUNCTION_UNDO`. Scan period 2.00 ms avg over 2500 scans. In the HID build (still the Phase 2 test code, before the engine) pressing Q, A, Z one by one typed `aK^U` (`idf.py -p COM3 build flash`; also confirmed with an online key tester). That is what the Phase 2 test table does:
* `Q` (row 0, col 0) types usage `0x04`, which is `a`.
* `A` (row 1, col 0) types `0x0E` with Left Shift, which is `Shift+K`.
* `Z` (row 2, col 0) types `0x18` with Left Ctrl, which is `Ctrl+U`.
This verifies the Phase 2 HID typing path for those 3 positions. The Phase 2 test table and BOOT-button test were replaced by the engine in Phase 4.
Verified (Phase 4, host-side only, 2026-12-02): `engine_core.c` (the pure state machine, no ESP includes) is exercised by `tools/test_engine_host.c` (`python tools/test_engine.py`): ~711k checks, 0 failed, under AddressSanitizer + UBSan: short tap on release (press report + zero report), long press fires once at 300 ms while held and the release sends nothing, a blank long cell swallows the tap, home-row modifier (hold report, tap carries the modifier, zero report on release), `LAYER_UP/DOWN` + clamps, `LAYER_CHANGE_n` incl. the `LAYER_CHANGE_8/9` clamp and the BASE/GAMING/LAYER aliases, the 100 ms scan freeze, temp layer (go and return), `ONE_HANDED` (armed, consumed by the next key), gaming layer (row-major, max 6 keys, report only on change, zero report when leaving), plus two randomized stress runs (30k + 40k steps). 8 deliberate mutations of the engine (long press time, missing `longSent`, no freeze, temp layer never returns, modifier release, 6-key cap, report order, one-handed not consumed) are all caught by the tests. `engine.c`, `main.c`, `hid_transport.c` pass a syntax/warning check with host gcc (`-Werror=all`, IDF-like flags) against stubbed ESP headers, HID and debug variants.
Verified (Phase 4, on hardware, user-reported 2026-12-03): the real ESP-IDF build of the engine files, typing with the engine on the host, and every item of the Phase 4 hardware acceptance checklist ("working perfect"). Not recorded individually: measured numbers (no latency measurement was requested).
Verified (Phase 5, host-side only, 2026-12-03): the same host test (`python tools/test_engine.py`, ~777k checks, 0 failed, ASan/UBSan) now also runs every `FUNCTION` cell (tap and hold, 17 combo cells in all) and every `SHORTCUT` cell of the real keymap against the generated combo tables, the known values (UNDO = Ctrl+Z, ENTER = Shift+Enter, CLOSE = Ctrl+W, WINDOW_TO_UP = Ctrl+Shift+Tab, WINDOW_TO_LEFT = Win+Ctrl+Left), a combo while a home-row modifier is held (GUI|CTRL+Z, then `activeModifiers = 0`), a combo consuming an armed `ONE_HANDED` modifier, all 6 `MEDIA` cells (consumer report with the right bit, then a zero report, nothing on the keyboard channel), `ACTION_REBOOT` (once, at 300 ms, release sends nothing), no quick tap on any key of any layer reboots, and the two dropped Pi-only entries do nothing. 9 deliberate mutations of the Phase 5 logic (combo ignoring held modifiers, `activeModifiers` not cleared, media bit index instead of mask, no media release, reboot never called, long FUNCTION not swallowing the tap, SHORTCUT using the FUNCTION table, dropped entry rebooting, a tap rebooting) are all caught. `tools/test_gen_keymap.py` gained a check that the bit order of the media report in `hid_report_desc.h` equals the usages documented in `media_keys.py` (20 tests pass; it fails when two usages are swapped). `engine.c` compiles with host gcc (`-Werror=all`, stubbed ESP headers) in the HID and debug variants.
Verified (Phase 5, on hardware, user-reported 2026-12-03): the real ESP-IDF build of the Phase 5 files and every item of the Phase 5 hardware acceptance checklist ("everything is working correct"): media keys, function and shortcut combos, hold-modifier combo, reboot. Not recorded individually: how `MEDIA_PLAY` (usage 0xB0) behaves in a specific player.
Verified (Phase 6, host-side, 2026-12-03): `mouse_core.c` (no ESP includes) driven through the engine by `python tools/test_engine.py` (~795k checks, 0 failed, ASan/UBSan): one 10-count report every 10 ms starting 1 ms after the press and no reports after release; the loop ends 0.2 s later and restarts immediately; signs of all 4 directions; a diagonal is two reports (X then Y) in one pass; speed keys 1 and 4 (2 and 50), release goes back to the default 10 (not to the previous speed), last speed key wins; scroll `wheel`/`pan` of +-2 every 210 ms in all 4 directions; scrolling while moving stalls the move to every 210 ms (the Pi's sleep); left/right click reports at once on press and an all-zero report on release; drag (movement carries the button); right pressed over left replaces the state and movement then carries only the right button; the loop keeps running while a button is held; the mouse keeps reporting while the key scan is frozen by a layer switch; a mouse key never types; the stuck-cursor safety (layer changed while a mouse or click key is held); randomized stress (20k steps: values bounded, everything stops, no button left down). 12 deliberate mutations (speed table, scroll sign, buttons dropped from movement, speed release, loop delay, scroll delay, safety, mouse tick stalling with the freeze, OR instead of replace, loop never ending, merged diagonal, mouse key typing) are all caught. `engine.c` + `mouse_core.c` compile with host gcc (`-Werror=all`, stubbed ESP headers), HID and debug variants (this run caught an `-Werror=enum-compare` problem that would have broken the real build).
Verified (Phase 6, on hardware, user-reported 2026-12-03): the real ESP-IDF build and every item of the Phase 6 hardware acceptance checklist (movement, diagonal, speeds, click/drag, scrolling, release/no drift) passed.
Verified (Phase 7, host-side only, 2026-12-03): `engine_core.c` + `mouse_core.c` + the expanded `tools/test_engine_host.c` compile with host GCC (`-Werror`) and pass 818,308 checks, 0 failed. Coverage includes both PRINT arrow combos, SPECIAL_GRAVE repeat, SPECIAL_TEST, safe SPECIAL_QUIT handling, and the complete FK_VALO timed sequence (2 s A, 1 s wait, 300 ms left click, 1 s wait, 2 s D), ordinary typing while the macro key is held, and final keyboard/mouse release. Existing gaming-layer tests verify immediate press reports, row-major 6-key cap, and release/exit safety.
NOT verified (Phase 7): real ESP-IDF build and Phase 7 hardware acceptance. ESP-IDF is not available in the host environment used for this session; run `idf.py build` and the Phase 7 hardware checklist on the XIAO.
Unverified: D0-D10 GPIO map (matrix works, so the pins used are evidently correct); LED polarity; Phase 2 detail items not recorded as measured: the other 37 positions individually, 3-key ghost test.
Reviewed, NOT hardware-verified (Phase 9, 2026-12-03): `hid_transport.c`'s BLE path (controller/Bluedroid/GAP/GATTS init, advertising, Just Works pairing, the BLE TX queue/task) was checked line-by-line against Espressif's official `esp_hid_device` BLE example - GATTS callback registration order, report-map reuse, and disconnect/re-advertise handling all match. No ESP-IDF toolchain or BLE-capable host was available in this session, so pairing, bonding/reconnect, and on-air report delivery remain unverified; run the Phase 9 hardware acceptance checklist on the XIAO ESP32-S3.

---

## 7. Status board

| Phase | Title | Status |
|---|---|---|
| 0 | Decisions & hardware | **COMPLETED** (Option A selected: Edge pins D0-D10 + underside pads GPIO39-42 for 14 matrix lines) |
| 1 | USB HID bring-up (BOOT button types `a`) | **VERIFIED & WORKING** (ESP-IDF v5.1, on-device test confirmed XIAO ESP32-S3 types 'a' on BOOT press; fixed TinyUSB suspend callback Kconfig guards and `ESP_ERR_INVALID_STATE` compatibility) |
| 2 | Matrix scanner | **VERIFIED & WORKING** (user-tested on hardware via the no-USB debug build; matrix.c fixed: debounce rewritten, 1 ms RTOS tick, 50 us row settle; `CKB_NO_USB` debug build added for logging) |
| 3 | Keymap generator + validation | **DONE, host-side verified** (no hardware involved; `tools/gen_keymap.py`, `tools/test_gen_keymap.py`, `main/keymap_generated.h`; Pi defects fixed in the Pi source, see D13-D17) |
| 4 | Core engine: typing, long press, modifiers, layers | **DONE, verified on hardware** (user ran the whole acceptance checklist, 2026-12-03). `engine_core.c/.h`, `engine.c/.h`, `hid_transport` non-blocking send, `tools/test_engine*`; mirrors the Pi on purpose, deviations listed in the Phase 4 section |
| 5 | Media, function combos, system actions | **DONE, verified on hardware** (user ran the whole acceptance checklist, 2026-12-03; media report, `FUNCTION_*`, `SHORTCUT_*`, `ACTION_REBOOT`; see the Phase 5 section) |
| 6 | Mouse | **DONE, verified on hardware** (user-reported: the Phase 6 hardware acceptance checklist passed, 2026-12-03; see the Phase 6 section) |
| 7 | Gaming layer, macros, special keys | **IMPLEMENTED, host-side verified; hardware acceptance pending** (`engine_core.c/.h`, `tools/test_engine_host.c`; see the Phase 7 section) |
| 8 | Hardening & polish | not started |
| 9 | Bluetooth Low Energy HID transport | **IMPLEMENTED, host-side reviewed; hardware acceptance pending** (`hid_transport.c` BLE path, `MODE_USB`/`MODE_BT` mode switch persisted in NVS; reviewed against Espressif's `esp_hid_device` example, see the Phase 9 section) |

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

**Status: ✅ VERIFIED & WORKING ON HARDWARE** (user-tested, 2026-12-01, debug build)
- `matrix.h` / `matrix.c`: 4x10 scan (rows: GPIO 1-4/D0-D3, cols: GPIO 5, 42, 43, 44, 7, 8, 9, 39, 40, 41), 5 ms debounce, FreeRTOS queue depth 20, ~2 ms sleep between scans, 50 us row settle.
- **Anomaly found & fixed:** GPIO 6 (D5) was non-functional as a column input. Replaced with GPIO 42 (underside pad) for Column 1. Updated `col_pins[]` in `matrix.c` accordingly.
- Test consumer in `main.c` logs events; in the HID build it also types a test keycode per position (different modifier per row).
- Build (ESP-IDF v5.1): debug build `custom_keyboard.bin` 0x2f9d0 bytes, 81% free.

**Bugs found in review and fixed (before the hardware test):**
1. Debounce never emitted any event (it compared the raw reading with the already-reported state, so the "stable and different" branch was unreachable). Rewritten with a separate `s_key_raw[][]` array: raw change restarts the timer; stable for 5 ms and different from the reported state emits the event. Verified on a host simulation (0 events before, exactly 1 press + 1 release after, including bounce).
2. `pdMS_TO_TICKS(2)` is 0 at the default 100 Hz tick; `vTaskDelayUntil` would assert. Fixed with `CONFIG_FREERTOS_HZ=1000` in `sdkconfig.defaults` and a minimum of 1 tick in code.
3. 4 rows x 500 us busy-wait overran the 2 ms period, so `vTaskDelayUntil` would never block and starve IDLE (watchdog). Row settle cut to 50 us, `vTaskDelayUntil` replaced by `vTaskDelay`.
4. Added explicit `#include "esp_rom_sys.h"` for `esp_rom_delay_us`; added a scan-period log every 2500 scans; log a warning if the event queue is full.

**Logging while the board is a HID device (important for later phases):**
- While TinyUSB runs, the built-in USB-Serial/JTAG console is gone, and UART0 (GPIO43/44) is used by the matrix. So logs are read from a **no-USB debug build** (`CKB_NO_USB=1`): TinyUSB is not started, console = USB-Serial/JTAG (`sdkconfig.debug_nousb`), key events are only logged.
- Build/flash/monitor from `ckb_esp32s3_step1/ckb` in PowerShell (quote every `-D` argument; unquoted `-DSDKCONFIG=sdkconfig.dbg` is split at the dot):

      idf.py -B build_dbg "-DSDKCONFIG=sdkconfig.dbg" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.debug_nousb" "-DCKB_NO_USB=1" set-target esp32s3
      idf.py -B build_dbg "-DSDKCONFIG=sdkconfig.dbg" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.debug_nousb" "-DCKB_NO_USB=1" build
      idf.py -B build_dbg "-DSDKCONFIG=sdkconfig.dbg" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.debug_nousb" "-DCKB_NO_USB=1" -p COM3 flash
      idf.py -B build_dbg "-DSDKCONFIG=sdkconfig.dbg" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.debug_nousb" "-DCKB_NO_USB=1" -p COM3 monitor --no-reset

- Windows gotcha: plain `flash monitor` / `monitor` reset the chip into download mode (`rst:0x15 ... boot:0x21 DOWNLOAD(USB/UART0)`, "waiting for download"). Fix: replug (or tap RESET), then use `monitor --no-reset` and tap RESET once. The COM port number can change after a reset.
- The normal HID build is the default `idf.py build` in `build/` (delete `sdkconfig` once so the 1000 Hz tick takes effect). Reflashing it needs download mode (BOOT + RESET).
- GPIO42 (underside pad) is the only unused pad; it can be used later for a TX-only log UART if logs are needed together with HID (see Section 10).

**Still to record (not captured in this session):** each of the 40 positions gives exactly one press + one release; no ghost events with 3 keys pressed together; measured scan period value; HID build typing test letters with the fixed matrix code.
**Next:** Phase 3 (keymap generator, no hardware) or Phase 4 (engine, needs Phase 3 output).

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

**Status: DONE (host-side verified, 2026-12-02)**
- `tools/gen_keymap.py`: loads the 4 Pi data modules by path (never imports the Pi package `__init__`s), validates, writes `main/keymap_generated.h`. Exit codes 0 ok / 1 validation error or stale (`--check`) / 2 setup problem. Validation mirrors `main.py`'s prefix dispatch **per context** (tap = release handler, hold = hold handler, gaming layer = `UpdateKeyboardGamingLayer`), so a name that is valid in one context but would `KeyError` or silently misbehave in another is an error (e.g. a `MEDIA_*` in a long map, a modifier in a short map, `LAYER_TEMP_*` as a tap).
- Cell = `{action_type, arg1, arg2}` (3 bytes), `ckb_short[7][4][10]` and `ckb_long[7][4][10]`, layer index = `CKB_LAYER_INDEX(n)`. Modifier masks (`CKB_MOD_*`) and usage ids (`CKB_KEY_*`) are separate enums. Media = bit index (`CKB_MEDIA_MASK(bit)`). `FUNCTION/SHORTCUT/PRINT` combos are pre-expanded into tap steps `{mods,key}` using the Pi algorithm (modifiers accumulate, each key is tapped, accumulator cleared); the engine ORs the live `activeModifiers` into step 0. `LAYER_GOTO`: arg1 = layer as written (engine clamps to `1..CKB_MAX_LAYER`), arg2 = how it was spelled (number / BASE / GAMING / LAYER). `DROPPED` = Pi-only entries kept so names round-trip (no-ops on ESP). Names are available under `#define CKB_KEYMAP_WITH_NAMES` for logs.
- Not generated (they live in `main.py`, not in the data modules): `tempChangeLayerNumber = 5`, timing constants, mouse speed table. Phase 4/6 define them in C.
- Hand-maintained lists in the generator that mirror `main.py` (update them when `main.py` grows a handler): `KNOWN_MOUSE`, `KNOWN_FK`, `KNOWN_ACTIONS`, `DROPPED_PI_ONLY`, `SPECIAL_FEATURES`.
- Reference sources: copy the 4 files (unchanged) to `ckb/reference/Utils/` or use `--ref` / `CKB_REF`; a sibling `../CustomKeyboard/Utils` checkout is found automatically.
- `main/CMakeLists.txt` runs the generator at configure time (fails the build on errors, warns and keeps the committed header if it cannot run; `-DCKB_REGEN_KEYMAP=OFF` skips it).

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

**Status: DONE. Host-side verified (2026-12-02); hardware acceptance checklist passed (user-reported, 2026-12-03).**
- Decision (user, 2026-12-02): the engine **mirrors the Pi exactly, quirks included**; the places where the plan wanted something better are recorded below as *known deviations* and will be fixed later. Exact semantics: Section 3.2.1.
- Files: `main/engine_core.h/.c` (pure state machine: `ckb_engine_init/set_key/scan`; ports `MainLoop`, `HandleLayerXPress/Hold/Release`, `SwitchLayer`, `UpdateKeyboardGamingLayer`), `main/engine.h/.c` (ESP glue: matrix queue -> engine, 1 ms tick, report FIFO of 128 drained with the new non-blocking `hid_try_send`; in the debug build the reports are logged instead), `main/hid_transport.h/.c` (+`hid_try_send`), `main/main.c` (USB init + `engine_start()`; the Phase 2 test table and BOOT-button `a` test are gone, the BOOT test called `tud_hid_report` from a second task), `main/CMakeLists.txt` (+`engine.c engine_core.c`), `tools/test_engine_host.c`, `tools/test_engine.py`.
- Implemented: plain keys (tap on release, long at 300 ms), hold modifiers (home-row mods), `ONE_HANDED_*`, `ONE_SHOT_MODIFIER_*`, `LAYER_UP/DOWN/CHANGE_*`, `LAYER_TEMP_LAYER_UP_01/02`, gaming layer pass-through (max 6 keys). `FUNCTION_*`, `SHORTCUT_*`, `PRINT_*`, `SPECIAL_*`, `MEDIA_*`, `MOUSE_*`, `FK_*`, `ACTION_*`: recognised and logged `[TODO] ... not implemented yet`; a long one still swallows the tap like on the Pi. Phase 5 plugs them into `handle_hold` / `handle_release` (the generator already expands the combos to tap steps).
- Engine constants: `CKB_LONG_PRESS_MS` 300, `CKB_LAYER_SWITCH_DELAY_MS` 100 (a non-blocking freeze of the scan; set 0 to remove), `CKB_TEMP_CHANGE_LAYER` 5 (all in `engine_core.h`). The HID build only logs warnings (a log line on the 115200-baud UART console blocks ~10 ms); add `-DCKB_ENGINE_VERBOSE` to see the engine decisions there, the debug build (`-DCKB_NO_USB=1`) logs everything including every HID report.
- Run the host test: `python tools/test_engine.py` (needs a host gcc/clang and `main/keymap_generated.h`).

**Hardware acceptance checklist (to run):**
1. Debug build (`-DCKB_NO_USB=1`): press `Q`: log shows `[L1 PRESS] (0,0) tap=Q hold=1`, then `[SEND] SHORT Q` and two `[HID] kbd` lines (`keys=04...` then zeros). Hold `Q` > 0.3 s: `[SEND] LONG 1` (`keys=1E`), nothing on release.
2. HID build: type a paragraph on layer 1 (clean, no dropped or doubled letters). Tap `Q` types `q`, hold `Q` types `1`.
3. Home-row mod: hold `A` (LEFT_GUI) and tap `R`: the host sees Win+R. Release: no stuck Win.
4. Layers: tap row 3, col 2 (`LAYER_UP`): layer 2; keep going to 7 (passes layer 6 = gaming) and `LAYER_DOWN` back. Hold row 3, col 2 for 0.3 s: temp layer 5 (nav), release: back.
5. Press and release several keys in odd orders, including 3+ at once: nothing stays stuck on the host.
6. Gaming layer (6): keys are typed while held, up to 6 at once.
7. Unplug and replug: no stuck keys (the board is USB-powered, so it restarts).

**Known deviations (the Pi behaviour was mirrored on purpose; fix later):**
1. Key release is resolved on the layer active at release time (plan pitfall: resolve at press time). Changing layer while a key is held fires the wrong key.
2. Any long-pressed key's release ends the temporary layer, not only the temp key's release.
3. One shared `isModifierHold` flag: releasing the first held modifier clears all; the all-zero release report of every `send_key` also drops a held modifier (hold-Alt + tap-Tab does not work). Per-key modifier tracking is the fix.
4. After every layer switch the scan freezes for 100 ms (`layerSwitchDelay`): a tap inside that window is lost. Kept non-blocking but still lossy.
5. Gaming layer: `LAYER_UP/DOWN` act on press and the key is still down in the new layer, so its release fires that position's short action there (e.g. a backspace on layer 7). `pressed` goes stale while gaming. Phase 7 owns the real gaming layer.
6. The two reports of a tap are sent back to back (no gap), as on the Pi. If a host drops taps, raise it (the Phase 2 test used a 20 ms hold).
7. A key held past 0.3 s whose long cell is blank sends nothing (neither long nor short), e.g. F-keys and the numpad.
8. Taps fire on release, so overlapping keystrokes come out in release order, not press order.
9. `LAYER_UP/DOWN` in a long cell would repeat every scan (no such cell exists).
10. Not in `main.py`, added for safety/efficiency: gaming reports are sent only when they change; leaving the gaming layer sends a zero report; blank gaming cells are ignored (the Pi raises `KeyError`).

### Phase 5 - Media, function combos, system actions
**Goal:** everything that isn't a plain key or the mouse.
**Load:** `combos.py`, `media_keys.py`, `piSystemActions.py`, `keymap_generated.h`, `engine.c`.
**Tasks:** media reports (ID 3), `FUNCTION_*` combos, `SHORTCUT_*`, `ACTION_REBOOT` -> `esp_restart()`, drop shutdown and SSH-print, brightness usages if kept (descriptor change: regenerate `hid_report_desc.h`, change `idProduct`).
**Acceptance:** play/pause, volume, mute, next/prev work in a media player; each function combo produces the expected shortcut; reboot key restarts the board and it re-enumerates.
**Kickoff prompt:** "Phase 5: add media, FUNCTION_COMBOS and system actions to the engine; files attached."

**Status: DONE. Host-side verified (2026-12-03); hardware acceptance checklist passed (user-reported, 2026-12-03).**
- Files changed: `main/engine_core.h/.c` (`ckb_out_t` gained `media` and `reboot` callbacks; `run_combo()`, `media_send_key()`; FUNCTION/SHORTCUT/MEDIA/ACTION/DROPPED handled in `handle_hold` / `handle_release`), `main/engine.c` (the report FIFO now carries the channel, so consumer reports go to report ID 3; `out_reboot()` = `esp_restart()`), `tools/test_engine_host.c`, `tools/test_gen_keymap.py`. No descriptor change, `idProduct` unchanged.
- Scope as in the plan: media, `FUNCTION_*`, `SHORTCUT_*`, `ACTION_REBOOT` -> `esp_restart()` (50 ms delay for the log line; also in the debug build), `ACTION_SHUTDOWN` and `FUNCTION_PRINT_SSH_CMD` stay dropped no-ops (log `[DROP]`). Brightness keys stay blank (D14, no descriptor change). Still `[TODO]`: `PRINT_*`, `SPECIAL_*`, `FK_*` (Phase 7), mouse (Phase 6).
- Key positions to test (from `layers.py`): media on **layer 3** (tap): row 1 cols 5-8 = prev / play / mute / next, row 2 cols 6-7 = volume down / up. Window shortcuts on **layer 5** (tap): row 0 cols 5-8 = Win+Ctrl+Left, Ctrl+Tab, Ctrl+Shift+Tab, Win+Ctrl+Right; row 2 col 1 = close (Ctrl+W), cols 6-7 = zoom out / in. Hold (0.3 s) on **layer 1**: row 2 cols 0-3 = undo, cut, copy, paste; row 3 col 6 on every layer = Shift+Enter. **Layer 7** hold: row 0 col 3 = reboot (row 0 col 6 = shutdown, ignored, row 0 col 7 = ssh print, ignored). Reach layer 3 with two `LAYER_UP` taps (row 3 col 2), layer 5 by holding that key (temp layer) or four taps, layer 7 by holding row 3 col 5.

**Hardware acceptance checklist (to run):**
1. Layer 3: volume up/down, mute, play/pause, next/prev track work in a media player (and the OS volume overlay shows). Pausing vs. toggling: note what `MEDIA_PLAY` (usage 0xB0) does in your player.
2. Layer 1: hold Z, X, C, V rows (row 2 cols 0-3) in a text editor: undo, cut, copy, paste. Hold row 3 col 6 (e.g. in a text field): Shift+Enter.
3. Layer 5: the four window shortcuts switch windows/tabs as listed; close key closes the browser tab; zoom keys zoom.
4. Hold-modifier combo: hold `A` (Win), then hold `Z` for 0.3 s: Win+Ctrl+Z is sent (Pi behaviour), no key stays stuck afterwards.
5. Layer 7: hold row 0 col 3 for 0.3 s: the board restarts, Windows shows it disconnect and re-enumerate, keys type again. Hold row 0 col 6 and row 0 col 7: nothing happens. A quick tap of any key never reboots.

**Extra Pi quirks mirrored in Phase 5 (also "fix later", numbering continues the Phase 4 list):**
11. `FUNCTION_*` / `SHORTCUT_*` set `activeModifiers = 0`, which also drops a modifier held via a home-row hold (the key still counts as held, later taps carry no modifier until it is re-pressed) and does not reset `oneHandedMode`.
12. `MEDIA_*` ignores `activeModifiers` and a media key whose long cell is blank sends nothing if held past 0.3 s (same swallow rule as item 7).
13. `ACTION_REBOOT` restarts immediately, without first releasing keys or sending a zero report (the USB disconnect does the same job).

### Phase 6 - Mouse
**Goal:** `mouseManager.py` behaviour without threads.
**Load:** `mouseManager.py`, `HIDMouse/mouse.py`, mouse entries in `layers.py`, `engine.c`.
**Tasks:** `mouse.c` state machine ticked by the engine (direction flags, buttons, scroll with 0.2 s repeat, speed levels 1-4 = 2/10/30/50, default 10); remove `termios`/`threading`/`select`; 5-byte reports on channel 2 with rate limiting to what the endpoint can take.
**Acceptance:** smooth movement in all directions at each speed, diagonal combos, click/drag, vertical and horizontal scroll, no drift after releasing keys.
**Pitfalls:** int8 clamp for x/y; send only when state changed or movement is non-zero; release all buttons on layer change or disconnect.
**Kickoff prompt:** "Phase 6: port mouseManager.py to a polled C state machine; files attached."

**Status: DONE, host-side and hardware verified (2026-12-03; hardware checklist passed per user).**
- Semantics: Section 3.2.1 ("Mouse"). Mirrors `mouseManager.py` (D18), quirks included; deviations below.
- Files: `main/mouse_core.h/.c` (new; the whole mouseManager port as a polled state machine: `ckb_mouse_main` = `Main`, `ckb_mouse_speed` = `MouseSpeed`, `ckb_mouse_tick` = the `MouseMovementLoop` thread with its phases and sleeps; no ESP includes), `main/engine_core.h/.c` (press -> `Main(x, True)` / `MouseSpeed(n)`, release -> `Main(x, False)` / `MouseSpeed(0)`; the mouse tick runs every scan BEFORE the layer-switch freeze check because the Pi's thread is not stopped by `SwitchLayer`'s sleep; stuck-mouse safety), `main/engine.c` (new `out_mouse`: 5-byte reports `[buttons][x][y][wheel][pan]` into the shared report FIFO, channel 2; the debug build logs every 20th plain move and all clicks/scrolls), `main/CMakeLists.txt` (+`mouse_core.c`), `tools/test_engine_host.c`, `tools/test_engine.py` (+`mouse_core.c`).
- Rate: the HID endpoint polls every 1 ms (`HID_POLL_MS`), about 1000 reports/s; the mouse sends at most ~200/s (diagonal), so no extra rate limiting is needed beyond the FIFO.
- Key positions (all **layer 2**, reach it with one `LAYER_UP` tap on layer 1, row 3 col 2): move up (0,2), left (1,1), down (1,2), right (1,3); scroll left (0,5), down (0,6), up (0,7), right (0,8); click left (1,6), right (1,7); speed 1 = slow (2,6), speed 4 = fast (2,7). Row 3 keeps ESC / SPACE / ENTER / BACKSPACE and the layer keys.

**Hardware acceptance checklist (user-tested on XIAO ESP32-S3; all items passed):**
1. Layer 2: hold each move key: the cursor moves smoothly in that direction and stops when released (no drift). Hold two neighbours (e.g. right + down): diagonal movement.
2. Speeds: hold speed 1 (2,6) and a move key: slow. Speed 4 (2,7): fast. Release the speed key: back to the normal speed.
3. Click: tap left (1,6) and right (1,7): left click / context menu. Hold left click and move: drag (select text or move a window).
4. Scroll: hold scroll down / up / left / right (row 0): the page scrolls about 5 steps per second in that direction (horizontal needs a page that scrolls sideways).
5. Release everything: nothing keeps moving or stays pressed. Typing keys on layer 2 (ESC, SPACE, ENTER, BACKSPACE) still type.
6. Debug build: the log shows `[MOUSE] True: MOUSE_MOVE_RIGHT` / `False:` and `[HID] mouse ...` lines.

**Known deviations for Phase 6 (mirrored on purpose; numbering continues the list above):**
14. A diagonal is two reports per pass (X, then Y), so the pointer moves in 100 Hz steps, and a scroll step sleeps 0.2 s, which also slows movement while scrolling to 5 Hz (the Pi's single-thread loop).
15. Releasing a speed key resets to the default 10, not to the speed you had before.
16. Right pressed over left replaces the button state (the left button is dropped) and any button release clears both: you cannot hold both buttons.
17. `main.py` sleeps 10 ms after every mouse key press/release; not reproduced (non-blocking rule), the effect was a 10 ms pause of the key scan.
18. Not in the Pi: when no key is down any more, all mouse actions are stopped and buttons released (the plan's "release all buttons on layer change" pitfall, covered only for the case that matters: a mouse key whose release is looked up on another layer would otherwise leave the cursor running or a button down; see deviation 1).

### Phase 7 - Gaming layer, macros, special keys
**Goal:** the remaining behaviours (`L6` gaming, `FK_VALO`, `SPECIAL_*`, `ONE_HANDED_*`, `PRINT_*`).
**Load:** `main.py` (those handlers incl. `GetActiveKey` and `Fk_valo`), `layers.py`, `engine_core.c/.h`, `keymap_generated.h`.
**Tasks:** gaming-layer direct key mapping (no long-press delay); timer-driven `FK_VALO` macro (no blocking sleeps); generated `PRINT_*` combos; `SPECIAL_*` handling; retain and regression-test `ONE_HANDED_*`.
**Acceptance:** gaming layer reports immediately and supports up to 6 simultaneous usages; macros do not block scans/typing and always release keyboard/mouse state; PRINT/SPECIAL outputs match the generated source data.
**Kickoff prompt:** "Phase 7: port the gaming layer and macros; list each special/macro key found in main.py first so I can say keep/drop."

**Status: IMPLEMENTED, host-side verified (2026-12-03). Hardware acceptance pending.**
- Files changed: `firmware/main/engine_core.c/.h` (macro scheduler/state, keyboard report overlay, PRINT/SPECIAL/FK dispatch; macro ticks before the layer-freeze check; macro click is exempt from the mouse no-key-down safety while the click phase is active), `firmware/tools/test_engine_host.c` (Phase 7 regression coverage). `engine.c`, HID descriptors, keymap generator and generated keymap are unchanged.
- Gaming layer: direct mapping was already implemented in Phase 4 and is retained; host tests confirm immediate report-on-change, row-major ordering, 6-key cap, and zero report when leaving.
- `FK_VALO`: short release starts the non-blocking sequence described in Section 3.2.2. Macro-held A/D is merged into ordinary keyboard reports. A new macro request while one is active is ignored.
- `PRINT_LEFT_ARROW` / `PRINT_RIGHT_ARROW`: long press runs the generated print-combo sequence. `SPECIAL_GRAVE`: long press repeats Grave three times. `SPECIAL_TEST`: log-only. `SPECIAL_QUIT_KEYBOARD`: dropped safely because ESP32 firmware cannot exit its process. `SPECIAL_CAPSLOCK` logic is implemented but this key is not present in the current `layers.py` keymap. `ONE_HANDED_*` was already implemented in Phase 4 and remains covered by regression tests.
- Host verification: GCC `-Werror` build; 818,308 checks, 0 failed. The host test runner's ASan runtime could not reserve shadow memory in this environment, so the successful run was a non-ASan host build. No ESP-IDF toolchain was available for this session.

**Hardware acceptance checklist (to run):**
1. Layer 6: hold several ordinary keys together (including more than 6); confirm simultaneous output, row-major first-six behaviour, instant response, and no stuck keys after release.
2. From layer 7, tap `FK_VALO` (row 2, col 0): host sees A held for 2 seconds, a 1-second pause, left click for 300 ms, a 1-second pause, then D held for 2 seconds; typing another key during either hold must still work.
3. Layer 1: hold row 2, col 4 (`SPECIAL_GRAVE`) for 300 ms: three Grave taps. Verify ordinary quick taps do not trigger the long action.
4. Hold the `PRINT_LEFT_ARROW` and `PRINT_RIGHT_ARROW` long-press positions (layer 5, row 3, cols 7 and 8): confirm `<-` and `=>` sequences respectively.
5. Tap `SPECIAL_TEST` (layer 5, row 1, col 0): no HID output. Tap `SPECIAL_QUIT_KEYBOARD` (layer 7, row 0, col 9): firmware remains running.
6. Verify `ONE_HANDED_*` still arms the selected modifier and consumes it on the next plain key.
7. Release everything and confirm no keyboard key or mouse button remains held; repeat the macro while changing layers to confirm it continues without blocking.


### Phase 8 - Hardening & polish
- NKRO option for the gaming layer (needs a descriptor change).
- Optional TinyUSB CDC interface for logs (adds IAD + second interface; update descriptor and config).
- Watchdog, queue overflow handling, stuck-key safety on USB suspend/detach (`TINYUSB_EVENT_*`).
- Stress test (long typing, rapid layer switching), latency measurement, final README.
- Optional: remote wakeup, LED from host lock state (`tud_hid_set_report_cb`).
**Kickoff prompt:** "Phase 8: review the whole project for stuck keys, queue overflow and suspend/resume handling; here is the code [attach]."

### Phase 9 - Bluetooth Low Energy HID transport
**Goal:** add a BLE HID path alongside USB, selectable at runtime, without touching the engine, keymap, or report formats (D2 is superseded for this phase: BLE is now in scope).
**Load:** `main/hid_transport.h/.c`, `main/hid_report_desc.h`, `main/engine_core.h/.c` (MODE action), `main/engine.c` (`out_mode`), `main/main.c`, `sdkconfig.defaults`.
**Tasks:**
1. `hid_transport.c`: init the BLE-only controller (classic BT memory released), Bluedroid, GAP + GATTS callbacks, Just Works pairing with bonding (`ESP_IO_CAP_NONE` + `ESP_LE_AUTH_BOND` - no display/input for a passkey), advertising data/params, and `esp_hidd_dev_init()` reusing the existing 169-byte report map so USB and BLE share one descriptor.
2. A dedicated FreeRTOS queue + TX task so `esp_hidd_dev_input_set()` (which waits for the GATT notify confirmation under Bluedroid) never blocks the matrix/engine task - the BLE equivalent of the USB report FIFO.
3. `MODE_USB` / `MODE_BT` keymap cells (layer 6, row 1, cols 0-1) resolve to a new `CKB_ACT_MODE` action; tapping one saves the choice to NVS (`hid_mode`) and reboots. `main.c` reads it at boot (missing/invalid -> USB) and starts either TinyUSB or `hid_transport_init_ble()`.
4. Re-advertise and clear the pending TX queue on `ESP_HIDD_DISCONNECT_EVENT` so a host reconnect doesn't see stale queued reports.
**Acceptance:** the board advertises as "CustomKeyboard" over BLE when in BT mode; a host can pair (Just Works) and receive keyboard/mouse/media reports identical in content to the USB path; switching mode via `MODE_USB`/`MODE_BT` persists across reboots; disconnect/reconnect does not require re-flashing or lose key events beyond the queue depth.
**Pitfalls:** registering the GATTS callback after `esp_hidd_dev_init()` (must be before); blocking the engine task on a BLE send; forgetting to clear queued reports on disconnect (stale key-up/down on reconnect); classic BT memory not released, wasting RAM on an ESP32-S3 that only needs BLE.
**Kickoff prompt:** "Phase 9: add a BLE HID transport alongside USB, selectable at runtime via MODE_USB/MODE_BT, reusing the existing HID report descriptor; files attached."

**Status: IMPLEMENTED, host-side reviewed (2026-12-03) against Espressif's `esp_hid_device` BLE example. Hardware acceptance pending.**
- Files: `main/hid_transport.h/.c` (+`hid_transport_init_ble`, BLE TX queue/task, GAP/GATTS callbacks, advertising), `main/engine_core.h/.c` (`CKB_ACT_MODE`, `ckb_mode_e`), `main/engine.c` (`out_mode`: NVS write + `esp_restart()`), `main/main.c` (`load_hid_mode()` from NVS, branches to TinyUSB or `hid_transport_init_ble()`), `main/CMakeLists.txt` (+`bt esp_hid nvs_flash` component requirements), `sdkconfig.defaults` (+Bluedroid/BLE/GATTS/SMP Kconfig, NimBLE explicitly off), `tools/gen_keymap.py` (MODE_USB/MODE_BT overlay cells, `ckb_mode_e` enum emission).
- Reviewed against Espressif's official BLE HID example: GATTS callback registered before `esp_hidd_dev_init()` (correct order), advertising restarted on disconnect (matches), report map reused as-is for both transports (no duplicate/second descriptor).
- Known deviation (deliberate, like the Pi-mirroring deviations in Phases 4-6): Just Works pairing (`ESP_IO_CAP_NONE`) instead of the passkey/MITM-protected bonding (`ESP_LE_AUTH_REQ_SC_MITM_BOND` + `ESP_IO_CAP_IO`) used in Espressif's reference example. Appropriate for a keyboard with no display to show a passkey, but offers no protection against an active MITM during initial pairing.
- Two independently-defined enums currently happen to share values: `ckb_mode_e` (`CKB_MODE_USB`/`CKB_MODE_BT`, generated keymap header) and `hid_mode_t` (`HID_MODE_USB`/`HID_MODE_BLE`, `hid_transport.h`), both 0/1. Works today; a future edit to one without the other would silently break mode persistence. Consider making one canonical.

**Hardware acceptance checklist (to run):**
1. Fresh flash, default boot: device enumerates as USB HID ("CustomKeyboard ESP32-S3") exactly as before this phase; typing/mouse/media all still work over USB.
2. Tap `MODE_BT` (layer 6, row 1, col 1): board reboots; debug/verbose log shows "Starting in Bluetooth Low Energy HID mode" and "BLE HID transport initialised; waiting for host pairing".
3. Pair from a phone/laptop: device "CustomKeyboard" appears in the BLE scan list, pairs via Just Works (no PIN prompt), and bonds (reconnects automatically after moving out/in of range without re-pairing).
4. Typing, mouse movement/clicks/scroll, and media keys all produce the same host-side behavior over BLE as they do over USB (same reports, same keymap).
5. Tap `MODE_USB` while in BT mode: board reboots back into USB mode; BLE advertising stops; USB HID resumes.
6. Disconnect the BLE host (turn off Bluetooth on it) and reconnect: advertising resumes automatically, no stuck/duplicate key events appear on reconnect.
7. Power-cycle the board while in BT mode: it boots directly back into BLE mode (confirms the NVS-persisted `hid_mode` survives a cold boot, not just a warm `esp_restart()`).
8. Battery/latency not required for acceptance, but note subjectively: any noticeable input lag over BLE vs. USB (BLE connection interval affects this; not yet tuned/measured).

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
| D8 | Matrix debounce uses a separate raw-reading array + 5 ms stability timer (replaces the broken single-array version) | 2026-12-01 | old logic could never emit an event |
| D9 | `CONFIG_FREERTOS_HZ=1000` and a >=1 tick scan delay; row settle 50 us (was 500 us) | 2026-12-01 | 100 Hz tick made `pdMS_TO_TICKS(2)` = 0; 4 x 500 us overran the scan period and starved IDLE |
| D10 | Logs via a separate no-USB debug build (`-DCKB_NO_USB=1` + `sdkconfig.debug_nousb`, USB-Serial/JTAG console); not UART0 | 2026-12-01 | GPIO43/44 are matrix columns; TinyUSB removes the USB-Serial/JTAG port in the HID build |
| D11 | Phase 2 accepted as working based on the user's hardware test | 2026-12-01 | detailed acceptance numbers (40 keys, ghosting, scan period) not recorded |
| D12 | GPIO 6 (D5) non-functional as column input; replaced with GPIO 42 (underside pad) for Column 1 | 2026-12-01 | Hardware anomaly discovered during Phase 2 testing; `col_pins[1]` updated from GPIO_NUM_6 to GPIO_NUM_42 in matrix.c |
| D13 | The 3 known data defects are fixed in the Pi project's own files (`Utils/layers.py`, `Utils/combos.py`), then re-copied to `reference/`; the generator has no patch/override layer | 2026-12-02 | keeps D4 (Pi files = single source of truth) and `reference/` never hand-edited; the same bugs also crashed the Pi script |
| D14 | `BRIGHTNESS_UP` / `BRIGHTNESS_DOWN` (layer 3, row 2, cols 5 and 8) blanked | 2026-12-02 | no `KEY_` constant and no usage in the media descriptor (8 bits, all used); supporting them needs a descriptor change + new `idProduct`, which Phase 5 can do. To restore: add 2 bits to the media report in `bluetooth.py`/`hid_report_desc.h`, add `KEY_MEDIA_BRIGHTNESS_*` to `media_keys.py`, put the names back (raise `MEDIA_REPORT_BITS` in the generator) |
| D15 | `FUNCTION_CLOSE` = `('LEFT_CTRL', 'W')` (close tab) | 2026-12-02 | matches the Ctrl+Tab tab switching on the same layer and is non-destructive; one-line change in `combos.py` to `('LEFT_ALT', 'F4')` for close-window |
| D16 | `L4_SHORT` rows 0-2: a trailing `''` appended (column 9 empty) | 2026-12-02 | minimal fix: columns 0-8 keep the meaning they had on the Pi (numpad stays on cols 5-8) |
| D17 | Cell encoding: `{type,arg1,arg2}` symbolic enums; combos pre-expanded to tap steps; non-canonical spellings (`MOUSE_SPEED_1`, `LAYER_CHANGE_01`) rejected; Pi-only entries (`ACTION_SHUTDOWN`, `FUNCTION_PRINT_SSH_CMD`) kept as `DROPPED` no-ops; the generator runs at configure time via CMake | 2026-12-02 | lossless name round trip, no string handling on the device, build fails on bad data |
| D18 | The Phase 4 engine mirrors the Pi (main.py) exactly, quirks included; the 6 places where the plan wanted better behaviour are listed as "Known deviations" in Phase 4 and will be fixed later | 2026-12-02 | user decision after reviewing the semantics (Section 3.2.1) |
| D19 | Engine split into `engine_core` (pure C, no ESP includes, host-testable) and `engine` (ESP glue: task, report FIFO, USB) | 2026-12-02 | lets the whole state machine be simulated and mutation-tested on the host without hardware |
| D20 | `SwitchLayer`'s `sleep(0.1)` is a non-blocking freeze of the scan (`CKB_LAYER_SWITCH_DELAY_MS`); events are kept, `now` is updated, so a press+release inside the window is invisible exactly like on the Pi | 2026-12-02 | mirrors the Pi without blocking the task (rule: no blocking waits in the key path) |
| D21 | HID reports go through a 128-entry FIFO drained with non-blocking `hid_try_send`; busy -> retry next ms, host not mounted -> drop | 2026-12-02 | a release is never dropped because the endpoint was busy (Phase 4 pitfall) |
| D22 | HID build logs only warnings unless `-DCKB_ENGINE_VERBOSE`; the debug build logs everything | 2026-12-02 | a log line on the 115200-baud UART console blocks ~10 ms and would delay keystrokes |
| D23 | Phase 4 scope: keys, hold/one-handed/one-shot modifiers, layers, gaming pass-through; combos/media/mouse/FK/ACTION are logged `[TODO]` until Phases 5-7; BOOT-button test removed | 2026-12-02 | per the plan; the BOOT test called `tud_hid_report` from a second task |
| D24 | Phase 5 scope = media, `FUNCTION_*`, `SHORTCUT_*`, `ACTION_REBOOT`; `PRINT_*`, `SPECIAL_*`, `FK_*` stay `[TODO]` for Phase 7, mouse for Phase 6 | 2026-12-03 | per the plan |
| D25 | Combos run as the Pi does: step 0 carries `activeModifiers`, then `activeModifiers = 0` (`oneHandedMode` untouched); media = consumer report (ID 3, 2 bytes LE) + zero report | 2026-12-03 | D18 (mirror the Pi); descriptor bit order verified against `media_keys.py` by a test |
| D26 | `ACTION_REBOOT` = `esp_restart()` after 50 ms, in both builds; `ACTION_SHUTDOWN` / `FUNCTION_PRINT_SSH_CMD` stay `DROPPED` no-ops | 2026-12-03 | plan: drop the Pi-only actions |
| D27 | Logging while the keyboard runs in normal (HID) mode is NOT implemented yet; options recorded in Section 10 | 2026-12-03 | user decision: "no need to implement it yet, just note it down" |
| D28 | Phase 6 mirrors `mouseManager.py`: the thread loop is a polled state machine with the Pi's order (left, right, down, up, scrolls), sleeps (0.2 s after a scroll step, 10 ms per pass), speeds (2/10/30/50) and button semantics; separate host-testable module `mouse_core` | 2026-12-03 | D18 (mirror the Pi), plan Phase 6 |
| D29 | The mouse state machine ticks on every engine scan, BEFORE the layer-switch freeze check | 2026-12-03 | the Pi's mouse thread keeps running while `SwitchLayer` sleeps |
| D30 | Stuck-mouse safety: with no key down, stop all mouse actions and release buttons | 2026-12-03 | Pi quirk (deviation 1) can make the cursor run away; the plan asks to release buttons on layer change |
| D31 | Mouse reports share the keyboard report FIFO and `hid_try_send`; no extra rate limiter | 2026-12-03 | endpoint polls every 1 ms (~1000 reports/s) vs at most ~200 mouse reports/s |
| D32 | `FK_VALO` is a non-blocking timed state machine: A 2 s, wait 1 s, left click 300 ms, wait 1 s, D 2 s | 2026-12-03 | preserves the original `Fk_valo()` timing without sleeping in the engine; overlapping macro requests are ignored |
| D33 | Macro-held keyboard usages are overlaid on normal keyboard reports; macro mouse click bypasses the no-key-down mouse safety only while its click phase is active | 2026-12-03 | lets ordinary typing continue during FK_VALO and prevents the safety net from cancelling the macro click |
| D34 | PRINT uses generated combo steps; SPECIAL_GRAVE repeats 3 times; SPECIAL_TEST logs; SPECIAL_QUIT_KEYBOARD is a no-op on ESP32 | 2026-12-03 | mirrors source semantics where possible; there is no firmware process to exit |
| D35 | D2 superseded: BLE HID added as a second transport (Phase 9), selectable at runtime via `MODE_USB`/`MODE_BT` and persisted in NVS; Just Works pairing (`ESP_IO_CAP_NONE` + bonding) chosen over passkey/MITM bonding because the keyboard has no display | 2026-12-03 | reviewed against Espressif's `esp_hid_device` BLE example; USB remains the default on a fresh device |

## 10. Open questions
- ~~Pin strategy (Phase 0, blocks Phase 2).~~ Resolved: Option A (D5, D7).
- Resolved `esp_tinyusb` version (blocks nothing if v2).
- Phase 7 decision: keep `FK_VALO`, `PRINT_*`, `SPECIAL_TEST`, `SPECIAL_GRAVE`, and `ONE_HANDED_*`; implement `SPECIAL_CAPSLOCK` semantics if later added to the keymap; safely drop `SPECIAL_QUIT_KEYBOARD` because `sys.exit` has no firmware equivalent. See D32-D34.
- Brightness keys: re-add in Phase 5 only if the media descriptor is extended (D14).
- Phase 4/5/6 "Known deviations" (18 items): decide when and in what order to fix them; items 1-3 change behaviour you may already be used to from the Pi (e.g. modifier hold/release), so confirm before changing.
- `SPECIAL_CAPSLOCK` does `SwitchLayer(-1)` after the tap on the Pi although it is named `CHANGE_TO_LAYER_01`: reproduce as is in Phase 4/7 or fix? It is not used in any layer today.
- Logging while the keyboard runs in normal (HID) mode (asked 2026-12-03, NOT implemented, user: "note it down"). Why there is no monitor: TinyUSB owns the native USB port, so the USB-Serial/JTAG console is gone; UART0 (GPIO43/44) is matrix columns 2 and 3; all 14 matrix lines use every edge pad and underside pad except GPIO6 (D5), which did not work as a column input (D12). (An earlier note here suggested GPIO42 for a TX-only UART: wrong, GPIO42 is column 1.) Options evaluated:
  1. **Recommended: a CDC-ACM serial port on the same USB cable** (composite HID + CDC), opt-in via a build flag such as `-DCKB_USB_LOG=1` so the daily build keeps the verified descriptor. Needs: `usb_descriptors.c` (IAD + 2 CDC interfaces + endpoints, device class MISC/IAD, new `idProduct` for that build), `sdkconfig` (`CONFIG_TINYUSB_CDC_ENABLED=y`, `CONFIG_TINYUSB_CDC_COUNT=1`), a log pipe `esp_log_set_vprintf()` -> ring buffer (e.g. 8 KB) -> low-priority task -> CDC, dropping lines when nobody listens so a log can never block the engine; read with `idf.py monitor -p COMx` on the second COM port. Risks: cannot be tested without hardware; Windows re-enumeration. This is also the Phase 8 item.
  2. Type the log through the keyboard: a debug combo types the last N log lines into any text editor. No hardware or descriptor change, but slow, layout dependent and blind to crashes.
  3. Status LED (GPIO21, polarity unverified) blinking the current layer or an error code: tiny, but status only. Combine with 1 or use alone.
  4. Not worth it: a USB-UART adapter (no free pin), Wi-Fi/BLE logging (heavy, conflicts with the Phase 8 Bluetooth work).
  Until decided: use the no-USB debug build (D10); the engine core is also testable on the host (`python tools/test_engine.py`).
- Do you need keyboard boot-protocol (BIOS/bootloader use)? The composite single-interface descriptor does not support it; would need a separate keyboard interface.
- Phase 9: is Just Works pairing (no MITM protection) acceptable long-term, or should this move to passkey/MITM-protected bonding (`ESP_LE_AUTH_REQ_SC_MITM_BOND` + `ESP_IO_CAP_IO`) the way Espressif's own example does? Would need either a fixed on-device passkey display (no display exists today) or a different IO capability.
- Phase 9: `ckb_mode_e` (generated keymap header) and `hid_mode_t` (`hid_transport.h`) are two separate enums that currently happen to share values (USB=0, BT=1). Worth collapsing into one canonical definition before a future edit desyncs them.
- Phase 9: not yet tested on real hardware - pairing, reconnection, and report delivery over BLE all need the hardware acceptance checklist run on the XIAO ESP32-S3.
- Phase 8 vs 9 ordering: Phase 8 (hardening) was "not started" when Phase 9 (BLE) was implemented; some Phase 8 items (queue overflow handling, suspend/detach safety) likely also apply to the new BLE TX queue/task and should be revisited together.

## 11. End-of-session checklist
- [ ] Code builds with `idf.py build`
- [ ] Phase acceptance tests run, results noted
- [ ] Status board updated
- [ ] New facts moved into "Verified / unverified"
- [ ] New decisions appended to the decision log
- [ ] Zip/commit of the project state saved
