/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Expected digests computed independently with Python's hashlib. */
#include "../src/sip/sip_build.h"
#include "../src/sip/sip_digest.h"
#include "../src/sip/sip_parse.h"
#include "test.h"

static void response_matches_reference(void)
{
    char out[MD5_HEX_LEN + 1];
    sip_digest_response(out, "REGISTER", "microbit", "0123456789abcdef0123456789abcdef",
                        "sip:192.168.1.20", "rrcuser", "secret");
    CHECK_EQ_STR("dd9c4203acb6b167b045c54bf07e8ac6", out);
}

static void server_nonce_matches_reference(void)
{
    const uint8_t mac[6] = {0x00, 0x1e, 0xc0, 0x12, 0x34, 0x56};
    const uint8_t ip[4] = {192, 168, 1, 10};
    const uint8_t secret[4] = {0x78, 0x56, 0x34, 0x12};
    char out[MD5_HEX_LEN + 1];
    sip_digest_server_nonce(out, mac, ip, secret);
    CHECK_EQ_STR("0c9086964871248b65f1d46969b8a737", out);
}

static void verify_accepts_own_authorization(void)
{
    struct sip_msg m = {0};
    m.method = SIP_METHOD_INVITE;
    m.status = 407;
    strcpy(m.request_uri.user, "radio");
    strcpy(m.request_uri.host, "10.0.0.2");
    strcpy(m.auth.realm, "10.0.0.2");
    strcpy(m.auth.nonce, "abc");
    struct sip_local local = {.digest_username = "rrcuser", .digest_password = "secret"};
    char text[SIP_MSG_TEXT_MAX];
    CHECK(sip_build(text, sizeof text, &m, &local) > 0);

    struct sip_msg rx;
    sip_parse(&rx, text, NULL);
    CHECK_EQ_STR("rrcuser", rx.auth.username);
    CHECK(sip_digest_verify(&rx.auth, SIP_METHOD_INVITE, "secret"));
    CHECK(!sip_digest_verify(&rx.auth, SIP_METHOD_INVITE, "wrong"));
    CHECK(!sip_digest_verify(&rx.auth, SIP_METHOD_REGISTER, "secret"));
}

int main(void)
{
    RUN(response_matches_reference);
    RUN(server_nonce_matches_reference);
    RUN(verify_accepts_own_authorization);
    return test_report("sip_digest");
}
