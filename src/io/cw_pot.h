/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Start-up profile selection with the CW speed potentiometer.
 *
 * At boot, when the unit is a control panel and the profile store is valid, the unit watches
 * ADC channel 0 for 7 seconds. Turning the pot into one of six bands selects profile 0..5 and
 * restarts the unit; the three status LEDs show the candidate (or blink the current profile). */
#ifndef RRC_IO_CW_POT_H
#define RRC_IO_CW_POT_H

#include <stdbool.h>
#include <stdint.h>
#include "util/log_line.h"

enum {
    CW_POT_NO_PROFILE = 0xff,
    CW_POT_PROFILE_COUNT = 6,        /* 0 = default profile, 1..5 = stored profiles */
    CW_POT_WINDOW_LAST_TICK = 6999,  /* the loop runs while the 1 ms counter is <= 6999 */
    CW_POT_MOVE_THRESHOLD = 30,      /* |delta| above this wakes the selector */
    CW_POT_BLINK_PERIOD_MS = 500,    /* LED pattern on for the first half of each period */
    CW_POT_BLINK_ON_MS = 250,
    CW_POT_WATCHDOG_PERIOD_MS = 1000,
    CW_POT_RESTART_DELAY_MS = 500,
    CW_POT_RESTART_REASON = 0x0e,    /* value written to battery RAM before the watchdog reset */
};

/* Band of a raw 10-bit ADC value, or `previous` when the value is in a dead zone between bands.
 *   <= 170 -> 5, 200..570 -> 4, 600..800 -> 3, 880..950 -> 2, 985..1010 -> 1, >= 1016 -> 0 */
uint8_t cw_pot_classify(uint32_t raw, uint8_t previous);

/* LED pattern for a profile. `profile` 0..5 or anything else (all off). x, y, z are the logical
 * "lit" states of the three LEDs; the pin level depends on the hardware revision (see below). */
struct cw_pot_leds {
    bool x, y, z;
};
struct cw_pot_leds cw_pot_led_pattern(uint8_t profile);

/* The three pin writes of the LED pattern, in the order X, Y, Z. The pin and the polarity depend on the hardware revision
 * byte: X is P4.28 (high = lit) up to revision 1, else P0.28 (low = lit); Y is P1.25 (high = lit); Z is P1.19 up to revision 6,
 * else P0.22 (high = lit). */
struct cw_pot_pin_write {
    uint8_t port;
    uint8_t bit;
    bool level;
};
enum { CW_POT_LED_PINS = 3, CW_POT_X_P4_LAST_REVISION = 1, CW_POT_Z_P1_LAST_REVISION = 6 };
void cw_pot_led_pin_writes(uint8_t profile, uint8_t hw_rev, struct cw_pot_pin_write out[CW_POT_LED_PINS]);

struct cw_pot_hal {
    void *ctx;
    uint32_t (*read_cw_pot)(void *ctx);                  /* adc_read(channel 0) */
    uint8_t (*current_profile)(void *ctx, bool *valid);  /* 0 = none, 1..5; *valid false = store invalid */
    uint32_t (*ticks_ms)(void *ctx);                     /* 1 ms up-counter */
    void (*reset_ticks)(void *ctx);
    void (*show_leds)(void *ctx, uint8_t profile);       /* the LED pattern above */
    void (*hold_led_blinker)(void *ctx, bool hold);      /* stop the background LED sequencer */
    void (*clear_led_slot)(void *ctx, unsigned slot);    /* clear one slot of the LED sequencer */
    void (*kick_watchdog)(void *ctx);
    void (*store_profile)(void *ctx, uint8_t profile);
    void (*reset_after)(void *ctx, int delay_ms, unsigned reason); /* restart after a delay */
    log_fn log;            /* may be NULL */
};

/* The selector. `control_panel` is setting CtrlPanel, `settings_flag` the use-CW-pot
 * setting; both must be non-zero. Returns true when a restart was requested. */
bool cw_pot_select_profile(const struct cw_pot_hal *hal, bool control_panel, bool settings_flag);

#endif
