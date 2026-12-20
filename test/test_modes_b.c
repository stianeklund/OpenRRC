/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for Program modes 5-9 wire sequences. */
#include <stdarg.h>

#include "io/ptt_marker.h"
#include "radio/modes_b.h"
#include "test.h"

#define LOG_MAX 2048

struct fake {
    /* inputs */
    uint8_t in[512];
    size_t in_len, in_pos;
    enum modes_b_call call;
    enum modes_b_call after_answer;
    bool pins[5];
    bool ptt_in;
    bool fsk;
    uint8_t peer_q;
    /* outputs */
    uint8_t out[512];
    size_t out_len;
    char log[LOG_MAX];
    bool pins_written[5];
    uint16_t led[2];
    bool tx_pin;
    int tx_begins, tx_ends;
};

static void logf_(struct fake *f, const char *fmt, ...)
{
    size_t n = strlen(f->log);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(f->log + n, LOG_MAX - n, fmt, ap);
    va_end(ap);
}

static int f_read(void *c)
{
    struct fake *f = c;
    return f->in_pos < f->in_len ? f->in[f->in_pos++] : -1;
}
static void f_write(void *c, uint8_t b)
{
    struct fake *f = c;
    f->out[f->out_len++] = b;
}
static void f_tx(void *c, bool begin)
{
    struct fake *f = c;
    if (begin) {
        ++f->tx_begins;
    } else {
        ++f->tx_ends;
    }
}
static void f_udp(void *c, enum modes_b_udp_kind k, const uint8_t *d, size_t n)
{
    struct fake *f = c;
    logf_(f, "udp%d[", (int)k);
    for (size_t i = 0; i < n; ++i) {
        logf_(f, "%s%02x", i ? " " : "", d[i]);
    }
    logf_(f, "];");
}
static enum modes_b_call f_state(void *c) { return ((struct fake *)c)->call; }
static void f_call(void *c) { logf_(c, "CALL;"); }
static void f_hangup(void *c) { logf_(c, "HANGUP;"); }
static enum modes_b_call f_answer(void *c)
{
    struct fake *f = c;
    logf_(f, "ANSWER;");
    f->call = f->after_answer;
    return f->call;
}
static void f_info(void *c, const char *t) { logf_(c, "INFO(%s);", t); }
static void f_force(void *c) { logf_(c, "FORCE6;"); }
static uint8_t f_peerq(void *c) { return ((struct fake *)c)->peer_q; }
static void f_audio(void *c, uint8_t q) { logf_(c, "AUDIO%u;", q); }
static void f_mute(void *c, bool m) { logf_(c, "MUTE%d;", m); }
static void f_led(void *c, unsigned i, uint16_t p)
{
    struct fake *f = c;
    f->led[i] = p;
}
static bool f_pin(void *c, enum modes_b_pin p) { return ((struct fake *)c)->pins[p]; }
static void f_pinw(void *c, enum modes_b_pin p, bool h)
{
    struct fake *f = c;
    f->pins[p] = h;
    f->pins_written[p] = true;
}
static void f_txpin(void *c, bool on) { ((struct fake *)c)->tx_pin = on; }
static bool f_ptt(void *c) { return ((struct fake *)c)->ptt_in; }
static bool f_fsk(void *c) { return ((struct fake *)c)->fsk; }
static void f_pulse(void *c, const uint8_t *s, size_t n, uint8_t extra)
{
    struct fake *f = c;
    logf_(f, "PULSE(n=%zu,first7=%02x,s8=%02x,x%u);", n, s[0], s[8], extra);
}

static void setup(struct modes_b *m, struct fake *f, enum modes_b_mode mode, bool panel, bool ic2725)
{
    struct modes_b_hal hal = {f,       f_read,  f_write, f_tx,    f_udp,  f_state, f_call,  f_hangup,
                              f_answer, f_info,  f_force, f_peerq, f_audio, f_mute, f_led,   f_pin,
                              f_pinw,  f_txpin, f_ptt,   f_fsk,   f_pulse, NULL};
    struct modes_b_config cfg = {mode, panel, ic2725, 7, 0xffff, 4, true, 0};
    memset(f, 0, sizeof *f);
    f->peer_q = 3;
    f->after_answer = MODES_B_CALL_IN_CALL;
    modes_b_init(m, &hal, &cfg);
}

static void feed(struct fake *f, const char *bytes, size_t n)
{
    memcpy(f->in, bytes, n);
    f->in_len = n;
    f->in_pos = 0;
}

static void clear(struct fake *f)
{
    f->log[0] = 0;
    f->out_len = 0;
    f->tx_begins = f->tx_ends = 0;
}

static void test_release_ticks(void)
{
    CHECK_EQ_INT(1, modes_b_ptt_release_ticks(20, 0));
    CHECK_EQ_INT(5, modes_b_ptt_release_ticks(20, 2));
    CHECK_EQ_INT(7, modes_b_ptt_release_ticks(20, 3));
}

static void test_pulse_frames_match_reference(void)
{
    /* symbol 7 is the only 3, and the two frames differ at index 8 and 28 */
    const uint8_t *on = ptt_marker_on;
    const uint8_t *off = ptt_marker_off;
    CHECK_EQ_INT(3, on[7]);
    CHECK_EQ_INT(3, off[7]);
    CHECK_EQ_INT(1, on[8]);
    CHECK_EQ_INT(0, off[8]);
    CHECK_EQ_INT(1, on[28]);
    CHECK_EQ_INT(0, off[28]);
    CHECK_EQ_INT(1, on[13]);
    CHECK_EQ_INT(1, off[13]);
    CHECK_EQ_INT(1, on[33]);
    CHECK_EQ_INT(1, off[33]);
}

/* ---- modes 5 and 8 ---------------------------------------------------- */

static void test_ts480_serial(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_TS480, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    feed(&f, "FA00014000000;\r", 15);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("udp0[46 41 30 30 30 31 34 30 30 30 30 30 30 3b 0d];", f.log);
    CHECK_EQ_INT(0, m.rx_len);

    /* not in call: dropped */
    clear(&f);
    f.call = MODES_B_CALL_IDLE;
    feed(&f, "ID;\r", 4);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("", f.log);

    /* one frame per call, the next one stays queued */
    f.call = MODES_B_CALL_IN_CALL;
    feed(&f, "A\rB\r", 4);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("udp0[41 0d];", f.log);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("udp0[41 0d];udp0[42 0d];", f.log);
}

static void test_ts480_overflow(void)
{
    struct modes_b m;
    struct fake f;
    uint8_t big[400];
    setup(&m, &f, MODES_B_TS480, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    memset(big, 'x', sizeof big);
    big[390] = '\r';
    memcpy(f.in, big, 391);
    f.in_len = 391;
    modes_b_serial_poll(&m);
    /* 250 bytes kept, CR appended: 251 bytes */
    CHECK(strstr(f.log, "udp0[") == f.log);
    size_t spaces = 0;
    for (const char *p = f.log; *p; ++p) {
        spaces += *p == ' ';
    }
    CHECK_EQ_INT(250, spaces);
}

static void test_ts480_panel_head_requests(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_TS480, true, false);
    f.call = MODES_B_CALL_IDLE;
    feed(&f, "01\r", 3);
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(1, m.conn_req);
    CHECK_EQ_INT(2, m.head_alive);
    feed(&f, "\x80" "A\r", 3);
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(1, m.conn_req);
    feed(&f, "00\r", 3);
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(0x11, m.conn_req);
    feed(&f, "0Z\r", 3);
    m.conn_req = 0;
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(0, m.conn_req);
}

static void test_ts480_panel_ticks(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_TS480, true, false);
    f.call = MODES_B_CALL_IDLE;
    m.cooldown = 0;
    m.conn_req = 1;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("CALL;", f.log);
    CHECK_EQ_INT(30, m.cooldown);
    CHECK(f.pins[MODES_B_PIN_P3_26]);
    CHECK_EQ_INT(0xffff, f.led[0]);
    CHECK_EQ_INT(0, f.led[1]);

    /* connected: PTT change goes over SIP, audio coding once */
    clear(&f);
    f.call = MODES_B_CALL_IN_CALL;
    f.ptt_in = true;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("INFO(PTT1);MUTE1;AUDIO7;", f.log);
    CHECK_EQ_INT(0xffff, f.led[1]);
    clear(&f);
    f.ptt_in = false;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("INFO(PTT0);MUTE0;", f.log);

    /* head sends "00\r": hang up 15 ticks later, once the cooldown is gone */
    m.cooldown = 0;
    m.conn_req = 0x11;
    clear(&f);
    for (int i = 0; i < 14; ++i) {
        modes_b_tick_100ms(&m);
        CHECK_EQ_INT(0, (int)strlen(f.log));
    }
    modes_b_tick_100ms(&m); /* 0x11 - 15 = 2 */
    CHECK_EQ_STR("HANGUP;", f.log);
    CHECK_EQ_INT(5, m.cooldown);
    CHECK_EQ_INT(0, m.conn_req);
}

static void test_ts480_panel_keepalive(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_TS480, true, false);
    f.call = MODES_B_CALL_IN_CALL;
    for (int i = 0; i < 9; ++i) {
        modes_b_tick_100ms(&m);
    }
    CHECK_EQ_INT(0, f.out_len);
    modes_b_tick_100ms(&m);
    CHECK_EQ_INT(2, f.out_len);
    CHECK_EQ_INT(0xff, f.out[0]);
    CHECK_EQ_INT(0x0d, f.out[1]);
}

static void test_ts480_panel_error_and_retry(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_TS480, true, false);
    f.call = MODES_B_CALL_ERROR;
    m.cooldown = 0;
    m.reconnect_wanted = true;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("CALL;", f.log);
    CHECK_EQ_INT(0xf0f, f.led[1]);
    /* ringing/other state with a request: error state forced first */
    clear(&f);
    f.call = (enum modes_b_call)3;
    m.cooldown = 0;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("FORCE6;CALL;", f.log);
    /* operator hang-up latch blocks automatic reconnects */
    clear(&f);
    f.call = MODES_B_CALL_ERROR;
    m.cooldown = 0;
    m.operator_hangup = true;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("", f.log);
}

static void test_ts480_radio(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_TS480, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    modes_b_tick_100ms(&m);
    CHECK_EQ_INT(3, f.out_len);
    CHECK_EQ_INT(0x30, f.out[0]);
    CHECK_EQ_INT(0x31, f.out[1]);
    CHECK_EQ_INT(0x0d, f.out[2]);
    modes_b_tick_100ms(&m);
    CHECK_EQ_INT(3, f.out_len); /* "radio on" only once */

    /* incoming ring */
    clear(&f);
    f.call = (enum modes_b_call)3;
    f.after_answer = MODES_B_CALL_IN_CALL;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("ANSWER;AUDIO3;", f.log);
    CHECK_EQ_INT(0, f.led[1]);

    /* error */
    clear(&f);
    f.call = MODES_B_CALL_ERROR;
    modes_b_tick_100ms(&m);
    CHECK_EQ_INT(0xf0f, f.led[1]);
}

static void test_ts480_udp(void)
{
    struct modes_b m;
    struct fake f;
    static const uint8_t d[] = {0, 'F', 'A', ';', '\r', 'x', 'y'};
    setup(&m, &f, MODES_B_TS480, true, false);
    f.call = MODES_B_CALL_IN_CALL;
    modes_b_udp_rx(&m, d, sizeof d);
    CHECK_EQ_INT(4, f.out_len);
    CHECK(memcmp(f.out, "FA;\r", 4) == 0);
    CHECK_EQ_INT(1, f.tx_begins);
    CHECK_EQ_INT(1, f.tx_ends);

    setup(&m, &f, MODES_B_TS480, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    modes_b_udp_rx(&m, d, sizeof d);
    CHECK(memcmp(f.out, "FA;\r", 4) == 0);
    CHECK_EQ_INT(0, f.tx_begins);
    CHECK_EQ_INT(0xb4, m.activity);

    /* a datagram without CR still ends in CR (deviation from the stale-buffer read) */
    clear(&f);
    static const uint8_t n[] = {0, 'I', 'D'};
    modes_b_udp_rx(&m, n, sizeof n);
    CHECK(memcmp(f.out, "ID\r", 3) == 0);

    /* not in call, or not type 0: dropped */
    clear(&f);
    f.call = MODES_B_CALL_IDLE;
    modes_b_udp_rx(&m, d, sizeof d);
    CHECK_EQ_INT(0, f.out_len);
    f.call = MODES_B_CALL_IN_CALL;
    static const uint8_t t3[] = {3, 'A', '\r'};
    modes_b_udp_rx(&m, t3, sizeof t3);
    CHECK_EQ_INT(0, f.out_len);
}

static void test_ptt_sip_radio(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_TS480, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    modes_b_sip_data(&m, "PTT1");
    CHECK(f.pins[MODES_B_PIN_P3_26]);
    CHECK_EQ_INT(1, m.ptt_out);
    modes_b_sip_data(&m, "PTT0");
    CHECK(f.pins[MODES_B_PIN_P3_26]); /* delayed */
    CHECK_EQ_INT(4, m.release_left);
    for (int i = 0; i < 3; ++i) {
        modes_b_tick_10ms(&m);
        CHECK(f.pins[MODES_B_PIN_P3_26]);
    }
    modes_b_tick_10ms(&m);
    CHECK(!f.pins[MODES_B_PIN_P3_26]);
    CHECK_EQ_INT(0, m.ptt_out);

    /* PTT1 during the delay cancels the release */
    modes_b_sip_data(&m, "8VOn");
    modes_b_sip_data(&m, "8VOff");
    modes_b_sip_data(&m, "PTT1");
    for (int i = 0; i < 10; ++i) {
        modes_b_tick_10ms(&m);
    }
    CHECK(f.pins[MODES_B_PIN_P3_26]);

    /* unknown text does nothing in mode 5; 8VOnFSK is not special here */
    modes_b_sip_data(&m, "HOOK1");
    CHECK(!f.pins_written[MODES_B_PIN_P1_30]);
}

static void test_remote_disconnect_panel(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_TS480, true, false);
    f.call = MODES_B_CALL_IN_CALL;
    modes_b_sip_data(&m, "RemoteDisconnect");
    CHECK_EQ_INT(2, m.conn_req);
    f.call = MODES_B_CALL_IDLE;
    setup(&m, &f, MODES_B_TS2000, true, false);
    f.call = MODES_B_CALL_IN_CALL;
    modes_b_sip_data(&m, "RemoteDisconnect");
    CHECK_EQ_INT(1, m.conn_req);
    /* not in call: ignored */
    setup(&m, &f, MODES_B_TS480, true, false);
    modes_b_sip_data(&m, "RemoteDisconnect");
    CHECK_EQ_INT(0, m.conn_req);
}

static void test_ts2000(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_TS2000, true, false);
    f.call = MODES_B_CALL_IDLE;
    /* the three bytes are looked for at the END of the frame */
    feed(&f, "xy\x80" "1\r", 5);
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(2, m.conn_req);
    feed(&f, "\x80" "0\r", 3);
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(1, m.conn_req);
    feed(&f, "01\r", 3);
    m.conn_req = 0;
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(0, m.conn_req); /* mode 5's pattern does not apply */

    /* connect on request 2, hang up on request 1 */
    m.cooldown = 0;
    m.conn_req = 2;
    clear(&f);
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("CALL;", f.log);
    f.call = MODES_B_CALL_IN_CALL;
    clear(&f);
    m.cooldown = 0;
    m.conn_req = 1;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("AUDIO7;HANGUP;", f.log);

    /* radio announces itself with 80 31 0D */
    setup(&m, &f, MODES_B_TS2000, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    modes_b_tick_100ms(&m);
    CHECK_EQ_INT(3, f.out_len);
    CHECK_EQ_INT(0x80, f.out[0]);
    CHECK_EQ_INT(0x31, f.out[1]);
}

/* ---- mode 6 ----------------------------------------------------------- */

static void test_aurora_serial_and_udp(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_AURORA, true, false);
    CHECK(m.hal.uart_tx_connect != NULL);
    f.call = MODES_B_CALL_IN_CALL;
    feed(&f, "\x01\x02\x03", 3);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("udp0[01 02 03];", f.log);
    CHECK(m.mute_from_head);
    CHECK_EQ_INT(2, m.head_alive);

    /* head request '!' x 08 FF = power off */
    clear(&f);
    feed(&f, "!\x01\x08\xff", 4);
    modes_b_serial_poll(&m);
    CHECK(m.power_off_request);

    /* UDP -> head, only after the head has spoken */
    clear(&f);
    static const uint8_t d[] = {0, 'a', 'b'};
    modes_b_udp_rx(&m, d, sizeof d);
    CHECK_EQ_INT(2, f.out_len);
    f.pins[MODES_B_PIN_P3_26] = false;
    feed(&f, "", 0);
    modes_b_serial_poll(&m);
    CHECK(!m.mute_from_head);
    clear(&f);
    modes_b_udp_rx(&m, d, sizeof d);
    CHECK_EQ_INT(0, f.out_len);

    /* a first byte of 0 does not unmute */
    f.pins[MODES_B_PIN_P3_26] = false;
    feed(&f, "\x00\x01", 2);
    modes_b_serial_poll(&m);
    CHECK(!m.mute_from_head);
}

static void test_aurora_short_chunk_sees_stale_bytes(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_AURORA, true, false);
    f.call = MODES_B_CALL_IN_CALL;
    feed(&f, "!\x01\x08\xff", 4);
    modes_b_serial_poll(&m);
    CHECK(m.power_off_request);
    m.power_off_request = false;
    /* bytes 2 and 3 of the buffer are tested whatever the chunk length */
    feed(&f, "!\x02", 2);
    modes_b_serial_poll(&m);
    CHECK(m.power_off_request);
}

static void test_aurora_radio_sip(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_AURORA, false, false);
    CHECK(f.tx_pin);
    CHECK(f.pins_written[MODES_B_PIN_P1_30]);
    f.call = MODES_B_CALL_IN_CALL;
    modes_b_sip_data(&m, "HOOK1");
    CHECK(f.pins[MODES_B_PIN_P1_30]);
    modes_b_sip_data(&m, "HOOK0");
    CHECK(!f.pins[MODES_B_PIN_P1_30]);
    f.pins[MODES_B_PIN_P3_25] = false;
    modes_b_sip_data(&m, "ONOFF1");
    CHECK(!f.tx_pin);
    modes_b_sip_data(&m, "ONOFF0");
    CHECK(f.tx_pin);
    f.pins[MODES_B_PIN_P3_25] = true;
    modes_b_sip_data(&m, "ONOFF1");
    CHECK(f.tx_pin);
    modes_b_sip_data(&m, "PTT1");
    CHECK(f.pins[MODES_B_PIN_P3_26]);
    /* 8VOn/8VOff reach the radio side PTT with value 2 for FSK */
    modes_b_sip_data(&m, "PTT0");
    for (int i = 0; i < 4; ++i) {
        modes_b_tick_10ms(&m);
    }
    CHECK(!f.pins[MODES_B_PIN_P3_26]);
    modes_b_sip_data(&m, "8VOnFSK");
    CHECK_EQ_INT(2, m.ptt_out);
}

static void test_aurora_8v_mirror_radio(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_AURORA, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    f.pins[MODES_B_PIN_P3_25] = true;
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("INFO(8VOn);", f.log);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("INFO(8VOn);", f.log);
    f.pins[MODES_B_PIN_P3_25] = false;
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("INFO(8VOn);INFO(8VOff);", f.log);
}

static void test_aurora_panel_ticks(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_AURORA, true, false);
    f.call = MODES_B_CALL_IDLE;
    m.cooldown = 0;
    f.pins[MODES_B_PIN_P0_11] = true; /* power sense not asserted */
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("", f.log);
    f.pins[MODES_B_PIN_P0_11] = false; /* low = radio on */
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("CALL;", f.log);
    CHECK(m.reconnect_wanted);

    /* in call: hook, PTT, ONOFF1 + audio, display handling */
    clear(&f);
    f.call = MODES_B_CALL_IN_CALL;
    f.pins[MODES_B_PIN_P3_26] = true;
    f.pins[MODES_B_PIN_P1_30] = true;
    f.ptt_in = true;
    m.cooldown = 0;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("INFO(PTT1);MUTE1;INFO(HOOK1);INFO(ONOFF1);AUDIO7;", f.log);
    CHECK(m.display_on);

    /* display line drops: hang up, reconnect latch cleared */
    clear(&f);
    f.pins[MODES_B_PIN_P3_26] = false;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("HANGUP;", f.log);
    CHECK(!m.reconnect_wanted);

    /* display never came on: hang up after the cooldown */
    clear(&f);
    m.cooldown = 0;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("HANGUP;", f.log);
    CHECK_EQ_INT(30, m.cooldown);

    /* head asked for power off while P1.25 is high */
    clear(&f);
    m.cooldown = 0;
    m.power_off_request = true;
    f.pins[MODES_B_PIN_P1_25] = true;
    f.pins[MODES_B_PIN_P3_26] = true;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("HANGUP;", f.log);
    CHECK(!m.power_off_request);
}

/* ---- mode 7 ----------------------------------------------------------- */

static void test_ic2725_serial_radio(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_IC2725, false, true);
    f.call = MODES_B_CALL_IN_CALL;
    /* FE FE addr from cmd FD : leading FEs reset the buffer, FD ends it */
    feed(&f, "\xfe\xfe\x94\xe0\x03\xfd", 6);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("udp1[94 e0 03];", f.log);
    clear(&f);
    feed(&f, "\xfe\xfe\xfd", 3);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("udp1[];", f.log);
}

static void test_r2500_poll_and_comm_test(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_IC2725, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    f.pins[MODES_B_PIN_P3_25] = true;
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(4, f.out_len);
    CHECK(memcmp(f.out, "\xfe\x00\x00\xfd", 4) == 0);
    CHECK_EQ_INT(1, f.tx_begins);
    CHECK_EQ_INT(1, f.tx_ends);
    f.out_len = 0;
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(0, f.out_len); /* held off 100 ms */
    for (int i = 0; i < 100; ++i) {
        modes_b_tick_1ms(&m);
    }
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(4, f.out_len);

    /* no poll while the radio is off */
    setup(&m, &f, MODES_B_IC2725, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(0, f.out_len);
}

static void test_r2500_panel_serial(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_IC2725, true, false);
    f.call = MODES_B_CALL_IN_CALL;
    /* 00 00 comm test: sent once per 1000 */
    for (int i = 0; i < 999; ++i) {
        feed(&f, "\xfe\x00\x00\xfd", 4);
        modes_b_serial_poll(&m);
    }
    CHECK_EQ_STR("", f.log);
    feed(&f, "\xfe\x00\x00\xfd", 4);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("udp1[00 00];", f.log);
    CHECK_EQ_INT(0, m.comm_test);

    /* 00 03 mute / 00 02 unmute, then forwarded */
    clear(&f);
    feed(&f, "\xfe\x00\x03\x01\xfd", 5);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("MUTE1;udp1[00 03 01];", f.log);
    clear(&f);
    feed(&f, "\xfe\x00\x02\xfd", 4);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("MUTE0;udp1[00 02];", f.log);
}

static void test_ic2725_panel_serial(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_IC2725, true, true);
    f.call = MODES_B_CALL_IDLE;
    feed(&f, "\xfe\x08\x40\xfd", 4);
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(1, m.conn_req);
    CHECK_EQ_STR("udp1[08 40];", f.log);
    f.call = MODES_B_CALL_IN_CALL;
    clear(&f);
    feed(&f, "\xfe\x08\x44\xfd", 4);
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(0x11, m.conn_req);
    clear(&f);
    feed(&f, "\xfe\x08\x08\x88\xfd", 5);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("MUTE1;udp1[08 08 88];", f.log);
    clear(&f);
    feed(&f, "\xfe\x08\x08\x08\xfd", 5);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("MUTE0;udp1[08 08 08];", f.log);
}

static void test_ic2725_udp(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_IC2725, true, true);
    f.call = MODES_B_CALL_IN_CALL;
    static const uint8_t d[] = {0, 0xfe, 0x00, 0xe0, 0x03, 0xfd, 0x55};
    modes_b_udp_rx(&m, d, sizeof d);
    CHECK_EQ_INT(5, f.out_len);
    CHECK(memcmp(f.out, "\xfe\x00\xe0\x03\xfd", 5) == 0);
    CHECK_EQ_INT(1, f.tx_begins);
    CHECK_EQ_INT(1, f.tx_ends);

    /* wrong start byte: dropped */
    clear(&f);
    static const uint8_t bad[] = {0, 0x00, 0xfd};
    modes_b_udp_rx(&m, bad, sizeof bad);
    CHECK_EQ_INT(0, f.out_len);
}

static void test_ic2725_radio_udp_and_repeat(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_IC2725, false, true);
    f.call = MODES_B_CALL_IN_CALL;

    /* PTT frames update the output state */
    static const uint8_t on[] = {0, 0xfe, 0x08, 0x08, 0x88, 0xfd};
    modes_b_udp_rx(&m, on, sizeof on);
    CHECK_EQ_INT(1, m.ptt_out);
    CHECK_EQ_INT(15, m.repeat_left);
    static const uint8_t off[] = {0, 0xfe, 0x08, 0x08, 0x08, 0xfd};
    modes_b_udp_rx(&m, off, sizeof off);
    CHECK_EQ_INT(0, m.ptt_out);

    /* a broadcast frame of >= 14 bytes is saved and replayed every 15 x 10 ms */
    uint8_t b[17];
    b[0] = 0;
    b[1] = 0xfe;
    for (int i = 0; i < 14; ++i) {
        b[2 + i] = (uint8_t)(i == 0 ? 0x00 : 0x10 + i);
    }
    b[16] = 0xfd;
    modes_b_udp_rx(&m, b, sizeof b);
    clear(&f);
    for (int i = 0; i < 14; ++i) {
        modes_b_tick_10ms(&m);
    }
    CHECK_EQ_INT(0, f.out_len);
    modes_b_tick_10ms(&m);
    CHECK_EQ_INT(16, f.out_len);
    CHECK_EQ_INT(0xfe, f.out[0]);
    CHECK_EQ_INT(0x00, f.out[1]);
    CHECK_EQ_INT(0x11, f.out[2]);
    CHECK_EQ_INT(0x1d, f.out[14]);
    CHECK_EQ_INT(0xfd, f.out[15]);
    CHECK_EQ_INT(15, m.repeat_left);

    /* the R2500 variant has no repeat */
    setup(&m, &f, MODES_B_IC2725, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    modes_b_udp_rx(&m, b, sizeof b);
    CHECK_EQ_INT(0, m.repeat_left);
}

static void test_ic2725_radio_connect_sequence(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_IC2725, false, true);
    f.call = (enum modes_b_call)3;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("ANSWER;AUDIO3;", f.log);
    CHECK_EQ_INT(8, f.out_len);
    CHECK(memcmp(f.out, "\xfe\x08\x40\xfd\xfe\x04\x09\xfd", 8) == 0);
    CHECK(f.pins[MODES_B_PIN_P3_26]);

    /* R2500 radio does not send the power-on frames */
    setup(&m, &f, MODES_B_IC2725, false, false);
    f.call = (enum modes_b_call)3;
    modes_b_tick_100ms(&m);
    CHECK_EQ_INT(0, f.out_len);
}

static void test_ic2725_panel_connect(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_IC2725, true, true);
    f.call = MODES_B_CALL_IDLE;
    m.cooldown = 0;
    m.conn_req = 1;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("CALL;", f.log);
    f.call = MODES_B_CALL_IN_CALL;
    clear(&f);
    m.cooldown = 0;
    m.conn_req = 0x11;
    for (int i = 0; i < 15; ++i) {
        modes_b_tick_100ms(&m);
    }
    CHECK(strstr(f.log, "HANGUP;") != NULL);
    CHECK(!f.pins[MODES_B_PIN_P3_26]);
}

static void test_r2500_panel_power_request(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_IC2725, true, false);
    f.call = MODES_B_CALL_IDLE;
    m.cooldown = 0;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("", f.log);
    f.pins[MODES_B_PIN_P3_25] = true;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("CALL;", f.log);

    /* the core's power key debouncer raises the latch; the 10 ms module hook only reads P1.30 through the core, never itself */
    setup(&m, &f, MODES_B_IC2725, true, false);
    f.call = MODES_B_CALL_IDLE;
    m.cooldown = 0;
    f.pins[MODES_B_PIN_P1_30] = true;
    modes_b_tick_10ms(&m);
    modes_b_tick_10ms(&m);
    modes_b_tick_10ms(&m);
    CHECK(!m.power_key_latch);
    m.power_key_latch = true;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("CALL;", f.log);
    CHECK(!m.power_key_latch);
}

static void test_r2500_8v_mirror_panel(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_IC2725, true, false);
    f.call = MODES_B_CALL_IN_CALL;
    f.ptt_in = true;
    modes_b_tick_100ms(&m);
    CHECK(strstr(f.log, "INFO(8VOn);MUTE1;") != NULL);
    clear(&f);
    modes_b_tick_100ms(&m);
    CHECK(strstr(f.log, "INFO(8V") == NULL);
    f.ptt_in = false;
    f.fsk = true;
    clear(&f);
    modes_b_tick_100ms(&m);
    CHECK(strstr(f.log, "INFO(8VOffFSK);") != NULL);
    CHECK(strstr(f.log, "MUTE") == NULL);
}

static void test_ic2725_sip_8v_radio_and_panel(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_IC2725, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    modes_b_sip_data(&m, "8VOn");
    CHECK(f.pins[MODES_B_PIN_P3_26]);
    CHECK_EQ_INT(0xb4, m.activity);
    modes_b_sip_data(&m, "8VOff");
    CHECK(f.pins[MODES_B_PIN_P3_26]);
    for (int i = 0; i < 4; ++i) {
        modes_b_tick_10ms(&m);
    }
    CHECK(!f.pins[MODES_B_PIN_P3_26]);

    setup(&m, &f, MODES_B_IC2725, true, false);
    modes_b_sip_data(&m, "8VOn");
    CHECK(f.pins[MODES_B_PIN_P3_26]);
    modes_b_sip_data(&m, "8VOff");
    CHECK(!f.pins[MODES_B_PIN_P3_26]);
}

/* ---- mode 9 ----------------------------------------------------------- */

static void test_ice2820_serial_radio(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_ICE2820, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    /* bytes before the first FE are ignored */
    feed(&f, "\x11\x22\xfe\x33\x44\xfd", 6);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("udp1[33 44];", f.log);
    CHECK(!m.rx_gate);
    clear(&f);
    feed(&f, "\x55\xfd", 2);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("udp1[];", f.log); /* stray FD: empty frame */
}

static void test_ice2820_serial_panel(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_ICE2820, true, false);
    f.call = MODES_B_CALL_IDLE;
    feed(&f, "\xfe\xf0\xfd", 3);
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(1, m.conn_req);
    CHECK_EQ_INT(10, m.head_watchdog);
    CHECK_EQ_INT(2, m.head_alive);

    /* 08 00 poll: forwarded first, then suppressed while the 5 s window is open */
    f.call = MODES_B_CALL_IN_CALL;
    m.window = 0;
    clear(&f);
    feed(&f, "\xfe\x08\x00\xfd", 4);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("udp1[08 00];", f.log);
    CHECK_EQ_INT(50, m.window);
    clear(&f);
    feed(&f, "\xfe\x08\x00\xfd", 4);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("", f.log);
    CHECK_EQ_INT(50, m.window);
    /* other frames are sent and reload the window */
    m.window = 3;
    feed(&f, "\xfe\x05\x01\x02\xfd", 5);
    modes_b_serial_poll(&m);
    CHECK_EQ_STR("udp1[05 01 02];", f.log);
    CHECK_EQ_INT(50, m.window);
    /* 01 10 asks for a call-end */
    clear(&f);
    feed(&f, "\xfe\x01\x10\xfd", 4);
    modes_b_serial_poll(&m);
    CHECK_EQ_INT(3, m.conn_req);
    CHECK_EQ_STR("udp1[01 10];", f.log);
}

static void test_ice2820_radio(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_ICE2820, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    modes_b_tick_100ms(&m);
    modes_b_tick_100ms(&m);
    CHECK_EQ_INT(8, f.out_len);
    CHECK(memcmp(f.out, "\xfe\x08\x00\xfd\xfe\x08\x00\xfd", 8) == 0);

    /* PTT goes out as pulse frames */
    clear(&f);
    modes_b_sip_data(&m, "PTT1");
    CHECK_EQ_STR("PULSE(n=47,first7=00,s8=01,x0);", f.log);
    CHECK(f.pins[MODES_B_PIN_P3_26]);
    clear(&f);
    modes_b_sip_data(&m, "PTT0");
    CHECK_EQ_STR("", f.log);
    for (int i = 0; i < 4; ++i) {
        modes_b_tick_10ms(&m);
    }
    CHECK_EQ_STR("PULSE(n=47,first7=00,s8=00,x4);", f.log);
    CHECK(!f.pins[MODES_B_PIN_P3_26]);

    /* "8VOn" is not understood in mode 9 */
    clear(&f);
    modes_b_sip_data(&m, "8VOn");
    CHECK_EQ_STR("", f.log);
}

static void test_ice2820_udp(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_ICE2820, false, false);
    f.call = MODES_B_CALL_IN_CALL;
    static const uint8_t d[] = {0, 0xfe, 0xaa, 0xbb, 0xfd, 0x00};
    modes_b_udp_rx(&m, d, sizeof d);
    CHECK_EQ_INT(4, f.out_len);
    CHECK(memcmp(f.out, "\xfe\xaa\xbb\xfd", 4) == 0);
    CHECK_EQ_INT(0xb4, m.activity);

    setup(&m, &f, MODES_B_ICE2820, true, false);
    f.call = MODES_B_CALL_IN_CALL;
    m.no_comm = 7;
    modes_b_udp_rx(&m, d, sizeof d);
    CHECK_EQ_INT(0, m.no_comm);
}

static void test_ice2820_panel_power_cycle(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_ICE2820, true, false);
    f.call = MODES_B_CALL_IDLE;
    f.pins[MODES_B_PIN_P3_26] = false;
    modes_b_tick_100ms(&m); /* power was off: starts the 5 s no-comm watch */
    CHECK(f.pins[MODES_B_PIN_P3_26]);
    CHECK_EQ_INT(49, m.no_comm);
    for (int i = 0; i < 48; ++i) {
        modes_b_tick_100ms(&m);
    }
    CHECK_EQ_INT(1, m.no_comm);
    modes_b_tick_100ms(&m);
    CHECK_EQ_INT(0, m.no_comm);
    CHECK_EQ_INT(6, m.power_cycle);
    modes_b_tick_100ms(&m);
    CHECK(!f.pins[MODES_B_PIN_P3_26]);
    CHECK_EQ_INT(5, m.power_cycle);
}

static void test_ice2820_panel_watchdog(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_ICE2820, true, false);
    f.call = MODES_B_CALL_IN_CALL;
    f.pins[MODES_B_PIN_P3_26] = true;
    for (int i = 0; i < 9; ++i) {
        modes_b_tick_100ms(&m);
    }
    CHECK(strstr(f.log, "HANGUP;") == NULL);
    clear(&f);
    modes_b_tick_100ms(&m); /* the 10th tick: watchdog expires, hang-up in the same pass */
    CHECK(strstr(f.log, "HANGUP;") != NULL);
    CHECK_EQ_INT(5, m.cooldown);
    CHECK_EQ_INT(0, m.conn_req);
}

static void test_ice2820_panel_call_and_ptt(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_ICE2820, true, false);
    f.call = MODES_B_CALL_IDLE;
    f.pins[MODES_B_PIN_P3_26] = true;
    m.conn_req = 1;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("CALL;", f.log);
    CHECK_EQ_INT(30, m.cooldown);
    f.call = MODES_B_CALL_IN_CALL;
    clear(&f);
    f.ptt_in = true;
    modes_b_tick_100ms(&m);
    CHECK_EQ_STR("INFO(PTT1);MUTE1;AUDIO7;", f.log);
}

static void test_error_latch(void)
{
    struct modes_b m;
    struct fake f;
    setup(&m, &f, MODES_B_ICE2820, true, false);
    f.call = MODES_B_CALL_ERROR;
    f.pins[MODES_B_PIN_P3_26] = true;
    modes_b_note_sip_error(&m);
    modes_b_tick_100ms(&m);
    CHECK_EQ_INT(6, m.power_cycle);
    CHECK(!m.sip_error_latch);
    CHECK_EQ_INT(0xf0f, f.led[1]);
}

static void f_console_log(void *c, uint8_t tag, const char *line) {
    (void)tag; logf_(c, "[%s]", line); }

static void test_console_debug_logs(void)
{
    struct modes_b m;
    struct fake f;
    static const uint8_t ptt_on[6] = {0x00, 0xfe, 0x08, 0x08, 0x88, 0xfd};
    static const uint8_t ptt_off[6] = {0x00, 0xfe, 0x08, 0x08, 0x08, 0xfd};

    setup(&m, &f, MODES_B_TS480, false, false);
    m.hal.log = f_console_log;
    m.cfg.debug_level = 1;
    modes_b_sip_data(&m, "8VOn");
    modes_b_sip_data(&m, "8VOff");
    CHECK(strstr(f.log, "[PTT 1 received]") != NULL);
    CHECK(strstr(f.log, "[PTT 0 received]") != NULL);

    setup(&m, &f, MODES_B_AURORA, false, false);
    m.hal.log = f_console_log;
    m.cfg.debug_level = 1;
    modes_b_sip_data(&m, "ONOFF1");
    modes_b_sip_data(&m, "HOOK1");
    CHECK(strstr(f.log, "[SIP INFO:") == NULL);
    CHECK(strstr(f.log, "[on/off 1 received]") != NULL);
    CHECK(strstr(f.log, "[hook 1 received]") != NULL);
    m.cfg.debug_level = 3;
    modes_b_sip_data(&m, "HOOK0");
    CHECK(strstr(f.log, "[SIP INFO: HOOK0]") != NULL);
    CHECK(strstr(f.log, "[hook 0 received]") != NULL);

    setup(&m, &f, MODES_B_IC2725, false, true);
    f.call = MODES_B_CALL_IN_CALL;
    m.hal.log = f_console_log;
    m.cfg.debug_level = 1;
    modes_b_udp_rx(&m, ptt_on, sizeof ptt_on);
    CHECK(strstr(f.log, "[radio reports PTT on]") == NULL);
    m.cfg.debug_level = 2;
    modes_b_udp_rx(&m, ptt_off, sizeof ptt_off);
    CHECK(strstr(f.log, "[radio reports PTT off]") != NULL);
}

int main(void)
{
    RUN(test_release_ticks);
    RUN(test_pulse_frames_match_reference);
    RUN(test_ts480_serial);
    RUN(test_ts480_overflow);
    RUN(test_ts480_panel_head_requests);
    RUN(test_ts480_panel_ticks);
    RUN(test_ts480_panel_keepalive);
    RUN(test_ts480_panel_error_and_retry);
    RUN(test_ts480_radio);
    RUN(test_ts480_udp);
    RUN(test_ptt_sip_radio);
    RUN(test_remote_disconnect_panel);
    RUN(test_ts2000);
    RUN(test_aurora_serial_and_udp);
    RUN(test_aurora_short_chunk_sees_stale_bytes);
    RUN(test_aurora_radio_sip);
    RUN(test_aurora_8v_mirror_radio);
    RUN(test_aurora_panel_ticks);
    RUN(test_ic2725_serial_radio);
    RUN(test_r2500_poll_and_comm_test);
    RUN(test_r2500_panel_serial);
    RUN(test_ic2725_panel_serial);
    RUN(test_ic2725_udp);
    RUN(test_ic2725_radio_udp_and_repeat);
    RUN(test_ic2725_radio_connect_sequence);
    RUN(test_ic2725_panel_connect);
    RUN(test_r2500_panel_power_request);
    RUN(test_r2500_8v_mirror_panel);
    RUN(test_ic2725_sip_8v_radio_and_panel);
    RUN(test_ice2820_serial_radio);
    RUN(test_ice2820_serial_panel);
    RUN(test_ice2820_radio);
    RUN(test_ice2820_udp);
    RUN(test_ice2820_panel_power_cycle);
    RUN(test_ice2820_panel_watchdog);
    RUN(test_ice2820_panel_call_and_ptt);
    RUN(test_error_latch);
    RUN(test_console_debug_logs);
    return test_report("modes_b");
}
