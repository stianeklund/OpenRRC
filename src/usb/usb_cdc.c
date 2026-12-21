/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "usb/usb_cdc.h"

#include <string.h>

#include "io/usb_ptt.h"
#include "serial/com3_fifo.h"
#include "serial/uart_com.h"
#include "usb/usb_descriptors.h"

enum {
    CDC_SEND_ENCAPSULATED = 0, CDC_GET_ENCAPSULATED = 1, CDC_SET_LINE_CODING = 0x20,
    CDC_GET_LINE_CODING = 0x21, CDC_SET_CONTROL_LINE_STATE = 0x22,
    HID_GET_REPORT = 1, HID_GET_IDLE = 2, HID_GET_PROTOCOL = 3, HID_SET_REPORT = 9,
    HID_SET_IDLE = 10, HID_SET_PROTOCOL = 11,
    HID_REPORT_INPUT = 1, HID_REPORT_OUTPUT = 2, HID_REPORT_FEATURE = 3,
    HID_INTERFACE = 0,
    NOTIFY_LEN = 10,
};

/* The CDC ACM function (descriptor order) of each software port. */
enum { FUNCTION_COM2 = 0, FUNCTION_COM0 = 1, FUNCTION_COM1 = 2, FUNCTION_FSK = 3 };
_Static_assert((int)USB_CDC_PORT_COUNT == USB_CDC_FUNCTION_COUNT, "one CDC function per port");

/* A table indexed by software port, with `field(function)` for each. */
#define PORT_TABLE(field)                                                                                         \
    { [USB_CDC_PORT_COM0] = field(FUNCTION_COM0), [USB_CDC_PORT_COM1] = field(FUNCTION_COM1),                    \
      [USB_CDC_PORT_COM2] = field(FUNCTION_COM2), [USB_CDC_PORT_FSK] = field(FUNCTION_FSK) }

static const uint8_t bulk_out_ep[USB_CDC_PORT_COUNT] = PORT_TABLE(USB_CDC_BULK_OUT_EP);
static const uint8_t bulk_in_ep[USB_CDC_PORT_COUNT] = PORT_TABLE(USB_CDC_BULK_IN_EP);
static const uint8_t notify_ep[USB_CDC_PORT_COUNT] = PORT_TABLE(USB_CDC_NOTIFY_EP);
static const uint8_t notify_interface[USB_CDC_PORT_COUNT] = PORT_TABLE(USB_CDC_CTRL_INTERFACE);

int usb_cdc_port_for_interface(unsigned interface)
{
    switch (interface) {
    case USB_CDC_CTRL_INTERFACE(FUNCTION_COM2): return USB_CDC_PORT_COM2;
    case USB_CDC_CTRL_INTERFACE(FUNCTION_COM0): return USB_CDC_PORT_COM0;
    case USB_CDC_CTRL_INTERFACE(FUNCTION_COM1): return USB_CDC_PORT_COM1;
    case USB_CDC_CTRL_INTERFACE(FUNCTION_FSK): return USB_CDC_PORT_FSK;
    default: return -1;
    }
}

/* CDC line coding (CDC 1.20 table 17): dwDTERate, bCharFormat, bParityType, bDataBits. */
enum { CHAR_FORMAT_1_STOP = 0, PARITY_NONE = 0 };
#define LE32(x) (uint8_t)((x) & 0xffu), (uint8_t)(((x) >> 8) & 0xffu), (uint8_t)(((x) >> 16) & 0xffu), \
                (uint8_t)(((x) >> 24) & 0xffu)

/* 38400 baud, 8N1 until the host sends SET_LINE_CODING. */
static const uint8_t boot_line_coding[USB_CDC_LINE_CODING_LEN] = {LE32(38400u), CHAR_FORMAT_1_STOP, PARITY_NONE, 8};

void usb_cdc_init(struct usb_cdc *c, const struct usb_cdc_hal *hal, const struct usb_device *device)
{
    memset(c, 0, sizeof *c);
    c->device = device;
    if (hal != NULL) {
        c->hal = *hal;
    }
    for (int i = 0; i < USB_CDC_PORT_COUNT; ++i) {
        memcpy(c->line_coding[i], boot_line_coding, USB_CDC_LINE_CODING_LEN);
        c->pump[i].ready = true;
    }
}

void usb_cdc_set_port(struct usb_cdc *c, enum usb_cdc_port_id port, const struct usb_cdc_port_hooks *hooks)
{
    if ((unsigned)port < USB_CDC_PORT_COUNT && hooks != NULL) {
        c->port[port] = *hooks;
    }
}

void usb_cdc_set_hid(struct usb_cdc *c, void *ctx,
                     void (*out_report)(void *ctx, const uint8_t report[USB_HID_REPORT_LEN]),
                     void (*in_complete)(void *ctx))
{
    c->hid_ctx = ctx;
    c->hid_out_report = out_report;
    c->hid_in_complete = in_complete;
}

/* ---- control requests ---- */

static enum usb_class_result hid_setup(struct usb_cdc *c, const struct usb_setup *s,
                                       struct usb_class_xfer *x)
{
    uint8_t report_type = (uint8_t)(s->value >> 8);
    uint8_t report_id = (uint8_t)s->value;
    switch (s->request) {
    case HID_GET_REPORT:
        /* Answers with the last report set. */
        if (report_type != HID_REPORT_INPUT) {
            return USB_CLASS_STALL;
        }
        x->in = c->hid_report;
        x->in_len = USB_HID_REPORT_LEN;
        return USB_CLASS_DATA_IN;
    case HID_GET_IDLE:
        if (report_id != 0) {
            return USB_CLASS_STALL;
        }
        x->in = &c->hid_idle;
        x->in_len = 1;
        return USB_CLASS_DATA_IN;
    case HID_GET_PROTOCOL:
        x->in = &c->hid_protocol;
        x->in_len = 1;
        return USB_CLASS_DATA_IN;
    case HID_SET_REPORT:
        return USB_CLASS_DATA_OUT;
    case HID_SET_IDLE:
        if (report_id != 0) {
            return USB_CLASS_STALL;
        }
        c->hid_idle = (uint8_t)(s->value >> 8);
        return USB_CLASS_STATUS;
    case HID_SET_PROTOCOL:
        c->hid_protocol = (uint8_t)s->value;
        return USB_CLASS_STATUS;
    default:
        return USB_CLASS_STALL;
    }
}

static enum usb_class_result cdc_setup(struct usb_cdc *c, int port, const struct usb_setup *s,
                                       struct usb_class_xfer *x)
{
    bool to_host = (s->request_type & USB_DIR_IN) != 0;
    switch (s->request) {
    case CDC_SEND_ENCAPSULATED:
        /* Accepted and discarded. */
        return !to_host && s->value == 0 && s->length <= USB_CTRL_BUFFER
                   ? (s->length == 0 ? USB_CLASS_STATUS : USB_CLASS_DATA_OUT) : USB_CLASS_STALL;
    case CDC_GET_ENCAPSULATED:
        /* Empty response. */
        return to_host && s->value == 0 ? USB_CLASS_DATA_IN : USB_CLASS_STALL;
    case CDC_GET_LINE_CODING:
        if (!to_host || s->value != 0 || s->length != USB_CDC_LINE_CODING_LEN) {
            return USB_CLASS_STALL;
        }
        x->in = c->line_coding[port];
        x->in_len = USB_CDC_LINE_CODING_LEN;
        return USB_CLASS_DATA_IN;
    case CDC_SET_LINE_CODING:
        return !to_host && s->value == 0 && s->length == USB_CDC_LINE_CODING_LEN
                   ? USB_CLASS_DATA_OUT : USB_CLASS_STALL;
    case CDC_SET_CONTROL_LINE_STATE:
        if (to_host || s->length != 0) {
            return USB_CLASS_STALL;
        }
        if (c->port[port].control_lines != NULL) {
            c->port[port].control_lines(c->port[port].ctx, (s->value & 1u) != 0, (s->value & 2u) != 0);
        }
        return USB_CLASS_STATUS;
    default:
        return USB_CLASS_STALL;
    }
}

static enum usb_class_result class_setup(void *ctx, const struct usb_setup *s, struct usb_class_xfer *x)
{
    struct usb_cdc *c = ctx;
    if (s->index == HID_INTERFACE) {
        return hid_setup(c, s, x);
    }
    int port = s->index < 256 ? usb_cdc_port_for_interface(s->index) : -1;
    return port < 0 ? USB_CLASS_STALL : cdc_setup(c, port, s, x);
}

static bool hid_out(struct usb_cdc *c, const uint8_t *data, size_t len)
{
    if (len != USB_HID_REPORT_LEN) {
        return false;     /* wrong length: the report is dropped */
    }
    if (c->hid_out_report != NULL) {
        c->hid_out_report(c->hid_ctx, data);
    }
    return true;
}

static bool class_out_done(void *ctx, const struct usb_setup *s, const uint8_t *data, size_t len)
{
    struct usb_cdc *c = ctx;
    if (s->index == HID_INTERFACE) {
        /* SET_REPORT only (the sole class request with a data stage on this interface). Output
         * reports go to the command processor, other types are acknowledged unprocessed. A
         * wrongly sized output report is dropped but still acknowledged. */
        uint8_t type = (uint8_t)(s->value >> 8);
        if (type == HID_REPORT_FEATURE || type == HID_REPORT_INPUT) {
            return false;
        }
        if (len <= USB_HID_REPORT_LEN) {
            memcpy(c->hid_report, data, len);
        }
        if (type == HID_REPORT_OUTPUT) {
            (void)hid_out(c, data, len);
        }
        return true;
    }
    int port = s->index < 256 ? usb_cdc_port_for_interface(s->index) : -1;
    if (port < 0) {
        return false;
    }
    if (s->request == CDC_SET_LINE_CODING) {
        memcpy(c->line_coding[port], data, USB_CDC_LINE_CODING_LEN);
        if (c->port[port].line_coding != NULL) {
            c->port[port].line_coding(c->port[port].ctx, data);
        }
    }
    return true;
}

void usb_cdc_class_ops(struct usb_cdc *c, struct usb_class_ops *out)
{
    out->ctx = c;
    out->setup = class_setup;
    out->out_done = class_out_done;
}

/* ---- bulk IN pump ---- */

static void lock(struct usb_cdc *c)
{
    if (c->hal.lock != NULL) {
        c->hal.lock(c->hal.ctx);
    }
}

static void unlock(struct usb_cdc *c)
{
    if (c->hal.unlock != NULL) {
        c->hal.unlock(c->hal.ctx);
    }
}

static bool send_packet(struct usb_cdc *c, int port, const uint8_t *data, size_t len)
{
    struct usb_cdc_pump *p = &c->pump[port];
    if (c->hal.write == NULL || !c->hal.write(c->hal.ctx, bulk_in_ep[port], data, len)) {
        return false;
    }
    p->ready = false;
    p->retry = USB_CDC_RETRY_TICKS;
    p->last_full = len == USB_CDC_PACKET;
    return true;
}

/* `force`: the completion and retry paths; a plain kick (0) only sends
 * while the endpoint is idle. */
static void pump(struct usb_cdc *c, int port, bool force)
{
    struct usb_cdc_pump *p = &c->pump[port];
    const struct usb_cdc_port_hooks *h = &c->port[port];
    if (c->device == NULL || !usb_device_connected(c->device) || h->tx_pending == NULL || h->tx_pop == NULL) {
        return;
    }
    lock(c);
    if (p->staged) {
        /* A previous HAL write failed: retry the same packet before popping more. */
        if (send_packet(c, port, p->staged_data, p->staged_len)) {
            p->staged = false;
        }
    } else if (h->tx_pending(h->ctx)) {
        if (force || p->ready) {
            size_t n = 0;
            while (n < USB_CDC_PACKET && h->tx_pop(h->ctx, &p->staged_data[n])) {
                ++n;
            }
            if (n != 0) {
                p->staged_len = (uint8_t)n;
                p->staged = true;
                if (send_packet(c, port, p->staged_data, n)) {
                    p->staged = false;
                }
            }
        }
    } else if (p->last_full) {
        /* A full packet with nothing behind it: terminate with an empty packet. */
        (void)send_packet(c, port, NULL, 0);
    } else {
        p->ready = true;
    }
    unlock(c);
}

void usb_cdc_kick(struct usb_cdc *c, enum usb_cdc_port_id port)
{
    if ((unsigned)port < USB_CDC_PORT_COUNT) {
        pump(c, (int)port, false);
    }
}

/* ---- OUT flow control ----
 *
 * Deviation from v2.95, where a fast host can lose data on COM3: a port with rx_room keeps the rest of a packet and
 * leaves the endpoint buffer un-armed, so the controller answers the host's next packet with NAK and the host retries until the rest has been taken. Nothing changes on the wire. */

static bool flow_controlled(const struct usb_cdc *c, int port)
{
    return c->port[port].rx_room != NULL && c->hal.read_held != NULL && c->hal.release != NULL;
}

/* Hands over what fits; once the packet is gone, re-arms the endpoint. */
static void rx_feed(struct usb_cdc *c, int port)
{
    struct usb_cdc_rx_hold *r = &c->rx[port];
    const struct usb_cdc_port_hooks *h = &c->port[port];
    const size_t left = (size_t)(r->len - r->pos);
    const size_t room = h->rx_room(h->ctx);
    const size_t n = left < room ? left : room;

    if (n != 0 && h->rx != NULL) {
        h->rx(h->ctx, &r->data[r->pos], n);
    }
    r->pos = (uint8_t)(r->pos + n);
    if (r->pos == r->len) {
        r->held = false;
        (void)c->hal.release(c->hal.ctx, bulk_out_ep[port]);
    }
}

/* Reads the next packet of the endpoint into the hold and hands over what fits. False when there was none. */
static bool rx_take(struct usb_cdc *c, int port)
{
    struct usb_cdc_rx_hold *r = &c->rx[port];
    const int n = c->hal.read_held(c->hal.ctx, bulk_out_ep[port], r->data, sizeof r->data);

    if (n < 0) {
        return false;
    }
    r->len = (uint8_t)n;
    r->pos = 0;
    r->held = true;
    rx_feed(c, port);
    return true;
}

static void rx_service(struct usb_cdc *c, int port)
{
    struct usb_cdc_rx_hold *r = &c->rx[port];

    lock(c);
    while (r->held || r->waiting != 0) {
        if (r->held) {
            rx_feed(c, port);
            if (r->held) {
                break;   /* still no room */
            }
        } else {
            --r->waiting;
            if (!rx_take(c, port)) {
                r->waiting = 0;
            }
        }
    }
    unlock(c);
}

void usb_cdc_tick(struct usb_cdc *c)
{
    for (int i = 0; i < USB_CDC_PORT_COUNT; ++i) {
        struct usb_cdc_pump *p = &c->pump[i];
        if (p->retry != 0 && --p->retry == 0) {
            pump(c, i, true);
        }
        if (flow_controlled(c, i) && (c->rx[i].held || c->rx[i].waiting != 0)) {
            rx_service(c, i);
        }
    }
}

void usb_cdc_bus_reset(struct usb_cdc *c)
{
    memset(c->rx, 0, sizeof c->rx);
}

static int port_for_bulk(uint8_t ep, bool in)
{
    const uint8_t *table = in ? bulk_in_ep : bulk_out_ep;
    for (int i = 0; i < USB_CDC_PORT_COUNT; ++i) {
        if (table[i] == ep) {
            return i;
        }
    }
    return -1;
}

bool usb_cdc_out_event(struct usb_cdc *c, uint8_t ep_address)
{
    uint8_t buf[USB_CDC_PACKET];
    if (ep_address == 0x01) {
        int n = c->hal.read != NULL ? c->hal.read(c->hal.ctx, ep_address, buf, sizeof buf) : -1;
        return n >= 0 && hid_out(c, buf, (size_t)n);
    }
    int port = port_for_bulk(ep_address, false);
    if (port >= 0 && flow_controlled(c, port)) {
        struct usb_cdc_rx_hold *r = &c->rx[port];
        if (r->held || r->waiting != 0) {
            /* A packet is still being handed over: this one stays in the endpoint, in order, until the tick reads it. */
            if (r->waiting != UINT8_MAX) {
                ++r->waiting;
            }
            return true;
        }
        return rx_take(c, port);
    }
    if (port < 0 || c->hal.read == NULL) {
        return false;
    }
    int n = c->hal.read(c->hal.ctx, ep_address, buf, sizeof buf);
    if (n < 0) {
        return false;
    }
    if (c->port[port].rx != NULL) {
        c->port[port].rx(c->port[port].ctx, buf, (size_t)n);
    }
    return true;
}

bool usb_cdc_in_complete(struct usb_cdc *c, uint8_t ep_address)
{
    if (ep_address == 0x81) {
        if (c->hid_in_complete != NULL) {
            c->hid_in_complete(c->hid_ctx);
        }
        return true;
    }
    int port = port_for_bulk(ep_address, true);
    if (port >= 0) {
        c->pump[port].retry = 0;
        pump(c, port, true);
        return true;
    }
    for (int i = 0; i < USB_CDC_PORT_COUNT; ++i) {
        if (notify_ep[i] == ep_address) {
            return true;         /* notification delivered; nothing follows */
        }
    }
    return false;
}

/* ---- notifications ---- */

/* Notification header (8 bytes per port): bmRequestType 0x0a (sic), bNotification 0x20, wValue 0,
 * wIndex = the port's control interface, wLength 2. */
bool usb_cdc_send_serial_state(struct usb_cdc *c, enum usb_cdc_port_id port, bool dcd, bool dsr, bool ring)
{
    if ((unsigned)port >= USB_CDC_PORT_COUNT || c->hal.write == NULL) {
        return false;
    }
    c->notify[0] = 0x0a;
    c->notify[1] = 0x20;
    c->notify[2] = 0;
    c->notify[3] = 0;
    c->notify[4] = notify_interface[port];
    c->notify[5] = 0;
    c->notify[6] = 2;
    c->notify[7] = 0;
    c->notify[8] = (uint8_t)((dcd ? 1 : 0) | (dsr ? 2 : 0) | (ring ? 8 : 0));
    c->notify[9] = 0;
    return c->hal.write(c->hal.ctx, notify_ep[port], c->notify, NOTIFY_LEN);
}

/* ---- serial layer hooks ---- */

static bool uart_tx_pending(void *ctx)
{
    return uart_port_usb_tx_pending(((struct usb_cdc_uart_binding *)ctx)->uart);
}

static bool uart_tx_pop(void *ctx, uint8_t *out)
{
    return uart_port_usb_tx_pop(((struct usb_cdc_uart_binding *)ctx)->uart, out);
}

static void uart_rx(void *ctx, const uint8_t *data, size_t len)
{
    uart_port_usb_rx_push(((struct usb_cdc_uart_binding *)ctx)->uart, data, len);
}

static void uart_line_coding(void *ctx, const uint8_t block[USB_CDC_LINE_CODING_LEN])
{
    struct usb_cdc_uart_binding *b = ctx;
    memcpy(b->pending_coding, block, USB_CDC_LINE_CODING_LEN);   /* a newer request before the service replaces it */
    b->coding_pending = true;
}

void usb_cdc_uart_binding_service(struct usb_cdc *c, struct usb_cdc_uart_binding *b)
{
    uint8_t block[USB_CDC_LINE_CODING_LEN];
    if (!b->coding_pending) {
        return;
    }
    if (c->hal.lock != NULL) c->hal.lock(c->hal.ctx);       /* the USB interrupt may be writing a newer block */
    memcpy(block, b->pending_coding, sizeof block);
    b->coding_pending = false;
    if (c->hal.unlock != NULL) c->hal.unlock(c->hal.ctx);
    uart_port_set_line_coding(b->uart, block);
}

static void uart_lines(void *ctx, bool dtr, bool rts)
{
    struct usb_cdc_uart_binding *b = ctx;
    if (b->ptt != NULL && b->ptt_port != USB_PORT_NONE) {
        usb_ptt_port_lines(b->ptt, (enum usb_serial_port)b->ptt_port, dtr, rts);
    }
}

void usb_cdc_hooks_for_uart(struct usb_cdc_port_hooks *h, struct usb_cdc_uart_binding *b)
{
    h->ctx = b;
    h->tx_pending = uart_tx_pending;
    h->tx_pop = uart_tx_pop;
    h->rx = uart_rx;
    h->line_coding = uart_line_coding;
    h->control_lines = uart_lines;
    h->rx_room = NULL;
}

static bool com3_tx_pending(void *ctx)
{
    return com3_fifo_to_host_pending(((struct usb_cdc_com3_binding *)ctx)->fifo);
}

static bool com3_tx_pop(void *ctx, uint8_t *out)
{
    return com3_fifo_pop_to_host(((struct usb_cdc_com3_binding *)ctx)->fifo, out);
}

static void com3_rx(void *ctx, const uint8_t *data, size_t len)
{
    com3_fifo_push_from_host(((struct usb_cdc_com3_binding *)ctx)->fifo, data, len);
}

static size_t com3_room(void *ctx)
{
    return com3_fifo_from_host_room(((struct usb_cdc_com3_binding *)ctx)->fifo);
}

static void com3_line_coding(void *ctx, const uint8_t block[USB_CDC_LINE_CODING_LEN])
{
    struct com3_line_coding decoded;
    (void)com3_fifo_set_line_coding(((struct usb_cdc_com3_binding *)ctx)->fifo, block, &decoded);
}

/* Only RTS reaches the PTT logic for the FSK port; DTR is ignored. */
static void com3_lines(void *ctx, bool dtr, bool rts)
{
    struct usb_cdc_com3_binding *b = ctx;
    (void)dtr;
    if (b->ptt != NULL) {
        usb_ptt_fsk_rts(b->ptt, rts);
    }
}

void usb_cdc_hooks_for_com3(struct usb_cdc_port_hooks *h, struct usb_cdc_com3_binding *b)
{
    h->ctx = b;
    h->tx_pending = com3_tx_pending;
    h->tx_pop = com3_tx_pop;
    h->rx = com3_rx;
    h->line_coding = com3_line_coding;
    h->control_lines = com3_lines;
    h->rx_room = com3_room;
}
