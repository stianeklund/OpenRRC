/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for usb_cdc.c: HID and CDC class requests through usb_device, the bulk IN pump, and the
 * bridge to the real uart_com / com3_fifo / usb_ptt modules. Notification bytes, line coding
 * defaults and the interface/endpoint mapping are checked against optional reference vectors. */
#include <stdio.h>

#include "fw_usb_vectors.h"
#include "io/usb_ptt.h"
#include "serial/com3_fifo.h"
#include "serial/uart_com.h"
#include "test.h"
#include "usb/usb_cdc.h"
#include "usb/usb_device.h"

#define MAX_WRITES 64

struct rig {
    struct usb_device dev;
    struct usb_cdc cdc;
    struct usb_class_ops cls;
    /* ep0 */
    int ep0_writes;
    size_t ep0_len[MAX_WRITES];
    uint8_t ep0_data[MAX_WRITES][64];
    int stalls;
    /* bulk / interrupt IN */
    int writes;
    uint8_t write_ep[MAX_WRITES];
    size_t write_len[MAX_WRITES];
    uint8_t write_data[MAX_WRITES][64];
    /* bulk OUT reads */
    uint8_t read_data[64];
    int read_len;
    int locks, unlocks;
    /* fake port hooks */
    int pending_count;
    uint8_t pending_byte;
    int rx_calls;
    size_t rx_len;
    uint8_t rx_data[64];
    int lc_calls;
    uint8_t lc_block[7];
    int line_calls;
    bool dtr, rts;
    int hid_reports;
    uint8_t hid_report[64];
    int hid_in;
};

static bool e_write(void *c, const uint8_t *d, size_t n)
{
    struct rig *r = c;
    r->ep0_len[r->ep0_writes] = n;
    if (n != 0) {
        memcpy(r->ep0_data[r->ep0_writes], d, n);
    }
    ++r->ep0_writes;
    return true;
}
static bool e_stall(void *c) { ++((struct rig *)c)->stalls; return true; }

static bool b_write(void *c, uint8_t ep, const uint8_t *d, size_t n)
{
    struct rig *r = c;
    CHECK(r->writes < MAX_WRITES);
    CHECK(n <= 64);
    r->write_ep[r->writes] = ep;
    r->write_len[r->writes] = n;
    if (n != 0) {
        memcpy(r->write_data[r->writes], d, n);
    }
    ++r->writes;
    return true;
}
static int b_read(void *c, uint8_t ep, uint8_t *buf, size_t cap)
{
    struct rig *r = c;
    (void)ep;
    CHECK((size_t)r->read_len <= cap);
    memcpy(buf, r->read_data, (size_t)r->read_len);
    return r->read_len;
}
static void b_lock(void *c) { ++((struct rig *)c)->locks; }
static void b_unlock(void *c) { ++((struct rig *)c)->unlocks; }

static bool fk_pending(void *c) { return ((struct rig *)c)->pending_count > 0; }
static bool fk_pop(void *c, uint8_t *out)
{
    struct rig *r = c;
    if (r->pending_count == 0) {
        return false;
    }
    *out = r->pending_byte++;
    --r->pending_count;
    return true;
}
static void fk_rx(void *c, const uint8_t *d, size_t n)
{
    struct rig *r = c;
    ++r->rx_calls;
    r->rx_len = n;
    memcpy(r->rx_data, d, n);
}
static void fk_lc(void *c, const uint8_t b[7]) { struct rig *r = c; ++r->lc_calls; memcpy(r->lc_block, b, 7); }
static void fk_lines(void *c, bool dtr, bool rts) { struct rig *r = c; ++r->line_calls; r->dtr = dtr; r->rts = rts; }
static void fk_hid(void *c, const uint8_t rep[64]) { struct rig *r = c; ++r->hid_reports; memcpy(r->hid_report, rep, 64); }
static void fk_hid_in(void *c) { ++((struct rig *)c)->hid_in; }

static void rig_init(struct rig *r, bool fake_ports)
{
    struct usb_device_hal dh = {r, e_write, e_stall, NULL, NULL, NULL, NULL, NULL, NULL, NULL};
    struct usb_cdc_hal ch = {r, b_write, b_read, b_lock, b_unlock, NULL, NULL};
    memset(r, 0, sizeof *r);
    usb_device_init(&r->dev, &dh, NULL, NULL);
    usb_cdc_init(&r->cdc, &ch, &r->dev);
    usb_cdc_class_ops(&r->cdc, &r->cls);
    usb_device_init(&r->dev, &dh, &r->cls, NULL);
    usb_device_bus_reset(&r->dev);
    usb_cdc_set_hid(&r->cdc, r, fk_hid, fk_hid_in);
    if (fake_ports) {
        struct usb_cdc_port_hooks h = {r, fk_pending, fk_pop, fk_rx, fk_lc, fk_lines, NULL};
        for (int p = 0; p < USB_CDC_PORT_COUNT; ++p) {
            usb_cdc_set_port(&r->cdc, (enum usb_cdc_port_id)p, &h);
        }
    }
}

static void setup(struct rig *r, unsigned type, unsigned req, unsigned value, unsigned index, unsigned len)
{
    uint8_t raw[8] = {(uint8_t)type, (uint8_t)req, (uint8_t)value, (uint8_t)(value >> 8),
                      (uint8_t)index, (uint8_t)(index >> 8), (uint8_t)len, (uint8_t)(len >> 8)};
    (void)usb_device_handle_setup(&r->dev, raw);
}

static void test_mapping_matches_reference(void)
{
    /* Interface numbers of the notification headers: 3, 5, 1, 7 for ports 0..3. */
    static const int expected_if[4] = {3, 5, 1, 7};
    for (int p = 0; p < 4; ++p) {
        CHECK_EQ_INT(expected_if[p], fw_usb_notify_headers[p * 8 + 4]);
        CHECK_EQ_INT(p, usb_cdc_port_for_interface((unsigned)expected_if[p]));
    }
    CHECK_EQ_INT(-1, usb_cdc_port_for_interface(0));
    CHECK_EQ_INT(-1, usb_cdc_port_for_interface(2));
    CHECK_EQ_INT(-1, usb_cdc_port_for_interface(8));
    CHECK_EQ_INT(-1, usb_cdc_port_for_interface(9));
    /* The configuration descriptor agrees: the interface before each data interface is the control
     * interface with the notification endpoint of the table, and the data interface owns the bulk
     * endpoints (OUT address = IN address without bit 7). */
    int found_bulk = 0;
    int cur_if = -1;
    for (size_t pos = 0; pos < sizeof fw_usb_config_desc; pos += fw_usb_config_desc[pos]) {
        const unsigned char *dsc = fw_usb_config_desc + pos;
        if (dsc[1] == 4) {
            cur_if = dsc[2];
        } else if (dsc[1] == 5 && cur_if >= 1 && (cur_if % 2) == 1) {
            int port = usb_cdc_port_for_interface((unsigned)cur_if);
            CHECK(port >= 0);
            CHECK_EQ_INT(fw_usb_notify_endpoints[port] | 0x80, dsc[2]);
        } else if (dsc[1] == 5 && cur_if >= 2 && (cur_if % 2) == 0) {
            int port = usb_cdc_port_for_interface((unsigned)cur_if - 1);
            CHECK(port >= 0);
            ++found_bulk;
        }
    }
    CHECK_EQ_INT(8, found_bulk);
    for (int p = 0; p < 4; ++p) {
        CHECK(memcmp(fw_usb_boot_line_coding + 7 * p, fw_usb_boot_line_coding, 7) == 0);
    }
    CHECK_EQ_INT(0x0f, FW_USB_BOOT_PUMP_FLAGS);
}

static void test_boot_state(void)
{
    struct rig r;
    rig_init(&r, true);
    for (int p = 0; p < 4; ++p) {
        CHECK(memcmp(r.cdc.line_coding[p], fw_usb_boot_line_coding + 7 * p, 7) == 0);
        CHECK(r.cdc.pump[p].ready);                /* flags 0x0f */
    }
}

static void test_line_coding_requests(void)
{
    struct rig r;
    rig_init(&r, true);
    static const unsigned ifaces[4] = {3, 5, 1, 7};
    for (int p = 0; p < 4; ++p) {
        r.ep0_writes = 0;
        setup(&r, 0xa1, 0x21, 0, ifaces[p], 7);
        CHECK_EQ_INT(1, r.ep0_writes);
        CHECK_EQ_INT(7, r.ep0_len[0]);
        CHECK(memcmp(r.ep0_data[0], fw_usb_boot_line_coding, 7) == 0);
    }
    /* Port 1 (interface 5): 115200, 2 stop bits, even parity, 7 data bits. */
    const uint8_t coding[7] = {0x00, 0xc2, 0x01, 0x00, 2, 2, 7};
    r.ep0_writes = 0;
    setup(&r, 0x21, 0x20, 0, 5, 7);
    CHECK_EQ_INT(0, r.ep0_writes);
    CHECK(usb_device_ep0_out(&r.dev, coding, 7));
    CHECK_EQ_INT(1, r.lc_calls);
    CHECK(memcmp(r.lc_block, coding, 7) == 0);
    CHECK_EQ_INT(1, r.ep0_writes);                 /* status */
    CHECK_EQ_INT(0, r.ep0_len[0]);
    CHECK(memcmp(r.cdc.line_coding[1], coding, 7) == 0);
    CHECK(memcmp(r.cdc.line_coding[0], fw_usb_boot_line_coding, 7) == 0);
    r.ep0_writes = 0;
    setup(&r, 0xa1, 0x21, 0, 5, 7);
    CHECK(memcmp(r.ep0_data[0], coding, 7) == 0);
    /* Strict request checks. */
    int stalls = r.stalls;
    setup(&r, 0xa1, 0x21, 0, 5, 8);                /* GET with wLength != 7 */
    setup(&r, 0x21, 0x20, 0, 5, 6);                /* SET with wLength != 7 */
    setup(&r, 0xa1, 0x21, 1, 5, 7);                /* wValue != 0 */
    setup(&r, 0x21, 0x21, 0, 5, 7);                /* wrong direction */
    setup(&r, 0xa1, 0x21, 0, 2, 7);                /* data interface */
    setup(&r, 0xa1, 0x21, 0, 4, 7);
    setup(&r, 0xa1, 0x21, 0, 8, 7);
    setup(&r, 0xa1, 0x21, 0, 0x103, 7);            /* interface number that only matches in the low byte */
    setup(&r, 0xa1, 0x23, 0, 3, 0);                /* SEND_BREAK is not implemented */
    CHECK_EQ_INT(stalls + 9, r.stalls);
}

static void test_control_line_state(void)
{
    struct rig r;
    rig_init(&r, true);
    setup(&r, 0x21, 0x22, 3, 3, 0);
    CHECK_EQ_INT(1, r.line_calls);
    CHECK(r.dtr && r.rts);
    CHECK_EQ_INT(1, r.ep0_writes);
    setup(&r, 0x21, 0x22, 2, 5, 0);
    CHECK(!r.dtr && r.rts);
    setup(&r, 0x21, 0x22, 1, 1, 0);
    CHECK(r.dtr && !r.rts);
    setup(&r, 0x21, 0x22, 0, 7, 0);
    CHECK(!r.dtr && !r.rts);
    CHECK_EQ_INT(4, r.line_calls);
    int stalls = r.stalls;
    setup(&r, 0x21, 0x22, 3, 2, 0);
    setup(&r, 0xa1, 0x22, 3, 3, 0);
    setup(&r, 0x21, 0x22, 3, 3, 1);
    CHECK_EQ_INT(stalls + 3, r.stalls);
    CHECK_EQ_INT(4, r.line_calls);
}

static void test_encapsulated_commands(void)
{
    struct rig r;
    rig_init(&r, true);
    uint8_t blob[16] = {0};
    setup(&r, 0x21, 0x00, 0, 3, 16);
    CHECK(usb_device_ep0_out(&r.dev, blob, 16));
    CHECK_EQ_INT(1, r.ep0_writes);
    CHECK_EQ_INT(0, r.ep0_len[0]);
    r.ep0_writes = 0;
    setup(&r, 0xa1, 0x01, 0, 3, 64);               /* empty response */
    CHECK_EQ_INT(1, r.ep0_writes);
    CHECK_EQ_INT(0, r.ep0_len[0]);
    int stalls = r.stalls;
    setup(&r, 0x21, 0x00, 0, 3, 65);
    CHECK_EQ_INT(stalls + 1, r.stalls);
}

static void test_hid_requests(void)
{
    struct rig r;
    rig_init(&r, true);
    /* idle and protocol start at zero */
    setup(&r, 0xa1, 2, 0, 0, 1);
    CHECK_EQ_INT(1, r.ep0_len[0]);
    CHECK_EQ_INT(0, r.ep0_data[0][0]);
    setup(&r, 0x21, 10, 0x1200, 0, 0);             /* SET_IDLE, duration 0x12, report 0 */
    r.ep0_writes = 0;
    setup(&r, 0xa1, 2, 0, 0, 1);
    CHECK_EQ_INT(0x12, r.ep0_data[0][0]);
    int stalls = r.stalls;
    setup(&r, 0x21, 10, 0x0001, 0, 0);             /* report id != 0 */
    setup(&r, 0xa1, 2, 1, 0, 1);
    CHECK_EQ_INT(stalls + 2, r.stalls);
    setup(&r, 0x21, 11, 1, 0, 0);                  /* SET_PROTOCOL */
    r.ep0_writes = 0;
    setup(&r, 0xa1, 3, 0, 0, 1);
    CHECK_EQ_INT(1, r.ep0_data[0][0]);

    /* SET_REPORT, output report of 64 bytes: handed to the command processor. */
    uint8_t rep[64];
    for (int i = 0; i < 64; ++i) {
        rep[i] = (uint8_t)(i + 1);
    }
    r.ep0_writes = 0;
    setup(&r, 0x21, 9, 0x0200, 0, 64);
    CHECK(usb_device_ep0_out(&r.dev, rep, 64));
    CHECK_EQ_INT(1, r.hid_reports);
    CHECK(memcmp(r.hid_report, rep, 64) == 0);
    CHECK_EQ_INT(1, r.ep0_writes);
    CHECK_EQ_INT(0, r.ep0_len[0]);
    /* A short output report is acknowledged but dropped. */
    setup(&r, 0x21, 9, 0x0200, 0, 8);
    CHECK(usb_device_ep0_out(&r.dev, rep, 8));
    CHECK_EQ_INT(1, r.hid_reports);
    CHECK_EQ_INT(2, r.ep0_writes);
    /* Input and feature reports cannot be set. */
    stalls = r.stalls;
    setup(&r, 0x21, 9, 0x0100, 0, 8);
    CHECK(!usb_device_ep0_out(&r.dev, rep, 8));
    setup(&r, 0x21, 9, 0x0300, 0, 8);
    CHECK(!usb_device_ep0_out(&r.dev, rep, 8));
    CHECK_EQ_INT(stalls + 2, r.stalls);
    /* GET_REPORT(input) returns the last report that was set, 64 bytes. */
    r.ep0_writes = 0;
    setup(&r, 0xa1, 1, 0x0100, 0, 64);
    CHECK_EQ_INT(1, r.ep0_writes);
    CHECK_EQ_INT(64, r.ep0_len[0]);
    stalls = r.stalls;
    setup(&r, 0xa1, 1, 0x0200, 0, 64);             /* output report cannot be read */
    setup(&r, 0xa1, 12, 0, 0, 1);                  /* unknown request */
    CHECK_EQ_INT(stalls + 2, r.stalls);

    /* Interrupt OUT endpoint 1: 64-byte reports only. */
    r.read_len = 64;
    memcpy(r.read_data, rep, 64);
    CHECK(usb_cdc_out_event(&r.cdc, 0x01));
    CHECK_EQ_INT(2, r.hid_reports);
    r.read_len = 10;
    (void)usb_cdc_out_event(&r.cdc, 0x01);
    CHECK_EQ_INT(2, r.hid_reports);
    CHECK(usb_cdc_in_complete(&r.cdc, 0x81));
    CHECK_EQ_INT(1, r.hid_in);
}

static void test_pump_partial_packet(void)
{
    struct rig r;
    rig_init(&r, true);
    r.pending_count = 10;
    usb_cdc_kick(&r.cdc, USB_CDC_PORT_COM0);
    CHECK_EQ_INT(1, r.writes);
    CHECK_EQ_INT(0x88, r.write_ep[0]);
    CHECK_EQ_INT(10, r.write_len[0]);
    CHECK_EQ_INT(0, r.write_data[0][0]);
    CHECK_EQ_INT(9, r.write_data[0][9]);
    CHECK(!r.cdc.pump[0].ready);
    CHECK_EQ_INT(USB_CDC_RETRY_TICKS, r.cdc.pump[0].retry);
    CHECK(r.locks > 0 && r.locks == r.unlocks);
    /* Data that arrives while the endpoint is busy waits. */
    r.pending_count = 5;
    usb_cdc_kick(&r.cdc, USB_CDC_PORT_COM0);
    CHECK_EQ_INT(1, r.writes);
    /* Completion sends it, the next completion finds the ring empty and goes idle. */
    CHECK(usb_cdc_in_complete(&r.cdc, 0x88));
    CHECK_EQ_INT(2, r.writes);
    CHECK_EQ_INT(5, r.write_len[1]);
    CHECK(usb_cdc_in_complete(&r.cdc, 0x88));
    CHECK_EQ_INT(2, r.writes);
    CHECK(r.cdc.pump[0].ready);
    CHECK_EQ_INT(0, r.cdc.pump[0].retry);
    /* Idle again: the next kick sends at once. */
    r.pending_count = 1;
    usb_cdc_kick(&r.cdc, USB_CDC_PORT_COM0);
    CHECK_EQ_INT(3, r.writes);
    /* The other ports are untouched. */
    CHECK(r.cdc.pump[1].ready && r.cdc.pump[2].ready && r.cdc.pump[3].ready);
}

static void test_pump_full_packets_and_zlp(void)
{
    struct rig r;
    rig_init(&r, true);
    r.pending_count = 64;
    usb_cdc_kick(&r.cdc, USB_CDC_PORT_FSK);
    CHECK_EQ_INT(0x8e, r.write_ep[0]);
    CHECK_EQ_INT(64, r.write_len[0]);
    CHECK(r.cdc.pump[3].last_full);
    CHECK(usb_cdc_in_complete(&r.cdc, 0x8e));      /* ring empty after a full packet: ZLP */
    CHECK_EQ_INT(2, r.writes);
    CHECK_EQ_INT(0, r.write_len[1]);
    CHECK(!r.cdc.pump[3].ready);
    CHECK(usb_cdc_in_complete(&r.cdc, 0x8e));      /* ZLP done: idle, nothing more */
    CHECK_EQ_INT(2, r.writes);
    CHECK(r.cdc.pump[3].ready);
    /* 100 bytes: 64 then 36 (short packet, no ZLP). */
    r.pending_count = 100;
    usb_cdc_kick(&r.cdc, USB_CDC_PORT_FSK);
    CHECK_EQ_INT(64, r.write_len[2]);
    CHECK(usb_cdc_in_complete(&r.cdc, 0x8e));
    CHECK_EQ_INT(36, r.write_len[3]);
    CHECK(usb_cdc_in_complete(&r.cdc, 0x8e));
    CHECK_EQ_INT(4, r.writes);
    CHECK(r.cdc.pump[3].ready);
    /* 128 bytes: 64, 64, ZLP. */
    r.writes = 0;
    r.pending_count = 128;
    usb_cdc_kick(&r.cdc, USB_CDC_PORT_FSK);
    CHECK(usb_cdc_in_complete(&r.cdc, 0x8e));
    CHECK(usb_cdc_in_complete(&r.cdc, 0x8e));
    CHECK_EQ_INT(3, r.writes);
    CHECK_EQ_INT(64, r.write_len[0]);
    CHECK_EQ_INT(64, r.write_len[1]);
    CHECK_EQ_INT(0, r.write_len[2]);
}

static void test_pump_retry_and_connected(void)
{
    struct rig r;
    rig_init(&r, true);
    r.pending_count = 3;
    usb_cdc_kick(&r.cdc, USB_CDC_PORT_COM1);
    CHECK_EQ_INT(0x8b, r.write_ep[0]);
    /* No completion arrives: after five ticks the pump is forced and sends what is waiting. */
    r.pending_count = 2;
    for (int i = 0; i < USB_CDC_RETRY_TICKS - 1; ++i) {
        usb_cdc_tick(&r.cdc);
    }
    CHECK_EQ_INT(1, r.writes);
    usb_cdc_tick(&r.cdc);
    CHECK_EQ_INT(2, r.writes);
    CHECK_EQ_INT(2, r.write_len[1]);
    CHECK_EQ_INT(USB_CDC_RETRY_TICKS, r.cdc.pump[1].retry);   /* re-armed by the send */
    /* A forced retry with an empty ring just makes the endpoint idle. */
    for (int i = 0; i < USB_CDC_RETRY_TICKS; ++i) {
        usb_cdc_tick(&r.cdc);
    }
    CHECK_EQ_INT(2, r.writes);
    CHECK(r.cdc.pump[1].ready);
    CHECK_EQ_INT(0, r.cdc.pump[1].retry);
    usb_cdc_tick(&r.cdc);
    CHECK_EQ_INT(2, r.writes);

    /* Nothing is sent while the cable is considered disconnected. */
    usb_device_suspend(&r.dev);
    for (int i = 0; i < USB_DISCONNECT_TICKS; ++i) {
        (void)usb_device_tick_100ms(&r.dev);
    }
    CHECK(!usb_device_connected(&r.dev));
    r.pending_count = 4;
    usb_cdc_kick(&r.cdc, USB_CDC_PORT_COM1);
    CHECK_EQ_INT(2, r.writes);
    CHECK_EQ_INT(4, r.pending_count);
    usb_device_bus_reset(&r.dev);
    usb_cdc_kick(&r.cdc, USB_CDC_PORT_COM1);
    CHECK_EQ_INT(3, r.writes);
}

static void test_out_events_and_unknown_endpoints(void)
{
    struct rig r;
    rig_init(&r, true);
    r.read_len = 5;
    memcpy(r.read_data, "hello", 5);
    CHECK(usb_cdc_out_event(&r.cdc, 0x0e));
    CHECK_EQ_INT(1, r.rx_calls);
    CHECK_EQ_INT(5, r.rx_len);
    CHECK(memcmp(r.rx_data, "hello", 5) == 0);
    CHECK(usb_cdc_out_event(&r.cdc, 0x05));
    CHECK(usb_cdc_out_event(&r.cdc, 0x08));
    CHECK(usb_cdc_out_event(&r.cdc, 0x0b));
    CHECK_EQ_INT(4, r.rx_calls);
    CHECK(!usb_cdc_out_event(&r.cdc, 0x04));
    CHECK(!usb_cdc_out_event(&r.cdc, 0x88));
    CHECK(!usb_cdc_in_complete(&r.cdc, 0x03));
    CHECK(usb_cdc_in_complete(&r.cdc, 0x84));      /* notification endpoints: accepted, no action */
    CHECK_EQ_INT(0, r.writes);
    /* A zero-length OUT packet is still delivered. */
    r.read_len = 0;
    CHECK(usb_cdc_out_event(&r.cdc, 0x0e));
    CHECK_EQ_INT(5, r.rx_calls);
    CHECK_EQ_INT(0, r.rx_len);
}

static void test_serial_state_notification(void)
{
    struct rig r;
    rig_init(&r, true);
    for (int p = 0; p < 4; ++p) {
        r.writes = 0;
        CHECK(usb_cdc_send_serial_state(&r.cdc, (enum usb_cdc_port_id)p, true, false, true));
        CHECK_EQ_INT(1, r.writes);
        CHECK_EQ_INT(fw_usb_notify_endpoints[p] | 0x80, r.write_ep[0]);
        CHECK_EQ_INT(10, r.write_len[0]);
        CHECK(memcmp(r.write_data[0], fw_usb_notify_headers + 8 * p, 8) == 0);
        CHECK_EQ_INT(1 | 8, r.write_data[0][8]);
        CHECK_EQ_INT(0, r.write_data[0][9]);
    }
    r.writes = 0;
    CHECK(usb_cdc_send_serial_state(&r.cdc, USB_CDC_PORT_COM2, false, true, false));
    CHECK_EQ_INT(2, r.write_data[0][8]);
    CHECK(usb_cdc_send_serial_state(&r.cdc, USB_CDC_PORT_COM2, true, true, true));
    CHECK_EQ_INT(11, r.write_data[1][8]);
    CHECK(!usb_cdc_send_serial_state(&r.cdc, (enum usb_cdc_port_id)4, true, true, true));
}

/* ---- bridge to the real serial modules ---- */

struct bridge {
    struct rig *rig;
    struct uart_port uart[3];
    uint8_t rx[3][UART_RX_MAX];
    uint8_t tx[3][UART_TX_MAX];
    struct com3_fifo fifo;
    struct usb_ptt ptt;
    struct usb_cdc_uart_binding ub[3];
    struct usb_cdc_com3_binding cb;
};

static void uart_kick_com0(void *ctx) { usb_cdc_kick(&((struct bridge *)ctx)->rig->cdc, USB_CDC_PORT_COM0); }
static void uart_kick_com1(void *ctx) { usb_cdc_kick(&((struct bridge *)ctx)->rig->cdc, USB_CDC_PORT_COM1); }
static void uart_kick_com2(void *ctx) { usb_cdc_kick(&((struct bridge *)ctx)->rig->cdc, USB_CDC_PORT_COM2); }
static void com3_kick(void *ctx) { usb_cdc_kick(&((struct bridge *)ctx)->rig->cdc, USB_CDC_PORT_FSK); }

static void bridge_init(struct bridge *b, struct rig *r)
{
    static const enum uart_id ids[3] = {UART_ID_2, UART_ID_0, UART_ID_3};   /* COM0, COM1, COM2 */
    static const int ptt_ports[3] = {USB_PORT_COM0, USB_PORT_COM1, USB_PORT_COM2};
    void (*kicks[3])(void *) = {uart_kick_com0, uart_kick_com1, uart_kick_com2};
    memset(b, 0, sizeof *b);
    b->rig = r;
    usb_ptt_init(&b->ptt, NULL, NULL);
    for (int i = 0; i < 3; ++i) {
        struct uart_hal hal = {0};
        hal.ctx = b;
        hal.usb_kick = kicks[i];
        uart_port_init(&b->uart[i], ids[i], &hal, b->rx[i], b->tx[i]);
        b->uart[i].control_panel = true;
        b->uart[i].usb_flag = true;
        b->ub[i].uart = &b->uart[i];
        b->ub[i].ptt = &b->ptt;
        b->ub[i].ptt_port = ptt_ports[i];
        struct usb_cdc_port_hooks h;
        usb_cdc_hooks_for_uart(&h, &b->ub[i]);
        usb_cdc_set_port(&r->cdc, (enum usb_cdc_port_id)i, &h);
    }
    struct com3_fifo_hal fh = {b, NULL, NULL, com3_kick};
    com3_fifo_init(&b->fifo, &fh, true);
    b->cb.fifo = &b->fifo;
    b->cb.ptt = &b->ptt;
    struct usb_cdc_port_hooks h;
    usb_cdc_hooks_for_com3(&h, &b->cb);
    usb_cdc_set_port(&r->cdc, USB_CDC_PORT_FSK, &h);
}

static void test_bridge_uart(void)
{
    struct rig r;
    struct bridge b;
    rig_init(&r, false);
    bridge_init(&b, &r);
    /* PC -> UART2 (COM0) receive ring, via bulk OUT 0x08. */
    r.read_len = 3;
    memcpy(r.read_data, "abc", 3);
    CHECK(usb_cdc_out_event(&r.cdc, 0x08));
    CHECK_EQ_INT('a', uart_port_getc(&b.uart[0]));
    CHECK_EQ_INT('b', uart_port_getc(&b.uart[0]));
    CHECK_EQ_INT('c', uart_port_getc(&b.uart[0]));
    CHECK_EQ_INT(-1, uart_port_getc(&b.uart[0]));
    /* UART0 (COM1) via 0x0b, UART3 (COM2) via 0x05. */
    CHECK(usb_cdc_out_event(&r.cdc, 0x0b));
    CHECK_EQ_INT('a', uart_port_getc(&b.uart[1]));
    CHECK(usb_cdc_out_event(&r.cdc, 0x05));
    CHECK_EQ_INT('a', uart_port_getc(&b.uart[2]));
    CHECK_EQ_INT(-1, uart_port_getc(&b.uart[0]));
    /* UART -> PC: a byte written to the port kicks the pump, which sends it on 0x8b. */
    CHECK(uart_port_put(&b.uart[1], 0x42));
    CHECK_EQ_INT(1, r.writes);
    CHECK_EQ_INT(0x8b, r.write_ep[0]);
    CHECK_EQ_INT(1, r.write_len[0]);
    CHECK_EQ_INT(0x42, r.write_data[0][0]);
    CHECK(!uart_port_usb_tx_pending(&b.uart[1]));
    /* While the endpoint is busy a burst is held back, then sent as one packet on completion. */
    uint8_t burst[10];
    for (int i = 0; i < 10; ++i) {
        burst[i] = (uint8_t)(0x60 + i);
    }
    uart_port_put_block(&b.uart[1], burst, 10);
    CHECK_EQ_INT(1, r.writes);
    CHECK(usb_cdc_in_complete(&r.cdc, 0x8b));
    CHECK_EQ_INT(2, r.writes);
    CHECK_EQ_INT(10, r.write_len[1]);
    CHECK(memcmp(r.write_data[1], burst, 10) == 0);
    /* COM0 sends on 0x88, COM2 on 0x85. */
    CHECK(uart_port_put(&b.uart[0], 1));
    CHECK_EQ_INT(0x88, r.write_ep[2]);
    CHECK(uart_port_put(&b.uart[2], 2));
    CHECK_EQ_INT(0x85, r.write_ep[3]);
}

static void test_bridge_line_coding_and_lines(void)
{
    struct rig r;
    struct bridge b;
    rig_init(&r, false);
    bridge_init(&b, &r);
    /* COM1 (interface 5, UART0): set-line-coding reaches uart_port_set_line_coding, which derives the
     * character timeout (50000 / baud, at least 2) in USB mode. */
    const uint8_t coding[7] = {0x00, 0x4b, 0x00, 0x00, 0, 0, 8};   /* 19200 */
    setup(&r, 0x21, 0x20, 0, 5, 7);
    CHECK(usb_device_ep0_out(&r.dev, coding, 7));
    CHECK(b.ub[1].coding_pending);                 /* the interrupt only keeps the block */
    CHECK(b.uart[1].char_timeout_ms != 50000 / 19200);
    usb_cdc_uart_binding_service(&r.cdc, &b.ub[1]);   /* the main loop applies it */
    CHECK(!b.ub[1].coding_pending);
    CHECK_EQ_INT(50000 / 19200, b.uart[1].char_timeout_ms);
    /* COM2 (interface 1, UART3) */
    const uint8_t fast[7] = {0x00, 0xc2, 0x01, 0x00, 0, 0, 8};     /* 115200 -> clamped to 2 */
    setup(&r, 0x21, 0x20, 0, 1, 7);
    CHECK(usb_device_ep0_out(&r.dev, fast, 7));
    usb_cdc_uart_binding_service(&r.cdc, &b.ub[2]);
    CHECK_EQ_INT(2, b.uart[2].char_timeout_ms);
    /* FSK (interface 7): COM3 FIFO decodes the block and flushes both rings. */
    const uint8_t data[2] = {1, 2};
    com3_fifo_push_to_host(&b.fifo, data, 2);
    r.writes = 0;
    com3_fifo_push_from_host(&b.fifo, data, 2);
    setup(&r, 0x21, 0x20, 0, 7, 7);
    CHECK(usb_device_ep0_out(&r.dev, coding, 7));
    CHECK_EQ_INT(-1, com3_fifo_pop_from_host(&b.fifo));
    CHECK(!com3_fifo_to_host_pending(&b.fifo));
    /* Control lines: RTS of COM0 drives PTT only when the setting selects that port. */
    b.ptt.ptt_source = USB_PORT_COM0;
    setup(&r, 0x21, 0x22, 2, 3, 0);                /* interface 3 = COM0, RTS */
    CHECK_EQ_INT(1, usb_ptt_get(&b.ptt));
    setup(&r, 0x21, 0x22, 0, 3, 0);
    CHECK_EQ_INT(0, usb_ptt_get(&b.ptt));
    setup(&r, 0x21, 0x22, 2, 5, 0);                /* COM1's RTS is not selected */
    CHECK_EQ_INT(0, usb_ptt_get(&b.ptt));
    /* The FSK port's RTS always drives PTT (DTR is ignored). */
    setup(&r, 0x21, 0x22, 2, 7, 0);
    CHECK_EQ_INT(1, usb_ptt_get(&b.ptt));
    setup(&r, 0x21, 0x22, 1, 7, 0);
    CHECK_EQ_INT(0, usb_ptt_get(&b.ptt));
}

static void test_bridge_com3(void)
{
    struct rig r;
    struct bridge b;
    rig_init(&r, false);
    bridge_init(&b, &r);
    r.read_len = 4;
    memcpy(r.read_data, "FSK!", 4);
    CHECK(usb_cdc_out_event(&r.cdc, 0x0e));
    CHECK_EQ_INT('F', com3_fifo_pop_from_host(&b.fifo));
    CHECK_EQ_INT('S', com3_fifo_pop_from_host(&b.fifo));
    /* FSK -> PC: one kick after the batch, one packet on 0x8e. */
    const uint8_t data[5] = {9, 8, 7, 6, 5};
    com3_fifo_push_to_host(&b.fifo, data, 5);
    CHECK_EQ_INT(1, r.writes);
    CHECK_EQ_INT(0x8e, r.write_ep[0]);
    CHECK_EQ_INT(5, r.write_len[0]);
    CHECK(memcmp(r.write_data[0], data, 5) == 0);
    /* A non-panel unit never moves FSK data to the host. */
    b.fifo.control_panel = false;
    com3_fifo_push_to_host(&b.fifo, data, 5);
    CHECK_EQ_INT(1, r.writes);
}

int main(void)
{
    RUN(test_mapping_matches_reference);
    RUN(test_boot_state);
    RUN(test_line_coding_requests);
    RUN(test_control_line_state);
    RUN(test_encapsulated_commands);
    RUN(test_hid_requests);
    RUN(test_pump_partial_packet);
    RUN(test_pump_full_packets_and_zlp);
    RUN(test_pump_retry_and_connected);
    RUN(test_out_events_and_unknown_endpoints);
    RUN(test_serial_state_notification);
    RUN(test_bridge_uart);
    RUN(test_bridge_line_coding_and_lines);
    RUN(test_bridge_com3);
    return test_report("usb_cdc");
}
