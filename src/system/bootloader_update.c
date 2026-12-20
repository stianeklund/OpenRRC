/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "bootloader_update.h"
#include "firmware_update.h"

static enum bootloader_update_result write_block(const struct bootloader_update_hal *hal, uint32_t offset,
                                                 uint32_t last_sector)
{
    if (iap_prepare(&hal->iap, 0, last_sector) != IAP_STATUS_OK)
        return BOOTLOADER_UPDATE_PREPARE_FAILED;
    if (iap_copy(&hal->iap, offset, hal->block_addr, BOOTLOADER_BLOCK_SIZE, BOOTLOADER_CCLK_KHZ) != IAP_STATUS_OK)
        return BOOTLOADER_UPDATE_COPY_FAILED;
    if (iap_compare(&hal->iap, offset, hal->block_addr, BOOTLOADER_BLOCK_SIZE, NULL) != IAP_STATUS_OK)
        return BOOTLOADER_UPDATE_COMPARE_FAILED;
    return BOOTLOADER_UPDATE_OK;
}

static enum bootloader_update_result replace(const struct bootloader_update_hal *hal, uint32_t last_sector)
{
    if (iap_prepare(&hal->iap, 0, last_sector) != IAP_STATUS_OK)
        return BOOTLOADER_UPDATE_PREPARE_FAILED;
    if (iap_erase(&hal->iap, 0, last_sector, BOOTLOADER_CCLK_KHZ) != IAP_STATUS_OK)
        return BOOTLOADER_UPDATE_ERASE_FAILED;

    for (uint32_t offset = BOOTLOADER_BLOCK_SIZE; offset < BOOTLOADER_FLASH_SIZE; offset += BOOTLOADER_BLOCK_SIZE) {
        hal->read_payload(hal->ctx, offset, hal->block, BOOTLOADER_BLOCK_SIZE);
        enum bootloader_update_result r = write_block(hal, offset, last_sector);
        if (r != BOOTLOADER_UPDATE_OK)
            return r;
    }

    /* Block 0 holds the reset vector and the ROM checksum word, so it goes in last. */
    hal->read_payload(hal->ctx, 0, hal->block, BOOTLOADER_BLOCK_SIZE);
    firmware_update_patch_vectors(hal->block);
    return write_block(hal, 0, last_sector);
}

enum bootloader_update_result bootloader_update_run(const struct bootloader_update_hal *hal, uint32_t payload_len)
{
    uint32_t last_sector;
    if (payload_len < BOOTLOADER_FLASH_SIZE || !iap_sector_of(BOOTLOADER_FLASH_SIZE - 1, &last_sector))
        return BOOTLOADER_UPDATE_TOO_SHORT;

    hal->watchdog_start(hal->ctx, BOOTLOADER_WATCHDOG_MS);
    hal->watchdog_feed(hal->ctx);
    hal->irq_mask(hal->ctx);
    enum bootloader_update_result r = replace(hal, last_sector);
    hal->irq_restore(hal->ctx);
    if (r == BOOTLOADER_UPDATE_OK)
        hal->reset_after(hal->ctx, BOOTLOADER_RESET_DELAY_MS, BOOTLOADER_RESET_REASON);
    return r;
}
