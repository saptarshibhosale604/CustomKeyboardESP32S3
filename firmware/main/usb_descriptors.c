// USB descriptors + the three HID callbacks TinyUSB requires.
// One composite HID interface carries keyboard (ID 1), mouse (ID 2), media (ID 3).
#include "usb_descriptors.h"
#include "hid_report_desc.h"
#include "class/hid/hid_device.h"

// ---- Device descriptor ------------------------------------------------------
// VID 0x303A is Espressif's; fine for development on your own desk only.
// If you ever distribute this, use your own VID/PID.
// Windows caches HID descriptors per VID/PID: if you change the report descriptor
// and the host acts strange, change the PID (or remove the device in Device Manager).
const tusb_desc_device_t usb_device_desc = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = 0x00,          // class is defined per interface (HID)
    .bDeviceSubClass    = 0x00,
    .bDeviceProtocol    = 0x00,
    .bMaxPacketSize0    = 64,
    .idVendor           = 0x303A,
    .idProduct          = 0x4004,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01,
};

// ---- Configuration descriptor: 1 interface (HID), 1 interrupt-IN endpoint ----
#define ITF_NUM_HID        0
#define ITF_NUM_TOTAL      1
#define EPNUM_HID_IN       0x81
#define HID_EP_SIZE        16          // >= largest report (1 ID byte + 8)
#define HID_POLL_MS        1
#define CONFIG_TOTAL_LEN   (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN)

const uint8_t usb_config_desc[] = {
    // config number, interface count, string index, total length, attributes, max mA
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),
    // interface, string index, boot protocol (none: composite), report desc len, EP in, EP size, poll ms
    TUD_HID_DESCRIPTOR(ITF_NUM_HID, 4, HID_ITF_PROTOCOL_NONE, HID_REPORT_DESCRIPTOR_LEN,
                       EPNUM_HID_IN, HID_EP_SIZE, HID_POLL_MS),
};

// ---- Strings ---------------------------------------------------------------
// Index 3 (serial) = NULL -> esp_tinyusb fills it from the chip's eFuse MAC.
const char *usb_string_desc[USB_STRING_DESC_COUNT] = {
    (char[]){0x09, 0x04},   // 0: language = English (0x0409)
    "CustomKeyboard",       // 1: manufacturer
    "CustomKeyboard ESP32-S3", // 2: product
    NULL,                   // 3: serial
    "Keyboard+Mouse+Media", // 4: HID interface
};

// ---- HID callbacks (required by TinyUSB) -----------------------------------
uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return hid_report_descriptor;
}

// Host asks for a report: we never need to answer.
uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                               uint8_t *buffer, uint16_t reqlen)
{
    (void)instance; (void)report_id; (void)report_type; (void)buffer; (void)reqlen;
    return 0;
}

// Host sends a report: the only one is the keyboard LED byte (Caps/Num/Scroll lock).
// Ignored for now; step 2+ can light an LED from it.
void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                           uint8_t const *buffer, uint16_t bufsize)
{
    (void)instance; (void)report_id; (void)report_type; (void)buffer; (void)bufsize;
}
