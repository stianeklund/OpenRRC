/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/sip/sip_transport.h"
#include "../src/sip/sip_digest.h"
#include "test.h"
#include <stdio.h>

static int sent;
static int events;
static int radio_infos;
static int calls_off;
static bool nonce_ok = true;
static char learned_host[SIP_HOST_MAX + 1];
static uint8_t peer_seen[4];
static struct sip_msg last;
static void f_send(void *c, const struct sip_peer *to, const struct sip_msg *m)
{ (void)c; (void)to; ++sent; last = *m; }
static void f_raw(void *c, const struct sip_peer *to, const char *t) { (void)c; (void)to; (void)t; }
static bool f_res(void *c, const char *h, uint8_t ip[4]) { (void)c; (void)h; (void)ip; return true; }
static void f_on(void *c, const uint8_t *ip, uint16_t p, uint16_t l) { (void)c; (void)ip; (void)p; (void)l; }
static void f_off(void *c) { (void)c; ++calls_off; }
static void f_info(void *c, const struct sip_msg *m) { (void)c; (void)m; ++radio_infos; }
static void f_peer(void *c, const uint8_t ip[4]) { (void)c; memcpy(peer_seen, ip, 4); }
static void f_host(void *c, const char *h) { (void)c; strcpy(learned_host, h); }
static bool f_nonce(void *c, const char *n, const uint8_t ip[4]) { (void)c; (void)n; (void)ip; return nonce_ok; }
static void f_event(void *c, enum sip_parse_event e, int v, int x) { (void)c; (void)e; (void)v; (void)x; ++events; }
static const struct sip_parse_hooks HOOKS = {.on_event = f_event};

static struct sip_session s;
static const struct sip_peer CALLER = {.ip = {10, 0, 0, 2}, .port = 13000};
static const struct sip_peer STRANGER = {.ip = {10, 0, 0, 9}, .port = 6000};

static void setup_role(bool control_panel, const char *password)
{
    sent = events = radio_infos = calls_off = 0;
    nonce_ok = true;
    learned_host[0] = '\0';
    memset(peer_seen, 0, sizeof peer_seen);
    struct sip_session_hal hal = {NULL, f_send, f_raw, f_res, f_on, f_off, f_info, NULL, NULL, f_peer, f_host, NULL, NULL, f_nonce};
    struct sip_session_config cfg = {.id = {.user = "1258", .own_host = "", .ip = {10, 0, 0, 1},
                                            .sip_port = 13000, .peer_sip_port = 13000, .control_panel = control_panel},
                                     .digest_password = password,
                                     .local_audio_port = 13001};
    sip_session_init(&s, &hal, &cfg);
}

static void setup(void) { setup_role(false, NULL); }

/* One message with the given start line, Call-ID and extra header lines. */
static bool deliver(const char *start, const char *call_id, const char *extra, const struct sip_peer *from)
{
    char text[640];

    (void)snprintf(text, sizeof text, "%s\nVia: SIP/2.0/UDP a.example:13000;branch=z9hG4bK-9\nFrom: <sip:peer@b.example>;tag=1\n"
                   "To: <sip:1258@c.example>\nCall-ID: %s\nCSeq: 7 INVITE\n%sContent-Length: 0\n\n", start, call_id, extra);
    return sip_transport_receive(&s, text, strlen(text), from, &HOOKS);
}

static void panel_in_call(void)
{
    setup_role(true, NULL);
    sip_session_command(&s, SIP_CMD_CALL, "radio@10.0.0.2");
    s.peer = CALLER;   /* what the resolver of the real unit fills in */
    CHECK(deliver("SIP/2.0 200 OK", s.call_id, "", &CALLER));
    CHECK_EQ_INT(SIP_STATE_IN_CALL, s.state);
    events = sent = calls_off = 0;
}

static const char INVITE[] =
    "INVITE sip:1258@10.0.0.1 SIP/2.0\nVia: SIP/2.0/UDP 10.0.0.2:13000;branch=z9hG4bK-1\n"
    "From: \"1258\"<sip:peer@10.0.0.2>;tag=1\nTo: <sip:1258@10.0.0.1>\nCall-ID: c1\nCSeq: 1 INVITE\n"
    "User-Agent: RRC1258-aabbccddeeff Mode=16\nContent-Length: 0\n\n";
static const char BYE_OTHER[] =
    "BYE sip:1258@10.0.0.1 SIP/2.0\nVia: SIP/2.0/UDP 10.0.0.2:13000;branch=z9hG4bK-2\n"
    "From: \"1258\"<sip:peer@10.0.0.2>;tag=1\nTo: <sip:1258@10.0.0.1>\nCall-ID: other\nCSeq: 2 BYE\n"
    "Content-Length: 0\n\n";

static void oversize_dropped(void)
{
    setup();
    CHECK(!sip_transport_receive(&s, INVITE, SIP_RX_MAX + 1, &CALLER, NULL));
    CHECK_EQ_INT(0, sent);
}

static void invite_saves_call_id_and_rings(void)
{
    setup();
    CHECK(sip_transport_receive(&s, INVITE, strlen(INVITE), &CALLER, NULL));
    CHECK_EQ_INT(SIP_STATE_RINGING, s.state);
    CHECK_EQ_STR("c1", s.call_id);
}

static void foreign_messages_ignored_in_call(void)
{
    setup();
    sip_transport_receive(&s, INVITE, strlen(INVITE), &CALLER, NULL);
    sip_session_command(&s, SIP_CMD_ANSWER, NULL);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, s.state);
    int before = sent;
    CHECK(!sip_transport_receive(&s, BYE_OTHER, strlen(BYE_OTHER), &CALLER, NULL));
    CHECK_EQ_INT(SIP_STATE_IN_CALL, s.state);
    CHECK_EQ_INT(before, sent);

    struct sip_peer stranger = {.ip = {10, 0, 0, 9}, .port = 1};
    CHECK(!sip_transport_receive(&s, INVITE, strlen(INVITE), &stranger, NULL));
    CHECK_EQ_INT(486, last.status);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, s.state);
}

/* Nothing a third party sends may touch the call of a control panel. */
static void stranger_cannot_touch_a_panel_call(void)
{
    static const char *const starts[] = {"BYE sip:x SIP/2.0", "CANCEL sip:x SIP/2.0", "INFO sip:x SIP/2.0", "ACK sip:x SIP/2.0",
                                         "OPTIONS sip:x SIP/2.0", "INVITE sip:x SIP/2.0", "SIP/2.0 481 Gone", "SIP/2.0 200 OK"};

    panel_in_call();
    s.tx_timeout = 3;
    for (unsigned i = 0; i < sizeof starts / sizeof starts[0]; ++i) {
        CHECK(!deliver(starts[i], s.call_id, "User-Agent: Microbit 1274\nContent-Type: application/radio\n", &STRANGER));
        CHECK_EQ_INT(SIP_STATE_IN_CALL, s.state);
    }
    CHECK_EQ_INT(0, events);
    CHECK_EQ_INT(0, radio_infos);
    CHECK_EQ_INT(0, calls_off);
    CHECK_EQ_INT(3, s.tx_timeout);
    CHECK_EQ_INT(13000, s.peer.port);
    CHECK(memcmp(peer_seen, CALLER.ip, 4) == 0);
}

/* The peer itself is heard, also from another port, but only with the Call-ID of the call. */
static void peer_messages_need_the_call_id(void)
{
    const struct sip_peer moved = {.ip = {10, 0, 0, 2}, .port = 40000};

    panel_in_call();
    CHECK(!deliver("BYE sip:x SIP/2.0", "older-call", "", &CALLER));
    CHECK(deliver("INFO sip:x SIP/2.0", s.call_id, "Content-Type: application/radio\n", &moved));
    CHECK_EQ_INT(1, radio_infos);
    CHECK_EQ_INT(40000, s.peer.port);
    CHECK(deliver("BYE sip:x SIP/2.0", s.call_id, "", &moved));
    CHECK_EQ_INT(SIP_STATE_IDLE, s.state);
    /* the call is over: radio commands do nothing, and a repeated BYE is still answered */
    CHECK(!deliver("INFO sip:x SIP/2.0", s.call_id, "Content-Type: application/radio\n", &moved));
    CHECK_EQ_INT(1, radio_infos);
    CHECK(deliver("BYE sip:x SIP/2.0", s.call_id, "", &moved));
    CHECK_EQ_INT(200, last.status);
}

/* A unit that restarted during a call answers the BYE of the other end, without a state change. */
static void bye_without_a_call_is_answered(void)
{
    setup();
    s.state = SIP_STATE_ERROR;
    CHECK(!deliver("BYE sip:x SIP/2.0", "gone", "", &STRANGER));
    CHECK_EQ_INT(1, sent);
    CHECK_EQ_INT(200, last.status);
    CHECK_EQ_INT(SIP_STATE_ERROR, s.state);
}

/* While the phone rings, a second caller neither replaces the Call-ID nor cancels the call; the caller can. */
static void ringing_call_is_protected(void)
{
    setup();
    CHECK(sip_transport_receive(&s, INVITE, strlen(INVITE), &CALLER, NULL));
    CHECK(!deliver("INVITE sip:x SIP/2.0", "c2", "User-Agent: other\n", &STRANGER));
    CHECK_EQ_INT(486, last.status);
    CHECK_EQ_STR("c1", s.call_id);
    CHECK(!deliver("CANCEL sip:x SIP/2.0", "c1", "", &STRANGER));
    CHECK_EQ_INT(SIP_STATE_RINGING, s.state);
    CHECK_EQ_INT(0, events);
    CHECK(deliver("CANCEL sip:x SIP/2.0", "c1", "", &CALLER));
    CHECK_EQ_INT(SIP_STATE_IDLE, s.state);
}

static void add_auth(char *out, size_t cap, const char *password)
{
    char response[MD5_HEX_LEN + 1];

    sip_digest_response(response, "INVITE", "r", "n", "sip:x", "u", password);
    (void)snprintf(out, cap, "Authorization: Digest username=\"u\",realm=\"r\",nonce=\"n\",uri=\"sip:x\",response=\"%s\"\n"
                   "User-Agent: RRC1258-aabbccddeeff\n", response);
}

/* A refused INVITE leaves no trace: no audio settings, no extern host, no peer. A right password with a nonce that is
 * not ours gets a new challenge. */
static void refused_invite_changes_nothing(void)
{
    char auth[320];

    setup_role(false, "secret");
    CHECK(deliver("INVITE sip:x SIP/2.0", "c5", "User-Agent: Microbit 1274\n", &STRANGER));
    CHECK_EQ_INT(401, last.status);
    add_auth(auth, sizeof auth, "wrong");
    CHECK(deliver("INVITE sip:x SIP/2.0", "c5", auth, &STRANGER));
    CHECK_EQ_INT(403, last.status);
    add_auth(auth, sizeof auth, "secret");
    nonce_ok = false;
    CHECK(deliver("INVITE sip:x SIP/2.0", "c5", auth, &STRANGER));
    CHECK_EQ_INT(401, last.status);
    CHECK_EQ_INT(0, events);
    CHECK_EQ_STR("", learned_host);
    CHECK_EQ_STR("", s.call_id);
    CHECK_EQ_INT(0, peer_seen[0]);
    CHECK_EQ_INT(SIP_STATE_IDLE, s.state);

    nonce_ok = true;
    CHECK(deliver("INVITE sip:x SIP/2.0", "c5", auth, &CALLER));
    CHECK_EQ_INT(180, last.status);
    CHECK(events > 0);
    CHECK_EQ_STR("c.example", learned_host);
    CHECK(memcmp(peer_seen, CALLER.ip, 4) == 0);

    /* The same unit calling again without credentials is challenged; the call it had goes on until it has shown them. */
    sip_session_command(&s, SIP_CMD_ANSWER, NULL);
    CHECK(deliver("INVITE sip:x SIP/2.0", "c6", "User-Agent: RRC1258-aabbccddeeff\n", &CALLER));
    CHECK_EQ_INT(401, last.status);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, s.state);
    CHECK_EQ_STR("c5", s.call_id);
    CHECK(deliver("INVITE sip:x SIP/2.0", "c6", auth, &CALLER));
    CHECK_EQ_INT(SIP_STATE_RINGING, s.state);
    CHECK_EQ_STR("c6", s.call_id);
}

int main(void)
{
    RUN(stranger_cannot_touch_a_panel_call);
    RUN(peer_messages_need_the_call_id);
    RUN(bye_without_a_call_is_answered);
    RUN(ringing_call_is_protected);
    RUN(refused_invite_changes_nothing);
    RUN(oversize_dropped);
    RUN(invite_saves_call_id_and_rings);
    RUN(foreign_messages_ignored_in_call);
    return test_report("sip_transport");
}
