# CustomKeyboard on XIAO ESP32-S3 - step 1: USB HID bring-up

Goal: prove the USB path. Press the on-board **BOOT** button (GPIO0) and the board types `a`.

## Build and flash (ESP-IDF, esp_tinyusb v2.x)
    idf.py set-target esp32s3
    idf.py build
    # download mode: hold BOOT, tap RESET (or plug USB in while holding BOOT)
    idf.py -p <PORT> flash
    # then tap RESET (or replug): it enumerates as "CustomKeyboard ESP32-S3"

Open any text editor and press BOOT (after boot, GPIO0 is just a normal button).

## Things to know
* The USB-C port is the native USB (GPIO19/20). Once this firmware runs, TinyUSB owns it,
  so the usual serial/JTAG port is gone: to reflash, enter download mode by hand (BOOT + RESET).
* `ESP_LOGx` output goes to UART0 (D6/D7 = GPIO43/44); you need a USB-UART adapter to see it.
  Success is simply the letter appearing.
* Windows caches HID descriptors per VID/PID. If you change `hid_report_desc.h` and the host
  misbehaves, change `idProduct` in `usb_descriptors.c` or remove the device in Device Manager.
* Linux check: `lsusb | grep 303a` and `sudo dmesg | tail`.

## Layout
* `tools/gen_report_desc.py`   regenerates `main/hid_report_desc.h` from the REPORT_DESCRIPTOR in
  `Utils/HIDTransport/bluetooth.py` (keyboard ID 1: 8 B, mouse ID 2: 5 B, media ID 3: 2 B).
* `main/usb_descriptors.c`     device/config/string descriptors + HID callbacks.
* `main/hid_transport.c`       `hid_send(channel, report, len)` - replaces Utils/HIDTransport.
* `main/main.c`                installs the USB stack, BOOT button -> types `a`.
* `tools/gen_keymap.py`        Phase 3: validates the Pi key data and writes `main/keymap_generated.h`.
* `tools/test_gen_keymap.py`   host-side tests for the generator (no hardware).
* `main/engine_core.c/.h`      Phase 4: key engine state machine (port of the Pi's main.py loop; no ESP includes).
* `main/engine.c/.h`           Phase 4: ESP glue (matrix queue -> engine -> HID report FIFO -> TinyUSB).
* `tools/test_engine.py`       builds and runs the host-side engine tests (`tools/test_engine_host.c`).
* `main/keymap_generated.h`    GENERATED (key/modifier/media enums, 7 layers x short/long `{type,arg1,arg2}` cells, combo tables). Never edit by hand.

## Keymap generator (Phase 3)
The Pi files `layers.py`, `combos.py`, `HIDKeyboard/keyboard_keys.py`, `HIDMedia/media_keys.py` are the source of truth.
Copy them (unchanged) to `reference/Utils/` (same sub-folders), or point at the Pi checkout with `--ref` / `CKB_REF`
(a sibling `../CustomKeyboard/Utils` is found automatically).

    python tools/gen_keymap.py            # validate + write main/keymap_generated.h
    python tools/gen_keymap.py --check    # fail if the header is stale (CI)
    python tools/test_gen_keymap.py -v    # round-trip every cell, defect injection, compile check

`idf.py build` runs the generator at configure time: a data error fails the build; if the sources cannot be found the
committed header is used with a warning. Disable with `-DCKB_REGEN_KEYMAP=OFF`.
To change a key, edit the Pi file and re-run the generator. Include `keymap_generated.h` from one `.c` file only (engine.c).
