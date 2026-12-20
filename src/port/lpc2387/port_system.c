/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_system.h"

#include "io/rtc_time.h"
#include "io/timers.h"
#include "app/app_main.h"
#include "port/lpc2387/port_board.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_gpio.h"
#include "port/lpc2387/port_pins.h"
#include "port/lpc2387/port_usb.h"
#include "port/lpc2387/port_vic.h"

/* PLL and clock constants (UM10211, PLL0 and clock dividers). The oscillator frequency is not a constant here:
 * 16.384 MHz is derived from PLLCFG 0x1200a6 (M = 167, N = 19) giving FCCO = 288.01 MHz, CCLK = FCCO / 4 = 72.0 MHz, a 48 MHz
 * USB clock from USBCLKCFG 5 and the 9 MHz peripheral clock of the UART divisor and TIMER2 period. */
enum {
    SCS_OSCEN = 0x20,
    SCS_OSCSTAT = 0x40,
    CLKSRCSEL_MAIN_OSC = 1,
    PLLCFG_VALUE = 0x001200a6,
    PLLCON_ENABLE = 1,
    PLLCON_ENABLE_CONNECT = 3,
    PLLSTAT_CONNECTED = 0x02000000,
    PLLSTAT_LOCKED = 0x04000000,
    CCLKCFG_DIV4 = 3,
    USBCLKCFG_DIV6 = 5,
    MAMTIM_CYCLES = 3,
    MAMCR_FULL = 2,
    CPSR_MODE_MASK = 0x1f,
    CPSR_MODE_FIQ = 0x11,
    CPSR_MODE_IRQ = 0x12,
    FEED_FIRST = 0xaa,
    FEED_SECOND = 0x55
};

/* Watchdog. WDTC counts 1 MHz ticks: internal RC 4 MHz / 4 (nominal RC frequency). */
enum {
    WDMOD_ENABLE_RESET = 3,
    WDMOD_INTERRUPT_FLAG = 4,
    WDT_PCLKSEL0_BITS = 3,
    WDT_TICKS_PER_MS = 1000,
    BOOT_RESET_SOURCE_CLEAR = 0xf
};

/* RTC start-up defaults. */
enum {
    PCONP_RTC = 0x200,
    RTC_CCR_RESET = 4,
    RTC_CCR_RUN_32K = 0x11,
    RTC_CCR_CLKEN = 1,
    RTC_OFF_CIIR = 0x0c, RTC_OFF_AMR = 0x10, RTC_OFF_SEC = 0x20, RTC_OFF_DOM = 0x2c, RTC_OFF_MONTH = 0x38,
    RTC_OFF_YEAR = 0x3c, RTC_OFF_CISS = 0x40, RTC_OFF_ALARM_FIRST = 0x60, RTC_OFF_ALARM_LAST = 0x7c,
    RTC_YEAR_DEFAULT = 2000
};

static void pll_feed(void)
{
    reg_write(R_SCB_PLLFEED, FEED_FIRST);
    reg_write(R_SCB_PLLFEED, FEED_SECOND);
}

static void clocks_init(void *ctx)
{
    (void)ctx;
    reg_write(R_SCB_PCONP, 0);
    if ((reg_read(R_SCB_PLLSTAT) & PLLSTAT_CONNECTED) != 0) {
        reg_write(R_SCB_PLLCON, PLLCON_ENABLE);   /* disconnect first */
        pll_feed();
    }
    reg_write(R_SCB_PLLCON, 0);
    pll_feed();
    reg_or(R_SCB_SCS, SCS_OSCEN);
    while ((reg_read(R_SCB_SCS) & SCS_OSCSTAT) == 0) {
    }
    reg_write(R_SCB_CLKSRCSEL, CLKSRCSEL_MAIN_OSC);
    reg_write(R_SCB_PLLCFG, PLLCFG_VALUE);
    pll_feed();
    reg_write(R_SCB_PLLCON, PLLCON_ENABLE);
    pll_feed();
    reg_write(R_SCB_CCLKCFG, CCLKCFG_DIV4);
    while ((reg_read(R_SCB_PLLSTAT) & PLLSTAT_LOCKED) == 0) {
    }
    reg_write(R_SCB_PLLCON, PLLCON_ENABLE_CONNECT);
    pll_feed();
    while ((reg_read(R_SCB_PLLSTAT) & PLLSTAT_CONNECTED) == 0) {
    }
    reg_write(R_SCB_PCLKSEL0, 0);
    reg_write(R_SCB_PCLKSEL1, 0);
    reg_write(R_SCB_USBCLKCFG, USBCLKCFG_DIV6);
    reg_write(R_SCB_MAMCR, 0);
    reg_write(R_SCB_MAMTIM, MAMTIM_CYCLES);
    reg_write(R_SCB_MAMCR, MAMCR_FULL);
    port_vic_init();
}

static void wdt_isr(void) PORT_IRQ_HANDLER;
static void wdt_isr(void)
{
    reg_clear(R_WDT_WDMOD, WDMOD_INTERRUPT_FLAG);
    port_vic_end_of_interrupt();
}

/* Mask IRQ and FIQ in the CPU (CPSR I|F) and return the previous CPSR. ARM state, privileged mode: the firmware runs in SYS
 * mode and this is also called from the USB interrupt (IRQ mode). */
static uint32_t cpu_irq_fiq_mask(void)
{
    uint32_t old, masked;

    __asm__ volatile("mrs %0, cpsr\n\torr %1, %0, #0xc0\n\tmsr cpsr_c, %1" : "=&r"(old), "=&r"(masked) : : "memory");
    return old;
}

static void cpu_irq_fiq_restore(uint32_t old)
{
    __asm__ volatile("msr cpsr_c, %0" : : "r"(old) : "memory");
}

bool port_in_interrupt(void)
{
    uint32_t cpsr;

    __asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
    const uint32_t mode = cpsr & CPSR_MODE_MASK;
    return mode == CPSR_MODE_IRQ || mode == CPSR_MODE_FIQ;
}

/* The VIC is masked around the feed pair. The VIC write takes effect on nIRQ only after the AHB write, so
 * an interrupt already raised can still be taken between 0xAA and 0x55, and an invalid feed sequence resets the chip at once
 * (UM10211 WDT). Hardening: the CPU's I and F bits are set around the same sequence, so nothing runs between the
 * two feed writes; the VIC masking is kept as well. */
void port_watchdog_feed(void)
{
    const uint32_t cpsr = cpu_irq_fiq_mask();
    const uint32_t enabled = reg_read(R_VIC_IntEnable);
    reg_write(R_VIC_IntEnClr, 0xffffffffu);
    reg_write(R_WDT_WDFEED, FEED_FIRST);
    reg_write(R_WDT_WDFEED, FEED_SECOND);
    reg_write(R_VIC_IntEnable, enabled);
    cpu_irq_fiq_restore(cpsr);
}

void port_watchdog_start(uint32_t timeout_ms)
{
    if (!port_vic_install(PORT_IRQ_WDT, wdt_isr, 0)) {
        return;
    }
    reg_or(R_SCB_PCLKSEL0, WDT_PCLKSEL0_BITS);
    reg_write(R_WDT_WDCLKSEL, 0);
    reg_write(R_WDT_WDTC, timeout_ms * WDT_TICKS_PER_MS);
    reg_write(R_WDT_WDMOD, WDMOD_ENABLE_RESET);
    port_watchdog_feed();
}

static void sys_watchdog_start(void *ctx, uint32_t timeout_ms) { (void)ctx; port_watchdog_start(timeout_ms); }
static void sys_watchdog_feed(void *ctx) { (void)ctx; port_watchdog_feed(); }

/* Reset after a delay: reason into battery RAM, USB shut down, watchdog armed, wait for the reset. */
static void sys_reset_after(void *ctx, uint32_t delay_ms, uint8_t reason)
{
    (void)ctx;
    reg_write(R_BATTERY_RAM, reason);
    port_usb_shutdown();
    port_watchdog_start(delay_ms);
    for (;;) {
    }
}

static void sys_pins_init(void *ctx, enum platform_pin_stage stage, uint8_t hw_rev)
{
    port_pins_init(ctx, stage, hw_rev);
}

static bool sys_keyer_pin_sample(void *ctx) { (void)ctx; return gpio_read(1, 24); }
static bool sys_factory_reset_pin_low(void *ctx) { (void)ctx; return !gpio_read(1, 28); }
static bool sys_hw_device_strap(void *ctx) { (void)ctx; return gpio_read(1, 29); }

static void sys_rtc_start(void *ctx)
{
    (void)ctx;
    reg_or(R_SCB_PCONP, PCONP_RTC);
    reg_write(R_RTC_CCR, RTC_CCR_RESET);
    reg_write(R_RTC_ILR, reg_read(R_RTC_ILR));
    reg_write(R_RTC_CIIR, 0);
    reg_write(R_RTC_CISS, 0);
    reg_write(R_RTC_AMR, 0);
    for (uint32_t off = RTC_OFF_ALARM_FIRST; off <= RTC_OFF_ALARM_LAST; off += 4u) {
        reg_write(R_RTC_ILR + off, 0);
    }
    for (uint32_t off = RTC_OFF_SEC; off < RTC_OFF_YEAR; off += 4u) {   /* SEC .. MONTH */
        reg_write(R_RTC_ILR + off, (off == RTC_OFF_DOM || off == RTC_OFF_MONTH) ? 1u : 0u);
    }
    reg_write(R_RTC_YEAR, RTC_YEAR_DEFAULT);
    reg_write(R_RTC_CCR, RTC_CCR_RUN_32K);
}

/* CTIME0..2 read one after the other. Read again while a second boundary passed between the reads (UM10211 advises it);
 * v2.95 does not. */
static bool sys_rtc_read(void *ctx, struct rtc_time *out)
{
    uint32_t ctime0, ctime1, ctime2;

    (void)ctx;
    do {
        ctime0 = reg_read(R_RTC_CTIME0);
        ctime1 = reg_read(R_RTC_CTIME1);
        ctime2 = reg_read(R_RTC_CTIME2);
    } while (ctime0 != reg_read(R_RTC_CTIME0));
    *out = rtc_time_from_ctime(ctime0, ctime1, ctime2);
    return rtc_time_is_set(out);
}

/* Write order: clock disabled, seconds, minutes, hours, day of month, month, year, day of week, day of year, clock enabled again. */
static void sys_rtc_write(void *ctx, const struct rtc_time *t)
{
    (void)ctx;
    reg_write(R_RTC_CCR, reg_read(R_RTC_CCR) & ~(uint32_t)RTC_CCR_CLKEN);
    reg_write(R_RTC_SEC, t->second);
    reg_write(R_RTC_MIN, t->minute);
    reg_write(R_RTC_HOUR, t->hour);
    reg_write(R_RTC_DOM, t->day);
    reg_write(R_RTC_MONTH, t->month);
    reg_write(R_RTC_YEAR, t->year);
    reg_write(R_RTC_DOW, t->weekday);
    reg_write(R_RTC_DOY, t->yearday);
    reg_write(R_RTC_CCR, reg_read(R_RTC_CCR) | RTC_CCR_CLKEN);
}

static void timer2_isr(void) PORT_IRQ_HANDLER;
static void timer2_isr(void)
{
    app_tick_1ms(port_app());
    reg_write(R_T2IR, 1);
    port_vic_end_of_interrupt();
}

static bool sys_tick_timer_start(void *ctx)
{
    (void)ctx;
    const struct timer2_plan plan = timer2_plan_for();
    reg_or(R_SCB_PCLKSEL1, plan.pclksel1_or);
    reg_or(R_SCB_PCONP, plan.pconp_or);
    reg_write(R_T2MR0, plan.mr0);
    reg_write(R_T2MCR, plan.mcr);
    if (!port_vic_install(plan.vic_irq, timer2_isr, plan.vic_priority)) {
        return false;
    }
    reg_write(R_T2TCR, 1);
    return true;
}

static uint32_t sys_reset_source_take(void *ctx)
{
    (void)ctx;
    const uint32_t flags = reg_read(R_SCB_RSID);
    reg_write(R_SCB_RSID, BOOT_RESET_SOURCE_CLEAR);
    return flags;
}

void port_system_reset_registers(struct port_reset_registers *out)
{
    out->rsid = reg_read(R_SCB_RSID);
    out->wdmod = reg_read(R_WDT_WDMOD);
    out->last_reset_reason = reg_read(R_BATTERY_RAM);
}

static void sys_board_output_init(void *ctx, uint8_t hw_rev)
{
    (void)hw_rev;
    port_pins_board_output_init(ctx);
}

/* OpenRRC reset trace in battery RAM. The first word (R_BATTERY_RAM) is reserved for the reset reason; the trace uses
 * free words after it: magic, last main-loop step, abort kind (1 undefined, 2 SWI, 3 prefetch, 4 data;
 * written by startup.S) and the aborting mode's LR. */
enum {
    BATTERY_TRACE_MAGIC_OFFSET = 0x10u,
    BATTERY_TRACE_WHERE_OFFSET = 0x14u,
    BATTERY_TRACE_ABORT_OFFSET = 0x18u,   /* startup.S abort_record writes here and at + 4 */
    BATTERY_TRACE_LR_OFFSET = 0x1cu,
    BATTERY_TRACE_MAGIC = 0x4f525243u     /* "ORRC" */
};
#define R_BATTERY_TRACE_MAGIC (R_BATTERY_RAM + BATTERY_TRACE_MAGIC_OFFSET)
#define R_BATTERY_TRACE_WHERE (R_BATTERY_RAM + BATTERY_TRACE_WHERE_OFFSET)
#define R_BATTERY_TRACE_ABORT (R_BATTERY_RAM + BATTERY_TRACE_ABORT_OFFSET)
#define R_BATTERY_TRACE_ABORT_LR (R_BATTERY_RAM + BATTERY_TRACE_LR_OFFSET)

static void sys_trace(void *ctx, uint16_t where)
{
    (void)ctx;
    reg_write(R_BATTERY_TRACE_WHERE, where);
}

static bool sys_reset_trace(void *ctx, uint16_t *where, uint32_t *abort_kind, uint32_t *abort_pc)
{
    (void)ctx;
    const bool valid = reg_read(R_BATTERY_TRACE_MAGIC) == BATTERY_TRACE_MAGIC;
    *where = (uint16_t)reg_read(R_BATTERY_TRACE_WHERE);
    *abort_kind = reg_read(R_BATTERY_TRACE_ABORT);
    *abort_pc = reg_read(R_BATTERY_TRACE_ABORT_LR);
    reg_write(R_BATTERY_TRACE_MAGIC, BATTERY_TRACE_MAGIC);
    reg_write(R_BATTERY_TRACE_WHERE, 0);
    reg_write(R_BATTERY_TRACE_ABORT, 0);
    reg_write(R_BATTERY_TRACE_ABORT_LR, 0);
    return valid && *where != 0;
}

/* No low-power wait: PCON idle mode is not used, so its wake-up behaviour is unverified. */
static void sys_idle(void *ctx) { (void)ctx; }

void port_system_fill(struct platform_system_hal *hal, struct port_board *board)
{
    hal->ctx = board;
    hal->watchdog_start = sys_watchdog_start;
    hal->watchdog_feed = sys_watchdog_feed;
    hal->reset_after = sys_reset_after;
    hal->trace = sys_trace;
    hal->reset_trace = sys_reset_trace;
    hal->clocks_init = clocks_init;
    hal->pins_init = sys_pins_init;
    hal->keyer_pin_sample = sys_keyer_pin_sample;
    hal->factory_reset_pin_low = sys_factory_reset_pin_low;
    hal->hw_device_strap = sys_hw_device_strap;
    hal->rtc_start = sys_rtc_start;
    hal->rtc_read = sys_rtc_read;
    hal->rtc_write = sys_rtc_write;
    hal->tick_timer_start = sys_tick_timer_start;
    hal->reset_source_take = sys_reset_source_take;
    hal->board_output_init = sys_board_output_init;
    hal->idle = sys_idle;
}
