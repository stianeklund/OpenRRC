/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "usb/usb_device.h"

#include <string.h>

#include "usb/usb_descriptors.h"

enum {
    REQ_GET_STATUS = 0, REQ_CLEAR_FEATURE = 1, REQ_SET_FEATURE = 3, REQ_SET_ADDRESS = 5,
    REQ_GET_DESCRIPTOR = 6, REQ_GET_CONFIGURATION = 8, REQ_SET_CONFIGURATION = 9,
    REQ_GET_INTERFACE = 10, REQ_SET_INTERFACE = 11,
    DESC_DEVICE = 1, DESC_CONFIGURATION = 2, DESC_STRING = 3, DESC_DEVICE_QUALIFIER = 6, DESC_HID = 0x21, DESC_HID_REPORT = 0x22,
    FEATURE_ENDPOINT_HALT = 0, FEATURE_DEVICE_REMOTE_WAKEUP = 1,
    DESC_TYPE_ENDPOINT = 5, DESC_TYPE_INTERFACE = 4, DESC_TYPE_CONFIGURATION = 2,
    CONFIG_ATTR_SELF_POWERED = 0x40,
};

uint8_t usb_physical_endpoint(uint8_t ep_address)
{
    return (uint8_t)(2u * (ep_address & 15u) + ((ep_address & 0x80u) != 0u ? 1u : 0u));
}

static uint32_t ep_bit(uint8_t ep_address)
{
    return UINT32_C(1) << usb_physical_endpoint(ep_address);
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static void reset_state(struct usb_device *d);

void usb_device_init(struct usb_device *d, const struct usb_device_hal *hal,
                     const struct usb_class_ops *cls, const struct usb_device_config *config)
{
    memset(d, 0, sizeof *d);
    if (hal != NULL) {
        d->hal = *hal;
    }
    if (cls != NULL) {
        d->cls = *cls;
    }
    if (config != NULL) {
        d->config = *config;
    }
    reset_state(d);
}

void usb_device_set_serial(struct usb_device *d, uint32_t serial, bool fixed_serial)
{
    d->config.serial = serial;
    d->config.fixed_serial = fixed_serial;
}

static void reset_state(struct usb_device *d)
{
    d->phase = USB_EP0_IDLE;
    d->configuration = 0;
    d->address = 0;
    d->address_pending = false;
    d->self_powered = false;
    d->remote_wakeup = false;
    d->endpoint_mask = ep_bit(0) | ep_bit(0x80);
    d->halt_mask = 0;
    memset(d->interface_alt, 0, sizeof d->interface_alt);
    d->in_remaining = 0;
    d->in_zlp = false;
}

/* Runs inside the USB interrupt on the port: no formatted output here (newlib's vsnprintf needs several hundred
 * bytes of IRQ stack), only fixed text. */
static void log_text(const struct usb_device *d, unsigned min_level, const char *text)
{
    if (d->hal.log == NULL) {
        return;
    }
    if (min_level != 0 && (d->hal.debug_level == NULL || d->hal.debug_level(d->hal.ctx) < min_level)) {
        return;
    }
    d->hal.log(d->hal.ctx, LOG_TAG_MIN(LOG_USB, min_level), text);
}

static void log_unknown_descriptor(const struct usb_device *d, uint8_t type)
{
    static const char prefix[] = "usb: unknown descriptor type ";
    char text[sizeof prefix + 3];
    char digits[3];
    size_t n = 0, len = sizeof prefix - 1;

    memcpy(text, prefix, len);
    do {
        digits[n++] = (char)('0' + type % 10u);
        type = (uint8_t)(type / 10u);
    } while (type != 0);
    while (n != 0) {
        text[len++] = digits[--n];
    }
    text[len] = '\0';
    log_text(d, 0, text);
}

void usb_device_bus_reset(struct usb_device *d)
{
    log_text(d, 2, "usb: bus reset");
    reset_state(d);
    d->connected = true;
    d->disconnect_ticks = 0;
}

void usb_device_suspend(struct usb_device *d)
{
    log_text(d, 2, "usb: suspended");
    d->disconnect_ticks = USB_DISCONNECT_TICKS;
}

void usb_device_resume(struct usb_device *d)
{
    log_text(d, 2, "usb: resumed");
    d->connected = true;
    d->disconnect_ticks = 0;
}

bool usb_device_tick_100ms(struct usb_device *d)
{
    if (d->disconnect_ticks != 0 && --d->disconnect_ticks == 0) {
        d->connected = false;
        return true;
    }
    return false;
}

bool usb_device_connected(const struct usb_device *d)
{
    return d->connected;
}

static const struct usb_ep_config boot_endpoints[USB_BOOT_ENDPOINT_COUNT] = {
    {0x00, 64}, {0x80, 64}, {0x01, 64}, {0x81, 64}, {0x84, 16}, {0x05, 64}, {0x85, 64}, {0x87, 16},
    {0x08, 64}, {0x88, 64}, {0x8a, 16}, {0x0b, 64}, {0x8b, 64}, {0x8d, 16}, {0x0e, 64}, {0x8e, 64},
};

const struct usb_ep_config *usb_boot_endpoints(void)
{
    return boot_endpoints;
}

uint8_t usb_endpoint_address(uint8_t physical_index)
{
    return (uint8_t)((physical_index >> 1) | ((physical_index & 1u) != 0 ? 0x80u : 0u));
}

bool usb_device_configured(const struct usb_device *d)
{
    return d->configuration != 0;
}

/* ---- EP0 transmit ---- */

static bool stall_ep0(struct usb_device *d, bool logged)
{
    d->phase = USB_EP0_STALLED;
    d->address_pending = false;
    d->in_remaining = 0;
    d->in_zlp = false;
    if (logged) {
        log_text(d, 0, "usb: endpoint 0 stalled");
    }
    if (d->hal.stall_ep0 != NULL) {
        (void)d->hal.stall_ep0(d->hal.ctx);
    }
    return false;
}

static bool stall(struct usb_device *d) { return stall_ep0(d, true); }

static bool write_ep0(struct usb_device *d, const uint8_t *p, size_t n)
{
    if (d->hal.write_ep0 == NULL || !d->hal.write_ep0(d->hal.ctx, p, n)) {
        d->phase = USB_EP0_IDLE;
        return false;
    }
    return true;
}

/* Next packet of the data stage. Deviation from v2.95, which always ends the stage with an extra empty packet: this
 * implementation sends the terminating zero-length packet only when the host can still be
 * waiting for data: the data ended on a packet boundary and is shorter than wLength. */
static bool send_next_packet(struct usb_device *d)
{
    if (d->in_remaining != 0) {
        size_t n = d->in_remaining < USB_EP0_PACKET ? d->in_remaining : USB_EP0_PACKET;
        if (!write_ep0(d, d->in_data, n)) {
            return false;
        }
        d->in_data += n;
        d->in_remaining -= n;
        return true;
    }
    if (d->in_zlp) {
        d->in_zlp = false;
        return write_ep0(d, NULL, 0);
    }
    d->phase = USB_EP0_STATUS_OUT;
    return true;
}

static bool start_data_in(struct usb_device *d, const uint8_t *data, size_t len)
{
    size_t wanted = d->setup.length;
    size_t n = len < wanted ? len : wanted;
    d->in_data = data;
    d->in_remaining = n;
    d->in_zlp = n < wanted && n % USB_EP0_PACKET == 0;
    d->phase = USB_EP0_DATA_IN;
    return send_next_packet(d);
}

static bool start_status_in(struct usb_device *d)
{
    d->phase = USB_EP0_STATUS_IN;
    return write_ep0(d, NULL, 0);
}

/* ---- configuration / interfaces ---- */

static bool disable_all_endpoints(struct usb_device *d)
{
    for (uint8_t n = 1; n < 16; ++n) {
        if ((d->endpoint_mask & ep_bit(n)) != 0 && d->hal.disable_endpoint != NULL &&
            !d->hal.disable_endpoint(d->hal.ctx, n)) {
            return false;
        }
        uint8_t in = (uint8_t)(n | 0x80u);
        if ((d->endpoint_mask & ep_bit(in)) != 0 && d->hal.disable_endpoint != NULL &&
            !d->hal.disable_endpoint(d->hal.ctx, in)) {
            return false;
        }
    }
    d->endpoint_mask = ep_bit(0) | ep_bit(0x80);
    d->halt_mask = 0;
    return true;
}

static bool realize(struct usb_device *d, const uint8_t *ep_desc)
{
    uint8_t address = ep_desc[2];
    if (d->hal.realize_endpoint != NULL &&
        !d->hal.realize_endpoint(d->hal.ctx, address, le16(ep_desc + 4))) {
        return false;
    }
    /* The realization is followed by two clear-status commands. */
    if (d->hal.set_endpoint_halt != NULL && !d->hal.set_endpoint_halt(d->hal.ctx, address, false)) {
        return false;
    }
    d->endpoint_mask |= ep_bit(address);
    return true;
}

/* Walk the configuration: alternate-setting-zero endpoints (all of `interface` when it is not
 * negative) are realized. */
static bool realize_endpoints(struct usb_device *d, int interface)
{
    int current = -1;
    unsigned alt = 0;
    for (size_t pos = 0; pos + 2 <= USB_CONFIG_DESC_LEN && usb_config_descriptor[pos] != 0;
         pos += usb_config_descriptor[pos]) {
        const uint8_t *desc = usb_config_descriptor + pos;
        if (desc[1] == DESC_TYPE_INTERFACE) {
            current = desc[2];
            alt = desc[3];
        } else if (desc[1] == DESC_TYPE_ENDPOINT && alt == 0 &&
                   (interface < 0 || interface == current)) {
            if (!realize(d, desc)) {
                return false;
            }
        }
    }
    return true;
}

static bool set_configuration(struct usb_device *d, uint8_t value)
{
    if (value > 1) {
        return false;                                  /* only configuration 1 exists */
    }
    if (!disable_all_endpoints(d)) {
        return false;
    }
    if (d->hal.set_configured != NULL && !d->hal.set_configured(d->hal.ctx, value != 0)) {
        return false;
    }
    memset(d->interface_alt, 0, sizeof d->interface_alt);
    d->configuration = value;
    if (value == 0) {
        return true;
    }
    d->self_powered = (usb_config_descriptor[7] & CONFIG_ATTR_SELF_POWERED) != 0;
    return realize_endpoints(d, -1);
}

/* Only alternate setting zero exists for every interface, so SET_INTERFACE(alt 0) just re-realizes
 * the interface's endpoints (data toggles restart, stalls clear). */
static bool set_interface(struct usb_device *d, uint16_t interface, uint16_t alt)
{
    if (d->configuration == 0 || interface >= USB_INTERFACE_COUNT || alt != 0) {
        return false;
    }
    return realize_endpoints(d, interface);
}

/* ---- requests ---- */

static bool endpoint_known(const struct usb_device *d, uint16_t index)
{
    if ((index & 0xff70u) != 0) {
        return false;
    }
    uint8_t ep = (uint8_t)index;
    if ((d->endpoint_mask & ep_bit(ep)) == 0) {
        return false;
    }
    return d->configuration != 0 || (ep & 15u) == 0;
}

static bool request_get_status(struct usb_device *d, const struct usb_setup *s, uint8_t status[2])
{
    status[0] = status[1] = 0;
    switch (s->request_type & USB_RECIP_MASK) {
    case USB_RECIP_DEVICE:
        status[0] = (uint8_t)((d->self_powered ? 1 : 0) | (d->remote_wakeup ? 2 : 0));
        return true;
    case USB_RECIP_INTERFACE:
        return d->configuration != 0 && s->index < USB_INTERFACE_COUNT;
    case USB_RECIP_ENDPOINT:
        if (!endpoint_known(d, s->index)) {
            return false;
        }
        status[0] = (d->halt_mask & ep_bit((uint8_t)s->index)) != 0 ? 1 : 0;
        return true;
    default:
        return false;
    }
}

static bool request_feature(struct usb_device *d, const struct usb_setup *s, bool set)
{
    switch (s->request_type & USB_RECIP_MASK) {
    case USB_RECIP_DEVICE:
        if (s->value != FEATURE_DEVICE_REMOTE_WAKEUP) {
            return false;
        }
        d->remote_wakeup = set;
        return true;
    case USB_RECIP_ENDPOINT: {
        if (s->value != FEATURE_ENDPOINT_HALT || !endpoint_known(d, s->index) ||
            (s->index & 15u) == 0) {
            return false;
        }
        uint8_t ep = (uint8_t)s->index;
        if (d->hal.set_endpoint_halt != NULL && !d->hal.set_endpoint_halt(d->hal.ctx, ep, set)) {
            return false;
        }
        if (set) {
            d->halt_mask |= ep_bit(ep);
        } else {
            d->halt_mask &= ~ep_bit(ep);
        }
        return true;
    }
    default:
        return false;
    }
}

static bool request_get_descriptor(struct usb_device *d, const struct usb_setup *s,
                                   const uint8_t **data, size_t *len)
{
    uint8_t type = (uint8_t)(s->value >> 8);
    uint8_t index = (uint8_t)s->value;
    *data = NULL;
    *len = 0;
    if ((s->request_type & USB_RECIP_MASK) == USB_RECIP_INTERFACE) {
        if (s->index != 0 || index != 0) {
            return false;
        }
        if (type == DESC_HID) {
            *data = usb_config_descriptor + USB_HID_CLASS_DESC_OFFSET;
            *len = USB_HID_CLASS_DESC_LEN;
            return true;
        }
        if (type == DESC_HID_REPORT) {
            *data = usb_hid_report_descriptor;
            *len = USB_HID_REPORT_DESC_LEN;
            return true;
        }
        return false;
    }
    if ((s->request_type & USB_RECIP_MASK) != USB_RECIP_DEVICE) {
        return false;
    }
    switch (type) {
    case DESC_DEVICE:
        *data = usb_device_descriptor;
        *len = USB_DEVICE_DESC_LEN;
        return true;
    case DESC_CONFIGURATION:
        if (index != 0) {
            return false;
        }
        *data = usb_config_descriptor;
        *len = USB_CONFIG_DESC_LEN;
        return true;
    case DESC_STRING:
        *data = usb_string_descriptor(index, d->config.fixed_serial, d->config.serial,
                                      d->serial_scratch);
        /* An index of 5 or more is answered with an empty data stage, as in v2.95. */
        *len = *data != NULL ? (*data)[0] : 0;
        return true;
    case DESC_DEVICE_QUALIFIER:
        return false;   /* device qualifier stalls silently */
    default:
        log_unknown_descriptor(d, type);
        return false;
    }
}

static bool handle_standard(struct usb_device *d, const struct usb_setup *s)
{
    bool to_host = (s->request_type & USB_DIR_IN) != 0;
    uint8_t recipient = s->request_type & USB_RECIP_MASK;
    uint8_t reply[2];

    switch (s->request) {
    case REQ_GET_STATUS:
        if (!to_host || !request_get_status(d, s, reply)) {
            return stall(d);
        }
        memcpy(d->out_buf, reply, 2);
        return start_data_in(d, d->out_buf, 2);
    case REQ_CLEAR_FEATURE:
    case REQ_SET_FEATURE:
        if (to_host || s->length != 0 || !request_feature(d, s, s->request == REQ_SET_FEATURE)) {
            return stall(d);
        }
        return start_status_in(d);
    case REQ_SET_ADDRESS:
        if (to_host || recipient != USB_RECIP_DEVICE || s->length != 0 || s->value > 127 ||
            s->index != 0) {
            return stall(d);
        }
        d->pending_address = (uint8_t)s->value;
        d->address_pending = true;
        return start_status_in(d);
    case REQ_GET_DESCRIPTOR: {
        const uint8_t *data;
        size_t len;
        if (!to_host || !request_get_descriptor(d, s, &data, &len)) {
            /* The device qualifier (6) stalls without the log line, as in v2.95. Windows asks for it
             * when a full-speed device first enumerates, so logging it put a "usb: endpoint 0 stalled" into every boot with the
             * cable connected, which v2.95 does not print. */
            const bool qualifier = to_host && (s->request_type & USB_RECIP_MASK) == USB_RECIP_DEVICE &&
                                   (uint8_t)(s->value >> 8) == DESC_DEVICE_QUALIFIER;
            return stall_ep0(d, !qualifier);
        }
        return start_data_in(d, data, len);
    }
    case REQ_GET_CONFIGURATION:
        if (!to_host || recipient != USB_RECIP_DEVICE) {
            return stall(d);
        }
        d->out_buf[0] = d->configuration;
        return start_data_in(d, d->out_buf, 1);
    case REQ_SET_CONFIGURATION:
        if (to_host || recipient != USB_RECIP_DEVICE || s->length != 0 || s->value > 255 ||
            !set_configuration(d, (uint8_t)s->value)) {
            return stall(d);
        }
        return start_status_in(d);
    case REQ_GET_INTERFACE:
        if (!to_host || recipient != USB_RECIP_INTERFACE || d->configuration == 0 ||
            s->index >= USB_INTERFACE_COUNT) {
            return stall(d);
        }
        d->out_buf[0] = d->interface_alt[s->index];
        return start_data_in(d, d->out_buf, 1);
    case REQ_SET_INTERFACE:
        if (to_host || recipient != USB_RECIP_INTERFACE || s->length != 0 ||
            !set_interface(d, s->index, s->value)) {
            return stall(d);
        }
        return start_status_in(d);
    default:
        return stall(d);
    }
}

static bool handle_class(struct usb_device *d, const struct usb_setup *s)
{
    struct usb_class_xfer x = {NULL, 0};
    if ((s->request_type & USB_RECIP_MASK) != USB_RECIP_INTERFACE || d->cls.setup == NULL) {
        return stall(d);
    }
    switch (d->cls.setup(d->cls.ctx, s, &x)) {
    case USB_CLASS_STATUS:
        return start_status_in(d);
    case USB_CLASS_DATA_IN:
        if ((s->request_type & USB_DIR_IN) == 0) {
            return stall(d);
        }
        return start_data_in(d, x.in, x.in_len);
    case USB_CLASS_DATA_OUT:
        if ((s->request_type & USB_DIR_IN) != 0 || s->length == 0 || s->length > USB_CTRL_BUFFER) {
            return stall(d);
        }
        d->out_expected = s->length;
        d->out_used = 0;
        d->phase = USB_EP0_DATA_OUT;
        return true;
    default:
        return stall(d);
    }
}

bool usb_device_handle_setup(struct usb_device *d, const uint8_t raw[USB_SETUP_LEN])
{
    struct usb_setup *s = &d->setup;
    /* A new SETUP always cancels whatever was in progress (also a stall). */
    d->in_remaining = 0;
    d->in_zlp = false;
    d->address_pending = false;
    s->request_type = raw[0];
    s->request = raw[1];
    s->value = le16(raw + 2);
    s->index = le16(raw + 4);
    s->length = le16(raw + 6);
    switch (s->request_type & USB_TYPE_MASK) {
    case USB_TYPE_STANDARD:
        return handle_standard(d, s);
    case USB_TYPE_CLASS:
        return handle_class(d, s);
    default:
        return stall(d);
    }
}

bool usb_device_ep0_in_complete(struct usb_device *d)
{
    switch (d->phase) {
    case USB_EP0_DATA_IN:
        return send_next_packet(d);
    case USB_EP0_STATUS_IN:
        d->phase = USB_EP0_IDLE;
        if (d->address_pending) {
            d->address_pending = false;
            d->address = d->pending_address;
            if (d->hal.set_address != NULL && !d->hal.set_address(d->hal.ctx, d->address)) {
                return false;
            }
        }
        return true;
    default:
        return true;
    }
}

bool usb_device_ep0_out(struct usb_device *d, const uint8_t *data, size_t len)
{
    switch (d->phase) {
    case USB_EP0_STATUS_OUT:
    case USB_EP0_DATA_IN:        /* the host may end an IN data stage early with its status */
        d->phase = USB_EP0_IDLE;
        d->in_remaining = 0;
        d->in_zlp = false;
        return true;
    case USB_EP0_DATA_OUT:
        if (len > d->out_expected - d->out_used) {
            return stall(d);
        }
        if (len != 0) {
            memcpy(d->out_buf + d->out_used, data, len);
        }
        d->out_used += len;
        if (d->out_used < d->out_expected) {
            return true;
        }
        if (d->cls.out_done == NULL ||
            !d->cls.out_done(d->cls.ctx, &d->setup, d->out_buf, d->out_used)) {
            return stall(d);
        }
        return start_status_in(d);
    default:
        return true;             /* no transfer in progress: ignored */
    }
}
