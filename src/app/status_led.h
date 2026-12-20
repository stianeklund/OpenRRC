/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Front-panel indicator LEDs driven by 16-bit blink patterns.
 *
 * Three channels. A pattern is a ring of 16 phases of 100 ms (1.6 s per cycle): bit n lit means the LED
 * is on during phase n. The pin driver is a HAL callback with a logical on/off level (the board's polarity
 * and pin choice per hardware revision belong to the port). No globals. */
#ifndef RRC_STATUS_LED_H
#define RRC_STATUS_LED_H

#include <stdbool.h>
#include <stdint.h>

#include "hal/status_led_hal.h"

/* LED patterns (all in 100 ms phases). */
enum status_led_pattern {
    STATUS_LED_PATTERN_OFF = 0x0000,
    STATUS_LED_PATTERN_ON = 0xffff,
    STATUS_LED_PATTERN_SLOW = 0x00ff,      /* 0.8 s on, 0.8 s off */
    STATUS_LED_PATTERN_NORMAL = 0x0f0f,    /* 0.4 s on / off */
    STATUS_LED_PATTERN_FAST = 0x3333,      /* 0.2 s on / off */
    STATUS_LED_PATTERN_SUPERFAST = 0x5555, /* 0.1 s on / off */
    STATUS_LED_PATTERN_FLASH = 0x0001,     /* one 100 ms flash per cycle */
    STATUS_LED_PATTERN_RELEASED = 0x1000   /* sentinel: the pin is not driven by this module */
};

struct status_led {
    struct status_led_hal hal;
    uint16_t pattern[STATUS_LED_CHANNEL_COUNT];
    uint8_t phase;
    bool frozen;
};

/* Power-up state after initialisation: every LED driven off once, then released. */
void status_led_init(struct status_led *led, const struct status_led_hal *hal);

/* Sets the pattern of a channel; an index >= 3 sets all channels. Setting all channels to
 * STATUS_LED_PATTERN_OFF also drives every pin off at once (the other patterns wait for the next step). */
void status_led_set(struct status_led *led, unsigned channel, uint16_t pattern);
uint16_t status_led_get(const struct status_led *led, enum status_led_channel channel);

/* While frozen the blink phase stops and no pin is touched (the profile selection shows a number on the LEDs). */
void status_led_freeze(struct status_led *led, bool frozen);

/* Advances one 100 ms phase and drives the pins of every channel that is not released. */
void status_led_tick_100ms(struct status_led *led);

#endif
