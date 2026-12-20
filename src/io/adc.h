/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ADC0 of the LPC2387 as the RRC-1258 uses it.
 *
 * Channels (as the console diagnostic "pwr / ver / CW speed" shows them):
 *   0 = CW speed potentiometer (also the profile selector at start-up, see cw_pot.h)
 *   1 = supply voltage ("pwr")
 *   5 = hardware revision resistor code ("ver"; stored as the board revision byte) */
#ifndef RRC_IO_ADC_H
#define RRC_IO_ADC_H

#include <stdbool.h>
#include <stdint.h>

enum {
    ADC_CHANNEL_CW_POT = 0,
    ADC_CHANNEL_SUPPLY = 1,
    ADC_CHANNEL_HW_REV = 5,
    ADC_CHANNEL_COUNT = 6,
    ADC_MAX_RAW = 1023,

    ADC_PCLKSEL0_ADC_MASK = 0x3000000u, /* PCLK_ADC bits 25:24 set: CCLK/8 */
    ADC_PCONP_PCAD = 0x1000u,
    ADC_CR_SEL_CH0125 = 0x27u,          /* channels 0, 1, 2 and 5 */
    ADC_CR_CLKDIV_27 = 0x1b00u,         /* CLKDIV = 27 (bits 15:8) */
    ADC_CR_BURST = 0x10000u,
    ADC_CR_PDN = 0x200000u,
    ADC_STAT_DONE5 = 0x20u,
    ADC_DR_RESULT_MASK = 0x3fffffu,
    ADC_DR_RESULT_SHIFT = 6,
};

/* Register access. All members are required. */
struct adc_hal {
    void *ctx;
    void (*pclksel0_or)(void *ctx, uint32_t bits);
    void (*pconp_or)(void *ctx, uint32_t bits);
    void (*cr_write)(void *ctx, uint32_t value);
    void (*cr_or)(void *ctx, uint32_t bits);
    uint32_t (*dr_read)(void *ctx, unsigned channel); /* AD0DRn */
    uint32_t (*stat_read)(void *ctx);                 /* AD0STAT */
};

/* Clock the ADC at PCLK/8, power it up and start burst conversion of channels 0,1,2,5.
 * The register writes happen in exactly this order. */
void adc_init(const struct adc_hal *hal);

/* 10-bit conversion result of channel 0..5, 0 for any other channel. */
uint32_t adc_read(const struct adc_hal *hal, unsigned channel);

/* The start-up code spins until channel 5 has completed once (AD0STAT bit 5). */
bool adc_channel5_done(const struct adc_hal *hal);

/* Hardware revision 0..8 from the channel 5 result. 0 means "no resistor fitted"
 * (raw >= 1021); revision 1 is raw <= 49, and so on in steps of the resistor ladder. */
unsigned adc_hardware_revision(uint32_t raw5);

/* Supply sense from the raw channel 1 result: the pin voltage in 4 mV steps (3.3 V full scale = 825). The supply itself
 * reaches the pin through a divider, so APP_SUPPLY_EXTERNAL_MIN is a threshold on this pin value. */
enum { ADC_SUPPLY_STEPS_FULL_SCALE = 825 };
uint32_t adc_supply_value(uint32_t raw1);

/* For the "ver = %dV/%d" line: raw * 330 / 1023, i.e. hundredths of a volt at 3.3 V full scale. */
uint32_t adc_raw_to_centivolts(uint32_t raw);

#endif
