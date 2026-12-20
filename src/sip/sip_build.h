/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Serializer for the RRC SIP dialect.
 * Output uses LF line endings and a fixed header order, as RRC units do. */
#ifndef RRC_SIP_BUILD_H
#define RRC_SIP_BUILD_H

#include <stddef.h>
#include <stdint.h>

#include "sip_msg.h"

/* What the builder needs to know about this unit. */
struct sip_local {
    uint8_t mac[6];          /* User-Agent: RRC1258-<mac> */
    uint8_t mode;            /* "Program mode" setting, sent as Mode= */
    uint8_t ip[4];           /* advertised IPv4 for the SDP o=/c= lines */
    uint16_t audio_port;     /* SDP m=audio */
    uint16_t data_port;      /* SDP m=data */
    uint8_t audio_quality;   /* "Audio quality" setting, selects the rtpmap */
    const char *digest_username; /* answering a 401/407 challenge */
    const char *digest_password;
    const char *server_realm;    /* our own 401/407 challenges */
    const char *server_nonce;
};

/* Serialize `msg` into `out` (NUL-terminated). Returns the text length, or 0
 * if it does not fit in `cap` bytes. */
size_t sip_build(char *out, size_t cap, const struct sip_msg *msg, const struct sip_local *local);

/* The SDP body the builder attaches to SIP_BODY_SDP messages. Same return
 * convention as sip_build. */
size_t sip_build_sdp(char *out, size_t cap, const struct sip_msg *msg,
                     const struct sip_local *local);

#endif
