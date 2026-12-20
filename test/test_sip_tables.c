/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SIP method and reason-phrase table tests against optional reference vectors. */
#include "../src/sip/sip_msg.h"
#include "fw_sip_vectors.h"
#include "test.h"

static void reason_phrases_match_reference(void)
{
    size_t n = sizeof FW_REASONS / sizeof FW_REASONS[0];
    CHECK_EQ_INT(52, n);
    for (size_t i = 0; i < n; ++i) {
        CHECK_EQ_STR(FW_REASONS[i].text, sip_reason_phrase(FW_REASONS[i].code));
    }
    for (unsigned code = 0; code < 1000; ++code) {
        bool known = false;
        for (size_t i = 0; i < n; ++i) {
            known |= FW_REASONS[i].code == code;
        }
        if (!known) {
            CHECK_EQ_STR(FW_REASON_UNKNOWN, sip_reason_phrase(code));
        }
    }
}

static void method_names_match_reference(void)
{
    for (int m = SIP_METHOD_ACK; m <= SIP_METHOD_RESPONSE; ++m) {
        CHECK_EQ_STR(FW_METHOD_NAMES[m - 1], sip_method_name((enum sip_method)m));
    }
    CHECK_EQ_STR("UNKNOWN", sip_method_name(SIP_METHOD_NONE));
    CHECK_EQ_STR("UNKNOWN", sip_method_name((enum sip_method)9));
}

static void method_lookup_is_prefix_match(void)
{
    CHECK_EQ_INT(SIP_METHOD_INVITE, sip_method_from_text("INVITE sip:x SIP/2.0"));
    CHECK_EQ_INT(SIP_METHOD_RESPONSE, sip_method_from_text("SIP/2.0 200 OK"));
    CHECK_EQ_INT(SIP_METHOD_ACK, sip_method_from_text("ACKNOWLEDGED"));
    CHECK_EQ_INT(SIP_METHOD_NONE, sip_method_from_text("invite"));
    CHECK_EQ_INT(SIP_METHOD_NONE, sip_method_from_text("Via:"));
    for (int m = SIP_METHOD_ACK; m <= SIP_METHOD_RESPONSE; ++m) {
        CHECK_EQ_INT(m, sip_method_from_text(FW_METHOD_NAMES[m - 1]));
    }
}

static void rtpmap_matches_reference(void)
{
    for (unsigned q = 0; q < 256; ++q) {
        const char *expected = q >= 3 && q - 3 < 9 ? FW_RTPMAP_BY_QUALITY_MINUS_3[q - 3]
                                                   : FW_STR_RTPMAP_DEFAULT;
        CHECK_EQ_STR(expected, sip_rtpmap_for_quality((uint8_t)q));
    }
}

int main(void)
{
    RUN(reason_phrases_match_reference);
    RUN(method_names_match_reference);
    RUN(method_lookup_is_prefix_match);
    RUN(rtpmap_matches_reference);
    return test_report("sip_tables");
}
