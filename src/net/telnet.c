/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "telnet.h"
#include "util/fmt.h"

#include <ctype.h>
#include <stdarg.h>
#include <string.h>

static const uint8_t TELNET_NEGOTIATION[] = {
    0xff, 0xfb, 0x01, /* IAC WILL ECHO */
    0xff, 0xfb, 0x03, /* IAC WILL SGA */
    0xff, 0xfc, 0x22  /* IAC WONT LINEMODE */
};

static void say(const struct telnet_session *t, unsigned min_level, const char *fmt, ...)
{
    char text[96];
    va_list ap;

    if (t->hal.print == NULL || (min_level != 0 && (t->hal.debug_level == NULL || t->hal.debug_level(t->hal.ctx) < min_level)))
        return;
    va_start(ap, fmt);
    (void)fmt_vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    t->hal.print(t->hal.ctx, text);
}

static void send_text(struct telnet_session *t, const char *s)
{
    for (; *s != '\0'; ++s) {
        if (*s == '\n')
            telnet_putchar(t, '\r');
        telnet_putchar(t, (uint8_t)*s);
    }
}

static bool rx_empty(const struct telnet_session *t) { return t->rx_head == t->rx_tail; }

/* The ring index after `i`: a compare, no division (TELNET_RX_RING is not a power of two). */
static uint8_t rx_next(uint8_t i) { return (uint8_t)(i + 1u == TELNET_RX_RING ? 0u : i + 1u); }

static void rx_push(struct telnet_session *t, uint8_t byte)
{
    const uint8_t next = rx_next(t->rx_tail);
    if (next == t->rx_head)
        return; /* dropped without notice while the ring is full */
    t->rx_ring[t->rx_tail] = byte;
    t->rx_tail = next;
}

static int rx_pop(struct telnet_session *t)
{
    if (rx_empty(t))
        return -1;
    uint8_t byte = t->rx_ring[t->rx_head];
    t->rx_head = rx_next(t->rx_head);
    return byte;
}

void telnet_init(struct telnet_session *t, const struct telnet_hal *hal,
                  const char *configured_password)
{
    memset(t, 0, sizeof(*t));
    t->hal = *hal;
    t->pcb = -1;
    t->configured_password = configured_password;
    t->iac_state = TELNET_IAC_IDLE;
}

bool telnet_listen(struct telnet_session *t, uint16_t port)
{
    int pcb = t->hal.tcp_new(t->hal.ctx);
    if (pcb < 0) {
        say(t, 0, "telnet: no free TCP connection\n");
        return false;
    }
    if (t->hal.tcp_bind_listen(t->hal.ctx, port) != 0) {
        say(t, 0, "telnet: cannot bind the TCP port\n");
        t->hal.tcp_abort(t->hal.ctx, pcb);
        return false;
    }
    say(t, 0, "telnet: listening on port %d\n", (int)port);
    return true;
}

void telnet_on_accept(struct telnet_session *t, int newpcb)
{
    if (t->pcb >= 0) {
        say(t, 0, "telnet: a session is already open, new connection refused\n");
        return;
    }
    t->pcb = newpcb;
    t->inactivity_ticks = TELNET_INACTIVITY_TICKS;
    t->close_requested = false;
    t->rx_head = t->rx_tail = 0;
    t->tx_len = 0;
    t->flush_countdown = 0;
    t->flush_cooldown = 0;
    t->password_len = 0;
    t->password_buf[0] = '\0';

    say(t, 0, "telnet: session opened\n");
    for (size_t i = 0; i < sizeof(TELNET_NEGOTIATION); ++i)
        telnet_putchar(t, TELNET_NEGOTIATION[i]);

    if (t->configured_password && t->configured_password[0] != '\0') {
        t->login = TELNET_LOGIN_AWAITING;
        send_text(t, "\r\nPassword: ");
    } else {
        t->login = TELNET_LOGIN_NONE;
        if (t->hal.console_attach) t->hal.console_attach(t->hal.ctx);
    }
}

void telnet_on_recv(struct telnet_session *t, const uint8_t *data, size_t len)
{
    if (t->pcb < 0)
        return;
    if (data == NULL || len == 0) {
        say(t, 0, "telnet: closed by the client\n");
        t->close_requested = true;
        return;
    }
    t->inactivity_ticks = TELNET_INACTIVITY_TICKS;
    for (size_t i = 0; i < len; ++i)
        rx_push(t, data[i]);
}

void telnet_on_err(struct telnet_session *t, int err)
{
    say(t, 0, "telnet: connection error %d\n", err);
    /* Deviation: lwIP has already freed the pcb when the error callback runs, so the session is over. The handle must not be
     * kept (it would be reused by the next connection) and the console goes back to the UART. */
    if (t->pcb < 0)
        return;
    t->pcb = -1;
    t->close_requested = false;
    t->login = TELNET_LOGIN_NONE;
    t->tx_len = 0;
    if (t->hal.console_detach) t->hal.console_detach(t->hal.ctx);
}

int telnet_send_buffer(struct telnet_session *t)
{
    if (t->pcb < 0 || t->tx_len == 0)
        return -1;

    size_t len = t->tx_len;
    if (t->hal.tcp_sndbuf != NULL) {
        const size_t room = t->hal.tcp_sndbuf(t->hal.ctx, t->pcb);
        if (room == 0)
            return -1;   /* nothing fits: the queue waits for the next acknowledgment */
        if (len > room)
            len = room;
    }
    int rc = t->hal.tcp_write(t->hal.ctx, t->pcb, t->tx_buf, len);
    if (rc != 0) {
        say(t, 0, "telnet: send failed (error %d)\n", rc);
        return rc;
    }
    t->hal.tcp_output(t->hal.ctx, t->pcb);
    t->tx_len = (uint16_t)(t->tx_len - len);
    if (t->tx_len != 0)
        memmove(t->tx_buf, t->tx_buf + len, t->tx_len);   /* tcp_write copied the bytes it took */
    t->flush_cooldown = TELNET_FLUSH_COOLDOWN_TICKS;
    t->flush_countdown = 0;
    return 0;
}

size_t telnet_tx_room(const struct telnet_session *t)
{
    if (t->pcb < 0)
        return SIZE_MAX;
    return t->tx_len < TELNET_TX_RING ? (size_t)(TELNET_TX_RING - t->tx_len) : 0u;
}

uint8_t telnet_putchar(struct telnet_session *t, uint8_t byte)
{
    if (t->pcb < 0)
        return byte;

    if (t->tx_len >= TELNET_TX_RING) {
        for (int spins = 0; spins < TELNET_PUTCHAR_SPIN_LIMIT && t->tx_len >= TELNET_TX_RING; ++spins) {
            if (t->hal.yield == NULL || !t->hal.yield(t->hal.ctx))
                break;
        }
        if (t->tx_len >= TELNET_TX_RING) {
            say(t, 0, "telnet: output buffer full, flushing\n");
            telnet_send_buffer(t);
            if (t->tx_len >= TELNET_TX_RING) {
                say(t, 0, "telnet: output buffer still full, character %c dropped\n", (int)byte);
                return byte; /* dropped: no room even after a flush attempt */
            }
        }
    }

    bool can_arm = (t->flush_cooldown == 0);
    t->tx_buf[t->tx_len++] = byte;

    if (can_arm) {
        if (t->tx_len >= TELNET_FLUSH_THRESHOLD)
            telnet_send_buffer(t);
        else
            t->flush_countdown = TELNET_FLUSH_DELAY_TICKS;
    }
    return byte;
}

void telnet_on_sent(struct telnet_session *t, size_t acked_len)
{
    say(t, 1, "telnet: %d bytes acknowledged, %d bytes still queued\n", (int)acked_len, (int)t->tx_len);
    if (t->tx_len == 0) {
        t->flush_cooldown = 0;
        t->flush_countdown = 0;
        return;
    }
    telnet_send_buffer(t);
}

void telnet_poll(struct telnet_session *t)
{
    if (t->pcb < 0)
        return;
    if (t->inactivity_ticks > 0) {
        if (--t->inactivity_ticks == 0) {
            t->close_requested = true;
            say(t, 0, "telnet: idle too long, closing the session\n");
        }
    }
    if (!t->close_requested)
        return;
    say(t, 0, "telnet: closing the session\n");
    if (t->hal.tcp_close(t->hal.ctx, t->pcb) == 0) {
        t->pcb = -1;
        t->close_requested = false;
        if (t->hal.console_detach) t->hal.console_detach(t->hal.ctx);
        say(t, 0, "telnet: session closed\n");
    }
}

static bool password_char_accepted(int ch)
{
    return ch == 8 || (ch >= 0x20 && ch < 0x7f); /* deviation from v2.95 */
}

static void telnet_login_char(struct telnet_session *t, int ch)
{
    if (t->login != TELNET_LOGIN_AWAITING)
        return;

    if (ch == 13 || ch == 10) {
        if (t->configured_password && strcmp(t->password_buf, t->configured_password) == 0) {
            t->login = TELNET_LOGIN_OK;
            if (t->hal.console_attach) t->hal.console_attach(t->hal.ctx);
            send_text(t, "\nPassword accepted.\n");
        } else {
            t->password_len = 0;
            t->password_buf[0] = '\0';
            send_text(t, "\r\nPassword: ");
        }
        return;
    }

    if (ch == 8) {
        if (t->password_len > 0) {
            t->password_buf[--t->password_len] = '\0';
            telnet_putchar(t, 8);
            telnet_putchar(t, 0x20);
            telnet_putchar(t, 8);
        }
        return;
    }

    if (!password_char_accepted(ch))
        return;
    if (t->password_len >= TELNET_PASSWORD_MAX - 1)
        return; /* dropped without notice, not even echoed */
    t->password_buf[t->password_len++] = (char)ch;
    t->password_buf[t->password_len] = '\0';
    telnet_putchar(t, '*');
}

void telnet_periodic_10ms(struct telnet_session *t)
{
    if (t->flush_cooldown > 0)
        t->flush_cooldown--;
    if (t->flush_countdown > 0) {
        if (--t->flush_countdown == 0) {
            say(t, 1, "telnet: sending %d queued bytes after a pause\n", (int)t->tx_len);
            telnet_send_buffer(t);
        }
    }

    if (t->login != TELNET_LOGIN_AWAITING)
        return;

    int ch;
    while ((ch = rx_pop(t)) >= 0) {
        switch (t->iac_state) {
        case TELNET_IAC_IDLE:
            if (ch == 0xff)
                t->iac_state = TELNET_IAC_CMD;
            else
                telnet_login_char(t, ch);
            break;
        case TELNET_IAC_CMD:
            if (ch == 0xff) {
                t->iac_state = TELNET_IAC_IDLE;
                telnet_login_char(t, ch);
            } else if (ch >= 0xfa && ch <= 0xfe) {
                t->iac_state = TELNET_IAC_OPT; /* SB/WILL/WONT/DO/DONT: one byte follows/absorbed */
            } else {
                t->iac_state = TELNET_IAC_IDLE; /* unrecognized command: no payload to absorb */
            }
            break;
        case TELNET_IAC_OPT:
            t->iac_state = TELNET_IAC_IDLE; /* the option byte itself is discarded */
            break;
        }
    }
}

int telnet_console_getchar(struct telnet_session *t)
{
    if (t->login == TELNET_LOGIN_AWAITING)
        return -1;
    return rx_pop(t);
}
