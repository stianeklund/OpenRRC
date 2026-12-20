/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Static USB descriptors and the run-time serial number string. */
#ifndef RRC_USB_DESCRIPTORS_H
#define RRC_USB_DESCRIPTORS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    USB_DEVICE_DESC_LEN = 18,
    USB_CONFIG_DESC_LEN = 305,
    USB_HID_REPORT_DESC_LEN = 34,
    USB_HID_CLASS_DESC_OFFSET = 18,   /* the 9-byte HID descriptor inside the configuration */
    USB_HID_CLASS_DESC_LEN = 9,
    USB_STRING_COUNT = 5,
    USB_SERIAL_DESC_LEN = 26,         /* "1258" + 8 digits as UTF-16LE, plus the 2-byte header */
    USB_CDC_FUNCTION_COUNT = 4,
};

/* Interface and endpoint numbers of CDC ACM function `n` (0..3, in descriptor order): interfaces 1+2, 3+4, 5+6,
 * 7+8; notification endpoint 0x84, 0x87, 0x8a, 0x8d; bulk pair 0x05/0x85, 0x08/0x88, 0x0b/0x8b, 0x0e/0x8e. */
#define USB_CDC_CTRL_INTERFACE(n) (1 + 2 * (n))
#define USB_CDC_DATA_INTERFACE(n) (2 + 2 * (n))
#define USB_CDC_NOTIFY_EP(n)      (0x80 | (4 + 3 * (n)))
#define USB_CDC_BULK_OUT_EP(n)    (5 + 3 * (n))
#define USB_CDC_BULK_IN_EP(n)     (0x80 | (5 + 3 * (n)))

extern const uint8_t usb_device_descriptor[USB_DEVICE_DESC_LEN];
extern const uint8_t usb_config_descriptor[USB_CONFIG_DESC_LEN];
extern const uint8_t usb_hid_report_descriptor[USB_HID_REPORT_DESC_LEN];
extern const uint8_t usb_string_language[4];
extern const uint8_t usb_string_manufacturer[32];
extern const uint8_t usb_string_product[32];
extern const uint8_t usb_string_fixed_serial[USB_SERIAL_DESC_LEN];
extern const uint8_t usb_string_hid[8];

/* String descriptor `index` (0..4), or NULL for index >= 5 (v2.95 answers those with an
 * empty data stage). Index 3 is `usb_string_fixed_serial` when `fixed_serial`, else built into
 * `scratch` from `serial` as "1258" + the first eight characters of "%08lu". */
const uint8_t *usb_string_descriptor(unsigned index, bool fixed_serial, uint32_t serial,
                                     uint8_t scratch[USB_SERIAL_DESC_LEN]);

#endif
