# CustomKeyboard ESP32-S3 Port

Port of the Raspberry Pi 5 CustomKeyboard (Python/HID gadget) to **Seeed XIAO ESP32-S3** using **ESP-IDF (C)** with `esp_tinyusb`.

## Target Hardware: Seeed XIAO ESP32-S3

| Detail | Specification |
|--------|---------------|
| **MCU** | Espressif ESP32-S3 (Xtensa® dual-core 32-bit LX7, up to 240 MHz) |
| **USB** | Native USB 1.1 OTG (Full Speed) — GPIO 19 (D-), GPIO 20 (D+) |
| **Flash** | 8 MB (standard XIAO variant) |
| **PSRAM** | 8 MB (on ESP32-S3R8 variant) |
| **Form Factor** | XIAO (thumb-drive size, 21 × 17.5 mm) |
| **Edge GPIOs** | 11 (D0–D10) |
| **Underside Pads** | 4 (GPIO 39, 40, 41, 42) |
| **Boot Button** | GPIO 0 (active low) |
| **User LED** | GPIO 21 |

## Project Structure

```
CustomKeyboardESP32S3/
├── firmware/                          # Main ESP-IDF project (this is the firmware)
│   ├── main/                     # Application source
│   │   ├── main.c                # Entry point
│   │   ├── matrix.c/h            # Matrix scanner (Phase 2)
│   │   ├── engine.c/h            # Key state engine (Phase 4)
│   │   ├── hid_transport.c/h     # TinyUSB HID reports
│   │   ├── usb_descriptors.c/h   # USB descriptors
│   │   ├── mouse.c/h             # Mouse state machine (Phase 6)
│   │   ├── actions.c/h           # System actions, media, macros
│   │   ├── keymap_generated.h    # Generated from Python source (Phase 3)
│   │   └── hid_report_desc.h     # Generated report descriptor
│   ├── tools/                    # Host-side generation scripts
│   │   ├── gen_keymap.py         # Converts layers.py -> C header
│   │   └── gen_report_desc.py    # Generates HID report descriptor
│   ├── reference/                # Source of truth (copied from original Python project)
│   │   ├── Utils/layers.py
│   │   ├── Utils/combos.py
│   │   ├── HIDKeyboard/keyboard_keys.py
│   │   └── HIDMedia/media_keys.py
│   ├── CMakeLists.txt
│   ├── sdkconfig.defaults        # Version-controlled default config
│   └── README.md
├── docs/
│   └── PHASES.md                 # Phase plan & status (CustomKeyboard_ESP32S3_Phases.md)
├── .gitignore
└── README.md                     # This file
```

## Phase Status

| Phase | Title | Status |
|-------|-------|--------|
| 0 | Decisions & Hardware (Pin Strategy) | ✅ **COMPLETED** |
| 1 | USB HID Bring-up (BOOT button types 'a') | ✅ **VERIFIED ON HARDWARE** |
| 2 | Matrix Scanner | ✅ **VERIFIED ON HARDWARE** (debug build) |
| 3 | Keymap Generator + Validation | ✅ **DONE** (host-side verified, no hardware needed) |
| 4 | Core Engine | ✅ **VERIFIED ON HARDWARE** |
| 5 | Media / Function Combos / System Actions | 🔄 **IMPLEMENTED** (host-side verified; hardware acceptance pending) |
| 6 | Mouse | ⏳ Pending |
| 7 | Gaming Layer, Macros | ⏳ Pending |
| 8 | Hardening & Polish | ⏳ Pending |

## Hardware Pin Map (Phase 0 Decision: Option A)

| Function | GPIO | XIAO Label |
|----------|------|------------|
| Row 0 (Output) | 1 | D0 |
| Row 1 (Output) | 2 | D1 |
| Row 2 (Output) | 3 | D2 |
| Row 3 (Output) | 4 | D3 |
| Col 0 (Input, Pull-Down) | 5 | D4 |
| Col 1 (Input, Pull-Down) | 6 | D5 |
| Col 2 (Input, Pull-Down) | 43 | D6 |
| Col 3 (Input, Pull-Down) | 44 | D7 |
| Col 4 (Input, Pull-Down) | 7 | D8 |
| Col 5 (Input, Pull-Down) | 8 | D9 |
| Col 6 (Input, Pull-Down) | 9 | D10 |
| Col 7 (Input, Pull-Down) | 39 | Underside Pad |
| Col 8 (Input, Pull-Down) | 40 | Underside Pad |
| Col 9 (Input, Pull-Down) | 41 | Underside Pad |

## Building & Flashing


### first time

```bash
cd firmware
# Set up ESP-IDF environment (adjust path as needed)
. $HOME/esp/esp-idf/export.sh   # Linux/macOS
# or
$HOME/esp/esp-idf/export.ps1    # Windows PowerShell
E:/WORK/PROJECT/git/PersonalAssistant/Github/esp-idf/export.ps1

idf.py build

if any error here then:
CustomKeyboardESP32S3\firmware\managed_components\espressif__esp_tinyusb\tinyusb.c =>
esp_err_t tinyusb_remote_wakeup(void) =>
- ESP_RETURN_ON_FALSE(tud_suspended(), ESP_ERR_NOT_ALLOWED, TAG, "USB device is not suspended");
to
+ ESP_RETURN_ON_FALSE(tud_suspended(), ESP_ERR_INVALID_STATE, TAG, "USB device is not suspended");

idf.py flash 
```

### non first time

idf.py build
idf.py flash 

## Development Rules

1. **Python source is truth**: `layers.py`, `combos.py`, `keyboard_keys.py`, `media_keys.py` in `reference/` are never edited by hand. C headers are generated from them.
2. **Single HID sender**: Only the engine task calls `tud_hid_report()`.
3. **No blocking in key path**: All waits become timers or state machines.
4. **Every phase ends with hardware test**.

## License

MIT (or whatever the original project uses)