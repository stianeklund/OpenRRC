/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "sip_parse.h"

#include <string.h>

#include "util/fw_atoi.h"

enum { MAX_LINE_TOKENS = 10, MAX_PARAM_TOKENS = 2 };

struct parser {
    struct sip_msg *msg;
    const struct sip_parse_hooks *hooks;
    const struct sip_resolver *resolver;
    const char *text_end;
};

struct line {
    const char *start;
    const char *end; /* the terminating CR, LF or NUL */
    struct sip_span tok[MAX_LINE_TOKENS];
    size_t count;
};

static bool starts_with(const char *p, const char *prefix)
{
    return strncmp(p, prefix, strlen(prefix)) == 0;
}

static size_t tok_len(const struct sip_span *t) { return (size_t)(t->end - t->start); }

static void emit(const struct parser *ps, enum sip_parse_event event, int value, int extra)
{
    if (ps->hooks != NULL && ps->hooks->on_event != NULL) {
        ps->hooks->on_event(ps->hooks->event_ctx, event, value, extra);
    }
}

static void parse_sdp_attribute(const struct parser *ps, const char *attr)
{
    if (starts_with(attr, "a=ptime:")) {
        emit(ps, SIP_EVENT_PTIME, fw_atoi(attr + 8), 0);
    } else if (starts_with(attr, "a=jittersize:")) {
        emit(ps, SIP_EVENT_JITTER_SIZE, fw_atoi(attr + 13), 0);
    } else if (starts_with(attr, "a=jitterdelay:")) {
        emit(ps, SIP_EVENT_JITTER_DELAY, fw_atoi(attr + 14), 0);
    } else if (starts_with(attr, "a=dualrx:")) {
        emit(ps, SIP_EVENT_DUAL_RX, fw_atoi(attr + 9), 0);
    } else if (starts_with(attr, "a=device:rrc-nano")) {
        emit(ps, SIP_EVENT_NANO_DEVICE, 0, 0);
    }
}

/* Digest parameters: each token after the scheme splits at '=' and '"'. */
static void parse_auth_params(const struct parser *ps, const struct line *ln)
{
    struct sip_auth *auth = &ps->msg->auth;
    for (size_t i = 1; i < ln->count; ++i) {
        const char *key = ln->tok[i].start;
        struct sip_span kv[MAX_PARAM_TOKENS];
        size_t n = sip_split(ln->tok[i].start, ln->tok[i].end, "=\"", kv, MAX_PARAM_TOKENS);
        const char *value = n == 2 ? kv[1].start : "";
        size_t len = n == 2 ? tok_len(&kv[1]) : 0;
        if (starts_with(key, "username=")) {
            sip_span_copy(auth->username, SIP_AUTH_USERNAME_MAX, value, len);
        } else if (starts_with(key, "realm=")) {
            sip_span_copy(auth->realm, SIP_AUTH_REALM_MAX, value, len);
        } else if (starts_with(key, "nonce=")) {
            sip_span_copy(auth->nonce, SIP_AUTH_NONCE_MAX, value, len);
        } else if (starts_with(key, "uri=")) {
            sip_span_copy(auth->uri, SIP_AUTH_URI_MAX, value, len);
        } else if (starts_with(key, "response=")) {
            sip_span_copy(auth->response, SIP_AUTH_RESPONSE_MAX, value, len);
        }
    }
}

static void parse_user_agent(const struct parser *ps, const struct line *ln)
{
    const struct sip_span *product = &ln->tok[1];
    sip_span_append(ps->msg->user_agent, SIP_USER_AGENT_MAX, product->start, tok_len(product));
    int mode = 0xff;
    if (ln->count >= 3 && starts_with(ln->tok[2].start, "Mode=")) {
        mode = fw_atoi(ln->tok[2].start + 5) & 0xff;
    }
    /* Raw-text compare: "Microbit 1274" matches across the token boundary. */
    bool is_1274 = starts_with(product->start, "Microbit 1274") ||
                   starts_with(product->start, "Microbit-1274");
    emit(ps, SIP_EVENT_USER_AGENT, is_1274, mode);
}

/* Body starts 4 characters past the Content-Length line terminator: right for
 * CRLF CRLF, but with the LF-only framing RRC units send, the first two body
 * characters are lost. Wire behaviour, kept for interoperability. */
static void parse_content_length(const struct parser *ps, const struct line *ln)
{
    struct sip_msg *msg = ps->msg;
    size_t declared = (uint16_t)fw_atoi(ln->tok[1].start);
    const char *body = ln->tok[1].end + 4;
    if (body > ps->text_end) {
        return;
    }
    size_t available = (size_t)(ps->text_end - body);
    size_t len = declared < available ? declared : available;
    sip_span_append(msg->body, SIP_BODY_MAX, body, len < SIP_BODY_MAX ? len : SIP_BODY_MAX);
}

static void parse_content_type(struct sip_msg *msg, const char *type)
{
    if (starts_with(type, "application/sdp")) {
        msg->body_type = SIP_BODY_SDP;
    } else if (starts_with(type, "application/xml")) {
        msg->body_type = SIP_BODY_XML;
    } else if (starts_with(type, "application/radio")) {
        msg->body_type = SIP_BODY_RADIO;
    }
}

static bool is_auth_header(const char *name)
{
    return starts_with(name, "Proxy-Authenticate") || starts_with(name, "WWW-Authenticate") ||
           starts_with(name, "Authorization") || starts_with(name, "Proxy-Authorization");
}

static void parse_header(const struct parser *ps, const struct line *ln)
{
    struct sip_msg *msg = ps->msg;
    const char *name = ln->tok[0].start;
    const struct sip_span *t1 = &ln->tok[1];

    /* Prefix matches, tested in this order; "To" also matches "Token:" etc. */
    if (starts_with(name, "Via") && ln->count >= 3) {
        sip_scan_host_port(&msg->via, ln->tok[2].start, ln->tok[2].end, ps->resolver);
    } else if (starts_with(name, "From")) {
        sip_scan_name_addr(&msg->from, ln->start, ln->end, ps->resolver);
    } else if (starts_with(name, "To")) {
        sip_scan_name_addr(&msg->to, ln->start, ln->end, ps->resolver);
    } else if (starts_with(name, "Call-ID")) {
        sip_span_append(msg->call_id, SIP_CALL_ID_MAX, t1->start, tok_len(t1));
    } else if (starts_with(name, "CSeq") && ln->count >= 3) {
        msg->cseq = (uint32_t)fw_atoi(t1->start);
        msg->cseq_method = sip_method_from_text(ln->tok[2].start);
    } else if (starts_with(name, "Contact")) {
        sip_scan_name_addr(&msg->contact, ln->start, ln->end, ps->resolver);
    } else if (starts_with(name, "Content-Type")) {
        parse_content_type(msg, t1->start);
    } else if (starts_with(name, "Content-Length")) {
        parse_content_length(ps, ln);
    } else if (is_auth_header(name)) {
        parse_auth_params(ps, ln);
    } else if (starts_with(name, "c=")) {
        if (ln->count >= 3) {
            sip_span_append(msg->sdp.conn_addr, SIP_SDP_ADDR_MAX, ln->tok[2].start,
                            tok_len(&ln->tok[2]));
        }
    } else if (starts_with(name, "m=audio")) {
        msg->sdp.audio_port = (uint16_t)fw_atoi(t1->start);
    } else if (starts_with(name, "m=data")) {
        msg->sdp.data_port = (uint16_t)fw_atoi(t1->start);
        emit(ps, SIP_EVENT_DATA_PORT, msg->sdp.data_port, 0);
    } else if (starts_with(name, "s=")) {
        const char *session = ln->start + 2;
        if (session < ln->end) {
            sip_span_append(msg->sdp.session, SIP_SDP_SESSION_MAX, session,
                            (size_t)(ln->end - session));
        }
    } else if (starts_with(name, "User-Agent")) {
        parse_user_agent(ps, ln);
    }
}

static void parse_line(const struct parser *ps, const struct line *ln)
{
    if (ln->count == 0) {
        return;
    }
    if (ln->count == 1) {
        parse_sdp_attribute(ps, ln->tok[0].start);
        return;
    }
    enum sip_method method = sip_method_from_text(ln->tok[0].start);
    if (method == SIP_METHOD_NONE) {
        parse_header(ps, ln);
        return;
    }
    ps->msg->method = method;
    if (method == SIP_METHOD_RESPONSE) {
        ps->msg->status = (uint16_t)fw_atoi(ln->tok[1].start);
    }
    if (method == SIP_METHOD_INVITE) {
        emit(ps, SIP_EVENT_INVITE, 0, 0);
    }
}

static bool is_eol(char c) { return c == '\r' || c == '\n'; }

int sip_parse(struct sip_msg *msg, const char *text, const struct sip_parse_hooks *hooks)
{
    memset(msg, 0, sizeof *msg);
    struct parser ps = {
        .msg = msg,
        .hooks = hooks,
        .resolver = hooks != NULL ? &hooks->resolver : NULL,
        .text_end = text + strlen(text),
    };
    const char *p = text;
    while (*p != '\0') {
        struct line ln = {.start = p};
        const char *e = p;
        while (*e != '\0' && !is_eol(*e)) {
            ++e;
        }
        ln.end = e;
        /* Blank lines vanish: the header/body boundary is not special, so the
         * SDP body is read line by line like headers. */
        p = e;
        while (is_eol(*p)) {
            ++p;
        }
        ln.count = sip_split(ln.start, ln.end, " ,\t\r\n", ln.tok, MAX_LINE_TOKENS);
        parse_line(&ps, &ln);
    }
    return (int16_t)msg->status;
}
