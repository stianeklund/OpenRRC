/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "iap.h"
#include <stddef.h>

bool iap_sector_of(uint32_t flash_addr, uint32_t *sector)
{
    if (sector == NULL || flash_addr >= IAP_BOOT_SECTOR_BYTES)
        return false;
    *sector = flash_addr >> 12;
    return true;
}

uint32_t iap_sector_start(uint32_t sector)
{
    return sector < 3 ? sector << 12 : UINT32_MAX;
}

uint32_t iap_sector_size(uint32_t sector)
{
    return sector < 3 ? 0x1000u : 0;
}

static uint32_t run(const struct iap_hal *hal, uint32_t frame[IAP_FRAME_WORDS])
{
    hal->call(hal->ctx, frame);
    return frame[0];
}

uint32_t iap_prepare(const struct iap_hal *hal, uint32_t first_sector, uint32_t last_sector)
{
    uint32_t frame[IAP_FRAME_WORDS] = { IAP_CMD_PREPARE, first_sector, last_sector, 0, 0 };
    return run(hal, frame);
}

uint32_t iap_erase(const struct iap_hal *hal, uint32_t first_sector, uint32_t last_sector, uint32_t cclk_khz)
{
    uint32_t frame[IAP_FRAME_WORDS] = { IAP_CMD_ERASE, first_sector, last_sector, cclk_khz, 0 };
    return run(hal, frame);
}

uint32_t iap_copy(const struct iap_hal *hal, uint32_t flash_dst, uint32_t ram_src, uint32_t len, uint32_t cclk_khz)
{
    uint32_t frame[IAP_FRAME_WORDS] = { IAP_CMD_COPY_RAM_TO_FLASH, flash_dst, ram_src, len, cclk_khz };
    return run(hal, frame);
}

uint32_t iap_compare(const struct iap_hal *hal, uint32_t flash_addr, uint32_t ram_addr, uint32_t len,
                     uint32_t *mismatch_offset)
{
    uint32_t frame[IAP_FRAME_WORDS] = { IAP_CMD_COMPARE, flash_addr, ram_addr, len, 0 };
    uint32_t status = run(hal, frame);
    if (mismatch_offset != NULL)
        *mismatch_offset = frame[1];
    return status;
}
