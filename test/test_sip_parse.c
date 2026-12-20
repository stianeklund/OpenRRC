/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/sip/sip_build.h"
#include "../src/sip/sip_parse.h"
#include "../src/sip/sip_prepare.h"
#include "test.h"

struct recorded {
    enum sip_parse_event event;
    int value;
    int extra;
};

struct recorder {
    struct recorded ev[32];
    size_t count;
};

static void record(void *ctx, enum sip_parse_event event, int value, int extra)
{
    struct recorder *r = ctx;
    if (r->count < 32) {
        r->ev[r->count++] = (struct recorded){event, value, extra};
    }
}

static const char PC_INVITE[] =
    "INVITE sip:radio@10.0.0.2 SIP/2.0\r\n"
    "Via: SIP/2.0/UDP 10.0.0.9:13000;branch=z9hG4bK-77\r\n"
    "From: \"pc\" <sip:pc@10.0.0.9>;tag=abc\r\n"
    "To: <sip:radio@10.0.0.2>\r\n"
    "Call-ID: 99@10.0.0.9\r\n"
    "CSeq: 12 INVITE\r\n"
    "Contact: <sip:pc@10.0.0.9:13000>\r\n"
    "User-Agent: Microbit-1274 Mode=16\r\n"
    "Content-Type: application/sdp\r\n"
    "Content-Length: 134\r\n"
    "\r\n"
    "v=0\r\n"
    "o=- 0 0 IN IP4 10.0.0.9\r\n"
    "s=PC session\r\n"
    "c=IN IP4 10.0.0.9\r\n"
    "m=audio 13001 RTP/AVP 8\r\n"
    "m=data 13002 UDP\r\n"
    "a=ptime:40\r\n"
    "a=jittersize:5\r\n";

static void parses_crlf_invite(void)
{
    struct sip_msg m;
    struct recorder r = {0};
    struct sip_parse_hooks hooks = {.on_event = record, .event_ctx = &r};
    CHECK_EQ_INT(0, sip_parse(&m, PC_INVITE, &hooks));
    CHECK_EQ_INT(SIP_METHOD_INVITE, m.method);
    CHECK_EQ_STR("10.0.0.9", m.via.host);
    CHECK_EQ_INT(13000, m.via.port);
    CHECK_EQ_STR("branch=z9hG4bK-77", m.via.param);
    CHECK_EQ_STR("\"pc\"", m.from.display);
    CHECK_EQ_STR("tag=abc", m.from.uri.param);
    CHECK_EQ_STR("radio", m.to.uri.user);
    CHECK_EQ_STR("99@10.0.0.9", m.call_id);
    CHECK_EQ_INT(12, m.cseq);
    CHECK_EQ_INT(SIP_METHOD_INVITE, m.cseq_method);
    CHECK_EQ_INT(13000, m.contact.uri.port);
    CHECK_EQ_STR("Microbit-1274", m.user_agent);
    CHECK_EQ_INT(SIP_BODY_SDP, m.body_type);
    CHECK_EQ_STR("10.0.0.9", m.sdp.conn_addr);
    CHECK_EQ_STR("PC session", m.sdp.session);
    CHECK_EQ_INT(13001, m.sdp.audio_port);
    CHECK_EQ_INT(13002, m.sdp.data_port);
    CHECK(strncmp(m.body, "v=0\r\no=- 0 0", 12) == 0);   /* CRLF: body intact */
    CHECK_EQ_INT(134, strlen(m.body));

    CHECK_EQ_INT(5, r.count);
    CHECK_EQ_INT(SIP_EVENT_INVITE, r.ev[0].event);
    CHECK_EQ_INT(SIP_EVENT_USER_AGENT, r.ev[1].event);
    CHECK_EQ_INT(1, r.ev[1].value);
    CHECK_EQ_INT(16, r.ev[1].extra);
    CHECK_EQ_INT(SIP_EVENT_DATA_PORT, r.ev[2].event);
    CHECK_EQ_INT(13002, r.ev[2].value);
    CHECK_EQ_INT(SIP_EVENT_PTIME, r.ev[3].event);
    CHECK_EQ_INT(40, r.ev[3].value);
    CHECK_EQ_INT(SIP_EVENT_JITTER_SIZE, r.ev[4].event);
    CHECK_EQ_INT(5, r.ev[4].value);
}

static void request_uri_is_not_parsed(void)
{
    /* The start line only sets the method; request_uri stays empty. */
    struct sip_msg m;
    sip_parse(&m, "BYE sip:radio@10.0.0.2 SIP/2.0\n", NULL);
    CHECK_EQ_INT(SIP_METHOD_BYE, m.method);
    CHECK_EQ_STR("", m.request_uri.host);
}

static void response_status_and_challenge(void)
{
    struct sip_msg m;
    const char *text = "SIP/2.0 407 Proxy authentication required\n"
                       "Proxy-Authenticate: Digest realm=\"10.0.0.2\", nonce=\"\"\n"
                       "CSeq: 3 INVITE\n";
    CHECK_EQ_INT(407, sip_parse(&m, text, NULL));
    CHECK_EQ_INT(SIP_METHOD_RESPONSE, m.method);
    CHECK_EQ_STR("10.0.0.2", m.auth.realm);
    CHECK_EQ_STR("", m.auth.nonce);
}

static void authorization_params_and_caps(void)
{
    struct sip_msg m;
    const char *text =
        "REGISTER sip:10.0.0.2 SIP/2.0\n"
        "Authorization: Digest algorithm=MD5, realm=\"Remote Rig\", nonce=\"n1\", "
        "username=\"u\", uri=\"sip:10.0.0.2\", response=\"0123456789abcdef0123456789abcdefXX\"\n";
    sip_parse(&m, text, NULL);
    CHECK_EQ_STR("Remote", m.auth.realm);           /* quoted value split at the space */
    CHECK_EQ_STR("n1", m.auth.nonce);
    CHECK_EQ_STR("u", m.auth.username);
    CHECK_EQ_STR("sip:10.0.0.2", m.auth.uri);
    CHECK_EQ_INT(SIP_AUTH_RESPONSE_MAX, strlen(m.auth.response));
}

static void lf_framing_drops_two_body_chars(void)
{
    struct sip_msg m;
    const char *text = "INFO sip:radio@10.0.0.2 SIP/2.0\n"
                       "Content-Type: application/radio\n"
                       "Content-Length: 6\n\n"
                       "ABCDEF";
    sip_parse(&m, text, NULL);
    CHECK_EQ_INT(SIP_BODY_RADIO, m.body_type);
    CHECK_EQ_STR("CDEF", m.body);
}

static void content_length_past_end_is_ignored(void)
{
    struct sip_msg m;
    sip_parse(&m, "SIP/2.0 200 OK\nContent-Length: 0\n", NULL);
    CHECK_EQ_STR("", m.body);
    sip_parse(&m, "SIP/2.0 200 OK\nContent-Length: 999\n\nxyz", NULL);
    CHECK_EQ_STR("z", m.body);
}

static void user_agent_variants(void)
{
    struct sip_msg m;
    struct recorder r = {0};
    struct sip_parse_hooks hooks = {.on_event = record, .event_ctx = &r};
    sip_parse(&m, "User-Agent: Microbit 1274\n", &hooks);
    CHECK_EQ_STR("Microbit", m.user_agent);
    CHECK_EQ_INT(1, r.ev[0].value);
    CHECK_EQ_INT(0xff, r.ev[0].extra);
    sip_parse(&m, "User-Agent: RRC1258-001ec0123456 Mode=18\n", &hooks);
    CHECK_EQ_INT(0, r.ev[1].value);
    CHECK_EQ_INT(18, r.ev[1].extra);
}

static void nano_device_and_quiet_mode(void)
{
    struct sip_msg m;
    struct recorder r = {0};
    struct sip_parse_hooks hooks = {.on_event = record, .event_ctx = &r};
    const char *text = "INVITE sip:x SIP/2.0\na=device:rrc-nano\na=dualrx:1\na=jitterdelay:3\n";
    sip_parse(&m, text, &hooks);
    CHECK_EQ_INT(4, r.count);
    CHECK_EQ_INT(SIP_EVENT_NANO_DEVICE, r.ev[1].event);
    CHECK_EQ_INT(SIP_EVENT_DUAL_RX, r.ev[2].event);
    CHECK_EQ_INT(SIP_EVENT_JITTER_DELAY, r.ev[3].event);
    CHECK_EQ_INT(3, r.ev[3].value);
    struct sip_parse_hooks quiet = {0};
    sip_parse(&m, text, &quiet);   /* no on_event: nothing to record, no crash */
}

static void round_trip_of_built_invite(void)
{
    struct sip_local local = {
        .mac = {1, 2, 3, 4, 5, 6}, .mode = 14, .ip = {10, 0, 0, 1},
        .audio_port = 13001, .data_port = 13002, .audio_quality = 7,
    };
    struct sip_identity id = {
        .user = "1258", .own_host = "", .ip = {10, 0, 0, 1},
        .sip_port = 13000, .peer_sip_port = 13000, .control_panel = true,
    };
    struct sip_counters c = {0};
    struct sip_msg out = {0}, in;
    struct sip_name_addr radio = {.uri = {.user = "radio", .host = "10.0.0.2"}};
    sip_prepare(&out, &c, &id, SIP_METHOD_INVITE, 0, &radio, SIP_BODY_SDP);
    char text[SIP_MSG_TEXT_MAX];
    CHECK(sip_build(text, sizeof text, &out, &local) > 0);
    sip_parse(&in, text, NULL);
    CHECK_EQ_INT(SIP_METHOD_INVITE, in.method);
    CHECK_EQ_STR(out.via.host, in.via.host);
    CHECK_EQ_INT(out.via.port, in.via.port);
    CHECK_EQ_STR(out.via.param, in.via.param);
    CHECK_EQ_STR(out.from.display, in.from.display);
    CHECK_EQ_STR(out.from.uri.user, in.from.uri.user);
    CHECK_EQ_STR(out.from.uri.param, in.from.uri.param);
    CHECK_EQ_STR(out.to.uri.host, in.to.uri.host);
    CHECK_EQ_STR(out.call_id, in.call_id);
    CHECK_EQ_INT(out.cseq, in.cseq);
    CHECK_EQ_STR("Microbit 1258", in.sdp.session);
    CHECK_EQ_INT(13001, in.sdp.audio_port);
    CHECK_EQ_STR("10.0.0.1", in.sdp.conn_addr);
    CHECK_EQ_STR("RRC1258-010203040506", in.user_agent);
}

int main(void)
{
    RUN(parses_crlf_invite);
    RUN(request_uri_is_not_parsed);
    RUN(response_status_and_challenge);
    RUN(authorization_params_and_caps);
    RUN(lf_framing_drops_two_body_chars);
    RUN(content_length_past_end_is_ignored);
    RUN(user_agent_variants);
    RUN(nano_device_and_quiet_mode);
    RUN(round_trip_of_built_invite);
    return test_report("sip_parse");
}
