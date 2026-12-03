#pragma once
#include <stdint.h>
#include "tusb.h"

extern const tusb_desc_device_t usb_device_desc;
extern const uint8_t            usb_config_desc[];
extern const char              *usb_string_desc[];
#define USB_STRING_DESC_COUNT 5
