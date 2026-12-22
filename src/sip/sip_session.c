/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "sip_session.h"

#include <stdarg.h>

#include <string.h>

#include "sip_digest.h"
#include "sip_text.h"
#include "util/fmt.h"

enum { STATUS_RINGING = 180, STATUS_OK = 200, STATUS_UNAUTHORIZED = 401, STATUS_FORBIDDEN = 403,
       STATUS_PROXY_AUTH = 407, STATUS_NOT_FOUND = 480, STATUS_BUSY = 486,
       STATUS_REQUEST_TERMINATED = 487 };

static bool own_host_set(const struct sip_session *s)
{
    return s->cfg.id.own_host != NULL && s->cfg.id.own_host[0] != '\0';
}

enum { SIP_LOG_LINE_MAX = 192, SIP_LOG_TX_RX = 2, SIP_LOG_STATE = 3, SIP_LOG_DEFAULT_TX_PORT = 13000 };

uint8_t sip_session_debug_level(const struct sip_session *s)
{
    return s->hal.debug_level != NULL ? s->hal.debug_level(s->hal.ctx) : 0;
}

void sip_session_logf(const struct sip_session *s, const char *fmt, ...)
{
    char line[SIP_LOG_LINE_MAX];
    va_list ap;

    if (s->hal.log == NULL)
        return;
    va_start(ap, fmt);
    (void)fmt_vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    s->hal.log(s->hal.ctx, LOG_TAG(LOG_SIP, LOG_INFO), line);
}

/* At debug level 2 every datagram is announced before it is built. */
static void send_msg(struct sip_session *s, const struct sip_peer *to, const struct sip_msg *m)
{
    if (sip_session_debug_level(s) == SIP_LOG_TX_RX)
        sip_session_logf(s, "sip: tx %u.%u.%u.%u:%u %s %u, cseq %u, id %s", to->ip[0], to->ip[1], to->ip[2], to->ip[3], (unsigned)to->port,
                         sip_method_name(m->method), (unsigned)m->status, (unsigned)m->cseq, m->call_id);
    s->hal.send(s->hal.ctx, to, m);
}

static void prepare(struct sip_session *s, struct sip_msg *m, enum sip_method method,
                    uint16_t status, const struct sip_name_addr *target, enum sip_body_type body)
{
    sip_prepare(m, &s->counters, &s->cfg.id, method, status, target, body);
}

/* Answer `rx` in place and send it back to where it came from. */
static void reply(struct sip_session *s, struct sip_msg *rx, const struct sip_peer *src,
                  uint16_t status, enum sip_body_type body)
{
    prepare(s, rx, SIP_METHOD_RESPONSE, status, &rx->to, body);
    send_msg(s, src, rx);
}

static void send_ack(struct sip_session *s, struct sip_msg *rx, const struct sip_peer *src)
{
    prepare(s, rx, SIP_METHOD_ACK, 0, &rx->to, SIP_BODY_NONE);
    send_msg(s, src, rx);
}

/* Record why a call ends; a no-op unless a call is established. Call it before the state changes. */
static void note_end(struct sip_session *s, enum sip_end why)
{
    if (s->state == SIP_STATE_IN_CALL)
        s->last_end = (uint8_t)why;
}

static void enable_rtp(struct sip_session *s, const struct sip_peer *peer, uint16_t peer_port)
{
    s->hal.rtp_enable(s->hal.ctx, peer->ip, peer_port, s->cfg.local_audio_port);
}

void sip_session_init(struct sip_session *s, const struct sip_session_hal *hal,
                      const struct sip_session_config *cfg)
{
    memset(s, 0, sizeof *s);
    s->hal = *hal;
    s->cfg = *cfg;
    s->peer.port = cfg->id.peer_sip_port;
    s->logged_tx_port = SIP_LOG_DEFAULT_TX_PORT;
    s->register_ticks = SIP_REGISTER_FIRST_TICKS;
}

enum sip_notice sip_session_take_notice(struct sip_session *s)
{
    enum sip_notice n = s->notice;
    s->notice = SIP_NOTICE_NONE;
    return n;
}

static void command_call(struct sip_session *s, const char *target)
{
    if (s->state != SIP_STATE_IDLE && s->state != SIP_STATE_REGISTERING &&
        s->state != SIP_STATE_ERROR) {
        return;
    }
    memset(&s->msg.to, 0, sizeof s->msg.to);
    sip_scan_user_host(&s->msg.to.uri, target, target + strlen(target), NULL);
    bool found = s->hal.resolve(s->hal.ctx, s->msg.to.uri.host, s->peer.ip);
    if (!found) {
        /* Not a reachable host: treat the whole argument as a user on our own host. */
        sip_span_copy(s->msg.to.uri.user, SIP_USER_MAX, target, strlen(target));
        sip_span_copy(s->msg.to.uri.host, SIP_HOST_MAX, s->cfg.id.own_host,
                      strlen(s->cfg.id.own_host));
        found = s->hal.resolve(s->hal.ctx, s->msg.to.uri.host, s->peer.ip);
    }
    if (!found) {
        s->notice = SIP_NOTICE_FAILED;
        s->state = SIP_STATE_ERROR;
        return;
    }
    prepare(s, &s->msg, SIP_METHOD_INVITE, 0, &s->msg.to, SIP_BODY_SDP);
    memcpy(s->call_id, s->msg.call_id, sizeof s->call_id);
    send_msg(s, &s->peer, &s->msg);
    s->state = SIP_STATE_CALLING;
    s->auth_retries = SIP_AUTH_RETRIES;
    s->tx_timeout = SIP_TX_TIMEOUT_TICKS;
}

static void command_answer(struct sip_session *s)
{
    if (s->state != SIP_STATE_RINGING) {
        return;
    }
    prepare(s, &s->msg, SIP_METHOD_RESPONSE, STATUS_OK, &s->msg.to, SIP_BODY_SDP);
    send_msg(s, &s->peer, &s->msg);
    sip_swap_from_to(&s->msg);
    s->state = SIP_STATE_IN_CALL;
    enable_rtp(s, &s->peer, s->msg.sdp.audio_port);
    s->tx_timeout = SIP_TX_TIMEOUT_TICKS;
}

static void command_register(struct sip_session *s)
{
    if (s->state != SIP_STATE_IDLE && s->state != SIP_STATE_ERROR) {
        return;
    }
    memset(&s->msg.to, 0, sizeof s->msg.to);
    sip_span_copy(s->msg.to.uri.user, SIP_USER_MAX, s->cfg.id.user, strlen(s->cfg.id.user));
    sip_span_copy(s->msg.to.uri.host, SIP_HOST_MAX, s->cfg.id.own_host,
                  strlen(s->cfg.id.own_host));
    prepare(s, &s->msg, SIP_METHOD_REGISTER, 0, &s->msg.to, SIP_BODY_NONE);
    if (!s->hal.resolve(s->hal.ctx, s->cfg.id.own_host, s->peer.ip)) {
        return;
    }
    send_msg(s, &s->peer, &s->msg);
    s->state = SIP_STATE_REGISTERING;
    s->auth_retries = SIP_AUTH_RETRIES;
    s->tx_timeout = SIP_TX_TIMEOUT_TICKS;
}

static void command_hangup(struct sip_session *s)
{
    switch (s->state) {
    case SIP_STATE_IN_CALL:
        prepare(s, &s->msg, SIP_METHOD_BYE, 0, &s->msg.to, SIP_BODY_NONE);
        break;
    case SIP_STATE_RINGING:
        prepare(s, &s->msg, SIP_METHOD_RESPONSE, STATUS_BUSY, &s->msg.to, SIP_BODY_NONE);
        break;
    case SIP_STATE_CALLING:
        prepare(s, &s->msg, SIP_METHOD_CANCEL, 0, &s->msg.to, SIP_BODY_NONE);
        break;
    default:
        return;
    }
    send_msg(s, &s->peer, &s->msg);
    note_end(s, SIP_END_LOCAL);
    s->state = SIP_STATE_IDLE;
    s->hal.rtp_disable(s->hal.ctx);
    s->tx_timeout = SIP_TX_TIMEOUT_TICKS;
}

static void sip_session_command_run(struct sip_session *s, enum sip_command cmd, const char *arg);

void sip_session_command(struct sip_session *s, enum sip_command cmd, const char *arg)
{
    if (sip_session_debug_level(s) == SIP_LOG_STATE)
        sip_session_logf(s, "sip: command %d in state %d", (int)cmd, (int)s->state);
    sip_session_command_run(s, cmd, arg);
    if (sip_session_debug_level(s) == SIP_LOG_STATE)
        sip_session_logf(s, "sip: command done, state %d", (int)s->state);
}

static void sip_session_command_run(struct sip_session *s, enum sip_command cmd, const char *arg)
{
    switch (cmd) {
    case SIP_CMD_CALL:
        command_call(s, arg != NULL ? arg : "");
        break;
    case SIP_CMD_ANSWER:
        command_answer(s);
        break;
    case SIP_CMD_INFO:
        if (s->state == SIP_STATE_IN_CALL) {
            prepare(s, &s->msg, SIP_METHOD_INFO, 0, &s->msg.to, SIP_BODY_RADIO);
            sip_span_copy(s->msg.body, SIP_BODY_MAX, arg != NULL ? arg : "",
                          arg != NULL ? strlen(arg) : 0);
            send_msg(s, &s->peer, &s->msg);
        }
        break;
    case SIP_CMD_REGISTER:
        command_register(s);
        break;
    case SIP_CMD_HANGUP:
        command_hangup(s);
        break;
    }
}

/* ---- receive: requests ---- */

static void end_call(struct sip_session *s, enum sip_notice notice)
{
    s->notice = notice;
    s->hal.rtp_disable(s->hal.ctx);
    note_end(s, SIP_END_REMOTE);
    s->state = SIP_STATE_IDLE;
}

/* The message comes from the party this session talks to: datagrams go back to where it came from, and it answers a
 * pending command. */
static void take_peer(struct sip_session *s, const struct sip_peer *src)
{
    if (s->hal.peer_ip != NULL)
        s->hal.peer_ip(s->hal.ctx, src->ip);
    s->peer.port = src->port;
    s->tx_timeout = 0;
}

/* 180 = let the caller in, otherwise the refusal to send. */
static uint16_t check_credentials(const struct sip_session *s, const struct sip_msg *rx, const struct sip_peer *src)
{
    const char *password = s->cfg.digest_password;

    if (own_host_set(s) || password == NULL || password[0] == '\0')
        return STATUS_RINGING;
    if (rx->auth.response[0] == '\0')
        return STATUS_UNAUTHORIZED;
    if (!sip_digest_verify(&rx->auth, rx->method, password))
        return STATUS_FORBIDDEN;
    /* Deviation from v2.95, which accepts any nonce: a recorded INVITE must not work again. A right password with an old nonce
     * gets a new challenge, which every caller answers. */
    if (s->hal.nonce_valid != NULL && !s->hal.nonce_valid(s->hal.ctx, rx->auth.nonce, src->ip))
        return STATUS_UNAUTHORIZED;
    return STATUS_RINGING;
}

bool sip_session_invite_allowed(const struct sip_session *s, const struct sip_msg *rx, const struct sip_peer *src)
{
    return check_credentials(s, rx, src) == STATUS_RINGING;
}

/* Returns the state to keep. Deviation from v2.95: nothing of the session changes (the old call, the peer, the extern host)
 * before the caller has shown the password. */
static enum sip_state receive_invite(struct sip_session *s, struct sip_msg *rx,
                                     const struct sip_peer *src, enum sip_state state)
{
    bool same_caller = state != SIP_STATE_ERROR && state != SIP_STATE_IDLE &&
                       memcmp(s->peer.ip, src->ip, 4) == 0 &&
                       strcmp(rx->user_agent, s->peer_user_agent) == 0;
    if (!same_caller && state != SIP_STATE_IDLE && state != SIP_STATE_ERROR) {
        reply(s, rx, src, STATUS_BUSY, SIP_BODY_NONE);
        return state;
    }
    const uint16_t status = check_credentials(s, rx, src);
    if (status != STATUS_RINGING) {
        reply(s, rx, src, status, SIP_BODY_NONE);
        return state;
    }
    if (same_caller) {
        sip_session_logf(s, "sip: same IP and user agent as the peer, new call accepted");
        /* The caller restarts its call (e.g. after a reboot): drop the old one. */
        note_end(s, SIP_END_PEER_RESTART);
        s->state = SIP_STATE_IDLE;
        s->hal.rtp_disable(s->hal.ctx);
        if (s->hal.settle_wait != NULL)
            s->hal.settle_wait(s->hal.ctx);
    }

    take_peer(s, src);
    s->msg = *rx;
    memcpy(s->call_id, rx->call_id, sizeof s->call_id);
    if (sip_session_debug_level(s) != 0)
        sip_session_logf(s, "sip: saved call-id '%s' from an invite", s->call_id);
    memcpy(s->peer.ip, src->ip, 4);
    if (!s->cfg.id.control_panel && !s->cfg.lock_peer_host &&
        strlen(rx->to.uri.host) <= SIP_HOST_MAX) {
        strcpy(s->peer_host_name, rx->to.uri.host);
        if (s->hal.extern_host != NULL)
            s->hal.extern_host(s->hal.ctx, s->peer_host_name);
    }
    strcpy(s->peer_user_agent, rx->user_agent);
    reply(s, rx, src, status, SIP_BODY_NONE);
    s->notice = SIP_NOTICE_INCOMING_CALL;
    return SIP_STATE_RINGING;
}

static void receive_request(struct sip_session *s, struct sip_msg *rx, const struct sip_peer *src)
{
    enum sip_state state = s->state;
    switch (rx->method) {
    case SIP_METHOD_CANCEL:
        reply(s, rx, src, STATUS_OK, SIP_BODY_NONE);
        if (state == SIP_STATE_CALLING) {
            s->msg.method = SIP_METHOD_INVITE;  /* the stored dialog is the cancelled INVITE */
            reply(s, rx, src, STATUS_REQUEST_TERMINATED, SIP_BODY_NONE);
        }
        end_call(s, SIP_NOTICE_REMOTE_HANGUP);
        return;
    case SIP_METHOD_BYE:
        reply(s, rx, src, STATUS_OK, SIP_BODY_NONE);
        end_call(s, SIP_NOTICE_REMOTE_HANGUP);
        return;
    case SIP_METHOD_INFO:
        if (rx->body_type != SIP_BODY_RADIO) {
            sip_session_logf(s, "sip: unknown INFO body type %d", (int)rx->body_type);
        } else {
            if (sip_session_debug_level(s) != 0)
                sip_session_logf(s, "sip: radio info, %d bytes: '%s'", (int)strlen(rx->body), rx->body);
            if (s->hal.radio_data != NULL)
                s->hal.radio_data(s->hal.ctx, rx);
            else
                sip_session_logf(s, "sip: radio info ignored, no handler");
        }
        reply(s, rx, src, STATUS_OK, SIP_BODY_NONE);
        s->notice = SIP_NOTICE_RADIO_INFO;
        return;
    case SIP_METHOD_INVITE:
        s->state = receive_invite(s, rx, src, state);
        return;
    case SIP_METHOD_OPTIONS:
        reply(s, rx, src, STATUS_OK, SIP_BODY_SDP);
        return;
    default:
        return;
    }
}

/* ---- receive: responses ---- */

static void receive_response(struct sip_session *s, struct sip_msg *rx, const struct sip_peer *src)
{
    enum sip_state state = s->state;
    const uint16_t status = rx->status;

    if (status == STATUS_UNAUTHORIZED || status == STATUS_PROXY_AUTH) {
        if (state != SIP_STATE_REGISTERING && state != SIP_STATE_CALLING) {
            send_ack(s, rx, src);
            return;
        }
        if (s->auth_retries == 0) {
            s->state = SIP_STATE_IDLE;
            send_ack(s, rx, src);
            return;
        }
        --s->auth_retries;
        if (state == SIP_STATE_REGISTERING) {
            prepare(s, rx, SIP_METHOD_REGISTER, STATUS_UNAUTHORIZED, &rx->to, SIP_BODY_NONE);
            send_msg(s, src, rx);
            rx->status = 0;
            return;
        }
        s->msg = *rx;
        send_ack(s, rx, src);
        prepare(s, &s->msg, SIP_METHOD_INVITE, STATUS_PROXY_AUTH, &s->msg.to, SIP_BODY_SDP);
        send_msg(s, &s->peer, &s->msg);
        return;
    }

    if (status == STATUS_NOT_FOUND || status == STATUS_BUSY) {
        if (state == SIP_STATE_CALLING) {
            s->notice = SIP_NOTICE_CALL_REJECTED;
            s->state = SIP_STATE_IDLE;
        }
        send_ack(s, rx, src);
        return;
    }

    if (status == STATUS_RINGING) {
        if (state == SIP_STATE_CALLING) {
            s->notice = SIP_NOTICE_REMOTE_RINGING;
        }
        return;
    }

    if (status == STATUS_OK) {
        if (state == SIP_STATE_CALLING) {
            s->msg.to = rx->to;
            s->notice = SIP_NOTICE_CONNECTED;
            enable_rtp(s, src, rx->sdp.audio_port);
            if (s->hal.rtp_watch != NULL)
                s->hal.rtp_watch(s->hal.ctx, SIP_RTP_TIMEOUT_TICKS);
            s->state = SIP_STATE_IN_CALL;
        } else if (state == SIP_STATE_REGISTERING) {
            s->state = SIP_STATE_IDLE;
        }
    } else if (status >= 300) {
        if (state != SIP_STATE_IDLE) {
            s->notice = state == SIP_STATE_CALLING ? SIP_NOTICE_FAILED : SIP_NOTICE_REMOTE_HANGUP;
            s->hal.rtp_disable(s->hal.ctx);
            note_end(s, SIP_END_REMOTE);
            s->state = SIP_STATE_IDLE;
        }
        send_ack(s, rx, src);
        return;
    } else if (status < 200) {
        return;
    }
    if (rx->cseq_method == SIP_METHOD_INVITE) {
        send_ack(s, rx, src);
    }
}

void sip_session_reply_busy(struct sip_session *s, struct sip_msg *rx, const struct sip_peer *src)
{
    reply(s, rx, src, STATUS_BUSY, SIP_BODY_NONE);
}

void sip_session_reply_ok(struct sip_session *s, struct sip_msg *rx, const struct sip_peer *src)
{
    reply(s, rx, src, STATUS_OK, SIP_BODY_NONE);
}

void sip_session_reply_options(struct sip_session *s, struct sip_msg *rx, const struct sip_peer *src)
{
    reply(s, rx, src, STATUS_OK, SIP_BODY_SDP);
}

void sip_session_receive(struct sip_session *s, struct sip_msg *rx, const struct sip_peer *src)
{
    if (s->logged_tx_port != src->port)
        sip_session_logf(s, "sip: peer port now %d", (int)src->port);
    s->logged_tx_port = src->port;
    if (sip_session_debug_level(s) >= SIP_LOG_STATE)
        sip_session_logf(s, "sip: received a %s", rx->method != SIP_METHOD_RESPONSE ? "request" : "response");
    if (rx->method != SIP_METHOD_RESPONSE && sip_session_debug_level(s) > 2)
        sip_session_logf(s, "sip: request method %d", (int)rx->method);
    if (rx->method != SIP_METHOD_INVITE)
        take_peer(s, src);   /* an INVITE does this once its credentials are accepted */
    if (rx->method == SIP_METHOD_RESPONSE) {
        receive_response(s, rx, src);
    } else {
        receive_request(s, rx, src);
    }
}

/* ---- timers ---- */

bool sip_session_second_tick(struct sip_session *s)
{
    if (s->tx_timeout == 0 || --s->tx_timeout != 0)
        return false;
    /* Deviation from v2.95, which keeps the audio and with it a pressed PTT when the answer to a call is never confirmed. */
    if (s->state == SIP_STATE_IN_CALL)
        s->hal.rtp_disable(s->hal.ctx);
    note_end(s, SIP_END_SIP_TIMEOUT);
    s->state = SIP_STATE_ERROR;
    sip_session_logf(s, "sip: SIP timeout, state error");
    return true;
}

void sip_session_rtp_timeout(struct sip_session *s)
{
    const bool in_dialog = s->state >= SIP_STATE_CALLING && s->state <= SIP_STATE_RINGING;
    const bool in_call = s->state == SIP_STATE_IN_CALL;

    sip_session_logf(s, "sip: RTP timeout, state error");
    sip_session_command(s, SIP_CMD_HANGUP, NULL);
    if (in_call)
        s->last_end = SIP_END_AUDIO_TIMEOUT;   /* the hang-up above recorded SIP_END_LOCAL */
    if (!in_dialog)
        s->state = SIP_STATE_ERROR;
}

void sip_session_poll_tick(struct sip_session *s)
{
    if (s->register_ticks != 0 && --s->register_ticks == 0) {
        s->register_ticks = SIP_REGISTER_PERIOD_TICKS;
        if (s->state == SIP_STATE_IDLE || s->state == SIP_STATE_ERROR) {
            sip_session_command(s, SIP_CMD_REGISTER, NULL);
        }
    }
    if (s->state == SIP_STATE_IN_CALL) {
        if (s->keepalive_ticks == 0) {
            s->keepalive_ticks = SIP_KEEPALIVE_TICKS;
        } else if (--s->keepalive_ticks == 0) {
            s->hal.send_raw(s->hal.ctx, &s->peer, "\r\n\r\n");
            s->keepalive_ticks = SIP_KEEPALIVE_TICKS;
        }
    }
}
