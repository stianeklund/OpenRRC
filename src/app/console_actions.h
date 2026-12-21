/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Console wiring: runs the actions of the debug menu (console_menu.h) against the application and the platform
 * The port supplies only the byte I/O of the console UART. */
#ifndef RRC_APP_CONSOLE_ACTIONS_H
#define RRC_APP_CONSOLE_ACTIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app/audio_platform.h"
#include "app/console_menu.h"

enum {
    CONSOLE_ACTIONS_WDT_DIALOG_MS = 900000,   /* watchdog around the blocking dialogs (menu rows codec 7 and 8) */
    CONSOLE_ACTIONS_PROMPT_MAX = 40,          /* longest answer to a sys menu prompt (a host name fits the 33 bytes of the STUN client) */
    CONSOLE_ACTIONS_DNS_WAIT_POLLS = 1500,    /* 10 ms polls until a console DNS query is given up (15 s, the resolver's own schedule) */
    CONSOLE_ACTIONS_WDT_DEFAULTS_MS = 60000,  /* watchdog around the "set defaults" dialogs (0xea60) */
    CONSOLE_ACTIONS_TRACE_PROMPT_ROOM = 40,   /* room kept for the prompt a log line prints again ("openrrc/<page>> " plus CR LF) */
    CONSOLE_ACTIONS_LOG_WAIT_BURST_MS = 1000, /* waiting for console room that log lines may do at once after a quiet spell */
    CONSOLE_ACTIONS_LOG_WAIT_SHARE = 10,      /* the wait budget refills by 1 ms per this many ms of uptime (a tenth) */
    CONSOLE_ACTIONS_LOG_WAIT_DEBT_MAX = 60000 /* one write counts at most this long against the budget */
};

struct app;

struct console_io {
    void *ctx;
    int (*read_key)(void *ctx);                                   /* next received byte or -1 */
    void (*write)(void *ctx, const uint8_t *data, size_t len);    /* raw bytes: line ends are already CR LF */
    void (*flush_input)(void *ctx);                               /* may be NULL */
    /* Text of the sys menu key 0 (memory map) and of the root key v (system report); either may be NULL. Plain text (LF is
     * expanded by the caller); returns the length written, 0 when it does not fit. */
    size_t (*memory_report)(void *ctx, char *out, size_t cap);
    size_t (*system_report)(void *ctx, char *out, size_t cap);
    /* One pass of the main loop (app_poll): what the console's key waits run while no key is there, so a console on
     * Telnet or the USB HID terminal is fed and its output flushed. May be NULL: the wait then only idles and feeds the
     * watchdog. */
    void (*main_poll)(void *ctx);
    const char *build;   /* OpenRRC build ID for the root page; may be NULL */
};

struct console_actions {
    struct console_menu menu;
    struct app *app;
    struct audio_platform *audio;
    struct console_io io;
    bool attached;                /* console input and output live (setting uart0Mode == 0) */
    uint8_t last_notice;          /* last SIP status the debug line printed */
    unsigned dns_wait_polls;      /* sys menu '7': polls left until the answer is given up, 0 = no query pending */
    char dns_host[CONSOLE_ACTIONS_PROMPT_MAX + 1];
    bool panel_radio_pin;         /* radio menu '1' toggle state */
    uint8_t keyer_test_seq;       /* radio menu '2' ASCII sequence counter */
    bool waiting;                 /* a prompt is waiting for a key (wait_key) */
    uint8_t audio_mode;           /* audio menu path last chosen (0 idle .. 3 rtp), 0xff = none yet */
    uint8_t writing;              /* console output in progress (nesting depth) */
    uint16_t dropped;             /* log and trace lines dropped since the last one printed */
    bool running;                 /* the main loop runs (first console poll): log lines are budgeted from here on */
    int32_t wait_budget_ms;       /* waiting for console room that log lines may still do (console_actions_log_line) */
    uint32_t budget_stamp_ms;     /* uptime up to which the budget has been refilled */
};

void console_actions_init(struct console_actions *c, struct app *app, struct audio_platform *audio,
                          const struct console_io *io);

/* (Re)evaluates whether the console owns UART0. */
void console_actions_attach(struct console_actions *c);
void console_actions_set_attached(struct console_actions *c, bool attached);

/* Scheduler slot "console", every 10 ms: one key, or none. */
void console_actions_poll(struct console_actions *c);

/* Scheduler slot "SIP audio indications" (10 ms step 4): the pending SIP notice becomes a tone or stops the tone; silent while
 * "Disable audio tones" is set or the SIP menu of the console owns the notices. */
void console_actions_sip_audio_notice(struct console_actions *c);

/* System log sink (platform_hal log): `text` with LF as CR LF; nothing while detached. */
void console_actions_log(struct console_actions *c, const char *text);
void console_actions_print(struct console_actions *c, const char *text);   /* raw: no line end is added */

/* A COMx trace line (debug menu): printed as console_actions_log prints it, but only when the console can take it without
 * waiting. `room` is the output space free now (SIZE_MAX when the channel cannot tell). The line is dropped and counted when it
 * does not fit whole, or when console output is already in progress (a Telnet writer that polls the network traces the
 * frames it receives meanwhile). The next line printed is preceded by the count. Returns true when printed.
 * OpenRRC change: v2.95 waits for room, which stalls the main loop (audio, RTP) while frames arrive faster than the
 * console sends them. */
bool console_actions_trace(struct console_actions *c, const char *text, size_t room);

/* A log line of the running system (every module's log, the lines queued by interrupt handlers): printed at once when it
 * fits in `room` (as for console_actions_trace). Otherwise it waits for room, as console_actions_log does, only while the
 * wait budget lasts: up to CONSOLE_ACTIONS_LOG_WAIT_BURST_MS at once, refilled by a tenth of the uptime. With the budget
 * spent the line is dropped and counted like a trace line, so a flood of log lines (debug level 3 logs every radio control
 * datagram) slows the main loop by a tenth at most. Until the main loop runs (boot), every line waits as before.
 * Returns true when printed.
 * OpenRRC change: v2.95 waits for room for every line. The main loop then runs at the speed of the console, the scheduler
 * counts one tick per pass, and the watchdog, fed from the 1 s group, resets the unit. */
bool console_actions_log_line(struct console_actions *c, const char *text, size_t room);

#endif
