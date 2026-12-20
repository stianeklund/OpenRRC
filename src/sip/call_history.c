/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "sip/call_history.h"

void call_history_note(struct call_history *h, bool in_call, uint8_t end, uint32_t now_s)
{
    if (in_call == (h->phase == CALL_PHASE_UP))
        return;
    if (in_call) {
        h->up_s = now_s;
        if (h->calls != UINT16_MAX)
            ++h->calls;
        h->phase = CALL_PHASE_UP;
    } else {
        h->down_s = now_s;
        h->last_end = end;
        h->phase = CALL_PHASE_DOWN;
    }
}
