/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/sip/sip_session.h"
#include "test.h"

struct fake {
    int sent;
    struct sip_msg last;
    struct sip_peer last_to;
    int raw_sent;
    int rtp_on, rtp_off;
    uint16_t rtp_port;
    int radio;
    bool resolvable;
    int watch;
    uint8_t watch_seconds;
    int settles;
    int rtp_off_at_settle;
    char log[512];
};

static void f_send(void *c, const struct sip_peer *to, const struct sip_msg *m)
{
    struct fake *f = c;
    ++f->sent;
    f->last = *m;
    f->last_to = *to;
}
static void f_raw(void *c, const struct sip_peer *to, const char *t)
{
    (void)to;
    (void)t;
    ++((struct fake *)c)->raw_sent;
}
static bool f_resolve(void *c, const char *h, uint8_t ip[4])
{
    (void)h;
    struct fake *f = c;
    ip[0] = 10; ip[1] = 0; ip[2] = 0; ip[3] = 2;
    return f->resolvable;
}
static void f_rtp_on(void *c, const uint8_t ip[4], uint16_t port, uint16_t local)
{
    (void)ip; (void)local;
    struct fake *f = c;
    ++f->rtp_on;
    f->rtp_port = port;
}
static void f_rtp_off(void *c) { ++((struct fake *)c)->rtp_off; }
static void f_radio(void *c, const struct sip_msg *m) { (void)m; ++((struct fake *)c)->radio; }
static void f_log(void *c, uint8_t tag, const char *line)
{
    (void)tag;
    struct fake *f = c;
    strncat(f->log, line, sizeof f->log - strlen(f->log) - 2);
    strcat(f->log, "|");
}
static void f_settle(void *c)
{
    struct fake *f = c;
    ++f->settles;
    f->rtp_off_at_settle = f->rtp_off;
}
static void f_watch(void *c, uint8_t seconds)
{
    struct fake *f = c;
    ++f->watch;
    f->watch_seconds = seconds;
}

static const struct sip_peer PEER = {.ip = {10, 0, 0, 2}, .port = 13000};

static void setup(struct sip_session *s, struct fake *f, bool control_panel, const char *pw)
{
    memset(f, 0, sizeof *f);
    f->resolvable = true;
    struct sip_session_hal hal = {f, f_send, f_raw, f_resolve, f_rtp_on, f_rtp_off, f_radio, NULL, f_log, NULL, NULL, f_watch, f_settle, NULL};
    struct sip_session_config cfg = {
        .id = {.user = "1258", .own_host = "", .ip = {10, 0, 0, 1}, .sip_port = 13000,
               .peer_sip_port = 13000, .control_panel = control_panel},
        .digest_password = pw, .local_audio_port = 13001,
    };
    sip_session_init(s, &hal, &cfg);
}

static struct sip_msg request(enum sip_method m)
{
    struct sip_msg r = {0};
    r.method = m;
    strcpy(r.from.uri.user, "peer");
    strcpy(r.from.uri.host, "10.0.0.2");
    strcpy(r.to.uri.user, "1258");
    strcpy(r.user_agent, "RRC1258-aa");
    strcpy(r.call_id, "abc");
    r.cseq = 1;
    r.cseq_method = m;
    return r;
}

static void outgoing_call_flow(void)
{
    struct sip_session s;
    struct fake f;
    setup(&s, &f, true, NULL);
    sip_session_command(&s, SIP_CMD_CALL, "radio@10.0.0.2");
    CHECK_EQ_INT(SIP_STATE_CALLING, s.state);
    CHECK_EQ_INT(SIP_METHOD_INVITE, f.last.method);
    CHECK_EQ_STR("radio", f.last.request_uri.user);

    struct sip_msg r = request(SIP_METHOD_RESPONSE);
    r.status = 180;
    sip_session_receive(&s, &r, &PEER);
    CHECK_EQ_INT(SIP_NOTICE_REMOTE_RINGING, sip_session_take_notice(&s));
    CHECK_EQ_INT(SIP_NOTICE_NONE, sip_session_take_notice(&s));

    r = request(SIP_METHOD_RESPONSE);
    r.status = 200;
    r.cseq_method = SIP_METHOD_INVITE;
    r.sdp.audio_port = 14000;
    int before = f.sent;
    sip_session_receive(&s, &r, &PEER);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, s.state);
    CHECK_EQ_INT(SIP_NOTICE_CONNECTED, sip_session_take_notice(&s));
    CHECK_EQ_INT(14000, f.rtp_port);
    CHECK_EQ_INT(before + 1, f.sent);
    CHECK_EQ_INT(SIP_METHOD_ACK, f.last.method);
    /* The 200 OK arms the shared RTP watchdog with 30 s; RTP frames reload it (rtp.c). */
    CHECK_EQ_INT(1, f.watch);
    CHECK_EQ_INT(SIP_RTP_TIMEOUT_TICKS, f.watch_seconds);

    sip_session_command(&s, SIP_CMD_HANGUP, NULL);
    CHECK_EQ_INT(SIP_METHOD_BYE, f.last.method);
    CHECK_EQ_INT(SIP_STATE_IDLE, s.state);
    CHECK_EQ_INT(1, f.rtp_off);
    CHECK_EQ_INT(SIP_END_LOCAL, s.last_end);
}

/* An established call, answered on this radio unit. */
static void answered_call(struct sip_session *s, struct fake *f)
{
    setup(s, f, false, NULL);
    struct sip_msg inv = request(SIP_METHOD_INVITE);
    sip_session_receive(s, &inv, &PEER);
    sip_session_command(s, SIP_CMD_ANSWER, NULL);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, s->state);
    CHECK_EQ_INT(SIP_END_UNKNOWN, s->last_end);
}

/* last_end names why an established call ended; calls that never connected leave it alone. */
static void end_cause_of_each_call_end(void)
{
    struct sip_session s;
    struct fake f;

    answered_call(&s, &f);
    struct sip_msg bye = request(SIP_METHOD_BYE);
    sip_session_receive(&s, &bye, &PEER);
    CHECK_EQ_INT(SIP_END_REMOTE, s.last_end);

    answered_call(&s, &f);
    struct sip_msg cancel = request(SIP_METHOD_CANCEL);
    sip_session_receive(&s, &cancel, &PEER);
    CHECK_EQ_INT(SIP_END_REMOTE, s.last_end);

    answered_call(&s, &f);
    struct sip_msg error = request(SIP_METHOD_RESPONSE);
    error.status = 481;
    sip_session_receive(&s, &error, &PEER);
    CHECK_EQ_INT(SIP_STATE_IDLE, s.state);
    CHECK_EQ_INT(SIP_END_REMOTE, s.last_end);

    answered_call(&s, &f);
    struct sip_msg again = request(SIP_METHOD_INVITE);
    sip_session_receive(&s, &again, &PEER);
    CHECK_EQ_INT(SIP_END_PEER_RESTART, s.last_end);

    answered_call(&s, &f);   /* the answer arms the 5 s SIP timeout; no reply to it ends the call */
    for (int i = 0; i < SIP_TX_TIMEOUT_TICKS; ++i)
        (void)sip_session_second_tick(&s);
    CHECK_EQ_INT(SIP_STATE_ERROR, s.state);
    CHECK_EQ_INT(SIP_END_SIP_TIMEOUT, s.last_end);
    CHECK_EQ_INT(1, f.rtp_off);

    answered_call(&s, &f);
    sip_session_rtp_timeout(&s);
    CHECK_EQ_INT(SIP_STATE_IDLE, s.state);
    CHECK_EQ_INT(SIP_END_AUDIO_TIMEOUT, s.last_end);   /* not the LOCAL of the hang-up it sends */

    /* A call that never connected keeps the cause of the last real call. */
    sip_session_command(&s, SIP_CMD_CALL, "radio@10.0.0.2");
    for (int i = 0; i < SIP_TX_TIMEOUT_TICKS; ++i)
        (void)sip_session_second_tick(&s);
    sip_session_rtp_timeout(&s);
    CHECK_EQ_INT(SIP_END_AUDIO_TIMEOUT, s.last_end);
}

static void unresolvable_call_fails(void)
{
    struct sip_session s;
    struct fake f;
    setup(&s, &f, true, NULL);
    f.resolvable = false;
    sip_session_command(&s, SIP_CMD_CALL, "nobody");
    CHECK_EQ_INT(SIP_STATE_ERROR, s.state);
    CHECK_EQ_INT(SIP_NOTICE_FAILED, sip_session_take_notice(&s));
    CHECK_EQ_INT(0, f.sent);
}

static void incoming_call_flow(void)
{
    struct sip_session s;
    struct fake f;
    setup(&s, &f, false, NULL);
    struct sip_msg inv = request(SIP_METHOD_INVITE);
    sip_session_receive(&s, &inv, &PEER);
    CHECK_EQ_INT(SIP_STATE_RINGING, s.state);
    CHECK_EQ_INT(180, f.last.status);
    CHECK_EQ_INT(SIP_NOTICE_INCOMING_CALL, sip_session_take_notice(&s));

    struct sip_msg second = request(SIP_METHOD_INVITE);
    strcpy(second.user_agent, "other");
    struct sip_peer other = {.ip = {10, 0, 0, 9}, .port = 5};
    sip_session_receive(&s, &second, &other);
    CHECK_EQ_INT(486, f.last.status);
    CHECK_EQ_INT(SIP_STATE_RINGING, s.state);

    sip_session_command(&s, SIP_CMD_ANSWER, NULL);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, s.state);
    CHECK_EQ_INT(200, f.last.status);
    CHECK_EQ_INT(1, f.rtp_on);

    struct sip_msg info = request(SIP_METHOD_INFO);
    info.body_type = SIP_BODY_RADIO;
    sip_session_receive(&s, &info, &PEER);
    CHECK_EQ_INT(1, f.radio);
    CHECK_EQ_INT(SIP_NOTICE_RADIO_INFO, sip_session_take_notice(&s));
    CHECK_EQ_INT(SIP_STATE_IN_CALL, s.state);

    struct sip_msg bye = request(SIP_METHOD_BYE);
    sip_session_receive(&s, &bye, &PEER);
    CHECK_EQ_INT(SIP_STATE_IDLE, s.state);
    CHECK_EQ_INT(SIP_NOTICE_REMOTE_HANGUP, sip_session_take_notice(&s));
}

/* An INVITE from the caller of the call in progress (same IP and User-Agent) drops the call, disables
 * RTP and then waits for the radio to settle before it is handled as a new call. */
static void same_caller_reinvite_waits_for_the_radio(void)
{
    struct sip_session s;
    struct fake f;
    setup(&s, &f, false, NULL);
    struct sip_msg inv = request(SIP_METHOD_INVITE);
    sip_session_receive(&s, &inv, &PEER);
    sip_session_command(&s, SIP_CMD_ANSWER, NULL);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, s.state);
    CHECK_EQ_INT(0, f.settles);

    struct sip_msg again = request(SIP_METHOD_INVITE);
    sip_session_receive(&s, &again, &PEER);
    CHECK_EQ_INT(1, f.settles);
    CHECK_EQ_INT(1, f.rtp_off_at_settle);
    CHECK_EQ_INT(SIP_STATE_RINGING, s.state);
    CHECK_EQ_INT(180, f.last.status);
}

static void inbound_auth_is_enforced(void)
{
    struct sip_session s;
    struct fake f;
    setup(&s, &f, false, "secret");
    struct sip_msg inv = request(SIP_METHOD_INVITE);
    sip_session_receive(&s, &inv, &PEER);
    CHECK_EQ_INT(401, f.last.status);
    CHECK_EQ_INT(SIP_STATE_IDLE, s.state);

    inv = request(SIP_METHOD_INVITE);
    strcpy(inv.auth.response, "00000000000000000000000000000000");
    sip_session_receive(&s, &inv, &PEER);
    CHECK_EQ_INT(403, f.last.status);
}

static void timeouts(void)
{
    struct sip_session s;
    struct fake f;
    setup(&s, &f, true, NULL);
    sip_session_command(&s, SIP_CMD_CALL, "radio@10.0.0.2");
    (void)sip_session_take_notice(&s);
    int expired = 0;
    for (int i = 0; i < SIP_TX_TIMEOUT_TICKS; ++i) {
        expired += sip_session_second_tick(&s) ? 1 : 0;
    }
    /* State 6, "sip: SIP timeout, state error", the failure tone played directly (no notice). */
    CHECK_EQ_INT(1, expired);
    CHECK_EQ_INT(SIP_STATE_ERROR, s.state);
    CHECK_EQ_INT(SIP_NOTICE_NONE, sip_session_take_notice(&s));
    CHECK_EQ_STR("sip: SIP timeout, state error|", f.log);
    CHECK(!sip_session_second_tick(&s));
}

/* The RTP watchdog ran out. In states 1..3 the hang-up decides the state, otherwise state 6. */
static void rtp_timeout_in_call_hangs_up(void)
{
    struct sip_session s;
    struct fake f;
    setup(&s, &f, true, NULL);
    sip_session_command(&s, SIP_CMD_CALL, "radio@10.0.0.2");
    struct sip_msg r = request(SIP_METHOD_RESPONSE);
    r.status = 200;
    r.cseq_method = SIP_METHOD_INVITE;
    sip_session_receive(&s, &r, &PEER);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, s.state);
    f.log[0] = '\0';

    sip_session_rtp_timeout(&s);
    CHECK_EQ_STR("sip: RTP timeout, state error|", f.log);
    CHECK_EQ_INT(SIP_METHOD_BYE, f.last.method);
    CHECK_EQ_INT(SIP_STATE_IDLE, s.state);
    CHECK_EQ_INT(1, f.rtp_off);
}

static void rtp_timeout_outside_a_dialog_sets_error(void)
{
    struct sip_session s;
    struct fake f;
    setup(&s, &f, true, NULL);
    int sent = f.sent;
    sip_session_rtp_timeout(&s);
    CHECK_EQ_INT(sent, f.sent);
    CHECK_EQ_INT(SIP_STATE_ERROR, s.state);
}

/* Without the watchdog hook the session never times a call out by itself: the counter lives in rtp. */
static void session_has_no_private_rtp_counter(void)
{
    struct sip_session s;
    struct fake f;
    setup(&s, &f, true, NULL);
    sip_session_command(&s, SIP_CMD_CALL, "radio@10.0.0.2");
    struct sip_msg r = request(SIP_METHOD_RESPONSE);
    r.status = 200;
    r.cseq_method = SIP_METHOD_INVITE;
    sip_session_receive(&s, &r, &PEER);
    for (int i = 0; i < 2 * SIP_RTP_TIMEOUT_TICKS; ++i) {
        (void)sip_session_second_tick(&s);
    }
    CHECK_EQ_INT(SIP_STATE_IN_CALL, s.state);
}

static void register_poll_and_keepalive(void)
{
    struct sip_session s;
    struct fake f;
    setup(&s, &f, true, NULL);
    s.cfg.id.own_host = "reg.example";
    for (int i = 0; i < SIP_REGISTER_FIRST_TICKS; ++i) {
        sip_session_poll_tick(&s);
    }
    CHECK_EQ_INT(SIP_STATE_REGISTERING, s.state);
    CHECK_EQ_INT(SIP_METHOD_REGISTER, f.last.method);

    struct sip_msg ok = request(SIP_METHOD_RESPONSE);
    ok.status = 200;
    sip_session_receive(&s, &ok, &PEER);
    CHECK_EQ_INT(SIP_STATE_IDLE, s.state);

    s.state = SIP_STATE_IN_CALL;
    for (int i = 0; i < SIP_KEEPALIVE_TICKS + 1; ++i) {
        sip_session_poll_tick(&s);
    }
    CHECK_EQ_INT(1, f.raw_sent);
}

static void radio_invite_learns_to_host_and_peer_ip(void)
{
    struct sip_session s;
    struct fake f;
    setup(&s, &f, false, NULL);

    struct sip_msg inv = request(SIP_METHOD_INVITE);
    strcpy(inv.from.uri.host, "from.example");
    strcpy(inv.to.uri.host, "to.example");
    strcpy(inv.user_agent, "RRC1258-112233445566");
    sip_session_receive(&s, &inv, &PEER);
    CHECK_EQ_STR("to.example", s.peer_host_name);

    setup(&s, &f, false, NULL);
    s.cfg.lock_peer_host = true;
    inv = request(SIP_METHOD_INVITE);
    strcpy(inv.from.uri.host, "from.example");
    strcpy(inv.to.uri.host, "to.example");
    sip_session_receive(&s, &inv, &PEER);
    CHECK_EQ_STR("", s.peer_host_name);
}

int main(void)
{
    outgoing_call_flow();
    unresolvable_call_fails();
    incoming_call_flow();
    inbound_auth_is_enforced();
    same_caller_reinvite_waits_for_the_radio();
    timeouts();
    rtp_timeout_in_call_hangs_up();
    rtp_timeout_outside_a_dialog_sets_error();
    end_cause_of_each_call_end();
    session_has_no_private_rtp_counter();
    register_poll_and_keepalive();
    radio_invite_learns_to_host_and_peer_ip();
    return test_report("sip_session");
}
