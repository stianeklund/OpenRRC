/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Four CDC virtual COM ports and the HID control interface on top of usb_device. The ports are
 * bridged to the serial layer through `struct usb_cdc_port_hooks`; ready-made hooks exist for
 * `uart_port` and `com3_fifo`. The HID command processor is not part of this module: it receives
 * complete 64-byte OUT reports through `hid_out_report`.
 *
 * Concurrency: the caller serializes every entry point; `hal.lock/unlock` (optional) bracket each
 * pump, e.g. by masking the USB interrupt. */
#ifndef RRC_USB_CDC_H
#define RRC_USB_CDC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "usb/usb_device.h"

enum {
    USB_CDC_PORT_COUNT = 4,
    USB_CDC_PACKET = 64,
    USB_CDC_LINE_CODING_LEN = 7,
    USB_CDC_RETRY_TICKS = 5,
    USB_HID_REPORT_LEN = 64,
};

/* Software port numbers as v2.95 uses them (not the interface order). */
enum usb_cdc_port_id {
    USB_CDC_PORT_COM0 = 0,   /* UART2, interface 3, bulk 0x08/0x88, notify 0x87 */
    USB_CDC_PORT_COM1 = 1,   /* UART0, interface 5, bulk 0x0b/0x8b, notify 0x8a */
    USB_CDC_PORT_COM2 = 2,   /* UART3, interface 1, bulk 0x05/0x85, notify 0x84 */
    USB_CDC_PORT_FSK = 3,    /* COM3 / FSK, interface 7, bulk 0x0e/0x8e, notify 0x8d */
};

struct usb_cdc_port_hooks {
    void *ctx;
    bool (*tx_pending)(void *ctx);                      /* bytes waiting for the host */
    bool (*tx_pop)(void *ctx, uint8_t *out);            /* next byte for the host */
    void (*rx)(void *ctx, const uint8_t *data, size_t len);   /* bytes from the host */
    void (*line_coding)(void *ctx, const uint8_t block[USB_CDC_LINE_CODING_LEN]);
    void (*control_lines)(void *ctx, bool dtr, bool rts);
    /* Optional flow control: bytes `rx` takes now. A packet that does not fit whole is kept: its endpoint buffer is
     * not re-armed, so the host's next packet is refused (NAK) until usb_cdc_tick has handed over the rest. NULL: every
     * packet is passed on at once. Needs the HAL's read_held and release. */
    size_t (*rx_room)(void *ctx);
};

struct usb_cdc_hal {
    void *ctx;
    bool (*write)(void *ctx, uint8_t ep_in_address, const uint8_t *data, size_t len);
    /* Read one OUT packet; returns its length (<= cap) or -1. */
    int (*read)(void *ctx, uint8_t ep_out_address, uint8_t *buf, size_t cap);
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    /* For flow-controlled ports: read one OUT packet without re-arming its buffer (-1: none), and re-arm it. */
    int (*read_held)(void *ctx, uint8_t ep_out_address, uint8_t *buf, size_t cap);
    bool (*release)(void *ctx, uint8_t ep_out_address);
};

/* An OUT packet of a flow-controlled port that is not handed over yet. */
struct usb_cdc_rx_hold {
    bool held;                   /* data[pos..len) is still to go; the endpoint buffer is not re-armed */
    uint8_t len, pos;
    uint8_t waiting;             /* OUT events that came in while held: packets still in the endpoint (double buffer) */
    uint8_t data[USB_CDC_PACKET];
};

struct usb_cdc_pump {
    bool ready;                  /* idle: nothing in flight */
    bool last_full;              /* the last packet was full: an empty one must follow */
    uint8_t retry;               /* ticks until a forced retry; 0 = off */
    uint8_t staged_len;          /* a packet popped from the port but not yet accepted by the HAL */
    bool staged;
    uint8_t staged_data[USB_CDC_PACKET];
};

struct usb_cdc {
    struct usb_cdc_hal hal;
    struct usb_cdc_port_hooks port[USB_CDC_PORT_COUNT];
    void (*hid_out_report)(void *ctx, const uint8_t report[USB_HID_REPORT_LEN]);
    void (*hid_in_complete)(void *ctx);
    void *hid_ctx;
    const struct usb_device *device;   /* its `connected` flag gates every pump */
    struct usb_cdc_pump pump[USB_CDC_PORT_COUNT];
    struct usb_cdc_rx_hold rx[USB_CDC_PORT_COUNT];
    uint8_t line_coding[USB_CDC_PORT_COUNT][USB_CDC_LINE_CODING_LEN];
    uint8_t hid_idle, hid_protocol;
    uint8_t hid_report[USB_HID_REPORT_LEN];   /* last SET_REPORT data, returned by GET_REPORT */
    uint8_t notify[10];
};

void usb_cdc_init(struct usb_cdc *c, const struct usb_cdc_hal *hal, const struct usb_device *device);
void usb_cdc_set_port(struct usb_cdc *c, enum usb_cdc_port_id port, const struct usb_cdc_port_hooks *hooks);
void usb_cdc_set_hid(struct usb_cdc *c, void *ctx,
                     void (*out_report)(void *ctx, const uint8_t report[USB_HID_REPORT_LEN]),
                     void (*in_complete)(void *ctx));

/* Class handler for usb_device (HID and CDC requests). `c` is the ctx. */
void usb_cdc_class_ops(struct usb_cdc *c, struct usb_class_ops *out);

/* Endpoint events. `ep_address` is the full address (0x05, 0x85, ...). Unknown endpoints are
 * ignored and return false. */
bool usb_cdc_out_event(struct usb_cdc *c, uint8_t ep_address);
bool usb_cdc_in_complete(struct usb_cdc *c, uint8_t ep_address);

/* "Something may be waiting": the pump without force (callers: the serial layer). */
void usb_cdc_kick(struct usb_cdc *c, enum usb_cdc_port_id port);

/* 1 ms tick: forced retry of a pump after USB_CDC_RETRY_TICKS without a completion, and the rest of a held OUT packet
 * for each flow-controlled port that has room again. */
void usb_cdc_tick(struct usb_cdc *c);

/* USB bus reset: the controller has emptied the endpoint buffers, so nothing is held any more. */
void usb_cdc_bus_reset(struct usb_cdc *c);

/* CDC SerialState notification (10 bytes on the port's notification endpoint). */
bool usb_cdc_send_serial_state(struct usb_cdc *c, enum usb_cdc_port_id port, bool dcd, bool dsr, bool ring);

/* Interface number -> port (1->2, 3->0, 5->1, 7->3), or -1. */
int usb_cdc_port_for_interface(unsigned interface);

/* Hooks for the existing serial layer. */
struct uart_port;
struct com3_fifo;
struct usb_ptt;

/* UART-backed port: `ptt` (may be NULL) receives DTR/RTS as `ptt_port` (enum usb_serial_port). */
struct usb_cdc_uart_binding {
    struct uart_port *uart;
    struct usb_ptt *ptt;
    int ptt_port;
    /* SET_LINE_CODING arrives in the USB interrupt. uart_port_set_line_coding formats a log line (snprintf, 128-byte
     * buffer) and flushes the rings, which took about 500 bytes of IRQ stack on every enumeration. The hook only keeps
     * the block; usb_cdc_uart_binding_service() applies it from the main loop (port: the 1 ms USB service). */
    uint8_t pending_coding[USB_CDC_LINE_CODING_LEN];
    volatile bool coding_pending;
};
struct usb_cdc_com3_binding {
    struct com3_fifo *fifo;
    struct usb_ptt *ptt;
};
void usb_cdc_hooks_for_uart(struct usb_cdc_port_hooks *h, struct usb_cdc_uart_binding *b);
/* Main loop: apply a line coding the host set since the last call. */
void usb_cdc_uart_binding_service(struct usb_cdc *c, struct usb_cdc_uart_binding *b);
void usb_cdc_hooks_for_com3(struct usb_cdc_port_hooks *h, struct usb_cdc_com3_binding *b);

#endif
