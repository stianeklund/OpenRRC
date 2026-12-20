/* SPDX-License-Identifier: GPL-3.0-or-later */
/* MD5 message digest (RFC 1321). Used by SIP digest authentication. */
#ifndef RRC_MD5_H
#define RRC_MD5_H

#include <stddef.h>
#include <stdint.h>

#define MD5_DIGEST_LEN 16
#define MD5_HEX_LEN (2 * MD5_DIGEST_LEN)

struct md5_ctx {
    uint32_t state[4];
    uint64_t length;      /* bytes consumed so far */
    uint8_t block[64];
};

void md5_init(struct md5_ctx *ctx);
void md5_update(struct md5_ctx *ctx, const void *data, size_t len);
void md5_final(struct md5_ctx *ctx, uint8_t digest[MD5_DIGEST_LEN]);

/* Lowercase hex of a digest; `out` receives MD5_HEX_LEN chars plus NUL. */
void md5_to_hex(const uint8_t digest[MD5_DIGEST_LEN], char out[MD5_HEX_LEN + 1]);

#endif
