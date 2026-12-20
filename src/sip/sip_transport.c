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

/* While a call is up on a radio unit, other callers must not disturb it: a
 * temporary parse decides whether the datagram belongs to the call. */
static bool admit_during_call(struct sip_session *s, const char *text, const struct sip_peer *src)
{
    struct sip_msg *tmp = &s->rx;
    sip_parse(tmp, text, NULL);
    log_rx(s, "sip: rx (screen)", tmp, src);

    switch (tmp->method) {
    case SIP_METHOD_INVITE:
        if (memcmp(s->peer.ip, src->ip, 4) == 0 && strcmp(tmp->user_agent, s->peer_user_agent) == 0) {
            memcpy(s->call_id, tmp->call_id, sizeof s->call_id);  /* same unit re-inviting */
            if (sip_session_debug_level(s) != 0)
                sip_session_logf(s, "sip: saved call-id '%s' from a re-invite", s->call_id);
            return true;
        }
        sip_session_reply_busy(s, tmp, src);
        sip_session_logf(s, "sip: replied busy, a call is already active");
        return false;
    case SIP_METHOD_OPTIONS:
        sip_session_reply_options(s, tmp, src);
        return false;
    default:
        /* Everything else must carry the call's Call-ID; method NONE
         * (unparsable) is dropped quietly like any foreign message. */
        if (strcmp(s->call_id, tmp->call_id) == 0)
            return true;
        if (tmp->method != SIP_METHOD_NONE)
            sip_session_logf(s, "sip: skipped message %d, other call-id:\n'%s'\n'%s'\n", (int)tmp->method, s->call_id, tmp->call_id);
        return false;
    }
}

bool sip_transport_receive(struct sip_session *s, const char *text, size_t len,
                           const struct sip_peer *src, const struct sip_parse_hooks *hooks)
{
    if (len > SIP_RX_MAX) {
        sip_session_logf(s, "sip: datagram too large, dropped");
        return false;
    }
    if (!s->cfg.id.control_panel && s->state == SIP_STATE_IN_CALL &&
        !admit_during_call(s, text, src)) {
        return false;
    }

    sip_parse(&s->rx, text, hooks);
    if (s->rx.method == SIP_METHOD_INVITE && !s->cfg.id.control_panel &&
        s->state != SIP_STATE_IN_CALL) {
        memcpy(s->call_id, s->rx.call_id, sizeof s->call_id);
        if (sip_session_debug_level(s) != 0)
            sip_session_logf(s, "sip: saved call-id '%s' from an invite", s->call_id);
    }
    log_rx(s, "sip: rx", &s->rx, src);
    sip_session_receive(s, &s->rx, src);
    return true;
}
