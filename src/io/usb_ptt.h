/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PTT and CW state that comes from the PC over USB serial control lines or from the console.
 *
 * The state is three bytes: the effective PTT request, a second PTT copy ("manual shadow") that
 * only the manual command and the FSK port refresh, and the CW key request. Each USB serial port
 * reports its RTS and DTR lines; the settings "USB RTS as PTT" and "USB DTR as CW"
 * pick which port is believed (0 = off, 1 = COM2, 2 = COM0, 3 = COM1).
 * The FSK port always drives PTT. */
#ifndef RRC_IO_USB_PTT_H
#define RRC_IO_USB_PTT_H

#include <stdbool.h>
#include <stdint.h>
#include "util/log_line.h"

enum usb_serial_port {
    USB_PORT_NONE = 0,
    USB_PORT_COM2 = 1,
    USB_PORT_COM0 = 2,
    USB_PORT_COM1 = 3,
};

struct usb_ptt {
    uint8_t ptt_source;   /* setting "USB RTS as PTT": enum usb_serial_port */
    uint8_t cw_source;    /* setting "USB DTR as CW" */
    uint8_t debug_level;
    uint8_t ptt;
    uint8_t ptt_shadow;
    uint8_t cw;
    void *ctx;
    log_fn log; /* may be NULL */
};

void usb_ptt_init(struct usb_ptt *u, void *ctx, log_fn log);

/* Set from the console or a command. Always logged when debug_level != 0. */
void usb_ptt_manual_set(struct usb_ptt *u, bool ptt);
void usb_cw_manual_set(struct usb_ptt *u, bool cw);

/* RTS/DTR report of one USB serial port. A line is taken only
 * when its setting selects `port`. Logged when debug_level != 0 and the value changed. */
void usb_ptt_port_lines(struct usb_ptt *u, enum usb_serial_port port, bool dtr, bool rts);

/* The FSK port's RTS sets both PTT copies (logged on change). */
void usb_ptt_fsk_rts(struct usb_ptt *u, bool rts);

/* Getters. The CW getter reads 0 unless "USB DTR as CW" is enabled. */
uint8_t usb_ptt_get(const struct usb_ptt *u);
uint8_t usb_ptt_get_shadow(const struct usb_ptt *u);
uint8_t usb_cw_get(const struct usb_ptt *u);

#endif
