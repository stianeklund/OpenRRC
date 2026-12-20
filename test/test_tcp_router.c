/* SPDX-License-Identifier: GPL-3.0-or-later */
/* TCP event routing and transports (src/net/tcp_router.c) with the real telnet, web server and TCP client modules over a fake platform. */
#include <stdint.h>
#include <string.h>

#include "net/tcp_router.h"
#include "web/web_server.h"
#include "test.h"

enum { LISTEN_TELNET = 5, LISTEN_WEB = 6, OUT_MAX = 8192 };

struct fake_net {
    struct platform_tcp_events events;
    int next_handle;
    int bind_fail;
    int connect_calls, last_connect_pcb;
    uint16_t last_connect_port;
    int closes[16], close_count;
    int aborts[16], abort_count;
    int close_result;
    uint8_t written[16][512];
    size_t written_len[16];
    size_t sndbuf;
    unsigned outputs;
};

static struct fake_net *fn(void *ctx) { return ctx; }

static void f_set_events(void *ctx, const struct platform_tcp_events *e) { fn(ctx)->events = *e; }
static int f_new(void *ctx) { return fn(ctx)->next_handle++; }
static int f_bind(void *ctx, int pcb, uint16_t port) { (void)pcb; (void)port; return fn(ctx)->bind_fail; }
static int f_connect(void *ctx, int pcb, const uint8_t ip[4], uint16_t port)
{
    struct fake_net *n = fn(ctx);

    (void)ip;
    ++n->connect_calls;
    n->last_connect_pcb = pcb;
    n->last_connect_port = port;
    return 0;
}
static int f_write(void *ctx, int pcb, const uint8_t *d, size_t len)
{
    struct fake_net *n = fn(ctx);

    memcpy(&n->written[pcb][n->written_len[pcb]], d, len);
    n->written_len[pcb] += len;
    return 0;
}
static void f_output(void *ctx, int pcb) { (void)pcb; ++fn(ctx)->outputs; }
static int f_close(void *ctx, int pcb)
{
    struct fake_net *n = fn(ctx);

    n->closes[n->close_count++] = pcb;
    return n->close_result;
}
static void f_abort(void *ctx, int pcb) { struct fake_net *n = fn(ctx); n->aborts[n->abort_count++] = pcb; }
static size_t f_space(void *ctx, int pcb) { (void)pcb; return fn(ctx)->sndbuf; }

struct rig {
    struct fake_net net;
    struct platform_net_hal hal;
    struct telnet_session telnet;
    struct web_server web;
    struct web_snapshot snapshot;
    struct settings settings;
    struct tcp_client client;
    struct tcp_router router;
    int attach, detach;
};

static struct rig *g_rig;   /* the console hooks of the telnet HAL carry the router as ctx */
static void t_attach(void *ctx) { (void)ctx; ++g_rig->attach; }
static void t_detach(void *ctx) { (void)ctx; ++g_rig->detach; }

static struct http_conn *web_accept(void *ctx, int pcb) { return web_server_accept(ctx, pcb); }

static void rig_init(struct rig *r, bool telnet, bool web, bool client)
{
    struct telnet_hal th = { 0 };
    struct http_hal hh = { 0 };
    struct tcp_client_hal ch = { 0 };
    struct web_env env = { 0 };

    memset(r, 0, sizeof *r);
    g_rig = r;
    r->net.next_handle = 3;
    r->net.sndbuf = 1024;
    r->hal = (struct platform_net_hal){ .ctx = &r->net, .tcp_set_events = f_set_events, .tcp_new = f_new, .tcp_bind_listen = f_bind,
                                        .tcp_connect = f_connect, .tcp_write = f_write, .tcp_output = f_output, .tcp_close = f_close,
                                        .tcp_abort = f_abort, .tcp_send_space = f_space };
    if (telnet) {
        tcp_router_fill_telnet_hal(&r->router, &th);
        th.console_attach = t_attach;
        th.console_detach = t_detach;
        telnet_init(&r->telnet, &th, NULL);
    }
    if (client) {
        tcp_router_fill_client_hal(&r->router, &ch);
        tcp_client_init(&r->client, &ch);
    }
    if (web) {
        tcp_router_fill_http_hal(&r->router, &hh);
        env.settings = &r->settings;
        env.build_stamp = "May  4 2019 08:32:26";
        env.snapshot_storage = &r->snapshot;
        env.snapshot_count = 1;
        CHECK(web_server_init(&r->web, &hh, &env));
    }
    const struct tcp_router_web rw = { &r->web.http, web_accept, &r->web };

    tcp_router_init(&r->router, &r->hal, telnet ? &r->telnet : NULL, web ? &rw : NULL, client ? &r->client : NULL);
}

static void test_telnet_listen_and_session(void)
{
    struct rig r;
    const uint8_t data[] = { 'h', 'i' };

    rig_init(&r, true, false, false);
    r.net.next_handle = LISTEN_TELNET;
    CHECK(telnet_listen(&r.telnet, 23));
    CHECK_EQ_INT(LISTEN_TELNET, r.router.telnet_listener);
    CHECK_EQ_INT(0, r.net.events.accept(r.net.events.ctx, LISTEN_TELNET, 9));
    CHECK_EQ_INT(9, r.telnet.pcb);
    CHECK_EQ_INT(1, r.attach);                                      /* no password configured: console attached at once */
    r.net.events.recv(r.net.events.ctx, 9, data, sizeof data);
    CHECK_EQ_INT('h', telnet_console_getchar(&r.telnet));
    CHECK_EQ_INT('i', telnet_console_getchar(&r.telnet));
    (void)telnet_putchar(&r.telnet, 'x');
    CHECK_EQ_INT(0, telnet_send_buffer(&r.telnet));
    CHECK(r.net.written_len[9] >= 1 && r.net.written[9][r.net.written_len[9] - 1] == 'x');
    CHECK(r.net.outputs >= 1);
    /* the session sends no more than the stack's free send space */
    const size_t written_before = r.net.written_len[9];
    r.net.sndbuf = 1;
    (void)telnet_putchar(&r.telnet, 'y');
    (void)telnet_putchar(&r.telnet, 'z');
    CHECK_EQ_INT(0, telnet_send_buffer(&r.telnet));
    CHECK_EQ_INT(written_before + 1, r.net.written_len[9]);
    CHECK_EQ_INT('y', r.net.written[9][written_before]);
    CHECK_EQ_INT(1, r.telnet.tx_len);
    /* a second connection is refused to the stack without calling tcp_close */
    const int closes_before = r.net.close_count;
    CHECK(r.net.events.accept(r.net.events.ctx, LISTEN_TELNET, 10) != 0);
    CHECK_EQ_INT(9, r.telnet.pcb);
    CHECK_EQ_INT(closes_before, r.net.close_count);
}

static void test_telnet_peer_close_and_error(void)
{
    struct rig r;

    rig_init(&r, true, false, false);
    r.net.next_handle = LISTEN_TELNET;
    CHECK(telnet_listen(&r.telnet, 23));
    CHECK_EQ_INT(0, r.net.events.accept(r.net.events.ctx, LISTEN_TELNET, 9));
    r.net.events.recv(r.net.events.ctx, 9, NULL, 0);                /* peer closed */
    CHECK(r.telnet.close_requested);
    r.net.events.poll(r.net.events.ctx, 9);                          /* the poll tick performs the close */
    CHECK_EQ_INT(-1, r.telnet.pcb);
    CHECK_EQ_INT(9, r.net.closes[r.net.close_count - 1]);
    CHECK_EQ_INT(1, r.detach);

    CHECK_EQ_INT(0, r.net.events.accept(r.net.events.ctx, LISTEN_TELNET, 11));
    r.net.events.err(r.net.events.ctx, 11, -14);                     /* reset: the handle is gone */
    CHECK_EQ_INT(-1, r.telnet.pcb);
    CHECK_EQ_INT(2, r.detach);
}

static void test_telnet_bind_failure_aborts(void)
{
    struct rig r;

    rig_init(&r, true, false, false);
    r.net.bind_fail = -10;
    CHECK(!telnet_listen(&r.telnet, 23));
    CHECK_EQ_INT(1, r.net.abort_count);
    CHECK_EQ_INT(-1, r.router.telnet_listener);
}

static void test_web_accept_request_and_close(void)
{
    struct rig r;
    static const char get[] = "GET /robots.txt HTTP/1.0\r\n\r\n";

    rig_init(&r, false, true, false);
    r.net.next_handle = LISTEN_WEB;
    CHECK(tcp_router_listen_web(&r.router, 80));
    CHECK_EQ_INT(0, r.net.events.accept(r.net.events.ctx, LISTEN_WEB, 8));
    CHECK(http_server_find_conn(&r.web.http, 8) != NULL);
    r.net.events.recv(r.net.events.ctx, 8, (const uint8_t *)get, sizeof get - 1);
    CHECK(r.net.written_len[8] > 0);                                  /* the answer went out through the router's tcp_write */
    CHECK(r.net.outputs >= 1);
    r.net.events.sent(r.net.events.ctx, 8, 10);
    r.net.events.recv(r.net.events.ctx, 8, NULL, 0);                  /* peer FIN */
    CHECK(http_server_find_conn(&r.web.http, 8) == NULL);
    CHECK_EQ_INT(8, r.net.closes[r.net.close_count - 1]);
}

static void test_web_connection_limit_and_unknown_listener(void)
{
    struct rig r;
    int result;

    rig_init(&r, false, true, false);
    r.net.next_handle = LISTEN_WEB;
    CHECK(tcp_router_listen_web(&r.router, 80));
    for (int i = 0; i < HTTP_MAX_CONNECTIONS; ++i)
        CHECK_EQ_INT(0, r.net.events.accept(r.net.events.ctx, LISTEN_WEB, 20 + i));
    result = r.net.events.accept(r.net.events.ctx, LISTEN_WEB, 40);
    CHECK(result != 0);                                               /* ninth connection refused */
    CHECK(r.net.events.accept(r.net.events.ctx, 99, 41) != 0);        /* not a listener of this router */
}

static void test_web_error_frees_connection_and_idle_timeout(void)
{
    struct rig r;

    rig_init(&r, false, true, false);
    r.net.next_handle = LISTEN_WEB;
    CHECK(tcp_router_listen_web(&r.router, 80));
    CHECK_EQ_INT(0, r.net.events.accept(r.net.events.ctx, LISTEN_WEB, 8));
    r.net.events.err(r.net.events.ctx, 8, -14);
    CHECK(http_server_find_conn(&r.web.http, 8) == NULL);
    CHECK_EQ_INT(0, r.net.events.accept(r.net.events.ctx, LISTEN_WEB, 9));
    for (int i = 0; i < HTTP_RESPONSE_TIMEOUT_TICKS; ++i)
        tcp_router_tick_100ms(&r.router);
    CHECK(http_server_find_conn(&r.web.http, 9) == NULL);
}

static void test_web_listen_failures(void)
{
    struct rig r;

    rig_init(&r, false, true, false);
    r.net.bind_fail = -10;
    CHECK(!tcp_router_listen_web(&r.router, 80));
    CHECK_EQ_INT(1, r.net.abort_count);
}

static void test_client_connect_send_receive(void)
{
    struct rig r;
    const uint8_t ip[4] = { 91, 198, 22, 70 };
    static const char reply[] = "HTTP/1.0 200 OK\r\n\r\n1.2.3.4";

    rig_init(&r, false, false, true);
    CHECK(tcp_client_connect(&r.client, ip, 80));
    CHECK_EQ_INT(80, r.net.last_connect_port);
    CHECK(tcp_client_is_open(&r.client));
    CHECK(!tcp_client_connected(&r.client));
    r.net.events.connected(r.net.events.ctx, r.client.pcb, 0);
    CHECK(tcp_client_connected(&r.client));
    tcp_client_expect_sent(&r.client, 5);
    CHECK_EQ_INT(0, tcp_client_write(&r.client, (const uint8_t *)"GET /", 5));
    r.net.events.sent(r.net.events.ctx, r.client.pcb, 5);
    CHECK(tcp_client_send_complete(&r.client));
    r.net.events.recv(r.net.events.ctx, r.client.pcb, (const uint8_t *)reply, sizeof reply - 1);
    CHECK(tcp_client_recv_complete(&r.client));
    CHECK(strstr(tcp_client_reply(&r.client), "1.2.3.4") != NULL);
    tcp_client_close(&r.client);
    CHECK(!tcp_client_is_open(&r.client));
}

static void test_client_error_and_unowned_events(void)
{
    struct rig r;
    const uint8_t ip[4] = { 10, 0, 0, 1 };

    rig_init(&r, true, true, true);
    CHECK(tcp_client_connect(&r.client, ip, 80));
    r.net.events.err(r.net.events.ctx, r.client.pcb, -13);
    CHECK(!tcp_client_is_open(&r.client));
    r.net.events.recv(r.net.events.ctx, 77, (const uint8_t *)"x", 1);   /* nobody owns 77: ignored */
    r.net.events.sent(r.net.events.ctx, 77, 1);
    r.net.events.err(r.net.events.ctx, 77, 1);
    r.net.events.connected(r.net.events.ctx, 77, 0);
    r.net.events.poll(r.net.events.ctx, 77);
    CHECK_EQ_INT(0, r.net.close_count);
}

int main(void)
{
    RUN(test_telnet_listen_and_session);
    RUN(test_telnet_peer_close_and_error);
    RUN(test_telnet_bind_failure_aborts);
    RUN(test_web_accept_request_and_close);
    RUN(test_web_connection_limit_and_unknown_listener);
    RUN(test_web_error_frees_connection_and_idle_timeout);
    RUN(test_web_listen_failures);
    RUN(test_client_connect_send_receive);
    RUN(test_client_error_and_unowned_events);
    return test_report("tcp_router");
}
