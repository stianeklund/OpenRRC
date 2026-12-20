/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for the TIMER0 pulse link of src/port/lpc2387/port_radio_io.c against a fake register file and VIC. These
 * cases pin the behaviour of the TIMER0 pulse link where the glue once differed from the intended behaviour. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "app/app_main.h"
#include "io/timers.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_radio_io.h"
#include "port/lpc2387/port_vic.h"
#include "test.h"

static struct app app_mem;
struct app *port_app(void) { return &app_mem; }

enum { REGS = 12 };
static const uint32_t reg_map[REGS] = {R_SCB_PCLKSEL0, R_SCB_PCONP, R_PINCON_PINSEL3, R_T0IR, R_T0TCR, R_T0TC,
                                       R_T0MCR, R_T0MR0, R_T0MR1, R_T0CCR, R_T0CR1, R_T0EMR};
static uint32_t reg_file[REGS];
static unsigned writes_to_mcr, writes_to_emr;

static uint32_t *reg_ref(uint32_t addr)
{
    for (int i = 0; i < REGS; ++i) {
        if (reg_map[i] == addr)
            return &reg_file[i];
    }
    CHECK(false);
    return &reg_file[0];
}

uint32_t reg_read(uint32_t addr) { return *reg_ref(addr); }
void reg_write(uint32_t addr, uint32_t value)
{
    writes_to_mcr += addr == R_T0MCR;
    writes_to_emr += addr == R_T0EMR;
    *reg_ref(addr) = value;
}

static void (*isr)(void);
bool port_vic_install(unsigned irq, void (*handler)(void), unsigned priority)
{
    CHECK_EQ_INT(PORT_IRQ_TIMER0, irq);
    CHECK_EQ_INT(1, priority);
    isr = handler;
    return true;
}
void port_vic_end_of_interrupt(void) {}

static struct platform_radio_hal hal;

static void match(void);

/* The glue keeps one static pulse state: finish whatever the previous case left running. */
static void fresh(bool panel)
{
    for (int guard = 0; guard < 5000 && isr != NULL && (reg_read(R_T0TCR) & 1u) != 0; ++guard)
        match();
    memset(reg_file, 0, sizeof reg_file);
    memset(&app_mem, 0, sizeof app_mem);
    memset(&hal, 0, sizeof hal);
    app_mem.radio.rc.cfg.control_panel = panel;
    app_mem.hw_rev = 7;
    writes_to_mcr = writes_to_emr = 0;
    isr = NULL;
    port_pulse_fill(&hal);
    hal.pulse_capture_init(NULL);
}

static void match(void)
{
    reg_write(R_T0TC, reg_read(R_T0MR1));
    reg_write(R_T0EMR, reg_read(R_T0EMR) ^ 2u);
    isr();
}

/* The start values were passed to the register write in one argument list with the call that produced them: MR1 stayed 0 and the
 * frame only started after the 32-bit counter wrapped. */
static void play_arms_the_match_register(void)
{
    static const uint8_t frame[3] = {0, 1, 3};

    fresh(false);
    reg_write(R_T0TC, 0x1000);
    hal.pulse_play(NULL, frame, sizeof frame, 0);
    CHECK_EQ_INT(0x1000 + PULSE_GAP_TICKS, reg_read(R_T0MR1));
    CHECK_EQ_INT(1, reg_read(R_T0TCR));

    fresh(false);
    reg_write(R_T0TC, 0xFFFFF000u);
    hal.pulse_ptt_frame(NULL, true);
    CHECK_EQ_INT(0xFFFFF000u + PULSE_GAP_TICKS, reg_read(R_T0MR1));
    CHECK_EQ_INT(1, reg_read(R_T0TCR));
}

/* A replay with no repeat count (type 7, PTT on) leaves the repeats of a running PTT-off frame alone. */
static void play_without_repeats_keeps_the_stored_count(void)
{
    static const uint8_t frame[2] = {0, 1};

    fresh(false);
    hal.pulse_play(NULL, ptt_marker_off, PULSE_FRAME_LEN, PULSE_PTT_OFF_REPEATS);
    hal.pulse_play(NULL, frame, sizeof frame, 0);          /* rejected: the timer is running */
    int frames_played = 0;
    for (int guard = 0; guard < 5000 && (reg_read(R_T0TCR) & 1u) != 0; ++guard) {
        match();
        if ((reg_read(R_T0EMR) & 2u) != 0 && reg_read(R_T0MR1) - reg_read(R_T0TC) == PULSE_GAP_TICKS)
            ++frames_played;
    }
    CHECK_EQ_INT(PULSE_PTT_OFF_REPEATS, frames_played);
    CHECK_EQ_INT(0, reg_read(R_T0TCR));
}

/* Open writes CCR on a panel and MCR / EMR on a radio, and leaves the pulse state alone on a second open. */
static void open_writes_only_the_role_registers(void)
{
    fresh(true);
    CHECK_EQ_INT(0x30, reg_read(R_T0CCR));
    CHECK_EQ_INT(1, reg_read(R_T0TCR));
    CHECK_EQ_INT(0, writes_to_mcr + writes_to_emr);
    reg_write(R_T0MCR, 1);                                 /* a capture is waiting for its silence timeout */
    hal.pulse_capture_init(NULL);
    CHECK_EQ_INT(1, reg_read(R_T0MCR));

    fresh(false);
    CHECK_EQ_INT(8, reg_read(R_T0MCR));
    CHECK_EQ_INT(0xC2, reg_read(R_T0EMR));
    CHECK_EQ_INT(0, reg_read(R_T0TCR));
    hal.pulse_ptt_frame(NULL, false);                      /* PTT off: 4 repeats pending */
    hal.pulse_capture_init(NULL);                          /* a second open must not forget them */
    int ends = 0;
    for (int guard = 0; guard < 5000 && (reg_read(R_T0TCR) & 1u) != 0; ++guard) {
        match();
        ends += (reg_read(R_T0EMR) & 2u) != 0 && reg_read(R_T0MR1) - reg_read(R_T0TC) == PULSE_GAP_TICKS;
    }
    CHECK_EQ_INT(PULSE_PTT_OFF_REPEATS, ends);
}

int main(void)
{
    RUN(play_arms_the_match_register);
    RUN(play_without_repeats_keeps_the_stored_count);
    RUN(open_writes_only_the_role_registers);
    return test_report("port_radio_io");
}
