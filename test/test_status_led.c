/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/status_led.h"
/* Expected tick divisors, last steps and LED values. */
#define FW_DIV_10MS 10u
#define FW_DIV_100MS 10u
#define FW_DIV_1S 10u
#define FW_DIV_MINUTE 60u
#define FW_DIV_HOUR 60u
#define FW_LAST_STEP_10MS 7u
#define FW_LAST_STEP_100MS 10u
#define FW_LAST_STEP_1S 13u
#define FW_LED_RELEASED 0x1000u
#define FW_LED_INITIAL_0 0x1000u
#define FW_LED_INITIAL_1 0x1000u
#define FW_LED_INITIAL_2 0x1000u
#define FW_LED_ON 0xffffu
#define FW_LED_NORMAL 0x0f0fu
#define FW_LED_FAST 0x3333u
#define FW_LED_SUPERFAST 0x5555u
#include "test.h"

struct fake_leds {
    unsigned calls[3];
    bool on[3];
};

static void drive(void *ctx, enum status_led_channel channel, bool on)
{
    struct fake_leds *fake = ctx;
    ++fake->calls[channel];
    fake->on[channel] = on;
}

static void test_initial_and_sentinel(void)
{
    struct fake_leds fake = {0};
    const struct status_led_hal hal = {&fake, drive};
    struct status_led led;
    status_led_init(&led, &hal);
    CHECK_EQ_INT(FW_LED_RELEASED, STATUS_LED_PATTERN_RELEASED);
    CHECK_EQ_INT(FW_LED_INITIAL_0, status_led_get(&led, STATUS_LED_STATUS));
    CHECK_EQ_INT(FW_LED_INITIAL_1, status_led_get(&led, STATUS_LED_CALL));
    CHECK_EQ_INT(FW_LED_INITIAL_2, status_led_get(&led, STATUS_LED_AUDIO));
    CHECK_EQ_INT(1, fake.calls[0]);
    CHECK_EQ_INT(1, fake.calls[1]);
    CHECK_EQ_INT(1, fake.calls[2]);
    status_led_tick_100ms(&led);
    CHECK_EQ_INT(1, fake.calls[0]);
    CHECK_EQ_INT(1, fake.calls[1]);
    CHECK_EQ_INT(1, fake.calls[2]);
}

static void test_patterns_and_phase(void)
{
    struct fake_leds fake = {0};
    const struct status_led_hal hal = {&fake, drive};
    struct status_led led;
    status_led_init(&led, &hal);
    CHECK_EQ_INT(FW_LED_ON, STATUS_LED_PATTERN_ON);
    CHECK_EQ_INT(FW_LED_NORMAL, STATUS_LED_PATTERN_NORMAL);
    CHECK_EQ_INT(FW_LED_FAST, STATUS_LED_PATTERN_FAST);
    CHECK_EQ_INT(FW_LED_SUPERFAST, STATUS_LED_PATTERN_SUPERFAST);
    status_led_set(&led, STATUS_LED_STATUS, STATUS_LED_PATTERN_SLOW);
    status_led_set(&led, STATUS_LED_CALL, STATUS_LED_PATTERN_NORMAL);
    status_led_set(&led, STATUS_LED_AUDIO, STATUS_LED_PATTERN_FLASH);
    CHECK_EQ_INT(1, fake.calls[0]); /* channel-specific set does not drive immediately */
    for (unsigned tick = 1; tick <= 32; ++tick) {
        status_led_tick_100ms(&led);
        unsigned bit = 1u << (tick & 15u);
        CHECK_EQ_INT((STATUS_LED_PATTERN_SLOW & bit) != 0, fake.on[0]);
        CHECK_EQ_INT((STATUS_LED_PATTERN_NORMAL & bit) != 0, fake.on[1]);
        CHECK_EQ_INT((STATUS_LED_PATTERN_FLASH & bit) != 0, fake.on[2]);
    }
    CHECK_EQ_INT(33, fake.calls[0]);
}

static void test_freeze_release_and_all_off(void)
{
    struct fake_leds fake = {0};
    const struct status_led_hal hal = {&fake, drive};
    struct status_led led;
    status_led_init(&led, &hal);
    status_led_set(&led, 3, STATUS_LED_PATTERN_ON); /* any index >= 3 addresses all */
    status_led_tick_100ms(&led);
    CHECK(fake.on[0] && fake.on[1] && fake.on[2]);
    status_led_freeze(&led, true);
    status_led_tick_100ms(&led);
    CHECK_EQ_INT(1, led.phase);
    CHECK_EQ_INT(2, fake.calls[0]);
    status_led_set(&led, STATUS_LED_CALL, STATUS_LED_PATTERN_RELEASED);
    status_led_freeze(&led, false);
    status_led_tick_100ms(&led);
    CHECK_EQ_INT(3, fake.calls[0]);
    CHECK_EQ_INT(2, fake.calls[1]);
    status_led_set(&led, STATUS_LED_ALL, STATUS_LED_PATTERN_OFF);
    CHECK(!fake.on[0] && !fake.on[1] && !fake.on[2]);
    CHECK_EQ_INT(3, fake.calls[1]);
}

int main(void)
{
    RUN(test_initial_and_sentinel);
    RUN(test_patterns_and_phase);
    RUN(test_freeze_release_and_all_off);
    return test_report("status_led");
}
