/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Call history of the status page: edges only, saturating count, end cause, uptime wrap. */
#include <string.h>

#include "sip/call_history.h"
#include "test.h"

static void starts_with_no_call(void)
{
    struct call_history h;
    memset(&h, 0, sizeof h);
    CHECK_EQ_INT(CALL_PHASE_NEVER, h.phase);
    call_history_note(&h, false, SIP_END_REMOTE, 50);   /* idle before the first call: nothing to record */
    CHECK_EQ_INT(CALL_PHASE_NEVER, h.phase);
    CHECK_EQ_INT(0, h.calls);
    CHECK_EQ_INT(0, (int)h.down_s);
    CHECK_EQ_INT(SIP_END_UNKNOWN, h.last_end);
}

static void records_edges_only(void)
{
    struct call_history h;
    memset(&h, 0, sizeof h);
    call_history_note(&h, true, SIP_END_UNKNOWN, 100);
    CHECK_EQ_INT(CALL_PHASE_UP, h.phase);
    CHECK_EQ_INT(1, h.calls);
    CHECK_EQ_INT(100, (int)h.up_s);
    for (uint32_t t = 101; t < 200; ++t)   /* the main loop notes the same state again and again */
        call_history_note(&h, true, SIP_END_LOCAL, t);
    CHECK_EQ_INT(1, h.calls);
    CHECK_EQ_INT(100, (int)h.up_s);
    CHECK_EQ_INT(SIP_END_UNKNOWN, h.last_end);   /* the cause is taken only when the call ends */

    call_history_note(&h, false, SIP_END_AUDIO_TIMEOUT, 250);
    CHECK_EQ_INT(CALL_PHASE_DOWN, h.phase);
    CHECK_EQ_INT(250, (int)h.down_s);
    CHECK_EQ_INT(SIP_END_AUDIO_TIMEOUT, h.last_end);
    call_history_note(&h, false, SIP_END_REMOTE, 260);   /* still down: the first cause stays */
    CHECK_EQ_INT(250, (int)h.down_s);
    CHECK_EQ_INT(SIP_END_AUDIO_TIMEOUT, h.last_end);

    call_history_note(&h, true, SIP_END_AUDIO_TIMEOUT, 300);   /* a new call keeps the last end */
    CHECK_EQ_INT(2, h.calls);
    CHECK_EQ_INT(300, (int)h.up_s);
    CHECK_EQ_INT(250, (int)h.down_s);
    CHECK_EQ_INT(SIP_END_AUDIO_TIMEOUT, h.last_end);
}

static void count_saturates(void)
{
    struct call_history h;
    memset(&h, 0, sizeof h);
    h.calls = UINT16_MAX - 1u;
    h.phase = CALL_PHASE_DOWN;
    call_history_note(&h, true, 0, 1);
    CHECK_EQ_INT(UINT16_MAX, h.calls);
    call_history_note(&h, false, SIP_END_LOCAL, 2);
    call_history_note(&h, true, 0, 3);
    CHECK_EQ_INT(UINT16_MAX, h.calls);   /* stops, never wraps to 0 */
    CHECK_EQ_INT(3, (int)h.up_s);
}

static void age_survives_uptime_wrap(void)
{
    CHECK_EQ_INT(0, (int)call_history_age(7, 7));
    CHECK_EQ_INT(93, (int)call_history_age(7, 100));
    CHECK_EQ_INT(20, (int)call_history_age(0xfffffff0u, 4));
}

int main(void)
{
    CHECK_EQ_INT(12, (int)sizeof(struct call_history));
    starts_with_no_call();
    records_edges_only();
    count_saturates();
    age_survives_uptime_wrap();
    return test_report("call_history");
}
