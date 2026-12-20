/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SIP digest authentication as used by RRC units: RFC 2617 MD5 without qop. */
#ifndef RRC_SIP_DIGEST_H
#define RRC_SIP_DIGEST_H

#include <stdbool.h>
#include <stdint.h>

#include "util/md5.h"
#include "sip_msg.h"

/* response = MD5(MD5(username:realm:password) ":" nonce ":" MD5(method:uri)),
 * all digests as lowercase hex. */
void sip_digest_response(char out[MD5_HEX_LEN + 1], const char *method, const char *realm,
                         const char *nonce, const char *uri, const char *username,
                         const char *password);

/* Check a received Authorization against `password`, using the username,
 * realm, nonce and uri the peer sent. */
bool sip_digest_verify(const struct sip_auth *auth, enum sip_method method, const char *password);

/* Nonce a unit puts in its own challenges: hex MD5 over the MAC address, the
 * interface IPv4 address and a 4-byte value, as raw bytes. OpenRRC passes
 * the 1 ms timer counter as that value; it is not a secret. */
void sip_digest_server_nonce(char out[MD5_HEX_LEN + 1], const uint8_t mac[6], const uint8_t ip[4],
                             const uint8_t secret[4]);

#endif
