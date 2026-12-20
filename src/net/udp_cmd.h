/* SPDX-License-Identifier: GPL-3.0-or-later */
/* UDP diagnostics behind the RRC-1258 console "sys" menu ('a' UDP send, 'b' UDP receive).
 *
 * This is NOT the UDP command channel of the radio: that one is bound to the setting
 * "UDP cmd port" and is implemented by src/radio/radioctrl. The receive callback here
 * only prints what it receives.
 *
 * Sockets, the 30 ms pacing delay and the console are HAL callbacks. */
#ifndef RRC_UDP_CMD_H
#define RRC_UDP_CMD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum {
    UDP_CMD_RX_COPY_MAX = 255,       /* firmware buffer: 256 bytes incl. NUL, never bounds-checked */
    UDP_CMD_TEST_PAYLOAD_LEN = 101,  /* "1234567890" x10 plus the terminating NUL */
    UDP_CMD_TEST_PACE_MS = 30,
    UDP_CMD_LINE_MAX = 320,
    UDP_CMD_SEND_NO_BUFFER = 1       /* udp_cmd_hal.send result: out of packet buffers */
};

/* The listener joins no group in firmware: it binds the multicast address 230.1.2.3. */
extern const uint8_t UDP_CMD_LISTEN_GROUP[4];

struct udp_cmd_hal {
    void *ctx;
    /* Listener socket. `bind` result: 0 = ok, otherwise the stack's error code. */
    bool (*listen_create)(void *ctx);
    int (*listen_bind)(void *ctx, const uint8_t ip[4], uint16_t port);
    void (*listen_close)(void *ctx);
    /* Sender socket (one per send_test run, closed again by the module). */
    bool (*send_create)(void *ctx);
    /* 0 = sent, UDP_CMD_SEND_NO_BUFFER, or the stack's error code. */
    int (*send)(void *ctx, const uint8_t ip[4], uint16_t port, const uint8_t *data, size_t len);
    void (*send_close)(void *ctx);
    void (*delay_ms)(void *ctx, uint32_t ms);   /* must keep the network stack running */
    log_fn log;
};

struct udp_cmd {
    struct udp_cmd_hal hal;
    bool listening;
};

enum udp_cmd_listen_result { UDP_CMD_LISTEN_OK, UDP_CMD_LISTEN_NO_SOCKET, UDP_CMD_LISTEN_BIND_FAILED };

enum udp_cmd_send_result {
    UDP_CMD_SEND_DONE,         /* all requested datagrams went out */
    UDP_CMD_SEND_NO_SOCKET,
    UDP_CMD_SEND_BAD_ADDRESS,
    UDP_CMD_SEND_ABORTED       /* buffer allocation or send failure ended the run early */
};

void udp_cmd_init(struct udp_cmd *u, const struct udp_cmd_hal *hal);

/* Console 'b': replace the listener by one on 230.1.2.3 : atoi(port_text) & 0xffff. */
enum udp_cmd_listen_result udp_cmd_listen(struct udp_cmd *u, const char *port_text);

/* Receive callback body: logs "UDP '<text>' received from port N". The payload is cut at
 * UDP_CMD_RX_COPY_MAX bytes or its first NUL. The caller owns (and frees) the packet. */
void udp_cmd_receive(struct udp_cmd *u, const uint8_t *payload, size_t len, uint16_t src_port);

/* Console 'a': send `times` (atoi & 0xffff) 101-byte test datagrams, 30 ms apart. */
enum udp_cmd_send_result udp_cmd_send_test(struct udp_cmd *u, const char *ip_text,
                                           const char *port_text, const char *times_text);

/* Text of one receive log line (also used by tests). Returns its length. */
size_t udp_cmd_format_rx(char *out, size_t cap, const uint8_t *payload, size_t len, uint16_t src_port);

#endif
