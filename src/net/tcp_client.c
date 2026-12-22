/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tcp_client.h"
#include "util/fmt.h"
#include "util/text_find.h"

#include <stdarg.h>
#include <string.h>

void tcp_client_init(struct tcp_client *c, const struct tcp_client_hal *hal)
{
    memset(c, 0, sizeof(*c));
    c->hal = *hal;
    c->pcb = -1;
}

bool tcp_client_open(struct tcp_client *c)
{
    c->connected = false;
    c->recv_complete = false;
    c->recv_len = 0;
    c->recv_buf[0] = '\0';
    c->pcb = c->hal.tcp_new(c->hal.ctx);
    return c->pcb >= 0;
}

int tcp_client_connect_open(struct tcp_client *c, const uint8_t ip[4], uint16_t port)
{
    const int rc = c->hal.tcp_connect(c->hal.ctx, c->pcb, ip, port);

    if (rc != 0) {
        (void)c->hal.tcp_close(c->hal.ctx, c->pcb);
    }
    return rc;
}

bool tcp_client_connect(struct tcp_client *c, const uint8_t ip[4], uint16_t port)
{
    c->send_complete = false;
    c->recv_complete = false;
    c->recv_len = 0;
    c->acked_len = 0;
    if (!tcp_client_open(c)) {
        return false;
    }
    if (tcp_client_connect_open(c, ip, port) != 0) {
        c->pcb = -1;
        return false;
    }
    return true;
}

bool tcp_client_connected(const struct tcp_client *c) { return c->connected; }
bool tcp_client_is_open(const struct tcp_client *c) { return c->pcb >= 0; }

int tcp_client_write(struct tcp_client *c, const uint8_t *data, size_t len)
{
    return c->hal.tcp_write(c->hal.ctx, c->pcb, data, len);
}

void tcp_client_expect_sent(struct tcp_client *c, size_t len) { c->last_write_len = len; }

bool tcp_client_send_complete(const struct tcp_client *c) { return c->send_complete; }

bool tcp_client_take_send_complete(struct tcp_client *c)
{
    const bool v = c->send_complete;

    c->send_complete = false;
    return v;
}

bool tcp_client_recv_complete(struct tcp_client *c)
{
    bool v = c->recv_complete;
    c->recv_complete = false;
    return v;
}

const char *tcp_client_reply(const struct tcp_client *c) { return c->recv_buf; }

int tcp_client_close(struct tcp_client *c)
{
    const int rc = c->pcb >= 0 ? c->hal.tcp_close(c->hal.ctx, c->pcb) : 0;

    if (rc == 0) {
        c->pcb = -1;
    }
    return rc;
}

void tcp_client_abort(struct tcp_client *c)
{
    if (c->pcb >= 0) {
        c->hal.tcp_abort(c->hal.ctx, c->pcb);
        c->pcb = -1;
    }
}

static unsigned level(const struct tcp_client *c)
{
    return c->hal.debug_level != NULL ? c->hal.debug_level(c->hal.ctx) : 0;
}

static void print_text(const struct tcp_client *c, unsigned min_level, const char *fmt, ...)
{
    char text[64];
    va_list ap;

    if (c->hal.print == NULL || level(c) < min_level) {
        return;
    }
    va_start(ap, fmt);
    (void)fmt_vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    c->hal.print(c->hal.ctx, text);
}

void tcp_client_on_connected(struct tcp_client *c, int err) { c->connected = (err == 0); }

/* Complete only when one callback acknowledges the whole write; partial acknowledgements do not add up. */
void tcp_client_on_sent(struct tcp_client *c, size_t acked_len)
{
    c->acked_len += acked_len;
    print_text(c, 3, "dyndns: %u bytes acknowledged\n", (unsigned)acked_len);
    c->send_complete = (acked_len == c->last_write_len);
    if (c->send_complete) {
        c->acked_len = 0;
    }
}

/* The pcb is already gone once the error fires. */
void tcp_client_on_err(struct tcp_client *c, int err)
{
    print_text(c, 3, "dyndns: connection error %d\n", err);
    c->connected = false;
    c->pcb = -1;
}

/* The buffer is full: drops the header lines after the status line to make room for the body. While the header is still coming in,
 * the line being received stays; an overlong one keeps its last two characters only (its CR can be one of them).
 * false: nothing left to drop, the reply is cut here. */
static bool drop_header_lines(struct tcp_client *c)
{
    char *line = text_find(c->recv_buf, "\r\n");
    const char *tail = text_find(c->recv_buf, "\r\n\r\n");

    if (line == NULL)
        return false;
    line += 2;
    if (tail != NULL) {
        tail += 2;   /* the empty line and the body */
    } else {
        tail = c->recv_buf + c->recv_len;
        for (unsigned n = 0; n < 2 && tail > line && tail[-1] != '\n'; ++n)
            --tail;
    }
    if (tail == line)
        return false;
    const size_t keep = (size_t)(c->recv_buf + c->recv_len - tail);
    memmove(line, tail, keep);
    c->recv_len = (size_t)(line - c->recv_buf) + keep;
    c->recv_buf[c->recv_len] = '\0';
    return true;
}

void tcp_client_on_recv(struct tcp_client *c, const uint8_t *data, size_t len, int err)
{
    print_text(c, 3, "dyndns: data received\n");
    if (err != 0) {
        print_text(c, 0, "dyndns: receive failed (error %d)\n", err);
        return;
    }
    if (data == NULL) {
        print_text(c, 3, "dyndns: closed by the server\n");
        return;
    }
    /* A reply can arrive in several buffers: the parts of one connection are joined, so its start is not lost. */
    for (size_t i = 0; i < len; ++i) {
        if (c->recv_len == TCP_CLIENT_RECV_MAX) {
            c->recv_buf[c->recv_len] = '\0';
            if (!drop_header_lines(c))
                break;
        }
        c->recv_buf[c->recv_len++] = (char)data[i];
        print_text(c, 4, "%c", (char)data[i]);
    }
    c->recv_buf[c->recv_len] = '\0';
    c->recv_complete = true;
}
