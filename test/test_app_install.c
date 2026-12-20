/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host tests for the Phase 3 power-cut safe internal-flash installer. */
#include "test.h"
#include "fake_flash_chip.h"
#include "bootloader/app_install.h"
#include "bootloader/loader_staging.h"
#include "util/crc.h"

enum {
    FAKE_FLASH_SIZE = FLASH_MAP_USER_END,
    FAKE_RAM_ADDR = 0x40001000u,
    BLOCK = APP_INSTALL_BLOCK_SIZE,
};

struct fake_mcu {
    uint8_t flash[FAKE_FLASH_SIZE];
    uint8_t ram[BLOCK];
    bool prepared[FLASH_MAP_SECTORS];
    unsigned iap_calls;
    unsigned erase_calls;
    unsigned copy_calls;
    unsigned compare_calls;
    unsigned fail_at_call;
    uint32_t fail_status;
    uint32_t first_copy_dst;
    uint32_t last_copy_dst;
    bool boot_sector_touched;
    uint8_t below_staging[LOADER_STAGING_BASE];
    bool corrupt_after_copy;
    uint32_t corrupt_addr;
};

static struct fake_mcu mcu;
static struct spi_flash spi;
static uint8_t staged[LOADER_STAGING_SIZE];

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t arm_b(uint32_t from, uint32_t to)
{
    uint32_t off = (to - from - 8u) >> 2;
    return 0xea000000u | (off & 0x00ffffffu);
}

static void fake_flash_read(void *ctx, uint32_t addr, uint8_t *dst, size_t len)
{
    struct fake_mcu *m = ctx;
    CHECK(addr >= APP_INSTALL_BASE);
    CHECK(addr + len <= FAKE_FLASH_SIZE);
    memcpy(dst, m->flash + addr, len);
}

static bool range_blank(const struct fake_mcu *m, uint32_t addr, uint32_t len)
{
    for (uint32_t i = addr; i < addr + len; ++i)
        if (m->flash[i] != 0xff)
            return false;
    return true;
}

static void clear_prepared(struct fake_mcu *m)
{
    memset(m->prepared, 0, sizeof m->prepared);
}

static void fake_iap_call(void *ctx, uint32_t frame[IAP_FRAME_WORDS])
{
    struct fake_mcu *m = ctx;
    ++m->iap_calls;
    if (m->fail_at_call != 0 && m->iap_calls == m->fail_at_call) {
        frame[0] = m->fail_status;
        return;
    }
    const uint32_t cmd = frame[0];
    if (cmd == IAP_CMD_PREPARE) {
        const uint32_t s0 = frame[1], s1 = frame[2];
        if (s0 > s1 || s1 >= FLASH_MAP_SECTORS) {
            frame[0] = IAP_STATUS_INVALID_SECTOR;
            return;
        }
        if (s0 < APP_INSTALL_FIRST_SECTOR) {
            m->boot_sector_touched = true;
            frame[0] = IAP_STATUS_INVALID_SECTOR;
            return;
        }
        for (uint32_t s = s0; s <= s1; ++s)
            m->prepared[s] = true;
        frame[0] = IAP_STATUS_OK;
    } else if (cmd == IAP_CMD_ERASE) {
        const uint32_t s0 = frame[1], s1 = frame[2], cclk = frame[3];
        CHECK_EQ_INT(APP_INSTALL_CCLK_KHZ, cclk);
        if (s0 < APP_INSTALL_FIRST_SECTOR) {
            m->boot_sector_touched = true;
            frame[0] = IAP_STATUS_INVALID_SECTOR;
            return;
        }
        for (uint32_t s = s0; s <= s1; ++s) {
            if (!m->prepared[s]) {
                frame[0] = IAP_STATUS_NOT_PREPARED;
                return;
            }
        }
        for (uint32_t s = s0; s <= s1; ++s)
            memset(m->flash + flash_map_sector_start(s), 0xff, flash_map_sector_size(s));
        clear_prepared(m);
        ++m->erase_calls;
        frame[0] = IAP_STATUS_OK;
    } else if (cmd == IAP_CMD_COPY_RAM_TO_FLASH) {
        const uint32_t dst = frame[1], src = frame[2], len = frame[3], cclk = frame[4];
        CHECK_EQ_INT(FAKE_RAM_ADDR, src);
        CHECK_EQ_INT(BLOCK, len);
        CHECK_EQ_INT(APP_INSTALL_CCLK_KHZ, cclk);
        CHECK_EQ_INT(0, dst % BLOCK);
        uint32_t sec = 0;
        CHECK(flash_map_sector_of(dst, &sec));
        if (sec < APP_INSTALL_FIRST_SECTOR) {
            m->boot_sector_touched = true;
            frame[0] = IAP_STATUS_INVALID_SECTOR;
            return;
        }
        if (!m->prepared[sec]) {
            frame[0] = IAP_STATUS_NOT_PREPARED;
            return;
        }
        if (!range_blank(m, dst, len)) {
            frame[0] = IAP_STATUS_SECTOR_NOT_BLANK;
            return;
        }
        if (m->copy_calls == 0)
            m->first_copy_dst = dst;
        m->last_copy_dst = dst;
        memcpy(m->flash + dst, m->ram, len);
        if (m->corrupt_after_copy && dst == APP_INSTALL_BASE)
            m->flash[m->corrupt_addr] ^= 0x40;
        clear_prepared(m);
        ++m->copy_calls;
        frame[0] = IAP_STATUS_OK;
    } else if (cmd == IAP_CMD_COMPARE) {
        const uint32_t flash_addr = frame[1], ram_addr = frame[2], len = frame[3];
        CHECK_EQ_INT(FAKE_RAM_ADDR, ram_addr);
        CHECK_EQ_INT(BLOCK, len);
        ++m->compare_calls;
        for (uint32_t i = 0; i < len; ++i) {
            if (m->flash[flash_addr + i] != m->ram[i]) {
                frame[0] = IAP_STATUS_COMPARE_ERROR;
                frame[1] = i;
                return;
            }
        }
        frame[0] = IAP_STATUS_OK;
    } else {
        CHECK(false);
    }
}

static struct app_install_hal make_hal(void)
{
    struct app_install_hal hal = {
        &mcu,
        {&mcu, fake_iap_call},
        fake_flash_read,
        mcu.ram,
        FAKE_RAM_ADDR,
        APP_INSTALL_CCLK_KHZ,
    };
    return hal;
}

static void reset_env(uint16_t id)
{
    memset(&mcu, 0, sizeof mcu);
    memset(mcu.flash, 0xaa, APP_INSTALL_BASE);           /* bootloader sentinel */
    memset(mcu.flash + APP_INSTALL_BASE, 0x55, FAKE_FLASH_SIZE - APP_INSTALL_BASE);  /* old app */
    chip_reset();
    chip.id = id;
    for (uint32_t i = 0; i < LOADER_STAGING_BASE; ++i)
        chip.mem[i] = (uint8_t)(i * 17u + 3u);
    memcpy(mcu.below_staging, chip.mem, sizeof mcu.below_staging);
    spi_flash_construct(&spi, &chip_hal);
    spi.max_polls = 100;
}

static uint32_t stage_payload(uint32_t payload_len, uint8_t type, uint32_t reset_target, uint32_t magic)
{
    uint32_t total = payload_len + LOADER_HEADER_SIZE;
    for (uint32_t i = 0; i < payload_len; ++i)
        staged[LOADER_HEADER_SIZE + i] = (uint8_t)(i * 29u + 11u);
    if (payload_len >= 4)
        put_le32(&staged[LOADER_HEADER_SIZE], arm_b(APP_INSTALL_BASE, reset_target));
    if (payload_len >= BOOT_APP_HEAD_WORDS * 4)
        put_le32(&staged[LOADER_HEADER_SIZE + BOOT_APP_MAGIC_INDEX * 4], magic);
    uint32_t crc = crc32_update(0, &staged[LOADER_HEADER_SIZE], payload_len);
    put_be32(&staged[0], total);
    put_be32(&staged[4], crc);
    put_be32(&staged[8], 1556951547u);
    staged[12] = type;
    staged[13] = 0;
    staged[14] = 0;
    staged[15] = 0;
    memcpy(&chip.mem[LOADER_STAGING_BASE], staged, total);
    return crc;
}

static bool bootloader_untouched(void)
{
    for (uint32_t i = 0; i < APP_INSTALL_BASE; ++i)
        if (mcu.flash[i] != 0xaa)
            return false;
    return !mcu.boot_sector_touched;
}

static bool settings_untouched(void)
{
    return memcmp(mcu.below_staging, chip.mem, sizeof mcu.below_staging) == 0;
}

static void happy_path_multi_sector(void)
{
    reset_env(SPI_FLASH_ID_SST25VF016B);
    /* 24 KiB + 37 bytes spans 4 KiB sectors 3..7 and 32 KiB sector 8, non-multiple of 256. */
    const uint32_t payload_len = 24 * 1024 + 37;
    const uint32_t expected_crc = stage_payload(payload_len, LOADER_TYPE_APPLICATION, 0x4000, BOOT_APP_MAGIC);
    struct app_install_hal hal = make_hal();
    struct app_install_verdict v = app_install_run(&hal, &spi);
    CHECK_EQ_INT(APP_INSTALL_OK, v.result);
    CHECK_EQ_INT(payload_len, v.a);
    CHECK_EQ_INT(expected_crc, v.b);
    CHECK_EQ_INT(2, mcu.erase_calls);
    CHECK_EQ_INT(APP_INSTALL_BASE + BLOCK, mcu.first_copy_dst);
    CHECK_EQ_INT(APP_INSTALL_BASE, mcu.last_copy_dst);
    CHECK_EQ_INT((payload_len + BLOCK - 1) / BLOCK, mcu.copy_calls);
    CHECK_EQ_INT(mcu.copy_calls, mcu.compare_calls);
    CHECK(memcmp(mcu.flash + APP_INSTALL_BASE, &staged[LOADER_HEADER_SIZE], payload_len) == 0);
    CHECK(range_blank(&mcu, APP_INSTALL_BASE + payload_len, FAKE_FLASH_SIZE - (APP_INSTALL_BASE + payload_len)));
    CHECK(bootloader_untouched());
    CHECK(settings_untouched());
    /* Staging header sector erased and chip re-protected. */
    for (uint32_t i = 0; i < 0x1000; ++i)
        CHECK_EQ_INT(0xff, chip.mem[LOADER_STAGING_BASE + i]);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
}

static void single_block_payload(void)
{
    reset_env(SPI_FLASH_ID_SPANSION);
    const uint32_t payload_len = 64;
    const uint32_t expected_crc = stage_payload(payload_len, LOADER_TYPE_APPLICATION, 0x3100, BOOT_APP_MAGIC);
    struct app_install_hal hal = make_hal();
    struct app_install_verdict v = app_install_run(&hal, &spi);
    CHECK_EQ_INT(APP_INSTALL_OK, v.result);
    CHECK_EQ_INT(payload_len, v.a);
    CHECK_EQ_INT(expected_crc, v.b);
    CHECK_EQ_INT(1, mcu.copy_calls);
    CHECK_EQ_INT(APP_INSTALL_BASE, mcu.first_copy_dst);
    CHECK_EQ_INT(APP_INSTALL_BASE, mcu.last_copy_dst);
    CHECK(memcmp(mcu.flash + APP_INSTALL_BASE, &staged[LOADER_HEADER_SIZE], payload_len) == 0);
    CHECK(range_blank(&mcu, APP_INSTALL_BASE + payload_len, FAKE_FLASH_SIZE - (APP_INSTALL_BASE + payload_len)));
    CHECK(bootloader_untouched());
}

static void preflight_refusals_touch_nothing(void)
{
    struct app_install_hal hal = make_hal();

    /* Unknown flash ID */
    reset_env(0x1234);
    stage_payload(512, LOADER_TYPE_APPLICATION, 0x4000, BOOT_APP_MAGIC);
    struct app_install_verdict v = app_install_run(&hal, &spi);
    CHECK_EQ_INT(APP_INSTALL_STAGING_INVALID, v.result);
    CHECK_EQ_INT(0, mcu.iap_calls);
    CHECK_EQ_INT(0, chip.erases);

    /* Wrong file type (0x24 bootloader) */
    reset_env(SPI_FLASH_ID_SST25VF016B);
    stage_payload(512, 0x24, 0x4000, BOOT_APP_MAGIC);
    v = app_install_run(&hal, &spi);
    CHECK_EQ_INT(APP_INSTALL_STAGING_INVALID, v.result);
    CHECK_EQ_INT(0, mcu.iap_calls);
    CHECK_EQ_INT(0, chip.erases);

    /* CRC mismatch */
    reset_env(SPI_FLASH_ID_SST25VF016B);
    stage_payload(512, LOADER_TYPE_APPLICATION, 0x4000, BOOT_APP_MAGIC);
    chip.mem[LOADER_STAGING_BASE + LOADER_HEADER_SIZE + 40] ^= 0xff;
    v = app_install_run(&hal, &spi);
    CHECK_EQ_INT(APP_INSTALL_STAGING_INVALID, v.result);
    CHECK_EQ_INT(0, mcu.iap_calls);
    CHECK_EQ_INT(0, chip.erases);

    /* Payload exceeds internal user flash (0x7b001) */
    reset_env(SPI_FLASH_ID_SST25VF016B);
    stage_payload(APP_INSTALL_MAX_PAYLOAD + 1, LOADER_TYPE_APPLICATION, 0x4000, BOOT_APP_MAGIC);
    v = app_install_run(&hal, &spi);
    CHECK_EQ_INT(APP_INSTALL_TOO_LARGE, v.result);
    CHECK_EQ_INT(0, mcu.iap_calls);
    CHECK_EQ_INT(0, chip.erases);

    /* Bad reset branch */
    reset_env(SPI_FLASH_ID_SST25VF016B);
    stage_payload(512, LOADER_TYPE_APPLICATION, 0x2000, BOOT_APP_MAGIC);
    v = app_install_run(&hal, &spi);
    CHECK_EQ_INT(APP_INSTALL_BAD_HEAD, v.result);
    CHECK_EQ_INT(0, mcu.iap_calls);
    CHECK_EQ_INT(0, chip.erases);

    /* Missing magic at +0x20 */
    reset_env(SPI_FLASH_ID_SST25VF016B);
    stage_payload(512, LOADER_TYPE_APPLICATION, 0x4000, 0xdeadbeefu);
    v = app_install_run(&hal, &spi);
    CHECK_EQ_INT(APP_INSTALL_BAD_HEAD, v.result);
    CHECK_EQ_INT(0, mcu.iap_calls);
    CHECK_EQ_INT(0, chip.erases);

    /* Payload shorter than HEAD_BYTES (36): stale bytes past payload_len must not satisfy boot_app_check */
    reset_env(SPI_FLASH_ID_SST25VF016B);
    put_le32(&chip.mem[LOADER_STAGING_BASE + LOADER_HEADER_SIZE + BOOT_APP_MAGIC_INDEX * 4], BOOT_APP_MAGIC);
    stage_payload(32, LOADER_TYPE_APPLICATION, 0x4000, BOOT_APP_MAGIC);
    v = app_install_run(&hal, &spi);
    CHECK_EQ_INT(APP_INSTALL_BAD_HEAD, v.result);
    CHECK_EQ_INT(32, v.a);
    CHECK_EQ_INT(BOOT_APP_HEAD_WORDS * 4, v.b);
    CHECK_EQ_INT(0, mcu.iap_calls);
    CHECK_EQ_INT(0, chip.erases);
}

static void iap_failures_erase_head_and_keep_staging(void)
{
    /* 1024-byte payload = 4 blocks:
     * calls 1..2: prep/erase sector 3
     * calls 3..4: prep/erase sectors 4..27
     * calls 5..7, 8..10, 11..13: prep/copy/compare blocks 1, 2, 3
     * calls 14..16: prep/copy/compare block 0 */
    const unsigned fail_calls[] = {1, 2, 3, 4, 5, 6, 7, 14, 15, 16};
    const enum app_install_result expected[] = {
        APP_INSTALL_IAP_PREPARE, APP_INSTALL_IAP_ERASE,
        APP_INSTALL_IAP_PREPARE, APP_INSTALL_IAP_ERASE,
        APP_INSTALL_IAP_PREPARE, APP_INSTALL_IAP_COPY, APP_INSTALL_IAP_COMPARE,
        APP_INSTALL_IAP_PREPARE, APP_INSTALL_IAP_COPY, APP_INSTALL_IAP_COMPARE,
    };
    struct app_install_hal hal = make_hal();
    for (unsigned i = 0; i < sizeof fail_calls / sizeof fail_calls[0]; ++i) {
        reset_env(SPI_FLASH_ID_SST25VF016B);
        stage_payload(1024, LOADER_TYPE_APPLICATION, 0x4000, BOOT_APP_MAGIC);
        mcu.fail_at_call = fail_calls[i];
        mcu.fail_status = IAP_STATUS_BUSY;
        struct app_install_verdict v = app_install_run(&hal, &spi);
        CHECK_EQ_INT(expected[i], v.result);
        CHECK_EQ_INT(IAP_STATUS_BUSY, v.b);
        if (fail_calls[i] >= 2)
            CHECK(range_blank(&mcu, APP_INSTALL_BASE, 0x1000));
        /* Staging header must still be intact for next-boot recovery (T3). */
        CHECK(memcmp(&chip.mem[LOADER_STAGING_BASE], staged, 16) == 0);
        CHECK_EQ_INT(0, chip.erases);
        CHECK(bootloader_untouched());
    }
}

static void internal_crc_mismatch_erases_head_and_keeps_staging(void)
{
    reset_env(SPI_FLASH_ID_SST25VF016B);
    stage_payload(1024, LOADER_TYPE_APPLICATION, 0x4000, BOOT_APP_MAGIC);
    mcu.corrupt_after_copy = true;
    mcu.corrupt_addr = APP_INSTALL_BASE + 512;
    struct app_install_hal hal = make_hal();
    struct app_install_verdict v = app_install_run(&hal, &spi);
    CHECK_EQ_INT(APP_INSTALL_VERIFY_CRC, v.result);
    CHECK(range_blank(&mcu, APP_INSTALL_BASE, 0x1000));
    CHECK(memcmp(&chip.mem[LOADER_STAGING_BASE], staged, 16) == 0);
    CHECK_EQ_INT(0, chip.erases);
    CHECK(bootloader_untouched());
}

static void retire_failure_is_reported(void)
{
    reset_env(SPI_FLASH_ID_SST25VF016B);
    stage_payload(1024, LOADER_TYPE_APPLICATION, 0x4000, BOOT_APP_MAGIC);
    chip.wp = true;
    struct app_install_hal hal = make_hal();
    struct app_install_verdict v = app_install_run(&hal, &spi);
    CHECK_EQ_INT(APP_INSTALL_RETIRE_FAILED, v.result);
    CHECK(memcmp(mcu.flash + APP_INSTALL_BASE, &staged[LOADER_HEADER_SIZE], 1024) == 0);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
    CHECK(bootloader_untouched());
}

int main(void)
{
    RUN(happy_path_multi_sector);
    RUN(single_block_payload);
    RUN(preflight_refusals_touch_nothing);
    RUN(iap_failures_erase_head_and_keep_staging);
    RUN(internal_crc_mismatch_erases_head_and_keeps_staging);
    RUN(retire_failure_is_reported);
    return test_report("app_install");
}
