/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tick-driven scheduler. */
#include "app/scheduler.h"

#include <string.h>

unsigned scheduler_group_steps(enum scheduler_group group)
{
    switch (group) {
    case SCHEDULER_GROUP_10MS:
        return SCHEDULER_10MS_STEPS;
    case SCHEDULER_GROUP_100MS:
        return SCHEDULER_100MS_STEPS;
    case SCHEDULER_GROUP_1S:
        return SCHEDULER_1S_STEPS;
    case SCHEDULER_GROUP_COUNT:
        break;
    }
    return 0;
}

void scheduler_init(struct scheduler *s)
{
    memset(s, 0, sizeof *s);
}

bool scheduler_set_ms_task(struct scheduler *s, unsigned slot, scheduler_task_fn fn, void *ctx)
{
    if (slot >= SCHEDULER_MS_SLOTS) {
        return false;
    }
    s->per_ms[slot].run = fn;
    s->per_ms[slot].ctx = ctx;
    return true;
}

bool scheduler_set_step(struct scheduler *s, enum scheduler_group group, unsigned step, scheduler_task_fn fn, void *ctx)
{
    if ((unsigned)group >= SCHEDULER_GROUP_COUNT || step >= scheduler_group_steps(group)) {
        return false;
    }
    s->step[group][step].run = fn;
    s->step[group][step].ctx = ctx;
    return true;
}

void scheduler_set_minute_task(struct scheduler *s, scheduler_task_fn fn, void *ctx)
{
    s->minute.run = fn;
    s->minute.ctx = ctx;
}

void scheduler_signal_tick(struct scheduler *s)
{
    s->tick_pending = 1;
}

static void run(const struct scheduler *s, uint16_t where, const struct scheduler_task *t)
{
    if (t->run != NULL) {
        if (s->trace != NULL) {
            s->trace(s->trace_ctx, where);
        }
        t->run(t->ctx);
    }
}

/* Divider chain: every stage that wraps arms its group and feeds the next stage. */
static void advance_dividers(struct scheduler *s)
{
    if (++s->div_ms < SCHEDULER_TICKS_PER_10MS) {
        return;
    }
    s->div_ms = 0;
    s->group[SCHEDULER_GROUP_10MS].active = true;
    if (++s->div_10ms < SCHEDULER_10MS_PER_100MS) {
        return;
    }
    s->div_10ms = 0;
    s->group[SCHEDULER_GROUP_100MS].active = true;
    if (++s->div_100ms < SCHEDULER_100MS_PER_SECOND) {
        return;
    }
    s->div_100ms = 0;
    s->group[SCHEDULER_GROUP_1S].active = true;
    if (++s->div_second < SCHEDULER_SECONDS_PER_MINUTE) {
        return;
    }
    s->div_second = 0;
    s->minute_pending = true;
    if (++s->div_minute >= SCHEDULER_MINUTES_PER_HOUR) {
        s->div_minute = 0;
        s->hour_flag = true;
    }
}

static void step_group(struct scheduler *s, enum scheduler_group group)
{
    struct scheduler_group_state *g = &s->group[group];
    if (!g->active) {
        return;
    }
    const unsigned step = g->step++;
    if (step >= scheduler_group_steps(group)) {
        g->active = false;
        g->step = 0;
        return;
    }
    run(s, (uint16_t)(0x0300u + 0x100u * (unsigned)group + step), &s->step[group][step]);
}

bool scheduler_service(struct scheduler *s)
{
    if (s->tick_pending == 0) {
        return false;
    }
    s->tick_pending = 0;
    for (unsigned i = 0; i < SCHEDULER_MS_SLOTS; ++i) {
        run(s, (uint16_t)(0x0200u + i), &s->per_ms[i]);
    }
    advance_dividers(s);

    step_group(s, SCHEDULER_GROUP_10MS);
    step_group(s, SCHEDULER_GROUP_100MS);
    step_group(s, SCHEDULER_GROUP_1S);

    /* The minute task runs on the first service after its flag; the flag is dropped on the next one. */
    if (s->minute_pending) {
        if (s->minute_age != 0) {
            s->minute_pending = false;
            s->minute_age = 0;
        } else {
            s->minute_age = 1;
            run(s, 0x0600u, &s->minute);
        }
    }
    if (s->hour_flag) {
        if (s->hour_age != 0) {
            s->hour_flag = false;
            s->hour_age = 0;
        } else {
            s->hour_age = 1;
        }
    }
    return true;
}

bool scheduler_hour_flag(const struct scheduler *s)
{
    return s->hour_flag;
}
