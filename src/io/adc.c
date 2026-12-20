/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "adc.h"

void adc_init(const struct adc_hal *hal)
{
    hal->pclksel0_or(hal->ctx, ADC_PCLKSEL0_ADC_MASK);
    hal->cr_write(hal->ctx, 0);
    hal->pconp_or(hal->ctx, ADC_PCONP_PCAD);
    hal->cr_write(hal->ctx, ADC_CR_SEL_CH0125);
    hal->cr_or(hal->ctx, ADC_CR_CLKDIV_27);
    hal->cr_or(hal->ctx, ADC_CR_BURST);
    hal->cr_or(hal->ctx, ADC_CR_PDN);
}

uint32_t adc_read(const struct adc_hal *hal, unsigned channel)
{
    if (channel >= ADC_CHANNEL_COUNT)
        return 0;
    return (hal->dr_read(hal->ctx, channel) & ADC_DR_RESULT_MASK) >> ADC_DR_RESULT_SHIFT;
}

bool adc_channel5_done(const struct adc_hal *hal)
{
    return (hal->stat_read(hal->ctx) & ADC_STAT_DONE5) != 0;
}

unsigned adc_hardware_revision(uint32_t raw5)
{
    static const uint16_t upper_bound[] = {0x31, 0x81, 0xd1, 0x10e, 0x132, 0x172, 0x1aa};
    if (raw5 >= 0x3fd)
        return 0;
    for (unsigned i = 0; i < sizeof upper_bound / sizeof upper_bound[0]; ++i)
        if (raw5 <= upper_bound[i])
            return i + 1;
    return 8;
}

uint32_t adc_supply_value(uint32_t raw1)
{
    return raw1 * ADC_SUPPLY_STEPS_FULL_SCALE / ADC_MAX_RAW;
}

uint32_t adc_raw_to_centivolts(uint32_t raw)
{
    return raw * 330u / 1023u;
}
