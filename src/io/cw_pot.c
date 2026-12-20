/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "cw_pot.h"
#include "util/fmt.h"


uint8_t cw_pot_classify(uint32_t raw, uint8_t previous)
{
    if (raw <= 170)
        return 5;
    if (raw >= 200 && raw <= 570)
        return 4;
    if (raw >= 600 && raw <= 800)
        return 3;
    if (raw >= 880 && raw <= 950)
        return 2;
    if (raw >= 985 && raw <= 1010)
        return 1;
    if (raw >= 1016)
        return 0;
    return previous;
}

struct cw_pot_leds cw_pot_led_pattern(uint8_t profile)
{
    static const struct cw_pot_leds patterns[CW_POT_PROFILE_COUNT] = {
        {false, false, true}, {false, true, false}, {false, true, true},
        {true, false, true},  {true, true, false},  {true, true, true},
    };
    struct cw_pot_leds off = {false, false, false};
    return profile < CW_POT_PROFILE_COUNT ? patterns[profile] : off;
}

void cw_pot_led_pin_writes(uint8_t profile, uint8_t hw_rev, struct cw_pot_pin_write out[CW_POT_LED_PINS])
{
    const struct cw_pot_leds led = cw_pot_led_pattern(profile);
    const bool x_on_p4 = hw_rev <= CW_POT_X_P4_LAST_REVISION;
    const bool z_on_p1 = hw_rev <= CW_POT_Z_P1_LAST_REVISION;

    out[0] = (struct cw_pot_pin_write){x_on_p4 ? 4 : 0, 28, x_on_p4 ? led.x : !led.x};
    out[1] = (struct cw_pot_pin_write){1, 25, led.y};
    out[2] = (struct cw_pot_pin_write){z_on_p1 ? 1 : 0, z_on_p1 ? 19 : 22, led.z};
}

static void log_line(const struct cw_pot_hal *hal, const char *line)
{
    if (hal->log != NULL)
        hal->log(hal->ctx, LOG_TAG(LOG_IO, LOG_DEBUG), line);
}

static uint32_t abs_diff(uint32_t a, uint32_t b)
{
    return a > b ? a - b : b - a;
}

bool cw_pot_select_profile(const struct cw_pot_hal *hal, bool control_panel, bool settings_flag)
{
    bool valid = false;
    char line[64];

    if (!control_panel || !settings_flag)
        return false;
    uint8_t current = hal->current_profile(hal->ctx, &valid);
    if (!valid)
        return false;

    hal->hold_led_blinker(hal->ctx, true);
    hal->show_leds(hal->ctx, current);
    uint32_t previous_raw = hal->read_cw_pot(hal->ctx);
    hal->reset_ticks(hal->ctx);

    uint8_t candidate = CW_POT_NO_PROFILE;
    uint8_t announced = CW_POT_NO_PROFILE;
    while (hal->ticks_ms(hal->ctx) <= CW_POT_WINDOW_LAST_TICK) {
        uint32_t raw = hal->read_cw_pot(hal->ctx);
        bool moved = candidate != CW_POT_NO_PROFILE || abs_diff(previous_raw, raw) > CW_POT_MOVE_THRESHOLD;
        if (moved) {
            candidate = cw_pot_classify(raw, candidate);
            hal->show_leds(hal->ctx, candidate);
            if (candidate != announced) {
                fmt_snprintf(line, sizeof line, "cwpot: profile %u selected (reading %u)\n", (unsigned)candidate,
                         (unsigned)raw);
                log_line(hal, line);
                hal->reset_ticks(hal->ctx);
                announced = candidate;
            }
            previous_raw = raw;
        }
        if (!moved || candidate == CW_POT_NO_PROFILE) {
            bool lit = hal->ticks_ms(hal->ctx) % CW_POT_BLINK_PERIOD_MS < CW_POT_BLINK_ON_MS;
            hal->show_leds(hal->ctx, lit ? current : CW_POT_NO_PROFILE);
            candidate = CW_POT_NO_PROFILE;
        }
        if (hal->ticks_ms(hal->ctx) % CW_POT_WATCHDOG_PERIOD_MS == 0)
            hal->kick_watchdog(hal->ctx);
    }

    if (candidate >= CW_POT_PROFILE_COUNT) {
        hal->hold_led_blinker(hal->ctx, false);
        hal->clear_led_slot(hal->ctx, 1);
        hal->clear_led_slot(hal->ctx, 2);
        return false;
    }
    fmt_snprintf(line, sizeof line, "cwpot: changing to profile %u, restarting\n", (unsigned)candidate);
    log_line(hal, line);
    hal->store_profile(hal->ctx, candidate);
    hal->reset_after(hal->ctx, CW_POT_RESTART_DELAY_MS, CW_POT_RESTART_REASON);
    return true;
}
