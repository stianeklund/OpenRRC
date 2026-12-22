/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Generic single-connection TCP client helper, shared by both of dyndns's outgoing HTTP
 * legs. */
#ifndef RRC_NET_TCP_CLIENT_H
#define RRC_NET_TCP_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { TCP_CLIENT_RECV_MAX = 0x1ff }; /* 511 bytes + NUL; header lines that do not fit are dropped */

struct tcp_client_hal {
    void *ctx;
    int (*tcp_new)(void *ctx);
    int (*tcp_connect)(void *ctx, int pcb, const uint8_t ip[4], uint16_t port);
    int (*tcp_write)(void *ctx, int pcb, const uint8_t *data, size_t len);
    int (*tcp_close)(void *ctx, int pcb); /* 0 = fully closed */
    void (*tcp_abort)(void *ctx, int pcb);
    /* Console debug text of the callbacks, printed as it comes; both may be NULL. */
    uint8_t (*debug_level)(void *ctx);
    void (*print)(void *ctx, const char *text);
};

struct tcp_client {
    struct tcp_client_hal hal;
    int pcb;
    bool connected;
    bool send_complete;
    size_t last_write_len;
    size_t acked_len;

    char recv_buf[TCP_CLIENT_RECV_MAX + 1];
    size_t recv_len;
    bool recv_complete;
};

void tcp_client_init(struct tcp_client *c, const struct tcp_client_hal *hal);

/* A new pcb with the connected flag cleared; false when none is available. */
bool tcp_client_open(struct tcp_client *c);
/* Connects the open pcb; the lwIP result (0 = started). A failed attempt closes the pcb. The connected/error
 * state is observed via tcp_client_connected(). */
int tcp_client_connect_open(struct tcp_client *c, const uint8_t ip[4], uint16_t port);
/* tcp_client_open() + tcp_client_connect_open(). */
bool tcp_client_connect(struct tcp_client *c, const uint8_t ip[4], uint16_t port);
bool tcp_client_connected(const struct tcp_client *c);
/* True once a pcb exists (connecting or connected); false once fully closed/aborted. */
bool tcp_client_is_open(const struct tcp_client *c);

/* Writes and arms send-completion tracking for this exact length. Returns the HAL's result. */
int tcp_client_write(struct tcp_client *c, const uint8_t *data, size_t len);
bool tcp_client_send_complete(const struct tcp_client *c);
/* The length one sent-callback has to acknowledge to count as complete. Set it when the request is built, not when
 * it is written; a write leaves the sent and receive flags alone. */
void tcp_client_expect_sent(struct tcp_client *c, size_t len);
/* The send-complete flag, cleared by reading it. */
bool tcp_client_take_send_complete(struct tcp_client *c);

/* Pops the "a full reply was received" state (recv_complete), leaving the buffer intact for
 * the caller to parse via tcp_client_reply()/tcp_client_reply_len(). */
bool tcp_client_recv_complete(struct tcp_client *c);
const char *tcp_client_reply(const struct tcp_client *c);

/* tcp_close of the pcb: 0 = closed (the pcb is gone). */
int tcp_client_close(struct tcp_client *c);
void tcp_client_abort(struct tcp_client *c);

/* lwIP-raw-API-shaped event callbacks. */
void tcp_client_on_connected(struct tcp_client *c, int err);
void tcp_client_on_sent(struct tcp_client *c, size_t acked_len);
void tcp_client_on_err(struct tcp_client *c, int err);
void tcp_client_on_recv(struct tcp_client *c, const uint8_t *data, size_t len, int err);

#endif
