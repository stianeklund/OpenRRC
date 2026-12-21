/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/loop_timing.h"
#include "test.h"

static void longest_step_names_the_trace_point_before_it(void)
{
    struct loop_timing t;

    loop_timing_init(&t);
    loop_timing_mark(&t, 0x0101, 1000, false);   /* the first mark only starts the clock */
    CHECK_EQ_INT(0, t.step_max_ms);
    loop_timing_mark(&t, 0x0103, 1002, false);   /* 0x0101 took 2 ms */
    loop_timing_mark(&t, 0x0302, 1003, false);   /* 0x0103 took 1 ms */
    loop_timing_mark(&t, 0x0105, 1043, false);   /* the 10 ms step 2 took 40 ms */
    loop_timing_mark(&t, 0x0101, 1050, false);
    CHECK_EQ_INT(40, t.step_max_ms);
    CHECK_EQ_INT(0x0302, t.step_max_where);
}

static void pop_gap_spans_whole_passes(void)
{
    struct loop_timing t;

    loop_timing_init(&t);
    loop_timing_mark(&t, 0x0104, 10, true);      /* the first pop only starts the clock */
    CHECK_EQ_INT(0, t.pop_gap_max_ms);
    loop_timing_mark(&t, 0x0105, 11, false);
    loop_timing_mark(&t, 0x0104, 13, true);
    CHECK_EQ_INT(3, t.pop_gap_max_ms);
    loop_timing_mark(&t, 0x0302, 14, false);
    loop_timing_mark(&t, 0x0104, 22, true);
    CHECK_EQ_INT(9, t.pop_gap_max_ms);
    CHECK_EQ_INT(8, t.step_max_ms);
    CHECK_EQ_INT(0x0302, t.step_max_where);
}

static void reset_keeps_measuring_from_the_last_marks(void)
{
    struct loop_timing t;

    loop_timing_init(&t);
    loop_timing_mark(&t, 0x0104, 0, true);
    loop_timing_mark(&t, 0x0104, 30, true);
    loop_timing_reset(&t);
    CHECK_EQ_INT(0, t.step_max_ms);
    CHECK_EQ_INT(0, t.step_max_where);
    CHECK_EQ_INT(0, t.pop_gap_max_ms);
    loop_timing_mark(&t, 0x0104, 35, true);      /* measured from the mark at 30 */
    CHECK_EQ_INT(5, t.pop_gap_max_ms);
    CHECK_EQ_INT(5, t.step_max_ms);
    CHECK_EQ_INT(0x0104, t.step_max_where);
}

static void clock_wrap_and_long_stalls(void)
{
    struct loop_timing t;

    loop_timing_init(&t);
    loop_timing_mark(&t, 0x0104, 0xfffffffeu, true);
    loop_timing_mark(&t, 0x0104, 3, true);       /* across the wrap: 5 ms */
    CHECK_EQ_INT(5, t.pop_gap_max_ms);
    loop_timing_mark(&t, 0x0600, 100003, false);
    CHECK_EQ_INT(LOOP_TIMING_MS_MAX, t.step_max_ms);
    CHECK_EQ_INT(0x0104, t.step_max_where);
}

int main(void)
{
    RUN(longest_step_names_the_trace_point_before_it);
    RUN(pop_gap_spans_whole_passes);
    RUN(reset_keeps_measuring_from_the_last_marks);
    RUN(clock_wrap_and_long_stalls);
    return test_report("loop_timing");
}
