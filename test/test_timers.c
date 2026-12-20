/* SPDX-License-Identifier: GPL-3.0-or-later */
/* TIMER0 pulse engine and TIMER2 1 ms tick. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fw_serial_vectors.h"
#include "io/timers.h"
#include "serial/uart_com.h"
#include "test.h"

static char trace_buf[1024];
static int sink_calls;
static size_t sink_longest;
static void sink(void *ctx, const char *text)
{
    (void)ctx;
    ++sink_calls;
    if (strlen(text) > sink_longest) {
        sink_longest = strlen(text);
    }
    strncat(trace_buf, text, sizeof trace_buf - strlen(trace_buf) - 1);
}

static void test_vectors(void)
{
    CHECK_EQ_INT(PULSE_FRAME_LEN, 47);
    CHECK(memcmp(ptt_marker_on, FW_PTT_ON, 47) == 0);
    CHECK(memcmp(ptt_marker_off, FW_PTT_OFF, 47) == 0);
    CHECK(pulse_is_ptt_on(FW_PTT_ON, 47));
    CHECK(!pulse_is_ptt_on(FW_PTT_OFF, 47));
    CHECK(pulse_is_ptt_off(FW_PTT_OFF, 47));
    CHECK(!pulse_is_ptt_off(FW_PTT_OFF, 46));
    CHECK(!pulse_is_ptt_on(FW_PTT_ON, 48));
    CHECK_EQ_STR("tx:", FW_STR_TX);
    CHECK_EQ_STR("rx:", FW_STR_RX);
}

static void test_plans(void)
{
    struct timer0_plan p;
    CHECK(!timer0_plan_for(true, 5, &p));
    CHECK(timer0_plan_for(true, 6, &p));
    CHECK_EQ_INT(0x00c00000u, p.pinsel3_or);
    CHECK_EQ_INT(0x30, p.ccr);
    CHECK(p.start);
    CHECK_EQ_INT(4, p.vic_irq);
    CHECK(timer0_plan_for(false, 9, &p));
    CHECK_EQ_INT(0x0c000000u, p.pinsel3_or);
    CHECK_EQ_INT(0x08, p.mcr);
    CHECK_EQ_INT(0xc2, p.emr);
    CHECK(!p.start);
    CHECK_EQ_INT(0x0c, p.pclksel0_or);
    CHECK_EQ_INT(2, p.pconp_or);

    struct timer2_plan t = timer2_plan_for();
    CHECK_EQ_INT(8999, t.mr0);
    CHECK_EQ_INT(3, t.mcr);
    CHECK_EQ_INT(26, t.vic_irq);
    CHECK_EQ_INT(0x3000, t.pclksel1_or);
    CHECK_EQ_INT(0x400000, t.pconp_or);
}

/* Run the replay ISR to completion, collecting the times of the falling edges and the trace. */
struct run {
    uint32_t falling[600];
    int falling_count;
    int end_events;
};

static void run_replay(struct pulse *p, uint32_t mr1_start, struct run *r)
{
    bool high = true;               /* EMR = 0xc2: output idles high */
    uint32_t mr1 = mr1_start;
    memset(r, 0, sizeof *r);
    for (int guard = 0; guard < 5000; ++guard) {
        high = !high;               /* the match toggles the pin, then the ISR runs */
        if (!high) {
            r->falling[r->falling_count++] = mr1;
        }
        uint8_t index_before = p->index;
        uint8_t length_before = p->length;
        struct pulse_tx_step step = pulse_tx_match(p, high, mr1);
        if (high && index_before >= length_before) {
            ++r->end_events;
        }
        if (step.stop) {
            return;
        }
        mr1 = step.mr1;
    }
    CHECK(false);
}

static void test_replay_timing(void)
{
    struct pulse p;
    pulse_init(&p, PULSE_ROLE_REPLAY);
    uint32_t mr1 = 0;
    CHECK(pulse_tx_ptt_on(&p, 1000, &mr1));
    CHECK_EQ_INT(1000 + 18000, mr1);
    CHECK(!pulse_tx_ptt_on(&p, 1000, &mr1));   /* busy */

    /* oracle: low 1 unit, then high (s+1) units, per symbol; then the end marker stops the timer */
    uint32_t t = mr1;
    uint32_t expect_falling[PULSE_FRAME_LEN + 1];
    int n = 0;
    expect_falling[n++] = t;                   /* first match: high -> low */
    for (int i = 0; i < PULSE_FRAME_LEN; ++i) {
        t += PULSE_UNIT_TICKS;                 /* low phase */
        t += ((uint32_t)FW_PTT_ON[i] + 1u) * PULSE_UNIT_TICKS;
        expect_falling[n++] = t;
    }
    struct run r;
    run_replay(&p, mr1, &r);
    /* the final falling edge after the last symbol is the 48th */
    CHECK_EQ_INT(48, r.falling_count);
    for (int i = 0; i < r.falling_count && i < 48; ++i) {
        CHECK_EQ_INT(expect_falling[i], r.falling[i]);
    }
    CHECK_EQ_INT(1, r.end_events);
    CHECK(!p.replay_running);
    CHECK_EQ_INT(0, p.length);
    CHECK_EQ_INT(0, p.index);

    /* a second frame can start once idle */
    CHECK(pulse_tx_ptt_on(&p, 5, &mr1));
}

static void test_play_repeat_count_semantics(void)
{
    struct pulse p;
    uint32_t mr1 = 0;
    pulse_init(&p, PULSE_ROLE_REPLAY);

    /* a non-zero count is stored before the start and survives a rejected one */
    CHECK(pulse_tx_play(&p, FW_PTT_OFF, 47, 4, 100, &mr1));
    CHECK_EQ_INT(100 + 18000, mr1);
    CHECK_EQ_INT(4, p.repeats);
    CHECK(!pulse_tx_play(&p, FW_PTT_OFF, 47, 6, 200, &mr1));   /* busy */
    CHECK_EQ_INT(6, p.repeats);

    /* a zero count (type-7 replay, PTT-on frame) never touches the stored one, even when it is rejected or accepted */
    CHECK(!pulse_tx_play(&p, FW_PTT_ON, 47, 0, 300, &mr1));
    CHECK_EQ_INT(6, p.repeats);
    struct run r;
    run_replay(&p, 100 + 18000, &r);
    CHECK_EQ_INT(7, r.end_events);                              /* the frame plus the six stored repeats */
    CHECK_EQ_INT(0, p.repeats);
    CHECK(pulse_tx_play(&p, FW_PTT_ON, 47, 0, 0, &mr1));
    CHECK_EQ_INT(0, p.repeats);
}

static void test_replay_repeats_and_trace(void)
{
    struct pulse p;
    pulse_init(&p, PULSE_ROLE_REPLAY);
    p.debug = true;
    p.print = sink;
    trace_buf[0] = 0;
    uint32_t mr1 = 0;
    CHECK(pulse_tx_ptt_off(&p, 0, &mr1));
    struct run r;
    run_replay(&p, mr1, &r);
    CHECK_EQ_INT(5, r.end_events);             /* initial play + 4 repeats */

    /* trace of one play: "tx:" then the symbols, then " [47]\n" */
    char one[256] = "tx:";
    for (int i = 0; i < 47; ++i) {
        char d[8];
        snprintf(d, sizeof d, FW_STR_PULSE_SYMBOL, (unsigned)FW_PTT_OFF[i]);
        strcat(one, d);
    }
    char tail[24];
    snprintf(tail, sizeof tail, FW_STR_PULSE_END, 47u);
    strcat(one, tail);
    char all[1400] = "";
    for (int i = 0; i < 5; ++i) {
        strcat(all, one);
    }
    CHECK_EQ_STR(all, trace_buf);

    /* rejections */
    struct pulse q;
    pulse_init(&q, PULSE_ROLE_CAPTURE);
    CHECK(!pulse_tx_start(&q, FW_PTT_ON, 47, 0, &mr1));
    pulse_init(&q, PULSE_ROLE_REPLAY);
    CHECK(!pulse_tx_start(&q, FW_PTT_ON, 0, 0, &mr1));
    uint8_t too_long[65] = { 0 };
    CHECK(!pulse_tx_start(&q, too_long, 65, 0, &mr1));
    uint8_t sixty4[64] = { 0 };
    CHECK(pulse_tx_start(&q, sixty4, 64, 0, &mr1));
    /* ptt_off sets its repeat count even when the start is refused */
    q.repeats = 0;
    CHECK(!pulse_tx_ptt_off(&q, 0, &mr1));
    CHECK_EQ_INT(4, q.repeats);
}

static void test_capture_roundtrip(void)
{
    const uint8_t *frames[2] = { FW_PTT_ON, FW_PTT_OFF };
    for (int f = 0; f < 2; ++f) {
        struct pulse tx;
        struct pulse rx;
        pulse_init(&tx, PULSE_ROLE_REPLAY);
        pulse_init(&rx, PULSE_ROLE_CAPTURE);
        rx.debug = true;
        rx.print = sink;
        trace_buf[0] = 0;
        uint32_t mr1 = 0;
        CHECK(pulse_tx_start(&tx, frames[f], 47, 0, &mr1));
        struct run r;
        run_replay(&tx, mr1, &r);

        uint32_t clock = 0xffffff00u;           /* start near the wrap point: differences are modular */
        struct pulse_rx_regs regs = { false, 0, false, 0 };
        for (int i = 0; i < r.falling_count; ++i) {
            regs = pulse_rx_capture(&rx, clock + r.falling[i]);
            CHECK(regs.set_mr0 && regs.mr0 == clock + r.falling[i] + PULSE_RX_SILENCE_TICKS);
            CHECK(regs.set_mcr && regs.mcr == 1);
        }
        CHECK_EQ_INT(0, rx.length);
        regs = pulse_rx_silence(&rx);
        CHECK(regs.set_mcr && regs.mcr == 0 && !regs.set_mr0);
        CHECK_EQ_INT(47, rx.length);
        const uint8_t *got = NULL;
        CHECK_EQ_INT(47, pulse_rx_take(&rx, &got));
        CHECK(got != NULL && memcmp(got, frames[f], 47) == 0);
        CHECK_EQ_INT(0, pulse_rx_take(&rx, &got));
        CHECK(f == 0 ? pulse_is_ptt_on(got, 47) : pulse_is_ptt_off(got, 47));

        char expect[256] = "rx:";
        for (int i = 0; i < 47; ++i) {
            char d[8];
            snprintf(d, sizeof d, FW_STR_PULSE_SYMBOL, (unsigned)frames[f][i]);
            strcat(expect, d);
        }
        char tail[24];
        snprintf(tail, sizeof tail, FW_STR_PULSE_END, 47u);
        strcat(expect, tail);
        CHECK_EQ_STR(expect, trace_buf);
    }
}

/* The interrupt prints a frame's trace as one line, not one call per symbol; a line too long for the buffer is split
 * without changing the text. */
static void test_trace_prints_once_per_frame(void)
{
    struct pulse p;
    pulse_init(&p, PULSE_ROLE_REPLAY);
    p.debug = true;
    p.print = sink;
    trace_buf[0] = 0;
    sink_calls = 0;
    uint32_t mr1 = 0;
    CHECK(pulse_tx_start(&p, FW_PTT_ON, 47, 0, &mr1));
    struct run r;
    run_replay(&p, mr1, &r);
    CHECK_EQ_INT(1, sink_calls);
    CHECK_EQ_INT('\n', trace_buf[strlen(trace_buf) - 1]);

    /* 64 three-digit symbols: "tx:", 192 digits and " [64]\n" do not fit one line */
    uint8_t wide[PULSE_MAX_SYMBOLS];
    memset(wide, 200, sizeof wide);
    pulse_init(&p, PULSE_ROLE_REPLAY);
    p.debug = true;
    p.print = sink;
    trace_buf[0] = 0;
    sink_calls = 0;
    sink_longest = 0;
    CHECK(pulse_tx_start(&p, wide, sizeof wide, 0, &mr1));
    run_replay(&p, mr1, &r);
    char expect[256] = "tx:";
    for (size_t i = 0; i < sizeof wide; ++i) {
        strcat(expect, "200");
    }
    strcat(expect, " [64]\n");
    CHECK_EQ_STR(expect, trace_buf);
    CHECK(sink_calls > 1);
    CHECK(sink_longest < PULSE_TRACE_MAX);

    /* a capture aborted by a short interval: its partial line comes out at once */
    struct pulse rx;
    pulse_init(&rx, PULSE_ROLE_CAPTURE);
    rx.debug = true;
    rx.print = sink;
    trace_buf[0] = 0;
    sink_calls = 0;
    uint32_t t = 1000;
    (void)pulse_rx_capture(&rx, t);
    t += PULSE_RX_THREE_TICKS;
    (void)pulse_rx_capture(&rx, t);          /* symbol 3 */
    t += 1;
    (void)pulse_rx_capture(&rx, t);          /* too short: the frame is dropped and its partial line printed */
    CHECK_EQ_INT(1, sink_calls);
    CHECK_EQ_STR("rx:3", trace_buf);
    (void)pulse_rx_capture(&rx, t + 100000);  /* a new frame starts */
    (void)pulse_rx_capture(&rx, t + 100000 + PULSE_RX_MIN_TICKS);
    CHECK_EQ_INT(1, sink_calls);
    (void)pulse_rx_silence(&rx);
    CHECK_EQ_INT(2, sink_calls);
    CHECK_EQ_STR("rx:3rx:0 [1]\n", trace_buf);
}

static void test_capture_thresholds(void)
{
    struct pulse rx;
    pulse_init(&rx, PULSE_ROLE_CAPTURE);
    uint32_t t = 100;
    struct pulse_rx_regs regs = pulse_rx_capture(&rx, t);          /* first edge starts the frame */
    CHECK(rx.rx_active);
    CHECK_EQ_INT(0, rx.rx_count);
    (void)regs;

    static const struct { uint32_t interval; int symbol; } cases[] = {
        { 2700, 0 }, { 4499, 0 }, { 4500, 1 }, { 7199, 1 }, { 7200, 3 }, { 20000, 3 },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        t += cases[i].interval;
        pulse_rx_capture(&rx, t);
        CHECK_EQ_INT(cases[i].symbol, rx.symbols[i]);
    }
    CHECK_EQ_INT(6, rx.rx_count);

    /* a too-short interval aborts the frame and disables the timeout match */
    t += 2699;
    regs = pulse_rx_capture(&rx, t);
    CHECK(!rx.rx_active);
    CHECK(regs.set_mcr && regs.mcr == 0);
    CHECK_EQ_INT(0, rx.length);          /* nothing is published: the timeout interrupt is off */
    rx.length = 3;
    pulse_rx_clear(&rx);
    CHECK_EQ_INT(0, rx.length);

    /* a frame is capped at 64 symbols; excess edges are ignored */
    pulse_init(&rx, PULSE_ROLE_CAPTURE);
    t = 0;
    pulse_rx_capture(&rx, t);
    for (int i = 0; i < 80; ++i) {
        t += 3600;
        pulse_rx_capture(&rx, t);
    }
    CHECK_EQ_INT(64, rx.rx_count);
    pulse_rx_silence(&rx);
    CHECK_EQ_INT(64, rx.length);

    /* silence without any symbol publishes nothing */
    pulse_init(&rx, PULSE_ROLE_CAPTURE);
    pulse_rx_capture(&rx, 5);
    pulse_rx_silence(&rx);
    CHECK_EQ_INT(0, rx.length);

    /* a new symbol invalidates an untaken frame */
    pulse_init(&rx, PULSE_ROLE_CAPTURE);
    pulse_rx_capture(&rx, 0);
    pulse_rx_capture(&rx, 3600);
    pulse_rx_silence(&rx);
    CHECK_EQ_INT(1, rx.length);
    pulse_rx_capture(&rx, 100000);
    pulse_rx_capture(&rx, 103600);
    CHECK_EQ_INT(0, rx.length);
}

static void test_tick(void)
{
    struct ms_timers t;
    memset(&t, 0, sizeof t);
    t.rx_idle_ms = 0xffff;
    t.ack_ms = 2;
    t.echo_hold_ms = 1;
    t.forward_hold_ms = 0;
    t.sip_nonce_secret = 0xffffffffu;
    timers_tick_1ms(&t, NULL, NULL);
    CHECK_EQ_INT(0, t.rx_idle_ms);                 /* up-counters wrap */
    CHECK_EQ_INT(0, t.sip_nonce_secret);
    CHECK_EQ_INT(1, t.tx_age_ms);
    CHECK_EQ_INT(1, t.tick_flag);
    CHECK_EQ_INT(1, t.ack_ms);
    CHECK_EQ_INT(0, t.echo_hold_ms);
    CHECK_EQ_INT(0, t.forward_hold_ms);            /* down-counters stop at 0 */
    CHECK_EQ_INT(1, t.wifi_cmd_ms);
    CHECK_EQ_INT(1, t.wifi_read_ms);
    CHECK_EQ_INT(1, t.wifi_ms);
    timers_tick_1ms(&t, NULL, NULL);
    timers_tick_1ms(&t, NULL, NULL);
    CHECK_EQ_INT(0, t.ack_ms);
    CHECK_EQ_INT(0, t.echo_hold_ms);

    /* all eleven down counters */
    uint16_t *down[] = { &t.ack_ms, &t.poll_holdoff_ms, &t.spare_ms, &t.rg_skip_ms[0], &t.rg_skip_ms[1],
                         &t.rg_block_ms[0], &t.rg_block_ms[1], &t.forward_hold_ms, &t.ps_holdoff_ms, &t.wifi_delay_ms };
    for (size_t i = 0; i < sizeof down / sizeof down[0]; ++i) {
        *down[i] = 2;
    }
    t.echo_hold_ms = 2;
    timers_tick_1ms(&t, NULL, NULL);
    for (size_t i = 0; i < sizeof down / sizeof down[0]; ++i) {
        CHECK_EQ_INT(1, *down[i]);
    }
    CHECK_EQ_INT(1, t.echo_hold_ms);

    /* the tick drives the USB character timeout of COM1 and COM2 */
    struct uart_hal hal;
    memset(&hal, 0, sizeof hal);
    struct uart_port a;
    struct uart_port b;
    uint8_t ring_a[UART_RX_MAX + UART_TX_MAX];
    uint8_t ring_b[UART_RX_MAX + UART_COM_TX_MAX];
    uart_port_init(&a, UART_ID_0, &hal, ring_a, ring_a + UART_RX_MAX);
    uart_port_init(&b, UART_ID_3, &hal, ring_b, ring_b + UART_RX_MAX);
    a.char_timer_ms = 1;
    b.char_timer_ms = 2;
    timers_tick_1ms(&t, &a, &b);
    CHECK(a.idle_flag && !b.idle_flag);
    timers_tick_1ms(&t, &a, &b);
    CHECK(b.idle_flag);
}

int main(void)
{
    RUN(test_vectors);
    RUN(test_plans);
    RUN(test_replay_timing);
    RUN(test_replay_repeats_and_trace);
    RUN(test_play_repeat_count_semantics);
    RUN(test_capture_roundtrip);
    RUN(test_trace_prints_once_per_frame);
    RUN(test_capture_thresholds);
    RUN(test_tick);
    return test_report("timers");
}
