/* SPDX-License-Identifier: GPL-3.0-or-later */
/* TIMER0 pulse engine and TIMER2 millisecond tick.
 *
 * TIMER0 carries the 47-symbol "PTT mute marker" pulse frames between a control panel and a radio
 * (panel: capture, radio: replay). TIMER2 is the 1 ms system tick. Register access stays with the
 * caller: the ISR bodies take register values and return the register writes to perform. */
#ifndef RRC_TIMERS_H
#define RRC_TIMERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "io/ptt_marker.h"

struct uart_port;

enum {
    PULSE_MAX_SYMBOLS = 64,
    PULSE_FRAME_LEN = PTT_MARKER_LEN,
    PULSE_UNIT_TICKS = 1800,       /* one symbol step; 200 us at PCLK 9 MHz (assumed) */
    PULSE_GAP_TICKS = 18000,       /* start delay and repeat gap, 2 ms */
    PULSE_PTT_OFF_REPEATS = 4,
    PULSE_RX_MIN_TICKS = 2700,     /* shorter capture intervals abort the frame */
    PULSE_RX_ONE_TICKS = 4500,     /* interval >= this is symbol 1 */
    PULSE_RX_THREE_TICKS = 7200,   /* interval >= this is symbol 3 */
    PULSE_RX_SILENCE_TICKS = 11700,/* frame complete this long after the last edge */
    TIMER0_BOARD_REV_MIN = 6,
    TIMER2_MR0 = 8999,
    PULSE_TRACE_MAX = 64,          /* trace line: "rx:", 47 one-digit symbols and " [47]" fit */
};

enum pulse_role { PULSE_ROLE_NONE = 0, PULSE_ROLE_CAPTURE, PULSE_ROLE_REPLAY };

struct pulse {
    enum pulse_role role;
    bool debug;                       /* trace "tx:" / "rx:" lines */
    void (*print)(void *ctx, const char *text);   /* debug log sink; may be NULL */
    void *print_ctx;
    /* The trace is built here and printed once per frame (or when the line is full). v2.95 printed every symbol on
     * its own from the timer interrupt; one line per frame keeps the handler short and the log readable. */
    char trace[PULSE_TRACE_MAX];
    uint8_t trace_len;

    uint8_t symbols[PULSE_MAX_SYMBOLS];  /* shared by capture and replay */
    uint8_t length;                   /* symbols ready (capture) / to send (replay) */
    uint8_t index;                    /* replay position */
    uint8_t repeats;                  /* extra replays */
    bool replay_running;              /* TIMER0 enabled (TCR) */
    bool rx_active;
    uint8_t rx_count;
    uint32_t rx_last;                 /* previous CR1 */
};

/* Register image for opening TIMER0. Not valid (returns false) below board revision 6.
 * `panel` selects capture (CAP0.1, falling edge) over replay (MAT0.1, toggle on match). */
struct timer0_plan {
    uint32_t pclksel0_or;
    uint32_t pconp_or;
    uint32_t pinsel3_or;
    uint32_t ccr;      /* capture control, panel */
    uint32_t mcr;      /* match control, radio */
    uint32_t emr;      /* external match control, radio */
    bool start;        /* TCR = 1 straight away (panel) */
    uint8_t vic_irq;
    uint8_t vic_priority;
};
bool timer0_plan_for(bool panel, uint8_t board_rev, struct timer0_plan *out);

void pulse_init(struct pulse *p, enum pulse_role role);

/* ---- capture side ---- */

struct pulse_rx_regs {
    bool set_mr0;     uint32_t mr0;
    bool set_mcr;     uint32_t mcr;
};

/* CR1 capture interrupt (falling edge of the input). */
struct pulse_rx_regs pulse_rx_capture(struct pulse *p, uint32_t cr1);
/* MR0 match: no edge for PULSE_RX_SILENCE_TICKS, the frame is complete. */
struct pulse_rx_regs pulse_rx_silence(struct pulse *p);
/* Returns the frame length (0 = none), points *frame at the symbols and marks it taken. */
uint8_t pulse_rx_take(struct pulse *p, const uint8_t **frame);
/* Drops the captured frame. */
void pulse_rx_clear(struct pulse *p);

/* ---- replay side ---- */

/* Start a frame of 1..64 symbols. Rejected (false) unless the timer is opened for replay and idle.
 * On success the caller sets MR1 = *mr1 (TC + 18000) and starts the timer. */
bool pulse_tx_start(struct pulse *p, const uint8_t *symbols, size_t count, uint32_t tc, uint32_t *mr1);
/* As pulse_tx_start, for the callers that pass a repeat count: a non-zero `extra_replays` is stored first and survives a rejected
 * start; zero leaves the stored count alone (the type-7 replay and PTT-on frames never touch it). */
bool pulse_tx_play(struct pulse *p, const uint8_t *symbols, size_t count, uint8_t extra_replays, uint32_t tc, uint32_t *mr1);
bool pulse_tx_ptt_on(struct pulse *p, uint32_t tc, uint32_t *mr1);
bool pulse_tx_ptt_off(struct pulse *p, uint32_t tc, uint32_t *mr1);   /* 4 repeats */

struct pulse_tx_step {
    uint32_t mr1;     /* new MR1 value (only when !stop) */
    bool stop;        /* TCR = 0 */
};
/* MR1 match interrupt. `output_high` is EMR bit 1 (the match pin level after the toggle). */
struct pulse_tx_step pulse_tx_match(struct pulse *p, bool output_high, uint32_t mr1);

/* Is this exactly the PTT-on / PTT-off frame. */
bool pulse_is_ptt_on(const uint8_t *data, size_t len);
bool pulse_is_ptt_off(const uint8_t *data, size_t len);

/* ---- TIMER2: 1 ms tick ---- */

struct timer2_plan {
    uint32_t pclksel1_or;
    uint32_t pconp_or;
    uint32_t mr0;
    uint32_t mcr;
    uint8_t vic_irq;
    uint8_t vic_priority;
};
struct timer2_plan timer2_plan_for(void);

/* The counters the tick maintains. Up-counters wrap; down-counters stop at 0.
 * The RG and Wi-Fi counters are kept for the modes C/D RG echo logic and the Wi-Fi driver. OpenRRC's modes C/D
 * keep their own RG timers (modes_c rg_block_ms/rg_skip_ms), and its Wi-Fi driver reads only wifi_ms, as its clock. */
struct ms_timers {
    uint32_t sip_nonce_secret;   /* up (hashed into the SIP server nonce) */
    uint16_t rx_idle_ms;         /* up: zeroed on each COM0 byte */
    uint16_t tx_age_ms;          /* up */
    uint8_t tick_flag;           /* set every tick, cleared by the main loop */
    uint16_t ack_ms;             /* down */
    uint16_t poll_holdoff_ms;    /* down */
    uint16_t spare_ms;           /* down: counted down, but nothing sets or reads it */
    uint16_t rg_skip_ms[2];      /* down, per receiver: 500 ms after an RG set from the radio, the next one is skipped */
    uint16_t rg_block_ms[2];     /* down, per receiver: 500 ms after an RG from the network, the radio's echo is blocked */
    uint16_t forward_hold_ms;    /* down (10 s hold in modes 10/11) */
    uint8_t echo_hold_ms;        /* down, 8 bit */
    uint16_t ps_holdoff_ms;      /* down */
    uint16_t wifi_delay_ms;      /* down: the Wi-Fi driver's busy-wait delay */
    uint32_t wifi_cmd_ms;        /* up: Wi-Fi command reply timeout (1 s) */
    uint32_t wifi_read_ms;       /* up: Wi-Fi register read timeout (1 s) */
    uint32_t wifi_ms;            /* up: the Wi-Fi clock (v2.95 zeroes it before each reply wait: 1 s init, 3 s link check,
                                  * 6 s join, 12 s scan; OpenRRC's port reads it free-running, see port_net.c) */
};

/* One tick. `com1` (UART0) and `com2` (UART3) get their USB character-timeout step; either may be NULL. */
void timers_tick_1ms(struct ms_timers *t, struct uart_port *com1, struct uart_port *com2);

#endif
