/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Telnet server: TCP session, IAC negotiation, optional password login.
 *
 * One session at a time. TCP is a HAL (listen/accept/send/recv/close
 * callbacks mirroring lwIP's raw API). Once logged in, byte input/output is handed to the
 * caller through `telnet_hal.console_*`; the debug console behind that redirection is a
 * separate module (not reimplemented here). */
#ifndef RRC_NET_TELNET_H
#define RRC_NET_TELNET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TELNET_RX_RING = 25,          /* firmware ring capacity */
    TELNET_TX_RING = 405,         /* firmware send-ring capacity */
    TELNET_PASSWORD_MAX = 16,     /* 15 chars + NUL */
    TELNET_INACTIVITY_TICKS = 7200,  /* reloaded on accept and on every received byte */
    TELNET_FLUSH_THRESHOLD = 356, /* queued bytes that trigger an immediate flush */
    TELNET_FLUSH_COOLDOWN_TICKS = 100, /* 10 ms ticks of quiet after a flush before re-arming */
    TELNET_FLUSH_DELAY_TICKS = 2,      /* small writes flush this many ticks later */
    TELNET_PUTCHAR_SPIN_LIMIT = 64     /* bounded retries while the send ring is full */
};

enum telnet_login_state {
    TELNET_LOGIN_NONE = 0,   /* no password configured: console redirected immediately */
    TELNET_LOGIN_AWAITING,   /* password prompt shown, collecting a line */
    TELNET_LOGIN_OK          /* logged in, console redirected */
};

/* lwIP-raw-API-shaped TCP transport, plus the console redirection points. */
struct telnet_hal {
    void *ctx;
    int (*tcp_new)(void *ctx);                                   /* opaque pcb id, <0 = fail */
    int (*tcp_bind_listen)(void *ctx, uint16_t port);             /* 0 = ok */
    int (*tcp_write)(void *ctx, int pcb, const uint8_t *data, size_t len); /* 0 = ok */
    void (*tcp_output)(void *ctx, int pcb);
    int (*tcp_close)(void *ctx, int pcb);                         /* 0 = ok (fully flushed) */
    void (*tcp_abort)(void *ctx, int pcb);
    /* Console debug text, complete with line ends. It goes to the serial console even while the
     * session owns the console, so it must not be queued on the session itself. Both may be NULL. */
    uint8_t (*debug_level)(void *ctx);
    void (*print)(void *ctx, const char *text);
    /* Redirect the shared debug console's output/input to this session, or restore it. */
    void (*console_attach)(void *ctx);
    void (*console_detach)(void *ctx);
    /* Optional: one step of a bounded busy-wait while the send ring is full; false: the network cannot run now (the caller is
     * inside a TCP callback). NULL or false: telnet_putchar gives up after one flush attempt. */
    bool (*yield)(void *ctx);
    /* Optional: free space of the TCP send buffer (lwIP tcp_sndbuf). A flush sends no more than this
     * (min(snd_buf, queued)); the rest waits for the next acknowledgment. NULL: no limit. */
    size_t (*tcp_sndbuf)(void *ctx, int pcb);
};

struct telnet_session {
    struct telnet_hal hal;
    int pcb;                      /* -1 when idle */
    enum telnet_login_state login;
    bool close_requested;
    uint16_t inactivity_ticks;

    uint8_t rx_ring[TELNET_RX_RING];
    uint8_t rx_head, rx_tail;

    /* Send queue, oldest byte first: tcp_write takes bytes 0 .. tx_len - 1 as they are. A flush usually sends all of it; when
     * the TCP send buffer is short, the unsent rest moves to the front (telnet_send_buffer). */
    uint8_t tx_buf[TELNET_TX_RING];
    uint16_t tx_len;
    uint16_t flush_countdown;       /* >0: a flush is scheduled in this many 10 ms ticks */
    uint16_t flush_cooldown;        /* >0: just flushed; a new auto-flush may not be armed yet */

    char password_buf[TELNET_PASSWORD_MAX];
    uint8_t password_len;
    const char *configured_password; /* NULL/empty: no password required */

    enum { TELNET_IAC_IDLE, TELNET_IAC_CMD, TELNET_IAC_OPT } iac_state;
};

void telnet_init(struct telnet_session *t, const struct telnet_hal *hal,
                  const char *configured_password);

/* Listen on `port`. Returns false if the listener could not be created or bound. */
bool telnet_listen(struct telnet_session *t, uint16_t port);

/* lwIP-raw-API-shaped event callbacks. */
void telnet_on_accept(struct telnet_session *t, int newpcb);
void telnet_on_recv(struct telnet_session *t, const uint8_t *data, size_t len); /* NULL/0 = peer closed */
void telnet_on_sent(struct telnet_session *t, size_t acked_len);
void telnet_on_err(struct telnet_session *t, int err);

/* One output byte, queued for the TCP session (console-output HAL signature). Returns `byte`. */
uint8_t telnet_putchar(struct telnet_session *t, uint8_t byte);

/* Bytes telnet_putchar takes now without waiting for the network; no limit without a session (the text is discarded). */
size_t telnet_tx_room(const struct telnet_session *t);

/* Drains what is queued in the send ring via one tcp_write + tcp_output. Returns 0 on success. */
int telnet_send_buffer(struct telnet_session *t);

/* Called once per TCP poll tick: inactivity countdown and deferred close. */
void telnet_poll(struct telnet_session *t);

/* Called at a fixed 10 ms rate: output flush timers and, while a password prompt is active,
 * the IAC/login byte parser (this is the only time this function drains the RX
 * ring; once logged in, the ring is drained by telnet_console_getchar instead). */
void telnet_periodic_10ms(struct telnet_session *t);

/* Pop one received byte for the caller's console, once `login` is not TELNET_LOGIN_AWAITING.
 * Returns -1 if the ring is empty. Kept from v2.95: this performs no IAC filtering, so a
 * client that sends Telnet option negotiation after logging in leaks those bytes straight
 * through as if they were typed. */
int telnet_console_getchar(struct telnet_session *t);

#endif
