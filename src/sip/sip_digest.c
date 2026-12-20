/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "sip_digest.h"

#include <string.h>

static void hash_fields(char out[MD5_HEX_LEN + 1], const char *const *fields, unsigned count)
{
    struct md5_ctx ctx;
    uint8_t digest[MD5_DIGEST_LEN];
    md5_init(&ctx);
    for (unsigned i = 0; i < count; ++i) {
        if (i > 0) {
            md5_update(&ctx, ":", 1);
        }
        md5_update(&ctx, fields[i], strlen(fields[i]));
    }
    md5_final(&ctx, digest);
    md5_to_hex(digest, out);
}

void sip_digest_response(char out[MD5_HEX_LEN + 1], const char *method, const char *realm,
                         const char *nonce, const char *uri, const char *username,
                         const char *password)
{
    char ha1[MD5_HEX_LEN + 1];
    char ha2[MD5_HEX_LEN + 1];
    hash_fields(ha1, (const char *const[]){username, realm, password}, 3);
    hash_fields(ha2, (const char *const[]){method, uri}, 2);
    hash_fields(out, (const char *const[]){ha1, nonce, ha2}, 3);
}

bool sip_digest_verify(const struct sip_auth *auth, enum sip_method method, const char *password)
{
    char expected[MD5_HEX_LEN + 1];
    sip_digest_response(expected, sip_method_name(method), auth->realm, auth->nonce, auth->uri,
                        auth->username, password);
    return strcmp(auth->response, expected) == 0;
}

void sip_digest_server_nonce(char out[MD5_HEX_LEN + 1], const uint8_t mac[6], const uint8_t ip[4],
                             const uint8_t secret[4])
{
    struct md5_ctx ctx;
    uint8_t digest[MD5_DIGEST_LEN];
    md5_init(&ctx);
    md5_update(&ctx, mac, 6);
    md5_update(&ctx, ip, 4);
    md5_update(&ctx, secret, 4);
    md5_final(&ctx, digest);
    md5_to_hex(digest, out);
}
