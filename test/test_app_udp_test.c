/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Console UDP tools over the platform sockets (src/app/app_udp_test.c). */
#include <stdio.h>
#include <string.h>

#include "app/app_udp_test.h"
#include "test.h"

struct fake {
    bool open_ok;
    bool send_ok;
    unsigned opens, closes, sends, polls, idles;
    enum platform_socket last_socket;
    uint16_t open_port;
    uint16_t last_send_port;
    uint8_t last_ip[4];
    size_t last_len;
    char log[512];
};

static bool n_open(void *c, enum platform_socket s, uint16_t port, uint8_t tos)
{
    struct fake *f = c;

    (void)tos;
    f->last_socket = s;
    f->open_port = port;
    ++f->opens;
    return f->open_ok;
}
static void n_close(void *c, enum platform_socket s)
{
    struct fake *f = c;

    f->last_socket = s;
    ++f->closes;
}
static bool n_send(void *c, enum platform_socket s, const uint8_t ip[4], uint16_t port, const uint8_t *d, size_t n)
{
    struct fake *f = c;

    (void)d;
    CHECK_EQ_INT(PLATFORM_SOCKET_UDP_TEST_SEND, s);
    memcpy(f->last_ip, ip, 4);
    f->last_send_port = port;
    f->last_len = n;
    ++f->sends;
    return f->send_ok;
}
static void n_poll(void *c) { ++((struct fake *)c)->polls; }
static void s_idle(void *c) { ++((struct fake *)c)->idles; }
static void s_log(void *c, const char *line)
{
    struct fake *f = c;

    strncat(f->log, line, sizeof f->log - strlen(f->log) - 1);
}

static void tag_log(void *c, uint8_t tag, const char *line)
{
    (void)tag;
    s_log(c, line);
}

static void rig(struct app_udp_test *t, struct fake *f, struct platform_net_hal *net, struct platform_system_hal *sys)
{
    memset(f, 0, sizeof *f);
    f->open_ok = true;
    f->send_ok = true;
    memset(net, 0, sizeof *net);
    memset(sys, 0, sizeof *sys);
    net->ctx = f;
    net->udp_open = n_open;
    net->udp_close = n_close;
    net->udp_send = n_send;
    net->poll = n_poll;
    sys->ctx = f;
    sys->idle = s_idle;
    sys->log = s_log;
    app_udp_test_init(t, net, sys);
    t->log = tag_log;
    t->log_ctx = f;
}

static void test_listen_opens_the_receive_socket_and_prints_datagrams(void)
{
    struct app_udp_test t;
    struct fake f;
    struct platform_net_hal net;
    struct platform_system_hal sys;

    rig(&t, &f, &net, &sys);
    CHECK_EQ_INT(UDP_CMD_LISTEN_OK, udp_cmd_listen(&t.cmd, "5000"));
    CHECK_EQ_INT(PLATFORM_SOCKET_UDP_TEST_RECEIVE, f.last_socket);
    CHECK_EQ_INT(5000, f.open_port);
    CHECK(strstr(f.log, "listening for multicast on port 5000") != NULL);
    app_udp_test_receive(&t, (const uint8_t *)"hello", 5, 4321);
    CHECK(strstr(f.log, "udp: received 'hello' from port 4321") != NULL);
    f.open_ok = false;
    CHECK_EQ_INT(UDP_CMD_LISTEN_BIND_FAILED, udp_cmd_listen(&t.cmd, "5001"));
}

static void test_send_test_uses_an_ephemeral_port_and_paces_with_the_stack_polled(void)
{
    struct app_udp_test t;
    struct fake f;
    struct platform_net_hal net;
    struct platform_system_hal sys;

    rig(&t, &f, &net, &sys);
    CHECK_EQ_INT(UDP_CMD_SEND_DONE, udp_cmd_send_test(&t.cmd, "10.0.0.9", "7000", "3"));
    CHECK_EQ_INT(3, f.sends);
    CHECK_EQ_INT(UDP_CMD_TEST_PAYLOAD_LEN, f.last_len);
    CHECK_EQ_INT(7000, f.last_send_port);
    CHECK_EQ_INT(9, f.last_ip[3]);
    CHECK_EQ_INT(1, f.opens);
    CHECK_EQ_INT(0, f.open_port);
    CHECK_EQ_INT(1, f.closes);
    CHECK_EQ_INT(3 * UDP_CMD_TEST_PACE_MS, f.idles);
    CHECK_EQ_INT(3 * UDP_CMD_TEST_PACE_MS, f.polls);
}

static void test_send_failure_ends_the_run(void)
{
    struct app_udp_test t;
    struct fake f;
    struct platform_net_hal net;
    struct platform_system_hal sys;

    rig(&t, &f, &net, &sys);
    f.send_ok = false;
    CHECK_EQ_INT(UDP_CMD_SEND_ABORTED, udp_cmd_send_test(&t.cmd, "10.0.0.9", "7000", "5"));
    CHECK_EQ_INT(1, f.sends);
    f.open_ok = false;
    CHECK_EQ_INT(UDP_CMD_SEND_NO_SOCKET, udp_cmd_send_test(&t.cmd, "10.0.0.9", "7000", "5"));
}

int main(void)
{
    RUN(test_listen_opens_the_receive_socket_and_prints_datagrams);
    RUN(test_send_test_uses_an_ephemeral_port_and_paces_with_the_stack_polled);
    RUN(test_send_failure_ends_the_run);
    return test_report("app_udp_test");
}
