/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "sip_msg.h"

#include <stddef.h>
#include <string.h>

const char *sip_method_name(enum sip_method method)
{
    static const char *const NAMES[] = {
        "ACK", "CANCEL", "BYE", "INFO", "INVITE", "OPTIONS", "REGISTER", "SIP/2.0",
    };
    unsigned index = (unsigned)method - 1u;
    return index < sizeof NAMES / sizeof NAMES[0] ? NAMES[index] : "UNKNOWN";
}

enum sip_method sip_method_from_text(const char *text)
{
    /* Order matters only for documentation; no name is a prefix of another. */
    static const struct {
        const char *name;
        enum sip_method method;
    } MATCH[] = {
        {"ACK", SIP_METHOD_ACK},           {"BYE", SIP_METHOD_BYE},
        {"CANCEL", SIP_METHOD_CANCEL},     {"INFO", SIP_METHOD_INFO},
        {"INVITE", SIP_METHOD_INVITE},     {"OPTIONS", SIP_METHOD_OPTIONS},
        {"REGISTER", SIP_METHOD_REGISTER}, {"SIP/2.0", SIP_METHOD_RESPONSE},
    };
    for (size_t i = 0; i < sizeof MATCH / sizeof MATCH[0]; ++i) {
        if (strncmp(text, MATCH[i].name, strlen(MATCH[i].name)) == 0) {
            return MATCH[i].method;
        }
    }
    return SIP_METHOD_NONE;
}

const char *sip_reason_phrase(unsigned code)
{
    /* Spelling (including "Busy evrywhere") is what peers see; keep it. */
    static const struct {
        uint16_t code;
        const char *text;
    } REASONS[] = {
        {100, "Trying"},
        {180, "Ringing"},
        {181, "Call is being forwarded"},
        {182, "Queued"},
        {183, "Session progress"},
        {200, "OK"},
        {202, "Accepted"},
        {300, "Multiple choices"},
        {301, "Moved permanently"},
        {302, "Moved temporarily"},
        {305, "Use proxy"},
        {380, "Alternative service"},
        {400, "Bad request"},
        {401, "Unauthorized"},
        {402, "Payment required"},
        {403, "Forbidden"},
        {404, "Not found"},
        {405, "Method not allowed"},
        {406, "406 not acceptable"},
        {407, "Proxy authentication required"},
        {408, "Request time out"},
        {410, "Gone"},
        {413, "Request entity too large"},
        {414, "Request uri too large"},
        {415, "Unsupported media type"},
        {416, "Unsupported uri scheme"},
        {420, "Bad extension"},
        {421, "Extension required"},
        {423, "Interval too brief"},
        {480, "Temporarily unavailable"},
        {481, "Call transaction does not exist"},
        {482, "Loop detected"},
        {483, "Too many hops"},
        {484, "Address incomplete"},
        {485, "Ambiguous"},
        {486, "Busy here"},
        {487, "Request terminated"},
        {488, "Not acceptable here"},
        {489, "Bad event"},
        {491, "Request pending"},
        {493, "Undecipherable"},
        {500, "Internal server error"},
        {501, "Not implemented"},
        {502, "Bad gateway"},
        {503, "Service unavailable"},
        {504, "Server time out"},
        {505, "Version not supported"},
        {513, "Message too large"},
        {600, "Busy evrywhere"},
        {603, "Decline"},
        {604, "Does not exist anywhere"},
        {606, "606 not acceptable"},
    };
    for (size_t i = 0; i < sizeof REASONS / sizeof REASONS[0]; ++i) {
        if (REASONS[i].code == code) {
            return REASONS[i].text;
        }
    }
    return "unknown";
}

const char *sip_rtpmap_for_quality(uint8_t audio_quality)
{
    /* Qualities 3..11 select the MB codec at 12/16/24 kHz in groups of three;
     * everything else advertises the classic PCM/L12/L16 set. */
    if (audio_quality >= 3 && audio_quality <= 5) {
        return "a=rtpmap:103 MB0/12000\na=rtpmap:104 MB1/12000\na=rtpmap:105 MB2/12000\n";
    }
    if (audio_quality >= 6 && audio_quality <= 8) {
        return "a=rtpmap:106 MB0/16000\na=rtpmap:107 MB1/16000\na=rtpmap:108 MB2/16000\n";
    }
    if (audio_quality >= 9 && audio_quality <= 11) {
        return "a=rtpmap:109 MB0/24000\na=rtpmap:110 MB1/24000\na=rtpmap:111 MB2/24000\n";
    }
    return "a=rtpmap:100 PCMAMB/8000\na=rtpmap:101 L12MB/8000\na=rtpmap:102 L16MB/8000\n";
}
