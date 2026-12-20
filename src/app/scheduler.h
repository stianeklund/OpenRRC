/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tick-driven cooperative scheduler of the main loop.
 *
 * A 1 ms tick (timer ISR: scheduler_signal_tick) is consumed by scheduler_service() from the main
 * loop. Each serviced tick runs the per-millisecond tasks, advances the divider chain 1 ms -> 10 ms ->
 * 100 ms -> 1 s -> 1 min -> 1 h and then performs one step of every active group. A group (10 ms,
 * 100 ms, 1 s) is armed by its divider and walks through its step table one step per serviced tick, so
 * its tasks run on consecutive milliseconds and are spread out instead of running at once.
 * The scheduler owns no task: slots hold a function and a context chosen by the composition. */
#ifndef RRC_SCHEDULER_H
#define RRC_SCHEDULER_H

#include <stdbool.h>
#include <stdint.h>

enum scheduler_group {
    SCHEDULER_GROUP_10MS = 0,
    SCHEDULER_GROUP_100MS = 1,
    SCHEDULER_GROUP_1S = 2,
    SCHEDULER_GROUP_COUNT = 3
};

enum {
    SCHEDULER_MS_SLOTS = 4,          /* tasks run on every serviced tick */
    SCHEDULER_10MS_STEPS = 8,        /* steps 0..7; step 8 ends the group */
    SCHEDULER_100MS_STEPS = 11,
    SCHEDULER_1S_STEPS = 14,
    SCHEDULER_MAX_STEPS = 14,
    SCHEDULER_TICKS_PER_10MS = 10,
    SCHEDULER_10MS_PER_100MS = 10,
    SCHEDULER_100MS_PER_SECOND = 10,
    SCHEDULER_SECONDS_PER_MINUTE = 60,
    SCHEDULER_MINUTES_PER_HOUR = 60
};

/* Slots with a known role; the others are plain indices. */
enum scheduler_slot_10ms { SCHEDULER_10MS_CONSOLE = 0, SCHEDULER_10MS_TELNET = 5 };
enum scheduler_slot_100ms {
    SCHEDULER_100MS_STATUS_LED = 0,
    SCHEDULER_100MS_MODE_PERIODIC = 3,
    SCHEDULER_100MS_DNS = 4,
    SCHEDULER_100MS_STUN = 5,
    SCHEDULER_100MS_RTP_HOLD = 6
};
enum scheduler_slot_1s {
    SCHEDULER_1S_WATCHDOG_FEED = 1,
    SCHEDULER_1S_SNTP = 3,
    SCHEDULER_1S_RTP_TIMEOUT = 6,
    SCHEDULER_1S_RADIOCTRL_OPEN = 7,
    SCHEDULER_1S_UPTIME = 9,
    SCHEDULER_1S_LINK_START = 10,
    SCHEDULER_1S_PING_WATCHDOG = 12
};

typedef void (*scheduler_task_fn)(void *ctx);

struct scheduler_task {
    scheduler_task_fn run;   /* NULL = empty slot */
    void *ctx;
};

struct scheduler_group_state {
    bool active;
    uint8_t step;
};

struct scheduler {
    /* Optional: called before every slot runs with 0x02ii (per-ms slot), 0x03ii/0x04ii/0x05ii (group 10 ms/100 ms/1 s
     * step) or 0x0600 (minute task). */
    void (*trace)(void *ctx, uint16_t where);
    void *trace_ctx;
    struct scheduler_task per_ms[SCHEDULER_MS_SLOTS];
    struct scheduler_task step[SCHEDULER_GROUP_COUNT][SCHEDULER_MAX_STEPS];
    struct scheduler_task minute;
    struct scheduler_group_state group[SCHEDULER_GROUP_COUNT];
    volatile uint8_t tick_pending;   /* written by the timer ISR */
    uint8_t div_ms, div_10ms, div_100ms, div_second, div_minute;
    bool minute_pending;
    uint8_t minute_age;
    bool hour_flag;
    uint8_t hour_age;
};

void scheduler_init(struct scheduler *s);

/* Slot setters; false when the index is out of range. */
bool scheduler_set_ms_task(struct scheduler *s, unsigned slot, scheduler_task_fn fn, void *ctx);
bool scheduler_set_step(struct scheduler *s, enum scheduler_group group, unsigned step, scheduler_task_fn fn, void *ctx);
void scheduler_set_minute_task(struct scheduler *s, scheduler_task_fn fn, void *ctx);

/* Number of steps of a group (the step after the last one ends the group). */
unsigned scheduler_group_steps(enum scheduler_group group);

/* ISR side: marks one millisecond elapsed. Ticks are not queued: a tick that arrives while the previous
 * one is not yet serviced is lost. */
void scheduler_signal_tick(struct scheduler *s);

/* Main-loop side. Returns true when a tick was serviced. */
bool scheduler_service(struct scheduler *s);

/* Hourly flag: set when the hour divider wraps, cleared on the second service after (no reader in app_core). */
bool scheduler_hour_flag(const struct scheduler *s);

#endif
