/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for usb_descriptors.c and usb_device.c: USB descriptors, endpoint mapping, and the EP0 control state machine against a fake HAL. */
#include <stdio.h>

#include "fw_usb_vectors.h"
#include "test.h"
#include "usb/usb_descriptors.h"
#include "usb/usb_device.h"

#define MAX_WRITES 16
#define MAX_REALIZED 32

struct fake {
    int writes;
    size_t write_len[MAX_WRITES];
    uint8_t write_data[MAX_WRITES][64];
    int stalls;
    int address_calls;
    uint8_t address;
    int configured_calls;
    bool configured;
    int realized;
    uint8_t realized_ep[MAX_REALIZED];
    uint16_t realized_max[MAX_REALIZED];
    int disabled;
    uint8_t halt_ep;
    bool halt_value;
    int halt_calls;
    bool fail_write;
};

static bool f_write(void *ctx, const uint8_t *data, size_t len)
{
    struct fake *f = ctx;
    if (f->fail_write) {
        return false;
    }
    CHECK(f->writes < MAX_WRITES);
    CHECK(len <= 64);
    f->write_len[f->writes] = len;
    if (len != 0) {
        memcpy(f->write_data[f->writes], data, len);
    }
    ++f->writes;
    return true;
}

static bool f_stall(void *ctx) { ++((struct fake *)ctx)->stalls; return true; }

static bool f_address(void *ctx, uint8_t a)
{
    struct fake *f = ctx;
    ++f->address_calls;
    f->address = a;
    return true;
}

static bool f_configured(void *ctx, bool on)
{
    struct fake *f = ctx;
    ++f->configured_calls;
    f->configured = on;
    return true;
}

static bool f_realize(void *ctx, uint8_t ep, uint16_t max)
{
    struct fake *f = ctx;
    CHECK(f->realized < MAX_REALIZED);
    f->realized_ep[f->realized] = ep;
    f->realized_max[f->realized] = max;
    ++f->realized;
    return true;
}

static bool f_disable(void *ctx, uint8_t ep) { (void)ep; ++((struct fake *)ctx)->disabled; return true; }

static bool f_halt(void *ctx, uint8_t ep, bool halt)
{
    struct fake *f = ctx;
    f->halt_ep = ep;
    f->halt_value = halt;
    ++f->halt_calls;
    return true;
}

struct fake_class {
    struct fake *fake;
    enum usb_class_result result;
    uint8_t in[200];
    size_t in_len;
    int done_calls;
    size_t done_len;
    uint8_t done_data[64];
    bool done_result;
    struct usb_setup last;
};

static enum usb_class_result c_setup(void *ctx, const struct usb_setup *s, struct usb_class_xfer *x)
{
    struct fake_class *c = ctx;
    c->last = *s;
    x->in = c->in;
    x->in_len = c->in_len;
    return c->result;
}

static bool c_done(void *ctx, const struct usb_setup *s, const uint8_t *data, size_t len)
{
    struct fake_class *c = ctx;
    (void)s;
    ++c->done_calls;
    c->done_len = len;
    memcpy(c->done_data, data, len);
    return c->done_result;
}

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static void make_setup(uint8_t raw[8], unsigned type, unsigned req, unsigned value, unsigned index, unsigned len)
{
    raw[0] = (uint8_t)type;
    raw[1] = (uint8_t)req;
    put16(raw + 2, value);
    put16(raw + 4, index);
    put16(raw + 6, len);
}

static bool send(struct usb_device *d, unsigned type, unsigned req, unsigned value, unsigned index, unsigned len)
{
    uint8_t raw[8];
    make_setup(raw, type, req, value, index, len);
    return usb_device_handle_setup(d, raw);
}

static void setup_device(struct usb_device *d, struct fake *f, struct fake_class *c, bool fixed_serial,
                         uint32_t serial)
{
    struct usb_device_hal hal = {f, f_write, f_stall, f_address, f_configured, f_realize, f_disable, f_halt, NULL, NULL};
    struct usb_class_ops cls = {c, c_setup, c_done};
    struct usb_device_config cfg = {fixed_serial, serial};
    memset(f, 0, sizeof *f);
    memset(c, 0, sizeof *c);
    c->fake = f;
    c->done_result = true;
    usb_device_init(d, &hal, c != NULL ? &cls : NULL, &cfg);
    usb_device_bus_reset(d);
}

static void test_descriptors_match_reference(void)
{
    CHECK_EQ_INT(sizeof fw_usb_device_desc, USB_DEVICE_DESC_LEN);
    CHECK(memcmp(fw_usb_device_desc, usb_device_descriptor, USB_DEVICE_DESC_LEN) == 0);
    CHECK_EQ_INT(FW_USB_CONFIG_TOTAL_LENGTH, USB_CONFIG_DESC_LEN);
    CHECK(memcmp(fw_usb_config_desc, usb_config_descriptor, USB_CONFIG_DESC_LEN) == 0);
    CHECK_EQ_INT(sizeof fw_usb_hid_report_desc, USB_HID_REPORT_DESC_LEN);
    CHECK(memcmp(fw_usb_hid_report_desc, usb_hid_report_descriptor, USB_HID_REPORT_DESC_LEN) == 0);
    CHECK(memcmp(fw_usb_string0_desc, usb_string_language, sizeof fw_usb_string0_desc) == 0);
    CHECK(memcmp(fw_usb_string1_desc, usb_string_manufacturer, sizeof fw_usb_string1_desc) == 0);
    CHECK(memcmp(fw_usb_string2_desc, usb_string_product, sizeof fw_usb_string2_desc) == 0);
    CHECK(memcmp(fw_usb_string4_desc, usb_string_hid, sizeof fw_usb_string4_desc) == 0);
    CHECK(memcmp(fw_usb_fixed_serial_desc, usb_string_fixed_serial, USB_SERIAL_DESC_LEN) == 0);
    CHECK(usb_config_descriptor[USB_HID_CLASS_DESC_OFFSET + 1] == 0x21);
    CHECK_EQ_INT(USB_HID_REPORT_DESC_LEN, usb_config_descriptor[USB_HID_CLASS_DESC_OFFSET + 7]);
}

static void test_serial_string(void)
{
    uint8_t scratch[USB_SERIAL_DESC_LEN];
    const uint8_t *s = usb_string_descriptor(3, true, 99, scratch);
    CHECK(s == usb_string_fixed_serial);
    s = usb_string_descriptor(3, false, 12345678, scratch);
    CHECK(s == scratch);
    /* Same layout as the fixed string: header and the UTF-16 prefix "1258". */
    CHECK(memcmp(s, fw_usb_fixed_serial_desc, 10) == 0);
    const char *digits = "12345678";
    for (int i = 0; i < 8; ++i) {
        CHECK_EQ_INT(digits[i], s[10 + 2 * i]);
        CHECK_EQ_INT(0, s[11 + 2 * i]);
    }
    /* The fixed serial of the image is exactly this, i.e. the format is "1258" + "%08lu". */
    CHECK(memcmp(s, fw_usb_fixed_serial_desc, USB_SERIAL_DESC_LEN) == 0);
    s = usb_string_descriptor(3, false, 42, scratch);
    CHECK_EQ_INT('0', s[10]);
    CHECK_EQ_INT('4', s[10 + 2 * 6]);
    CHECK_EQ_INT('2', s[10 + 2 * 7]);
    /* More than eight digits: the first eight characters, no truncation of the high digits. */
    s = usb_string_descriptor(3, false, 4294967295u, scratch);
    CHECK_EQ_INT('4', s[10]);
    CHECK_EQ_INT('9', s[10 + 2 * 2]);
    CHECK_EQ_INT('2', s[10 + 2 * 7]);
    CHECK(usb_string_descriptor(5, false, 0, scratch) == NULL);
    CHECK(usb_string_descriptor(0, false, 0, scratch) == usb_string_language);
}

static void test_endpoint_mapping(void)
{
    const struct usb_ep_config *eps = usb_boot_endpoints();
    for (int i = 0; i < USB_BOOT_ENDPOINT_COUNT; ++i) {
        CHECK_EQ_INT(fw_usb_boot_eps[i].physical_index, usb_physical_endpoint(eps[i].address));
        CHECK_EQ_INT(fw_usb_boot_eps[i].max_packet, eps[i].max_packet);
        CHECK_EQ_INT(eps[i].address, usb_endpoint_address(fw_usb_boot_eps[i].physical_index));
    }
    CHECK_EQ_INT(0, usb_physical_endpoint(0x00));
    CHECK_EQ_INT(1, usb_physical_endpoint(0x80));
    CHECK_EQ_INT(23, usb_physical_endpoint(0x8b));
    /* Every endpoint of the configuration is in the boot list, and has a handler in the firmware
     * table; endpoint zero is the only boot entry that is not in the configuration. */
    int found = 0;
    for (size_t pos = 0; pos < sizeof fw_usb_config_desc; pos += fw_usb_config_desc[pos]) {
        if (fw_usb_config_desc[pos + 1] != 5) {
            continue;
        }
        uint8_t ep = fw_usb_config_desc[pos + 2];
        int in_list = 0;
        for (int i = 0; i < USB_BOOT_ENDPOINT_COUNT; ++i) {
            if (eps[i].address == ep) {
                ++in_list;
                CHECK_EQ_INT(eps[i].max_packet, fw_usb_config_desc[pos + 4] | (fw_usb_config_desc[pos + 5] << 8));
            }
        }
        CHECK_EQ_INT(1, in_list);
        CHECK(fw_usb_ep_handler_present[ep & 15]);
        ++found;
    }
    CHECK_EQ_INT(USB_BOOT_ENDPOINT_COUNT - 2, found);
    CHECK(fw_usb_ep_handler_present[0]);
}

static void test_get_descriptor_device(void)
{
    struct usb_device d; struct fake f; struct fake_class c;
    setup_device(&d, &f, &c, false, 0);
    CHECK(send(&d, 0x80, 6, 0x0100, 0, 64));
    CHECK_EQ_INT(1, f.writes);
    CHECK_EQ_INT(18, f.write_len[0]);
    CHECK(memcmp(f.write_data[0], fw_usb_device_desc, 18) == 0);
    /* The data ended in a short packet: no extra packet, then the host's status. */
    CHECK(usb_device_ep0_in_complete(&d));
    CHECK_EQ_INT(1, f.writes);
    CHECK_EQ_INT(USB_EP0_STATUS_OUT, d.phase);
    CHECK(usb_device_ep0_out(&d, NULL, 0));
    CHECK_EQ_INT(USB_EP0_IDLE, d.phase);
    /* wLength smaller than the descriptor. */
    f.writes = 0;
    CHECK(send(&d, 0x80, 6, 0x0100, 0, 8));
    CHECK_EQ_INT(8, f.write_len[0]);
    CHECK(usb_device_ep0_in_complete(&d));
    CHECK_EQ_INT(1, f.writes);
    CHECK_EQ_INT(0, f.stalls);
}

static void test_get_descriptor_config_chunking(void)
{
    struct usb_device d; struct fake f; struct fake_class c;
    setup_device(&d, &f, &c, false, 0);
    CHECK(send(&d, 0x80, 6, 0x0200, 0, 255));
    CHECK(send(&d, 0x80, 6, 0x0200, 0, 1023));
    const size_t expect[] = {64, 64, 64, 64, 49};
    size_t total = 0;
    f.writes = 0;
    CHECK(send(&d, 0x80, 6, 0x0200, 0, 1023));
    for (int i = 0; i < 5; ++i) {
        CHECK_EQ_INT(i + 1, f.writes);
        CHECK_EQ_INT(expect[i], f.write_len[i]);
        CHECK(memcmp(f.write_data[i], fw_usb_config_desc + total, expect[i]) == 0);
        total += expect[i];
        CHECK(usb_device_ep0_in_complete(&d));
    }
    CHECK_EQ_INT(305, total);
    CHECK_EQ_INT(5, f.writes);                  /* 305 % 64 != 0: no terminating ZLP */
    CHECK_EQ_INT(USB_EP0_STATUS_OUT, d.phase);
    /* A new SETUP while a transfer is under way restarts everything. */
    f.writes = 0;
    CHECK(send(&d, 0x80, 6, 0x0200, 0, 1023));
    CHECK(send(&d, 0x80, 6, 0x0100, 0, 18));
    CHECK_EQ_INT(2, f.writes);
    CHECK(usb_device_ep0_in_complete(&d));
    CHECK_EQ_INT(2, f.writes);
    /* wLength 9: the configuration header only. */
    f.writes = 0;
    CHECK(send(&d, 0x80, 6, 0x0200, 0, 9));
    CHECK_EQ_INT(9, f.write_len[0]);
    CHECK(memcmp(f.write_data[0], fw_usb_config_desc, 9) == 0);
}

static void test_zero_length_packet_rule(void)
{
    struct usb_device d; struct fake f; struct fake_class c;
    setup_device(&d, &f, &c, false, 0);
    c.result = USB_CLASS_DATA_IN;
    c.in_len = 64;
    memset(c.in, 0x5a, 64);
    /* Exactly one packet and wLength == 64: complete, no ZLP. */
    CHECK(send(&d, 0xa1, 1, 0, 1, 64));
    CHECK_EQ_INT(1, f.writes);
    CHECK(usb_device_ep0_in_complete(&d));
    CHECK_EQ_INT(1, f.writes);
    /* wLength larger and the data an exact multiple of 64: a ZLP tells the host it ended. */
    f.writes = 0;
    CHECK(send(&d, 0xa1, 1, 0, 1, 100));
    CHECK_EQ_INT(1, f.writes);
    CHECK(usb_device_ep0_in_complete(&d));
    CHECK_EQ_INT(2, f.writes);
    CHECK_EQ_INT(0, f.write_len[1]);
    CHECK(usb_device_ep0_in_complete(&d));
    CHECK_EQ_INT(2, f.writes);
    /* Empty data with wLength > 0: just the ZLP. */
    f.writes = 0;
    c.in_len = 0;
    CHECK(send(&d, 0xa1, 1, 0, 1, 7));
    CHECK_EQ_INT(1, f.writes);
    CHECK_EQ_INT(0, f.write_len[0]);
    /* wLength 0: nothing to send, wait for the status. */
    f.writes = 0;
    CHECK(send(&d, 0xa1, 1, 0, 1, 0));
    CHECK_EQ_INT(0, f.writes);
    CHECK_EQ_INT(USB_EP0_STATUS_OUT, d.phase);
}

static void test_strings_and_hid_descriptors(void)
{
    struct usb_device d; struct fake f; struct fake_class c;
    setup_device(&d, &f, &c, true, 0);
    CHECK(send(&d, 0x80, 6, 0x0300, 0, 255));
    CHECK_EQ_INT(4, f.write_len[0]);
    CHECK(memcmp(f.write_data[0], fw_usb_string0_desc, 4) == 0);
    f.writes = 0;
    CHECK(send(&d, 0x80, 6, 0x0301, 0x409, 255));
    CHECK_EQ_INT(32, f.write_len[0]);
    CHECK(memcmp(f.write_data[0], fw_usb_string1_desc, 32) == 0);
    f.writes = 0;
    CHECK(send(&d, 0x80, 6, 0x0303, 0, 255));
    CHECK_EQ_INT(26, f.write_len[0]);
    CHECK(memcmp(f.write_data[0], fw_usb_fixed_serial_desc, 26) == 0);
    f.writes = 0;
    CHECK(send(&d, 0x80, 6, 0x0305, 0, 255));          /* unknown string index: empty data stage */
    CHECK_EQ_INT(1, f.writes);
    CHECK_EQ_INT(0, f.write_len[0]);
    CHECK_EQ_INT(0, f.stalls);
    f.writes = 0;
    CHECK(send(&d, 0x81, 6, 0x2100, 0, 255));          /* HID descriptor */
    CHECK_EQ_INT(9, f.write_len[0]);
    CHECK(memcmp(f.write_data[0], fw_usb_config_desc + 18, 9) == 0);
    f.writes = 0;
    CHECK(send(&d, 0x81, 6, 0x2200, 0, 255));          /* HID report descriptor */
    CHECK_EQ_INT(34, f.write_len[0]);
    CHECK(memcmp(f.write_data[0], fw_usb_hid_report_desc, 34) == 0);
    CHECK_EQ_INT(0, f.stalls);
    /* Stalled: device qualifier, configuration 1, HID descriptor of another interface, wrong type. */
    CHECK(!send(&d, 0x80, 6, 0x0600, 0, 10));
    CHECK(!send(&d, 0x80, 6, 0x0201, 0, 255));
    CHECK(!send(&d, 0x81, 6, 0x2200, 1, 255));
    CHECK(!send(&d, 0x80, 6, 0x0700, 0, 255));
    CHECK(!send(&d, 0x80, 6, 0x2200, 0, 255));
    CHECK_EQ_INT(5, f.stalls);
    /* Dynamic serial. */
    setup_device(&d, &f, &c, false, 12345678);
    CHECK(send(&d, 0x80, 6, 0x0303, 0, 255));
    CHECK(memcmp(f.write_data[0], fw_usb_fixed_serial_desc, 26) == 0);
}

static void test_set_address(void)
{
    struct usb_device d; struct fake f; struct fake_class c;
    setup_device(&d, &f, &c, false, 0);
    CHECK(send(&d, 0x00, 5, 5, 0, 0));
    CHECK_EQ_INT(1, f.writes);
    CHECK_EQ_INT(0, f.write_len[0]);
    CHECK_EQ_INT(0, f.address_calls);              /* only after the status packet went out */
    CHECK(usb_device_ep0_in_complete(&d));
    CHECK_EQ_INT(1, f.address_calls);
    CHECK_EQ_INT(5, f.address);
    CHECK_EQ_INT(5, d.address);
    CHECK(usb_device_ep0_in_complete(&d));
    CHECK_EQ_INT(1, f.address_calls);
    /* A new SETUP before the status completes cancels the address change. */
    CHECK(send(&d, 0x00, 5, 9, 0, 0));
    CHECK(send(&d, 0x80, 6, 0x0100, 0, 18));
    CHECK(usb_device_ep0_in_complete(&d));
    CHECK_EQ_INT(1, f.address_calls);
    CHECK(!send(&d, 0x00, 5, 200, 0, 0));          /* address > 127 */
    CHECK(!send(&d, 0x01, 5, 3, 0, 0));            /* wrong recipient */
}

static void test_configuration(void)
{
    struct usb_device d; struct fake f; struct fake_class c;
    setup_device(&d, &f, &c, false, 0);
    CHECK(!usb_device_configured(&d));
    CHECK(send(&d, 0x80, 8, 0, 0, 1));
    CHECK_EQ_INT(0, f.write_data[0][0]);
    CHECK(!send(&d, 0x81, 10, 0, 3, 1));           /* GET_INTERFACE before configuration */
    CHECK(!send(&d, 0x00, 9, 2, 0, 0));            /* no such configuration */
    CHECK_EQ_INT(0, f.configured_calls);

    f.writes = 0;
    CHECK(send(&d, 0x00, 9, 1, 0, 0));
    CHECK(usb_device_configured(&d));
    CHECK(f.configured);
    CHECK_EQ_INT(0, f.write_len[0]);
    /* The 14 endpoints of the configuration, in descriptor order, with their maximum packet sizes. */
    CHECK_EQ_INT(14, f.realized);
    int n = 0;
    for (size_t pos = 0; pos < sizeof fw_usb_config_desc; pos += fw_usb_config_desc[pos]) {
        if (fw_usb_config_desc[pos + 1] == 5) {
            CHECK_EQ_INT(fw_usb_config_desc[pos + 2], f.realized_ep[n]);
            CHECK_EQ_INT(fw_usb_config_desc[pos + 4], f.realized_max[n]);
            ++n;
        }
    }
    CHECK_EQ_INT(14, n);
    CHECK(d.self_powered);                         /* bmAttributes 0xc0 */

    f.writes = 0;
    CHECK(send(&d, 0x80, 8, 0, 0, 1));
    CHECK_EQ_INT(1, f.write_data[0][0]);
    f.writes = 0;
    CHECK(send(&d, 0x80, 0, 0, 0, 2));             /* device status: self powered */
    CHECK_EQ_INT(2, f.write_len[0]);
    CHECK_EQ_INT(1, f.write_data[0][0]);
    CHECK_EQ_INT(0, f.write_data[0][1]);
    f.writes = 0;
    CHECK(send(&d, 0x81, 10, 0, 8, 1));
    CHECK_EQ_INT(0, f.write_data[0][0]);
    CHECK(!send(&d, 0x81, 10, 0, 9, 1));           /* interface 9 does not exist */
    CHECK(send(&d, 0x01, 11, 0, 8, 0));            /* SET_INTERFACE alt 0 */
    CHECK(!send(&d, 0x01, 11, 1, 8, 0));           /* no alternate setting 1 */
    CHECK(!send(&d, 0x01, 11, 0, 12, 0));
    f.writes = 0;
    CHECK(send(&d, 0x81, 0, 0, 3, 2));             /* interface status */
    CHECK_EQ_INT(2, f.write_len[0]);

    /* Endpoint halt. */
    f.writes = 0;
    CHECK(send(&d, 0x02, 3, 0, 0x85, 0));
    CHECK_EQ_INT(0x85, f.halt_ep);
    CHECK(f.halt_value);
    CHECK(send(&d, 0x82, 0, 0, 0x85, 2));
    CHECK_EQ_INT(1, f.write_data[1][0]);
    CHECK(send(&d, 0x02, 1, 0, 0x85, 0));
    CHECK(!f.halt_value);
    CHECK(send(&d, 0x82, 0, 0, 0x85, 2));
    CHECK_EQ_INT(0, f.write_data[2][0]);
    CHECK(!send(&d, 0x02, 3, 0, 0x86, 0));         /* endpoint that is not part of the configuration */
    CHECK(!send(&d, 0x02, 3, 0, 0x80, 0));         /* endpoint zero cannot be halted */
    CHECK(!send(&d, 0x02, 3, 1, 0x85, 0));         /* feature other than ENDPOINT_HALT */
    /* Remote wakeup. */
    CHECK(send(&d, 0x00, 3, 1, 0, 0));
    CHECK(d.remote_wakeup);
    f.writes = 0;
    CHECK(send(&d, 0x80, 0, 0, 0, 2));
    CHECK_EQ_INT(3, f.write_data[0][0]);
    CHECK(send(&d, 0x00, 1, 1, 0, 0));
    CHECK(!d.remote_wakeup);

    /* Unconfigure. */
    f.disabled = 0;
    CHECK(send(&d, 0x00, 9, 0, 0, 0));
    CHECK(!usb_device_configured(&d));
    CHECK(!f.configured);
    CHECK_EQ_INT(14, f.disabled);
    CHECK(!send(&d, 0x82, 0, 0, 0x85, 2));         /* status of a disabled endpoint */
    CHECK(send(&d, 0x82, 0, 0, 0x00, 2));          /* endpoint zero is always there */
}

static void test_bus_reset_and_disconnect(void)
{
    struct usb_device d; struct fake f; struct fake_class c;
    setup_device(&d, &f, &c, false, 0);
    CHECK(send(&d, 0x00, 5, 7, 0, 0));
    CHECK(usb_device_ep0_in_complete(&d));
    CHECK(send(&d, 0x00, 9, 1, 0, 0));
    CHECK(usb_device_connected(&d));
    usb_device_bus_reset(&d);
    CHECK(!usb_device_configured(&d));
    CHECK_EQ_INT(0, d.address);
    CHECK(usb_device_connected(&d));

    CHECK(!usb_device_tick_100ms(&d));             /* no countdown */
    usb_device_suspend(&d);
    for (int i = 0; i < 9; ++i) {
        CHECK(!usb_device_tick_100ms(&d));
    }
    CHECK(usb_device_connected(&d));
    CHECK(usb_device_tick_100ms(&d));              /* the tenth tick */
    CHECK(!usb_device_connected(&d));
    CHECK(!usb_device_tick_100ms(&d));
    usb_device_bus_reset(&d);
    CHECK(usb_device_connected(&d));
    usb_device_suspend(&d);
    usb_device_bus_reset(&d);                      /* a reset cancels the countdown */
    for (int i = 0; i < 20; ++i) {
        CHECK(!usb_device_tick_100ms(&d));
    }
    CHECK(usb_device_connected(&d));

    /* A resume does the same, also after the countdown ended. */
    usb_device_suspend(&d);
    usb_device_resume(&d);
    for (int i = 0; i < 20; ++i) {
        CHECK(!usb_device_tick_100ms(&d));
    }
    CHECK(usb_device_connected(&d));
    usb_device_suspend(&d);
    for (int i = 0; i < 10; ++i) {
        (void)usb_device_tick_100ms(&d);
    }
    CHECK(!usb_device_connected(&d));
    usb_device_resume(&d);
    CHECK(usb_device_connected(&d));

    /* Not connected until the first reset. */
    struct usb_device e;
    usb_device_init(&e, NULL, NULL, NULL);
    CHECK(!usb_device_connected(&e));
}

static void test_class_requests(void)
{
    struct usb_device d; struct fake f; struct fake_class c;
    setup_device(&d, &f, &c, false, 0);
    /* No data stage. */
    c.result = USB_CLASS_STATUS;
    CHECK(send(&d, 0x21, 0x22, 3, 3, 0));
    CHECK_EQ_INT(1, f.writes);
    CHECK_EQ_INT(0, f.write_len[0]);
    CHECK_EQ_INT(0x22, c.last.request);
    CHECK_EQ_INT(3, c.last.index);
    /* Stall result, vendor type, device recipient. */
    c.result = USB_CLASS_STALL;
    CHECK(!send(&d, 0x21, 0x22, 0, 3, 0));
    c.result = USB_CLASS_STATUS;
    CHECK(!send(&d, 0x40, 1, 0, 0, 0));
    CHECK(!send(&d, 0x20, 1, 0, 0, 0));
    CHECK_EQ_INT(3, f.stalls);
    /* A data-in result for an OUT request is refused. */
    c.result = USB_CLASS_DATA_IN;
    CHECK(!send(&d, 0x21, 0x20, 0, 3, 7));
    /* OUT data stage in 4 + 3 byte packets. */
    c.result = USB_CLASS_DATA_OUT;
    f.writes = 0;
    CHECK(send(&d, 0x21, 0x20, 0, 3, 7));
    CHECK_EQ_INT(0, f.writes);
    const uint8_t data[7] = {1, 2, 3, 4, 5, 6, 7};
    CHECK(usb_device_ep0_out(&d, data, 4));
    CHECK_EQ_INT(0, c.done_calls);
    CHECK(usb_device_ep0_out(&d, data + 4, 3));
    CHECK_EQ_INT(1, c.done_calls);
    CHECK_EQ_INT(7, c.done_len);
    CHECK(memcmp(c.done_data, data, 7) == 0);
    CHECK_EQ_INT(1, f.writes);                     /* status ZLP */
    CHECK_EQ_INT(0, f.write_len[0]);
    CHECK(usb_device_ep0_in_complete(&d));
    CHECK_EQ_INT(USB_EP0_IDLE, d.phase);
    /* Too much data stalls, completion callback may refuse. */
    int stalls = f.stalls;
    CHECK(send(&d, 0x21, 0x20, 0, 3, 7));
    CHECK(!usb_device_ep0_out(&d, data, 8));
    CHECK_EQ_INT(stalls + 1, f.stalls);
    c.done_result = false;
    CHECK(send(&d, 0x21, 0x20, 0, 3, 7));
    CHECK(!usb_device_ep0_out(&d, data, 7));
    CHECK_EQ_INT(stalls + 2, f.stalls);
    CHECK(!send(&d, 0x21, 0x20, 0, 3, 65));        /* more than the control buffer */
    CHECK(!send(&d, 0x21, 0x20, 0, 3, 0));         /* an OUT data stage needs a length */
    /* A packet with no transfer pending is ignored. */
    usb_device_bus_reset(&d);
    CHECK(usb_device_ep0_out(&d, data, 7));
    CHECK_EQ_INT(2, c.done_calls);                 /* only the two earlier completions */

    /* No class handler: everything stalls. */
    struct usb_device none;
    usb_device_init(&none, &(struct usb_device_hal){&f, f_write, f_stall, 0, 0, 0, 0, 0, 0, 0}, NULL, NULL);
    CHECK(!send(&none, 0x21, 0x22, 0, 3, 0));
}

static void test_hal_failures(void)
{
    struct usb_device d; struct fake f; struct fake_class c;
    setup_device(&d, &f, &c, false, 0);
    f.fail_write = true;
    CHECK(!send(&d, 0x80, 6, 0x0100, 0, 18));
    CHECK_EQ_INT(USB_EP0_IDLE, d.phase);
    f.fail_write = false;
    CHECK(send(&d, 0x80, 6, 0x0200, 0, 255));
    f.fail_write = true;
    CHECK(!usb_device_ep0_in_complete(&d));
    CHECK_EQ_INT(USB_EP0_IDLE, d.phase);
    /* Truncated/garbage requests are stalled, not crashed on. */
    f.fail_write = false;
    CHECK(!send(&d, 0x80, 99, 0, 0, 0));
    CHECK(!send(&d, 0xc0, 1, 0, 0, 0));
    CHECK(!send(&d, 0x00, 7, 0, 0, 0));
    CHECK(!send(&d, 0x80, 12, 0, 0, 2));
}

static char g_usb_log[256];
static void usb_log_cb(void *ctx, uint8_t tag, const char *line)
{
    (void)tag;
    (void)ctx;
    (void)strncat(g_usb_log, line, sizeof g_usb_log - strlen(g_usb_log) - 1);
    (void)strncat(g_usb_log, "\n", sizeof g_usb_log - strlen(g_usb_log) - 1);
}
static uint8_t usb_dbg_level(void *ctx) { (void)ctx; return 2; }

static void test_console_debug_logs(void)
{
    struct usb_device d; struct fake f; struct fake_class c;
    setup_device(&d, &f, &c, false, 0);
    g_usb_log[0] = '\0';
    d.hal.log = usb_log_cb;
    d.hal.debug_level = usb_dbg_level;
    usb_device_bus_reset(&d);
    usb_device_suspend(&d);
    CHECK(!send(&d, 0x80, 6, 0x0600, 0, 10));
    CHECK(strstr(g_usb_log, "usb: unknown descriptor type 6\n") == NULL);
    CHECK(strstr(g_usb_log, "stalled") == NULL);   /* the device qualifier stalls quietly */
    CHECK(f.stalls > 0);
    CHECK(!send(&d, 0x80, 6, 0x0f00, 0, 10));
    CHECK(strstr(g_usb_log, "usb: bus reset\n") != NULL);
    CHECK(strstr(g_usb_log, "usb: suspended\n") != NULL);
    CHECK(strstr(g_usb_log, "usb: unknown descriptor type 15\n") != NULL);
    CHECK(strstr(g_usb_log, "usb: endpoint 0 stalled\n") != NULL);
}

int main(void)
{
    RUN(test_descriptors_match_reference);
    RUN(test_serial_string);
    RUN(test_endpoint_mapping);
    RUN(test_get_descriptor_device);
    RUN(test_get_descriptor_config_chunking);
    RUN(test_zero_length_packet_rule);
    RUN(test_strings_and_hid_descriptors);
    RUN(test_set_address);
    RUN(test_configuration);
    RUN(test_bus_reset_and_disconnect);
    RUN(test_class_requests);
    RUN(test_hal_failures);
    RUN(test_console_debug_logs);
    return test_report("usb_device");
}
