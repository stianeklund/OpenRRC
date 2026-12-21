/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/loop_timing.h"

#include <string.h>

static uint16_t clamp_ms(uint32_t ms)
{
    return ms > (uint32_t)LOOP_TIMING_MS_MAX ? (uint16_t)LOOP_TIMING_MS_MAX : (uint16_t)ms;
}

void loop_timing_init(struct loop_timing *t)
{
    memset(t, 0, sizeof *t);
}

void loop_timing_mark(struct loop_timing *t, uint16_t where, uint32_t now_ms, bool pop)
{
    if (t->mark_valid) {
        const uint16_t step = clamp_ms(now_ms - t->mark_ms);
        if (step > t->step_max_ms) {
            t->step_max_ms = step;
            t->step_max_where = t->mark_where;
        }
    }
    t->mark_ms = now_ms;
    t->mark_where = where;
    t->mark_valid = true;
    if (!pop)
        return;
    if (t->pop_valid) {
        const uint16_t gap = clamp_ms(now_ms - t->pop_ms);
        if (gap > t->pop_gap_max_ms)
            t->pop_gap_max_ms = gap;
    }
    t->pop_ms = now_ms;
    t->pop_valid = true;
}

void loop_timing_reset(struct loop_timing *t)
{
    t->step_max_ms = 0;
    t->step_max_where = 0;
    t->pop_gap_max_ms = 0;
}
