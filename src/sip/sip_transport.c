/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "sip_transport.h"

#include <string.h>

/* "<tag> <ip>:<port> <method> <status>=<reason>, cseq <cseq>, id <call-id>" at debug level 2. */
static void log_rx(const struct sip_session *s, const char *tag, const struct sip_msg *m, const struct sip_peer *src)
{
    if (sip_session_debug_level(s) == 2)
        sip_session_logf(s, "%s %u.%u.%u.%u:%u %s %u=%s, cseq %u, id %s", tag, src->ip[0], src->ip[1], src->ip[2], src->ip[3],
                         (unsigned)src->port, sip_method_name(m->method), (unsigned)m->status, sip_reason_phrase(m->status),
                         (unsigned)m->cseq, m->call_id);
}

static bool from_peer(const struct sip_session *s, const struct sip_peer *src)
{
    return memcmp(s->peer.ip, src->ip, 4) == 0;   /* not the port: a NAT router may change it */
}

/* A control panel writes the Call-ID again for each INFO, so the one of the last message sent counts too. */
static bool of_this_call(const struct sip_session *s, const struct sip_msg *m)
{
    return m->call_id[0] != '\0' && (strcmp(s->call_id, m->call_id) == 0 || strcmp(s->msg.call_id, m->call_id) == 0);
}

/* The one place that decides whether a message may act on the session. Deviation from v2.95, which screens only on a radio
 * unit with a call up, and only by Call-ID: here both ends always check the sender's address too. A message that may not act
 * is answered without touching the call (busy, OPTIONS, the end of a call that is already gone) or dropped. */
static bool admit(struct sip_session *s, struct sip_msg *m, const struct sip_peer *src)
{
    const bool free = s->state == SIP_STATE_IDLE || s->state == SIP_STATE_ERROR;
    const bool connected = s->state == SIP_STATE_CALLING || s->state == SIP_STATE_IN_CALL || s->state == SIP_STATE_RINGING;

    switch (m->method) {
    case SIP_METHOD_NONE:
        return false;
    case SIP_METHOD_INVITE:
        if (free || (from_peer(s, src) && strcmp(m->user_agent, s->peer_user_agent) == 0))
            return true;
        sip_session_reply_busy(s, m, src);
        sip_session_logf(s, "sip: replied busy, a call is already active");
        return false;
    case SIP_METHOD_OPTIONS:
        sip_session_reply_options(s, m, src);
        return false;
    case SIP_METHOD_RESPONSE:
        if (from_peer(s, src) && (!connected || of_this_call(s, m)))
            return true;
        break;
    case SIP_METHOD_BYE:
    case SIP_METHOD_CANCEL:
        if (from_peer(s, src) && of_this_call(s, m))
            return true;
        if (!connected) {
            /* This unit restarted, or its answer got lost: tell the caller that the call is over. */
            sip_session_reply_ok(s, m, src);
            return false;
        }
        break;
    case SIP_METHOD_INFO:
        /* Radio commands: only inside a call. */
        if (s->state == SIP_STATE_IN_CALL && from_peer(s, src) && of_this_call(s, m))
            return true;
        break;
    default:
        if (from_peer(s, src) && of_this_call(s, m))
            return true;
        break;
    }
    if (sip_session_debug_level(s) != 0)
        sip_session_logf(s, "sip: skipped message %d, not from this call: '%s'", (int)m->method, m->call_id);
    return false;
}

bool sip_transport_receive(struct sip_session *s, const char *text, size_t len,
                           const struct sip_peer *src, const struct sip_parse_hooks *hooks)
{
    if (len > SIP_RX_MAX) {
        sip_session_logf(s, "sip: datagram too large, dropped");
        return false;
    }
    /* First without the hooks: they change the audio settings, which only an admitted message may do. */
    sip_parse(&s->rx, text, NULL);
    log_rx(s, "sip: rx", &s->rx, src);
    if (!admit(s, &s->rx, src))
        return false;
    if (hooks != NULL && (s->rx.method != SIP_METHOD_INVITE || sip_session_invite_allowed(s, &s->rx, src)))
        sip_parse(&s->rx, text, hooks);
    sip_session_receive(s, &s->rx, src);
    return true;
}
