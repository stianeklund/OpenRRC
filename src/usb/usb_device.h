/* SPDX-License-Identifier: GPL-3.0-or-later */
/* USB device control-transfer engine of the RRC-1258. Endpoint zero only: SETUP decode, standard
 * requests, descriptor delivery, 64-byte IN chunking. Class requests (HID, CDC) go to a
 * `usb_class_ops` handler and all hardware access goes through `usb_device_hal`. Nothing here touches registers.
 *
 * Concurrency: the caller serializes every entry point. */
#ifndef RRC_USB_DEVICE_H
#define RRC_USB_DEVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum {
    USB_EP0_PACKET = 64,
    USB_INTERFACE_COUNT = 9,          /* bNumInterfaces of the only configuration */
    USB_SETUP_LEN = 8,
    USB_CTRL_BUFFER = 64,             /* OUT data stage capacity */
};

/* bmRequestType fields. */
enum { USB_DIR_IN = 0x80, USB_TYPE_MASK = 0x60, USB_TYPE_STANDARD = 0x00, USB_TYPE_CLASS = 0x20,
       USB_RECIP_MASK = 0x1f, USB_RECIP_DEVICE = 0, USB_RECIP_INTERFACE = 1, USB_RECIP_ENDPOINT = 2 };

struct usb_setup {
    uint8_t request_type;
    uint8_t request;
    uint16_t value;
    uint16_t index;
    uint16_t length;
};

/* Hardware abstraction. Every call returns false on failure (the HAL bounds its own waits).
 * `write_ep0` must copy the bytes before returning; len 0 is a zero-length packet. */
struct usb_device_hal {
    void *ctx;
    bool (*write_ep0)(void *ctx, const uint8_t *data, size_t len);
    bool (*stall_ep0)(void *ctx);
    bool (*set_address)(void *ctx, uint8_t address);
    bool (*set_configured)(void *ctx, bool configured);
    bool (*realize_endpoint)(void *ctx, uint8_t ep_address, uint16_t max_packet);
    bool (*disable_endpoint)(void *ctx, uint8_t ep_address);
    bool (*set_endpoint_halt)(void *ctx, uint8_t ep_address, bool halt);
    log_fn log;
    uint8_t (*debug_level)(void *ctx);
};

/* What a class handler wants done with a class SETUP. */
enum usb_class_result {
    USB_CLASS_STALL,
    USB_CLASS_STATUS,    /* no data stage needed (or already handled): send the status */
    USB_CLASS_DATA_IN,   /* send xfer.in[0..in_len) (clipped to wLength) */
    USB_CLASS_DATA_OUT,  /* receive wLength bytes (<= USB_CTRL_BUFFER), then call out_done */
};

struct usb_class_xfer {
    const uint8_t *in;
    size_t in_len;
};

struct usb_class_ops {
    void *ctx;
    enum usb_class_result (*setup)(void *ctx, const struct usb_setup *s, struct usb_class_xfer *x);
    /* The OUT data stage is complete; false stalls the status stage. */
    bool (*out_done)(void *ctx, const struct usb_setup *s, const uint8_t *data, size_t len);
};

enum usb_ep0_phase {
    USB_EP0_IDLE,
    USB_EP0_DATA_IN,
    USB_EP0_DATA_OUT,
    USB_EP0_STATUS_IN,    /* zero-length IN sent, waiting for its completion */
    USB_EP0_STATUS_OUT,   /* host-to-device status of an IN transfer */
    USB_EP0_STALLED,
};

struct usb_device_config {
    bool fixed_serial;    /* settings byte settings_off_usb_serial != 0: use the fixed "125812345678" */
    uint32_t serial;      /* the unit's serial number */
};

struct usb_device {
    struct usb_device_hal hal;
    struct usb_class_ops cls;
    struct usb_device_config config;

    enum usb_ep0_phase phase;
    struct usb_setup setup;
    uint8_t configuration;                 /* 0 = not configured */
    uint8_t pending_address;               /* applied when the SET_ADDRESS status completes */
    bool address_pending;
    uint8_t address;
    bool self_powered, remote_wakeup;
    uint32_t endpoint_mask;                /* realized endpoints, bit = physical index */
    uint32_t halt_mask;
    uint8_t interface_alt[USB_INTERFACE_COUNT];

    const uint8_t *in_data;
    size_t in_remaining;
    bool in_zlp;                           /* a zero-length packet must terminate the data stage */
    uint8_t out_buf[USB_CTRL_BUFFER];
    size_t out_expected, out_used;
    uint8_t serial_scratch[26];

    bool connected;                        /* set by a bus reset, cleared by the timer */
    uint8_t disconnect_ticks;              /* 100 ms ticks left after a suspend */
};

/* Endpoints realized by every bus reset: address and maximum packet size. */
struct usb_ep_config {
    uint8_t address;
    uint16_t max_packet;
};
enum { USB_BOOT_ENDPOINT_COUNT = 16, USB_DISCONNECT_TICKS = 10 };
const struct usb_ep_config *usb_boot_endpoints(void);
uint8_t usb_endpoint_address(uint8_t physical_index);

/* Physical endpoint index of an endpoint address (LPC23xx: 2 * number + (IN ? 1 : 0)). */
uint8_t usb_physical_endpoint(uint8_t ep_address);

/* class handler may be all-NULL: every class request then stalls. */
void usb_device_init(struct usb_device *d, const struct usb_device_hal *hal,
                     const struct usb_class_ops *cls, const struct usb_device_config *config);
void usb_device_set_serial(struct usb_device *d, uint32_t serial, bool fixed_serial);

/* Bus reset: address 0, unconfigured, only endpoint zero in use; marks the device connected.
 * The HAL realizes usb_boot_endpoints() itself. */
void usb_device_bus_reset(struct usb_device *d);

/* Suspend starts a 1 s disconnect countdown that a resume does NOT cancel;
 * only a bus reset does. Call usb_device_tick_100ms every 100 ms: it returns true once, when the
 * countdown runs out and `connected` drops. */
void usb_device_suspend(struct usb_device *d);
/* The host resumed the bus before or after the countdown ended: connected again. v2.95 ignores it. */
void usb_device_resume(struct usb_device *d);
bool usb_device_tick_100ms(struct usb_device *d);

/* Decode and start a control request. Returns false when the request was stalled or a HAL call
 * failed (the stall has been issued whenever possible). */
bool usb_device_handle_setup(struct usb_device *d, const uint8_t raw[USB_SETUP_LEN]);

/* EP0 IN packet finished: next data packet, terminating ZLP, status, or deferred SET_ADDRESS. */
bool usb_device_ep0_in_complete(struct usb_device *d);

/* EP0 OUT packet received (data stage of a host-to-device request or the status of an IN one). */
bool usb_device_ep0_out(struct usb_device *d, const uint8_t *data, size_t len);

bool usb_device_configured(const struct usb_device *d);
bool usb_device_connected(const struct usb_device *d);

#endif
