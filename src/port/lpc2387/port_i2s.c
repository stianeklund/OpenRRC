/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_i2s.h"

#include <stddef.h>

#include "app/app_main.h"
#include "port/lpc2387/port_board.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_vic.h"

/* Register values of the I2S start-up steps. The codec master clock role of TIMER1 is an assumption. */
enum {
    PCLKSEL1_I2S_CCLK_DIV8 = 0xc00000,
    PCONP_I2S = 1u << 27,
    PCONP_TIMER1 = 1u << 2,
    I2S_FORMAT_32BIT_SLAVE_STOPPED = 0x3ffb,
    I2S_STOP_RESET = 0x18,
    I2S_IRQ_RX_DEPTH1_TX_DEPTH8 = 0x80101,
    I2S_STATE_RX_IRQ = 1,
    PCLKSEL0_TIMER1_MASK = 0x30,
    PCLKSEL0_TIMER1_CCLK_DIV2 = 0x20,
    T1_MCR_RESET_ON_MR0 = 2,
    T1_EMR_TOGGLE_MAT1 = 0x30,
    I2S_VIC_PRIORITY = 0
};

static void i2s_isr(void) PORT_IRQ_HANDLER;
static void i2s_isr(void)
{
    i2s_audio_isr(&port_app()->i2s);   /* ends with hal.irq_end() */
}

static bool i2s_rx_pending(void *ctx) { (void)ctx; return (reg_read(R_I2S_STATE) & I2S_STATE_RX_IRQ) != 0; }
static uint32_t i2s_rx_read(void *ctx) { (void)ctx; return reg_read(R_I2S_RXFIFO); }
static void i2s_tx_write(void *ctx, uint32_t word) { (void)ctx; reg_write(R_I2S_TXFIFO, word); }
static void i2s_irq_end(void *ctx) { (void)ctx; port_vic_end_of_interrupt(); }

static bool i2s_step(void *ctx, enum i2s_hw_step step)
{
    (void)ctx;
    switch (step) {
    case I2S_STEP_POWER_ON:
        reg_or(R_SCB_PCLKSEL1, PCLKSEL1_I2S_CCLK_DIV8);
        reg_or(R_SCB_PCONP, PCONP_I2S);
        return true;
    case I2S_STEP_POWER_OFF:
        reg_clear(R_SCB_PCONP, PCONP_I2S);
        return true;
    case I2S_STEP_IRQ_OFF:
        reg_write(R_I2S_IRQ, 0);
        return true;
    case I2S_STEP_IRQ_ON:
        reg_write(R_I2S_IRQ, I2S_IRQ_RX_DEPTH1_TX_DEPTH8);
        return true;
    case I2S_STEP_FORMAT:
        reg_write(R_I2S_DAO, I2S_FORMAT_32BIT_SLAVE_STOPPED);
        reg_write(R_I2S_DAI, I2S_FORMAT_32BIT_SLAVE_STOPPED);
        return true;
    case I2S_STEP_HOLD:
        reg_or(R_I2S_DAO, I2S_STOP_RESET);
        reg_or(R_I2S_DAI, I2S_STOP_RESET);
        return true;
    case I2S_STEP_RELEASE:
        reg_clear(R_I2S_DAO, I2S_STOP_RESET);
        reg_clear(R_I2S_DAI, I2S_STOP_RESET);
        return true;
    case I2S_STEP_INSTALL_ISR:
        return port_vic_install(PORT_IRQ_I2S, i2s_isr, I2S_VIC_PRIORITY);
    case I2S_STEP_MCLK_ON:
        reg_write(R_SCB_PCLKSEL0, (reg_read(R_SCB_PCLKSEL0) & ~(uint32_t)PCLKSEL0_TIMER1_MASK) | PCLKSEL0_TIMER1_CCLK_DIV2);
        reg_or(R_SCB_PCONP, PCONP_TIMER1);
        reg_write(R_T1MR0, 1);
        reg_write(R_T1MCR, T1_MCR_RESET_ON_MR0);
        reg_write(R_T1EMR, T1_EMR_TOGGLE_MAT1);
        reg_write(R_T1TCR, 1);
        return true;
    case I2S_STEP_MCLK_OFF:
        reg_write(R_T1TCR, 0);
        reg_clear(R_SCB_PCONP, PCONP_TIMER1);
        return true;
    case I2S_STEP_VIC_ENABLE:
        port_vic_enable(PORT_IRQ_I2S, true);
        return true;
    case I2S_STEP_VIC_DISABLE:
        port_vic_enable(PORT_IRQ_I2S, false);
        return true;
    }
    return false;
}

void port_i2s_fill(struct i2s_audio_hal *hal)
{
    hal->rx_pending = i2s_rx_pending;
    hal->rx_read = i2s_rx_read;
    hal->tx_write = i2s_tx_write;
    hal->irq_end = i2s_irq_end;
    hal->step = i2s_step;
}
