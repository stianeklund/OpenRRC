/* SPDX-License-Identifier: GPL-3.0-or-later */
/* USB descriptors of the RRC-1258 v2.95 device.
 * Wire constants needed for host interoperability, checked by test_usb_device.
 * Layout of the configuration descriptor (305 bytes, one configuration):
 *   interface 0: HID, endpoints 0x81/0x01 (interrupt, 64 bytes), HID descriptor at offset 18;
 *   interfaces 1+2, 3+4, 5+6, 7+8: four CDC ACM pairs (control interface with notification
 *   endpoint 0x84/0x87/0x8a/0x8d, data interface with bulk 0x05/0x85, 0x08/0x88, 0x0b/0x8b, 0x0e/0x8e). */
#include "usb/usb_descriptors.h"
#include "usb/usb_device.h"

/* Two bytes of a 16-bit field, little-endian as USB sends them. */
#define LE16(x) (uint8_t)((x) & 0xffu), (uint8_t)(((x) >> 8) & 0xffu)
/* One character of an ASCII string as a UTF-16LE code unit. */
#define U16(c) (uint8_t)(c), 0x00

enum {
    /* Descriptor types (USB 2.0 table 9-5, IAD ECN, HID 1.11 section 7.1, CDC 1.2 table 12). */
    DT_DEVICE = 0x01, DT_CONFIGURATION = 0x02, DT_STRING = 0x03, DT_INTERFACE = 0x04, DT_ENDPOINT = 0x05,
    DT_INTERFACE_ASSOCIATION = 0x0b, DT_HID = 0x21, DT_HID_REPORT = 0x22, DT_CS_INTERFACE = 0x24,

    /* Descriptor lengths. */
    LEN_DEVICE = 18, LEN_CONFIGURATION = 9, LEN_INTERFACE = 9, LEN_ENDPOINT = 7, LEN_IAD = 8, LEN_HID = 9,
    LEN_CDC_HEADER = 5, LEN_CDC_CALL_MGMT = 5, LEN_CDC_ACM = 4, LEN_CDC_UNION = 5,

    /* Class codes. */
    CLASS_PER_INTERFACE = 0x00, CLASS_HID = 0x03, CLASS_CDC = 0x02, CLASS_CDC_DATA = 0x0a, CLASS_MISC = 0xef,
    MISC_SUBCLASS_COMMON = 0x02, MISC_PROTOCOL_IAD = 0x01,   /* device uses interface association descriptors */
    CDC_SUBCLASS_ACM = 0x02, CDC_PROTOCOL_AT = 0x01,
    HID_SUBCLASS_NONE = 0x00, HID_PROTOCOL_NONE = 0x00,

    /* CDC functional descriptor subtypes and capabilities. */
    CDC_FD_HEADER = 0x00, CDC_FD_CALL_MGMT = 0x01, CDC_FD_ACM = 0x02, CDC_FD_UNION = 0x06,
    CDC_CALL_MGMT_SELF = 0x01,        /* the device handles call management itself */
    CDC_ACM_LINE_CODING = 0x02,       /* Set/Get_Line_Coding, Set_Control_Line_State, Serial_State */

    /* Endpoint attributes. */
    EP_BULK = 0x02, EP_INTERRUPT = 0x03, EP_IN = 0x80,

    /* Configuration attributes: bit 7 is reserved and always set. */
    CONFIG_ATTR_RESERVED = 0x80, CONFIG_ATTR_SELF_POWERED = 0x40,

    /* Device identity. */
    VENDOR_ID = 0x1e3b, PRODUCT_ID = 0x1258, DEVICE_RELEASE = 0x5f02,
    STR_NONE = 0, STR_MANUFACTURER = 1, STR_PRODUCT = 2, STR_SERIAL = 3, STR_HID = 4,

    /* Endpoint sizes and polling intervals (ms for full speed). */
    HID_EP_PACKET = 64, HID_EP_INTERVAL = 1,
    CDC_NOTIFY_PACKET = 16, CDC_NOTIFY_INTERVAL = 10, CDC_BULK_PACKET = 64,
    MAX_POWER_2MA = 100,              /* 200 mA */

    LEN_CDC_FUNCTION = LEN_IAD + LEN_INTERFACE + LEN_CDC_HEADER + LEN_CDC_CALL_MGMT + LEN_CDC_ACM + LEN_CDC_UNION
                       + LEN_ENDPOINT + LEN_INTERFACE + 2 * LEN_ENDPOINT,
};

_Static_assert((int)LEN_DEVICE == USB_DEVICE_DESC_LEN, "device descriptor length");
_Static_assert((int)(LEN_CONFIGURATION + LEN_INTERFACE) == USB_HID_CLASS_DESC_OFFSET, "HID descriptor offset");
_Static_assert((int)LEN_HID == USB_HID_CLASS_DESC_LEN, "HID descriptor length");
_Static_assert((int)(LEN_CONFIGURATION + LEN_INTERFACE + LEN_HID + 2 * LEN_ENDPOINT + USB_CDC_FUNCTION_COUNT * LEN_CDC_FUNCTION)
                   == USB_CONFIG_DESC_LEN,
               "configuration descriptor length");

const uint8_t usb_device_descriptor[] = {
    LEN_DEVICE, DT_DEVICE,
    LE16(0x0200),                     /* bcdUSB 2.0 */
    CLASS_MISC, MISC_SUBCLASS_COMMON, MISC_PROTOCOL_IAD,
    64,                               /* bMaxPacketSize0 */
    LE16(VENDOR_ID), LE16(PRODUCT_ID), LE16(DEVICE_RELEASE),
    STR_MANUFACTURER, STR_PRODUCT, STR_SERIAL,
    1,                                /* bNumConfigurations */
};

/* CDC ACM function `n`: association, control interface with its functional descriptors and notification
 * endpoint, then the data interface with its bulk pair. */
#define CDC_ACM_FUNCTION(n) CDC_ACM_FUNCTION_(USB_CDC_CTRL_INTERFACE(n), USB_CDC_DATA_INTERFACE(n),                \
                                              USB_CDC_NOTIFY_EP(n), USB_CDC_BULK_OUT_EP(n), USB_CDC_BULK_IN_EP(n))
#define CDC_ACM_FUNCTION_(ctrl_if, data_if, notify_ep, bulk_out_ep, bulk_in_ep)                                    \
    LEN_IAD, DT_INTERFACE_ASSOCIATION, (ctrl_if), 2, CLASS_CDC, CDC_SUBCLASS_ACM, CDC_PROTOCOL_AT, STR_NONE,       \
    LEN_INTERFACE, DT_INTERFACE, (ctrl_if), 0, 1, CLASS_CDC, CDC_SUBCLASS_ACM, CDC_PROTOCOL_AT, STR_NONE,          \
    LEN_CDC_HEADER, DT_CS_INTERFACE, CDC_FD_HEADER, LE16(0x0110),               /* CDC 1.10 */                    \
    LEN_CDC_CALL_MGMT, DT_CS_INTERFACE, CDC_FD_CALL_MGMT, CDC_CALL_MGMT_SELF, (data_if),                          \
    LEN_CDC_ACM, DT_CS_INTERFACE, CDC_FD_ACM, CDC_ACM_LINE_CODING,                                                \
    LEN_CDC_UNION, DT_CS_INTERFACE, CDC_FD_UNION, (ctrl_if), (data_if),                                           \
    LEN_ENDPOINT, DT_ENDPOINT, (notify_ep), EP_INTERRUPT, LE16(CDC_NOTIFY_PACKET), CDC_NOTIFY_INTERVAL,          \
    LEN_INTERFACE, DT_INTERFACE, (data_if), 0, 2, CLASS_CDC_DATA, 0, 0, STR_NONE,                                 \
    LEN_ENDPOINT, DT_ENDPOINT, (bulk_out_ep), EP_BULK, LE16(CDC_BULK_PACKET), 0,                                  \
    LEN_ENDPOINT, DT_ENDPOINT, (bulk_in_ep), EP_BULK, LE16(CDC_BULK_PACKET), 0

const uint8_t usb_config_descriptor[] = {
    LEN_CONFIGURATION, DT_CONFIGURATION, LE16(USB_CONFIG_DESC_LEN),
    USB_INTERFACE_COUNT,              /* HID + four CDC pairs */
    1,                                /* bConfigurationValue */
    STR_NONE,
    CONFIG_ATTR_RESERVED | CONFIG_ATTR_SELF_POWERED,
    MAX_POWER_2MA,

    /* Interface 0: vendor HID channel (Setup Manager, firmware upload). */
    LEN_INTERFACE, DT_INTERFACE, 0, 0, 2, CLASS_HID, HID_SUBCLASS_NONE, HID_PROTOCOL_NONE, STR_HID,
    LEN_HID, DT_HID, LE16(0x0100) /* HID 1.00 */, 0 /* no country */, 1, DT_HID_REPORT, LE16(USB_HID_REPORT_DESC_LEN),
    LEN_ENDPOINT, DT_ENDPOINT, EP_IN | 0x01, EP_INTERRUPT, LE16(HID_EP_PACKET), HID_EP_INTERVAL,
    LEN_ENDPOINT, DT_ENDPOINT, 0x01, EP_INTERRUPT, LE16(HID_EP_PACKET), HID_EP_INTERVAL,

    /* Interfaces 1..8: four CDC ACM ports. */
    CDC_ACM_FUNCTION(0),
    CDC_ACM_FUNCTION(1),
    CDC_ACM_FUNCTION(2),
    CDC_ACM_FUNCTION(3),
};

/* Short HID items (HID 1.11 section 6.2.2.2): prefix byte = tag | type | data size. */
#define HID_USAGE_PAGE16(x)   0x06, LE16(x)
#define HID_USAGE(x)          0x09, (x)
#define HID_COLLECTION(x)     0xa1, (x)
#define HID_END_COLLECTION    0xc0
#define HID_LOGICAL_MIN(x)    0x15, (x)
#define HID_LOGICAL_MAX16(x)  0x26, LE16(x)    /* two bytes: logical values are signed */
#define HID_REPORT_COUNT(x)   0x95, (x)
#define HID_REPORT_SIZE(x)    0x75, (x)
#define HID_INPUT(x)          0x81, (x)
#define HID_OUTPUT(x)         0x91, (x)

enum { HID_APPLICATION = 0x01, HID_DATA_ARRAY_ABS = 0x00 };

/* One 64-byte input report and one 64-byte output report on a vendor usage page. */
const uint8_t usb_hid_report_descriptor[] = {
    HID_USAGE_PAGE16(0xffa0),
    HID_USAGE(0x01),
    HID_COLLECTION(HID_APPLICATION),
        HID_USAGE(0x03),
        HID_LOGICAL_MIN(0),
        HID_LOGICAL_MAX16(255),
        HID_REPORT_COUNT(64),
        HID_REPORT_SIZE(8),
        HID_INPUT(HID_DATA_ARRAY_ABS),

        HID_USAGE(0x04),
        HID_LOGICAL_MIN(0),
        HID_LOGICAL_MAX16(255),
        HID_REPORT_COUNT(64),
        HID_REPORT_SIZE(8),
        HID_OUTPUT(HID_DATA_ARRAY_ABS),
    HID_END_COLLECTION,
};

/* String descriptors: wire text exactly as v2.95 sends it. */
#define STRING_DESC_LEN(chars) (2 + 2 * (chars))

const uint8_t usb_string_language[] = {
    STRING_DESC_LEN(1), DT_STRING, LE16(0x0409),   /* English (United States) */
};
const uint8_t usb_string_manufacturer[] = {
    STRING_DESC_LEN(15), DT_STRING,
    U16('M'), U16('I'), U16('C'), U16('R'), U16('O'), U16('B'), U16('I'), U16('T'),
    U16(' '), U16('2'), U16('.'), U16('0'), U16(' '), U16('A'), U16('B'),
};
const uint8_t usb_string_product[] = {
    STRING_DESC_LEN(15), DT_STRING,
    U16('1'), U16('2'), U16('5'), U16('8'), U16(' '),
    U16('R'), U16('e'), U16('m'), U16('o'), U16('t'), U16('e'), U16(' '), U16('R'), U16('i'), U16('g'),
};
const uint8_t usb_string_fixed_serial[] = {
    STRING_DESC_LEN(12), DT_STRING,
    U16('1'), U16('2'), U16('5'), U16('8'),
    U16('1'), U16('2'), U16('3'), U16('4'), U16('5'), U16('6'), U16('7'), U16('8'),
};
const uint8_t usb_string_hid[] = {
    STRING_DESC_LEN(3), DT_STRING, U16('H'), U16('I'), U16('D'),
};

const uint8_t *usb_string_descriptor(unsigned index, bool fixed_serial, uint32_t serial,
                                     uint8_t scratch[USB_SERIAL_DESC_LEN])
{
    switch (index) {
    case 0: return usb_string_language;
    case 1: return usb_string_manufacturer;
    case 2: return usb_string_product;
    case 4: return usb_string_hid;
    case 3: break;
    default: return NULL;
    }
    if (fixed_serial) {
        return usb_string_fixed_serial;
    }
    /* The first eight characters of "%08lu", formatted by hand: this runs in the USB interrupt on every enumeration, and
     * newlib's snprintf there took about 600 bytes of the 1536-byte IRQ stack. */
    char digits[10];
    size_t n = 0;
    do {
        digits[n++] = (char)('0' + serial % 10u);
        serial /= 10u;
    } while (serial != 0);
    while (n < 8) {
        digits[n++] = '0';
    }
    char ordered[8];
    for (size_t i = 0; i < 8; ++i) {
        ordered[i] = digits[n - 1 - i];   /* most significant first; longer values keep their leading eight digits */
    }
    const char *text[2] = {"1258", ordered};
    size_t out = 2;
    scratch[0] = USB_SERIAL_DESC_LEN;
    scratch[1] = 3;
    for (size_t part = 0; part < 2; ++part) {
        size_t count = part == 0 ? 4 : 8;
        for (size_t i = 0; i < count; ++i) {
            scratch[out++] = (uint8_t)text[part][i];
            scratch[out++] = 0;
        }
    }
    return scratch;
}
