/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Pin driver of the front-panel indicator LEDs: the part of app/status_led.h that a platform implements. The
 * callback gets a logical on/off level; the board's polarity and pin choice per hardware revision belong to the port. */
#ifndef RRC_HAL_STATUS_LED_HAL_H
#define RRC_HAL_STATUS_LED_HAL_H

#include <stdbool.h>

enum status_led_channel {
    STATUS_LED_STATUS = 0,   /* unit status: link / STUN / radio-control readiness */
    STATUS_LED_CALL = 1,     /* SIP call state */
    STATUS_LED_AUDIO = 2,    /* audio link: lit while RTP has timed out */
    STATUS_LED_CHANNEL_COUNT = 3,
    STATUS_LED_ALL = 0xff    /* any index >= 3 addresses all channels */
};

struct status_led_hal {
    void *ctx;
    void (*drive)(void *ctx, enum status_led_channel channel, bool on);
};

#endif
