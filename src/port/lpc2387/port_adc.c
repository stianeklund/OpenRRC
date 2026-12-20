/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_adc.h"

#include "port/lpc2387/lpc23xx_regs.h"

static void adc_pclksel0_or(void *ctx, uint32_t bits) { (void)ctx; reg_or(R_SCB_PCLKSEL0, bits); }
static void adc_pconp_or(void *ctx, uint32_t bits) { (void)ctx; reg_or(R_SCB_PCONP, bits); }
static void adc_cr_write(void *ctx, uint32_t value) { (void)ctx; reg_write(R_AD0_CR, value); }
static void adc_cr_or(void *ctx, uint32_t bits) { (void)ctx; reg_or(R_AD0_CR, bits); }
static uint32_t adc_dr_read(void *ctx, unsigned channel)
{
    (void)ctx;
    return channel < ADC_CHANNEL_COUNT ? reg_read(R_AD0_DR0 + 4u * channel) : 0u;
}
static uint32_t adc_stat_read(void *ctx) { (void)ctx; return reg_read(R_AD0_STAT); }

void port_adc_fill(struct adc_hal *hal)
{
    hal->pclksel0_or = adc_pclksel0_or;
    hal->pconp_or = adc_pconp_or;
    hal->cr_write = adc_cr_write;
    hal->cr_or = adc_cr_or;
    hal->dr_read = adc_dr_read;
    hal->stat_read = adc_stat_read;
}
