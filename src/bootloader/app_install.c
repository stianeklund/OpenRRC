/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app_install.h"

#include <string.h>

#include "bootloader/loader_staging.h"
#include "util/crc.h"

enum {
    CRC_CHUNK = 64,
    HEAD_BYTES = BOOT_APP_HEAD_WORDS * 4,
};

static struct app_install_verdict verdict(enum app_install_result result, uint32_t a, uint32_t b)
{
    return (struct app_install_verdict){result, a, b};
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void erase_head_sector(const struct app_install_hal *hal)
{
    if (iap_prepare(&hal->iap, APP_INSTALL_FIRST_SECTOR, APP_INSTALL_FIRST_SECTOR) == IAP_STATUS_OK)
        (void)iap_erase(&hal->iap, APP_INSTALL_FIRST_SECTOR, APP_INSTALL_FIRST_SECTOR, hal->cclk_khz);
}

static struct app_install_verdict fail_and_erase_head(const struct app_install_hal *hal,
                                                      enum app_install_result result, uint32_t a, uint32_t b)
{
    erase_head_sector(hal);
    return verdict(result, a, b);
}

static struct app_install_verdict program_block(const struct app_install_hal *hal, struct spi_flash *flash,
                                                uint32_t offset, uint32_t payload_len)
{
    const uint32_t dst = APP_INSTALL_BASE + offset;
    uint32_t sector = 0;
    if (!flash_map_sector_of(dst, &sector) || sector < APP_INSTALL_FIRST_SECTOR)
        return verdict(APP_INSTALL_IAP_PREPARE, sector, IAP_STATUS_INVALID_SECTOR);

    const uint32_t n = payload_len - offset < APP_INSTALL_BLOCK_SIZE
                           ? payload_len - offset
                           : APP_INSTALL_BLOCK_SIZE;
    memset(hal->ram_buf, 0xff, APP_INSTALL_BLOCK_SIZE);
    spi_flash_read(flash, LOADER_STAGING_BASE + LOADER_HEADER_SIZE + offset, hal->ram_buf, n);

    uint32_t st = iap_prepare(&hal->iap, sector, sector);
    if (st != IAP_STATUS_OK)
        return verdict(APP_INSTALL_IAP_PREPARE, sector, st);
    st = iap_copy(&hal->iap, dst, hal->ram_addr, APP_INSTALL_BLOCK_SIZE, hal->cclk_khz);
    if (st != IAP_STATUS_OK)
        return verdict(APP_INSTALL_IAP_COPY, dst, st);
    uint32_t mismatch = 0;
    st = iap_compare(&hal->iap, dst, hal->ram_addr, APP_INSTALL_BLOCK_SIZE, &mismatch);
    if (st != IAP_STATUS_OK)
        return verdict(APP_INSTALL_IAP_COMPARE, dst, st);
    return verdict(APP_INSTALL_OK, 0, 0);
}

struct app_install_verdict app_install_run(const struct app_install_hal *hal, struct spi_flash *flash)
{
    const struct loader_verdict sv = loader_staging_check(flash);
    if (sv.result != LOADER_OK)
        return verdict(APP_INSTALL_STAGING_INVALID, (uint32_t)sv.result, sv.a);

    const uint32_t payload_len = sv.a - LOADER_HEADER_SIZE;
    const uint32_t expected_crc = sv.b;
    if (payload_len > APP_INSTALL_MAX_PAYLOAD)
        return verdict(APP_INSTALL_TOO_LARGE, payload_len, APP_INSTALL_MAX_PAYLOAD);
    if (payload_len < HEAD_BYTES)
        return verdict(APP_INSTALL_BAD_HEAD, payload_len, HEAD_BYTES);

    uint8_t head_bytes[HEAD_BYTES];
    uint32_t head[BOOT_APP_HEAD_WORDS];
    spi_flash_read(flash, LOADER_STAGING_BASE + LOADER_HEADER_SIZE, head_bytes, sizeof head_bytes);
    for (unsigned i = 0; i < BOOT_APP_HEAD_WORDS; ++i)
        head[i] = le32(&head_bytes[i * 4]);
    if (!boot_app_check(head))
        return verdict(APP_INSTALL_BAD_HEAD, head[0], head[BOOT_APP_MAGIC_INDEX]);

    uint32_t first_sector = 0;
    if (!flash_map_sector_of(APP_INSTALL_BASE, &first_sector) || first_sector != APP_INSTALL_FIRST_SECTOR)
        return verdict(APP_INSTALL_IAP_PREPARE, first_sector, IAP_STATUS_INVALID_SECTOR);

    /* Erase head sector first so a power cut cannot leave a half-written image looking bootable. */
    uint32_t st = iap_prepare(&hal->iap, APP_INSTALL_FIRST_SECTOR, APP_INSTALL_FIRST_SECTOR);
    if (st != IAP_STATUS_OK)
        return fail_and_erase_head(hal, APP_INSTALL_IAP_PREPARE, APP_INSTALL_FIRST_SECTOR, st);
    st = iap_erase(&hal->iap, APP_INSTALL_FIRST_SECTOR, APP_INSTALL_FIRST_SECTOR, hal->cclk_khz);
    if (st != IAP_STATUS_OK)
        return fail_and_erase_head(hal, APP_INSTALL_IAP_ERASE, APP_INSTALL_FIRST_SECTOR, st);

    /* Erase the rest of user flash (sectors 4..27) so no stale tail survives from an older image. */
    const uint32_t second_sector = APP_INSTALL_FIRST_SECTOR + 1;
    st = iap_prepare(&hal->iap, second_sector, APP_INSTALL_LAST_SECTOR);
    if (st != IAP_STATUS_OK)
        return fail_and_erase_head(hal, APP_INSTALL_IAP_PREPARE, second_sector, st);
    st = iap_erase(&hal->iap, second_sector, APP_INSTALL_LAST_SECTOR, hal->cclk_khz);
    if (st != IAP_STATUS_OK)
        return fail_and_erase_head(hal, APP_INSTALL_IAP_ERASE, second_sector, st);

    /* Program blocks 1..N-1 ascending. */
    for (uint32_t off = APP_INSTALL_BLOCK_SIZE; off < payload_len; off += APP_INSTALL_BLOCK_SIZE) {
        const struct app_install_verdict pv = program_block(hal, flash, off, payload_len);
        if (pv.result != APP_INSTALL_OK)
            return fail_and_erase_head(hal, pv.result, pv.a, pv.b);
    }

    /* Program block 0 (entry branch and magic) last. */
    const struct app_install_verdict pv0 = program_block(hal, flash, 0, payload_len);
    if (pv0.result != APP_INSTALL_OK)
        return fail_and_erase_head(hal, pv0.result, pv0.a, pv0.b);

    /* Verify CRC-32 over internal flash, not just the serial staging copy. */
    uint32_t crc = 0;
    uint8_t chunk[CRC_CHUNK];
    for (uint32_t done = 0; done < payload_len; done += CRC_CHUNK) {
        const uint32_t n = payload_len - done < CRC_CHUNK ? payload_len - done : CRC_CHUNK;
        hal->flash_read(hal->ctx, APP_INSTALL_BASE + done, chunk, n);
        crc = crc32_update(crc, chunk, n);
    }
    if (crc != expected_crc)
        return fail_and_erase_head(hal, APP_INSTALL_VERIFY_CRC, expected_crc, crc);

    /* Retire the staged header so the next boot does not reinstall. */
    const struct loader_verdict rv = loader_staging_retire(flash);
    if (rv.result != LOADER_OK)
        return verdict(APP_INSTALL_RETIRE_FAILED, (uint32_t)rv.result, rv.a);

    return verdict(APP_INSTALL_OK, payload_len, expected_crc);
}
