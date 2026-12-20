/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test.h"
#include "../src/system/iap.h"

struct recorder { uint32_t frame[IAP_FRAME_WORDS]; unsigned calls; uint32_t reply; };

static void record(void *ctx, uint32_t frame[IAP_FRAME_WORDS])
{
    struct recorder *r = ctx;
    for (unsigned i = 0; i < IAP_FRAME_WORDS; ++i)
        r->frame[i] = frame[i];
    ++r->calls;
    frame[0] = r->reply;
    frame[1] = 77;
}

static void test_sector_map(void)
{
    uint32_t s;
    static const struct { uint32_t addr; uint32_t sector; } cases[] = {
        { 0x0, 0 }, { 0xfff, 0 }, { 0x1000, 1 }, { 0x2fff, 2 },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        CHECK(iap_sector_of(cases[i].addr, &s));
        CHECK_EQ_INT(cases[i].sector, s);
        CHECK(iap_sector_start(s) <= cases[i].addr);
        CHECK(cases[i].addr < iap_sector_start(s) + iap_sector_size(s));
    }
    CHECK(!iap_sector_of(0x3000, &s));
    CHECK_EQ_INT(0, iap_sector_size(3));

}

static void test_frames(void)
{
    struct recorder r = { { 0 }, 0, 0 };
    struct iap_hal hal = { &r, record };
    uint32_t off = 0;

    CHECK_EQ_INT(0, iap_prepare(&hal, 0, 2));
    CHECK_EQ_INT(50, r.frame[0]); CHECK_EQ_INT(0, r.frame[1]); CHECK_EQ_INT(2, r.frame[2]);

    iap_erase(&hal, 0, 2, 0x11000);
    CHECK_EQ_INT(52, r.frame[0]); CHECK_EQ_INT(2, r.frame[2]); CHECK_EQ_INT(0x11000, r.frame[3]);

    iap_copy(&hal, 0x200, 0x40001000, 0x200, 0x11000);
    CHECK_EQ_INT(51, r.frame[0]); CHECK_EQ_INT(0x200, r.frame[1]); CHECK_EQ_INT(0x40001000, r.frame[2]);
    CHECK_EQ_INT(0x200, r.frame[3]); CHECK_EQ_INT(0x11000, r.frame[4]);

    r.reply = IAP_STATUS_COMPARE_ERROR;
    CHECK_EQ_INT(IAP_STATUS_COMPARE_ERROR, iap_compare(&hal, 0x400, 0x40001000, 0x200, &off));
    CHECK_EQ_INT(56, r.frame[0]); CHECK_EQ_INT(0x400, r.frame[1]); CHECK_EQ_INT(0x200, r.frame[3]);
    CHECK_EQ_INT(77, off);
    CHECK_EQ_INT(4, r.calls);
}

int main(void)
{
    RUN(test_sector_map);
    RUN(test_frames);
    return test_report("iap");
}
