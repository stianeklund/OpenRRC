/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/sip/sip_transport.h"
#include "test.h"

static int sent;
static struct sip_msg last;
static void f_send(void *c, const struct sip_peer *to, const struct sip_msg *m)
{ (void)c; (void)to; ++sent; last = *m; }
static void f_raw(void *c, const struct sip_peer *to, const char *t) { (void)c; (void)to; (void)t; }
static bool f_res(void *c, const char *h, uint8_t ip[4]) { (void)c; (void)h; (void)ip; return true; }
static void f_on(void *c, const uint8_t *ip, uint16_t p, uint16_t l) { (void)c; (void)ip; (void)p; (void)l; }
static void f_off(void *c) { (void)c; }

static struct sip_session s;
static const struct sip_peer CALLER = {.ip = {10, 0, 0, 2}, .port = 13000};

static void setup(void)
{
    sent = 0;
    struct sip_session_hal hal = {NULL, f_send, f_raw, f_res, f_on, f_off, NULL, NULL, NULL, NULL, NULL, NULL, NULL};
    struct sip_session_config cfg = {.id = {.user = "1258", .own_host = "", .ip = {10, 0, 0, 1},
                                            .sip_port = 13000, .peer_sip_port = 13000},
                                     .local_audio_port = 13001};
    sip_session_init(&s, &hal, &cfg);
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

int main(void)
{
    RUN(oversize_dropped);
    RUN(invite_saves_call_id_and_rings);
    RUN(foreign_messages_ignored_in_call);
    return test_report("sip_transport");
}
