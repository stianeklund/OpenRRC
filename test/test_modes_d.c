/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <string.h>

#include "../src/radio/modes_d.h"
#include "test.h"

/* ---- fake hardware ---- */
struct fake {
    uint8_t in[512];
    size_t in_len, in_pos;
    uint8_t com[4096];       /* everything written to the radio */
    size_t com_len;
    uint8_t udp[1024];       /* concatenated udp payloads */
    size_t udp_len;
    unsigned udp_msgs;
    enum modes_d_hdr last_hdr;
    uint8_t sw[256];
    size_t sw_len;
    bool power_key, p326_out, txd;
    unsigned power_key_lows; /* times the power key / power line was written low */
    unsigned led1_calls;
    uint16_t led1;
    int mute_calls;
    bool muted;
    char info[16];
    unsigned calls, hangups, answers;
    bool call_marked;
    uint8_t answer_state;
    unsigned codec_neg, codec_cfg;
    uint8_t cat_alive;
    unsigned remote_disc, v8_start, v8_stop, v8_stat;
    bool v8_fsk;
    char logs[2048];
    bool rtp_override, saved_off;
};

static void *ctx_of(struct fake *f) { return f; }

static int h_read(void *c)
{
    struct fake *f = c;
    return f->in_pos < f->in_len ? f->in[f->in_pos++] : -1;
}
static void h_write(void *c, const uint8_t *d, size_t n)
{
    struct fake *f = c;
    memcpy(f->com + f->com_len, d, n);
    f->com_len += n;
}
static void h_flush(void *c) { struct fake *f = c; f->in_pos = f->in_len; }
static void h_udp(void *c, const uint8_t *d, size_t n, enum modes_d_hdr h)
{
    struct fake *f = c;
    memcpy(f->udp + f->udp_len, d, n);
    f->udp_len += n;
    ++f->udp_msgs;
    f->last_hdr = h;
}
static void h_sw(void *c, const uint8_t *d, size_t n, enum modes_d_hdr h)
{
    struct fake *f = c;
    (void)h;
    memcpy(f->sw, d, n);
    f->sw_len = n;
}
static void h_pin(void *c, enum modes_d_pin p, bool v)
{
    struct fake *f = c;
    if (p == MODES_D_PIN_POWER_KEY) {
        f->power_key = v;
        f->power_key_lows += v ? 0u : 1u;
    }
    else if (p == MODES_D_PIN_P326) f->p326_out = v;
    else f->txd = v;
}
static void h_led(void *c, unsigned ch, uint16_t pat)
{
    struct fake *f = c;
    if (ch == 1) { ++f->led1_calls; f->led1 = pat; }
}
static void h_mute(void *c, bool m) { struct fake *f = c; ++f->mute_calls; f->muted = m; }
static uint8_t h_rtp_mute(void *c, int request)
{
    struct fake *f = c;
    if (request >= 0) f->rtp_override = request != 0;
    return (uint8_t)((f->rtp_override ? 1u : 0u) | ((f->rtp_override || f->saved_off) ? 2u : 0u));
}
static void h_info(void *c, const char *t) { struct fake *f = c; strncpy(f->info, t, 15); }
static void h_hangup(void *c) { ++((struct fake *)c)->hangups; }
static void h_call(void *c, bool mark) { struct fake *f = c; ++f->calls; f->call_marked = mark; }
static uint8_t h_answer(void *c) { struct fake *f = c; ++f->answers; return f->answer_state; }
static void h_codec(void *c, bool neg) { struct fake *f = c; if (neg) ++f->codec_neg; else ++f->codec_cfg; }
static void h_alive(void *c, uint8_t t) { ((struct fake *)c)->cat_alive = t; }
static void h_rdisc(void *c) { ++((struct fake *)c)->remote_disc; }
static void h_v8stat(void *c, uint8_t s) { (void)s; ++((struct fake *)c)->v8_stat; }
static void h_v8start(void *c, bool fsk) { struct fake *f = c; ++f->v8_start; f->v8_fsk = fsk; }
static void h_v8stop(void *c) { ++((struct fake *)c)->v8_stop; }
static void h_log(void *c, uint8_t tag, const char *l)
{
    (void)tag;
    struct fake *f = c;
    strncat(f->logs, l, sizeof f->logs - strlen(f->logs) - 2);
    strcat(f->logs, "\n");
}

static struct fake fk;

/* Frames handed to the receive trace, one per line. */
static char traced[256];
static void h_trace(void *c, const uint8_t *d, size_t n)
{
    (void)c;
    strncat(traced, (const char *)d, n < sizeof traced - strlen(traced) - 2 ? n : sizeof traced - strlen(traced) - 2);
    strcat(traced, "\n");
}

static void setup(struct modes_d *m, uint8_t mode, bool cp, uint32_t baud)
{
    memset(&fk, 0, sizeof fk);
    fk.answer_state = 2;
    struct modes_d_hal hal = {
        ctx_of(&fk), h_read, h_write, h_flush, h_udp, h_sw, h_pin, h_led, h_mute, h_info, h_hangup,
        h_call, h_answer, h_codec, h_alive, h_rdisc, h_v8stat, h_v8start, h_v8stop, h_log, NULL, NULL, NULL, NULL,
        h_rtp_mute};
    struct modes_d_config cfg = {cp, baud, 3, false, 0, true, false, 0, 0, 0, false};
    CHECK(modes_d_init(m, mode, &cfg, &hal));
    m->in.call_state = 2;
    m->in.link_ready = true;
}

static void feed(const uint8_t *d, size_t n)
{
    memcpy(fk.in + fk.in_len, d, n);
    fk.in_len += n;
}

static void ticks(struct modes_d *m, unsigned n)
{
    while (n--) modes_d_tick_1ms(m);
}

static void init_rejects_other_modes(void)
{
    struct modes_d m;
    struct modes_d_hal hal = {0};
    struct modes_d_config cfg = {0};
    CHECK(!modes_d_init(&m, 14, &cfg, &hal));
    CHECK(!modes_d_init(&m, 21, &cfg, &hal));
    CHECK(modes_d_init(&m, MODES_D_CTRL, &cfg, &hal));   /* OpenRRC mode 20 */
    CHECK(modes_d_init(&m, 15, &cfg, &hal));
}

/* ---- mode 15 ---- */

static void ft857_queue_rules(void)
{
    struct modes_d m;
    setup(&m, 15, true, 9600);
    uint8_t d[0x21] = {1, 2, 3};
    CHECK(modes_d_ft857_put(&m, d, 3));
    size_t len;
    const uint8_t *h = modes_d_ft857_peek(&m, &len);
    CHECK_EQ_INT(3, len);
    CHECK_EQ_INT(2, h[1]);
    CHECK(!modes_d_ft857_put(&m, d, 0x21));   /* data size error */
    CHECK(modes_d_ft857_pop(&m));
    CHECK(!modes_d_ft857_pop(&m));
    CHECK(modes_d_ft857_peek(&m, &len) == NULL);

    /* 8 slots: a full queue refuses the next frame and keeps the waiting ones (deviation from v2.95) */
    for (uint8_t i = 0; i < 8; ++i) {
        d[0] = i;
        CHECK(modes_d_ft857_put(&m, d, 1));
    }
    d[0] = 99;
    CHECK(!modes_d_ft857_put(&m, d, 1));      /* 9th: rejected */
    CHECK_EQ_INT(8, m.queue.count);
    h = modes_d_ft857_peek(&m, &len);
    CHECK_EQ_INT(0, h[0]);

    /* radio-site unit ignores the control panel's single FF keep-alive */
    setup(&m, 15, false, 9600);
    static const uint8_t ff[2] = { 0xff, 0xff };
    CHECK(!modes_d_ft857_put(&m, ff, 1));
    CHECK_EQ_INT(0, m.queue.count);
    CHECK(modes_d_ft857_put(&m, ff, 2));
}

static void ft857_block_handshake_radio_site(void)
{
    struct modes_d m;
    setup(&m, 15, false, 9600);
    m.in.p325 = true;
    /* control panel data arrives over UDP: queued */
    const uint8_t dg[] = {0, 0x01, 0x02, 0x03, 0x04, 0x05};
    modes_d_udp_rx(&m, dg, sizeof dg);
    CHECK_EQ_INT(5, m.queue.count == 1 ? 5 : 0);
    CHECK_EQ_INT(180, fk.cat_alive);
    /* idle pass: offer A5 */
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(1, fk.com_len);
    CHECK_EQ_INT(0xa5, fk.com[0]);
    CHECK_EQ_INT(1, m.tx_state);
    CHECK_EQ_INT(50, m.ack_ms);
    modes_d_serial_poll(&m);                  /* waiting for the ack timer */
    CHECK_EQ_INT(1, fk.com_len);
    /* radio ACKs: send the block */
    uint8_t ack = 0x06;
    feed(&ack, 1);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(6, fk.com_len);
    CHECK(memcmp(fk.com + 1, dg + 1, 5) == 0);
    CHECK_EQ_INT(2, m.tx_state);
    CHECK_EQ_INT(1, fk.udp_msgs);             /* keep-alive FF to the panel */
    CHECK_EQ_INT(0xff, fk.udp[0]);
    CHECK_EQ_INT(5000, m.keepalive_ms);
    /* second ACK completes the block */
    fk.in_len = fk.in_pos = 0;
    feed(&ack, 1);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(0, m.tx_state);
    CHECK_EQ_INT(0, m.queue.count);
    CHECK_EQ_INT(2, m.ack_ms);
}

static void ft857_block_frame_from_radio(void)
{
    struct modes_d m;
    setup(&m, 15, true, 9600);
    m.in.p326 = true;
    uint8_t a5 = 0xa5;
    feed(&a5, 1);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(1, fk.com_len);
    CHECK_EQ_INT(0x06, fk.com[0]);
    CHECK(m.rx_armed);
    CHECK_EQ_INT(0, fk.udp_msgs);
    /* frame: L=3, two data bytes, checksum of the data bytes */
    const uint8_t frame[] = {3, 0x10, 0x20, 0x30};
    fk.in_len = fk.in_pos = 0;
    feed(frame, sizeof frame);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(2, fk.com_len);
    CHECK_EQ_INT(0x06, fk.com[1]);
    CHECK_EQ_INT(4, fk.udp_len);
    CHECK(memcmp(fk.udp, frame, 4) == 0);
    CHECK(m.data_seen);
    /* bad checksum: NAK */
    uint8_t a5b = 0xa5;
    fk.in_len = fk.in_pos = 0;
    feed(&a5b, 1);
    modes_d_serial_poll(&m);
    const uint8_t bad[] = {3, 0x10, 0x20, 0x31};
    fk.in_len = fk.in_pos = 0;
    feed(bad, sizeof bad);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(0x15, fk.com[fk.com_len - 1]);
    CHECK_EQ_INT(50, m.ack_ms);
    CHECK_EQ_INT(4, fk.udp_len);              /* nothing forwarded */
}

static void ft857_unpowered_clears_state(void)
{
    struct modes_d m;
    setup(&m, 15, false, 9600);
    m.in.p325 = false;
    m.radio_alive = true;
    uint8_t d[] = {1};
    modes_d_ft857_put(&m, d, 1);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(0, m.queue.count);
    CHECK(!m.radio_alive);
    CHECK_EQ_INT(0, fk.com_len);
}

static void ft857_frame_mode(void)
{
    struct modes_d m;
    setup(&m, 15, true, 19200);
    m.in.p326 = true;
    m.poll_enabled = true;
    ticks(&m, 30);
    modes_d_serial_poll(&m);
    static const uint8_t poll[13] = {0x80, 0, 0x7f, 0, 0, 0x7f, 0, 0, 0x7f, 0x7f, 0x7f, 0, 0};
    CHECK_EQ_INT(13, fk.com_len);
    CHECK(memcmp(fk.com, poll, 13) == 0);
    CHECK_EQ_INT(0, m.tx_age_ms);

    /* status frame with bit 6 of byte 2 clear = transmitting */
    uint8_t st[13] = {0x80, 0, 0x00};
    feed(st, 13);
    modes_d_serial_poll(&m);                  /* bytes read, message not yet complete */
    CHECK_EQ_INT(0, fk.udp_len);
    ticks(&m, 4);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(13, fk.udp_len);
    CHECK(m.ptt_active);
    CHECK(fk.muted);
    st[2] = 0x40;
    fk.in_len = fk.in_pos = 0;
    feed(st, 13);
    modes_d_serial_poll(&m);
    ticks(&m, 4);
    modes_d_serial_poll(&m);
    CHECK(!m.ptt_active);
    CHECK(!fk.muted);

    /* radio-site side: first frame enables polling; a datagram sets the PTT flag */
    setup(&m, 15, false, 19200);
    m.in.p325 = true;
    st[2] = 0x00;
    feed(st, 13);
    modes_d_serial_poll(&m);
    ticks(&m, 4);
    modes_d_serial_poll(&m);
    CHECK(m.poll_enabled);
    uint8_t dg[14] = {0};
    dg[1] = 0x80;
    dg[3] = 0x00;
    modes_d_udp_rx(&m, dg, 14);
    CHECK(m.ptt_active);
    CHECK_EQ_INT(13, fk.com_len);
}

static void ft857_periodic_radio_site(void)
{
    struct modes_d m;
    setup(&m, 15, false, 9600);
    m.in.call_state = 3;
    modes_d_periodic(&m);
    CHECK_EQ_INT(1, fk.answers);
    CHECK_EQ_INT(1, fk.codec_neg);
    CHECK_EQ_INT(50, m.hold);
    CHECK(!fk.power_key);

    m.in.call_state = 2;
    m.in.p325 = false;                        /* radio off: press the key */
    modes_d_periodic(&m);
    CHECK(fk.power_key);
    m.in.p325 = true;                         /* radio came up: release */
    modes_d_periodic(&m);
    CHECK(!fk.power_key);
    CHECK(m.radio_seen_on);
    CHECK_EQ_INT(0xffff, fk.led1);

    m.in.call_state = 0;                      /* hung up while hold-off runs: key stays pressed */
    modes_d_periodic(&m);
    CHECK(fk.power_key);
    for (int i = 0; i < 60; ++i) modes_d_periodic(&m);
    CHECK(!fk.power_key);
}

/* OpenRRC option "leave radio on": the key stays released when the call ends, and when the next call finds the radio on. */
static void leave_radio_on_power_key(void)
{
    static const uint8_t MODES[] = {15, 16};

    for (size_t i = 0; i < 2 * sizeof MODES; ++i) {
        struct modes_d m;
        setup(&m, MODES[i / 2], false, 9600);
        m.cfg.leave_radio_on = true;
        m.in.call_state = 2;
        m.in.p325 = true;
        modes_d_periodic(&m);
        CHECK(m.radio_seen_on);
        m.in.call_state = i % 2 == 0 ? 0 : 6;
        for (int n = 0; n < 60; ++n) {
            modes_d_periodic(&m);
            CHECK(!fk.power_key);
        }
        CHECK(!m.radio_seen_on);
        m.in.call_state = 3;
        modes_d_periodic(&m);
        m.in.call_state = 2;
        modes_d_periodic(&m);
        CHECK(!fk.power_key);
        CHECK(m.radio_seen_on);
        m.in.p325 = false;                    /* switched off at the radio: a call still switches it on */
        modes_d_periodic(&m);
        CHECK(fk.power_key);
    }
}

static void leave_radio_on_power_line(void)
{
    static const uint8_t MODES[] = {18, 19, 20};

    for (size_t i = 0; i < 2 * sizeof MODES; ++i) {
        struct modes_d m;
        setup(&m, MODES[i / 2], false, 4800);
        m.cfg.leave_radio_on = true;
        const uint8_t end = i % 2 == 0 ? 0 : 6;
        m.in.call_state = end;
        modes_d_periodic(&m);
        CHECK(!fk.power_key);                 /* no call since the restart: the line is not raised */
        m.in.call_state = 2;
        modes_d_periodic(&m);
        CHECK(fk.power_key);
        m.radio_on = true;
        modes_d_periodic(&m);
        fk.com_len = 0;
        m.in.call_state = end;
        modes_d_periodic(&m);
        CHECK_EQ_INT(0, fk.com_len);
        CHECK(fk.power_key);
        CHECK(!m.radio_seen_on);
        if (MODES[i / 2] != 19) {
            CHECK(!m.radio_on);
            CHECK(!m.remote_init_done);
        }
    }
}

/* Times `cmd` was written to the radio since com_len was cleared. */
static unsigned sent(const char *cmd)
{
    const size_t len = strlen(cmd);
    unsigned n = 0;

    for (size_t i = 0; i + len <= fk.com_len; ++i)
        n += memcmp(fk.com + i, cmd, len) == 0;
    return n;
}

/* A radio unit of mode 18 or 20 in a call, the radio answering. */
static void ts590_in_call(struct modes_d *m, uint8_t mode)
{
    setup(m, mode, false, 4800);
    modes_d_periodic(m);
    m->radio_on = true;
    modes_d_periodic(m);
    fk.com_len = 0;
    fk.power_key_lows = 0;
}

static void pass(struct modes_d *m, uint8_t call_state)
{
    m->in.call_state = call_state;
    modes_d_periodic(m);
}

/* The SIP session drops the old call of the same caller and waits before the new one rings. */
static void restart_wait(struct modes_d *m)
{
    m->in.call_restart = true;
    for (int n = 0; n < 5; ++n)
        pass(m, 0);
    m->in.call_restart = false;
}

static void ts590_call_restart_keeps_the_radio_on(void)
{
    static const uint8_t MODES[] = {18, 20};

    for (size_t i = 0; i < 2 * sizeof MODES; ++i) {
        const bool leave = (i & 1u) != 0;     /* "leave radio on": RX; is needed all the same */
        struct modes_d m;
        ts590_in_call(&m, MODES[i / 2]);
        m.cfg.leave_radio_on = leave;
        m.remote_init_done = true;
        fk.cat_alive = 5;
        restart_wait(&m);
        CHECK_EQ_INT(5, sent(";RX;"));        /* every pass, and nothing else */
        CHECK_EQ_INT(5 * 4, fk.com_len);
        CHECK(fk.power_key);
        CHECK(m.radio_seen_on);
        CHECK(!m.radio_on);
        CHECK(!m.remote_init_done);
        CHECK_EQ_INT(0, fk.cat_alive);
        CHECK_EQ_INT(MODES_D_LED_OFF, fk.led1);
        fk.com_len = 0;
        pass(&m, 3);
        pass(&m, 2);
        CHECK(memcmp(fk.com, "PS1;PS;", 7) == 0);
        m.radio_on = true;
        pass(&m, 2);
        CHECK_EQ_INT(0, sent("PS0;"));
        CHECK_EQ_INT(0, sent("RX;"));
        CHECK_EQ_INT(0, fk.power_key_lows);
        fk.com_len = 0;
        pass(&m, 0);                          /* the normal end of the new call */
        CHECK_EQ_INT(leave ? 0 : 2, sent("PS0;"));
        CHECK_EQ_INT(0, sent("RX;"));
        CHECK_EQ_INT(leave, fk.power_key);
        CHECK(!m.radio_seen_on);
    }
}

/* The new call ends or fails before the periodic handler has seen it in state 2: the radio is switched off all the same. */
static void ts590_call_restart_then_no_call_switches_off(void)
{
    static const uint8_t MODES[] = {18, 20};
    static const uint8_t END[] = {0, 6};

    for (unsigned i = 0; i < 8; ++i) {
        struct modes_d m;
        ts590_in_call(&m, MODES[i & 1u]);
        restart_wait(&m);
        fk.answer_state = (i & 4u) != 0 ? 2 : 3;   /* ends after the answer, or while still ringing */
        pass(&m, 3);
        CHECK_EQ_INT(0, sent("PS0;"));
        CHECK(fk.power_key);
        pass(&m, END[(i >> 1) & 1u]);
        CHECK_EQ_INT(2, sent("PS0;"));
        CHECK(!fk.power_key);
        CHECK(!m.radio_seen_on);
    }
}

/* The end of a call that is not restarted switches the radio off as before. */
static void ts590_call_end_switches_off(void)
{
    static const uint8_t MODES[] = {18, 20};

    for (size_t i = 0; i < sizeof MODES; ++i) {
        struct modes_d m;
        ts590_in_call(&m, MODES[i]);
        pass(&m, 0);
        CHECK_EQ_INT(2, sent("PS0;"));
        CHECK_EQ_INT(0, sent("RX;"));
        CHECK(!fk.power_key);
        CHECK(!m.radio_seen_on);
    }
}

static void ft857_periodic_control_panel(void)
{
    struct modes_d m;
    setup(&m, 15, true, 9600);
    m.in.call_state = 0;
    m.hold = 0;
    m.link_wanted = true;
    modes_d_periodic(&m);
    CHECK_EQ_INT(1, fk.calls);
    CHECK_EQ_INT(30, m.hold);
    modes_d_periodic(&m);
    CHECK_EQ_INT(1, fk.calls);                /* hold-off */

    /* in call: power state changes are sent as INFO once */
    m.in.call_state = 2;
    m.in.p326 = true;
    m.hold = 0;
    modes_d_periodic(&m);                     /* first pass applies audio */
    CHECK_EQ_INT(1, fk.codec_cfg);
    CHECK_EQ_INT(30, m.hold);
    m.hold = 0;
    m.power_stable = 1;
    modes_d_periodic(&m);
    CHECK_EQ_STR("ONOFF1", fk.info);
    CHECK_EQ_INT(1, m.power_sent);
    fk.info[0] = 0;
    modes_d_periodic(&m);
    CHECK_EQ_STR("", fk.info);

    /* panel line drops: hang up */
    m.in.p326 = false;
    m.hold = 0;
    modes_d_periodic(&m);
    CHECK_EQ_INT(1, fk.hangups);
    CHECK_EQ_INT(10, m.hold);
}

/* ---- mode 16 ---- */

static void ft100_framing(void)
{
    struct modes_d m;
    setup(&m, 16, true, 4800);
    uint8_t junk[2 + 16] = {0x11, 0x22, 0xa5};
    feed(junk, sizeof junk);
    modes_d_serial_poll(&m);
    /* A5 at index 2: expected length 2 + 16 = 18, reached exactly at the end of the 18 bytes */
    CHECK_EQ_INT(18, fk.udp_len);
    CHECK_EQ_INT(0, m.rx_count);
    CHECK_EQ_INT(0, m.rx_expect);
    CHECK(m.data_seen);

    /* radio site expects 0x5a bytes after the A5; short data waits for 4 ms of silence */
    setup(&m, 16, false, 4800);
    uint8_t part[10] = {0xa5};
    feed(part, sizeof part);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(0, fk.udp_len);
    CHECK_EQ_INT(0x5a, m.rx_expect);
    ticks(&m, 4);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(10, fk.udp_len);

    /* the remote side stores 16-byte datagrams and re-sends them every 100 ms */
    uint8_t dg[17] = {0};
    for (int i = 1; i < 17; ++i) dg[i] = (uint8_t)i;
    modes_d_udp_rx(&m, dg, sizeof dg);
    CHECK(m.resend_valid);
    CHECK_EQ_INT(16, fk.com_len);
    ticks(&m, 100);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(32, fk.com_len);
    CHECK(memcmp(fk.com + 16, dg + 1, 16) == 0);
    m.in.call_state = 0;
    modes_d_serial_poll(&m);
    CHECK(!m.resend_valid);
}

/* ---- mode 17 ---- */

static void ftm350_control_panel_mute_tracking(void)
{
    struct modes_d m;
    setup(&m, 17, true, 9600);
    uint8_t fr[60] = {0x80, 0, 0};
    fr[3] = 0x40;
    feed(fr, 60);
    modes_d_serial_poll(&m);
    ticks(&m, 5);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(60, fk.udp_len);
    CHECK(m.ptt_active);
    CHECK(fk.muted);
    CHECK(fk.txd);
    CHECK(m.seen_big_rx);
    fr[3] = 0;
    fk.in_len = fk.in_pos = 0;
    feed(fr, 60);
    modes_d_serial_poll(&m);
    ticks(&m, 5);
    modes_d_serial_poll(&m);
    CHECK(!m.ptt_active);
    CHECK(!fk.muted);
    /* frames of 4 bytes or less are forwarded without touching the mute */
    int calls = fk.mute_calls;
    fk.in_len = fk.in_pos = 0;
    feed(fr, 4);
    modes_d_serial_poll(&m);
    ticks(&m, 5);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(calls, fk.mute_calls);
    /* silence for 1 s requests a wake-up */
    ticks(&m, 1001);
    modes_d_serial_poll(&m);
    CHECK(m.wake_flag);
}

static void ftm350_radio_site_generates_panel_frame(void)
{
    struct modes_d m;
    setup(&m, 17, false, 9600);
    uint8_t fr[60] = {0x80};
    feed(fr, 60);
    modes_d_serial_poll(&m);
    ticks(&m, 5);
    modes_d_serial_poll(&m);                  /* big frame from the radio: seen_big_rx, tx_age cleared */
    CHECK(m.seen_big_rx);
    ticks(&m, 51);
    modes_d_serial_poll(&m);                  /* no panel data came over UDP: fake panel frame */
    CHECK_EQ_INT(71, fk.com_len);
    CHECK_EQ_INT(0x80, fk.com[0]);
    CHECK_EQ_INT(0x28, fk.com[6]);
    CHECK_EQ_INT(0x69, fk.com[7]);
    CHECK_EQ_INT(0x01, fk.com[18]);
    CHECK_EQ_INT(0x00, fk.com[70]);
    CHECK_EQ_INT(0, m.tx_age_ms);

    /* a big datagram from the panel suppresses it */
    setup(&m, 17, false, 9600);
    feed(fr, 60);
    modes_d_serial_poll(&m);
    ticks(&m, 5);
    modes_d_serial_poll(&m);
    uint8_t big[1 + 0x33] = {0};
    big[1] = 0x00;
    modes_d_udp_rx(&m, big, sizeof big);
    CHECK(m.net_panel_seen);
    size_t before = fk.com_len;
    ticks(&m, 60);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(before, fk.com_len);

    /* PTT follows byte 3 bit 6 of 0x80-prefixed datagrams */
    setup(&m, 17, false, 9600);
    uint8_t dg[5] = {0, 0x80, 0, 0, 0x40};
    modes_d_udp_rx(&m, dg, sizeof dg);
    CHECK(m.ptt_active);
    dg[4] = 0;
    modes_d_udp_rx(&m, dg, sizeof dg);
    CHECK(!m.ptt_active);
}

static void ftm350_periodic_wake_hangs_up(void)
{
    struct modes_d m;
    setup(&m, 17, true, 9600);
    m.hold = 0;
    m.audio_on = true;
    m.wake_flag = true;
    modes_d_periodic(&m);
    CHECK_EQ_INT(1, fk.hangups);
    CHECK(fk.p326_out);
}

/* ---- mode 18 ---- */

static size_t tr(struct modes_d *m, bool net, const char *s, char *out)
{
    uint8_t buf[MODES_D_BUF];
    size_t n = strlen(s);
    memcpy(buf, s, n);
    size_t r = modes_d_ts590_translate(m, net, buf, n);
    memcpy(out, buf, r);
    out[r] = 0;
    return r;
}

static void ts590_id_and_control(void)
{
    struct modes_d m;
    char out[64];
    setup(&m, 18, true, 4800);
    CHECK_EQ_INT(0, tr(&m, false, "ID023;", out));
    CHECK(m.sg);
    CHECK_EQ_INT(0, tr(&m, false, "ID021;", out));
    CHECK(!m.sg);
    CHECK_EQ_INT(0, tr(&m, false, "?;", out));
    CHECK_EQ_INT(0, tr(&m, false, "BY00;", out));
    CHECK_EQ_INT(0, tr(&m, false, "FV1234;", out));
    CHECK_EQ_INT(2, tr(&m, false, "XX", out));
    CHECK_EQ_INT(0, tr(&m, true, "INIT DONE", out));
    CHECK(m.remote_init_done);
    CHECK_EQ_INT(0, tr(&m, true, "AUTO TUNE", out));
    CHECK_EQ_INT(50, m.autotune_wait);
    CHECK_EQ_INT(0, tr(&m, true, "REINIT", out));
    CHECK_EQ_INT(3, m.ex_counter);
}

static void ts590_pass_and_truncate(void)
{
    struct modes_d m;
    char out[64];
    setup(&m, 18, true, 4800);
    CHECK_EQ_INT(7, tr(&m, false, "MD2;;;;", out));
    /* control panel truncates local answers of RM/PA/RA */
    CHECK_EQ_INT(4, tr(&m, false, "RM1000000;", out));
    CHECK_EQ_STR("RM1;", out);
    CHECK_EQ_INT(4, tr(&m, false, "PA10;xx;", out));
    CHECK_EQ_STR("PA1;", out);
    CHECK_EQ_INT(5, tr(&m, false, "RA0100;", out));
    CHECK_EQ_STR("RA01;", out);
    CHECK_EQ_INT(7, tr(&m, true, "RM1000;", out));   /* from the net: unchanged */
    CHECK_EQ_INT(0, tr(&m, false, "VS3;", out));
    CHECK_EQ_INT(0, tr(&m, true, "VS4;", out));

    /* RG on the panel: drop when it matches the cached gain */
    m.gain_cache = 0x20;
    CHECK_EQ_INT(0, tr(&m, false, "RG032;", out));
    CHECK_EQ_INT(6, tr(&m, false, "RG033;", out));

    /* SM from the radio is dropped, SM from the net becomes an RG write */
    CHECK_EQ_INT(0, tr(&m, false, "SM00005;", out));
    CHECK_EQ_INT(0, tr(&m, true, "SM00005;", out));
    CHECK_EQ_INT(6, fk.com_len);
    CHECK(memcmp(fk.com, "RG215;", 6) == 0);  /* ~(5 << 3) & 0xff = 215 */
    CHECK_EQ_INT(215, m.gain_cache);

    /* PS answers: forwarded at most every 10 s */
    m.radio_on = true;
    CHECK_EQ_INT(4, tr(&m, false, "PS1;", out));
    CHECK_EQ_INT(10000, m.ps_hold_ms);
    CHECK_EQ_INT(0, tr(&m, false, "PS1;", out));
    m.remote_init_done = true;
    CHECK_EQ_INT(0, tr(&m, false, "PS0;", out));
    CHECK(!m.remote_init_done);
}

static void ts590_radio_site_rules(void)
{
    struct modes_d m;
    char out[64];
    setup(&m, 18, false, 4800);
    CHECK_EQ_INT(0, tr(&m, false, "RG040;", out));    /* radio's own RG answer is dropped */
    CHECK_EQ_INT(6, tr(&m, true, "RG040;", out));
    CHECK_EQ_INT(7, tr(&m, true, "AN1xx;;", out) + 0);
    CHECK_EQ_STR("1xx", m.ant_pending);

    /* SM from the radio: only changes are passed on */
    CHECK_EQ_INT(5, tr(&m, false, "SM005;", out) ? 5 : 0);
    CHECK_EQ_INT(0, tr(&m, false, "SM005;", out));

    /* GC: panel value 0 -> nonzero first makes the unit send GC3; */
    fk.com_len = 0;
    CHECK_EQ_INT(4, tr(&m, true, "GC1;", out));
    CHECK_EQ_INT(4, fk.com_len);
    CHECK(memcmp(fk.com, "GC3;", 4) == 0);
    CHECK_EQ_INT('1', m.gc_prev);
}

/* ---- program mode 20 option: pass-through groups of the mode 18 filter (enum modes_d_ts590_pass) ---- */

/* 38-byte IF answer, NUL terminated; RIT flag at offset 0x17. */
static void if_frame(char out[39], bool rit)
{
    memcpy(out, "IF00014200000" "0000" "+00123" "0" "0" "000000000000" ";", 39);
    out[0x17] = rit ? '1' : '0';
}

/* The pass-through groups are a program mode 20 option: mode 20 with MODES_D_CTRL_FILTER runs the mode 18 filter, and each
 * group bit releases one part of it. */
static void pt_setup(struct modes_d *m, bool cp)
{
    setup(m, MODES_D_CTRL, cp, 4800);
    m->cfg.ts590_pass = MODES_D_CTRL_FILTER;
}

static void ts590_pt_smeter(void)
{
    struct modes_d m;
    char out[64];

    pt_setup(&m, true);                     /* control panel */
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_SMETER;
    CHECK_EQ_INT(8, tr(&m, true, "SM00015;", out));   /* the reading reaches the controller as SM */
    CHECK_EQ_STR("SM00015;", out);
    CHECK_EQ_INT(0, fk.com_len);                      /* and no RG meter write */
    CHECK_EQ_INT(4, tr(&m, false, "SM0;", out));      /* the controller's query goes out */
    pt_setup(&m, false);                    /* radio unit */
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_SMETER;
    CHECK_EQ_INT(8, tr(&m, false, "SM00015;", out));  /* every reading, not only changes */
    CHECK_EQ_INT(8, tr(&m, false, "SM00015;", out));
    CHECK_EQ_INT(4, tr(&m, true, "SM0;", out));       /* repeated queries are not de-duplicated */
    CHECK_EQ_INT(4, tr(&m, true, "SM0;", out));
}

static void ts590_pt_rfgain_and_echo_filter(void)
{
    struct modes_d m;
    char out[64];

    pt_setup(&m, true);
    m.gain_cache = 135;
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_RFGAIN;  /* SMETER off: local echo filter stays */
    CHECK_EQ_INT(0, tr(&m, false, "RG135;", out));
    CHECK_EQ_INT(6, tr(&m, true, "RG135;", out));     /* radio reply from net is never caught by local echo filter */
    CHECK_EQ_INT(3, tr(&m, false, "RG;", out));       /* bare query is never dropped as an echo */
    m.gain_cache = 0;
    CHECK_EQ_INT(3, tr(&m, false, "RG;", out));
    m.gain_cache = 135;
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_SMETER;  /* SMETER on: echo filter off even without RFGAIN */
    CHECK_EQ_INT(6, tr(&m, false, "RG135;", out));
    CHECK_EQ_INT(6, tr(&m, true, "RG135;", out));

    pt_setup(&m, false);
    CHECK_EQ_INT(0, tr(&m, false, "RG128;", out));    /* radio unit drops RG replies unless RFGAIN is on */
    CHECK_EQ_INT(6, tr(&m, true, "RG128;", out));
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_RFGAIN;
    CHECK_EQ_INT(6, tr(&m, false, "RG128;", out));    /* the radio's RG reply is forwarded */
}

static void ts590_pt_status(void)
{
    struct modes_d m;
    char frame[39], out[64];

    if_frame(frame, true);
    pt_setup(&m, false);
    CHECK_EQ_INT(0, tr(&m, false, frame, out));       /* mode 18 filter: dropped */
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_STATUS;
    CHECK_EQ_INT(38, tr(&m, false, frame, out));      /* radio unit forwards the IF reply */
    pt_setup(&m, true);
    CHECK_EQ_INT(0, tr(&m, true, frame, out));        /* STATUS off: radio IF reply dropped, no RIT bounce back */
    CHECK_EQ_INT(0, fk.udp_len);
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_STATUS;
    CHECK_EQ_INT(38, tr(&m, true, frame, out));       /* panel hands it to the controller ... */
    CHECK_EQ_INT(0, fk.com_len);                      /* ... without the RIT conversion */
    CHECK_EQ_INT(0, fk.udp_len);
    CHECK_EQ_INT(0, tr(&m, false, frame, out));       /* the controller's own IF still drives RIT */
    CHECK(fk.udp_len > 0);
}

/* Mode 18 receive handler: every complete frame from the radio is traced once, as
 * read, before the translator rewrites or drops it. */
static void ts590_traces_each_radio_frame(void)
{
    struct modes_d m;

    setup(&m, 18, false, 4800);
    m.hal.trace_rx = h_trace;
    traced[0] = '\0';
    feed((const uint8_t *)"SM00012;\r\nRG128;", 17);
    modes_d_serial_poll(&m);
    modes_d_serial_poll(&m);
    CHECK_EQ_STR("SM00012;\nRG128;\n", traced);   /* CR LF are dropped like the frame buffer drops them */
}

/* ---- program mode 20 (OpenRRC): the mode 18 link for a CAT controller ---- */

static unsigned occurrences(const uint8_t *buf, size_t len, const char *text)
{
    const size_t n = strlen(text);
    unsigned count = 0;
    for (size_t i = 0; i + n <= len; ++i)
        count += memcmp(buf + i, text, n) == 0;
    return count;
}

static void periodic(struct modes_d *m, unsigned passes)
{
    while (passes--)
        modes_d_periodic(m);
}

/* The control unit runs no master init: the controller only gets its PS; polls, and the radio unit is released at once
 * (again after its REINIT). */
static void ctrl_control_unit_sends_no_master_init(void)
{
    struct modes_d m;

    setup(&m, MODES_D_CTRL, true, 57600);
    feed((const uint8_t *)"PS1;", 4);              /* the controller is there */
    modes_d_serial_poll(&m);
    periodic(&m, 40);
    CHECK_EQ_INT(0, occurrences(fk.com, fk.com_len, "AI0;") + occurrences(fk.com, fk.com_len, "ID;") +
                        occurrences(fk.com, fk.com_len, "EX") + occurrences(fk.com, fk.com_len, "AI2;"));
    CHECK_EQ_INT(1, occurrences(fk.udp, fk.udp_len, "INIT DONE"));
    const uint8_t reinit[] = "\0REINIT";
    modes_d_udp_rx(&m, reinit, sizeof reinit - 1);
    periodic(&m, 2);
    CHECK_EQ_INT(2, occurrences(fk.udp, fk.udp_len, "INIT DONE"));
    CHECK_EQ_INT(0, fk.hangups);
}

/* The radio unit powers the radio as in mode 18 but leaves its AI setting alone; it polls SM0; until the radio reports AI2/AI4,
 * and then sends PS; only after a quiet interval. */
static void ctrl_radio_unit_polls_until_the_radio_reports(void)
{
    struct modes_d m;

    setup(&m, MODES_D_CTRL, false, 57600);
    periodic(&m, 1);
    CHECK_EQ_INT(1, occurrences(fk.com, fk.com_len, "PS1;PS;"));
    feed((const uint8_t *)"PS1;", 4);
    modes_d_serial_poll(&m);
    periodic(&m, 10);
    CHECK_EQ_INT(0, occurrences(fk.com, fk.com_len, "AI0;"));
    CHECK_EQ_INT(1, occurrences(fk.udp, fk.udp_len, "REINIT"));
    const uint8_t done[] = "\0INIT DONE";
    modes_d_udp_rx(&m, done, sizeof done - 1);
    fk.com_len = 0;
    periodic(&m, 12);
    CHECK(occurrences(fk.com, fk.com_len, "SM0;") >= 1);

    feed((const uint8_t *)"AI2;", 4);
    modes_d_serial_poll(&m);
    CHECK(m.ai_auto);
    fk.com_len = 0;
    periodic(&m, 12);
    CHECK_EQ_INT(0, occurrences(fk.com, fk.com_len, "SM0;"));

    ticks(&m, 1000);                               /* PS; after a quiet second */
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(1, occurrences(fk.com, fk.com_len, "PS;"));
    ticks(&m, 600);
    feed((const uint8_t *)"FA00014074000;", 14);   /* the radio reports */
    modes_d_serial_poll(&m);
    ticks(&m, 400);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(1, occurrences(fk.com, fk.com_len, "PS;"));   /* not while it talks */
    ticks(&m, 600);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(2, occurrences(fk.com, fk.com_len, "PS;"));
}

/* CAT passes unchanged in both directions; only the radio's power stays with the radio unit. With MODES_D_CTRL_FILTER the
 * mode 18 translator applies. */
static void ctrl_cat_passes_unchanged_unless_filtered(void)
{
    struct modes_d m;
    char out[64], frame[39];

    setup(&m, MODES_D_CTRL, true, 57600);          /* control unit */
    CHECK_EQ_INT(8, tr(&m, true, "SM00012;", out));
    CHECK_EQ_STR("SM00012;", out);
    CHECK_EQ_INT(0, fk.com_len);                   /* no S-meter written as RF gain */
    if_frame(frame, true);
    CHECK_EQ_INT(38, tr(&m, true, frame, out));
    CHECK_EQ_INT(0, fk.udp_len);                   /* no RIT conversion */
    CHECK_EQ_INT(2, tr(&m, true, "?;", out));
    CHECK_EQ_INT(4, tr(&m, true, "PS1;", out));    /* the controller sees the radio's power state */
    CHECK_EQ_INT(3, tr(&m, false, "RA;", out));
    CHECK_EQ_STR("RA;", out);
    CHECK_EQ_INT(4, tr(&m, false, "PS1;", out));

    setup(&m, MODES_D_CTRL, false, 57600);         /* radio unit */
    m.remote_init_done = true;
    CHECK_EQ_INT(0, tr(&m, true, "PS0;", out));    /* the controller cannot switch the radio off ... */
    CHECK(m.remote_init_done);                     /* ... so the radio unit keeps polling */
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER;
    CHECK_EQ_INT(0, tr(&m, true, "PS0;", out));    /* the same with the filter */
    CHECK(m.remote_init_done);
    CHECK_EQ_INT(0, tr(&m, false, "PS0;", out));   /* the radio's own PS0; still ends the remote init */
    CHECK(!m.remote_init_done);
    m.cfg.ts590_pass = 0;
    CHECK_EQ_INT(6, tr(&m, true, "RG100;", out));
    CHECK_EQ_INT(8, tr(&m, false, "SM00012;", out));
    CHECK_EQ_INT(8, tr(&m, false, "SM00012;", out));   /* no de-duplication */

    setup(&m, MODES_D_CTRL, true, 57600);
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER;        /* filtered like mode 18 */
    CHECK_EQ_INT(0, tr(&m, true, "SM00012;", out));
    CHECK(occurrences(fk.com, fk.com_len, "RG159;") == 1);
}

/* Exercise both endpoints and their existing raw CAT datagram path. */
static void ctrl_rtp_mute_peer(void)
{
    struct modes_d control, radio;
    struct fake control_io, radio_io;
    setup(&control, MODES_D_CTRL, true, 9600);
    control_io = fk;
    control.hal.ctx = &control_io;
    setup(&radio, MODES_D_CTRL, false, 9600);
    radio_io = fk;
    radio.hal.ctx = &radio_io;
    control.cfg.ts590_pass = MODES_D_CTRL_FILTER;
    radio.cfg.ts590_pass = MODES_D_CTRL_FILTER;

    memcpy(control_io.in, "RRM1;RRM;RRM0;RRM2;", 19);
    control_io.in_len = 19;
    for (unsigned i = 0; i < 3; ++i) {
        control_io.udp_len = radio_io.udp_len = 0;
        modes_d_serial_poll(&control);
        CHECK_EQ_INT(i == 1 ? 4 : 5, control_io.udp_len);
        CHECK(!control_io.rtp_override);
        uint8_t packet[MODES_D_BUF] = {0};
        memcpy(packet + 1, control_io.udp, control_io.udp_len);
        if (i == 2) radio_io.saved_off = true;
        modes_d_udp_rx(&radio, packet, control_io.udp_len + 1);
        CHECK_EQ_INT(0, radio_io.com_len);
        CHECK_EQ_INT(6, radio_io.udp_len);
        memcpy(packet + 1, radio_io.udp, radio_io.udp_len);
        modes_d_udp_rx(&control, packet, radio_io.udp_len + 1);
    }
    CHECK_EQ_INT(18, control_io.com_len);
    CHECK(memcmp(control_io.com, "RRM11;RRM11;RRM01;", 18) == 0);
    CHECK(!radio_io.rtp_override);
    unsigned sent = control_io.udp_msgs;
    modes_d_serial_poll(&control); /* malformed */
    CHECK_EQ_INT(sent, control_io.udp_msgs);

    uint8_t oversized[260];
    memset(oversized, 'A', sizeof oversized);
    memcpy(oversized, "RRM", 3);
    oversized[sizeof oversized - 1] = ';';
    memcpy(control_io.in, oversized, sizeof oversized);
    control_io.in_len = sizeof oversized;
    control_io.in_pos = 0;
    modes_d_serial_poll(&control);
    CHECK_EQ_INT(sent, control_io.udp_msgs);
    memcpy(control_io.in, "FA;", 3);
    control_io.in_len = 3;
    control_io.in_pos = 0;
    modes_d_serial_poll(&control);
    CHECK_EQ_INT(sent + 1, control_io.udp_msgs);

    static const uint8_t malformed[][12] = {
        {0, 'R','R','M','2',';'}, {0, 'R','R','M','1',';','F','A',';'},
        {0, 'F','A',';','R','R','M','1',';'}, {0, 'R','R','M'}
    };
    static const size_t lengths[] = {6, 9, 9, 4};
    sent = radio_io.udp_msgs;
    for (unsigned i = 0; i < sizeof lengths / sizeof lengths[0]; ++i)
        modes_d_udp_rx(&radio, malformed[i], lengths[i]);
    CHECK_EQ_INT(0, radio_io.com_len);
    CHECK_EQ_INT(sent, radio_io.udp_msgs);
    uint8_t huge[MODES_D_UDP_MAX + 1] = {0, 'R', 'R', 'M'};
    modes_d_udp_rx(&radio, huge, sizeof huge);
    CHECK_EQ_INT(0, radio_io.com_len);

    control.in.call_state = 0;
    memcpy(control_io.in, "RRM1;", 5);
    control_io.in_len = 5;
    control_io.in_pos = 0;
    sent = control_io.udp_msgs;
    modes_d_serial_poll(&control);
    CHECK_EQ_INT(sent, control_io.udp_msgs);
}

/* A controller keeps polling after its PS0;: the control unit holds the link down until the controller's PS1;, and a connection
 * request overrides it. */
static void ctrl_controller_power_off_holds_link_down(void)
{
    struct modes_d m;

    setup(&m, MODES_D_CTRL, true, 57600);
    feed((const uint8_t *)"PS1;", 4);
    modes_d_serial_poll(&m);
    CHECK(m.radio_on);
    periodic(&m, 1);                               /* call up: init starts */
    feed((const uint8_t *)"PS0;", 4);
    modes_d_serial_poll(&m);
    feed((const uint8_t *)"FA;", 3);               /* the controller polls on */
    modes_d_serial_poll(&m);
    CHECK(!m.radio_on);
    CHECK(m.ctrl_off);
    periodic(&m, 10);
    CHECK(fk.hangups >= 1);

    m.in.call_state = 0;                           /* call down */
    feed((const uint8_t *)"FA;", 3);
    modes_d_serial_poll(&m);
    periodic(&m, 40);
    CHECK_EQ_INT(0, fk.calls);                     /* no new call on the polls */
    feed((const uint8_t *)"PS1;", 4);
    modes_d_serial_poll(&m);
    CHECK(m.radio_on && !m.ctrl_off);
    periodic(&m, 40);
    CHECK_EQ_INT(1, fk.calls);

    m.ctrl_off = true;                             /* a connection request clears the hold */
    m.radio_on = false;
    m.in.wake = true;
    periodic(&m, 1);
    CHECK(!m.ctrl_off);

    setup(&m, MODES_D_TS590, true, 57600);         /* mode 18: a later frame brings the radio back */
    feed((const uint8_t *)"PS0;FA;", 7);
    modes_d_serial_poll(&m);
    modes_d_serial_poll(&m);
    CHECK(m.radio_on && !m.ctrl_off);
}

/* What the radio reports follows the radio's AI answer and the controller's AI set; it is forgotten when the radio unit has to
 * power the radio again. */
static void ctrl_ai_tracking(void)
{
    struct modes_d m;
    char out[16];

    setup(&m, MODES_D_CTRL, false, 57600);
    CHECK_EQ_INT(4, tr(&m, true, "AI2;", out));    /* the controller's set reaches the radio */
    CHECK(m.ai_auto);
    CHECK_EQ_INT(4, tr(&m, false, "AI0;", out));   /* the radio's answer */
    CHECK(!m.ai_auto);
    CHECK_EQ_INT(4, tr(&m, false, "AI4;", out));
    CHECK(m.ai_auto);
    CHECK_EQ_INT(3, tr(&m, true, "AI;", out));     /* a query changes nothing */
    CHECK(m.ai_auto);
    m.radio_on = false;
    periodic(&m, 1);                               /* the radio unit powers the radio again */
    CHECK(!m.ai_auto);
}

/* Unfiltered mode 20 keeps the link's own jobs: the PS; query passes while a PS set is not written, and an antenna tune on the
 * control unit still pauses the radio unit's polling. */
static void ctrl_keeps_power_query_and_auto_tune(void)
{
    struct modes_d m;
    char out[16];

    setup(&m, MODES_D_CTRL, false, 57600);
    CHECK_EQ_INT(3, tr(&m, true, "PS;", out));
    CHECK_EQ_INT(0, tr(&m, true, "PS1;", out));
    setup(&m, MODES_D_CTRL, true, 57600);
    CHECK_EQ_INT(6, tr(&m, false, "AC111;", out));
    CHECK(occurrences(fk.udp, fk.udp_len, "AUTO TUNE") == 1);
}

/* Mode 18 is the twin filter whatever the option byte holds: every bit of it changes nothing, in any direction. */
static void ts590_ignores_the_option_byte(void)
{
    static const char *const frames[] = {"SM00012;", "SM0;", "RG128;", "BY00;", "BY;", "FV1.04;", "VS3;", "PS1;", "PS0;",
                                         "RA;", "RM;", "PA;", "?;", "ID023;", "IF;", "AI2;", "AC111;"};
    char a[48], b[48], frame[39];
    if_frame(frame, true);
    for (unsigned dir = 0; dir < 4; ++dir) {
        for (size_t i = 0; i <= sizeof frames / sizeof frames[0]; ++i) {
            const char *f = i < sizeof frames / sizeof frames[0] ? frames[i] : frame;
            struct modes_d m1, m2;
            setup(&m1, MODES_D_TS590, dir & 1u, 4800);
            m1.radio_on = true;
            const size_t n1 = tr(&m1, dir & 2u, f, a);
            const size_t udp1 = fk.udp_len, com1 = fk.com_len;
            setup(&m2, MODES_D_TS590, dir & 1u, 4800);
            m2.radio_on = true;
            m2.cfg.ts590_pass = MODES_D_TS590_OPTION_MASK;
            const size_t n2 = tr(&m2, dir & 2u, f, b);
            CHECK_EQ_INT(n1, n2);
            CHECK_EQ_STR(a, b);
            CHECK_EQ_INT(udp1, fk.udp_len);
            CHECK_EQ_INT(com1, fk.com_len);
            CHECK_EQ_INT(m1.remote_init_done, m2.remote_init_done);
            CHECK_EQ_INT(m1.sg, m2.sg);
        }
    }
}

/* The radio's power state reaches the controller with STATUS (ARCI starts its session on PS1;). */
static void ts590_pt_status_power(void)
{
    struct modes_d m;
    char out[64];

    pt_setup(&m, true);
    CHECK_EQ_INT(0, tr(&m, true, "PS1;", out));       /* mode 18 filter: the panel keeps the radio's PS to itself */
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_STATUS;
    CHECK_EQ_INT(4, tr(&m, true, "PS1;", out));
    CHECK_EQ_STR("PS1;", out);
    m.remote_init_done = true;
    CHECK_EQ_INT(4, tr(&m, true, "PS0;", out));       /* PS0 passes and still ends the remote init */
    CHECK(!m.remote_init_done);
    CHECK_EQ_INT(0, tr(&m, false, "PS1;", out));      /* the controller's own PS1 is still rate limited (radio_on off) */
    m.ps_hold_ms = 5000;
    CHECK_EQ_INT(3, tr(&m, false, "PS;", out));       /* bare PS; query from controller passes even during hold-off */
    CHECK_EQ_STR("PS;", out);

    pt_setup(&m, false);                       /* radio unit: periodic PS1; stays throttled to once per 10 s */
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_STATUS;
    m.radio_on = true;
    CHECK_EQ_INT(4, tr(&m, false, "PS1;", out));
    CHECK_EQ_INT(0, tr(&m, false, "PS1;", out));
    CHECK_EQ_INT(3, tr(&m, true, "PS;", out));        /* bare PS; query from controller passes and clears the hold-off */
    CHECK_EQ_STR("PS;", out);
    CHECK_EQ_INT(4, tr(&m, false, "PS1;", out));      /* immediate reply goes back */
}

static void ts590_pt_readonly_direction(void)
{
    struct modes_d m;
    char out[64];

    pt_setup(&m, false);
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_READONLY;
    CHECK_EQ_INT(6, tr(&m, false, "ID023;", out));    /* radio reply passes and still sets SG */
    CHECK(m.sg);
    CHECK_EQ_INT(5, tr(&m, false, "BY00;", out));
    CHECK_EQ_INT(7, tr(&m, false, "FV1.04;", out));
    CHECK_EQ_INT(4, tr(&m, false, "VS3;", out));
    CHECK_EQ_INT(3, tr(&m, true, "BY;", out));        /* query from the controller */
    pt_setup(&m, true);
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_READONLY;
    CHECK_EQ_INT(6, tr(&m, true, "ID023;", out));     /* to the controller, SG not taken from the remote radio */
    CHECK(!m.sg);
    CHECK_EQ_INT(5, tr(&m, true, "BY00;", out));
    CHECK_EQ_INT(3, tr(&m, false, "BY;", out));       /* bare queries from the controller go out */
    CHECK_EQ_INT(3, tr(&m, false, "FV;", out));
    CHECK_EQ_INT(7, tr(&m, false, "MR0000;", out));
    CHECK_EQ_INT(4, tr(&m, false, "VS3;", out));
    CHECK_EQ_INT(0, tr(&m, false, "BY00;", out));     /* replies from the controller stay filtered */
    CHECK_EQ_INT(0, tr(&m, false, "ID023;", out));
    CHECK(m.sg);                                      /* the controller's own ID sets SG as before */
}

static void ts590_pt_queries(void)
{
    struct modes_d m;
    char out[64];

    pt_setup(&m, true);
    CHECK_EQ_INT(4, tr(&m, false, "RM;", out));       /* bare RM/PA queries come out mangled */
    CHECK_EQ_STR("RM;;", out);
    CHECK_EQ_INT(3, tr(&m, false, "RA;", out));       /* short RA; never emits an embedded NUL byte in mode 20 */
    CHECK_EQ_STR("RA;", out);
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_QUERIES;
    CHECK_EQ_INT(3, tr(&m, false, "RM;", out));
    CHECK_EQ_STR("RM;", out);
    CHECK_EQ_INT(3, tr(&m, false, "RA;", out));
    CHECK_EQ_STR("RA;", out);
    CHECK_EQ_INT(3, tr(&m, false, "PA;", out));
    CHECK_EQ_INT(4, tr(&m, false, "RM1000000;", out)); /* replies are still cut to set commands */
    CHECK_EQ_STR("RM1;", out);
}

static void ts590_pt_errors_toward_controller_only(void)
{
    struct modes_d m;
    char out[64];

    pt_setup(&m, false);
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_ERRORS;
    CHECK_EQ_INT(2, tr(&m, false, "?;", out));
    CHECK(strstr(fk.logs, "TS-590 rejected a command") != NULL);    /* still logged */
    pt_setup(&m, true);
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_ERRORS;
    CHECK_EQ_INT(2, tr(&m, true, "?;", out));
    CHECK_EQ_INT(0, tr(&m, false, "?;", out));        /* never from the controller to the radio */
}

/* All groups on: the twin features that do not filter keep working. */
static void ts590_pt_all_keeps_features(void)
{
    struct modes_d m;
    char out[64];

    pt_setup(&m, true);
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_ALL;
    CHECK_EQ_INT(0, tr(&m, true, "INIT DONE", out));
    CHECK(m.remote_init_done);
    m.radio_on = true;
    CHECK_EQ_INT(4, tr(&m, false, "PS1;", out));      /* PS throttle unchanged */
    CHECK_EQ_INT(0, tr(&m, false, "PS1;", out));
    CHECK_EQ_INT(14, tr(&m, false, "FA00014200000;", out));
    CHECK_EQ_INT(14, tr(&m, false, "FB00014200000;", out));
    CHECK(fk.udp_len >= 3 && memcmp(fk.udp + fk.udp_len - 3, "VV;", 3) == 0);
    pt_setup(&m, false);
    m.cfg.ts590_pass = MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_ALL;
    CHECK_EQ_INT(4, tr(&m, true, "GC1;", out));
    CHECK(fk.com_len == 4 && memcmp(fk.com, "GC3;", 4) == 0);
}

static void ts590_if_rit_replay(void)
{
    struct modes_d m;
    setup(&m, 18, true, 4800);
    /* 'IF' + 11 freq + 4 step + sign + 5 digits + RIT + XIT + ... (37 bytes) */
    char msg[] = "IF00014200000" "0000" "+00123" "1" "0" "000000000000" ";";
    char out[64];
    CHECK_EQ_INT(0, tr(&m, false, msg, out));
    CHECK_EQ_INT(10, m.beep_restore);
    CHECK(memcmp(fk.com, "EX0030000;", 10) == 0);
    CHECK_EQ_STR("EX00300000;RC;RU00123;", (char *)fk.udp) ;
    /* a second IF while the beep is silenced skips the beep prefix */
    fk.udp_len = 0;
    memset(fk.udp, 0, 32);
    CHECK_EQ_INT(0, tr(&m, false, msg, out));
    CHECK(memcmp(fk.udp, "RC;RU00123;", 11) == 0);
    /* RIT and XIT both off: dropped silently */
    char off[] = "IF00014200000" "0000" "+00123" "0" "0" "000000000000" ";";
    fk.udp_len = 0;
    CHECK_EQ_INT(0, tr(&m, false, off, out));
    CHECK_EQ_INT(0, fk.udp_len);
    /* radio site drops IF altogether */
    setup(&m, 18, false, 4800);
    CHECK_EQ_INT(0, tr(&m, false, msg, out));
    CHECK_EQ_INT(0, fk.udp_len);
}

static void ts590_fa_fb_equal_sends_vv(void)
{
    struct modes_d m;
    char out[64];
    setup(&m, 18, true, 4800);
    CHECK_EQ_INT(14, tr(&m, false, "FA00014200000;", out));
    CHECK_EQ_INT(14200000, (int)m.freq_a);
    CHECK_EQ_INT(0, fk.udp_len);
    CHECK_EQ_INT(14, tr(&m, false, "FB00000000000;", out));
    CHECK_EQ_INT(0, fk.udp_len);
    CHECK_EQ_INT(14, tr(&m, false, "FB00014200000;", out));
    CHECK_EQ_INT(3, fk.udp_len);
    CHECK(memcmp(fk.udp, "VV;", 3) == 0);
}

static void ts590_serial_filters_and_forwards(void)
{
    struct modes_d m;
    setup(&m, 18, true, 4800);
    const uint8_t rx[] = {'F', 'A', '\r', '\n', 0x80, '0', '0', '1', ';'};
    feed(rx, sizeof rx);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(6, fk.udp_len);              /* CR, LF and the 0x80 byte are dropped: "FA001;" */
    CHECK(memcmp(fk.udp, "FA001;", 6) == 0);
}

static void ts590_serial_message(void)
{
    struct modes_d m;
    setup(&m, 18, true, 4800);
    m.remote_init_done = true;
    const uint8_t rx[] = {'M', 'D', '2', '\r', ';', 'X'};
    feed(rx, sizeof rx);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(4, fk.udp_len);
    CHECK(memcmp(fk.udp, "MD2;", 4) == 0);
    CHECK(m.radio_on);
    CHECK(m.data_seen);
    CHECK_EQ_INT(0, m.rx_count);
    /* power-off answer */
    fk.in_len = fk.in_pos = 0;
    const uint8_t off[] = {'P', 'S', '0', ';'};
    feed(off, sizeof off);
    modes_d_serial_poll(&m);
    CHECK(!m.radio_on);
    /* poll: PS; every second */
    fk.com_len = 0;
    m.tx_age_ms = 1000;
    modes_d_serial_poll(&m);
    CHECK(memcmp(fk.com, "PS;", 3) == 0);
    /* the radio-site unit forwards the raw message to the antenna switch */
    setup(&m, 18, false, 4800);
    const uint8_t fb[] = {'F', 'B', '1', ';'};
    feed(fb, sizeof fb);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(4, fk.sw_len);
}

static void ts590_timeout_clears_radio_on(void)
{
    struct modes_d m;
    setup(&m, 18, true, 4800);
    m.remote_init_done = true;
    m.radio_on = true;
    ticks(&m, 5001);
    modes_d_serial_poll(&m);
    CHECK(!m.radio_on);
    CHECK(strstr(fk.logs, "TS-590 not answering") != NULL);
}

static void ts590_udp_antenna_follow_up(void)
{
    struct modes_d m;
    setup(&m, 18, false, 4800);
    uint8_t an[] = {0, 'A', 'N', '2', 'x', 'x', ';', ';'};
    modes_d_udp_rx(&m, an, sizeof an);        /* remembered, forwarded */
    uint8_t fa[] = {0, 'F', 'A', '0', '0', '0', '1', '4', '2', '0', '0', '0', '0', '0', ';'};
    fk.com_len = 0;
    modes_d_udp_rx(&m, fa, sizeof fa);
    CHECK(memcmp(fk.com + sizeof fa - 1, "AN2xx;", 6) == 0);
    CHECK_EQ_INT(0, m.ant_pending[0]);
}

static void ts590_cp_master_init_sequence(void)
{
    struct modes_d m;
    setup(&m, 18, true, 4800);
    m.in.call_state = 2;
    m.hold = 0;
    m.in.p125 = false;
    modes_d_periodic(&m);                     /* first pass: audio coding, init delay 25 */
    CHECK_EQ_INT(1, fk.codec_cfg);
    CHECK_EQ_INT(25, m.init_delay);
    m.radio_on = true;
    CHECK_EQ_INT(0, fk.com_len);
    for (int i = 0; i < 24; ++i) modes_d_periodic(&m);
    CHECK_EQ_INT(0, fk.com_len);              /* delay counted down */
    modes_d_periodic(&m);
    CHECK_EQ_STR("AI0;AI0;AI0;", (const char *)fk.com);
    for (int i = 1; i < 56; ++i) modes_d_periodic(&m);
    CHECK_EQ_INT(56, m.init_index);
    CHECK(fk.com[fk.com_len - 1] == ';');
    CHECK(memcmp(fk.com + fk.com_len - 4, "VS0;", 4) == 0);
    size_t after_table = fk.com_len;
    /* EX scan starts at 3 and skips 0x3d/0x3e (S model) */
    modes_d_periodic(&m);
    CHECK(memcmp(fk.com + after_table, "EX0030000;", 10) == 0);
    for (int i = 0; i < 0x50 - 3 + 1; ++i) modes_d_periodic(&m);
    CHECK(strstr((char *)fk.com, "EX0600000;") != NULL);
    CHECK(strstr((char *)fk.com, "EX0610000;") == NULL);
    CHECK(strstr((char *)fk.com, "EX0620000;") == NULL);
    CHECK(strstr((char *)fk.com, "EX0800000;") != NULL);
    /* 20 brightness flashes, then INIT DONE and AI2 */
    for (int i = 0; i < 25; ++i) modes_d_periodic(&m);
    CHECK_EQ_INT(0x16, m.init_phase);
    CHECK(memcmp(fk.udp + fk.udp_len - 9, "INIT DONE", 9) == 0);
    CHECK(memcmp(fk.com + fk.com_len - 12, "AI2;AI2;AI2;", 12) == 0);
}

static void ts590_rs_init_and_power(void)
{
    struct modes_d m;
    setup(&m, 18, false, 4800);
    m.in.call_state = 2;
    modes_d_periodic(&m);                     /* radio off: power on command */
    CHECK(fk.power_key);
    CHECK_EQ_STR("PS1;PS;", (const char *)fk.com);
    CHECK_EQ_INT(5, m.init_delay);
    m.radio_on = true;
    for (int i = 0; i < 6; ++i) modes_d_periodic(&m);
    CHECK(strstr((char *)fk.com, "AI0;AI0;AI0;") != NULL);
    CHECK(memcmp(fk.udp, "REINIT", 6) == 0);
    /* hang-up: power off command twice */
    fk.com_len = 0;
    m.in.call_state = 0;
    modes_d_periodic(&m);
    CHECK_EQ_INT(8, fk.com_len);
    CHECK(memcmp(fk.com, "PS0;PS0;", 8) == 0);
    CHECK(!fk.power_key);
    CHECK(!m.radio_on);
}

static void ts590_init_table_matches_reference(void)
{
    CHECK_EQ_STR("AI0;AI0;AI0;", modes_d_ts590_init_string(0));
    CHECK_EQ_STR("EX0020000;", modes_d_ts590_init_string(3));
    CHECK_EQ_STR("VS0;", modes_d_ts590_init_string(55));
    CHECK(modes_d_ts590_init_string(56) == NULL);
}

/* ---- mode 19 ---- */

static void ic8100_serial_to_udp(void)
{
    struct modes_d m;
    setup(&m, 19, false, 19200);
    const uint8_t civ[] = {0xfe, 0xfe, 0xe0, 0x94, 0x03, 0xfd, 0xfe, 0xfe, 0x01};
    feed(civ, sizeof civ);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(3, fk.udp_len);              /* content between the preamble and FD */
    CHECK(memcmp(fk.udp, civ + 2, 3) == 0);
    CHECK_EQ_INT(MODES_D_HDR_CAT, fk.last_hdr);
    CHECK_EQ_INT(3, fk.sw_len);
    /* partial frame survives to the next pass */
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(1, m.rx_count);
}

static void ic8100_special_frames_on_panel(void)
{
    struct modes_d m;
    setup(&m, 19, true, 19200);
    const uint8_t f0[] = {0xfe, 0xf0, 0xfd};
    feed(f0, sizeof f0);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(1, m.connect_event);
    CHECK_EQ_INT(50, m.event_guard);
    fk.in_len = fk.in_pos = 0;
    const uint8_t on[] = {0xfe, 0xfe, 0x08, 0x80, 0xfd};
    feed(on, sizeof on);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(22, m.event_guard);
    /* power-off request needs the guard to have expired */
    fk.in_len = fk.in_pos = 0;
    const uint8_t off[] = {0xfe, 0xfe, 0x08, 0x00, 0xfd};
    feed(off, sizeof off);
    m.connect_event = 0;
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(0, m.connect_event);
    m.event_guard = 0;
    fk.in_len = fk.in_pos = 0;
    feed(off, sizeof off);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(0x20, m.connect_event);
    CHECK(m.data_seen);
}

static void ic8100_udp_to_radio(void)
{
    struct modes_d m;
    setup(&m, 19, false, 19200);
    const uint8_t dg[] = {0, 0xfe, 0xe0, 0x94, 0x03, 0xfd, 0xaa};
    modes_d_udp_rx(&m, dg, sizeof dg);
    const uint8_t want[] = {0xfe, 0xe0, 0x94, 0x03, 0xfd};
    CHECK_EQ_INT(5, fk.com_len);
    CHECK(memcmp(fk.com, want, 5) == 0);
    CHECK_EQ_INT(180, fk.cat_alive);
    const uint8_t bad[] = {0, 0x01, 0x02};
    fk.com_len = 0;
    modes_d_udp_rx(&m, bad, sizeof bad);
    CHECK_EQ_INT(0, fk.com_len);
    /* not in call: dropped */
    m.in.call_state = 0;
    modes_d_udp_rx(&m, dg, sizeof dg);
    CHECK_EQ_INT(0, fk.com_len);
}

static void ic8100_periodic_panel_event_machine(void)
{
    struct modes_d m;
    setup(&m, 19, true, 19200);
    m.in.call_state = 0;
    m.hold = 0;
    m.connect_event = 1;                      /* radio switched on at the head */
    modes_d_periodic(&m);
    CHECK_EQ_INT(1, fk.calls);
    CHECK_EQ_INT(0, m.connect_event);
    CHECK_EQ_INT(30, m.hold);

    m.in.call_state = 2;
    m.hold = 0;
    modes_d_periodic(&m);
    CHECK(m.link_wanted);
    CHECK_EQ_INT(1, fk.codec_cfg);
    m.connect_event = 0x20;                   /* off request: counts down 3 s, hangs up on reaching 2 */
    for (int i = 0; i < 29; ++i) modes_d_periodic(&m);
    CHECK_EQ_INT(3, m.connect_event);
    CHECK_EQ_INT(0, fk.hangups);
    modes_d_periodic(&m);
    CHECK_EQ_INT(1, fk.hangups);
    CHECK_EQ_INT(0, m.connect_event);
    CHECK_EQ_INT(5, m.hold);
    CHECK(!m.link_wanted);

    /* "RemoteDisconnect" from the radio side sets the same event */
    m.hold = 0;
    modes_d_sip_data(&m, "RemoteDisconnect");
    CHECK_EQ_INT(2, m.connect_event);
    CHECK_EQ_INT(1, fk.remote_disc);
}

static void ic8100_periodic_radio_site_power_key(void)
{
    struct modes_d m;
    setup(&m, 19, false, 19200);
    m.in.call_state = 2;
    modes_d_periodic(&m);
    CHECK(fk.power_key);
    m.in.call_state = 0;
    modes_d_periodic(&m);
    CHECK(!fk.power_key);
    CHECK_EQ_INT(0, fk.cat_alive);
    m.in.call_state = 3;
    modes_d_periodic(&m);
    CHECK_EQ_INT(1, fk.answers);
    CHECK(fk.power_key);
    m.in.call_state = 6;
    modes_d_periodic(&m);
    CHECK(!fk.power_key);
    CHECK_EQ_INT(0x0f0f, fk.led1);
}

/* ---- SIP radio data ---- */

static void sip_power_override_modes_15_16(void)
{
    struct modes_d m;
    for (uint8_t mode = 15; mode <= 16; ++mode) {
        setup(&m, mode, false, 9600);
        m.in.p325 = true;
        modes_d_sip_data(&m, "ONOFF1");
        CHECK(fk.power_key);
        CHECK_EQ_INT(180, fk.cat_alive);
        modes_d_sip_data(&m, "ONOFF0");
        CHECK(!fk.power_key);
        CHECK_EQ_INT(0, fk.v8_start);
        /* with the radio already off the body falls through and is ignored */
        fk.power_key = true;
        m.in.p325 = false;
        modes_d_sip_data(&m, "ONOFF0");
        CHECK(fk.power_key);
    }
    /* modes 17..19 do not know ONOFF */
    setup(&m, 17, false, 9600);
    m.in.p325 = true;
    modes_d_sip_data(&m, "ONOFF1");
    CHECK(!fk.power_key);
}

static void sip_eight_volt_bodies(void)
{
    struct modes_d m;
    setup(&m, 15, false, 9600);
    modes_d_sip_data(&m, "8VOn");
    CHECK_EQ_INT(1, fk.v8_start);
    CHECK(!fk.v8_fsk);
    modes_d_sip_data(&m, "8VOnFSK");
    CHECK_EQ_INT(2, fk.v8_start);
    CHECK(fk.v8_fsk);
    modes_d_sip_data(&m, "8VOff");
    CHECK_EQ_INT(1, fk.v8_stop);
    modes_d_sip_data(&m, "garbage");
    CHECK_EQ_INT(2, fk.v8_start);

    setup(&m, 15, true, 9600);
    modes_d_sip_data(&m, "8VOn");
    CHECK(fk.p326_out);
    modes_d_sip_data(&m, "8VOff");
    CHECK(!fk.p326_out);
    CHECK_EQ_INT(0, fk.v8_start);

    /* the FTM-350 control panel has no 8V line handling */
    setup(&m, 17, true, 9600);
    modes_d_sip_data(&m, "8VOn");
    CHECK(!fk.p326_out);

    /* mode 18/19 radio site does not reload the activity watchdog from SIP */
    setup(&m, 18, false, 4800);
    modes_d_sip_data(&m, "8VOn");
    CHECK_EQ_INT(0, fk.cat_alive);
    CHECK_EQ_INT(1, fk.v8_start);
}

static void sip_clears_error_led(void)
{
    struct modes_d m;
    setup(&m, 19, false, 19200);
    m.err_led_pending = true;
    modes_d_sip_data(&m, "x");
    CHECK(!m.err_led_pending);
    CHECK_EQ_INT(0xffff, fk.led1);
    m.err_led_pending = true;
    m.in.call_state = 0;
    modes_d_sip_data(&m, "x");
    CHECK_EQ_INT(0, fk.led1);
}

/* ---- model classification ---- */

static void yaesu_id_classification(void)
{
    CHECK_EQ_INT(MODES_D_YAESU_FT9000, modes_d_yaesu_classify_id("ID0100;"));
    CHECK_EQ_INT(MODES_D_YAESU_FT9000, modes_d_yaesu_classify_id("ID0199;"));
    CHECK_EQ_INT(MODES_D_YAESU_FT950, modes_d_yaesu_classify_id("ID0310;"));
    CHECK_EQ_INT(MODES_D_YAESU_FT950, modes_d_yaesu_classify_id("ID0349;"));
    CHECK_EQ_INT(MODES_D_YAESU_FT5000, modes_d_yaesu_classify_id("ID0350;"));
    CHECK_EQ_INT(MODES_D_YAESU_FT5000, modes_d_yaesu_classify_id("ID0399;"));
    CHECK_EQ_INT(MODES_D_YAESU_FT450, modes_d_yaesu_classify_id("ID0241;"));
    CHECK_EQ_INT(MODES_D_YAESU_FT450, modes_d_yaesu_classify_id("ID0250;"));
    CHECK_EQ_INT(MODES_D_YAESU_FT2000, modes_d_yaesu_classify_id("ID0251;"));
    CHECK_EQ_INT(MODES_D_YAESU_FT2000, modes_d_yaesu_classify_id("ID0400;"));
    CHECK_EQ_INT(MODES_D_YAESU_NONE, modes_d_yaesu_classify_id("FA0;"));
}

static void eight_volt_status_once_per_pass(void)
{
    struct modes_d m;
    setup(&m, 18, true, 9600);
    modes_d_periodic(&m);
    CHECK_EQ_INT(1, fk.v8_stat);
    setup(&m, 17, true, 9600);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(0, fk.v8_stat);
    setup(&m, 15, false, 9600);
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(1, fk.v8_stat);
}

static void ts590_error_led_reissued_every_pass(void)
{
    struct modes_d m;
    setup(&m, 18, true, 9600);
    m.in.call_state = 6;
    modes_d_periodic(&m);
    modes_d_periodic(&m);
    CHECK_EQ_INT(2, fk.led1_calls);
    CHECK_EQ_INT(MODES_D_LED_ERROR, fk.led1);
}

static void ic8100_radio_site_error_led_once(void)
{
    struct modes_d m;
    setup(&m, 19, false, 9600);
    m.in.call_state = 6;
    modes_d_periodic(&m);
    modes_d_periodic(&m);
    CHECK_EQ_INT(1, fk.led1_calls);
    CHECK_EQ_INT(MODES_D_LED_ERROR, fk.led1);
}

static void ft857_unpowered_keeps_rx_count(void)
{
    struct modes_d m;
    setup(&m, 15, false, 9600);
    m.in.p325 = false;
    m.rx_count = 3;
    modes_d_serial_poll(&m);
    CHECK_EQ_INT(3, m.rx_count);
}

int main(void)
{
    RUN(init_rejects_other_modes);
    RUN(ft857_queue_rules);
    RUN(ft857_block_handshake_radio_site);
    RUN(ft857_block_frame_from_radio);
    RUN(ft857_unpowered_clears_state);
    RUN(ft857_frame_mode);
    RUN(ft857_periodic_radio_site);
    RUN(leave_radio_on_power_key);
    RUN(leave_radio_on_power_line);
    RUN(ts590_call_restart_keeps_the_radio_on);
    RUN(ts590_call_restart_then_no_call_switches_off);
    RUN(ts590_call_end_switches_off);
    RUN(ft857_periodic_control_panel);
    RUN(ft100_framing);
    RUN(ftm350_control_panel_mute_tracking);
    RUN(ftm350_radio_site_generates_panel_frame);
    RUN(ftm350_periodic_wake_hangs_up);
    RUN(ts590_id_and_control);
    RUN(ts590_pass_and_truncate);
    RUN(ts590_radio_site_rules);
    RUN(ts590_pt_smeter);
    RUN(ts590_pt_rfgain_and_echo_filter);
    RUN(ts590_pt_status);
    RUN(ts590_pt_status_power);
    RUN(ts590_traces_each_radio_frame);
    RUN(ctrl_control_unit_sends_no_master_init);
    RUN(ctrl_radio_unit_polls_until_the_radio_reports);
    RUN(ctrl_cat_passes_unchanged_unless_filtered);
    RUN(ctrl_rtp_mute_peer);
    RUN(ctrl_controller_power_off_holds_link_down);
    RUN(ctrl_ai_tracking);
    RUN(ctrl_keeps_power_query_and_auto_tune);
    RUN(ts590_ignores_the_option_byte);
    RUN(ts590_pt_readonly_direction);
    RUN(ts590_pt_queries);
    RUN(ts590_pt_errors_toward_controller_only);
    RUN(ts590_pt_all_keeps_features);
    RUN(ts590_if_rit_replay);
    RUN(ts590_fa_fb_equal_sends_vv);
    RUN(ts590_serial_filters_and_forwards);
    RUN(ts590_serial_message);
    RUN(ts590_timeout_clears_radio_on);
    RUN(ts590_udp_antenna_follow_up);
    RUN(ts590_cp_master_init_sequence);
    RUN(ts590_rs_init_and_power);
    RUN(ts590_init_table_matches_reference);
    RUN(ic8100_serial_to_udp);
    RUN(ic8100_special_frames_on_panel);
    RUN(ic8100_udp_to_radio);
    RUN(ic8100_periodic_panel_event_machine);
    RUN(ic8100_periodic_radio_site_power_key);
    RUN(sip_power_override_modes_15_16);
    RUN(sip_eight_volt_bodies);
    RUN(sip_clears_error_led);
    RUN(yaesu_id_classification);
    RUN(eight_volt_status_once_per_pass);
    RUN(ts590_error_led_reissued_every_pass);
    RUN(ic8100_radio_site_error_led_once);
    RUN(ft857_unpowered_keeps_rx_count);
    return test_report("modes_d");
}
