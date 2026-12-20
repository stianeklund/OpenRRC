/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Clean-room web replacement assets. */
#include "web/web_assets.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "web/web_assets_gen.h"
#include "test.h"

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)p[0] | (uint16_t)(p[1] << 8);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* The logo is one gzip member as tools/gen_web_assets.py writes it: plain head (no time stamp, no name), and the trailer's ISIZE is the
 * SVG's length. That the member unpacks to exactly docs/logo/openrrc-logo-web.svg is the web_assets_gen ctest (gen_web_assets.py --check). */
static void test_logo_is_a_plain_gzip_member_of_the_svg(void)
{
    const uint8_t *data = NULL;
    size_t len = 0;
    static const uint8_t head[10] = {0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xff};

    CHECK(web_assets_lookup(NULL, "/openrrc.svg", &data, &len));
    CHECK(data != NULL && len > sizeof head + 8u);
    CHECK_EQ_INT(sizeof WEB_LOGO_SVGZ, len);
    CHECK(memcmp(data, WEB_LOGO_SVGZ, sizeof WEB_LOGO_SVGZ) == 0);   /* the generated array, served as is */
    CHECK(memcmp(data, head, sizeof head) == 0);
    CHECK_EQ_INT(WEB_LOGO_SVG_SIZE, (int)le32(data + len - 4));
    CHECK(WEB_LOGO_SVG_SIZE > 2500);         /* the outlined lockup, not a placeholder */
    CHECK(len < WEB_LOGO_SVG_SIZE / 2u);     /* the point of storing it packed */
}

static void test_favicon_ico_directory_and_png(void)
{
    const uint8_t *data = NULL;
    size_t len = 0;

    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};

    CHECK(web_assets_lookup(NULL, "/favicon.ico", &data, &len));
    CHECK(data != NULL && len > 22u + 33u);
    CHECK_EQ_INT(0, (int)le16(data + 0));   /* reserved */
    CHECK_EQ_INT(1, (int)le16(data + 2));   /* ICO type */
    CHECK_EQ_INT(1, (int)le16(data + 4));   /* 1 image */
    CHECK_EQ_INT(16, data[6]);              /* width */
    CHECK_EQ_INT(16, data[7]);              /* height */
    CHECK_EQ_INT(22, (int)le32(data + 18)); /* image offset */
    CHECK_EQ_INT((int)(len - 22u), (int)le32(data + 14));
    /* The image is a PNG (ICO container, Vista and later): 16x16, palette colour type. */
    CHECK(memcmp(data + 22, sig, sizeof sig) == 0);
    CHECK(memcmp(data + 22 + 12, "IHDR", 4) == 0);
    CHECK_EQ_INT(16, (int)be32(data + 22 + 16));
    CHECK_EQ_INT(16, (int)be32(data + 22 + 20));
    CHECK_EQ_INT(3, data[22 + 25]);
    /* The palette holds the flat colours exactly: the dark tile, the light ring and the Industrial Orange segment. */
    CHECK(memcmp(data + 22 + 37, "PLTE", 4) == 0);
    const size_t plte_len = be32(data + 22 + 33);
    CHECK(plte_len % 3u == 0 && plte_len <= 256u * 3u && 22u + 41u + plte_len < len);
    static const uint8_t flat[3][3] = {{0x18, 0x19, 0x1b}, {0xf7, 0xf8, 0xf8}, {0xc6, 0x53, 0x22}};
    for (size_t k = 0; k < 3; ++k) {
        bool found = false;
        for (size_t i = 0; i + 3u <= plte_len && !found; i += 3u) {
            found = memcmp(data + 22 + 41 + i, flat[k], 3) == 0;
        }
        CHECK(found);
    }
    CHECK(memcmp(data + len - 8, "IEND", 4) == 0);
}

/* Flash budget for the single outlined lockup and the favicon. */
static void test_assets_stay_within_the_flash_budget(void)
{
    const uint8_t *data = NULL;
    size_t logo = 0, ico = 0;

    CHECK(web_assets_lookup(NULL, "/openrrc.svg", &data, &logo));
    CHECK(web_assets_lookup(NULL, "/favicon.ico", &data, &ico));
    CHECK(logo <= 1500u);                    /* stored gzip-compressed: 3241 bytes as plain SVG */
    CHECK(ico <= 280u);
}

static void test_unknown_paths_rejected(void)
{
    const uint8_t *data = NULL;
    size_t len = 0;

    CHECK(!web_assets_lookup(NULL, "/other.png", &data, &len));
    CHECK(!web_assets_lookup(NULL, NULL, &data, &len));
}

int main(void)
{
    RUN(test_logo_is_a_plain_gzip_member_of_the_svg);
    RUN(test_favicon_ico_directory_and_png);
    RUN(test_assets_stay_within_the_flash_budget);
    RUN(test_unknown_paths_rejected);
    return test_report("web_assets");
}
