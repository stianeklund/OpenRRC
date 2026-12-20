/* SPDX-License-Identifier: GPL-3.0-or-later */
/* UDP diagnostics of the console sys menu. */
#include "net/udp_cmd.h"

#include "util/fmt.h"
#include "util/fw_atoi.h"
#include "util/ipv4.h"

#include <stdarg.h>
#include <string.h>

const uint8_t UDP_CMD_LISTEN_GROUP[4] = {230, 1, 2, 3};

static const char test_payload[UDP_CMD_TEST_PAYLOAD_LEN] =
    "12345678901234567890123456789012345678901234567890"
    "12345678901234567890123456789012345678901234567890";

static void say(const struct udp_cmd *u, const char *fmt, ...)
{
    if (u->hal.log == NULL) {
        return;
    }
    char line[UDP_CMD_LINE_MAX];
    va_list ap;
    va_start(ap, fmt);
    (void)fmt_vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    u->hal.log(u->hal.ctx, LOG_TAG(LOG_NET, LOG_INFO), line);
}

static uint16_t atoi_u16(const char *text)
{
    return (uint16_t)((uint32_t)fw_atoi(text) & 0xffffu);
}

void udp_cmd_init(struct udp_cmd *u, const struct udp_cmd_hal *hal)
{
    memset(u, 0, sizeof *u);
    u->hal = *hal;
}

enum udp_cmd_listen_result udp_cmd_listen(struct udp_cmd *u, const char *port_text)
{
    const uint16_t port = atoi_u16(port_text);

    if (u->listening) {
        u->hal.listen_close(u->hal.ctx);
        u->listening = false;
    }
    if (!u->hal.listen_create(u->hal.ctx)) {
        say(u, "udp: cannot create a socket to listen on port %u\n", (unsigned)port);
        return UDP_CMD_LISTEN_NO_SOCKET;
    }
    u->listening = true;
    const int err = u->hal.listen_bind(u->hal.ctx, UDP_CMD_LISTEN_GROUP, port);
    if (err != 0) {
        say(u, "\nudp: cannot listen on the multicast group (error %d)\n", err);
        return UDP_CMD_LISTEN_BIND_FAILED;
    }
    say(u, "\nudp: listening for multicast on port %u\n", (unsigned)port);
    return UDP_CMD_LISTEN_OK;
}

size_t udp_cmd_format_rx(char *out, size_t cap, const uint8_t *payload, size_t len, uint16_t src_port)
{
    char text[UDP_CMD_RX_COPY_MAX + 1];
    size_t n = len < UDP_CMD_RX_COPY_MAX ? len : UDP_CMD_RX_COPY_MAX;

    memcpy(text, payload, n);
    text[n] = '\0';
    const int w = fmt_snprintf(out, cap, "udp: received '%s' from port %d\n", text, (int)src_port);
    return w < 0 ? 0 : (size_t)w;
}

void udp_cmd_receive(struct udp_cmd *u, const uint8_t *payload, size_t len, uint16_t src_port)
{
    char line[UDP_CMD_LINE_MAX];

    if (u->hal.log == NULL) {
        return;
    }
    (void)udp_cmd_format_rx(line, sizeof line, payload, len, src_port);
    u->hal.log(u->hal.ctx, LOG_TAG(LOG_NET, LOG_INFO), line);
}

enum udp_cmd_send_result udp_cmd_send_test(struct udp_cmd *u, const char *ip_text,
                                           const char *port_text, const char *times_text)
{
    const uint16_t port = atoi_u16(port_text);
    const uint16_t times = atoi_u16(times_text);
    uint8_t ip[4];
    enum udp_cmd_send_result result = UDP_CMD_SEND_DONE;

    if (!u->hal.send_create(u->hal.ctx)) {
        say(u, "udp: cannot create a socket to send to %s port %u\n", ip_text, (unsigned)port);
        return UDP_CMD_SEND_NO_SOCKET;
    }
    if (!ipv4_parse(ip_text, ip)) {
        say(u, "udp: %s is not an IP address, nothing sent to port %u\n", ip_text, (unsigned)port);
        u->hal.send_close(u->hal.ctx);
        return UDP_CMD_SEND_BAD_ADDRESS;
    }
    say(u, "\nudp: sending to %u.%u.%u.%u:%u, %d datagrams\n", ip[0], ip[1], ip[2], ip[3], (unsigned)port,
        (int)times);
    for (unsigned i = 0; i < times; ++i) {
        const int err = u->hal.send(u->hal.ctx, ip, port, (const uint8_t *)test_payload,
                                    UDP_CMD_TEST_PAYLOAD_LEN);
        if (err == UDP_CMD_SEND_NO_BUFFER) {
            say(u, "udp: out of buffers, stopped sending to %s port %u\n", ip_text, (unsigned)port);
            result = UDP_CMD_SEND_ABORTED;
            break;
        }
        if (err != 0) {
            say(u, "udp: send failed (error %d)\n", err);
            result = UDP_CMD_SEND_ABORTED;
            break;
        }
        u->hal.delay_ms(u->hal.ctx, UDP_CMD_TEST_PACE_MS);
        say(u, "udp: test datagram sent to %s:%u\n", ip_text, (unsigned)port);
    }
    u->hal.send_close(u->hal.ctx);
    return result;
}
