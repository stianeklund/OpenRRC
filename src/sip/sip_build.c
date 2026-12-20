/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "sip_build.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "sip_digest.h"
#include "util/fmt.h"

enum { SIP_MAX_FORWARDS = 60, SIP_REGISTER_EXPIRES = 60 };

struct writer {
    char *buf;
    size_t cap;
    size_t len;
    bool overflow;
};

static void put_raw(struct writer *w, const char *text)
{
    const size_t n = strlen(text);
    if (w->overflow || n >= w->cap - w->len) {
        w->overflow = true;
        return;
    }
    memcpy(w->buf + w->len, text, n + 1);
    w->len += n;
}

/* Formatted output goes through a character sink that writes CR before every
 * LF, so it is CRLF-framed. Text that is appended verbatim
 * goes through put_raw instead.
 * The text is formatted straight into the free tail of the buffer and the CRs
 * are inserted in place from the end, so no message-sized copy sits on the
 * stack. The limits are those of a character-by-character copy: a line feed
 * needs two free bytes plus the NUL, any other character one plus a spare. */
static void put(struct writer *w, const char *fmt, ...)
{
    char *const at = w->buf + w->len;
    const size_t room = w->cap - w->len;
    va_list args;
    size_t lf = 0;

    if (w->overflow)
        return;
    va_start(args, fmt);
    const int n = fmt_vsnprintf(at, room, fmt, args);
    va_end(args);
    if (n < 0 || n >= SIP_MSG_TEXT_MAX || (size_t)n >= room) {
        w->overflow = true;
        return;
    }
    if (n == 0) {
        at[0] = '\0';
        return;
    }
    for (int i = 0; i < n; ++i)
        lf += at[i] == '\n';
    const size_t end = w->len + (size_t)n + lf;
    if (end + (at[n - 1] == '\n' ? 1u : 2u) > w->cap) {
        w->overflow = true;
        return;
    }
    w->buf[end] = '\0';
    for (size_t src = (size_t)n, dst = end - w->len; src > 0;) {
        const char c = at[--src];
        at[--dst] = c;
        if (c == '\n')
            at[--dst] = '\r';
    }
    w->len = end;
}

static size_t finish(struct writer *w)
{
    if (w->overflow) {
        if (w->cap > 0) {
            w->buf[0] = '\0';
        }
        return 0;
    }
    return w->len;
}

static void put_ip(struct writer *w, const uint8_t ip[4])
{
    put(w, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

/* "[user@]host": request line, Authorization uri, From, To and Contact. */
static void put_user_host(struct writer *w, const struct sip_uri *uri)
{
    if (uri->user[0] != '\0') {
        put(w, "%s@", uri->user);
    }
    put(w, "%s", uri->host);
}

static void put_start_line(struct writer *w, const struct sip_msg *msg)
{
    if (msg->method == SIP_METHOD_RESPONSE) {
        put(w, "SIP/2.0 %u %s\n", msg->status, sip_reason_phrase(msg->status));
        return;
    }
    /* No port in the request URI. */
    put(w, "%s sip:", sip_method_name(msg->method));
    put_user_host(w, &msg->request_uri);
    put(w, " SIP/2.0\n");
}

/* From/To: display name directly followed by "<sip:" (no space). */
static void put_name_addr(struct writer *w, const char *header, const struct sip_name_addr *na)
{
    put(w, "%s: %s<sip:", header, na->display);
    put_user_host(w, &na->uri);
    put(w, ">");
    if (na->uri.param[0] != '\0') {
        put(w, ";%s", na->uri.param);
    }
    put(w, "\n");
}

static void put_routing_headers(struct writer *w, const struct sip_msg *msg)
{
    if (msg->via.host[0] != '\0') {
        put(w, "Via: SIP/2.0/UDP %s", msg->via.host);
        if (msg->via.port != 0) {
            put(w, ":%u", msg->via.port);
        }
        if (msg->via.param[0] != '\0') {
            put(w, ";%s", msg->via.param);
        }
        put(w, "\n");
    }
    put_name_addr(w, "From", &msg->from);
    put_name_addr(w, "To", &msg->to);
    put(w, "Call-ID: %s\n", msg->call_id);
    put(w, "CSeq: %u %s\n", (unsigned)msg->cseq, sip_method_name(msg->cseq_method));
    if (msg->contact.uri.host[0] != '\0') {
        put(w, "Contact: <sip:");
        put_user_host(w, &msg->contact.uri);
        if (msg->contact.uri.port != 0) {
            put(w, ":%u", msg->contact.uri.port);
        }
        put(w, ">\n");
    }
    if (msg->method != SIP_METHOD_RESPONSE) {
        put(w, "Max-Forwards: %u\n", SIP_MAX_FORWARDS);
    }
}

static void put_user_agent(struct writer *w, const struct sip_local *local)
{
    const uint8_t *m = local->mac;
    put(w, "User-Agent: RRC1258-%02x%02x%02x%02x%02x%02x Mode=%u\n", m[0], m[1], m[2], m[3], m[4],
        m[5], local->mode);
}

/* Requests answering a challenge carry credentials; our own 401/407
 * responses carry the challenge. REGISTER answers with Authorization, every
 * other method with Proxy-Authorization, whatever the challenge code was. */
static void put_auth(struct writer *w, const struct sip_msg *msg, const struct sip_local *local)
{
    if (msg->status != 401 && msg->status != 407) {
        return;
    }
    if (msg->method == SIP_METHOD_RESPONSE) {
        put(w, "%s-Authenticate: Digest realm=\"%s\", nonce=\"%s\"\n",
            msg->status == 407 ? "Proxy" : "WWW", local->server_realm, local->server_nonce);
        return;
    }
    /* +2: put() keeps room for a CR/LF pair, so an exactly sized buffer would cut the last character of a maximum-length URI. */
    char uri[sizeof "sip:" + SIP_USER_MAX + 1 + SIP_HOST_MAX + 2];
    struct writer uw = {uri, sizeof uri, 0, false};
    put(&uw, "sip:");
    put_user_host(&uw, &msg->request_uri);
    char response[MD5_HEX_LEN + 1];
    sip_digest_response(response, sip_method_name(msg->method), msg->auth.realm, msg->auth.nonce,
                        uri, local->digest_username, local->digest_password);
    put(w,
        "%sAuthorization: Digest algorithm=MD5, realm=\"%s\", nonce=\"%s\", username=\"%s\", "
        "uri=\"%s\", response=\"%s\"\n",
        msg->method == SIP_METHOD_REGISTER ? "" : "Proxy-", msg->auth.realm, msg->auth.nonce,
        local->digest_username, uri, response);
}

size_t sip_build_sdp(char *out, size_t cap, const struct sip_msg *msg,
                     const struct sip_local *local)
{
    struct writer w = {out, cap, 0, cap == 0};
    put(&w, "v=0\no=- 0 0 IN IP4 ");
    put_ip(&w, local->ip);
    put(&w, "\ns=%s\nc=IN IP4 ", msg->sdp.session);
    put_ip(&w, local->ip);
    put(&w, "\nt=0 0\nm=audio %u RTP/AVP 8\nm=data %u UDP\n", local->audio_port,
        local->data_port);
    put_raw(&w, sip_rtpmap_for_quality(local->audio_quality));  /* appended as is: bare LF on the wire */
    return finish(&w);
}

size_t sip_build(char *out, size_t cap, const struct sip_msg *msg, const struct sip_local *local)
{
    struct writer w = {out, cap, 0, cap == 0};
    if (msg == NULL) {
        return finish(&w);
    }
    put_start_line(&w, msg);
    put_routing_headers(&w, msg);
    put_user_agent(&w, local);
    put_auth(&w, msg, local);
    if (msg->method == SIP_METHOD_REGISTER) {
        put(&w, "Expires: %u\n", SIP_REGISTER_EXPIRES);
    }

    /* SDP is generated; XML and radio bodies are sent as given (XML without a
     * Content-Type header); any other body type sends no body. */
    char sdp[SIP_BODY_MAX + 1];
    const char *body = "";
    switch (msg->body_type) {
    case SIP_BODY_SDP:
        put(&w, "Content-Type: application/sdp\n");
        if (sip_build_sdp(sdp, sizeof sdp, msg, local) == 0) {
            w.overflow = true;
        }
        body = sdp;
        break;
    case SIP_BODY_RADIO:
        put(&w, "Content-Type: application/radio\n");
        body = msg->body;
        break;
    case SIP_BODY_XML:
        body = msg->body;
        break;
    case SIP_BODY_NONE:
        break;
    }
    put(&w, "Content-Length: %u\n\n", (unsigned)strlen(body));
    put_raw(&w, body);
    return finish(&w);
}
