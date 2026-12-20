/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test.h"
#include "../src/system/bootloader_update.h"

struct fake {
    uint8_t image[BOOTLOADER_FLASH_SIZE];
    uint8_t flash[BOOTLOADER_FLASH_SIZE];
    uint8_t ram[BOOTLOADER_BLOCK_SIZE];
    unsigned calls, writes, compares, resets, masked, restored, started, fed;
    unsigned fail_call;
    bool erased, prepared;
};

static void read_payload(void *ctx, uint32_t offset, uint8_t *dst, size_t len)
{
    struct fake *f = ctx;
    CHECK(offset + len <= sizeof f->image);
    memcpy(dst, f->image + offset, len);
}

static void call(void *ctx, uint32_t frame[IAP_FRAME_WORDS])
{
    struct fake *f = ctx;
    ++f->calls;
    CHECK_EQ_INT(1, f->masked);
    CHECK_EQ_INT(0, f->restored);
    if (f->calls == f->fail_call) { frame[0] = 1; return; }
    uint32_t cmd = frame[0];
    if (cmd == IAP_CMD_PREPARE) {
        CHECK_EQ_INT(0, frame[1]); CHECK_EQ_INT(2, frame[2]);
        f->prepared = true;
    } else if (cmd == IAP_CMD_ERASE) {
        CHECK(f->prepared); CHECK_EQ_INT(0, frame[1]); CHECK_EQ_INT(2, frame[2]);
        CHECK_EQ_INT(BOOTLOADER_CCLK_KHZ, frame[3]);
        memset(f->flash, 0xff, sizeof f->flash);
        f->erased = true; f->prepared = false;
    } else if (cmd == IAP_CMD_COPY_RAM_TO_FLASH) {
        CHECK(f->prepared && f->erased);
        CHECK_EQ_INT(0x40001000, frame[2]); CHECK_EQ_INT(BOOTLOADER_BLOCK_SIZE, frame[3]);
        CHECK_EQ_INT(BOOTLOADER_CCLK_KHZ, frame[4]);
        CHECK(frame[1] + BOOTLOADER_BLOCK_SIZE <= sizeof f->flash);
        CHECK_EQ_INT(f->writes == 23 ? 0 : (f->writes + 1) * BOOTLOADER_BLOCK_SIZE, frame[1]);
        memcpy(f->flash + frame[1], f->ram, BOOTLOADER_BLOCK_SIZE);
        ++f->writes; f->prepared = false;
    } else if (cmd == IAP_CMD_COMPARE) {
        CHECK_EQ_INT(0, memcmp(f->flash + frame[1], f->ram, BOOTLOADER_BLOCK_SIZE));
        ++f->compares;
    } else { CHECK(false); }
    frame[0] = 0;
}
static void start(void *ctx, uint32_t ms) { struct fake *f = ctx; CHECK_EQ_INT(BOOTLOADER_WATCHDOG_MS, ms); ++f->started; }
static void feed(void *ctx) { ++((struct fake *)ctx)->fed; }
static void mask(void *ctx) { ++((struct fake *)ctx)->masked; }
static void restore(void *ctx) { ++((struct fake *)ctx)->restored; }
static void reset(void *ctx, uint32_t ms, uint32_t reason)
{ struct fake *f = ctx; CHECK_EQ_INT(1000, ms); CHECK_EQ_INT(1, reason); ++f->resets; }
static struct bootloader_update_hal make_hal(struct fake *f)
{
    struct bootloader_update_hal h = { f, { f, call }, read_payload, start, feed, mask, restore, reset,
                                       f->ram, 0x40001000 };
    return h;
}
static void test_success(void)
{
    struct fake f = {0};
    for (size_t i = 0; i < sizeof f.image; ++i) f.image[i] = (uint8_t)i;
    struct bootloader_update_hal h = make_hal(&f);
    CHECK_EQ_INT(BOOTLOADER_UPDATE_OK, bootloader_update_run(&h, sizeof f.image));
    CHECK_EQ_INT(24, f.writes); CHECK_EQ_INT(24, f.compares); CHECK_EQ_INT(1, f.resets);
    CHECK_EQ_INT(1, f.restored); CHECK_EQ_INT(1, f.started); CHECK_EQ_INT(1, f.fed);
    CHECK_EQ_INT(0, memcmp(f.image + 32, f.flash + 32, sizeof f.image - 32));
    uint32_t sum = 0;
    for (unsigned i = 0; i < 32; i += 4)
        sum += (uint32_t)f.flash[i] | (uint32_t)f.flash[i+1] << 8 |
               (uint32_t)f.flash[i+2] << 16 | (uint32_t)f.flash[i+3] << 24;
    CHECK_EQ_INT(0, sum);
}
static void test_abort_paths(void)
{
    for (unsigned n = 1; n <= 74; ++n) {
        struct fake f = {0}; f.fail_call = n;
        struct bootloader_update_hal h = make_hal(&f);
        CHECK(bootloader_update_run(&h, sizeof f.image) != BOOTLOADER_UPDATE_OK);
        CHECK_EQ_INT(n, f.calls); CHECK_EQ_INT(0, f.resets); CHECK_EQ_INT(1, f.restored);
    }
    struct fake f = {0}; struct bootloader_update_hal h = make_hal(&f);
    CHECK_EQ_INT(BOOTLOADER_UPDATE_TOO_SHORT, bootloader_update_run(&h, BOOTLOADER_FLASH_SIZE - 1));
    CHECK_EQ_INT(0, f.calls); CHECK_EQ_INT(0, f.masked);
}
int main(void) { RUN(test_success); RUN(test_abort_paths); return test_report("bootloader_update"); }
