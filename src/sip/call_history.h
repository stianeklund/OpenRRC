/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Call history since the last restart, for the status page: when the current call started or the last one ended, how many
 * calls were established, and why the last one ended. 12 bytes, written only on a state change. OpenRRC only (not in v2.95).
 *
 * All zero is the initial state (CALL_PHASE_NEVER), so a zeroed owner needs no init call. The owner calls call_history_note()
 * from the main loop with the current call state and uptime; the history reads no clock of its own. The status page reads it
 * from the main loop as well, so no interrupt shares this state and no locking is needed. */
#ifndef RRC_SIP_CALL_HISTORY_H
#define RRC_SIP_CALL_HISTORY_H

#include <stdbool.h>
#include <stdint.h>

/* Why the last established call ended (sip_session.last_end). Set only when a call in SIP_STATE_IN_CALL ends. */
enum sip_end {
    SIP_END_UNKNOWN = 0,
    SIP_END_LOCAL,          /* hung up on this unit: button, panel, console or the radio's CAT timeout */
    SIP_END_REMOTE,         /* BYE, CANCEL or an error response from the peer */
    SIP_END_PEER_RESTART,   /* the same peer called again, so the old call was dropped */
    SIP_END_SIP_TIMEOUT,    /* no answer to a SIP request */
    SIP_END_AUDIO_TIMEOUT,  /* the RTP watchdog ran out */
};

enum call_phase {
    CALL_PHASE_NEVER = 0,   /* no call since the restart */
    CALL_PHASE_UP,          /* a call is established */
    CALL_PHASE_DOWN,        /* the last call has ended */
};

struct call_history {
    uint32_t up_s;       /* uptime in seconds when the current or last call was established */
    uint32_t down_s;     /* uptime in seconds when the last call ended; valid once a call has ended */
    uint16_t calls;      /* calls established since the restart; stops at UINT16_MAX */
    uint8_t last_end;    /* enum sip_end of the last call that ended */
    uint8_t phase;       /* enum call_phase */
};

_Static_assert(sizeof(struct call_history) == 12, "no padding");

/* Record the call state `in_call` at uptime `now_s`. `end` (enum sip_end) is stored only when a call ends. Cheap when nothing
 * changed: one compare. */
void call_history_note(struct call_history *h, bool in_call, uint8_t end, uint32_t now_s);

/* Seconds since `since_s`, correct across a wrap of the 32-bit uptime. */
static inline uint32_t call_history_age(uint32_t since_s, uint32_t now_s)
{
    return now_s - since_s;
}

#endif
