/* SPDX-License-Identifier: GPL-3.0-or-later */
/* radioctrl core tests. Framing and dispatch behaviour. */
#include <stdbool.h>
#include <string.h>

#include "radio/radioctrl.h"
#include "test.h"

struct fake {
    bool net_up;
    uint8_t call;
    bool sock_open[2];
    bool open_fail;
    bool send_fail;
    int sends;
    enum radioctrl_sock last_sock;
    uint8_t last_ip[4];
    uint16_t last_port;
    uint8_t last[600];
    size_t last_len;
    bool pin[RC_PIN_COUNT];
    int writes[RC_PIN_COUNT];
    uint8_t com_data[3][64];
    size_t com_len[3];
    uint8_t radio_tx[64];
    size_t radio_tx_len;
    int radio_tx_begin, radio_tx_end;
    uint8_t keyer_msg[32];
    size_t keyer_len;
    uint8_t timed[8];
    int timed_count;
    bool timed_b;
    uint8_t fsk[16];
    int fsk_n;
    int mute_seq_calls;
    bool speaker;
    int speaker_calls;
    char info[4][32];
    int info_n;
    int disconnects;
    char resolve_name[40];
    bool resolved;
    uint8_t resolved_ip[4];
    uint32_t reset_delay;
    uint8_t reset_reason;
    int ptt_calls;
    bool ptt_on;
    int ext_send, ext_reset;
    char order[8];
    int order_n;
    bool seq_pending;
    uint8_t seq[RADIOCTRL_MUTE_PATTERN_LEN];
    int configure_outputs;
    uint16_t led;
    char logs[16][96];
    int log_n;
};

static bool f_net(void *c) { return ((struct fake *)c)->net_up; }
static uint8_t f_call(void *c) { return ((struct fake *)c)->call; }
static bool f_open(void *c, enum radioctrl_sock s, uint16_t port)
{
    struct fake *f = c;
    (void)port;
    if (f->open_fail)
        return false;
    f->sock_open[s] = true;
    return true;
}
static bool f_send(void *c, enum radioctrl_sock s, const uint8_t ip[4], uint16_t port, const uint8_t *d,
                   size_t n)
{
    struct fake *f = c;
    if (f->send_fail)
        return false;
    f->sends++;
    f->last_sock = s;
    memcpy(f->last_ip, ip, 4);
    f->last_port = port;
    memcpy(f->last, d, n);
    f->last_len = n;
    return true;
}
static void f_gw(void *c, enum radioctrl_pin p, bool l)
{
    struct fake *f = c;
    f->pin[p] = l;
    f->writes[p]++;
}
static bool f_gr(void *c, enum radioctrl_pin p) { return ((struct fake *)c)->pin[p]; }
static void f_com(void *c, enum radioctrl_com com, const uint8_t *d, size_t n)
{
    struct fake *f = c;
    memcpy(f->com_data[com - 1], d, n);
    f->com_len[com - 1] = n;
}
static void f_rtb(void *c) { ((struct fake *)c)->radio_tx_begin++; }
static void f_rtbyte(void *c, uint8_t b)
{
    struct fake *f = c;
    f->radio_tx[f->radio_tx_len++] = b;
}
static void f_rte(void *c) { ((struct fake *)c)->radio_tx_end++; }
static void f_keyer(void *c, const uint8_t *m, size_t n)
{
    struct fake *f = c;
    memcpy(f->keyer_msg, m, n);
    f->keyer_len = n;
}
static void f_timed(void *c, const uint8_t ev[8], bool b)
{
    struct fake *f = c;
    memcpy(f->timed, ev, 8);
    f->timed_b = b;
    f->timed_count++;
}
static void f_fsk(void *c, uint8_t v)
{
    struct fake *f = c;
    f->fsk[f->fsk_n++] = v;
}
static void f_mseq(void *c, const uint8_t *d, size_t n)
{
    (void)d;
    (void)n;
    ((struct fake *)c)->mute_seq_calls++;
}
static void f_spk(void *c, bool m)
{
    struct fake *f = c;
    f->speaker = m;
    f->speaker_calls++;
}
static void f_info(void *c, const char *t)
{
    struct fake *f = c;
    strcpy(f->info[f->info_n++], t);
}
static void f_disc(void *c) { ((struct fake *)c)->disconnects++; }
static void f_resolve(void *c, const char *n) { strcpy(((struct fake *)c)->resolve_name, n); }
static bool f_resres(void *c, uint8_t ip[4])
{
    struct fake *f = c;
    if (f->resolved)
        memcpy(ip, f->resolved_ip, 4);
    return f->resolved;
}
static void f_reset(void *c, uint32_t d, uint8_t r)
{
    struct fake *f = c;
    f->reset_delay = d;
    f->reset_reason = r;
}
static void f_ptt(void *c, bool on, bool k)
{
    struct fake *f = c;
    (void)k;
    f->ptt_calls++;
    f->ptt_on = on;
}
static bool f_seqtake(void *c, const uint8_t **d, size_t *n)
{
    struct fake *f = c;
    if (!f->seq_pending)
        return false;
    f->seq_pending = false;
    *d = f->seq;
    *n = sizeof f->seq;
    return true;
}
static void f_extsend(void *c) { ((struct fake *)c)->ext_send++; }
static void f_extreset(void *c)
{
    struct fake *f = c;
    f->ext_reset++;
    f->order[f->order_n++] = 'r';
}
static void f_extqueue(void *c)
{
    struct fake *f = c;
    f->order[f->order_n++] = 'q';
}
static void f_seqclear(void *c)
{
    struct fake *f = c;
    f->seq_pending = false;
    f->order[f->order_n++] = 'c';
}
static void f_cfgout(void *c) { ((struct fake *)c)->configure_outputs++; }
static void f_led(void *c, uint16_t p) { ((struct fake *)c)->led = p; }
static void f_log(void *c, uint8_t tag, const char *l)
{
    (void)tag;
    struct fake *f = c;
    if (f->log_n < 16)
        strncpy(f->logs[f->log_n++], l, 95);
}

static bool logged(const struct fake *f, const char *prefix)
{
    for (int i = 0; i < f->log_n; ++i)
        if (strncmp(f->logs[i], prefix, strlen(prefix)) == 0)
            return true;
    return false;
}

static void setup(struct radioctrl *rc, struct fake *f, bool control_panel, uint8_t mode)
{
    struct radioctrl_config cfg;
    struct radioctrl_hal h = {
        .ctx = f, .network_up = f_net, .call_state = f_call, .udp_open = f_open, .udp_send = f_send,
        .gpio_write = f_gw, .gpio_read = f_gr, .com_write = f_com, .radio_tx_begin = f_rtb,
        .radio_tx_byte = f_rtbyte, .radio_tx_end = f_rte, .keyer_ascii = f_keyer,
        .keyer_timed_event = f_timed, .fsk_push = f_fsk, .mute_sequence = f_mseq, .speaker_mute = f_spk,
        .sip_send_info = f_info, .sip_disconnect = f_disc, .resolve_name = f_resolve,
        .resolve_result = f_resres, .request_reset = f_reset, .ptt_set = f_ptt,
        .mute_sequence_take = f_seqtake, .send_ext_inputs = f_extsend, .reset_ext_inputs = f_extreset,
        .queue_ext_inputs = f_extqueue, .mute_sequence_clear = f_seqclear,
        .configure_outputs = f_cfgout, .status_led = f_led, .log = f_log,
    };

    memset(f, 0, sizeof *f);
    f->net_up = true;
    f->call = 2;
    h.ctx = f;
    memset(&cfg, 0, sizeof cfg);
    cfg.control_panel = control_panel;
    cfg.mode = mode;
    cfg.cmd_port = 13002;
    cfg.antenna_switch_port = 13003;
    cfg.debug_level = 3;
    radioctrl_init(rc, &cfg, &h);
    rc->opened = true;
    rc->switch_open = !control_panel;
    rc->peer_known = true;
    rc->peer_ip[0] = 10;
    rc->peer_ip[3] = 7;
    rc->tx_port = 13002;
}

static void test_send_framing(void)
{
    struct radioctrl rc;
    struct fake f;
    const uint8_t d[3] = {0x11, 0x22, 0x33};

    setup(&rc, &f, true, 1);
    CHECK(radioctrl_send(&rc, d, 3, RC_HDR_CAT, 0));
    CHECK_EQ_INT(6, f.last_len);
    CHECK(memcmp(f.last, "\x00\xfe\x11\x22\x33\xfd", 6) == 0);
    CHECK_EQ_INT(7, f.last_ip[3]);
    CHECK_EQ_INT(13002, f.last_port);

    CHECK(radioctrl_send(&rc, d, 3, RC_HDR_CAT_DOUBLE, 0));
    CHECK(f.last_len == 7 && memcmp(f.last, "\x00\xfe\xfe\x11\x22\x33\xfd", 7) == 0);

    CHECK(radioctrl_send(&rc, d, 3, RC_HDR_RAW, 0));
    CHECK(f.last_len == 4 && memcmp(f.last, "\x00\x11\x22\x33", 4) == 0);

    /* nonzero type: header kind is ignored, no FE/FD */
    CHECK(radioctrl_send(&rc, d, 3, RC_HDR_NONE, 5));
    CHECK(f.last_len == 4 && memcmp(f.last, "\x05\x11\x22\x33", 4) == 0);
    CHECK(radioctrl_send(&rc, d, 3, RC_HDR_CAT_DOUBLE, 7));
    CHECK(f.last_len == 4 && f.last[0] == 7);

    /* type 0 with an unknown header kind is refused */
    f.sends = 0;
    CHECK(!radioctrl_send(&rc, d, 3, RC_HDR_NONE, 0));
    CHECK_EQ_INT(0, f.sends);
    CHECK(logged(&f, "unknown header type 255, datagram not sent"));
}

static void test_send_padding(void)
{
    struct radioctrl rc;
    struct fake f;
    const uint8_t d[3] = {1, 2, 3};
    uint8_t buf[RADIOCTRL_RX_MAX];
    uint16_t n;

    setup(&rc, &f, true, 1);
    rc.cfg.min_data_size = 20;
    CHECK(radioctrl_send(&rc, d, 3, RC_HDR_CAT, 0)); /* message 6 bytes, pad 14 */
    CHECK_EQ_INT(20, f.last_len);
    CHECK(f.last[0] == 0xe0 && f.last[1] == 14);
    for (int i = 2; i < 14; ++i)
        CHECK_EQ_INT(0xff, f.last[i]);
    CHECK(memcmp(f.last + 14, "\x00\xfe\x01\x02\x03\xfd", 6) == 0);

    /* one byte short: padding is at least 2 */
    rc.cfg.min_data_size = 7;
    CHECK(radioctrl_send(&rc, d, 3, RC_HDR_CAT, 0));
    CHECK_EQ_INT(8, f.last_len);
    CHECK(f.last[0] == 0xe0 && f.last[1] == 2 && f.last[2] == 0x00);

    /* equal size: no padding */
    rc.cfg.min_data_size = 6;
    CHECK(radioctrl_send(&rc, d, 3, RC_HDR_CAT, 0));
    CHECK_EQ_INT(6, f.last_len);
    CHECK_EQ_INT(0, f.last[0]);

    /* the receiver strips what the sender added */
    rc.cfg.min_data_size = 20;
    CHECK(radioctrl_send(&rc, d, 3, RC_HDR_NONE, 4));
    n = (uint16_t)f.last_len;
    memcpy(buf, f.last, f.last_len);
    CHECK_EQ_INT(RC_DISPATCH_HANDLED, radioctrl_dispatch_msg(&rc, buf, &n));
    CHECK_EQ_INT(4, n);
}

static void test_send_guards(void)
{
    struct radioctrl rc;
    struct fake f;
    const uint8_t d[1] = {9};

    setup(&rc, &f, true, 1);
    f.call = 1;
    CHECK(!radioctrl_send(&rc, d, 1, RC_HDR_CAT, 0));
    CHECK_EQ_INT(0, f.sends);
    f.call = 2;
    f.net_up = false;
    CHECK(!radioctrl_send(&rc, d, 1, RC_HDR_CAT, 0));
    f.net_up = true;
    rc.peer_known = false;
    CHECK(!radioctrl_send(&rc, d, 1, RC_HDR_CAT, 0));
    CHECK(logged(&f, "radio control send failed: no peer address"));
    rc.peer_known = true;
    rc.opened = false;
    CHECK(!radioctrl_send(&rc, d, 1, RC_HDR_CAT, 0));
    CHECK(logged(&f, "radio control send failed: no UDP socket"));
    rc.opened = true;
    f.send_fail = true;
    for (int i = 0; i < 9; ++i)
        CHECK(!radioctrl_send(&rc, d, 1, RC_HDR_CAT, 0));
    f.send_fail = false;                                   /* one that works starts the count over */
    CHECK(radioctrl_send(&rc, d, 1, RC_HDR_CAT, 0));
    f.send_fail = true;
    for (int i = 0; i < 9; ++i)
        CHECK(!radioctrl_send(&rc, d, 1, RC_HDR_CAT, 0));
    CHECK_EQ_INT(0, f.reset_delay);
    CHECK(!radioctrl_send(&rc, d, 1, RC_HDR_CAT, 0));
    CHECK_EQ_INT(5000, f.reset_delay);
    CHECK_EQ_INT(7, f.reset_reason);
}

static void test_antenna_switch_tx(void)
{
    struct radioctrl rc;
    struct fake f;
    const uint8_t d[2] = {0xaa, 0xbb};
    const uint8_t src[4] = {192, 168, 1, 50};

    setup(&rc, &f, false, 1);
    CHECK(!radioctrl_switch_send(&rc, d, 2, RC_HDR_CAT)); /* no switch heard yet */
    radioctrl_switch_receive(&rc, (const uint8_t *)"x", 1, src, 4000);
    CHECK_EQ_INT(60, rc.switch_ttl);
    CHECK(logged(&f, "antenna switch connected from 192.168.1.50 port 4000"));
    CHECK(radioctrl_switch_send(&rc, d, 2, RC_HDR_CAT));
    CHECK(f.last_sock == RC_SOCK_SWITCH && f.last_len == 5);
    CHECK(memcmp(f.last, "\x65\xfe\xaa\xbb\xfd", 5) == 0);
    CHECK_EQ_INT(4000, f.last_port);
    CHECK_EQ_INT(50, f.last_ip[3]);
    CHECK(radioctrl_switch_send(&rc, d, 2, RC_HDR_CAT_DOUBLE));
    CHECK(f.last_len == 6 && memcmp(f.last, "\x65\xfe\xfe\xaa\xbb\xfd", 6) == 0);
    CHECK(radioctrl_switch_send(&rc, d, 2, RC_HDR_RAW));
    CHECK(f.last_len == 3 && memcmp(f.last, "\x65\xaa\xbb", 3) == 0);
    rc.cfg.control_panel = true;
    CHECK(!radioctrl_switch_send(&rc, d, 2, RC_HDR_CAT));
}

static void test_antenna_switch_rx(void)
{
    struct radioctrl rc;
    struct fake f;
    const uint8_t src[4] = {10, 0, 0, 9};
    const uint8_t pkt[4] = {'e', 1, 2, 3};

    setup(&rc, &f, false, 0);
    radioctrl_switch_receive(&rc, pkt, 4, src, 5000);
    CHECK(f.com_len[1] == 3 && memcmp(f.com_data[1], pkt + 1, 3) == 0); /* mode 0: COM2 */
    setup(&rc, &f, false, 1);
    radioctrl_switch_receive(&rc, pkt, 4, src, 5000);
    CHECK_EQ_INT(0, f.com_len[1]);
    CHECK(f.radio_tx_len == 3 && f.radio_tx[2] == 3);
    CHECK(f.radio_tx_begin == 1 && f.radio_tx_end == 1);
    rc.cfg.com2_function = 9;
    radioctrl_switch_receive(&rc, pkt, 4, src, 5000);
    CHECK_EQ_INT(3, f.com_len[1]);
    /* other first byte: only the connection state is refreshed */
    setup(&rc, &f, false, 0);
    radioctrl_switch_receive(&rc, (const uint8_t *)"zzz", 3, src, 5000);
    CHECK_EQ_INT(0, f.com_len[1]);
    CHECK_EQ_INT(60, rc.switch_ttl);
    /* another sender cannot take over a live switch; once that one went silent it can */
    const uint8_t other[4] = {10, 0, 0, 10};
    rc.switch_ttl = 1;
    radioctrl_switch_receive(&rc, pkt, 4, other, 6000);
    CHECK_EQ_INT(0, f.com_len[1]);
    CHECK(memcmp(rc.switch_ip, src, 4) == 0 && rc.switch_port == 5000);
    CHECK_EQ_INT(1, rc.switch_ttl);
    radioctrl_tick_1s(&rc);
    radioctrl_switch_receive(&rc, pkt, 4, other, 6000);
    CHECK_EQ_INT(3, f.com_len[1]);
    CHECK(memcmp(rc.switch_ip, other, 4) == 0);
}

static enum radioctrl_dispatch_result dispatch(struct radioctrl *rc, const uint8_t *m, uint16_t n)
{
    uint8_t buf[RADIOCTRL_RX_MAX];
    uint16_t len = n;

    memcpy(buf, m, n);
    return radioctrl_dispatch_msg(rc, buf, &len);
}

static void test_dispatch_outputs(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, false, 1);
    /* Out1, Out2, Out0: nonzero drives the pin low, zero high, 0xff leaves it alone */
    CHECK_EQ_INT(RC_DISPATCH_HANDLED, dispatch(&rc, (const uint8_t *)"\x01\x01\x00\xff", 4));
    CHECK(!f.pin[RC_PIN_OUT1]);
    CHECK(f.pin[RC_PIN_OUT2]);
    CHECK_EQ_INT(0, f.writes[RC_PIN_OUT0]);
    CHECK_EQ_INT(RC_DISPATCH_HANDLED, dispatch(&rc, (const uint8_t *)"\x01\x00\x01\x01", 4));
    CHECK(f.pin[RC_PIN_OUT1] && !f.pin[RC_PIN_OUT2] && !f.pin[RC_PIN_OUT0]);
    CHECK(logged(&f, "outputs: out1 0, out2 1, out0 1"));
    /* only outputs configured as I/O are driven */
    f.pin[RC_PIN_OUT1] = true;
    rc.cfg.out_mode[1] = RC_OUT_PTT;
    (void)dispatch(&rc, (const uint8_t *)"\x01\x01\xff\xff", 4);
    CHECK(f.pin[RC_PIN_OUT1]);
    /* short message: missing bytes mean "leave alone" */
    f.writes[RC_PIN_OUT2] = 0;
    (void)dispatch(&rc, (const uint8_t *)"\x01\x01", 2);
    CHECK_EQ_INT(0, f.writes[RC_PIN_OUT2]);
}

static void test_dispatch_types(void)
{
    struct radioctrl rc;
    struct fake f;
    uint8_t m[64];

    setup(&rc, &f, false, 1);
    CHECK_EQ_INT(RC_DISPATCH_NOT_CONTROL, dispatch(&rc, (const uint8_t *)"\x00\xfe\x01\xfd", 4));
    CHECK_EQ_INT(RC_DISPATCH_DROPPED, dispatch(&rc, (const uint8_t *)"", 0));
    CHECK_EQ_INT(RC_DISPATCH_HANDLED, dispatch(&rc, (const uint8_t *)"\x02" "Dummy", 6));
    CHECK(logged(&f, "keep-alive received"));
    CHECK_EQ_INT(RC_DISPATCH_UNKNOWN, dispatch(&rc, (const uint8_t *)"\x2a", 1));
    CHECK(logged(&f, "unknown control message type 42"));

    rc.cfg.com1_forward = true;
    (void)dispatch(&rc, (const uint8_t *)"\x03" "abc", 4);
    CHECK(f.com_len[0] == 3 && memcmp(f.com_data[0], "abc", 3) == 0);
    rc.cfg.com1_forward = false;
    (void)dispatch(&rc, (const uint8_t *)"\x03" "xyz", 4);
    CHECK_EQ_INT(3, f.com_len[0]);
    CHECK_EQ_INT(0, f.com_len[1]);
    rc.cfg.com2_function = 7;
    (void)dispatch(&rc, (const uint8_t *)"\x03" "xyz", 4);
    CHECK(f.com_len[1] == 3 && f.com_data[1][0] == 'x');
    rc.cfg.com2_function = 0;
    f.com_len[1] = 0;
    (void)dispatch(&rc, (const uint8_t *)"\x06" "q", 2);
    CHECK_EQ_INT(0, f.com_len[1]);
    rc.cfg.com2_function = 3;
    (void)dispatch(&rc, (const uint8_t *)"\x06" "q", 2);
    CHECK_EQ_INT(1, f.com_len[1]);

    (void)dispatch(&rc, (const uint8_t *)"\x04\x01", 2);
    CHECK(f.pin[RC_PIN_RTS0]);
    (void)dispatch(&rc, (const uint8_t *)"\x04\x00", 2);
    CHECK(!f.pin[RC_PIN_RTS0]);
    CHECK(logged(&f, "RTS0 set to 1"));

    memset(m, 0, sizeof m);
    m[0] = 5;
    memcpy(m + 1, "ABCDEFGH", 8);
    (void)dispatch(&rc, m, 9);
    CHECK(f.timed_count == 1 && !f.timed_b && memcmp(f.timed, "ABCDEFGH", 8) == 0);
    m[0] = 10;
    (void)dispatch(&rc, m, 9);
    CHECK(f.timed_count == 2 && f.timed_b);

    (void)dispatch(&rc, (const uint8_t *)"\x09\x01\x02\x1f", 4);
    CHECK(f.fsk_n == 3 && f.fsk[0] == 1 && f.fsk[2] == 0x1f);
    f.fsk_n = 0;
    (void)dispatch(&rc, (const uint8_t *)"\x09", 1);
    CHECK_EQ_INT(0, f.fsk_n);

    (void)dispatch(&rc, (const uint8_t *)"\x08" "CQ", 3);
    CHECK(f.keyer_len == 3 && f.keyer_msg[0] == 8);
    f.keyer_len = 0;
    rc.cfg.control_panel = true;
    (void)dispatch(&rc, (const uint8_t *)"\x08" "CQ", 3);
    CHECK_EQ_INT(0, f.keyer_len);
}

static void test_dispatch_mute(void)
{
    struct radioctrl rc;
    struct fake f;
    uint8_t m[1 + RADIOCTRL_MUTE_PATTERN_LEN];

    setup(&rc, &f, false, 1);
    memset(m, 0, sizeof m);
    m[0] = 7;
    m[1 + 7] = 3;
    m[1 + 8] = 1;
    m[1 + 13] = 1;
    m[1 + 28] = 1;
    m[1 + 33] = 1;
    CHECK(radioctrl_is_mute_on(m + 1, RADIOCTRL_MUTE_PATTERN_LEN));
    CHECK(!radioctrl_is_mute_off(m + 1, RADIOCTRL_MUTE_PATTERN_LEN));
    CHECK(!radioctrl_is_mute_on(m + 1, RADIOCTRL_MUTE_PATTERN_LEN - 1));
    (void)dispatch(&rc, m, sizeof m);
    CHECK(rc.mute_flag);
    CHECK_EQ_INT(1, f.mute_seq_calls);
    /* the off marker lacks bytes 8 and 28 */
    m[1 + 8] = 0;
    m[1 + 28] = 0;
    CHECK(radioctrl_is_mute_off(m + 1, RADIOCTRL_MUTE_PATTERN_LEN));
    (void)dispatch(&rc, m, sizeof m);
    CHECK(!rc.mute_flag);
    /* any other 47-byte sequence passes through without touching the flag */
    rc.mute_flag = true;
    m[1 + 40] = 9;
    (void)dispatch(&rc, m, sizeof m);
    CHECK(rc.mute_flag);
    CHECK_EQ_INT(3, f.mute_seq_calls);
    /* outside a call the message is ignored */
    f.call = 0;
    (void)dispatch(&rc, m, sizeof m);
    CHECK_EQ_INT(3, f.mute_seq_calls);
}

static void test_dispatch_padding_edge(void)
{
    struct radioctrl rc;
    struct fake f;
    uint8_t buf[RADIOCTRL_RX_MAX] = {0xe0, 4, 0xff, 0xff, 0x00, 0xfe, 0x55, 0xfd};
    uint16_t n = 8;

    setup(&rc, &f, false, 1);
    CHECK_EQ_INT(RC_DISPATCH_DROPPED, dispatch(&rc, (const uint8_t *)"\xe0\x09\xff", 3));
    CHECK_EQ_INT(RC_DISPATCH_DROPPED, dispatch(&rc, (const uint8_t *)"\xe0\x03\xff", 3));
    CHECK_EQ_INT(RC_DISPATCH_HANDLED, dispatch(&rc, (const uint8_t *)"\xe0\x03\xff\x02", 4));
    CHECK_EQ_INT(RC_DISPATCH_NOT_CONTROL, radioctrl_dispatch_msg(&rc, buf, &n));
    CHECK_EQ_INT(4, n);
    CHECK(memcmp(buf, "\x00\xfe\x55\xfd", 4) == 0);
}

static void test_receive(void)
{
    struct radioctrl rc;
    struct fake f;
    const uint8_t *cat = NULL;
    size_t cat_len = 0;
    uint8_t big[RADIOCTRL_RX_MAX + 1];

    setup(&rc, &f, false, 1);
    rc.tx_port = 1;
    CHECK_EQ_INT(RC_DISPATCH_NOT_CONTROL,
                 radioctrl_receive(&rc, (const uint8_t *)"\x00\xfe\x41\xfd", 4, 20000, &cat, &cat_len));
    CHECK_EQ_INT(20000, rc.tx_port);
    CHECK(logged(&f, "peer UDP port now 20000"));
    CHECK_EQ_INT(45, rc.rx_alive);
    CHECK(cat_len == 4 && cat[2] == 0x41);
    rc.rx_alive = 0;
    memset(big, 0, sizeof big);
    CHECK_EQ_INT(RC_DISPATCH_DROPPED, radioctrl_receive(&rc, big, sizeof big, 20001, &cat, &cat_len));
    CHECK_EQ_INT(45, rc.rx_alive);
    CHECK_EQ_INT(20001, rc.tx_port);
    CHECK(logged(&f, "datagram too long (limit 252, got 253)"));
    CHECK_EQ_INT(RC_DISPATCH_NOT_CONTROL,
                 radioctrl_receive(&rc, big, RADIOCTRL_RX_MAX, 20001, &cat, &cat_len));
    f.call = 0;
    rc.rx_alive = 0;
    CHECK_EQ_INT(RC_DISPATCH_DROPPED, radioctrl_receive(&rc, big, 4, 20002, &cat, &cat_len));
    CHECK_EQ_INT(20002, rc.tx_port);
    CHECK_EQ_INT(0, rc.rx_alive);
    radioctrl_set_tx_port(&rc, 77);
    CHECK_EQ_INT(77, rc.tx_port);
    CHECK(logged(&f, "UDP send port set to 77"));
}

static void test_tick_keepalive(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, true, 1);
    f.call = 0;
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(15, rc.keepalive_ticks);
    CHECK_EQ_INT(0, f.sends);
    f.call = 2;
    rc.keepalive_ticks = 2;
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(0, f.sends);
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(1, f.sends);
    CHECK(f.last_len == 6 && memcmp(f.last, "\x02" "Dummy", 6) == 0);
    CHECK_EQ_INT(30, rc.keepalive_ticks);
    CHECK(logged(&f, "sending keep-alive"));
    setup(&rc, &f, true, 1); /* initial value 1: first second sends */
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(1, f.sends);
}

static void test_tick_comm_timeout(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, false, 2);
    rc.cat_alive = 2;
    rc.keepalive_ticks = 99;
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(0, f.disconnects);
    f.pin[RC_PIN_RADIO_PTT] = true;
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(1, f.disconnects);
    CHECK(!f.pin[RC_PIN_RADIO_PTT]);
    CHECK(f.led == 0x0f0f && rc.comm_lost_led);
    CHECK(logged(&f, "link timeout, hanging up"));
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(1, f.disconnects);
    setup(&rc, &f, true, 2); /* the control panel has no such timeout */
    rc.cat_alive = 1;
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(0, f.disconnects);
}

static void test_note_cat_frame(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, false, 2);
    radioctrl_note_cat_frame(&rc);
    CHECK_EQ_INT(180, rc.cat_alive);
    rc.comm_lost_led = true;
    radioctrl_note_cat_frame(&rc);
    CHECK(!rc.comm_lost_led && f.led == 0xffff);
    setup(&rc, &f, true, 2);
    radioctrl_note_cat_frame(&rc);
    CHECK_EQ_INT(0, rc.cat_alive);
}

static void test_status_accessors(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, false, 2);
    CHECK_EQ_INT(0, radioctrl_cmd_activity(&rc));
    CHECK(!radioctrl_ptt_on(&rc));
    rc.rx_alive = 45;
    rc.mute_flag = 1;   /* status.htm PTT reads this flag */
    CHECK_EQ_INT(45, radioctrl_cmd_activity(&rc));
    CHECK(radioctrl_ptt_on(&rc));
    rc.mute_flag = 0;
    rc.tx_flag = true;    /* the transmit shadow alone is not the status page's PTT */
    CHECK(!radioctrl_ptt_on(&rc));
    CHECK(!radioctrl_switch_configured(&rc));
    rc.switch_ttl = 3;
    CHECK(radioctrl_switch_configured(&rc));
}

static void test_tick_switch_ttl(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, false, 1);
    rc.switch_ttl = 2;
    rc.keepalive_ticks = 50;
    radioctrl_tick_1s(&rc);
    CHECK(!logged(&f, "antenna switch timed out"));
    radioctrl_tick_1s(&rc);
    CHECK(logged(&f, "antenna switch timed out"));
    CHECK_EQ_INT(0, rc.switch_ttl);
}

static void test_open(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, true, 1);
    rc.opened = false;
    strcpy(rc.cfg.sip_contact, "192.168.1.20");
    rc.peer_known = false;
    f.net_up = false;
    radioctrl_open(&rc);
    CHECK(!rc.opened);
    f.net_up = true;
    radioctrl_open(&rc);
    CHECK(rc.opened && rc.ready && f.sock_open[RC_SOCK_RADIO] && !f.sock_open[RC_SOCK_SWITCH]);
    CHECK(rc.peer_known && rc.peer_ip[0] == 192 && rc.peer_ip[3] == 20);
    CHECK_EQ_INT(0, rc.resolve_ttl);

    /* host name: DNS, then resolved */
    setup(&rc, &f, true, 1);
    rc.opened = false;
    rc.peer_known = false;
    strcpy(rc.cfg.sip_contact, "radio.example.net");
    radioctrl_open(&rc);
    CHECK_EQ_INT(0, strcmp(f.resolve_name, "radio.example.net"));
    CHECK_EQ_INT(15, rc.resolve_ttl);
    CHECK(!rc.peer_known);
    rc.keepalive_ticks = 99;
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(14, rc.resolve_ttl);
    f.resolved = true;
    f.resolved_ip[0] = 5;
    f.resolved_ip[3] = 6;
    radioctrl_tick_1s(&rc);
    CHECK(rc.peer_known && rc.peer_ip[0] == 5 && rc.peer_ip[3] == 6);
    CHECK_EQ_INT(0, rc.resolve_ttl);
    CHECK(logged(&f, "SIP contact 'radio.example.net' is 5.0.0.6"));

    /* never resolves: failure after 15 s, then a new attempt every 30 s while the network is up */
    setup(&rc, &f, true, 1);
    rc.opened = false;
    strcpy(rc.cfg.sip_contact, "nowhere.invalid");
    radioctrl_open(&rc);
    for (int i = 0; i < 15; ++i) {
        rc.keepalive_ticks = 99;
        radioctrl_tick_1s(&rc);
    }
    CHECK_EQ_INT(0xff, rc.resolve_ttl);
    CHECK(logged(&f, "cannot resolve SIP contact 'nowhere.invalid'"));
    f.resolve_name[0] = '\0';
    f.net_up = false;
    for (int i = 0; i < 300; ++i) {
        rc.keepalive_ticks = 99;
        radioctrl_tick_1s(&rc);
    }
    CHECK_EQ_INT(0xff, rc.resolve_ttl);
    CHECK_EQ_INT(0, f.resolve_name[0]);
    f.net_up = true;
    rc.keepalive_ticks = 99;
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(15, rc.resolve_ttl);
    CHECK_EQ_INT(0, strcmp(f.resolve_name, "nowhere.invalid"));
    f.resolved = true;
    f.resolved_ip[0] = 5;
    rc.keepalive_ticks = 99;
    radioctrl_tick_1s(&rc);
    CHECK(rc.peer_known && rc.peer_ip[0] == 5);
    CHECK_EQ_INT(0, rc.resolve_ttl);

    setup(&rc, &f, true, 1);
    rc.opened = false;
    rc.cfg.sip_contact[0] = '\0';
    radioctrl_open(&rc);
    CHECK(!rc.opened);
    CHECK(logged(&f, "no SIP contact set"));

    /* radio side: no peer yet, antenna switch socket */
    setup(&rc, &f, false, 1);
    rc.opened = false;
    rc.switch_open = false;
    radioctrl_open(&rc);
    CHECK(rc.opened && !rc.peer_known && f.sock_open[RC_SOCK_SWITCH] && rc.switch_open);
    CHECK(rc.switch_ip[0] == 0xff && rc.switch_port == 0 && rc.switch_ttl == 0);
    f.sock_open[0] = false;
    radioctrl_open(&rc); /* second call does nothing */
    CHECK(!f.sock_open[0]);

    /* socket failure leaves it closed so the 1 s retry can try again */
    setup(&rc, &f, false, 1);
    rc.opened = false;
    f.open_fail = true;
    radioctrl_open(&rc);
    CHECK(!rc.opened);
    CHECK(logged(&f, "cannot open the radio control UDP port"));
}

static void test_auto_connect_and_disconnect(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, true, 1);
    rc.ready = true;
    rc.cfg.auto_connect = true;
    CHECK_EQ_INT(5, rc.auto_connect_ticks);
    for (int i = 0; i < 4; ++i) {
        rc.keepalive_ticks = 99;
        radioctrl_tick_1s(&rc);
    }
    CHECK(!rc.disconnect_request);
    rc.keepalive_ticks = 99;
    radioctrl_tick_1s(&rc);
    CHECK(rc.disconnect_request);
    CHECK(logged(&f, "auto connect: trying"));

    setup(&rc, &f, true, 5); /* mode 5 control panel: connect state depends on the call state */
    radioctrl_remote_disconnect(&rc);
    CHECK_EQ_INT(2, rc.connect_phase);
    f.call = 0;
    radioctrl_remote_disconnect(&rc);
    CHECK_EQ_INT(1, rc.connect_phase);

    setup(&rc, &f, false, 5); /* radio side tells the control panel by SIP INFO */
    radioctrl_remote_disconnect(&rc);
    CHECK_EQ_INT(1, f.info_n);
    CHECK_EQ_INT(0, strcmp(f.info[0], "RemoteDisconnect"));
    CHECK(!rc.disconnect_request);
}

static void test_ptt_delay_and_wait(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, false, 1);
    rc.cfg.ptt_delay_ms = 25;
    radioctrl_ptt_delay_arm(&rc);
    CHECK_EQ_INT(3, rc.ptt_off_ticks); /* 25/10 + 1 */
    radioctrl_tick_10ms(&rc);
    radioctrl_ptt_delay_arm(&rc); /* already armed: not restarted */
    CHECK_EQ_INT(2, rc.ptt_off_ticks);
    radioctrl_tick_10ms(&rc);
    CHECK_EQ_INT(0, f.ptt_calls);
    radioctrl_tick_10ms(&rc);
    CHECK(f.ptt_calls == 1 && !f.ptt_on);
    CHECK(logged(&f, "PTT off after delay"));
    radioctrl_tick_10ms(&rc);
    CHECK_EQ_INT(1, f.ptt_calls);
    radioctrl_ptt_delay_cancel(&rc);
    radioctrl_ptt_delay_arm(&rc);
    radioctrl_ptt_delay_cancel(&rc);
    CHECK_EQ_INT(0, rc.ptt_off_ticks);
    for (int i = 0; i < 5; ++i)
        radioctrl_tick_10ms(&rc);
    CHECK_EQ_INT(1, f.ptt_calls);

    rc.cfg.mode = 1;
    radioctrl_start_settle_wait(&rc);
    CHECK_EQ_INT(50, rc.wait_ticks);
    rc.cfg.mode = 15;
    radioctrl_start_settle_wait(&rc);
    CHECK_EQ_INT(200, rc.wait_ticks);
    CHECK(!radioctrl_settle_done(&rc));
    for (int i = 0; i < 200; ++i)
        radioctrl_tick_10ms(&rc);
    CHECK(radioctrl_settle_done(&rc));
}

static void test_power_input_debounce(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, true, 1);
    CHECK_EQ_INT(2, rc.power_stable);
    f.pin[RC_PIN_POWER_P130] = true;
    radioctrl_tick_10ms(&rc);
    radioctrl_tick_10ms(&rc);
    CHECK_EQ_INT(2, rc.power_stable);
    radioctrl_tick_10ms(&rc); /* third equal sample */
    CHECK_EQ_INT(1, rc.power_stable);
    CHECK(rc.power_on_request);
    CHECK(logged(&f, "power on: P1.30 is high"));
    /* a glitch (differing samples) does not change the state */
    rc.power_on_request = false;
    f.pin[RC_PIN_POWER_P130] = false;
    radioctrl_tick_10ms(&rc);
    f.pin[RC_PIN_POWER_P130] = true;
    radioctrl_tick_10ms(&rc);
    CHECK_EQ_INT(1, rc.power_stable);
    CHECK(!rc.power_on_request);
    /* the slow filter needs 100 consecutive ticks */
    setup(&rc, &f, true, 1);
    f.pin[RC_PIN_POWER_P130] = false;
    for (int i = 0; i < 99; ++i)
        radioctrl_tick_10ms(&rc);
    CHECK_EQ_INT(2, rc.power_filtered);
    radioctrl_tick_10ms(&rc);
    CHECK_EQ_INT(0, rc.power_filtered);
    CHECK(!rc.power_on_request);
    setup(&rc, &f, true, 2); /* mode 2 reads P3.25 instead */
    f.pin[RC_PIN_SENSE_P325] = true;
    for (int i = 0; i < 3; ++i)
        radioctrl_tick_10ms(&rc);
    CHECK_EQ_INT(1, rc.power_stable);
    setup(&rc, &f, true, 6); /* mode 6 control panel: nothing */
    f.pin[RC_PIN_POWER_P130] = true;
    for (int i = 0; i < 5; ++i)
        radioctrl_tick_10ms(&rc);
    CHECK_EQ_INT(2, rc.power_stable);
    setup(&rc, &f, false, 1); /* radio side never samples */
    f.pin[RC_PIN_POWER_P130] = true;
    for (int i = 0; i < 5; ++i)
        radioctrl_tick_10ms(&rc);
    CHECK_EQ_INT(2, rc.power_stable);
}

static void test_em_input(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, false, 11);
    radioctrl_tick_10ms(&rc);
    CHECK_EQ_INT(0, f.info_n);
    f.pin[RC_PIN_SENSE_P325] = true;
    radioctrl_tick_10ms(&rc);
    CHECK(f.info_n == 1 && strcmp(f.info[0], "EOM1") == 0 && rc.mute_flag);
    radioctrl_tick_10ms(&rc);
    CHECK_EQ_INT(1, f.info_n);
    f.pin[RC_PIN_SENSE_P325] = false;
    radioctrl_tick_10ms(&rc);
    CHECK(f.info_n == 2 && strcmp(f.info[1], "EOM0") == 0 && !rc.mute_flag);
    CHECK(logged(&f, "sending E+M 1 by SIP"));
}

/* Link-up: queues emptied, pins queued, then the frame captured before the call is dropped. */
static void test_link_up_discards_a_stale_mute_frame(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, true, 9);
    rc.ready = true;
    f.seq_pending = true;
    radioctrl_update_outputs(&rc);
    CHECK_EQ_INT(2, rc.link_phase);
    CHECK(strcmp(f.order, "rqc") == 0);
    CHECK(!f.seq_pending);
    CHECK_EQ_INT(0, f.speaker_calls);
    CHECK_EQ_INT(0, f.mute_seq_calls);
    f.seq_pending = true;                    /* a frame captured while linked is forwarded */
    radioctrl_update_outputs(&rc);
    CHECK_EQ_INT(1, f.sends);
    CHECK(strcmp(f.order, "rqc") == 0);
}

static void test_outputs_remote(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, false, 1);
    rc.ready = true;
    rc.cfg.out_mode[0] = RC_OUT_CONNECT;
    rc.cfg.out_mode[1] = RC_OUT_ONOFF;
    rc.cfg.out_onoff[1] = true;
    rc.cfg.out_mode[2] = RC_OUT_PTT;
    f.pin[RC_PIN_SENSE_P119] = true;
    rc.mute_flag = true;
    radioctrl_update_outputs(&rc);
    CHECK_EQ_INT(2, rc.link_phase);
    CHECK_EQ_INT(1, f.ext_reset);
    CHECK(f.pin[RC_PIN_OUT0] && f.pin[RC_PIN_OUT1] && f.pin[RC_PIN_OUT2]);
    CHECK_EQ_INT(1, f.ext_send);
    rc.cfg.board_rev = 7; /* board revision 7 and later senses P0.22 */
    f.pin[RC_PIN_SENSE_P022] = false;
    radioctrl_update_outputs(&rc);
    CHECK(!f.pin[RC_PIN_OUT0]);
    rc.cfg.mode = 0; /* mode 0 and 11: PTT mode follows the transmit flag */
    rc.mute_flag = true;
    rc.tx_flag = false;
    radioctrl_update_outputs(&rc);
    CHECK(!f.pin[RC_PIN_OUT2]);
    rc.cfg.out_mode[1] = RC_OUT_IO; /* I/O and keyer modes are left alone */
    f.writes[RC_PIN_OUT1] = 0;
    radioctrl_update_outputs(&rc);
    CHECK_EQ_INT(0, f.writes[RC_PIN_OUT1]);

    /* link lost: outputs fall back, ON/OFF keeps its setting */
    f.call = 1;
    rc.cfg.out_mode[1] = RC_OUT_ONOFF;
    rc.cfg.out_mode[0] = RC_OUT_IO;
    f.pin[RC_PIN_OUT0] = true;
    f.pin[RC_PIN_RADIO_PTT] = true;
    radioctrl_update_outputs(&rc);
    CHECK_EQ_INT(1, rc.link_phase);
    CHECK(!f.pin[RC_PIN_OUT0] && f.pin[RC_PIN_OUT1] && !f.pin[RC_PIN_OUT2]);
    CHECK(!f.pin[RC_PIN_RADIO_PTT]);
}

static void test_outputs_unlinked_ptt_exceptions(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, false, 12);
    f.call = 0;
    f.pin[RC_PIN_RADIO_PTT] = true;
    radioctrl_update_outputs(&rc);
    CHECK(f.pin[RC_PIN_RADIO_PTT]); /* mode 12 keeps the PTT line */
    setup(&rc, &f, true, 8);
    f.call = 0;
    f.pin[RC_PIN_RADIO_PTT] = true;
    radioctrl_update_outputs(&rc);
    CHECK(f.pin[RC_PIN_RADIO_PTT]); /* mode 8: only the radio side clears it */
    setup(&rc, &f, false, 8);
    f.call = 0;
    f.pin[RC_PIN_RADIO_PTT] = true;
    radioctrl_update_outputs(&rc);
    CHECK(!f.pin[RC_PIN_RADIO_PTT]);
}

static void test_outputs_control_panel(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, true, 1);
    rc.ready = true;
    f.pin[RC_PIN_SENSE_P119] = true;
    rc.cfg.out_mode[0] = RC_OUT_IO; /* the local sense input is mirrored to OUT0 */
    radioctrl_update_outputs(&rc);  /* link-up pass (drops any frame captured earlier) */
    f.ext_send = 0;
    f.seq_pending = true;
    memset(f.seq, 0, sizeof f.seq);
    f.seq[7] = 3;
    f.seq[8] = 1;
    f.seq[13] = 1;
    f.seq[28] = 1;
    f.seq[33] = 1;
    radioctrl_update_outputs(&rc);
    CHECK(f.pin[RC_PIN_OUT0]);
    CHECK(rc.mute_flag && f.speaker && f.speaker_calls == 1);
    CHECK(logged(&f, "CP-> speaker muted"));
    CHECK_EQ_INT(1 + RADIOCTRL_MUTE_PATTERN_LEN, f.last_len);
    CHECK_EQ_INT(7, f.last[0]);
    CHECK_EQ_INT(1, f.ext_send);
    radioctrl_update_outputs(&rc); /* nothing queued: only the input report */
    CHECK_EQ_INT(2, f.ext_send);
    CHECK_EQ_INT(1, f.speaker_calls);
    f.call = 0; /* link down: OUT1/OUT2 in I/O mode go low */
    f.pin[RC_PIN_OUT1] = true;
    f.pin[RC_PIN_OUT2] = true;
    radioctrl_update_outputs(&rc);
    CHECK(!f.pin[RC_PIN_OUT1] && !f.pin[RC_PIN_OUT2]);
}

/* Connect mode senses P1.19 up to board revision 6 and P0.22 from 7 (control panel OUT0, radio OUT1 and OUT2): revision 5
 * must follow P1.19 and ignore P0.22. */
static void connect_outputs_at(bool control_panel, uint8_t board_rev, bool p119, bool p022, bool expect)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, control_panel, 1);
    rc.ready = true;
    rc.cfg.board_rev = board_rev;
    for (unsigned i = 0; i < 3; ++i)
        rc.cfg.out_mode[i] = RC_OUT_CONNECT;
    f.pin[RC_PIN_SENSE_P119] = p119;
    f.pin[RC_PIN_SENSE_P022] = p022;
    f.pin[RC_PIN_OUT0] = f.pin[RC_PIN_OUT1] = f.pin[RC_PIN_OUT2] = !expect;
    radioctrl_update_outputs(&rc);
    CHECK_EQ_INT(expect, f.pin[RC_PIN_OUT0]);
    if (!control_panel) {
        CHECK_EQ_INT(expect, f.pin[RC_PIN_OUT1]);
        CHECK_EQ_INT(expect, f.pin[RC_PIN_OUT2]);
    } else {
        CHECK_EQ_INT(0, f.writes[RC_PIN_OUT1]);   /* the control panel leaves OUT1/OUT2 alone in Connect mode */
        CHECK_EQ_INT(0, f.writes[RC_PIN_OUT2]);
    }
}

static void test_connect_outputs_follow_the_board_revision(void)
{
    for (int panel = 0; panel < 2; ++panel) {
        connect_outputs_at(panel, 5, true, false, true);
        connect_outputs_at(panel, 5, false, true, false);
        connect_outputs_at(panel, 6, true, false, true);
        connect_outputs_at(panel, 7, true, false, false);
        connect_outputs_at(panel, 7, false, true, true);
    }
}

static void poll_a(struct radioctrl *rc)
{
    (void)rc;
}
static void init_a(struct radioctrl *rc) { rc->tx_flag = true; }

static void test_select_mode(void)
{
    struct radioctrl rc;
    struct fake f;
    const struct radioctrl_mode_handlers h = {.poll = poll_a, .init = init_a, .drive_power_line = true};
    const struct radioctrl_mode_handlers *table[RADIOCTRL_MODE_COUNT] = {NULL};

    table[4] = &h;
    setup(&rc, &f, false, 4);
    radioctrl_select_mode(&rc, table, 4);
    CHECK(rc.mode.poll == poll_a && rc.mode.periodic == NULL);
    CHECK(rc.tx_flag);
    CHECK_EQ_INT(1, f.configure_outputs);
    CHECK_EQ_INT(1, f.writes[RC_PIN_POWER_P130]);
    CHECK(!f.pin[RC_PIN_POWER_P130]);
    setup(&rc, &f, true, 4); /* control panel: no power line setup */
    radioctrl_select_mode(&rc, table, 4);
    CHECK_EQ_INT(0, f.configure_outputs);
    radioctrl_select_mode(&rc, table, 5); /* unregistered: stubs */
    CHECK(rc.mode.poll == NULL);
    radioctrl_select_mode(&rc, table, RADIOCTRL_MODE_COUNT);
    CHECK(logged(&f, "unknown program mode 21"));
    f.pin[RC_PIN_SENSE_P325] = true; /* mode 7 samples P3.25 */
    radioctrl_select_mode(&rc, table, 7);
    CHECK(rc.ic2725_flag);
    CHECK(logged(&f, "IC-2725 option 1"));
}

static void test_timed_send(void)
{
    struct radioctrl rc;
    struct fake f;
    const uint8_t ev[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    const uint8_t ip[4] = {1, 2, 3, 4};

    setup(&rc, &f, false, 1);
    radioctrl_send_timed(&rc, ev);
    CHECK(f.last_len == 9 && f.last[0] == 5 && f.last[8] == 8);
    rc.peer_known = false;
    f.sends = 0;
    radioctrl_send_timed(&rc, ev);
    CHECK_EQ_INT(0, f.sends);
    radioctrl_set_peer(&rc, ip);
    CHECK(rc.peer_known && rc.peer_ip[3] == 4);
}

/* IN0 mode selection: only "PTT" turns the pin into a PTT request, and
 * it counts when the pin is pulled low; "I/O" and "Keyer" ignore it. */
static void test_in0_mode_selection(void)
{
    for (unsigned mode = 0; mode < 4; ++mode) {
        CHECK_EQ_INT(mode == RC_IN0_PTT, radioctrl_in0_ptt((uint8_t)mode, false));
        CHECK(!radioctrl_in0_ptt((uint8_t)mode, true));
    }
    CHECK(!radioctrl_ptt_request(false, RC_IN0_IO, false, false));
    CHECK(!radioctrl_ptt_request(false, RC_IN0_KEYER, false, false));
    CHECK(radioctrl_ptt_request(false, RC_IN0_PTT, false, false));
    CHECK(!radioctrl_ptt_request(false, RC_IN0_PTT, true, false));
    CHECK(radioctrl_ptt_request(true, RC_IN0_IO, true, false));      /* sense line P3.25 */
    CHECK(radioctrl_ptt_request(false, RC_IN0_IO, true, true));      /* keyer / FSK latch */
}

static void test_mode11_open_and_panel_activity_decay(void)
{
    struct radioctrl rc;
    struct fake f;

    setup(&rc, &f, true, 11);
    strcpy(rc.cfg.sip_contact, "192.168.1.20");
    rc.opened = false;
    rc.ready = false;
    f.pin[RC_PIN_RADIO_PTT] = false;
    radioctrl_open(&rc);
    CHECK(rc.opened && rc.ready);
    CHECK(f.pin[RC_PIN_RADIO_PTT]);

    rc.panel_activity = 2;
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(1, rc.panel_activity);
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(0, rc.panel_activity);
    radioctrl_tick_1s(&rc);
    CHECK_EQ_INT(0, rc.panel_activity);
}

int main(void)
{
    RUN(test_in0_mode_selection);
    RUN(test_send_framing);
    RUN(test_send_padding);
    RUN(test_send_guards);
    RUN(test_antenna_switch_tx);
    RUN(test_antenna_switch_rx);
    RUN(test_dispatch_outputs);
    RUN(test_dispatch_types);
    RUN(test_dispatch_mute);
    RUN(test_dispatch_padding_edge);
    RUN(test_receive);
    RUN(test_tick_keepalive);
    RUN(test_tick_comm_timeout);
    RUN(test_tick_switch_ttl);
    RUN(test_note_cat_frame);
    RUN(test_status_accessors);
    RUN(test_open);
    RUN(test_auto_connect_and_disconnect);
    RUN(test_ptt_delay_and_wait);
    RUN(test_power_input_debounce);
    RUN(test_em_input);
    RUN(test_link_up_discards_a_stale_mute_frame);
    RUN(test_outputs_remote);
    RUN(test_outputs_unlinked_ptt_exceptions);
    RUN(test_outputs_control_panel);
    RUN(test_connect_outputs_follow_the_board_revision);
    RUN(test_select_mode);
    RUN(test_timed_send);
    RUN(test_mode11_open_and_panel_activity_decay);
    return test_report("radioctrl");
}
