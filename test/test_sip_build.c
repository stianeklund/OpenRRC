/* SPDX-License-Identifier: GPL-3.0-or-later */
/* sip_build wire-format tests against optional reference vectors. */
#include <stdarg.h>

#include "../src/sip/sip_build.h"
#include "../src/sip/sip_digest.h"
#include "../src/sip/sip_prepare.h"
#include "fw_sip_vectors.h"
#include "test.h"

/* sprintf formats through a character sink
 * that writes CR before every LF. strcat() does not, so appended bodies stay raw. */
static void ap(char *buf, const char *fmt, ...)
{
    char tmp[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, args);
    va_end(args);
    char *out = buf + strlen(buf);
    for (const char *p = tmp; *p != '\0'; ++p) {
        if (*p == '\n') {
            *out++ = '\r';
        }
        *out++ = *p;
    }
    *out = '\0';
}

static const char *fw_method(enum sip_method m)
{
    return m >= 1 && m <= 8 ? FW_METHOD_NAMES[m - 1] : "UNKNOWN";
}

static const char *fw_reason(unsigned code)
{
    for (size_t i = 0; i < sizeof FW_REASONS / sizeof FW_REASONS[0]; ++i) {
        if (FW_REASONS[i].code == code) {
            return FW_REASONS[i].text;
        }
    }
    return FW_REASON_UNKNOWN;
}

static void fw_name_addr(char *b, const char *header, const struct sip_name_addr *na)
{
    ap(b, header);
    if (na->display[0]) ap(b, FW_FMT_S, na->display);
    ap(b, FW_STR_SIP_OPEN);
    if (na->uri.user[0]) ap(b, FW_FMT_USER_AT, na->uri.user);
    ap(b, FW_FMT_S, na->uri.host);
    ap(b, FW_STR_GT);
    if (na->uri.param[0]) ap(b, FW_FMT_PARAM, na->uri.param);
    ap(b, FW_STR_LF);
}

static void fw_build(char *b, const struct sip_msg *m, const struct sip_local *l)
{
    b[0] = '\0';
    if (m->method != SIP_METHOD_RESPONSE) {
        ap(b, FW_FMT_REQUEST_LINE, fw_method(m->method));
        if (m->request_uri.user[0]) ap(b, FW_FMT_USER_AT, m->request_uri.user);
        ap(b, FW_FMT_HOST_VERSION, m->request_uri.host, FW_STR_SIP_VERSION);
    } else {
        ap(b, FW_FMT_STATUS_LINE, FW_STR_SIP_VERSION, m->status, fw_reason(m->status));
    }
    if (m->via.host[0]) {
        ap(b, FW_FMT_VIA, FW_STR_UDP, m->via.host);
        if (m->via.port) ap(b, FW_FMT_PORT, m->via.port);
        if (m->via.param[0]) ap(b, FW_FMT_PARAM, m->via.param);
        ap(b, FW_STR_LF);
    }
    fw_name_addr(b, FW_STR_FROM, &m->from);
    fw_name_addr(b, FW_STR_TO, &m->to);
    ap(b, FW_FMT_CALL_ID, m->call_id);
    ap(b, FW_FMT_CSEQ, (unsigned)m->cseq, fw_method(m->cseq_method));
    if (m->contact.uri.host[0]) {
        ap(b, FW_STR_CONTACT);
        ap(b, FW_STR_SIP_OPEN);
        if (m->contact.uri.user[0]) ap(b, FW_FMT_USER_AT, m->contact.uri.user);
        ap(b, FW_FMT_S, m->contact.uri.host);
        if (m->contact.uri.port) ap(b, FW_FMT_PORT, m->contact.uri.port);
        ap(b, FW_STR_GT);
        ap(b, FW_STR_LF);
    }
    if (m->method != SIP_METHOD_RESPONSE) ap(b, FW_FMT_MAX_FORWARDS, 60u);
    ap(b, FW_FMT_USER_AGENT, l->mac[0], l->mac[1], l->mac[2], l->mac[3], l->mac[4], l->mac[5],
       l->mode);
    if (m->status == 401 || m->status == 407) {
        if (m->method != SIP_METHOD_RESPONSE) {
            char uri[80] = "";
            char resp[MD5_HEX_LEN + 1];
            ap(uri, FW_STR_SIP);
            if (m->request_uri.user[0]) ap(uri, FW_FMT_USER_AT, m->request_uri.user);
            ap(uri, FW_FMT_S, m->request_uri.host);
            sip_digest_response(resp, fw_method(m->method), m->auth.realm, m->auth.nonce, uri,
                                l->digest_username, l->digest_password);
            ap(b, FW_FMT_AUTHORIZATION, m->method == SIP_METHOD_REGISTER ? "" : FW_STR_PROXY_DASH,
               m->auth.realm, m->auth.nonce, l->digest_username, uri, resp);
        } else {
            ap(b, FW_FMT_AUTHENTICATE, m->status == 407 ? FW_STR_PROXY : FW_STR_WWW,
               l->server_realm, l->server_nonce);
        }
    }
    if (m->method == SIP_METHOD_REGISTER) ap(b, FW_FMT_EXPIRES, 60u);
    char body[SIP_BODY_MAX + 1] = "";
    if (m->body_type == SIP_BODY_SDP) {
        const uint8_t *ip = l->ip;
        ap(b, FW_FMT_CONTENT_TYPE_SDP);
        ap(body, FW_FMT_SDP, FW_STR_SDP_VERSION, ip[0], ip[1], ip[2], ip[3], m->sdp.session, ip[0],
           ip[1], ip[2], ip[3], l->audio_port, FW_STR_RTP_AVP, FW_STR_PCMA_PT, l->data_port);
        unsigned q = (unsigned)l->audio_quality - 3u;
        strcat(body, q < 9 ? FW_RTPMAP_BY_QUALITY_MINUS_3[q] : FW_STR_RTPMAP_DEFAULT);
    } else if (m->body_type == SIP_BODY_RADIO || m->body_type == SIP_BODY_XML) {
        if (m->body_type == SIP_BODY_RADIO) ap(b, FW_FMT_CONTENT_TYPE_RADIO);
        strcpy(body, m->body);
    }
    ap(b, FW_FMT_CONTENT_LENGTH, (unsigned)strlen(body));
    strcat(b, body);
}

static const struct sip_local LOCAL = {
    .mac = {0x00, 0x1e, 0xc0, 0x12, 0x34, 0x56},
    .mode = 18,
    .ip = {192, 168, 1, 10},
    .audio_port = 13001,
    .data_port = 13002,
    .audio_quality = 0,
    .digest_username = "rrcuser",
    .digest_password = "secret",
    .server_realm = "192.168.1.10",
    .server_nonce = "0c9086964871248b65f1d46969b8a737",
};

static const struct sip_identity CONTROL = {
    .user = "1258",
    .own_host = "",
    .ip = {192, 168, 1, 10},
    .sip_port = 13000,
    .peer_sip_port = 13000,
    .control_panel = true,
};

static struct sip_name_addr target(const char *user, const char *host)
{
    struct sip_name_addr t = {0};
    strcpy(t.uri.user, user);
    strcpy(t.uri.host, host);
    return t;
}

static void check_against_oracle(const struct sip_msg *m, const struct sip_local *l)
{
    char ours[SIP_MSG_TEXT_MAX], fw[4096];
    size_t n = sip_build(ours, sizeof ours, m, l);
    fw_build(fw, m, l);
    CHECK_EQ_INT(strlen(fw), n);
    CHECK_EQ_STR(fw, ours);
}

static void register_answering_401_spelled_out(void)
{
    struct sip_msg m = {0};
    struct sip_counters c = {.cseq = 4, .tag_seed = 0x29};
    struct sip_name_addr registrar = target("", "192.168.1.20");
    strcpy(m.auth.realm, "microbit");
    strcpy(m.auth.nonce, "0123456789abcdef0123456789abcdef");
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_REGISTER, 401, &registrar, SIP_BODY_NONE);

    char out[SIP_MSG_TEXT_MAX];
    sip_build(out, sizeof out, &m, &LOCAL);
    CHECK_EQ_STR("REGISTER sip:192.168.1.20 SIP/2.0\r\n"
                 "Via: SIP/2.0/UDP 192.168.1.10:13000;branch=z9hG4bK-000000cd\r\n"
                 "From: \"1258\"<sip:1258@192.168.1.10>;tag=00000029\r\n"
                 "To: <sip:192.168.1.20>\r\n"
                 "Call-ID: 41@192.168.1.10\r\n"
                 "CSeq: 5 REGISTER\r\n"
                 "Contact: <sip:1258@192.168.1.10>\r\n"
                 "Max-Forwards: 60\r\n"
                 "User-Agent: RRC1258-001ec0123456 Mode=18\r\n"
                 "Authorization: Digest algorithm=MD5, realm=\"microbit\", "
                 "nonce=\"0123456789abcdef0123456789abcdef\", username=\"rrcuser\", "
                 "uri=\"sip:192.168.1.20\", response=\"dd9c4203acb6b167b045c54bf07e8ac6\"\r\n"
                 "Expires: 60\r\n"
                 "Content-Length: 0\r\n\r\n",
                 out);
    check_against_oracle(&m, &LOCAL);
}

static void invite_with_sdp_each_quality(void)
{
    for (unsigned q = 0; q < 14; ++q) {
        struct sip_local l = LOCAL;
        l.audio_quality = (uint8_t)q;
        struct sip_msg m = {0};
        struct sip_counters c = {0};
        struct sip_name_addr radio = target("radio", "10.0.0.2");
        sip_prepare(&m, &c, &CONTROL, SIP_METHOD_INVITE, 0, &radio, SIP_BODY_SDP);
        check_against_oracle(&m, &l);
    }
}

static void invite_answering_407_uses_proxy_authorization(void)
{
    struct sip_msg m = {0};
    struct sip_counters c = {.cseq = 1, .tag_seed = 7};
    struct sip_name_addr radio = target("radio", "10.0.0.2");
    strcpy(m.auth.realm, "10.0.0.2");
    strcpy(m.auth.nonce, "abc");
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_INVITE, 407, &radio, SIP_BODY_SDP);
    char out[SIP_MSG_TEXT_MAX];
    sip_build(out, sizeof out, &m, &LOCAL);
    CHECK(strstr(out, "\r\nProxy-Authorization: Digest algorithm=MD5, realm=\"10.0.0.2\", "
                      "nonce=\"abc\", username=\"rrcuser\", uri=\"sip:radio@10.0.0.2\", "
                      "response=\"3c7117aae004d73f5fd1b67baaad858a\"\r\n") != NULL);
    check_against_oracle(&m, &LOCAL);
}

/* A 32-character user and a 32-character host give a 69-character digest uri that must not be cut. */
static void digest_uri_of_maximum_length_is_not_truncated(void)
{
    struct sip_msg m = {0};
    struct sip_counters c = {.cseq = 1, .tag_seed = 7};
    char user[SIP_USER_MAX + 1];
    char host[SIP_HOST_MAX + 1];
    memset(user, 'u', SIP_USER_MAX);
    user[SIP_USER_MAX] = '\0';
    memset(host, 'h', SIP_HOST_MAX);
    host[SIP_HOST_MAX] = '\0';
    struct sip_name_addr radio = target(user, host);
    strcpy(m.auth.realm, "r");
    strcpy(m.auth.nonce, "n");
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_INVITE, 407, &radio, SIP_BODY_SDP);
    char out[SIP_MSG_TEXT_MAX];
    CHECK(sip_build(out, sizeof out, &m, &LOCAL) > 0);
    char want[96];
    snprintf(want, sizeof want, "uri=\"sip:%s@%s\"", user, host);
    CHECK(strstr(out, want) != NULL);
    check_against_oracle(&m, &LOCAL);
}

static void responses_and_challenges(void)
{
    static const uint16_t codes[] = {100, 180, 200, 401, 407, 486, 603, 999};
    for (size_t i = 0; i < sizeof codes / sizeof codes[0]; ++i) {
        struct sip_msg m = {0};
        struct sip_counters c = {.tag_seed = 0x1234};
        m.via = (struct sip_uri){.host = "10.0.0.1", .port = 13000, .param = "branch=z9hG4bK-1"};
        m.from = target("1258", "10.0.0.1");
        strcpy(m.from.display, "\"1258\"");
        strcpy(m.from.uri.param, "tag=00000001");
        m.to = target("radio", "10.0.0.2");
        strcpy(m.call_id, "1@10.0.0.1");
        m.cseq = 3;
        m.cseq_method = SIP_METHOD_INVITE;
        enum sip_body_type body = codes[i] == 200 ? SIP_BODY_SDP : SIP_BODY_NONE;
        sip_prepare(&m, &c, &CONTROL, SIP_METHOD_RESPONSE, codes[i], &m.to, body);
        check_against_oracle(&m, &LOCAL);
    }
}

static void radio_xml_and_empty_bodies(void)
{
    static const enum sip_body_type types[] = {SIP_BODY_NONE, SIP_BODY_XML, SIP_BODY_RADIO};
    for (size_t i = 0; i < 3; ++i) {
        struct sip_msg m = {0};
        struct sip_counters c = {.cseq = 9, .tag_seed = 3};
        struct sip_name_addr radio = target("radio", "10.0.0.2");
        sip_prepare(&m, &c, &CONTROL, SIP_METHOD_INFO, 0, &radio, types[i]);
        strcpy(m.body, "FA00014074000;");
        check_against_oracle(&m, &LOCAL);
    }
}

static void overflow_returns_zero(void)
{
    struct sip_msg m = {0};
    struct sip_counters c = {0};
    struct sip_name_addr radio = target("radio", "10.0.0.2");
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_INVITE, 0, &radio, SIP_BODY_SDP);
    char small[64];
    CHECK_EQ_INT(0, sip_build(small, sizeof small, &m, &LOCAL));
    CHECK_EQ_STR("", small);
    CHECK_EQ_INT(0, sip_build(small, sizeof small, NULL, &LOCAL));
}

/* Lines are formatted in place and the CRs inserted from the end: every buffer size either gives the whole message or 0,
 * one threshold separates the two, and the bytes past the reported length are never needed. */
static void every_buffer_size_gives_all_or_nothing(void)
{
    struct sip_msg m = {0};
    struct sip_counters c = {0};
    struct sip_name_addr radio = target("radio", "10.0.0.2");
    static char full[2048], out[2048];
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_INVITE, 0, &radio, SIP_BODY_SDP);
    const size_t len = sip_build(full, sizeof full, &m, &LOCAL);
    CHECK(len > 100 && strstr(full, "\r\n\r\n") != NULL && strstr(full, "\n\n") == NULL);
    size_t threshold = 0;
    for (size_t cap = 1; cap <= len + 4; ++cap) {
        memset(out, 0x55, sizeof out);
        const size_t n = sip_build(out, cap, &m, &LOCAL);
        if (n == 0) {
            CHECK(threshold == 0);   /* no failure above a size that worked */
            CHECK_EQ_STR("", out);
        } else {
            if (threshold == 0)
                threshold = cap;
            CHECK_EQ_INT((int)len, (int)n);
            CHECK(memcmp(out, full, len + 1) == 0);
        }
        CHECK(out[cap] == 0x55);     /* nothing written past the buffer */
    }
    CHECK(threshold > len && threshold <= len + 2);
}

int main(void)
{
    RUN(register_answering_401_spelled_out);
    RUN(invite_with_sdp_each_quality);
    RUN(invite_answering_407_uses_proxy_authorization);
    RUN(digest_uri_of_maximum_length_is_not_truncated);
    RUN(responses_and_challenges);
    RUN(radio_xml_and_empty_bodies);
    RUN(overflow_returns_zero);
    RUN(every_buffer_size_gives_all_or_nothing);
    return test_report("sip_build");
}
