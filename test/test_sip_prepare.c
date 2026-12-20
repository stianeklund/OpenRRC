/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/sip/sip_prepare.h"
#include "test.h"

static const struct sip_identity CONTROL = {
    .user = "1258", .own_host = "rrc.example", .ip = {10, 0, 0, 1},
    .sip_port = 13000, .peer_sip_port = 13100, .control_panel = true,
};

static struct sip_name_addr radio(void)
{
    struct sip_name_addr t = {.display = "\"r\"", .uri = {.user = "radio", .host = "10.0.0.2"}};
    strcpy(t.uri.param, "tag=feed");
    return t;
}

static void invite_starts_new_dialog(void)
{
    struct sip_msg m = {0};
    struct sip_counters c = {.cseq = 7, .tag_seed = 2};
    struct sip_name_addr t = radio();
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_INVITE, 0, &t, SIP_BODY_SDP);
    CHECK_EQ_INT(8, c.cseq);
    CHECK_EQ_INT(3, c.tag_seed);
    CHECK_EQ_INT(8, m.cseq);
    CHECK_EQ_INT(SIP_METHOD_INVITE, m.cseq_method);
    CHECK_EQ_STR("radio", m.request_uri.user);
    CHECK_EQ_STR("10.0.0.1", m.via.host);
    CHECK_EQ_INT(13000, m.via.port);
    CHECK_EQ_STR("branch=z9hG4bK-00000018", m.via.param);   /* 3 * 8 */
    CHECK_EQ_STR("tag=feed", m.to.uri.param);   /* copied from target after the clear */
    CHECK_EQ_INT(13100, m.to.uri.port);
    CHECK_EQ_STR("\"1258\"", m.from.display);
    CHECK_EQ_STR("1258", m.from.uri.user);
    CHECK_EQ_STR("10.0.0.1", m.from.uri.host);
    CHECK_EQ_STR("tag=00000003", m.from.uri.param);
    CHECK_EQ_STR("3@10.0.0.1", m.call_id);
    CHECK_EQ_STR("1258", m.contact.uri.user);
    CHECK_EQ_INT(0, m.contact.uri.port);
    CHECK_EQ_STR("Microbit 1258", m.sdp.session);
    CHECK_EQ_INT(SIP_BODY_SDP, m.body_type);
}

static void invite_tag_clear_applies_when_target_is_own_to(void)
{
    struct sip_msg m = {0};
    struct sip_counters c = {0};
    m.to = radio();
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_INVITE, 0, &m.to, SIP_BODY_SDP);
    CHECK_EQ_STR("", m.to.uri.param);
    CHECK_EQ_STR("radio", m.request_uri.user);
}

static void challenge_resend_keeps_seed(void)
{
    struct sip_msg m = {0};
    struct sip_counters c = {.cseq = 1, .tag_seed = 5};
    struct sip_name_addr t = radio();
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_INVITE, 407, &t, SIP_BODY_SDP);
    CHECK_EQ_INT(5, c.tag_seed);
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_INVITE, 401, &t, SIP_BODY_SDP);
    CHECK_EQ_INT(5, c.tag_seed);
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_REGISTER, 401, &t, SIP_BODY_NONE);
    CHECK_EQ_INT(5, c.tag_seed);
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_REGISTER, 407, &t, SIP_BODY_NONE);
    CHECK_EQ_INT(6, c.tag_seed);
    CHECK_EQ_STR("", m.request_uri.user);
    CHECK_EQ_INT(5, c.cseq);
}

static void cseq_rules(void)
{
    struct sip_msg m = {0};
    struct sip_counters c = {.cseq = 0xffff, .tag_seed = 1};
    struct sip_name_addr t = radio();
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_BYE, 0, &t, SIP_BODY_NONE);
    CHECK_EQ_INT(1, c.cseq);                         /* wraps past 0 */
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_CANCEL, 0, &t, SIP_BODY_NONE);
    CHECK_EQ_INT(1, c.cseq);                         /* CANCEL reuses the number */
    CHECK_EQ_INT(SIP_METHOD_CANCEL, m.cseq_method);
    CHECK_EQ_STR("", m.contact.uri.host);            /* BYE/CANCEL/OPTIONS: no Contact */
}

static void ack_only_retargets(void)
{
    struct sip_msg m = {0};
    struct sip_counters c = {.cseq = 4, .tag_seed = 9};
    strcpy(m.call_id, "keep");
    m.cseq = 4;
    m.cseq_method = SIP_METHOD_INVITE;
    strcpy(m.via.param, "branch=old");
    struct sip_name_addr t = radio();
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_ACK, 0, &t, SIP_BODY_NONE);
    CHECK_EQ_INT(SIP_METHOD_ACK, m.method);
    CHECK_EQ_INT(SIP_METHOD_ACK, m.cseq_method);
    CHECK_EQ_INT(4, m.cseq);
    CHECK_EQ_INT(4, c.cseq);
    CHECK_EQ_STR("keep", m.call_id);
    CHECK_EQ_STR("branch=old", m.via.param);
    CHECK_EQ_STR("radio", m.request_uri.user);
}

static void radio_unit_keeps_call_id(void)
{
    struct sip_identity id = CONTROL;
    id.control_panel = false;
    struct sip_msg m = {0};
    struct sip_counters c = {0};
    strcpy(m.call_id, "peer@10.0.0.9");
    struct sip_name_addr t = radio();
    sip_prepare(&m, &c, &id, SIP_METHOD_INFO, 0, &t, SIP_BODY_RADIO);
    CHECK_EQ_STR("peer@10.0.0.9", m.call_id);
    CHECK_EQ_STR("", m.contact.uri.host);
}

static void from_host_uses_own_host_when_targeted(void)
{
    struct sip_msg m = {0};
    struct sip_counters c = {0};
    struct sip_name_addr t = {.uri = {.host = "rrc.example"}};
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_OPTIONS, 0, &t, SIP_BODY_NONE);
    CHECK_EQ_STR("rrc.example", m.from.uri.host);
}

static void response_adds_to_tag_and_sdp_contact(void)
{
    struct sip_msg m = {0};
    struct sip_counters c = {.cseq = 3, .tag_seed = 0xabc};
    strcpy(m.via.host, "10.0.0.9");
    m.to = (struct sip_name_addr){.uri = {.user = "radio", .host = "10.0.0.2"}};
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_RESPONSE, 100, &m.to, SIP_BODY_NONE);
    CHECK_EQ_STR("", m.to.uri.param);                 /* 100 Trying: no tag */
    sip_prepare(&m, &c, &CONTROL, SIP_METHOD_RESPONSE, 200, &m.to, SIP_BODY_SDP);
    CHECK_EQ_STR("tag=00000abc", m.to.uri.param);
    CHECK_EQ_STR("10.0.0.9", m.via.host);             /* routing headers untouched */
    CHECK_EQ_STR("1258", m.contact.uri.user);
    CHECK_EQ_STR("10.0.0.1", m.contact.uri.host);
    CHECK_EQ_INT(13000, m.contact.uri.port);
    CHECK_EQ_INT(3, c.cseq);
}

static void swap_from_to(void)
{
    struct sip_msg m = {0};
    strcpy(m.from.uri.host, "a");
    strcpy(m.to.uri.host, "b");
    sip_swap_from_to(&m);
    CHECK_EQ_STR("b", m.from.uri.host);
    CHECK_EQ_STR("a", m.to.uri.host);
}

int main(void)
{
    RUN(invite_starts_new_dialog);
    RUN(invite_tag_clear_applies_when_target_is_own_to);
    RUN(challenge_resend_keeps_seed);
    RUN(cseq_rules);
    RUN(ack_only_retargets);
    RUN(radio_unit_keeps_call_id);
    RUN(from_host_uses_own_host_when_targeted);
    RUN(response_adds_to_tag_and_sdp_contact);
    RUN(swap_from_to);
    return test_report("sip_prepare");
}
