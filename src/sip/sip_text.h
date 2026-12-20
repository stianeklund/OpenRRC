/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Lexical layer of the RRC SIP dialect: token splitting and URI scanning.
 *
 * All scanners work on spans of the raw datagram text. Spans are half-open,
 * [start, end), but the text continues past `end` (it is
 * one NUL-terminated datagram), so prefix comparisons may look beyond a span.
 */
#ifndef RRC_SIP_TEXT_H
#define RRC_SIP_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sip_msg.h"

struct sip_span {
    const char *start;
    const char *end;
};

/* Optional name resolution for non-numeric hosts (for example from a DNS
 * cache). Return true and fill `ip` to replace the host by a dotted quad. */
struct sip_resolver {
    bool (*resolve)(void *ctx, const char *name, uint8_t ip[4]);
    void *ctx;
};

/* Split [start, end) at any character of `delims` (and at NUL), at most
 * `max_tokens` tokens. Leading spaces of a token are dropped and empty tokens
 * are skipped, except that an empty token right after a '"' delimiter that
 * itself closed an empty token is kept: this is how `nonce=""` yields an
 * empty value. Returns the number of tokens stored. */
size_t sip_split(const char *start, const char *end, const char *delims,
                 struct sip_span *tokens, size_t max_tokens);

/* Bounded string helpers on spans. Both always NUL-terminate `dst`. */
void sip_span_copy(char *dst, size_t max_len, const char *src, size_t len);
void sip_span_append(char *dst, size_t max_len, const char *src, size_t len);

/* "host[:port][;...;branch=x|tag=y...]": sets host, port and (when present)
 * param of `uri`; the user part is left alone. */
void sip_scan_host_port(struct sip_uri *uri, const char *start, const char *end,
                        const struct sip_resolver *resolver);

/* "[user@]host[:port][;params]": clears `uri`, then fills it. */
void sip_scan_user_host(struct sip_uri *uri, const char *start, const char *end,
                        const struct sip_resolver *resolver);

/* A whole header line "Name: [display] <sip:...>" or "Name: sip:...". */
void sip_scan_name_addr(struct sip_name_addr *na, const char *line_start, const char *line_end,
                        const struct sip_resolver *resolver);

#endif
