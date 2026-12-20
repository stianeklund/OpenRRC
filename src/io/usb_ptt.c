/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "usb_ptt.h"
#include "util/fmt.h"

#include <string.h>

static void log_line(const struct usb_ptt *u, const char *line)
{
    if (u->debug_level != 0 && u->log != NULL)
        u->log(u->ctx, LOG_TAG(LOG_USB, LOG_DEBUG), line);
}

static const char *port_name(enum usb_serial_port port)
{
    switch (port) {
    case USB_PORT_COM2: return "COM2";
    case USB_PORT_COM0: return "COM0";
    case USB_PORT_COM1: return "COM1";
    default: return "";
    }
}

void usb_ptt_init(struct usb_ptt *u, void *ctx, log_fn log)
{
    memset(u, 0, sizeof *u);
    u->ctx = ctx;
    u->log = log;
}

void usb_ptt_manual_set(struct usb_ptt *u, bool ptt)
{
    char line[48];
    u->ptt = ptt;
    u->ptt_shadow = u->ptt;
    fmt_snprintf(line, sizeof line, "usb: PTT %d (manual)\n", ptt);
    log_line(u, line);
}

void usb_cw_manual_set(struct usb_ptt *u, bool cw)
{
    char line[48];
    u->cw = cw;
    fmt_snprintf(line, sizeof line, "usb: CW key %d (manual)\n", cw);
    log_line(u, line);
}

void usb_ptt_port_lines(struct usb_ptt *u, enum usb_serial_port port, bool dtr, bool rts)
{
    char line[64];
    if (u->ptt_source == port) {
        if (u->ptt != rts) {
            fmt_snprintf(line, sizeof line, "usb: %s RTS (PTT) %d from the PC\n", port_name(port), rts);
            log_line(u, line);
        }
        u->ptt = rts;
    }
    if (u->cw_source == port) {
        if (u->cw != dtr) {
            fmt_snprintf(line, sizeof line, "usb: %s DTR (CW) %d from the PC\n", port_name(port), dtr);
            log_line(u, line);
        }
        u->cw = dtr;
    }
}

void usb_ptt_fsk_rts(struct usb_ptt *u, bool rts)
{
    char line[64];
    if (u->ptt != rts) {
        fmt_snprintf(line, sizeof line, "usb: FSK port RTS (PTT) %d from the PC\n", rts);
        log_line(u, line);
    }
    u->ptt_shadow = rts;
    u->ptt = rts;
}

uint8_t usb_ptt_get(const struct usb_ptt *u) { return u->ptt; }
uint8_t usb_ptt_get_shadow(const struct usb_ptt *u) { return u->ptt_shadow; }
uint8_t usb_cw_get(const struct usb_ptt *u) { return u->cw_source != 0 ? u->cw : 0; }
