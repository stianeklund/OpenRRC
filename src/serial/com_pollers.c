/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "serial/com_pollers.h"
#include "util/fmt.h"

#include <string.h>

enum {
    FRAME_LAST_INDEX = 248,       /* a byte arriving with this many bytes queued is an overflow */
    PACKET_FULL = 250,            /* function 3 and COM3 function 10 flush at this length */
    PACKET_MAX_PENDING = 249,     /* longest buffer that waits for the idle gap */
    ICOM_START = 0xfe,
    ICOM_END = 0xfd,
    CAT_END = ';',
    PORT_COM1 = 1,
    PORT_COM2 = 2,
    PORT_COM3 = 3,
    HDR_PLAIN = 1,
    HDR_NONE = 0xff,
    TYPE_CAT_COM0 = 0,            /* datagram types sent to the radio site */
    TYPE_COM1_TO_RADIO = 3,
    TYPE_COM2_TO_RADIO = 6,
    TYPE_CTS = 4,
    TYPE_COM3_PACKET = 9,
    CTS_UNKNOWN = 0xff
};

static void say(const struct com_pollers *p, const char *line)
{
    if (p->hal->log != NULL)
        p->hal->log(p->ctx, LOG_TAG(LOG_COM, LOG_DEBUG), line);
}

void com_pollers_init(struct com_pollers *p, const struct com_poll_hal *hal, void *ctx)
{
    memset(p, 0, sizeof *p);
    p->hal = hal;
    p->ctx = ctx;
    p->cts_reported = CTS_UNKNOWN;     /* no CTS report or RTS state has been recorded yet */
    p->rts_seen = CTS_UNKNOWN;
}

void com_pollers_configure(struct com_pollers *p, unsigned port, uint8_t function, uint8_t terminator, bool rts_cts)
{
    if (port == PORT_COM3) {
        p->com3_function = function;
        p->com3_length = 0;
        return;
    }
    if (port != PORT_COM1 && port != PORT_COM2)
        return;
    struct com_poll_line *l = &p->line[port - 1];

    l->function = function;
    if (function == COM_FUNCTION_ICOM) {
        l->start = ICOM_START;
        l->terminator = ICOM_END;
    } else if (function == COM_FUNCTION_CAT || function == COM_FUNCTION_CAT_LOCAL || function == COM_FUNCTION_CAT_REMOTE ||
               (port == PORT_COM1 && function == COM_FUNCTION_CAT_INFO)) {
        l->start = COM_POLL_NO_START;
        l->terminator = CAT_END;
    } else if (function == COM_FUNCTION_TERMINATOR) {
        l->start = COM_POLL_NO_START;
        l->terminator = terminator;
    }
    l->length = 0;
    l->rts_cts = rts_cts;
}

/* ---- shared pieces ---- */

static void trace_frame(struct com_pollers *p, unsigned port, const uint8_t *data, size_t len)
{
    if (p->hal->trace_wanted(p->ctx, port))
        p->hal->trace(p->ctx, port, data, len);
}

static bool in_call(const struct com_pollers *p) { return p->hal->call_active(p->ctx); }

static void send_if_in_call(struct com_pollers *p, const uint8_t *data, size_t len, uint8_t hdr, uint8_t type)
{
    if (in_call(p))
        p->hal->udp_send(p->ctx, data, len, hdr, type);
}

/* Function 1 (COM1, COM2): every byte is a datagram of its own. */
static void poll_each_byte(struct com_pollers *p, unsigned port, uint8_t type)
{
    struct com_poll_line *l = &p->line[port - 1];
    int b;

    while ((b = p->hal->get_byte(p->ctx, port)) != -1) {
        l->frame[0] = (uint8_t)b;
        trace_frame(p, port, l->frame, 1);
        send_if_in_call(p, l->frame, 1, HDR_PLAIN, type);
    }
}

/* Function 3 (COM1, COM2): collect bytes; a full buffer, or a non-empty one on an idle gap, is one packet.
 * Returns true when a packet was completed (the caller sends it). */
static bool collect_until_idle(struct com_pollers *p, unsigned port)
{
    struct com_poll_line *l = &p->line[port - 1];

    for (;;) {
        const int b = p->hal->get_byte(p->ctx, port);

        if (b == -1) {
            if (l->length == 0)
                return false;
            if (l->length <= PACKET_MAX_PENDING && !p->hal->idle_gap(p->ctx, port))
                return false;
            return true;
        }
        l->frame[l->length++] = (uint8_t)b;
        if (l->length >= PACKET_FULL)
            return true;
    }
}

/* Reads one byte of a framed function into the line buffer. Returns true when the byte closed the frame. */
static bool take_framed_byte(struct com_pollers *p, unsigned port, uint8_t byte)
{
    struct com_poll_line *l = &p->line[port - 1];

    if (l->start != COM_POLL_NO_START && byte == (uint8_t)l->start) {
        l->frame[0] = byte;
        l->length = 1;
    }
    if (byte == l->terminator) {
        l->frame[l->length++] = byte;
        return true;
    }
    if (l->length > FRAME_LAST_INDEX) {
        say(p, port == PORT_COM1 ? "com1: receive buffer full" : "com2: receive buffer full");
        return false;
    }
    l->frame[l->length++] = byte;
    return false;
}

/* ---- COM1 ---- */

static void com1_frame_done(struct com_pollers *p)
{
    struct com_poll_line *l = &p->line[0];
    const uint8_t function = l->function;

    trace_frame(p, PORT_COM1, l->frame, l->length);
    if (function == COM_FUNCTION_CAT_LOCAL || function == COM_FUNCTION_CAT_REMOTE) {
        if (!p->env.control_panel || function == COM_FUNCTION_CAT_LOCAL)
            p->hal->forward(p->ctx, PORT_COM2, l->frame, l->length);
        else
            send_if_in_call(p, l->frame, l->length, HDR_PLAIN, TYPE_COM2_TO_RADIO);
    } else {
        send_if_in_call(p, l->frame, l->length, HDR_PLAIN, TYPE_COM1_TO_RADIO);
    }
    l->length = 0;
}

static void com1_report_cts(struct com_pollers *p)
{
    struct com_poll_line *l = &p->line[0];

    if (!in_call(p)) {
        p->cts_reported = CTS_UNKNOWN;
        p->hal->rts_raise(p->ctx);
        return;
    }
    if (p->hal->rts_input(p->ctx)) {
        if (p->rts_seen == 0)
            p->hal->rts_raise(p->ctx);
        p->rts_seen = 1;
    } else {
        if (p->rts_seen != 0)
            p->cts_reported = CTS_UNKNOWN;
        p->rts_seen = 0;
    }
    if (l->function == 0) {
        if (!p->env.report_when_inactive)
            return;
    } else if (l->function == COM_FUNCTION_PARALLEL) {
        return;
    }
    if (!l->rts_cts)
        return;
    const uint8_t cts = p->hal->cts_input(p->ctx) ? 1 : 0;

    if (p->cts_reported == cts)
        return;
    if (p->hal->trace_wanted(p->ctx, PORT_COM1)) {
        char line[24];

        (void)fmt_snprintf(line, sizeof line, "com1: CTS %d", cts);
        say(p, line);
    }
    p->cts_reported = cts;
    p->hal->udp_send(p->ctx, &p->cts_reported, 1, HDR_NONE, TYPE_CTS);
}

static void poll_com1(struct com_pollers *p)
{
    struct com_poll_line *l = &p->line[0];
    int b;

    switch (l->function) {
    case COM_FUNCTION_CHAR:
        poll_each_byte(p, PORT_COM1, TYPE_COM1_TO_RADIO);
        break;
    case COM_FUNCTION_ICOM: case COM_FUNCTION_CAT: case COM_FUNCTION_TERMINATOR: case COM_FUNCTION_CAT_LOCAL:
    case COM_FUNCTION_CAT_REMOTE:
        while ((b = p->hal->get_byte(p->ctx, PORT_COM1)) != -1) {
            if (take_framed_byte(p, PORT_COM1, (uint8_t)b))
                com1_frame_done(p);
        }
        break;
    case COM_FUNCTION_CAT_INFO:
        while (p->hal->get_byte(p->ctx, PORT_COM1) != -1) {
        }
        break;
    case COM_FUNCTION_TIMEOUT:
        if (collect_until_idle(p, PORT_COM1)) {
            trace_frame(p, PORT_COM1, l->frame, l->length);
            send_if_in_call(p, l->frame, l->length, HDR_PLAIN, TYPE_COM1_TO_RADIO);
            l->length = 0;
        }
        break;
    case COM_FUNCTION_WINKEYER:
        if ((b = p->hal->get_byte(p->ctx, PORT_COM1)) != -1)
            p->hal->winkeyer_byte(p->ctx, PORT_COM1, (uint8_t)b);
        break;
    default:
        break;
    }
    com1_report_cts(p);
}

/* ---- COM2 ---- */

static void com2_frame_done(struct com_pollers *p)
{
    struct com_poll_line *l = &p->line[1];
    const uint8_t function = l->function;
    const uint8_t com1_function = p->line[0].function;

    p->hal->cat_reply_seen(p->ctx);
    trace_frame(p, PORT_COM2, l->frame, l->length);
    if (!p->env.control_panel) {
        p->hal->switch_send(p->ctx, l->frame, l->length);
        if (function == COM_FUNCTION_CAT && (com1_function == COM_FUNCTION_CAT_LOCAL || com1_function == COM_FUNCTION_CAT_REMOTE)) {
            p->hal->forward(p->ctx, PORT_COM1, l->frame, l->length);
            if (com1_function == COM_FUNCTION_CAT_REMOTE)
                send_if_in_call(p, l->frame, l->length, HDR_PLAIN, TYPE_COM1_TO_RADIO);
        }
    }
    if (function == COM_FUNCTION_CAT_LOCAL || function == COM_FUNCTION_CAT_REMOTE) {
        if (p->env.control_panel) {
            if (function == COM_FUNCTION_CAT_LOCAL)
                p->hal->radio_message(p->ctx, l->frame, l->length);
            else
                send_if_in_call(p, l->frame, l->length, HDR_PLAIN, TYPE_CAT_COM0);
        }
    } else {
        send_if_in_call(p, l->frame, l->length, HDR_PLAIN, TYPE_COM2_TO_RADIO);
    }
    l->length = 0;
}

static void poll_com2(struct com_pollers *p)
{
    struct com_poll_line *l = &p->line[1];
    int b;

    switch (l->function) {
    case COM_FUNCTION_CHAR:
        poll_each_byte(p, PORT_COM2, TYPE_COM2_TO_RADIO);
        break;
    case COM_FUNCTION_ICOM: case COM_FUNCTION_CAT: case COM_FUNCTION_TERMINATOR: case COM_FUNCTION_CAT_LOCAL:
    case COM_FUNCTION_CAT_REMOTE:
        while ((b = p->hal->get_byte(p->ctx, PORT_COM2)) != -1) {
            if (take_framed_byte(p, PORT_COM2, (uint8_t)b))
                com2_frame_done(p);
        }
        break;
    case COM_FUNCTION_TIMEOUT:
        if (collect_until_idle(p, PORT_COM2)) {
            trace_frame(p, PORT_COM2, l->frame, l->length);
            if (!p->env.control_panel)
                p->hal->switch_send(p->ctx, l->frame, l->length);
            send_if_in_call(p, l->frame, l->length, HDR_PLAIN, TYPE_COM2_TO_RADIO);
            l->length = 0;
        }
        break;
    case COM_FUNCTION_WINKEYER:
        if ((b = p->hal->get_byte(p->ctx, PORT_COM2)) != -1)
            p->hal->winkeyer_byte(p->ctx, PORT_COM2, (uint8_t)b);
        break;
    default:
        break;
    }
}

/* ---- COM3 (control panel only) ---- */

static void poll_com3(struct com_pollers *p)
{
    int b;

    if (!p->env.control_panel)
        return;
    switch (p->com3_function) {
    case COM_FUNCTION_CHAR: case COM_FUNCTION_ICOM: case COM_FUNCTION_TIMEOUT: case COM_FUNCTION_CAT: case COM_FUNCTION_TERMINATOR:
    case COM_FUNCTION_CAT_LOCAL: case COM_FUNCTION_CAT_REMOTE:
        (void)p->hal->get_byte(p->ctx, PORT_COM3);
        break;
    case COM_FUNCTION_WINKEYER:
        /* Deviation from v2.95, which took one byte per pass: every byte waiting, so the USB flow control of COM3 lets
         * the PC's next packet in at the next 1 ms tick. */
        while ((b = p->hal->get_byte(p->ctx, PORT_COM3)) != -1)
            p->hal->winkeyer_byte(p->ctx, PORT_COM3, (uint8_t)b);
        break;
    case COM_FUNCTION_COM3_PACKET:
        for (;;) {
            b = p->hal->get_byte(p->ctx, PORT_COM3);
            if (b == -1) {
                if (p->com3_length == 0)
                    return;
                break;
            }
            p->com3_frame[p->com3_length++] = (uint8_t)b;
            if (p->com3_length >= PACKET_FULL)
                break;
        }
        trace_frame(p, PORT_COM3, p->com3_frame, p->com3_length);
        if (in_call(p))
            p->hal->udp_send(p->ctx, p->com3_frame, p->com3_length, HDR_NONE, TYPE_COM3_PACKET);
        p->com3_length = 0;
        break;
    default:
        break;
    }
}

void com_pollers_poll(struct com_pollers *p)
{
    poll_com1(p);
    poll_com2(p);
    poll_com3(p);
}
