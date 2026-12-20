/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The three COM pollers of the main loop (COM1, COM2, COM3): they read the bytes the host sends on a serial port and, depending on
 * the port's function, forward them to the radio site over UDP, to the antenna switch, to another port or to the radio's CAT port,
 * or hand them to the WinKeyer. COM1 also reports its CTS line to the peer.
 *
 * One pass of COM1 and COM2 reads until the port is empty (a finished frame or packet does not end the pass; WinKeyer and COM3 read one
 * byte). Nothing here touches hardware: bytes, the call state, the network and the pins go through `struct com_poll_hal`. The state
 * is kept in the struct below, stale values included: functions 1, 3 and 8 leave the frame start
 * and terminator of the previous function in place. */
#ifndef RRC_SERIAL_COM_POLLERS_H
#define RRC_SERIAL_COM_POLLERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum {
    COM_POLL_FRAME_MAX = 0xfc,     /* frame buffer of COM1, COM2 and COM3 */
    COM_POLL_NO_START = 0xffff,    /* "frame start" value of functions without a start character */
    COM_POLL_PORT_COUNT = 3
};

/* The port functions ("COMx mode" settings). Values 0, 9 and 10 do nothing on COM1 and COM2. */
enum com_poll_function {
    COM_FUNCTION_NONE = 0,
    COM_FUNCTION_CHAR = 1,         /* every byte on its own */
    COM_FUNCTION_ICOM = 2,         /* frame FE .. FD */
    COM_FUNCTION_TIMEOUT = 3,      /* bytes until the port is idle (COM1/COM2) */
    COM_FUNCTION_CAT = 4,          /* frame ending in ';' */
    COM_FUNCTION_TERMINATOR = 5,   /* frame ending in the configured byte */
    COM_FUNCTION_CAT_LOCAL = 6,
    COM_FUNCTION_CAT_REMOTE = 7,
    COM_FUNCTION_WINKEYER = 8,
    COM_FUNCTION_PARALLEL = 9,
    COM_FUNCTION_COM3_PACKET = 10, /* COM3 only: packet of up to 0xf9 bytes */
    COM_FUNCTION_CAT_INFO = 11     /* COM1: input is discarded */
};

struct com_poll_hal {
    /* Next received byte of port 1..3 or -1. */
    int (*get_byte)(void *ctx, unsigned port);
    /* The port saw an idle gap after its last byte; ports 1 and 2. */
    bool (*idle_gap)(void *ctx, unsigned port);
    /* SIP call established. */
    bool (*call_active)(void *ctx);
    /* Datagram to the radio site: `type` != 0 is the datagram type; `hdr` 1 = plain, 0xff = none. */
    void (*udp_send)(void *ctx, const uint8_t *data, size_t len, uint8_t hdr, uint8_t type);
    /* Datagram to the antenna switch, header mode 1 (raw). */
    void (*switch_send)(void *ctx, const uint8_t *data, size_t len);
    /* The port's receive trace is on (its own switch or debug level 3): the guard of the receive trace line and of the
     * CTS line. */
    bool (*trace_wanted)(void *ctx, unsigned port);
    /* The receive trace line of the port (direction 'R'). */
    void (*trace)(void *ctx, unsigned port, const uint8_t *data, size_t len);
    /* Write to COM1..COM3. */
    void (*forward)(void *ctx, unsigned port, const uint8_t *data, size_t len);
    /* A whole message to the radio's CAT port (COM0). */
    void (*radio_message)(void *ctx, const uint8_t *data, size_t len);
    /* One WinKeyer host byte received on `port`. */
    void (*winkeyer_byte)(void *ctx, unsigned port, uint8_t byte);
    void (*rts_raise)(void *ctx);                 /* FIO2SET1 = 1 (P2.8) */
    bool (*rts_input)(void *ctx);                 /* FIO1PIN3 & 2 (P1.25) */
    bool (*cts_input)(void *ctx);                 /* COM1 CTS; the pin depends on the board revision */
    void (*cat_reply_seen)(void *ctx);            /* set the radio's "CAT reply seen" flag */
    log_fn log;     /* debug log; may be NULL */
};

/* Live setting values; the caller refreshes them before each pass. */
struct com_poll_env {
    bool control_panel;               /* "Control panel" setting */
    bool report_when_inactive;        /* setting byte: COM1 function 0 still reports CTS */
};

struct com_poll_line {
    uint8_t function;
    uint16_t start;                   /* frame start byte, COM_POLL_NO_START = none */
    uint8_t terminator;
    bool rts_cts;                     /* report CTS to the peer */
    uint8_t length;
    uint8_t frame[COM_POLL_FRAME_MAX];
};

struct com_pollers {
    const struct com_poll_hal *hal;   /* must outlive the pollers: the table is code, not state (it would cost 128 bytes of RAM) */
    void *ctx;
    struct com_poll_env env;
    struct com_poll_line line[2];     /* COM1, COM2 */
    uint8_t com3_function;
    uint8_t com3_length;
    uint8_t com3_frame[COM_POLL_FRAME_MAX];
    uint8_t cts_reported;             /* last CTS value sent, 0xff = send again */
    uint8_t rts_seen;
};

void com_pollers_init(struct com_pollers *p, const struct com_poll_hal *hal, void *ctx);

/* (Re)configure port 1..3. `terminator` is used by function 5, `rts_cts` by COM1 and COM2. The frame length is cleared. */
void com_pollers_configure(struct com_pollers *p, unsigned port, uint8_t function, uint8_t terminator, bool rts_cts);

/* One main-loop pass of the three pollers, in the order COM1, COM2, COM3 (service KEYER_POLL). */
void com_pollers_poll(struct com_pollers *p);

#endif
