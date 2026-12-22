/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "net/telnet.h"
#include "test.h"

struct fake {
    uint8_t sent[2048];
    size_t sent_len;
    int closes;
    bool close_ok;
    int attach, detach;
    uint8_t level;
    char log[256][96];
    int log_count;
    size_t sndbuf;
    int yields;
    int yields_allowed;
    struct telnet_session *drain;
};

static int fk_tcp_new(void *ctx) { (void)ctx; return 1; }
static int fk_tcp_bind_listen(void *ctx, uint16_t port) { (void)ctx; (void)port; return 0; }
static int fk_tcp_write(void *ctx, int pcb, const uint8_t *data, size_t len)
{
    struct fake *f = ctx; (void)pcb;
    memcpy(f->sent + f->sent_len, data, len);
    f->sent_len += len;
    return 0;
}
static void fk_tcp_output(void *ctx, int pcb) { (void)ctx; (void)pcb; }
static size_t fk_sndbuf(void *ctx, int pcb) { (void)pcb; return ((struct fake *)ctx)->sndbuf; }
static int fk_tcp_close(void *ctx, int pcb) { struct fake *f = ctx; (void)pcb; f->closes++; return f->close_ok ? 0 : 1; }
static void fk_tcp_abort(void *ctx, int pcb) { (void)ctx; (void)pcb; }
static void fk_log(void *ctx, const char *line)
{
    struct fake *f = ctx;
    if (f->log_count < 256) snprintf(f->log[f->log_count++], 96, "%s", line);
}
static uint8_t fk_level(void *ctx) { return ((struct fake *)ctx)->level; }
static void fk_attach(void *ctx) { ((struct fake *)ctx)->attach++; }
static void fk_detach(void *ctx) { ((struct fake *)ctx)->detach++; }

static bool fk_yield(void *ctx)
{
    struct fake *f = ctx;
    if (++f->yields > f->yields_allowed)
        return false;
    if (f->drain != NULL)
        (void)telnet_send_buffer(f->drain);
    return true;
}

static struct telnet_hal make_hal(struct fake *f)
{
    struct telnet_hal h = {0};
    h.ctx = f;
    h.tcp_new = fk_tcp_new;
    h.tcp_bind_listen = fk_tcp_bind_listen;
    h.tcp_write = fk_tcp_write;
    h.tcp_output = fk_tcp_output;
    h.tcp_close = fk_tcp_close;
    h.tcp_abort = fk_tcp_abort;
    h.print = fk_log;
    h.debug_level = fk_level;
    h.console_attach = fk_attach;
    h.console_detach = fk_detach;
    return h;
}

static void test_accept_sends_negotiation_no_password(void)
{
    struct fake f = {0};
    f.close_ok = true;
    struct telnet_hal hal = make_hal(&f);
    struct telnet_session t;
    telnet_init(&t, &hal, NULL);

    telnet_on_accept(&t, 7);
    telnet_send_buffer(&t);

    static const uint8_t expect[] = {0xff,0xfb,0x01, 0xff,0xfb,0x03, 0xff,0xfc,0x22};
    CHECK_EQ_INT(sizeof(expect), f.sent_len);
    CHECK(memcmp(f.sent, expect, sizeof(expect)) == 0);
    CHECK_EQ_INT(TELNET_LOGIN_NONE, t.login);
    CHECK_EQ_INT(1, f.attach);
}

static void test_second_connection_refused(void)
{
    struct fake f = {0};
    f.close_ok = true;
    struct telnet_hal hal = make_hal(&f);
    struct telnet_session t;
    telnet_init(&t, &hal, NULL);

    telnet_on_accept(&t, 1);
    int before_closes = f.closes;
    telnet_on_accept(&t, 2); /* second pcb while pcb 1 is active */
    CHECK_EQ_INT(before_closes, f.closes); /* refused via return status without calling tcp_close */
    CHECK_EQ_INT(1, t.pcb);
}

static void drain_password_bytes(struct telnet_session *t, const char *bytes, size_t n)
{
    telnet_on_recv(t, (const uint8_t *)bytes, n);
    telnet_periodic_10ms(t);
}

static void test_password_login_wrong_then_right(void)
{
    struct fake f = {0};
    f.close_ok = true;
    struct telnet_hal hal = make_hal(&f);
    struct telnet_session t;
    telnet_init(&t, &hal, "secret");

    telnet_on_accept(&t, 1);
    CHECK_EQ_INT(TELNET_LOGIN_AWAITING, t.login);
    CHECK_EQ_INT(0, f.attach);

    drain_password_bytes(&t, "wrong\r\n", 7);
    CHECK_EQ_INT(TELNET_LOGIN_AWAITING, t.login);
    CHECK_EQ_INT(0, f.attach);

    drain_password_bytes(&t, "secret\r\n", 8);
    CHECK_EQ_INT(TELNET_LOGIN_OK, t.login);
    CHECK_EQ_INT(1, f.attach);
}

static void test_password_backspace_edits_buffer(void)
{
    struct fake f = {0};
    f.close_ok = true;
    struct telnet_hal hal = make_hal(&f);
    struct telnet_session t;
    telnet_init(&t, &hal, "ab");

    telnet_on_accept(&t, 1);
    drain_password_bytes(&t, "ax", 2);   /* 'a','x' */
    drain_password_bytes(&t, "\b", 1);   /* erase 'x' */
    drain_password_bytes(&t, "b\r\n", 3);
    CHECK_EQ_INT(TELNET_LOGIN_OK, t.login);
}

static void test_iac_sb_absorbs_one_byte_during_password(void)
{
    /* Kept from v2.95: IAC (0xff) followed by 0xfa (SB) through 0xfe (DONT) absorbs exactly one
     * more byte with no real sub-negotiation parsing. A client re-announcing a terminal
     * capability (IAC SB <opt> ... in a full Telnet server this would end with IAC SE, but
     * only a single byte is skipped here) must not have that byte land in the password
     * buffer. */
    struct fake f = {0};
    f.close_ok = true;
    struct telnet_hal hal = make_hal(&f);
    struct telnet_session t;
    telnet_init(&t, &hal, "ab");

    telnet_on_accept(&t, 1);
    static const uint8_t garbage[] = {0xff, 0xfa, 'X'}; /* IAC SB <absorbed byte 'X'> */
    telnet_on_recv(&t, garbage, sizeof(garbage));
    telnet_periodic_10ms(&t);
    drain_password_bytes(&t, "ab\r\n", 4);
    CHECK_EQ_INT(TELNET_LOGIN_OK, t.login);
}

static void test_inactivity_timeout_closes_and_detaches(void)
{
    struct fake f = {0};
    f.close_ok = true;
    struct telnet_hal hal = make_hal(&f);
    struct telnet_session t;
    telnet_init(&t, &hal, NULL);

    telnet_on_accept(&t, 1);
    for (int i = 0; i < TELNET_INACTIVITY_TICKS; ++i)
        telnet_poll(&t);
    CHECK_EQ_INT(-1, t.pcb);
    CHECK_EQ_INT(1, f.detach);
}

static void test_rx_ring_drops_silently_when_full(void)
{
    struct fake f = {0};
    struct telnet_hal hal = make_hal(&f);
    struct telnet_session t;
    telnet_init(&t, &hal, "x"); /* keep login awaiting so periodic_10ms drains the ring */
    telnet_on_accept(&t, 1);

    uint8_t burst[64];
    memset(burst, 'Q', sizeof(burst));
    telnet_on_recv(&t, burst, sizeof(burst)); /* far more than TELNET_RX_RING capacity */
    /* must not crash or corrupt state; ring stays within its declared bounds */
    CHECK((t.rx_head < TELNET_RX_RING) && (t.rx_tail < TELNET_RX_RING));
}

/* The receive ring keeps 24 bytes (one slot stays free) in arrival order, also across its wrap. */
static void test_rx_ring_keeps_order_across_the_wrap(void)
{
    struct fake f = {0};
    struct telnet_hal hal = make_hal(&f);
    struct telnet_session t;
    telnet_init(&t, &hal, NULL);
    telnet_on_accept(&t, 1);

    uint8_t data[40];
    for (size_t i = 0; i < sizeof data; ++i)
        data[i] = (uint8_t)('a' + i % 26);
    telnet_on_recv(&t, data, 20);
    for (int i = 0; i < 20; ++i)
        CHECK_EQ_INT(data[i], telnet_console_getchar(&t));
    telnet_on_recv(&t, data, 30);   /* starts at index 20: wraps, and only 24 fit */
    for (int i = 0; i < TELNET_RX_RING - 1; ++i)
        CHECK_EQ_INT(data[i], telnet_console_getchar(&t));
    CHECK_EQ_INT(-1, telnet_console_getchar(&t));
}

/* Output longer than the send buffer leaves in order: every flush hands the whole queue to tcp_write from its start. */
static void test_output_leaves_in_order_over_several_flushes(void)
{
    struct fake f = {0};
    struct telnet_hal hal = make_hal(&f);
    struct telnet_session t;
    telnet_init(&t, &hal, NULL);
    telnet_on_accept(&t, 1);
    telnet_send_buffer(&t);              /* the negotiation */
    const size_t negotiation = f.sent_len;

    for (size_t i = 0; i < 1500; ++i) {
        telnet_putchar(&t, (uint8_t)(i % 251));
        if (i % 97 == 0)
            telnet_periodic_10ms(&t);
    }
    telnet_send_buffer(&t);
    CHECK_EQ_INT(1500, (int)(f.sent_len - negotiation));
    bool same = true;
    for (size_t i = 0; i < 1500; ++i)
        same = same && f.sent[negotiation + i] == (uint8_t)(i % 251);
    CHECK(same);
    CHECK_EQ_INT(0, t.tx_len);
}

/* A flush sends no more than the TCP send buffer takes; the rest goes on the next
 * acknowledgment, in order. With no room nothing is sent and the queue stays. */
static void test_flush_is_limited_by_the_tcp_send_buffer(void)
{
    struct fake f = {0};
    struct telnet_hal hal = make_hal(&f);
    hal.tcp_sndbuf = fk_sndbuf;
    f.sndbuf = 2048;
    struct telnet_session t;
    telnet_init(&t, &hal, NULL);
    telnet_on_accept(&t, 1);
    telnet_periodic_10ms(&t);
    telnet_periodic_10ms(&t);            /* the negotiation */
    telnet_on_sent(&t, f.sent_len);
    CHECK_EQ_INT(0, t.flush_cooldown);
    const size_t negotiation = f.sent_len;

    f.sndbuf = 50;
    for (int i = 0; i < 120; ++i)
        telnet_putchar(&t, (uint8_t)('a' + i % 26));
    telnet_periodic_10ms(&t);
    CHECK_EQ_INT(0, (int)(f.sent_len - negotiation));
    telnet_periodic_10ms(&t);
    CHECK_EQ_INT(50, (int)(f.sent_len - negotiation));
    CHECK_EQ_INT(70, t.tx_len);
    CHECK_EQ_INT(TELNET_FLUSH_COOLDOWN_TICKS, t.flush_cooldown);
    CHECK_EQ_INT(0, t.flush_countdown);
    telnet_on_sent(&t, 50);
    CHECK_EQ_INT(100, (int)(f.sent_len - negotiation));
    CHECK_EQ_INT(20, t.tx_len);
    telnet_on_sent(&t, 50);
    CHECK_EQ_INT(120, (int)(f.sent_len - negotiation));
    CHECK_EQ_INT(0, t.tx_len);
    bool same = true;
    for (int i = 0; i < 120; ++i)
        same = same && f.sent[negotiation + (size_t)i] == (uint8_t)('a' + i % 26);
    CHECK(same);
    telnet_on_sent(&t, 20);
    CHECK_EQ_INT(0, t.flush_cooldown);

    f.sndbuf = 0;
    telnet_putchar(&t, 'x');
    telnet_putchar(&t, 'y');
    telnet_periodic_10ms(&t);
    telnet_periodic_10ms(&t);
    CHECK_EQ_INT(120, (int)(f.sent_len - negotiation));
    CHECK_EQ_INT(2, t.tx_len);
    CHECK_EQ_INT(0, t.flush_countdown);
    CHECK_EQ_INT(0, t.flush_cooldown);
    f.sndbuf = 1;
    telnet_on_sent(&t, 0);
    CHECK_EQ_INT(121, (int)(f.sent_len - negotiation));
    CHECK_EQ_INT('x', f.sent[f.sent_len - 1]);
    CHECK_EQ_INT(1, t.tx_len);
    CHECK_EQ_INT('y', t.tx_buf[0]);
}

/* The room the console's trace lines are measured against: the free part of the send queue, no limit without a session. */
/* A full queue waits for the network, except where the network cannot run (inside a TCP callback): then it is flushed at once. */
static void test_a_full_queue_waits_only_while_the_network_runs(void)
{
    struct fake f = {0};
    struct telnet_hal hal = make_hal(&f);
    struct telnet_session t;
    hal.yield = fk_yield;
    telnet_init(&t, &hal, NULL);
    telnet_on_accept(&t, 1);
    telnet_send_buffer(&t);
    for (int i = 0; i < TELNET_TX_RING; ++i)
        CHECK_EQ_INT('a', telnet_putchar(&t, 'a'));
    CHECK_EQ_INT(0, f.yields);

    CHECK_EQ_INT('b', telnet_putchar(&t, 'b'));     /* refused: one question, no spinning */
    CHECK_EQ_INT(1, f.yields);
    CHECK_EQ_INT(1, t.tx_len);

    while (t.tx_len < TELNET_TX_RING)
        telnet_putchar(&t, 'c');
    f.yields = 0;
    f.yields_allowed = 5;
    f.drain = &t;
    telnet_putchar(&t, 'd');                        /* the first turn of the network empties the queue */
    CHECK_EQ_INT(1, f.yields);
    CHECK_EQ_INT(1, t.tx_len);
}

static void test_tx_room_is_the_free_send_queue(void)
{
    struct fake f = {0};
    struct telnet_hal hal = make_hal(&f);
    hal.tcp_sndbuf = fk_sndbuf;
    f.sndbuf = 0;                        /* nothing leaves: the queue only fills */
    struct telnet_session t;
    telnet_init(&t, &hal, NULL);
    CHECK(telnet_tx_room(&t) == SIZE_MAX);
    telnet_on_accept(&t, 1);
    const size_t start = telnet_tx_room(&t);
    CHECK_EQ_INT(TELNET_TX_RING - t.tx_len, (int)start);
    telnet_putchar(&t, 'x');
    CHECK_EQ_INT((int)start - 1, (int)telnet_tx_room(&t));
    while (t.tx_len < TELNET_TX_RING)
        t.tx_buf[t.tx_len++] = 'y';
    CHECK_EQ_INT(0, (int)telnet_tx_room(&t));
}

static void test_console_getchar_blocked_while_awaiting_password(void)
{
    struct fake f = {0};
    struct telnet_hal hal = make_hal(&f);
    struct telnet_session t;
    telnet_init(&t, &hal, "x");
    telnet_on_accept(&t, 1);
    uint8_t byte = 'z';
    telnet_on_recv(&t, &byte, 1);
    CHECK_EQ_INT(-1, telnet_console_getchar(&t)); /* consumed by the login parser instead */
}

static bool printed(const struct fake *f, const char *text)
{
    for (int i = 0; i < f->log_count; ++i)
        if (strcmp(f->log[i], text) == 0)
            return true;
    return false;
}

static void test_console_text_is_the_firmwares(void)
{
    struct fake f = {0};
    f.close_ok = true;
    struct telnet_hal hal = make_hal(&f);
    struct telnet_session t;
    telnet_init(&t, &hal, NULL);

    CHECK(telnet_listen(&t, 23));
    CHECK(printed(&f, "telnet: listening on port 23\n"));
    telnet_on_accept(&t, 7);
    CHECK(printed(&f, "telnet: session opened\n"));
    telnet_on_accept(&t, 8);
    CHECK(printed(&f, "telnet: a session is already open, new connection refused\n"));
    telnet_on_sent(&t, 5);
    CHECK(!printed(&f, "telnet: 5 bytes acknowledged, 9 bytes still queued\n"));   /* level 0 */
    f.level = 1;
    telnet_on_sent(&t, 5);
    CHECK(printed(&f, "telnet: 5 bytes acknowledged, 0 bytes still queued\n") || printed(&f, "telnet: 5 bytes acknowledged, 9 bytes still queued\n"));
    telnet_on_recv(&t, NULL, 0);
    CHECK(printed(&f, "telnet: closed by the client\n"));
    telnet_poll(&t);
    CHECK(printed(&f, "telnet: closing the session\n"));
    CHECK(printed(&f, "telnet: session closed\n"));
    telnet_on_accept(&t, 9);
    telnet_on_err(&t, -13);
    CHECK(printed(&f, "telnet: connection error -13\n"));
}

int main(void)
{
    RUN(test_console_text_is_the_firmwares);
    RUN(test_accept_sends_negotiation_no_password);
    RUN(test_second_connection_refused);
    RUN(test_password_login_wrong_then_right);
    RUN(test_password_backspace_edits_buffer);
    RUN(test_iac_sb_absorbs_one_byte_during_password);
    RUN(test_inactivity_timeout_closes_and_detaches);
    RUN(test_rx_ring_drops_silently_when_full);
    RUN(test_rx_ring_keeps_order_across_the_wrap);
    RUN(test_output_leaves_in_order_over_several_flushes);
    RUN(test_tx_room_is_the_free_send_queue);
    RUN(test_a_full_queue_waits_only_while_the_network_runs);
    RUN(test_flush_is_limited_by_the_tcp_send_buffer);
    RUN(test_console_getchar_blocked_while_awaiting_password);
    return test_report("telnet");
}
