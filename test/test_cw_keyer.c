/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/keyer/cw_keyer.h"
#include "test.h"

enum {
    MAX_ACKS = 32,
    MAX_EVENTS = 128,
    MAX_OUTPUTS = 256,
    MAX_TONES = 32,
    MAX_HOOKS = 16,
    MAX_LOGS = 32,
};

struct output_change {
    unsigned out;
    bool level;
    unsigned at_ms;
};

struct tone {
    uint16_t hz;
    uint8_t db;
    uint16_t ms;
    unsigned at_ms;
};

struct mock {
    uint8_t acks[MAX_ACKS][CWK_ACK_LEN];
    unsigned ack_at[MAX_ACKS];
    size_t ack_count;
    struct cwk_event sent[MAX_EVENTS];
    size_t sent_count;
    struct output_change outs[MAX_OUTPUTS];
    size_t out_count;
    bool ptt_requests[MAX_OUTPUTS];
    unsigned ptt_at[MAX_OUTPUTS];
    size_t ptt_count;
    struct tone tones[MAX_TONES];
    size_t tone_count;
    uint16_t release_ms[MAX_TONES];
    size_t release_count;
    bool hooks[MAX_HOOKS];
    unsigned hook_at[MAX_HOOKS];
    size_t hook_count;
    char logs[MAX_LOGS][100];
    size_t log_count;
    unsigned now_ms;
};

static void mock_ack(void *ctx, const uint8_t *msg, size_t len)
{
    struct mock *m = ctx;
    CHECK_EQ_INT(CWK_ACK_LEN, len);
    if (m->ack_count < MAX_ACKS) {
        memcpy(m->acks[m->ack_count], msg, CWK_ACK_LEN);
        m->ack_at[m->ack_count++] = m->now_ms;
    }
}

static void mock_key_event(void *ctx, const struct cwk_event *event)
{
    struct mock *m = ctx;
    if (m->sent_count < MAX_EVENTS) {
        m->sent[m->sent_count++] = *event;
    }
}

static void mock_output(void *ctx, unsigned out, bool level)
{
    struct mock *m = ctx;
    if (m->out_count < MAX_OUTPUTS) {
        m->outs[m->out_count++] = (struct output_change){out, level, m->now_ms};
    }
}

static void mock_ptt(void *ctx, bool on)
{
    struct mock *m = ctx;
    if (m->ptt_count < MAX_OUTPUTS) {
        m->ptt_requests[m->ptt_count] = on;
        m->ptt_at[m->ptt_count++] = m->now_ms;
    }
}

static void mock_tone(void *ctx, uint16_t hz, uint8_t db, uint16_t ms)
{
    struct mock *m = ctx;
    if (m->tone_count < MAX_TONES) {
        m->tones[m->tone_count++] = (struct tone){hz, db, ms, m->now_ms};
    }
}

static void mock_release(void *ctx, uint16_t ms)
{
    struct mock *m = ctx;
    if (m->release_count < MAX_TONES) {
        m->release_ms[m->release_count++] = ms;
    }
}

static void mock_hook(void *ctx, bool active)
{
    struct mock *m = ctx;
    if (m->hook_count < MAX_HOOKS) {
        m->hooks[m->hook_count] = active;
        m->hook_at[m->hook_count++] = m->now_ms;
    }
}

static void mock_log(void *ctx, uint8_t tag, const char *line)
{
    (void)tag;
    struct mock *m = ctx;
    if (m->log_count < MAX_LOGS) {
        strncpy(m->logs[m->log_count], line, sizeof m->logs[0] - 1);
        m->logs[m->log_count][sizeof m->logs[0] - 1] = '\0';
        ++m->log_count;
    }
}

static bool log_contains(const struct mock *m, const char *needle)
{
    for (size_t i = 0; i < m->log_count; ++i) {
        if (strstr(m->logs[i], needle) != NULL) {
            return true;
        }
    }
    return false;
}

struct fixture {
    struct mock mock;
    struct cw_keyer ck;
};

static struct cw_keyer_config base_config(bool control_panel)
{
    struct cw_keyer_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.control_panel = control_panel;
    cfg.enable = true;
    cfg.speed_wpm = 20;           /* dit 60 ms */
    cfg.iambic = CWK_IAMBIC_MODE_A;
    cfg.weight = 30;
    cfg.sidetone_hz = 800;
    cfg.sidetone_db = 20;
    cfg.sidetone_key_input = true;
    cfg.sidetone_paddle = true;
    cfg.lf_delay_ms = 10;
    cfg.key_delay_ms = 50;
    cfg.out_mode[0] = CWK_OUT_KEYER;
    cfg.out_mode[1] = CWK_OUT_KEYER_PTT;
    cfg.in0_mode = CWK_IN0_STRAIGHT_KEY;
    cfg.speed_pot_min = 10;
    cfg.speed_pot_max = 40;
    cfg.debug_level = 1;
    return cfg;
}

static void setup(struct fixture *f, bool control_panel)
{
    memset(f, 0, sizeof *f);
    const struct cw_keyer_config cfg = base_config(control_panel);
    const struct cw_keyer_hal hal = {
        .ctx = &f->mock,
        .send_ack = mock_ack,
        .send_key_event = mock_key_event,
        .output_set = mock_output,
        .keyer_ptt = mock_ptt,
        .sidetone_start = mock_tone,
        .sidetone_release = mock_release,
        .paddle_hook = mock_hook,
        .log = mock_log,
    };
    cw_keyer_init(&f->ck, &cfg, &hal);
}

static void run(struct fixture *f, unsigned ms)
{
    for (unsigned i = 0; i < ms; ++i) {
        ++f->mock.now_ms;
        cw_keyer_tick_1ms(&f->ck);
    }
}

static void ascii_msg(uint8_t out[CWK_ASCII_MSG_LEN], uint8_t subtype, uint8_t seq, uint8_t weight,
                      uint8_t delay, uint8_t wpm, uint8_t ch)
{
    const uint8_t msg[CWK_ASCII_MSG_LEN] = {8, subtype, seq, weight, delay, wpm, ch};
    memcpy(out, msg, sizeof msg);
}

static bool send_char(struct fixture *f, uint8_t subtype, uint8_t seq, uint8_t ch)
{
    uint8_t msg[CWK_ASCII_MSG_LEN];
    ascii_msg(msg, subtype, seq, 30, 10, 20, ch);
    return cw_keyer_ascii_rx(&f->ck, msg, sizeof msg);
}

/* Key transitions of OUT0 (mode "Keyer") as (ms, level). */
static size_t key_changes(const struct mock *m, unsigned out, struct output_change *dst, size_t max)
{
    size_t n = 0;
    for (size_t i = 0; i < m->out_count && n < max; ++i) {
        if (m->outs[i].out == out) {
            dst[n++] = m->outs[i];
        }
    }
    return n;
}

/* ---- tables and helpers ---- */

static void test_tables_and_wire(void)
{
    CHECK_EQ_INT(60, cw_keyer_dit_ms(20));
    CHECK_EQ_INT(120, cw_keyer_dit_ms(10));
    CHECK_EQ_INT(0xff, cw_keyer_dit_ms(0));   /* 1200 / 0 truncated to a byte */
    CHECK_EQ_INT((1200 / 3) & 0xff, cw_keyer_dit_ms(3));   /* truncated to a byte */

    CHECK_EQ_STR(".-", cw_keyer_pattern('A'));
    CHECK_EQ_STR("..--.", cw_keyer_pattern('!'));
    CHECK_EQ_STR("-.--.-", cw_keyer_pattern(')'));
    CHECK_EQ_STR("-----", cw_keyer_pattern('0'));
    CHECK_EQ_STR("---.", cw_keyer_pattern(0xd6));
    CHECK_EQ_STR("", cw_keyer_pattern(' '));
    CHECK_EQ_STR("", cw_keyer_pattern('a'));
    CHECK_EQ_STR("", cw_keyer_pattern('@'));
    CHECK_EQ_STR("", cw_keyer_pattern(0x01));

    const struct cwk_event in = {0x01020304u, 0xa5, 50, 60, 9};
    uint8_t wire[CWK_EVENT_WIRE_LEN];
    cwk_event_encode(&in, wire);
    CHECK_EQ_INT(0x04, wire[0]);
    CHECK_EQ_INT(0x01, wire[3]);
    CHECK_EQ_INT(0xa5, wire[4]);
    CHECK_EQ_INT(9, wire[7]);
    struct cwk_event out;
    cwk_event_decode(wire, &out);
    CHECK(out.tick == in.tick && out.key == in.key && out.delay_ms == 50 && out.dit_ms == 60 &&
          out.seq == 9);
}

static void test_speed_source(void)
{
    struct fixture f;
    setup(&f, true);
    CHECK_EQ_INT(20, cw_keyer_speed_wpm(&f.ck));      /* fixed speed */

    f.ck.cfg.speed_wpm = 9;                                 /* below 10: speed pot */
    f.ck.in.speed_pot = 0;
    CHECK_EQ_INT(40, cw_keyer_speed_wpm(&f.ck));
    f.ck.in.speed_pot = 1023;
    CHECK_EQ_INT(10, cw_keyer_speed_wpm(&f.ck));
    f.ck.in.speed_pot = 512;
    CHECK_EQ_INT(40 - (30 * 512) / 1023, cw_keyer_speed_wpm(&f.ck));

    f.ck.cfg.speed_wpm = 0;                                 /* 0 = pot too */
    CHECK_EQ_INT(25, cw_keyer_speed_wpm(&f.ck));

    f.ck.in.k3_mini_strap = true;                           /* K3/mini remote speed wins on a CP */
    cw_keyer_set_remote_wpm(&f.ck, 28);
    CHECK_EQ_INT(28, cw_keyer_speed_wpm(&f.ck));
    f.ck.cfg.control_panel = false;                         /* ... but not on a radio site */
    CHECK_EQ_INT(25, cw_keyer_speed_wpm(&f.ck));
}

static void test_flags(void)
{
    struct fixture f;
    setup(&f, true);
    CHECK(cw_keyer_enabled(&f.ck));
    f.ck.cfg.enable = false;
    CHECK(!cw_keyer_enabled(&f.ck));
    CHECK(!cw_keyer_rx_hold(&f.ck));
    f.ck.rx_hold = 3;
    CHECK(cw_keyer_rx_hold(&f.ck));
}

/* ---- event queue ---- */

static struct cwk_event ev(uint32_t tick, uint8_t seq)
{
    struct cwk_event e = {tick, 1, 10, 60, seq};
    return e;
}

static bool push(struct cw_keyer *ck, uint32_t tick, uint8_t seq, bool type10)
{
    uint8_t wire[CWK_EVENT_WIRE_LEN];
    const struct cwk_event e = ev(tick, seq);
    cwk_event_encode(&e, wire);
    return cw_keyer_event_rx(ck, wire, sizeof wire, type10);
}

static void test_event_queue(void)
{
    struct fixture f;
    setup(&f, false);
    CHECK(push(&f.ck, 50, 1, false));
    CHECK(push(&f.ck, 10, 2, false));     /* before the head */
    CHECK(push(&f.ck, 30, 3, false));     /* middle */
    CHECK(push(&f.ck, 30, 4, false));     /* tie goes behind the equal one */
    CHECK(push(&f.ck, 90, 5, false));     /* end */
    CHECK_EQ_INT(5, f.ck.event_count);
    const uint8_t order[5] = {2, 3, 4, 1, 5};
    for (size_t i = 0; i < 5; ++i) {
        CHECK_EQ_INT(order[i], f.ck.events[i].seq);
    }

    /* The queue holds 20 events; the 21st is dropped. */
    for (uint8_t i = 0; i < 15; ++i) {
        CHECK(push(&f.ck, 100u + i, (uint8_t)(10 + i), false));
    }
    CHECK_EQ_INT(CWK_EVENT_QUEUE_MAX, f.ck.event_count);
    CHECK(!push(&f.ck, 5, 99, false));
    CHECK(!push(&f.ck, 500, 99, false));
    CHECK_EQ_INT(CWK_EVENT_QUEUE_MAX, f.ck.event_count);

    /* The type 10 flag follows every message, even a dropped one. */
    CHECK(!f.ck.event_flag);
    (void)push(&f.ck, 500, 99, true);
    CHECK(f.ck.event_flag);

    uint8_t shortbuf[CWK_EVENT_WIRE_LEN - 1] = {0};
    CHECK(!cw_keyer_event_rx(&f.ck, shortbuf, sizeof shortbuf, false));
}

/* ---- ASCII messages ---- */

static void test_ascii_rx(void)
{
    struct fixture f;
    setup(&f, false);
    uint8_t msg[CWK_ASCII_MSG_LEN];

    /* A character is queued and acknowledged with the free slot count. */
    ascii_msg(msg, CWK_ASCII_CHAR, 7, 33, 0, 25, 'K');
    CHECK(cw_keyer_ascii_rx(&f.ck, msg, sizeof msg));
    CHECK_EQ_INT(1, f.ck.ascii_count);
    CHECK_EQ_INT(CWK_ACK_QUEUED, f.mock.acks[0][0]);
    CHECK_EQ_INT(7, f.mock.acks[0][1]);
    CHECK_EQ_INT(9, f.mock.acks[0][2]);
    CHECK_EQ_INT('K', f.mock.acks[0][3]);
    CHECK_EQ_INT(1, f.ck.ascii_delay_ms);     /* a zero key delay becomes 1 */
    CHECK_EQ_INT(33, f.ck.ascii_weight);
    CHECK_EQ_INT(25, f.ck.ascii_wpm);
    CHECK(log_contains(&f.mock, "queued K, seq 7, index 1"));

    /* Rejections: control character, unsupported character, duplicate sequence. */
    ascii_msg(msg, CWK_ASCII_CHAR, 8, 30, 10, 20, 0x07);
    CHECK(cw_keyer_ascii_rx(&f.ck, msg, sizeof msg));
    CHECK_EQ_INT(CWK_ACK_REJECTED, f.mock.acks[1][0]);
    CHECK_EQ_INT(8, f.mock.acks[1][1]);
    ascii_msg(msg, CWK_ASCII_CHAR, 9, 30, 10, 20, 'a');
    CHECK(cw_keyer_ascii_rx(&f.ck, msg, sizeof msg));
    CHECK_EQ_INT(CWK_ACK_REJECTED, f.mock.acks[2][0]);
    CHECK_EQ_INT('a', f.mock.acks[2][3]);
    CHECK(log_contains(&f.mock, "no morse code for 61h"));
    ascii_msg(msg, CWK_ASCII_CHAR, 7, 30, 10, 20, 'E');
    CHECK(cw_keyer_ascii_rx(&f.ck, msg, sizeof msg));
    CHECK_EQ_INT(CWK_ACK_REJECTED, f.mock.acks[3][0]);
    CHECK_EQ_INT(1, f.ck.ascii_count);
    CHECK_EQ_INT(1, f.ck.ascii_delay_ms);      /* a rejected message leaves the parameters alone */

    /* A space is accepted although it has no pattern. */
    CHECK(send_char(&f, CWK_ASCII_CHAR, 10, ' '));
    CHECK_EQ_INT(CWK_ACK_QUEUED, f.mock.acks[4][0]);

    /* Unknown subtype: no ack. */
    const size_t before = f.mock.ack_count;
    ascii_msg(msg, 3, 11, 30, 10, 20, 'E');
    CHECK(cw_keyer_ascii_rx(&f.ck, msg, sizeof msg));
    CHECK_EQ_INT(before, f.mock.ack_count);
    CHECK(log_contains(&f.mock, "unknown message subtype 3"));

    /* Fill to ten, then the eleventh is dropped without an ack. */
    for (uint8_t i = 0; i < 8; ++i) {
        CHECK(send_char(&f, CWK_ASCII_CHAR, (uint8_t)(20 + i), 'E'));
    }
    CHECK_EQ_INT(CWK_ASCII_QUEUE_MAX, f.ck.ascii_count);
    const size_t acks = f.mock.ack_count;
    CHECK(send_char(&f, CWK_ASCII_CHAR, 40, 'E'));
    CHECK_EQ_INT(acks, f.mock.ack_count);
    CHECK(log_contains(&f.mock, "text queue full"));
    CHECK_EQ_INT(0, f.mock.acks[acks - 1][2]);     /* the last accepted ack reported 0 free */

    /* Too short, and a control panel ignores the message. */
    CHECK(!cw_keyer_ascii_rx(&f.ck, msg, CWK_ASCII_MSG_LEN - 1));
    f.ck.cfg.control_panel = true;
    CHECK(!cw_keyer_ascii_rx(&f.ck, msg, sizeof msg));
}

static void test_ascii_clears_event_flag(void)
{
    struct fixture f;
    setup(&f, false);
    (void)push(&f.ck, 5, 1, true);
    CHECK(f.ck.event_flag);
    CHECK(send_char(&f, CWK_ASCII_CHAR, 1, 'E'));
    CHECK(!f.ck.event_flag);
}

/* ---- generation and replay ---- */

static void test_generate_events(void)
{
    struct fixture f;
    setup(&f, false);
    f.ck.gen_tick = 1000;
    CHECK(send_char(&f, CWK_ASCII_CHAR, 1, 'A'));     /* .- at 20 wpm, weight 30 */
    cw_keyer_tick_1ms(&f.ck);

    /* dit down, dit up (after one dit), dah down (one dit later), dah up, then the second key-up
     * that ends the character gap. The queue was never idle, so nothing has played yet. */
    CHECK_EQ_INT(0, f.ck.ascii_count);
    const unsigned expect_tick[5] = {1000, 1060, 1120, 1300, 1480};
    const unsigned expect_key[5] = {1, 0, 1, 0, 0};
    CHECK_EQ_INT(5, f.ck.event_count);
    for (size_t i = 0; i < 5 && i < f.ck.event_count; ++i) {
        CHECK_EQ_INT(expect_tick[i], f.ck.events[i].tick);
        CHECK_EQ_INT(expect_key[i], f.ck.events[i].key);
        CHECK_EQ_INT(i, f.ck.events[i].seq);
        CHECK_EQ_INT(10, f.ck.events[i].delay_ms);
        CHECK_EQ_INT(60, f.ck.events[i].dit_ms);
    }
    CHECK_EQ_INT(1480, f.ck.gen_tick);
    CHECK(f.ck.done_pending);
}

static void test_generate_space_and_word_end(void)
{
    struct fixture f;
    setup(&f, false);
    f.ck.gen_tick = 1000;
    CHECK(send_char(&f, CWK_ASCII_CHAR, 1, ' '));
    cw_keyer_tick_1ms(&f.ck);
    CHECK_EQ_INT(2, f.ck.event_count);
    CHECK_EQ_INT(1000, f.ck.events[0].tick);
    CHECK_EQ_INT(1180, f.ck.events[1].tick);    /* a space is one dah-length gap */
    CHECK_EQ_INT(0, f.ck.events[0].key);

    struct fixture g;
    setup(&g, false);
    g.ck.gen_tick = 1000;
    CHECK(send_char(&g, CWK_ASCII_CHAR_WORD_END, 1, 'E'));
    cw_keyer_tick_1ms(&g.ck);
    CHECK_EQ_INT(3, g.ck.event_count);
    CHECK_EQ_INT(1000, g.ck.events[0].tick);
    CHECK_EQ_INT(1060, g.ck.events[1].tick);
    CHECK_EQ_INT(1120, g.ck.events[2].tick);    /* word end: a one dit gap */

    /* Weight scales dahs and the gap: weight 40 -> 4 dits. */
    struct fixture h;
    setup(&h, false);
    h.ck.gen_tick = 1000;
    uint8_t msg[CWK_ASCII_MSG_LEN];
    ascii_msg(msg, CWK_ASCII_CHAR, 1, 40, 10, 20, 'T');
    CHECK(cw_keyer_ascii_rx(&h.ck, msg, sizeof msg));
    cw_keyer_tick_1ms(&h.ck);
    CHECK_EQ_INT(1240, h.ck.events[1].tick);
    CHECK_EQ_INT(1480, h.ck.events[2].tick);

    /* Only one character is turned into events at a time. */
    struct fixture k;
    setup(&k, false);
    k.ck.gen_tick = 1000;
    CHECK(send_char(&k, CWK_ASCII_CHAR, 1, 'E'));
    CHECK(send_char(&k, CWK_ASCII_CHAR, 2, 'E'));
    cw_keyer_tick_1ms(&k.ck);
    CHECK_EQ_INT(1, k.ck.ascii_count);
    CHECK_EQ_INT(3, k.ck.event_count);
}

/* A key held by repeated key-down events (the WinKeyer tune repeats it every 250 ms) stays down past the 1 s release
 * for a key with no new event, and goes up with the key-up; without the repeats it is released after 1 s. */
static void test_replay_holds_a_repeated_key_down(void)
{
    struct fixture f;
    uint8_t wire[CWK_EVENT_WIRE_LEN];
    struct cwk_event e = {1000, 1, 10, 60, 1};

    setup(&f, false);
    run(&f, 3);
    cwk_event_encode(&e, wire);
    CHECK(cw_keyer_event_rx(&f.ck, wire, sizeof wire, false));
    for (unsigned i = 1; i <= 12; ++i) {        /* 3 s of key-downs, 250 ms apart */
        run(&f, 250);
        CHECK(f.ck.key_down);
        e.tick += 250;
        e.seq = (uint8_t)(i + 1u);
        cwk_event_encode(&e, wire);
        CHECK(cw_keyer_event_rx(&f.ck, wire, sizeof wire, false));
    }
    run(&f, 250);
    CHECK(f.ck.key_down);
    e.tick += 250;
    e.key = 0;
    e.seq = 14;
    cwk_event_encode(&e, wire);
    CHECK(cw_keyer_event_rx(&f.ck, wire, sizeof wire, false));
    run(&f, 20);
    CHECK(!f.ck.key_down);

    e.tick += 100;                              /* a single key-down is let go after 1 s */
    e.key = 1;
    e.seq = 15;
    cwk_event_encode(&e, wire);
    CHECK(cw_keyer_event_rx(&f.ck, wire, sizeof wire, false));
    run(&f, 200);
    CHECK(f.ck.key_down);
    run(&f, 1000);
    CHECK(!f.ck.key_down);
}

static void test_replay_timing(void)
{
    struct fixture f;
    setup(&f, false);
    f.ck.cfg.ptt_tail_ms = 100;
    f.ck.cfg.ptt_as_ptt = true;
    f.ck.gen_tick = 1000;
    run(&f, 3);                                  /* idle: arms the clock alignment */
    CHECK(f.ck.resync_pending);

    CHECK(send_char(&f, CWK_ASCII_CHAR, 1, 'E'));
    run(&f, 1);                                  /* t = 4: events generated, PTT on */
    CHECK_EQ_INT(1, f.mock.ptt_count);
    CHECK(f.mock.ptt_requests[0]);
    CHECK(f.mock.out_count >= 1);
    CHECK_EQ_INT(1, f.mock.outs[0].out);         /* OUT1 = Keyer-PTT line */
    CHECK(f.mock.outs[0].level);

    run(&f, 1000);
    struct output_change keys[8];
    const size_t n = key_changes(&f.mock, 0, keys, 8);
    CHECK_EQ_INT(3, n);                          /* every played event writes the line: down, up, up */
    if (n >= 3) {
        CHECK(keys[0].level);
        CHECK(!keys[1].level);
        CHECK(!keys[2].level);
        CHECK_EQ_INT(60, keys[1].at_ms - keys[0].at_ms);
        CHECK_EQ_INT(180, keys[2].at_ms - keys[1].at_ms);
    }

    /* Character complete ack when the queue drains: type 3 for seq 1, then PTT drops after
     * 3 dits + tail delay. */
    CHECK_EQ_INT(2, f.mock.ack_count);
    CHECK_EQ_INT(CWK_ACK_DONE, f.mock.acks[1][0]);
    CHECK_EQ_INT(1, f.mock.acks[1][1]);
    CHECK_EQ_INT(10, f.mock.acks[1][2]);
    CHECK_EQ_INT('E', f.mock.acks[1][3]);
    CHECK_EQ_INT(2, f.mock.ptt_count);
    CHECK(!f.mock.ptt_requests[1]);
    CHECK_EQ_INT(180 + 100, f.mock.ptt_at[1] - f.mock.ack_at[1]);
    CHECK(!f.ck.key_down);
}

static void test_replay_without_delay_plays_late_events_at_once(void)
{
    struct fixture f;
    setup(&f, false);
    run(&f, 2);
    struct cwk_event e = ev(5000, 0);
    e.delay_ms = 0;
    uint8_t wire[CWK_EVENT_WIRE_LEN];
    cwk_event_encode(&e, wire);
    CHECK(cw_keyer_event_rx(&f.ck, wire, sizeof wire, false));
    run(&f, 1);
    CHECK_EQ_INT(0, f.ck.event_count);          /* a zero key delay never waits */
    CHECK(f.ck.key_down);
}

static void test_replay_resync_and_seq_error(void)
{
    struct fixture f;
    setup(&f, false);
    run(&f, 2);
    CHECK(push(&f.ck, 4000, 5, false));
    run(&f, 1);
    CHECK_EQ_INT(4000 - 10, f.ck.play_tick);    /* clock re-aligned to tick - key delay */
    CHECK_EQ_INT(5, f.ck.expected_seq);
    CHECK_EQ_INT(0, f.mock.log_count);

    /* Delivery jumps from seq 5 to 9: the player logs it and carries on. */
    CHECK(push(&f.ck, 4001, 9, false));
    run(&f, 40);
    CHECK(log_contains(&f.mock, "keyer: got seq 9, expected 6"));
    CHECK_EQ_INT(10, f.ck.expected_seq);
    CHECK_EQ_INT(0, f.ck.event_count);
}

/* An event far ahead of the clock (two events queued, so nothing resynchronises) must not hold the PTT until its time. */
static void test_replay_far_event_does_not_hold_ptt(void)
{
    struct fixture f;
    setup(&f, false);
    run(&f, 2);
    CHECK(push(&f.ck, 4000, 0, false));
    CHECK(push(&f.ck, 4000000, 1, false));
    f.ck.events[1].key = 0;
    run(&f, 100);
    CHECK_EQ_INT(0, f.ck.event_count);
    CHECK(!f.ck.key_down);
    run(&f, 2000);
    CHECK(!f.ck.ptt_on);
}

/* The end of a call empties the queues and drops the outputs. */
static void test_abort_drops_queue_and_outputs(void)
{
    struct fixture f;
    setup(&f, false);
    run(&f, 2);
    CHECK(push(&f.ck, 4000, 0, false));
    CHECK(push(&f.ck, 5000, 1, false));
    run(&f, 20);
    CHECK(f.ck.key_down && f.ck.ptt_on);
    cw_keyer_abort(&f.ck);
    CHECK(!f.ck.key_down && !f.ck.ptt_on);
    CHECK_EQ_INT(0, f.ck.event_count);
    CHECK(!cw_keyer_rx_hold(&f.ck));
    run(&f, 50);
    CHECK(!f.ck.ptt_on);
}

/* A dah length of 0 would run the element counter through 65535. */
static void test_zero_weight_gives_a_short_dah(void)
{
    struct fixture f;
    setup(&f, true);
    f.ck.cfg.weight = 0;
    f.ck.in.paddle_ring_closed = true;
    run(&f, 2);
    f.ck.in.paddle_ring_closed = false;
    run(&f, 1000);
    CHECK(!f.ck.key_active);
}

static void test_replay_aligned_clock_is_kept(void)
{
    struct fixture f;
    setup(&f, false);
    run(&f, 2);
    CHECK(push(&f.ck, 4000, 0, false));
    run(&f, 20);                                 /* first event plays at play_tick 4000 */
    CHECK(f.ck.key_down);
    const uint32_t played_at = f.ck.last_play_tick;
    CHECK_EQ_INT(4000, played_at);

    /* Queue idle but key down: no re-arm, so the next event keeps the running clock. */
    CHECK(!f.ck.resync_pending);
    CHECK(push(&f.ck, played_at + 60, 1, false));
    f.ck.events[0].key = 0;
    run(&f, 61);
    CHECK_EQ_INT(0, f.ck.event_count);
    CHECK(!f.ck.key_down);
}

static void test_key_stuck_timeout(void)
{
    struct fixture f;
    setup(&f, false);
    run(&f, 2);
    CHECK(push(&f.ck, 4000, 0, false));
    run(&f, 30);
    CHECK(f.ck.key_down);
    run(&f, 960);
    CHECK(f.ck.key_down);
    run(&f, 30);                                 /* more than 1000 ms without an event */
    CHECK(!f.ck.key_down);
    CHECK_EQ_INT(0, f.ck.last_play_tick);
    struct output_change keys[4];
    const size_t n = key_changes(&f.mock, 0, keys, 4);
    CHECK_EQ_INT(2, n);
    CHECK(!keys[1].level);
}

static void test_rx_hold(void)
{
    struct fixture f;
    setup(&f, false);
    run(&f, 2);
    /* Type 10 events: key byte bit 0 = key, bits 7..1 = hold-off after key-up. */
    struct cwk_event down = ev(4000, 0);
    struct cwk_event up = ev(4010, 1);
    up.key = (uint8_t)(5u << 1);
    uint8_t wire[CWK_EVENT_WIRE_LEN];
    cwk_event_encode(&down, wire);
    CHECK(cw_keyer_event_rx(&f.ck, wire, sizeof wire, true));
    cwk_event_encode(&up, wire);
    CHECK(cw_keyer_event_rx(&f.ck, wire, sizeof wire, true));
    run(&f, 12);
    CHECK_EQ_INT(0xfe, f.ck.rx_hold);            /* 0xff while down, decremented every ms */
    CHECK(cw_keyer_rx_hold(&f.ck));
    run(&f, 10);
    CHECK_EQ_INT(4, f.ck.rx_hold);               /* set to 5 when the up event played, then counts down */
    run(&f, 5);
    CHECK_EQ_INT(0, f.ck.rx_hold);
    CHECK(!cw_keyer_rx_hold(&f.ck));

    /* Type 5 events do not touch the counter. */
    struct fixture g;
    setup(&g, false);
    run(&g, 2);
    cwk_event_encode(&down, wire);
    CHECK(cw_keyer_event_rx(&g.ck, wire, sizeof wire, false));
    run(&g, 30);
    CHECK(g.ck.key_down);
    CHECK_EQ_INT(0, g.ck.rx_hold);
}

static void test_purge(void)
{
    struct fixture f;
    setup(&f, false);
    f.ck.gen_tick = 1000;
    f.ck.cfg.ptt_as_ptt = true;
    run(&f, 3);
    CHECK(send_char(&f, CWK_ASCII_CHAR, 1, 'E'));
    CHECK(send_char(&f, CWK_ASCII_CHAR, 2, 'E'));
    run(&f, 1);                                   /* first character turned into events */
    CHECK(f.ck.event_count != 0);
    const size_t acks = f.mock.ack_count;

    uint8_t msg[CWK_ASCII_MSG_LEN];
    ascii_msg(msg, CWK_ASCII_PURGE, 77, 0, 0, 0, 'Z');
    CHECK(cw_keyer_ascii_rx(&f.ck, msg, sizeof msg));
    CHECK_EQ_INT(0, f.ck.ascii_count);
    CHECK_EQ_INT(0, f.ck.event_count);
    CHECK_EQ_INT(0, f.ck.gen_tick);
    CHECK(!f.ck.done_pending);
    CHECK_EQ_INT(acks + 2, f.mock.ack_count);
    /* pending character-complete ack first, then the purge ack with all ten slots free */
    CHECK_EQ_INT(CWK_ACK_DONE, f.mock.acks[acks][0]);
    CHECK_EQ_INT(1, f.mock.acks[acks][1]);
    CHECK_EQ_INT(CWK_ACK_PURGED, f.mock.acks[acks + 1][0]);
    CHECK_EQ_INT(77, f.mock.acks[acks + 1][1]);
    CHECK_EQ_INT(10, f.mock.acks[acks + 1][2]);
    CHECK_EQ_INT('Z', f.mock.acks[acks + 1][3]);
    CHECK(!f.mock.ptt_requests[f.mock.ptt_count - 1]);
    CHECK(!f.mock.outs[f.mock.out_count - 1].level);
    CHECK(log_contains(&f.mock, "text buffers cleared"));
}

static void test_output_routing(void)
{
    struct fixture f;
    setup(&f, false);
    f.ck.cfg.out_mode[0] = 0;
    f.ck.cfg.out_mode[1] = CWK_OUT_KEYER;
    f.ck.cfg.out_mode[2] = CWK_OUT_KEYER;
    f.ck.cfg.ptt_as_ptt = true;
    run(&f, 2);
    CHECK(push(&f.ck, 4000, 0, false));
    run(&f, 30);
    /* PTT: request, no PTT-mode output; key: OUT1 and OUT2 together, never OUT0. */
    CHECK(f.mock.ptt_count >= 1 && f.mock.ptt_requests[0]);
    size_t out1 = 0, out2 = 0, out0 = 0;
    for (size_t i = 0; i < f.mock.out_count; ++i) {
        out0 += f.mock.outs[i].out == 0 ? 1u : 0u;
        out1 += f.mock.outs[i].out == 1 ? 1u : 0u;
        out2 += f.mock.outs[i].out == 2 ? 1u : 0u;
    }
    CHECK_EQ_INT(0, out0);
    CHECK_EQ_INT(1, out1);
    CHECK_EQ_INT(1, out2);
}

static void test_set_config(void)
{
    struct fixture f;
    setup(&f, false);
    run(&f, 2);
    CHECK(push(&f.ck, 4000, 0, false));
    CHECK_EQ_INT(1, f.ck.event_count);
    struct cw_keyer_config cfg = base_config(false);
    cfg.speed_wpm = 30;
    cw_keyer_set_config(&f.ck, &cfg);
    CHECK_EQ_INT(0, f.ck.event_count);
    CHECK_EQ_INT(30, cw_keyer_speed_wpm(&f.ck));
    CHECK(f.mock.out_count >= 2);                 /* key and PTT lines forced off first */
    CHECK(!f.mock.outs[0].level && !f.mock.outs[1].level);
}

/* ---- control panel keyer ---- */

struct contact_script {
    bool tip;
    bool ring;
};

static void hold(struct fixture *f, bool tip, bool ring, unsigned ms)
{
    f->ck.in.paddle_tip_closed = tip;
    f->ck.in.paddle_ring_closed = ring;
    run(f, ms);
}

static void test_cp_single_dit(void)
{
    struct fixture f;
    setup(&f, true);
    hold(&f, true, false, 1);                     /* tap */
    hold(&f, false, false, 400);

    CHECK(f.mock.sent_count == 2);
    if (f.mock.sent_count >= 2) {
        const struct cwk_event *down = &f.mock.sent[0];
        const struct cwk_event *up = &f.mock.sent[1];
        CHECK_EQ_INT(1, down->tick);
        CHECK_EQ_INT(1, down->key);
        CHECK_EQ_INT(0, down->delay_ms);      /* latched on an idle tick; none came before the tap */
        CHECK_EQ_INT(60, down->dit_ms);
        CHECK_EQ_INT(1, down->seq);
        CHECK_EQ_INT(0, up->key);
        CHECK_EQ_INT(2, up->seq);
        CHECK_EQ_INT(60, up->tick - down->tick);
    }
    CHECK_EQ_INT(1, f.mock.tone_count);
    CHECK_EQ_INT(800, f.mock.tones[0].hz);
    CHECK_EQ_INT(20, f.mock.tones[0].db);
    CHECK_EQ_INT(1000, f.mock.tones[0].ms);
    CHECK_EQ_INT(1, f.mock.release_count);
    CHECK_EQ_INT(15, f.mock.release_ms[0]);       /* lf delay + 5 */

    /* WinKeyer hook: manual paddling on at the first element, off two dits after the last. */
    CHECK_EQ_INT(2, f.mock.hook_count);
    CHECK(f.mock.hooks[0]);
    CHECK(!f.mock.hooks[1]);
    CHECK_EQ_INT(1, f.mock.hook_at[0]);
    CHECK_EQ_INT(240, f.mock.hook_at[1]);         /* key up at 61, then one dit gap and two more dits */
    CHECK(!f.ck.key_active);
}

static void test_cp_dah_and_reverse(void)
{
    struct fixture f;
    setup(&f, true);
    hold(&f, false, true, 1);
    hold(&f, false, false, 300);
    CHECK(f.mock.sent_count >= 2);
    CHECK_EQ_INT(180, f.mock.sent[1].tick - f.mock.sent[0].tick);

    struct fixture r;
    setup(&r, true);
    r.ck.cfg.paddle_reverse = true;
    hold(&r, true, false, 1);                     /* tip is the dah paddle when reversed */
    hold(&r, false, false, 300);
    CHECK(r.mock.sent_count >= 2);
    CHECK_EQ_INT(180, r.mock.sent[1].tick - r.mock.sent[0].tick);
}

static void test_cp_squeeze_alternates(void)
{
    struct fixture f;
    setup(&f, true);
    hold(&f, true, true, 700);                    /* squeeze: dah first, then dit, dah, dit... */
    hold(&f, false, false, 600);
    uint32_t lengths[8];
    size_t n = 0;
    for (size_t i = 0; i + 1 < f.mock.sent_count && n < 8; i += 2) {
        lengths[n++] = f.mock.sent[i + 1].tick - f.mock.sent[i].tick;
    }
    CHECK(n >= 4);
    if (n >= 4) {
        CHECK_EQ_INT(180, lengths[0]);
        CHECK_EQ_INT(60, lengths[1]);
        CHECK_EQ_INT(180, lengths[2]);
        CHECK_EQ_INT(60, lengths[3]);
    }
    /* Element spacing inside a character is one dit. */
    CHECK_EQ_INT(60, f.mock.sent[2].tick - f.mock.sent[1].tick);
}

static void test_cp_squeeze_old_type_repeats_dah(void)
{
    struct fixture f;
    setup(&f, true);
    f.ck.cfg.iambic = CWK_IAMBIC_SQUEEZE;
    hold(&f, true, true, 700);
    hold(&f, false, false, 600);
    size_t downs = 0;
    for (size_t i = 0; i < f.mock.sent_count; ++i) {
        if (f.mock.sent[i].key != 0) {
            CHECK_EQ_INT(180, f.mock.sent[i + 1].tick - f.mock.sent[i].tick);
            ++downs;
        }
    }
    CHECK(downs >= 3);
}

static void test_cp_mode_b_memory(void)
{
    /* Mode B remembers a paddle tapped during the element; mode A does not. */
    for (unsigned mode = CWK_IAMBIC_MODE_A; mode <= CWK_IAMBIC_MODE_B; ++mode) {
        struct fixture f;
        setup(&f, true);
        f.ck.cfg.iambic = (uint8_t)mode;
        hold(&f, false, true, 1);                 /* dah starts */
        hold(&f, false, false, 20);
        hold(&f, true, false, 5);                 /* dit tapped mid-element */
        hold(&f, false, false, 500);
        const size_t expected = mode == CWK_IAMBIC_MODE_B ? 4u : 2u;
        CHECK_EQ_INT(expected, f.mock.sent_count);
    }
}

static void test_cp_char_space_mode(void)
{
    struct fixture f;
    setup(&f, true);
    f.ck.cfg.iambic = CWK_IAMBIC_MODE_B_AUTO_SPACE;
    hold(&f, true, false, 1);
    hold(&f, false, false, 130);
    CHECK_EQ_INT(CWK_CP_CHAR_SPACE, f.ck.cp_state);
    /* A paddle pressed during the character space is remembered and sent after it. */
    hold(&f, true, false, 1);
    hold(&f, false, false, 5);
    CHECK_EQ_INT(CWK_CP_CHAR_SPACE, f.ck.cp_state);
    CHECK_EQ_INT(2, f.mock.sent_count);
    hold(&f, false, false, 200);
    CHECK_EQ_INT(4, f.mock.sent_count);
    /* Down at tick 1, up at 61, so the gap and character space total 3 dits: next down at 241. */
    CHECK_EQ_INT(241, f.mock.sent[2].tick);
}

static void test_cp_straight_key(void)
{
    struct fixture f;
    setup(&f, true);
    f.ck.in.straight_key_closed = true;
    run(&f, 100);
    CHECK_EQ_INT(1, f.mock.sent_count);
    CHECK(f.ck.key_active);
    CHECK_EQ_INT(CWK_CP_ELEMENT, f.ck.cp_state);
    f.ck.in.straight_key_closed = false;
    run(&f, 2);
    CHECK_EQ_INT(2, f.mock.sent_count);
    CHECK(!f.ck.key_active);
    CHECK_EQ_INT(0, f.mock.sent[1].key);
    CHECK_EQ_INT(101, f.mock.sent[1].tick);

    /* The break-in ends 2 dits after the key-up, as after a paddled element: the paddle hook goes off. */
    CHECK(f.mock.hook_count >= 1);
    CHECK(f.mock.hooks[f.mock.hook_count - 1]);
    run(&f, 2u * f.ck.cp_dit_ms);
    CHECK(!f.mock.hooks[f.mock.hook_count - 1]);

    /* The contact only counts in "IN0 mode" straight key, the USB DTR line always does. */
    struct fixture g;
    setup(&g, true);
    g.ck.cfg.in0_mode = 0;
    g.ck.in.straight_key_closed = true;
    run(&g, 5);
    CHECK_EQ_INT(0, g.mock.sent_count);
    g.ck.in.usb_dtr_cw = true;
    run(&g, 5);
    CHECK_EQ_INT(1, g.mock.sent_count);

    /* A held straight key is cut after 1000 ms. */
    struct fixture h;
    setup(&h, true);
    h.ck.in.straight_key_closed = true;
    run(&h, 1100);
    CHECK(h.mock.sent_count >= 2);
    CHECK_EQ_INT(0, h.mock.sent[1].key);
    CHECK_EQ_INT(1000, h.mock.sent[1].tick - h.mock.sent[0].tick);
}

static void test_cp_disabled_and_outputs(void)
{
    struct fixture f;
    setup(&f, true);
    f.ck.cfg.enable = false;
    hold(&f, true, false, 50);
    CHECK_EQ_INT(0, f.mock.sent_count);

    struct fixture g;
    setup(&g, true);
    g.ck.cfg.sidetone_hz = 0;
    hold(&g, true, false, 1);
    hold(&g, false, false, 100);
    CHECK_EQ_INT(0, g.mock.tone_count);           /* no sidetone, no release */
    CHECK_EQ_INT(0, g.mock.release_count);
    struct output_change keys[4];
    CHECK_EQ_INT(2, key_changes(&g.mock, 0, keys, 4));
    CHECK(keys[0].level && !keys[1].level);
    /* A control panel does not run the radio-site hold-off counter. */
    CHECK_EQ_INT(0, g.ck.rx_hold);
}

static void test_cp_sidetone_source_gates(void)
{
    /* Key input off, paddle on: IN0 straight key and USB DTR key without local tone; paddle still sounds. */
    struct fixture f;
    setup(&f, true);
    f.ck.cfg.sidetone_key_input = false;
    f.ck.cfg.sidetone_paddle = true;
    f.ck.in.straight_key_closed = true;
    run(&f, 10);
    f.ck.in.straight_key_closed = false;
    run(&f, 200);
    CHECK_EQ_INT(2, f.mock.sent_count);
    CHECK_EQ_INT(0, f.mock.tone_count);
    CHECK_EQ_INT(0, f.mock.release_count);
    struct output_change keys[8];
    CHECK_EQ_INT(2, key_changes(&f.mock, 0, keys, 8));
    CHECK(keys[0].level && !keys[1].level);

    f.ck.in.usb_dtr_cw = true;
    run(&f, 10);
    f.ck.in.usb_dtr_cw = false;
    run(&f, 200);
    CHECK_EQ_INT(4, f.mock.sent_count);
    CHECK_EQ_INT(0, f.mock.tone_count);
    CHECK_EQ_INT(0, f.mock.release_count);

    hold(&f, true, false, 1);
    hold(&f, false, false, 100);
    CHECK_EQ_INT(6, f.mock.sent_count);
    CHECK_EQ_INT(1, f.mock.tone_count);
    CHECK_EQ_INT(1, f.mock.release_count);

    /* Paddle off, key input on: paddle keys without local tone; straight key still sounds. */
    struct fixture g;
    setup(&g, true);
    g.ck.cfg.sidetone_key_input = true;
    g.ck.cfg.sidetone_paddle = false;
    hold(&g, true, false, 1);
    hold(&g, false, false, 200);
    CHECK_EQ_INT(2, g.mock.sent_count);
    CHECK_EQ_INT(0, g.mock.tone_count);
    CHECK_EQ_INT(0, g.mock.release_count);
    CHECK_EQ_INT(2, key_changes(&g.mock, 0, keys, 8));
    CHECK(keys[0].level && !keys[1].level);

    g.ck.in.straight_key_closed = true;
    run(&g, 10);
    g.ck.in.straight_key_closed = false;
    run(&g, 200);
    CHECK_EQ_INT(4, g.mock.sent_count);
    CHECK_EQ_INT(1, g.mock.tone_count);
    CHECK_EQ_INT(1, g.mock.release_count);

    /* Morse text player (IP announcement) is not gated by the key-input or paddle switches. */
    struct fixture h;
    setup(&h, true);
    h.ck.cfg.sidetone_key_input = false;
    h.ck.cfg.sidetone_paddle = false;
    cw_keyer_play_text(&h.ck, "E");
    run(&h, 300);
    CHECK_EQ_INT(1, h.mock.tone_count);
}

static void test_cp_key_param_follows_setting(void)
{
    struct fixture f;
    setup(&f, true);
    f.ck.cfg.key_delay_ms = 250;
    run(&f, 3);
    hold(&f, true, false, 1);
    CHECK_EQ_INT(1, f.mock.sent_count);
    CHECK_EQ_INT(250, f.mock.sent[0].delay_ms);
}

/* ---- Morse text ---- */

static void test_text_player(void)
{
    struct fixture f;
    setup(&f, true);
    cw_keyer_play_text(&f.ck, "E E");
    CHECK(cw_keyer_text_active(&f.ck));
    run(&f, 1);
    CHECK_EQ_INT(0, f.mock.tone_count);           /* first tick fetches the pattern */
    CHECK(log_contains(&f.mock, "keyer: 'E' is ."));
    run(&f, 120);
    CHECK_EQ_INT(0, f.mock.tone_count);           /* two dits of lead-in */
    run(&f, 1);
    CHECK_EQ_INT(1, f.mock.tone_count);
    CHECK_EQ_INT(122, f.mock.tones[0].at_ms);
    CHECK_EQ_INT(800, f.mock.tones[0].hz);
    CHECK_EQ_INT(20, f.mock.tones[0].db);
    CHECK_EQ_INT(60, f.mock.tones[0].ms);

    run(&f, 2000);
    CHECK(!cw_keyer_text_active(&f.ck));
    CHECK_EQ_INT(2, f.mock.tone_count);
    /* second E: element (2 dits), the space (6 dits) and the lead-in of E (2 dits) later */
    CHECK_EQ_INT(120 + 360 + 120 + 3, f.mock.tones[1].at_ms - f.mock.tones[0].at_ms);
    /* The paddle FSM did not run meanwhile. */
    CHECK_EQ_INT(0, f.mock.sent_count);
}

static void test_text_dash_and_volume(void)
{
    struct fixture f;
    setup(&f, true);
    f.ck.cfg.audio_tone_db = 33;
    cw_keyer_play_text(&f.ck, "T");
    run(&f, 130);
    CHECK_EQ_INT(1, f.mock.tone_count);
    CHECK_EQ_INT(180, f.mock.tones[0].ms);        /* a dash is three dits, no weight */
    CHECK_EQ_INT(33, f.mock.tones[0].db);         /* "Audio tones" volume wins when non-zero */
    run(&f, 300);
    CHECK(!cw_keyer_text_active(&f.ck));
    CHECK_EQ_INT(1, f.mock.tone_count);

    cw_keyer_play_text(&f.ck, "TTTT");
    cw_keyer_text_stop(&f.ck);
    CHECK(!cw_keyer_text_active(&f.ck));

    /* Long text is cut at 32 characters. */
    cw_keyer_play_text(&f.ck, "123456789012345678901234567890123456789");
    CHECK_EQ_INT(CWK_TEXT_MAX, strlen(f.ck.text));

    /* Unsupported characters give a six dit pause and no tone; the player runs with the keyer
     * disabled. */
    struct fixture g;
    setup(&g, true);
    g.ck.cfg.enable = false;
    cw_keyer_play_text(&g.ck, "@");
    run(&g, 1);
    CHECK_EQ_INT(360, g.ck.text_count);
    run(&g, 400);
    CHECK(!cw_keyer_text_active(&g.ck));
    CHECK_EQ_INT(0, g.mock.tone_count);
}

static void test_text_ip_address(void)
{
    struct fixture f;
    setup(&f, true);
    f.ck.cfg.speed_wpm = 40;                      /* dit 30 ms */
    cw_keyer_play_text(&f.ck, "10.0");
    run(&f, 5000);
    CHECK(!cw_keyer_text_active(&f.ck));
    /* 1 (5 elements) 0 (5) . (6) 0 (5) */
    CHECK_EQ_INT(21, f.mock.tone_count);
}

int main(void)
{
    RUN(test_tables_and_wire);
    RUN(test_speed_source);
    RUN(test_flags);
    RUN(test_event_queue);
    RUN(test_ascii_rx);
    RUN(test_ascii_clears_event_flag);
    RUN(test_generate_events);
    RUN(test_generate_space_and_word_end);
    RUN(test_replay_timing);
    RUN(test_replay_holds_a_repeated_key_down);
    RUN(test_replay_without_delay_plays_late_events_at_once);
    RUN(test_replay_resync_and_seq_error);
    RUN(test_replay_far_event_does_not_hold_ptt);
    RUN(test_abort_drops_queue_and_outputs);
    RUN(test_zero_weight_gives_a_short_dah);
    RUN(test_replay_aligned_clock_is_kept);
    RUN(test_key_stuck_timeout);
    RUN(test_rx_hold);
    RUN(test_purge);
    RUN(test_output_routing);
    RUN(test_set_config);
    RUN(test_cp_single_dit);
    RUN(test_cp_dah_and_reverse);
    RUN(test_cp_squeeze_alternates);
    RUN(test_cp_squeeze_old_type_repeats_dah);
    RUN(test_cp_mode_b_memory);
    RUN(test_cp_char_space_mode);
    RUN(test_cp_straight_key);
    RUN(test_cp_disabled_and_outputs);
    RUN(test_cp_sidetone_source_gates);
    RUN(test_cp_key_param_follows_setting);
    RUN(test_text_player);
    RUN(test_text_dash_and_volume);
    RUN(test_text_ip_address);
    return test_report("cw_keyer");
}
