/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Status LED blink patterns. */
#include "app/status_led.h"

#include <string.h>

static void drive(const struct status_led *led, enum status_led_channel channel, bool on)
{
    if (led->hal.drive != NULL) {
        led->hal.drive(led->hal.ctx, channel, on);
    }
}

void status_led_set(struct status_led *led, unsigned channel, uint16_t pattern)
{
    if (channel < STATUS_LED_CHANNEL_COUNT) {
        led->pattern[channel] = pattern;
        return;
    }
    for (unsigned i = 0; i < STATUS_LED_CHANNEL_COUNT; ++i) {
        led->pattern[i] = pattern;
    }
    if (pattern == STATUS_LED_PATTERN_OFF) {
        for (unsigned i = 0; i < STATUS_LED_CHANNEL_COUNT; ++i) {
            drive(led, (enum status_led_channel)i, false);
        }
    }
}

void status_led_init(struct status_led *led, const struct status_led_hal *hal)
{
    memset(led, 0, sizeof *led);
    led->hal = *hal;
    status_led_set(led, STATUS_LED_ALL, STATUS_LED_PATTERN_OFF);
    status_led_set(led, STATUS_LED_ALL, STATUS_LED_PATTERN_RELEASED);
}

uint16_t status_led_get(const struct status_led *led, enum status_led_channel channel)
{
    return (unsigned)channel < STATUS_LED_CHANNEL_COUNT ? led->pattern[channel] : 0;
}

void status_led_freeze(struct status_led *led, bool frozen)
{
    led->frozen = frozen;
}

void status_led_tick_100ms(struct status_led *led)
{
    if (led->frozen) {
        return;
    }
    led->phase = (uint8_t)(led->phase + 1u);
    const uint16_t bit = (uint16_t)(1u << (led->phase & 15u));
    for (unsigned i = 0; i < STATUS_LED_CHANNEL_COUNT; ++i) {
        if (led->pattern[i] != STATUS_LED_PATTERN_RELEASED) {
            drive(led, (enum status_led_channel)i, (led->pattern[i] & bit) != 0);
        }
    }
}
