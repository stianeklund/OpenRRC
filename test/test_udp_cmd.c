/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for udp_cmd.c: console UDP listener and test sender against optional reference vectors. */
#include <stdio.h>

#include "fw_stun_vectors.h"
#include "net/udp_cmd.h"
#include "test.h"

struct fake {
    bool create_ok, send_create_ok;
    int bind_result;
    int send_result_at;       /* datagram index (0-based) that fails, -1 = none */
    int send_result;
    int listen_creates, listen_closes, binds, send_creates, send_closes, sends, delays;
    uint8_t bound_ip[4];
    uint16_t bound_port;
    uint8_t last_ip[4];
    uint16_t last_port;
    size_t last_len;
    uint8_t last_data[128];
    uint32_t last_delay;
    char log[16][400];
    int log_count;
};

static bool f_listen_create(void *ctx)
{
    struct fake *f = ctx;
    ++f->listen_creates;
    return f->create_ok;
}

static int f_listen_bind(void *ctx, const uint8_t ip[4], uint16_t port)
{
    struct fake *f = ctx;
    ++f->binds;
    memcpy(f->bound_ip, ip, 4);
    f->bound_port = port;
    return f->bind_result;
}

static void f_listen_close(void *ctx)
{
    ++((struct fake *)ctx)->listen_closes;
}

static bool f_send_create(void *ctx)
{
    struct fake *f = ctx;
    ++f->send_creates;
    return f->send_create_ok;
}

static int f_send(void *ctx, const uint8_t ip[4], uint16_t port, const uint8_t *data, size_t len)
{
    struct fake *f = ctx;
    const int index = f->sends++;
    memcpy(f->last_ip, ip, 4);
    f->last_port = port;
    f->last_len = len;
    memcpy(f->last_data, data, len < sizeof f->last_data ? len : sizeof f->last_data);
    return index == f->send_result_at ? f->send_result : 0;
}

static void f_send_close(void *ctx)
{
    ++((struct fake *)ctx)->send_closes;
}

static void f_delay(void *ctx, uint32_t ms)
{
    struct fake *f = ctx;
    ++f->delays;
    f->last_delay = ms;
}

static void f_log(void *ctx, uint8_t tag, const char *line)
{
    (void)tag;
    struct fake *f = ctx;
    if (f->log_count < 16) {
        snprintf(f->log[f->log_count], sizeof f->log[0], "%s", line);
    }
    ++f->log_count;
}

static void setup(struct udp_cmd *u, struct fake *f)
{
    struct udp_cmd_hal hal = {f, f_listen_create, f_listen_bind, f_listen_close, f_send_create,
                              f_send, f_send_close, f_delay, f_log};
    memset(f, 0, sizeof *f);
    f->create_ok = f->send_create_ok = true;
    f->send_result_at = -1;
    udp_cmd_init(u, &hal);
}

static void test_constants_match_reference(void)
{
    CHECK_EQ_INT(FW_STUN_TEST_PAYLOAD_LEN, UDP_CMD_TEST_PAYLOAD_LEN);
    const uint32_t group = (uint32_t)UDP_CMD_LISTEN_GROUP[0] << 24 | (uint32_t)UDP_CMD_LISTEN_GROUP[1] << 16 |
                           (uint32_t)UDP_CMD_LISTEN_GROUP[2] << 8 | UDP_CMD_LISTEN_GROUP[3];
    CHECK(FW_STUN_MC_GROUP == group);
}

static void test_receive_line(void)
{
    struct udp_cmd u;
    struct fake f;
    char oracle[400];
    const uint8_t text[] = "hello";

    setup(&u, &f);
    udp_cmd_receive(&u, text, 5, 4660);
    (void)sprintf(oracle, "udp: received '%s' from port %d\n", "hello", 4660);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_INT(1, f.log_count);
    CHECK_EQ_STR(oracle, f.log[0]);

    /* Cut at the first NUL. */
    setup(&u, &f);
    udp_cmd_receive(&u, (const uint8_t *)"ab\0cd", 5, 7);
    CHECK_EQ_STR("udp: received 'ab' from port 7\n", f.log[0]);

    /* Empty datagram. */
    setup(&u, &f);
    udp_cmd_receive(&u, text, 0, 1);
    CHECK_EQ_STR("udp: received '' from port 1\n", f.log[0]);
}

static void test_receive_long_datagram_is_clamped(void)
{
    struct udp_cmd u;
    struct fake f;
    uint8_t big[1400];
    char line[400];
    size_t n;

    setup(&u, &f);
    memset(big, 'x', sizeof big);                 /* longer than the log copy: cut at UDP_CMD_RX_COPY_MAX */
    udp_cmd_receive(&u, big, sizeof big, 9);
    n = strlen(f.log[0]);
    CHECK_EQ_INT(strlen("udp: received '' from port 9\n") + UDP_CMD_RX_COPY_MAX, n);
    (void)udp_cmd_format_rx(line, sizeof line, big, 255, 9);
    CHECK_EQ_STR(line, f.log[0]);
}

static void test_listen(void)
{
    struct udp_cmd u;
    struct fake f;
    char oracle[100];

    setup(&u, &f);
    CHECK_EQ_INT(UDP_CMD_LISTEN_OK, udp_cmd_listen(&u, "5000"));
    CHECK_EQ_INT(1, f.listen_creates);
    CHECK_EQ_INT(0, f.listen_closes);
    CHECK(f.bound_ip[0] == 230 && f.bound_ip[1] == 1 && f.bound_ip[2] == 2 && f.bound_ip[3] == 3);
    CHECK_EQ_INT(5000, f.bound_port);
    (void)sprintf(oracle, "\nudp: listening for multicast on port %u\n", 5000u);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(oracle, f.log[0]);

    /* A second listen replaces the first one. */
    CHECK_EQ_INT(UDP_CMD_LISTEN_OK, udp_cmd_listen(&u, "5001"));
    CHECK_EQ_INT(1, f.listen_closes);
    CHECK_EQ_INT(2, f.listen_creates);

    /* The port is truncated to 16 bits, as in v2.95. */
    CHECK_EQ_INT(UDP_CMD_LISTEN_OK, udp_cmd_listen(&u, "65537"));
    CHECK_EQ_INT(1, f.bound_port);
    CHECK_EQ_INT(UDP_CMD_LISTEN_OK, udp_cmd_listen(&u, "junk"));
    CHECK_EQ_INT(0, f.bound_port);

    /* Bind failure. */
    setup(&u, &f);
    f.bind_result = -8;
    CHECK_EQ_INT(UDP_CMD_LISTEN_BIND_FAILED, udp_cmd_listen(&u, "80"));
    (void)sprintf(oracle, "\nudp: cannot listen on the multicast group (error %d)\n", -8);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(oracle, f.log[0]);
    CHECK_EQ_INT(UDP_CMD_LISTEN_OK, (f.bind_result = 0, udp_cmd_listen(&u, "80")));
    CHECK_EQ_INT(1, f.listen_closes);       /* the half-open socket of the failed attempt is replaced */

    /* No socket. */
    setup(&u, &f);
    f.create_ok = false;
    CHECK_EQ_INT(UDP_CMD_LISTEN_NO_SOCKET, udp_cmd_listen(&u, "80"));
    (void)sprintf(oracle, "udp: cannot create a socket to listen on port %u\n", 80u);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(oracle, f.log[0]);
    CHECK_EQ_INT(0, f.binds);
}

static void test_send_test(void)
{
    struct udp_cmd u;
    struct fake f;
    char oracle[200];

    setup(&u, &f);
    CHECK_EQ_INT(UDP_CMD_SEND_DONE, udp_cmd_send_test(&u, "10.0.0.7", "12000", "3"));
    CHECK_EQ_INT(3, f.sends);
    CHECK_EQ_INT(3, f.delays);
    CHECK_EQ_INT(30, f.last_delay);
    CHECK_EQ_INT(1, f.send_creates);
    CHECK_EQ_INT(1, f.send_closes);
    CHECK(f.last_ip[0] == 10 && f.last_ip[3] == 7);
    CHECK_EQ_INT(12000, f.last_port);
    CHECK_EQ_INT(FW_STUN_TEST_PAYLOAD_LEN, f.last_len);
    CHECK_EQ_STR(FW_STUN_TEST_PAYLOAD, (const char *)f.last_data);
    CHECK_EQ_INT(0, f.last_data[100]);
    CHECK_EQ_INT(4, f.log_count);
    CHECK_EQ_STR("\nudp: sending to 10.0.0.7:12000, 3 datagrams\n", f.log[0]);
    (void)sprintf(oracle, "udp: test datagram sent to %s:%u\n", "10.0.0.7", 12000u);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(oracle, f.log[1]);
    CHECK_EQ_STR(oracle, f.log[3]);

    /* Zero datagrams: announcement only. */
    setup(&u, &f);
    CHECK_EQ_INT(UDP_CMD_SEND_DONE, udp_cmd_send_test(&u, "10.0.0.7", "12000", "0"));
    CHECK_EQ_INT(0, f.sends);
    CHECK_EQ_INT(1, f.log_count);
    /* 65536 wraps to zero (atoi & 0xffff). */
    CHECK_EQ_INT(UDP_CMD_SEND_DONE, udp_cmd_send_test(&u, "10.0.0.7", "12000", "65536"));
    CHECK_EQ_INT(0, f.sends);
}

static void test_send_failures(void)
{
    struct udp_cmd u;
    struct fake f;
    char oracle[200];

    setup(&u, &f);
    f.send_create_ok = false;
    CHECK_EQ_INT(UDP_CMD_SEND_NO_SOCKET, udp_cmd_send_test(&u, "10.0.0.7", "12000", "2"));
    (void)sprintf(oracle, "udp: cannot create a socket to send to %s port %u\n", "10.0.0.7", 12000u);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(oracle, f.log[0]);
    CHECK_EQ_INT(0, f.send_closes);

    setup(&u, &f);
    CHECK_EQ_INT(UDP_CMD_SEND_BAD_ADDRESS, udp_cmd_send_test(&u, "not.an.ip", "12000", "2"));
    (void)sprintf(oracle, "udp: %s is not an IP address, nothing sent to port %u\n", "not.an.ip", 12000u);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(oracle, f.log[0]);
    CHECK_EQ_INT(1, f.send_closes);
    CHECK_EQ_INT(0, f.sends);

    setup(&u, &f);
    f.send_result_at = 1;
    f.send_result = UDP_CMD_SEND_NO_BUFFER;
    CHECK_EQ_INT(UDP_CMD_SEND_ABORTED, udp_cmd_send_test(&u, "10.0.0.7", "12000", "5"));
    CHECK_EQ_INT(2, f.sends);
    (void)sprintf(oracle, "udp: out of buffers, stopped sending to %s port %u\n", "10.0.0.7", 12000u);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(oracle, f.log[f.log_count - 1]);
    CHECK_EQ_INT(1, f.send_closes);

    setup(&u, &f);
    f.send_result_at = 0;
    f.send_result = -3;
    CHECK_EQ_INT(UDP_CMD_SEND_ABORTED, udp_cmd_send_test(&u, "10.0.0.7", "12000", "5"));
    (void)sprintf(oracle, "udp: send failed (error %d)\n", -3);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(oracle, f.log[f.log_count - 1]);
    CHECK_EQ_INT(0, f.delays);
}

int main(void)
{
    RUN(test_constants_match_reference);
    RUN(test_receive_line);
    RUN(test_receive_long_datagram_is_clamped);
    RUN(test_listen);
    RUN(test_send_test);
    RUN(test_send_failures);
    return test_report("udp_cmd");
}
