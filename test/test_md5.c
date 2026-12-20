/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/util/md5.h"
#include "test.h"

static void hex_of(const char *text, char out[MD5_HEX_LEN + 1])
{
    struct md5_ctx ctx;
    uint8_t digest[MD5_DIGEST_LEN];
    md5_init(&ctx);
    md5_update(&ctx, text, strlen(text));
    md5_final(&ctx, digest);
    md5_to_hex(digest, out);
}

static void rfc1321_vectors(void)
{
    static const struct {
        const char *text;
        const char *hex;
    } V[] = {
        {"", "d41d8cd98f00b204e9800998ecf8427e"},
        {"a", "0cc175b9c0f1b6a831c399e269772661"},
        {"abc", "900150983cd24fb0d6963f7d28e17f72"},
        {"message digest", "f96b697d7cb7938d525a2f31aaf161d0"},
        {"abcdefghijklmnopqrstuvwxyz", "c3fcd3d76192e4007dfb496cca67e13b"},
        {"12345678901234567890123456789012345678901234567890123456789012345678901234567890",
         "57edf4a22be3c955ac49da2e2107b67a"},
    };
    for (size_t i = 0; i < sizeof V / sizeof V[0]; ++i) {
        char hex[MD5_HEX_LEN + 1];
        hex_of(V[i].text, hex);
        CHECK_EQ_STR(V[i].hex, hex);
    }
}

static void split_updates_match_one_shot(void)
{
    const char *text = "12345678901234567890123456789012345678901234567890123456789012345678901234567890";
    for (size_t cut = 0; cut <= strlen(text); cut += 7) {
        struct md5_ctx ctx;
        uint8_t digest[MD5_DIGEST_LEN];
        char hex[MD5_HEX_LEN + 1];
        md5_init(&ctx);
        md5_update(&ctx, text, cut);
        md5_update(&ctx, text + cut, strlen(text) - cut);
        md5_final(&ctx, digest);
        md5_to_hex(digest, hex);
        CHECK_EQ_STR("57edf4a22be3c955ac49da2e2107b67a", hex);
    }
}

int main(void)
{
    RUN(rfc1321_vectors);
    RUN(split_updates_match_one_shot);
    return test_report("md5");
}
