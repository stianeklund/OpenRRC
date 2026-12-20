/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/scheduler.h"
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

struct counter { unsigned count; unsigned last_tick; unsigned *clock; };
static void count(void *ctx)
{
    struct counter *c = ctx;
    ++c->count;
    if (c->clock != NULL) {
        c->last_tick = *c->clock;
    }
}

static void test_vectors_and_binding(void)
{
    struct scheduler s;
    scheduler_init(&s);
    CHECK_EQ_INT(FW_DIV_10MS, SCHEDULER_TICKS_PER_10MS);
    CHECK_EQ_INT(FW_DIV_100MS, SCHEDULER_10MS_PER_100MS);
    CHECK_EQ_INT(FW_DIV_1S, SCHEDULER_100MS_PER_SECOND);
    CHECK_EQ_INT(FW_DIV_MINUTE, SCHEDULER_SECONDS_PER_MINUTE);
    CHECK_EQ_INT(FW_DIV_HOUR, SCHEDULER_MINUTES_PER_HOUR);
    CHECK_EQ_INT(FW_LAST_STEP_10MS + 1, scheduler_group_steps(SCHEDULER_GROUP_10MS));
    CHECK_EQ_INT(FW_LAST_STEP_100MS + 1, scheduler_group_steps(SCHEDULER_GROUP_100MS));
    CHECK_EQ_INT(FW_LAST_STEP_1S + 1, scheduler_group_steps(SCHEDULER_GROUP_1S));
    CHECK(!scheduler_set_ms_task(&s, SCHEDULER_MS_SLOTS, count, NULL));
    CHECK(!scheduler_set_step(&s, SCHEDULER_GROUP_COUNT, 0, count, NULL));
    CHECK(!scheduler_set_step(&s, SCHEDULER_GROUP_10MS, SCHEDULER_10MS_STEPS, count, NULL));
}

static void test_timing_and_coalescing(void)
{
    struct scheduler s;
    unsigned clock = 0;
    struct counter ms = {0}, ten = {0}, led = {0}, stun = {0}, sec = {0};
    ms.clock = ten.clock = led.clock = stun.clock = sec.clock = &clock;
    scheduler_init(&s);
    CHECK(scheduler_set_ms_task(&s, 0, count, &ms));
    CHECK(scheduler_set_step(&s, SCHEDULER_GROUP_10MS, 0, count, &ten));
    CHECK(scheduler_set_step(&s, SCHEDULER_GROUP_100MS, SCHEDULER_100MS_STATUS_LED, count, &led));
    CHECK(scheduler_set_step(&s, SCHEDULER_GROUP_100MS, SCHEDULER_100MS_STUN, count, &stun));
    CHECK(scheduler_set_step(&s, SCHEDULER_GROUP_1S, SCHEDULER_1S_RTP_TIMEOUT, count, &sec));
    for (clock = 1; clock <= 1106; ++clock) {
        scheduler_signal_tick(&s);
        CHECK(scheduler_service(&s));
    }
    CHECK_EQ_INT(1106, ms.count);
    CHECK_EQ_INT(110, ten.count);
    CHECK_EQ_INT(11, led.count);
    CHECK_EQ_INT(1100, led.last_tick);
    CHECK_EQ_INT(11, stun.count);
    CHECK_EQ_INT(1105, stun.last_tick);
    CHECK_EQ_INT(1, sec.count);
    CHECK_EQ_INT(1006, sec.last_tick);
    CHECK(!scheduler_service(&s));
    scheduler_signal_tick(&s);
    scheduler_signal_tick(&s);
    CHECK(scheduler_service(&s));
    CHECK(!scheduler_service(&s));
    CHECK_EQ_INT(1107, ms.count);
}

static void test_minute_and_hour(void)
{
    struct scheduler s;
    struct counter minute = {0};
    scheduler_init(&s);
    scheduler_set_minute_task(&s, count, &minute);
    /* Fast forward the dividers without 3.6 million calls. */
    s.div_ms = 9;
    s.div_10ms = 9;
    s.div_100ms = 9;
    s.div_second = 59;
    s.div_minute = 59;
    scheduler_signal_tick(&s);
    CHECK(scheduler_service(&s));
    CHECK_EQ_INT(1, minute.count);
    CHECK(scheduler_hour_flag(&s));
    scheduler_signal_tick(&s);
    CHECK(scheduler_service(&s));
    CHECK(!scheduler_hour_flag(&s));
    CHECK_EQ_INT(1, minute.count);
}

static uint16_t g_where[64];
static unsigned g_where_n;
static void rec(void *ctx, uint16_t where) { (void)ctx; if (g_where_n < 64) g_where[g_where_n++] = where; }

/* OpenRRC trace hook: every slot that runs is announced first, with its group and step. */
static void test_trace_hook(void)
{
    struct scheduler s;
    struct counter c = {0, 0, NULL};
    scheduler_init(&s);
    s.trace = rec;
    CHECK(scheduler_set_ms_task(&s, 2, count, &c));
    CHECK(scheduler_set_step(&s, SCHEDULER_GROUP_10MS, 3, count, &c));
    g_where_n = 0;
    for (unsigned t = 0; t < 20; ++t) {
        scheduler_signal_tick(&s);
        (void)scheduler_service(&s);
    }
    bool ms = false, step = false, other = false;
    for (unsigned i = 0; i < g_where_n; ++i) {
        ms |= g_where[i] == 0x0202;
        step |= g_where[i] == 0x0303;
        other |= g_where[i] != 0x0202 && g_where[i] != 0x0303;
    }
    CHECK(ms && step && !other);   /* empty slots are not announced */
}

int main(void)
{
    RUN(test_vectors_and_binding);
    RUN(test_timing_and_coalescing);
    RUN(test_minute_and_hour);
    RUN(test_trace_hook);
    return test_report("scheduler");
}
