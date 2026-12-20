/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_extio.h"

#include <stddef.h>

#include "app/app_main.h"
#include "port/lpc2387/port_board.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_gpio.h"
#include "port/lpc2387/port_vic.h"

/* EINTn is VIC source 14 + n (IN0 = EINT0, IN1 = EINT1, DTMF strobe = EINT2, IN2 = EINT3); priority 15. */
enum { EINT_COUNT = 4, EINT_FIRST_IRQ = PORT_IRQ_EINT0, EINT_PRIORITY = 15, FIO2_BYTE0 = 0, FIO2_BYTE1 = 1 };

static uint8_t read_port2_byte1(void *ctx) { (void)ctx; return reg_read8(gpio_reg(2, R_FIO0PIN) + FIO2_BYTE1); }
static uint8_t read_port2_byte0(void *ctx) { (void)ctx; return reg_read8(gpio_reg(2, R_FIO0PIN) + FIO2_BYTE0); }

static bool polarity_rising(void *ctx, unsigned eint)
{
    (void)ctx;
    return ((reg_read(R_SCB_EXTPOLAR) >> eint) & 1u) != 0;
}

static void set_polarity(void *ctx, unsigned eint, bool rising)
{
    (void)ctx;
    if (rising) {
        reg_or(R_SCB_EXTPOLAR, 1u << eint);
    } else {
        reg_clear(R_SCB_EXTPOLAR, 1u << eint);
    }
}

static void clear_int(void *ctx, unsigned eint)
{
    (void)ctx;
    reg_write(R_SCB_EXTINT, 1u << eint);
}

static void configure_edge(void *ctx, unsigned eint, bool rising_first)
{
    (void)ctx;
    reg_or(R_SCB_EXTMODE, 1u << eint);
    if (rising_first) {
        reg_or(R_SCB_EXTPOLAR, 1u << eint);
    }
    reg_write(R_SCB_EXTINT, 1u << eint);
}

static void eint0_isr(void) PORT_IRQ_HANDLER;
static void eint0_isr(void) { ext_io_isr(&port_app()->ext, EXT_IO_IN0); port_vic_end_of_interrupt(); }
static void eint1_isr(void) PORT_IRQ_HANDLER;
static void eint1_isr(void) { ext_io_isr(&port_app()->ext, EXT_IO_IN1); port_vic_end_of_interrupt(); }
static void eint2_isr(void) PORT_IRQ_HANDLER;
static void eint2_isr(void) { ext_io_dtmf_isr(&port_app()->ext); port_vic_end_of_interrupt(); }
static void eint3_isr(void) PORT_IRQ_HANDLER;
static void eint3_isr(void) { ext_io_isr(&port_app()->ext, EXT_IO_IN2); port_vic_end_of_interrupt(); }

static bool install(void *ctx, unsigned eint)
{
    (void)ctx;
    static void (*const isr[EINT_COUNT])(void) = { eint0_isr, eint1_isr, eint2_isr, eint3_isr };
    if (eint >= EINT_COUNT) {
        return false;
    }
    return port_vic_install(EINT_FIRST_IRQ + eint, isr[eint], EINT_PRIORITY);
}

static void irq_enable(void *ctx, unsigned eint, bool enable)
{
    (void)ctx;
    port_vic_enable(EINT_FIRST_IRQ + eint, enable);
}

void port_extio_fill(struct ext_io_hal *hal)
{
    hal->read_port2_byte1 = read_port2_byte1;
    hal->read_port2_byte0 = read_port2_byte0;
    hal->polarity_rising = polarity_rising;
    hal->set_polarity = set_polarity;
    hal->clear_int = clear_int;
    hal->configure_edge = configure_edge;
    hal->install = install;
    hal->irq_enable = irq_enable;
}
