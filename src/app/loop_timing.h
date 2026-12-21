/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Main-loop timing from the trace points (OpenRRC diagnostics, not in v2.95).
 *
 * The main loop and the scheduler call the trace hook before each step (platform_hal.h, APP_TRACE_*). The time between
 * two trace points is the time the first step took, including any interrupt service in it. This module keeps the longest
 * step with its trace point, and the longest time between two RTP pops (the trace point before rtp_send): with short
 * packets the audio interrupt replays a frame when that time exceeds one packet. 1 ms resolution. */
#ifndef RRC_APP_LOOP_TIMING_H
#define RRC_APP_LOOP_TIMING_H

#include <stdbool.h>
#include <stdint.h>

enum { LOOP_TIMING_MS_MAX = 0xffff };   /* longer times are shown as this */

struct loop_timing {
    uint32_t mark_ms;         /* time of the last trace point */
    uint32_t pop_ms;          /* time of the last pop trace point */
    uint16_t mark_where;      /* the last trace point */
    bool mark_valid;
    bool pop_valid;
    uint16_t step_max_ms;     /* longest step since the last reset */
    uint16_t step_max_where;  /* the trace point that started it */
    uint16_t pop_gap_max_ms;  /* longest time between two pops since the last reset */
};

void loop_timing_init(struct loop_timing *t);

/* A trace point at `now_ms` (free-running, wraps). `pop`: this trace point comes right before the RTP pop. */
void loop_timing_mark(struct loop_timing *t, uint16_t where, uint32_t now_ms, bool pop);

/* Clears the maxima; the next step and the next pop gap are still measured from the last marks. */
void loop_timing_reset(struct loop_timing *t);

#endif
