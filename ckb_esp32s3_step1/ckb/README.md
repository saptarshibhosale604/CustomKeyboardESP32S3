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
