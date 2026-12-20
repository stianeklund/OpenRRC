/* SPDX-License-Identifier: GPL-3.0-or-later */
/* TIMER0 pulse engine and TIMER2 tick. */
#include "io/timers.h"

#include <string.h>

#include "serial/uart_com.h"

bool timer0_plan_for(bool panel, uint8_t board_rev, struct timer0_plan *out)
{
    if (board_rev < TIMER0_BOARD_REV_MIN) {
        return false;
    }
    memset(out, 0, sizeof *out);
    out->pclksel0_or = 0x0cu;
    out->pconp_or = 0x02u;
    out->vic_irq = 4;
    out->vic_priority = 1;
    if (panel) {
        out->pinsel3_or = 0x00c00000u;
        out->ccr = 0x30u;     /* CAP1: falling edge + interrupt */
        out->start = true;
    } else {
        out->pinsel3_or = 0x0c000000u;
        out->mcr = 0x08u;     /* interrupt on MR1 match */
        out->emr = 0xc2u;     /* EM1 = 1, toggle on MR1 match */
    }
    return true;
}

void pulse_init(struct pulse *p, enum pulse_role role)
{
    memset(p, 0, sizeof *p);
    p->role = role;
}

static void trace_flush(struct pulse *p)
{
    if (p->trace_len == 0) {
        return;
    }
    p->trace[p->trace_len] = '\0';
    p->trace_len = 0;
    if (p->print != NULL) {
        p->print(p->print_ctx, p->trace);
    }
}

static void trace_char(struct pulse *p, char ch)
{
    if (p->trace_len + 1u >= sizeof p->trace) {
        trace_flush(p);   /* a long replay frame continues on the next line */
    }
    p->trace[p->trace_len++] = ch;
}

static void trace_text(struct pulse *p, const char *text)
{
    while (*text != '\0') {
        trace_char(p, *text++);
    }
}

/* Decimal without printf or a divide: the timer interrupt runs this once per symbol. */
static void trace_number(struct pulse *p, unsigned value)
{
    unsigned hundreds = 0, tens = 0;
    while (value >= 100u) {
        value -= 100u;
        ++hundreds;
    }
    while (value >= 10u) {
        value -= 10u;
        ++tens;
    }
    if (hundreds != 0) {
        trace_char(p, (char)('0' + hundreds));
    }
    if (hundreds != 0 || tens != 0) {
        trace_char(p, (char)('0' + tens));
    }
    trace_char(p, (char)('0' + value));
}

/* "rx:" / "tx:" opens a frame's line; a line an aborted frame left open is printed first. */
static void trace_start(struct pulse *p, const char *text)
{
    trace_flush(p);
    trace_text(p, text);
}

static void trace_end(struct pulse *p, unsigned count)
{
    trace_text(p, " [");
    trace_number(p, count);
    trace_text(p, "]\n");
    trace_flush(p);
}

/* ---- capture ---- */

struct pulse_rx_regs pulse_rx_capture(struct pulse *p, uint32_t cr1)
{
    struct pulse_rx_regs regs = { true, cr1 + PULSE_RX_SILENCE_TICKS, true, 1u };
    uint32_t last = p->rx_last;
    p->rx_last = cr1;

    if (!p->rx_active) {
        p->rx_active = true;
        p->rx_count = 0;
        return regs;
    }
    uint32_t interval = cr1 - last;
    if (interval < PULSE_RX_MIN_TICKS) {
        p->rx_active = false;
        regs.mcr = 0;
        trace_flush(p);   /* the aborted frame's symbols, printed at once (no line end) */
        return regs;
    }
    if (p->rx_count < PULSE_MAX_SYMBOLS) {
        uint8_t symbol = 0;
        if (interval >= PULSE_RX_ONE_TICKS) {
            symbol = (interval >= PULSE_RX_THREE_TICKS) ? 3 : 1;
        }
        if (p->debug) {
            if (p->rx_count == 0) {
                trace_start(p, "rx:");
            }
            trace_number(p, symbol);
        }
        p->length = 0;
        p->symbols[p->rx_count] = symbol;
        ++p->rx_count;
    }
    return regs;
}

struct pulse_rx_regs pulse_rx_silence(struct pulse *p)
{
    struct pulse_rx_regs regs = { false, 0, true, 0 };
    p->rx_active = false;
    if (p->rx_count != 0) {
        p->length = p->rx_count;
        if (p->debug) {
            trace_end(p, p->rx_count);
        }
    }
    return regs;
}

uint8_t pulse_rx_take(struct pulse *p, const uint8_t **frame)
{
    uint8_t length = p->length;
    if (length != 0) {
        *frame = p->symbols;
        p->length = 0;
    }
    return length;
}

void pulse_rx_clear(struct pulse *p)
{
    p->length = 0;
}

/* ---- replay ---- */

bool pulse_tx_start(struct pulse *p, const uint8_t *symbols, size_t count, uint32_t tc, uint32_t *mr1)
{
    if (p->role != PULSE_ROLE_REPLAY || p->replay_running || count < 1 || count > PULSE_MAX_SYMBOLS) {
        return false;
    }
    memcpy(p->symbols, symbols, count);
    *mr1 = tc + PULSE_GAP_TICKS;
    p->length = (uint8_t)count;
    p->replay_running = true;
    return true;
}

bool pulse_tx_play(struct pulse *p, const uint8_t *symbols, size_t count, uint8_t extra_replays, uint32_t tc, uint32_t *mr1)
{
    if (extra_replays != 0) {
        p->repeats = extra_replays;       /* set even when the start is rejected */
    }
    return pulse_tx_start(p, symbols, count, tc, mr1);
}

bool pulse_tx_ptt_on(struct pulse *p, uint32_t tc, uint32_t *mr1)
{
    return pulse_tx_start(p, ptt_marker_on, PULSE_FRAME_LEN, tc, mr1);
}

bool pulse_tx_ptt_off(struct pulse *p, uint32_t tc, uint32_t *mr1)
{
    return pulse_tx_play(p, ptt_marker_off, PULSE_FRAME_LEN, PULSE_PTT_OFF_REPEATS, tc, mr1);
}

struct pulse_tx_step pulse_tx_match(struct pulse *p, bool output_high, uint32_t mr1)
{
    struct pulse_tx_step step = { mr1, false };

    if (!output_high) {
        step.mr1 = mr1 + PULSE_UNIT_TICKS;   /* low phase: one unit */
        return step;
    }
    if (p->index >= p->length) {
        if (p->debug) {
            trace_end(p, p->index);
        }
        p->index = 0;
        if (p->repeats != 0) {
            --p->repeats;
            step.mr1 = mr1 + PULSE_GAP_TICKS;
        } else {
            p->length = 0;
            p->replay_running = false;
            step.stop = true;
        }
        return step;
    }
    uint8_t symbol = p->symbols[p->index];
    if (p->debug) {
        if (p->index == 0) {
            trace_start(p, "tx:");
        }
        trace_number(p, symbol);
    }
    ++p->index;
    step.mr1 = mr1 + ((uint32_t)symbol + 1u) * PULSE_UNIT_TICKS;
    return step;
}

bool pulse_is_ptt_on(const uint8_t *data, size_t len)
{
    return len == PULSE_FRAME_LEN && memcmp(data, ptt_marker_on, PULSE_FRAME_LEN) == 0;
}

bool pulse_is_ptt_off(const uint8_t *data, size_t len)
{
    return len == PULSE_FRAME_LEN && memcmp(data, ptt_marker_off, PULSE_FRAME_LEN) == 0;
}

/* ---- TIMER2 ---- */

struct timer2_plan timer2_plan_for(void)
{
    struct timer2_plan plan = { 0x00003000u, 0x00400000u, TIMER2_MR0, 3u, 26, 1 };
    return plan;
}

static void count_down16(uint16_t *v)
{
    if (*v != 0) {
        --*v;
    }
}

void timers_tick_1ms(struct ms_timers *t, struct uart_port *com1, struct uart_port *com2)
{
    ++t->sip_nonce_secret;
    ++t->rx_idle_ms;
    ++t->tx_age_ms;
    t->tick_flag = 1;
    count_down16(&t->ack_ms);
    count_down16(&t->poll_holdoff_ms);
    count_down16(&t->spare_ms);
    count_down16(&t->rg_skip_ms[0]);
    count_down16(&t->rg_skip_ms[1]);
    count_down16(&t->rg_block_ms[0]);
    count_down16(&t->rg_block_ms[1]);
    count_down16(&t->forward_hold_ms);
    if (t->echo_hold_ms != 0) {
        --t->echo_hold_ms;
    }
    count_down16(&t->ps_holdoff_ms);
    count_down16(&t->wifi_delay_ms);
    ++t->wifi_cmd_ms;
    ++t->wifi_read_ms;
    ++t->wifi_ms;
    if (com1 != NULL) {
        uart_port_char_timeout_tick(com1);
    }
    if (com2 != NULL) {
        uart_port_char_timeout_tick(com2);
    }
}
