/* SPDX-License-Identifier: GPL-3.0-or-later */
/* TCP part of the lwIP adapter (src/port/lpc2387/port_lwip_tcp.c) against the fake raw API. */
#include <stdint.h>
#include <string.h>

#include "port/lpc2387/port_lwip.h"
#include "port/lpc2387/port_lwip_tcp.h"
#include "lwip/fake.h"
#include "test.h"

enum { LISTEN_PORT = 23, PEER_PORT = 40000, SLOTS = 14 };
#define PEER_IP 0x0201a8c0u

enum recv_action { ACTION_NONE, ACTION_CLOSE, ACTION_ABORT, ACTION_NESTED, ACTION_ABORT_TARGET, ACTION_NESTED_RESET };

struct log {
    unsigned accepts, recvs, sents, errs, connecteds, polls, closes_seen;
    int accept_listener, accept_conn, accept_answer;
    int last_conn, last_err, last_connected_err;
    size_t recv_bytes, acked;
    uint8_t recv_data[FAKE_LWIP_DATA_MAX];
    unsigned zero_recvs;
    enum recv_action action;
    const struct net_stack_ops *ops;
    struct tcp_pcb *nested_pcb;     /* ACTION_NESTED: deliver one byte to this pcb from inside the callback */
    int target;                     /* ACTION_ABORT_TARGET: the connection to abort */
    int nested_result;
    bool busy_inside;
    bool busy_in_err;
};

static struct log g_log;

static bool tx_begin_nop(void *ctx, size_t n) { (void)ctx; (void)n; return true; }
static void tx_write_nop(void *ctx, const uint8_t *f, size_t n) { (void)ctx; (void)f; (void)n; }
static void tx_commit_nop(void *ctx) { (void)ctx; }
static void deliver_nop(void *ctx, enum platform_socket s, const uint8_t *ip, uint16_t p, const uint8_t *d, size_t n)
{
    (void)ctx; (void)s; (void)ip; (void)p; (void)d; (void)n;
}

static int ev_accept(void *ctx, int listener, int conn)
{
    (void)ctx;
    ++g_log.accepts;
    g_log.accept_listener = listener;
    g_log.accept_conn = conn;
    return g_log.accept_answer;
}

static void ev_recv(void *ctx, int conn, const uint8_t *d, size_t n)
{
    (void)ctx;
    ++g_log.recvs;
    g_log.last_conn = conn;
    if (n == 0) {
        ++g_log.zero_recvs;
    } else {
        memcpy(&g_log.recv_data[g_log.recv_bytes], d, n);
        g_log.recv_bytes += n;
    }
    if (g_log.action == ACTION_CLOSE)
        (void)g_log.ops->tcp_close(g_log.ops->ctx, conn);
    else if (g_log.action == ACTION_ABORT)
        g_log.ops->tcp_abort(g_log.ops->ctx, conn);
    else if (g_log.action == ACTION_NESTED) {
        static const uint8_t byte = 0;
        g_log.action = ACTION_ABORT_TARGET;
        g_log.target = conn;
        g_log.nested_result = (int)fake_lwip_tcp_data(g_log.nested_pcb, &byte, 1);   /* a nested net poll */
    } else if (g_log.action == ACTION_NESTED_RESET) {
        g_log.action = ACTION_NONE;
        g_log.busy_inside = port_lwip_tcp_busy();
        fake_lwip_tcp_reset(g_log.nested_pcb, -9);
    } else if (g_log.action == ACTION_ABORT_TARGET) {
        g_log.action = ACTION_NONE;
        g_log.ops->tcp_abort(g_log.ops->ctx, g_log.target);
    }
}

static void ev_sent(void *ctx, int conn, size_t acked) { (void)ctx; ++g_log.sents; g_log.last_conn = conn; g_log.acked += acked; }
static void ev_err(void *ctx, int conn, int err) { (void)ctx; g_log.busy_in_err = port_lwip_tcp_busy(); ++g_log.errs; g_log.last_conn = conn; g_log.last_err = err; }
static void ev_connected(void *ctx, int conn, int err) { (void)ctx; ++g_log.connecteds; g_log.last_conn = conn; g_log.last_connected_err = err; }
static void ev_poll(void *ctx, int conn) { (void)ctx; ++g_log.polls; g_log.last_conn = conn; }

static const struct net_stack_ops *start(void)
{
    const struct port_lwip_env env = { NULL, tx_begin_nop, tx_write_nop, tx_commit_nop, deliver_nop, NULL };
    const struct platform_tcp_events events = { NULL, ev_accept, ev_recv, ev_sent, ev_err, ev_connected, ev_poll };
    const struct net_stack_ops *ops;
    struct platform_net_params p = { .mac = { 2, 0, 0, 0, 0, 1 }, .ip = { 192, 168, 1, 50 }, .netmask = { 255, 255, 255, 0 },
                                     .gateway = { 192, 168, 1, 1 }, .dns = { 192, 168, 1, 1 } };

    fake_lwip_reset();
    memset(&g_log, 0, sizeof g_log);
    ops = port_lwip_ops(&env);
    CHECK(ops->init(ops->ctx, &p));
    ops->configure(ops->ctx, &p);
    ops->tcp_set_events(ops->ctx, &events);
    g_log.ops = ops;
    return ops;
}

/* Listener on LISTEN_PORT, one accepted connection. */
static int accept_one(const struct net_stack_ops *ops, int *listener, struct tcp_pcb **pcb)
{
    *listener = ops->tcp_new(ops->ctx);
    CHECK(*listener >= 0);
    CHECK_EQ_INT(0, ops->tcp_bind_listen(ops->ctx, *listener, LISTEN_PORT));
    *pcb = fake_lwip_tcp_incoming_connection(LISTEN_PORT, PEER_IP, PEER_PORT, NULL);
    CHECK(*pcb != NULL);
    return g_log.accept_conn;
}

static void test_listen_accept(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    int listener, conn;

    conn = accept_one(ops, &listener, &pcb);
    CHECK_EQ_INT(1, (int)g_log.accepts);
    CHECK_EQ_INT(listener, g_log.accept_listener);
    CHECK(conn != listener);
    CHECK_EQ_INT(1, fake_lwip.last_prio);           /* accepted connections are the first to be evicted */
    CHECK_EQ_INT(1, pcb->poll_interval);
    CHECK_EQ_INT(2, fake_lwip.live_tcp_pcbs);       /* listener (old bound pcb replaced) + connection */
    CHECK_EQ_INT(0, ops->tcp_close(ops->ctx, conn));
    CHECK_EQ_INT(0, ops->tcp_close(ops->ctx, listener));
    fake_lwip_tcp_free_closed(pcb);
    CHECK_EQ_INT(0, fake_lwip.live_tcp_pcbs);
}

static void test_receive_window_and_segments(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    uint8_t data[900];
    int listener, conn;

    for (unsigned i = 0; i < sizeof data; ++i)
        data[i] = (uint8_t)i;
    conn = accept_one(ops, &listener, &pcb);
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_data(pcb, data, sizeof data));
    CHECK_EQ_INT(3, (int)g_log.recvs);                       /* 400 + 400 + 100: one call per pbuf of the chain */
    CHECK_EQ_INT(900, (int)g_log.recv_bytes);
    CHECK(memcmp(g_log.recv_data, data, sizeof data) == 0);
    CHECK_EQ_INT(900, (int)fake_lwip.tcp_recved_total);      /* window reopened by the whole length */
    CHECK_EQ_INT(conn, g_log.last_conn);
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);
}

static void test_peer_close_reports_zero_length(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    int listener, conn;

    conn = accept_one(ops, &listener, &pcb);
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_fin(pcb));
    CHECK_EQ_INT(1, (int)g_log.zero_recvs);
    CHECK_EQ_INT(conn, g_log.last_conn);
    CHECK_EQ_INT(0, ops->tcp_close(ops->ctx, conn));         /* the application closes its side */
    CHECK_EQ_INT(1, (int)fake_lwip.tcp_closes);
    (void)listener;
}

static void test_refused_connection(void)
{
    const struct net_stack_ops *ops = start();
    int listener = ops->tcp_new(ops->ctx);

    CHECK_EQ_INT(0, ops->tcp_bind_listen(ops->ctx, listener, LISTEN_PORT));
    g_log.accept_answer = 1;
    CHECK(fake_lwip_tcp_incoming_connection(LISTEN_PORT, PEER_IP, PEER_PORT, NULL) == NULL);
    CHECK_EQ_INT(1, (int)g_log.accepts);
    CHECK_EQ_INT(1, (int)fake_lwip.tcp_accept_refusals);
    CHECK_EQ_INT(1, (int)fake_lwip.tcp_aborts);
    CHECK_EQ_INT(0, (int)g_log.errs);                        /* a refusal is not an error event */
    CHECK_EQ_INT(1, fake_lwip.live_tcp_pcbs);                /* only the listener is left */
    g_log.accept_answer = 0;
    CHECK(fake_lwip_tcp_incoming_connection(LISTEN_PORT, PEER_IP, PEER_PORT, NULL) != NULL);
    CHECK_EQ_INT(2, (int)g_log.accepts);
}

static void test_refusal_after_consumer_closed_it(void)
{
    const struct net_stack_ops *ops = start();
    int listener = ops->tcp_new(ops->ctx);

    CHECK_EQ_INT(0, ops->tcp_bind_listen(ops->ctx, listener, LISTEN_PORT));
    g_log.accept_answer = 1;
    CHECK(fake_lwip_tcp_incoming_connection(LISTEN_PORT, PEER_IP, PEER_PORT, NULL) == NULL);
    CHECK_EQ_INT(0, ops->tcp_close(ops->ctx, g_log.accept_conn));   /* already released: counts as closed */
}

static void test_close_detaches_callbacks(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    uint8_t d[10] = { 0 };
    int listener, conn;

    conn = accept_one(ops, &listener, &pcb);
    CHECK_EQ_INT(0, ops->tcp_close(ops->ctx, conn));
    CHECK(pcb->closed);
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_data(pcb, d, sizeof d));    /* lwIP still delivers while the handshake runs */
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_acked(pcb, 5));
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_poll(pcb));
    CHECK_EQ_INT(0, (int)g_log.recvs);
    CHECK_EQ_INT(0, (int)g_log.sents);
    CHECK_EQ_INT(0, (int)g_log.polls);
    CHECK_EQ_INT(10, (int)fake_lwip.tcp_recved_total);             /* but its window is still opened and the pbuf freed */
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);
    fake_lwip_tcp_free_closed(pcb);
    CHECK_EQ_INT(0, ops->tcp_close(ops->ctx, conn));               /* a second close is harmless */
}

/* No memory for the FIN: the caller is done with the connection at once, and the poll timer tries again until lwIP takes it. */
static void test_close_without_memory_is_retried(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    int listener, conn;
    const uint8_t d[3] = { 1, 2, 3 };

    conn = accept_one(ops, &listener, &pcb);
    fake_lwip.tcp_close_error = ERR_MEM;
    CHECK_EQ_INT(0, ops->tcp_close(ops->ctx, conn));
    CHECK(!pcb->closed);
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_data(pcb, d, sizeof d));    /* thrown away, the window still opens */
    CHECK_EQ_INT(0, (int)g_log.recv_bytes);
    CHECK_EQ_INT(3, (int)fake_lwip.tcp_recved_total);
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);
    CHECK_EQ_INT(-1, ops->tcp_write(ops->ctx, conn, d, sizeof d)); /* gone for the application */
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_poll(pcb));                 /* still no memory: stays, no abort from a poll callback */
    CHECK(!pcb->closed);
    CHECK_EQ_INT(0, (int)fake_lwip.tcp_aborts);
    CHECK(ops->tcp_new(ops->ctx) != conn);                         /* the handle is not given out meanwhile */
    fake_lwip.tcp_close_error = 0;
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_poll(pcb));
    CHECK(pcb->closed);
    CHECK_EQ_INT(0, (int)g_log.polls);
    CHECK_EQ_INT(conn, ops->tcp_new(ops->ctx));                    /* free again */
}

static void test_reset_while_closing_frees_the_slot(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    int listener, conn;

    conn = accept_one(ops, &listener, &pcb);
    fake_lwip.tcp_close_error = ERR_MEM;
    CHECK_EQ_INT(0, ops->tcp_close(ops->ctx, conn));
    fake_lwip_tcp_reset(pcb, -9);
    CHECK_EQ_INT(0, (int)g_log.errs);                              /* the application already let go */
    CHECK_EQ_INT(conn, ops->tcp_new(ops->ctx));
}

/* The pcb dies inside its own callback: lwIP must hear ERR_ABRT, or it goes on using the freed pcb. */
static void test_reset_inside_a_callback_of_the_same_pcb(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    uint8_t d[4] = { 0 };
    int listener;

    accept_one(ops, &listener, &pcb);
    CHECK(!port_lwip_tcp_busy());
    CHECK(!ops->busy(ops->ctx));
    g_log.nested_pcb = pcb;
    g_log.action = ACTION_NESTED_RESET;
    CHECK_EQ_INT(ERR_ABRT, (int)fake_lwip_tcp_data(pcb, d, sizeof d));
    CHECK(g_log.busy_inside);
    CHECK(g_log.busy_in_err);                                      /* a consumer in the error event must not poll either */
    CHECK_EQ_INT(1, (int)g_log.errs);
    CHECK(!port_lwip_tcp_busy());
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);
}

static void test_reset_reports_error_and_frees_handle(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    int listener, conn;

    conn = accept_one(ops, &listener, &pcb);
    fake_lwip_tcp_reset(pcb, -9);
    CHECK_EQ_INT(1, (int)g_log.errs);
    CHECK_EQ_INT(conn, g_log.last_conn);
    CHECK_EQ_INT(-9, g_log.last_err);
    CHECK_EQ_INT(0, ops->tcp_close(ops->ctx, conn));               /* nothing left to close, no crash */
    CHECK_EQ_INT(-1, ops->tcp_write(ops->ctx, conn, (const uint8_t *)"x", 1));
    CHECK_EQ_INT(0, (int)ops->tcp_send_space(ops->ctx, conn));
    CHECK_EQ_INT(conn, ops->tcp_new(ops->ctx));                    /* lowest free handle is reused */
}

static void test_abort(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    int listener, conn;

    conn = accept_one(ops, &listener, &pcb);
    ops->tcp_abort(ops->ctx, conn);
    CHECK_EQ_INT(1, (int)fake_lwip.tcp_aborts);
    CHECK_EQ_INT(0, (int)g_log.errs);                              /* the caller asked for it: no error event */
    CHECK_EQ_INT(1, fake_lwip.live_tcp_pcbs);
    ops->tcp_abort(ops->ctx, conn);                                /* repeat: ignored */
    CHECK_EQ_INT(1, (int)fake_lwip.tcp_aborts);
}

static void test_close_inside_recv_callback(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    uint8_t d[900] = { 0 };
    int listener;

    accept_one(ops, &listener, &pcb);
    g_log.action = ACTION_CLOSE;
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_data(pcb, d, sizeof d));
    CHECK_EQ_INT(1, (int)g_log.recvs);                             /* the rest of the chain is not delivered after the close */
    CHECK_EQ_INT(900, (int)fake_lwip.tcp_recved_total);
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);
}

/* A consumer that runs the network from inside a callback (telnet_yield, a DNS wait) can see a second callback nested in the
 * first. If the inner one aborts the outer connection, the outer callback must still return ERR_ABRT: lwIP 1.2 frees the pcb in
 * tcp_abort and must not touch it again. */
static void test_nested_callback_abort_of_the_outer_pcb(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *outer, *inner;
    uint8_t d[4] = { 0 };
    int listener;

    accept_one(ops, &listener, &outer);
    inner = fake_lwip_tcp_incoming_connection(LISTEN_PORT, PEER_IP, PEER_PORT + 1, NULL);
    CHECK(inner != NULL);
    g_log.nested_pcb = inner;
    g_log.action = ACTION_NESTED;
    CHECK_EQ_INT(ERR_ABRT, (int)fake_lwip_tcp_data(outer, d, sizeof d));
    CHECK_EQ_INT(ERR_OK, g_log.nested_result);
    CHECK_EQ_INT(1, (int)fake_lwip.tcp_aborts);
    g_log.action = ACTION_NONE;
}

static void test_abort_inside_recv_callback_tells_lwip(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    uint8_t d[10] = { 0 };
    int listener;

    accept_one(ops, &listener, &pcb);
    g_log.action = ACTION_ABORT;
    CHECK_EQ_INT(ERR_ABRT, (int)fake_lwip_tcp_data(pcb, d, sizeof d));
    CHECK_EQ_INT(1, (int)fake_lwip.tcp_aborts);
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);
    g_log.action = ACTION_NONE;
}

static void test_write_output_sndbuf(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    uint8_t d[100];
    int listener, conn;

    memset(d, 0x5a, sizeof d);
    conn = accept_one(ops, &listener, &pcb);
    CHECK_EQ_INT(1024, (int)ops->tcp_send_space(ops->ctx, conn));
    CHECK_EQ_INT(0, ops->tcp_write(ops->ctx, conn, d, sizeof d));
    CHECK_EQ_INT(1, fake_lwip.last_write_copy);                    /* every write copies */
    CHECK_EQ_INT(100, (int)fake_lwip.tcp_written);
    CHECK_EQ_INT(924, (int)ops->tcp_send_space(ops->ctx, conn));
    ops->tcp_output(ops->ctx, conn);
    CHECK_EQ_INT(1, (int)fake_lwip.tcp_outputs);
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_acked(pcb, 100));
    CHECK_EQ_INT(100, (int)g_log.acked);
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_poll(pcb));
    CHECK_EQ_INT(1, (int)g_log.polls);
    fake_lwip.tcp_write_error = ERR_MEM;
    CHECK_EQ_INT(ERR_MEM, ops->tcp_write(ops->ctx, conn, d, sizeof d));
    CHECK(ops->tcp_write(ops->ctx, listener, d, sizeof d) != 0);   /* a listener carries no data */
    CHECK_EQ_INT(0, (int)ops->tcp_send_space(ops->ctx, listener));
    CHECK_EQ_INT(-1, ops->tcp_write(ops->ctx, 99, d, sizeof d));
}

static void test_connect(void)
{
    const struct net_stack_ops *ops = start();
    const uint8_t ip[4] = { 91, 198, 22, 70 };
    int c = ops->tcp_new(ops->ctx);
    struct tcp_pcb *pcb = fake_lwip.tcp_head;

    CHECK(c >= 0);
    CHECK_EQ_INT(0, ops->tcp_connect(ops->ctx, c, ip, 80));
    CHECK_EQ_INT(80, pcb->remote_port);
    CHECK(memcmp(&pcb->remote_ip.addr, ip, 4) == 0);               /* wire order */
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_established(pcb, ERR_OK));
    CHECK_EQ_INT(1, (int)g_log.connecteds);
    CHECK_EQ_INT(c, g_log.last_conn);
    CHECK_EQ_INT(0, g_log.last_connected_err);
    fake_lwip.tcp_connect_error = ERR_MEM;
    CHECK_EQ_INT(ERR_MEM, ops->tcp_connect(ops->ctx, c, ip, 80));
    CHECK_EQ_INT(0, ops->tcp_close(ops->ctx, c));
}

static void test_connect_failure_reaches_error_event(void)
{
    const struct net_stack_ops *ops = start();
    const uint8_t ip[4] = { 10, 0, 0, 9 };
    int c = ops->tcp_new(ops->ctx);
    struct tcp_pcb *pcb = fake_lwip.tcp_head;

    CHECK_EQ_INT(0, ops->tcp_connect(ops->ctx, c, ip, 80));
    fake_lwip_tcp_reset(pcb, -13);                                 /* connection refused / timeout */
    CHECK_EQ_INT(1, (int)g_log.errs);
    CHECK_EQ_INT(c, g_log.last_conn);
    CHECK_EQ_INT(0, fake_lwip.live_tcp_pcbs);
}

static void test_setup_failures(void)
{
    const struct net_stack_ops *ops = start();
    int c;

    fake_lwip.tcp_new_fails = 1;
    CHECK_EQ_INT(-1, ops->tcp_new(ops->ctx));
    fake_lwip.tcp_new_fails = 0;
    c = ops->tcp_new(ops->ctx);
    fake_lwip.tcp_bind_error = ERR_USE;
    CHECK_EQ_INT(ERR_USE, ops->tcp_bind_listen(ops->ctx, c, 80));
    fake_lwip.tcp_bind_error = 0;
    fake_lwip.tcp_listen_fails = 1;
    CHECK(ops->tcp_bind_listen(ops->ctx, c, 80) != 0);
    fake_lwip.tcp_listen_fails = 0;
    CHECK_EQ_INT(0, ops->tcp_bind_listen(ops->ctx, c, 80));        /* the pcb survived both failures */
    CHECK(ops->tcp_bind_listen(ops->ctx, c, 81) != 0);             /* already a listener */
    ops->tcp_abort(ops->ctx, c);
    CHECK_EQ_INT(0, fake_lwip.live_tcp_pcbs);
}

static void test_slots_run_out_and_return(void)
{
    const struct net_stack_ops *ops = start();
    int h[SLOTS + 1];

    for (int i = 0; i < SLOTS; ++i) {
        h[i] = ops->tcp_new(ops->ctx);
        CHECK(h[i] >= 0);
    }
    CHECK_EQ_INT(-1, ops->tcp_new(ops->ctx));
    CHECK_EQ_INT(0, ops->tcp_close(ops->ctx, h[3]));
    CHECK_EQ_INT(h[3], ops->tcp_new(ops->ctx));
}

static void test_accept_without_free_slot_refuses(void)
{
    const struct net_stack_ops *ops = start();
    int listener = ops->tcp_new(ops->ctx);
    err_t result = ERR_OK;

    CHECK_EQ_INT(0, ops->tcp_bind_listen(ops->ctx, listener, LISTEN_PORT));
    for (int i = 0; i < SLOTS - 1; ++i)
        CHECK(ops->tcp_new(ops->ctx) >= 0);
    CHECK(fake_lwip_tcp_incoming_connection(LISTEN_PORT, PEER_IP, PEER_PORT, &result) == NULL);
    CHECK(result != ERR_OK);
    CHECK_EQ_INT(0, (int)g_log.accepts);                           /* the application never saw it */
}

static void test_no_events_installed(void)
{
    const struct net_stack_ops *ops = start();
    struct tcp_pcb *pcb;
    int listener;
    uint8_t d[4] = { 0 };

    accept_one(ops, &listener, &pcb);
    ops->tcp_set_events(ops->ctx, NULL);
    CHECK_EQ_INT(0, (int)fake_lwip_tcp_data(pcb, d, sizeof d));    /* dropped, window still opened */
    CHECK_EQ_INT(4, (int)fake_lwip.tcp_recved_total);
    CHECK(fake_lwip_tcp_incoming_connection(LISTEN_PORT, PEER_IP, PEER_PORT, NULL) == NULL);
}

int main(void)
{
    RUN(test_listen_accept);
    RUN(test_receive_window_and_segments);
    RUN(test_peer_close_reports_zero_length);
    RUN(test_refused_connection);
    RUN(test_refusal_after_consumer_closed_it);
    RUN(test_close_detaches_callbacks);
    RUN(test_close_without_memory_is_retried);
    RUN(test_reset_while_closing_frees_the_slot);
    RUN(test_reset_inside_a_callback_of_the_same_pcb);
    RUN(test_reset_reports_error_and_frees_handle);
    RUN(test_abort);
    RUN(test_close_inside_recv_callback);
    RUN(test_abort_inside_recv_callback_tells_lwip);
    RUN(test_nested_callback_abort_of_the_outer_pcb);
    RUN(test_write_output_sndbuf);
    RUN(test_connect);
    RUN(test_connect_failure_reaches_error_event);
    RUN(test_setup_failures);
    RUN(test_slots_run_out_and_return);
    RUN(test_accept_without_free_slot_refuses);
    RUN(test_no_events_installed);
    return test_report("port_lwip_tcp");
}
