/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "sip_prepare.h"

#include <string.h>

#include "sip_text.h"
#include "util/fmt.h"

static void next_cseq(struct sip_counters *c)
{
    ++c->cseq;
    if (c->cseq == 0) {
        c->cseq = 1;
    }
}

static void format_ip(char *out, size_t size, const uint8_t ip[4])
{
    fmt_snprintf(out, size, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

static void copy_str(char *dst, size_t max_len, const char *src)
{
    sip_span_copy(dst, max_len, src, max_len);
}

static void set_own_contact(struct sip_msg *msg, const struct sip_identity *id)
{
    copy_str(msg->contact.uri.user, SIP_USER_MAX, id->user);
    format_ip(msg->contact.uri.host, sizeof msg->contact.uri.host, id->ip);
}

/* Responses keep the received routing headers; only the To tag and, for
 * an SDP answer, our Contact are added. */
static void prepare_response(struct sip_msg *msg, const struct sip_counters *c,
                             const struct sip_identity *id, uint16_t status,
                             enum sip_body_type body)
{
    if (status > 100 && msg->to.uri.param[0] == '\0') {
        fmt_snprintf(msg->to.uri.param, sizeof msg->to.uri.param, "tag=%08x", (unsigned)c->tag_seed);
    }
    if (body == SIP_BODY_SDP) {
        set_own_contact(msg, id);
        msg->contact.uri.port = id->sip_port;
    }
}

void sip_prepare(struct sip_msg *msg, struct sip_counters *c, const struct sip_identity *id,
                 enum sip_method method, uint16_t status, const struct sip_name_addr *target,
                 enum sip_body_type body)
{
    msg->method = method;
    msg->status = status;
    msg->body_type = body;
    memmove(&msg->request_uri, &target->uri, sizeof msg->request_uri);
    memset(&msg->contact, 0, sizeof msg->contact);

    bool wants_contact = false;
    switch (method) {
    case SIP_METHOD_ACK:
        msg->cseq_method = SIP_METHOD_ACK;
        return;
    case SIP_METHOD_CANCEL: /* same CSeq number as the INVITE it cancels */
        msg->cseq_method = SIP_METHOD_CANCEL;
        break;
    case SIP_METHOD_BYE:
    case SIP_METHOD_OPTIONS:
        next_cseq(c);
        msg->cseq_method = method;
        break;
    case SIP_METHOD_INFO:
        next_cseq(c);
        msg->cseq_method = method;
        wants_contact = true;
        break;
    case SIP_METHOD_INVITE:
        next_cseq(c);
        msg->cseq_method = method;
        if (status != 401 && status != 407) {
            ++c->tag_seed;  /* a fresh call, not a re-send with credentials */
        }
        msg->to.uri.param[0] = '\0';
        copy_str(msg->sdp.session, SIP_SDP_SESSION_MAX, "Microbit 1258");
        wants_contact = true;
        break;
    case SIP_METHOD_REGISTER:
        next_cseq(c);
        msg->cseq_method = method;
        if (status != 401) {
            ++c->tag_seed;  /* unlike INVITE, a 407 re-send counts as new */
        }
        msg->to.uri.param[0] = '\0';
        msg->request_uri.user[0] = '\0';
        wants_contact = true;
        break;
    case SIP_METHOD_RESPONSE:
        prepare_response(msg, c, id, status, body);
        return;
    case SIP_METHOD_NONE:
        break;
    }

    format_ip(msg->via.host, sizeof msg->via.host, id->ip);
    msg->via.port = id->sip_port;
    if (c->cseq == 0) {
        c->cseq = 1;
    }
    fmt_snprintf(msg->via.param, sizeof msg->via.param, "branch=z9hG4bK-%08x",
             (unsigned)(c->tag_seed * c->cseq));

    memmove(&msg->to, target, sizeof msg->to);
    msg->to.uri.port = id->peer_sip_port;

    /* The order matters: if `target` aliases msg->from, its host is already
     * cleared when compared, so it matches only an empty own_host. */
    memset(&msg->from, 0, sizeof msg->from);
    copy_str(msg->from.display, SIP_DISPLAY_MAX, "\"1258\"");
    copy_str(msg->from.uri.user, SIP_USER_MAX, id->user);
    if (strcmp(target->uri.host, id->own_host) == 0) {
        copy_str(msg->from.uri.host, SIP_HOST_MAX, id->own_host);
    } else {
        format_ip(msg->from.uri.host, sizeof msg->from.uri.host, id->ip);
    }
    msg->from.uri.port = id->sip_port;
    fmt_snprintf(msg->from.uri.param, sizeof msg->from.uri.param, "tag=%08x", (unsigned)c->tag_seed);
    msg->cseq = c->cseq;

    /* Only a control-panel unit originates dialogs; a radio unit keeps the
     * Call-ID it received. Requests carry no Contact port. */
    if (wants_contact && id->control_panel) {
        char ip[16];
        format_ip(ip, sizeof ip, id->ip);
        fmt_snprintf(msg->call_id, sizeof msg->call_id, "%u@%s", (unsigned)c->tag_seed, ip);
        set_own_contact(msg, id);
    }
}

void sip_swap_from_to(struct sip_msg *msg)
{
    struct sip_name_addr tmp = msg->from;
    msg->from = msg->to;
    msg->to = tmp;
}
