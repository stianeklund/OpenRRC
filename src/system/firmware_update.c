/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "firmware_update.h"

void firmware_update_arm(struct firmware_update *state, bool bootloader)
{
    state->action = bootloader ? FW_UPDATE_BOOTLOADER : FW_UPDATE_APPLICATION;
    state->countdown = bootloader ? 3 : 4;
}

void firmware_update_tick(struct firmware_update *state, const struct firmware_update_hal *hal)
{
    if (state->countdown == 0 || --state->countdown != 0)
        return;
    if (state->action == FW_UPDATE_APPLICATION)
        hal->reset_after(hal->ctx, 10, 2);
    else if (state->action == FW_UPDATE_BOOTLOADER)
        hal->replace_bootloader(hal->ctx);
}

static bool erase_range(struct spi_flash *flash, uint32_t first, uint32_t end)
{
    for (uint32_t addr = first; addr < end; addr += SPI_FLASH_SECTOR_SIZE) {
        spi_flash_erase_sector(flash, addr);
        if (!spi_flash_wait_ready(flash))
            return false;
    }
    return true;
}

static void reprotect(struct spi_flash *flash)
{
    spi_flash_write_disable(flash);
    spi_flash_write_status(flash, SPI_FLASH_PROTECT_ALL);
}

bool firmware_update_erase_staging(struct spi_flash *flash)
{
    bool ok;
    spi_flash_write_status(flash, SPI_FLASH_PROTECT_NONE);
    ok = erase_range(flash, 0x180000, 0x181000);
    for (uint32_t i = 0; ok && i < 16; ++i) {
        spi_flash_program_byte(flash, 0x180000 + i, 0xff);
        ok = spi_flash_wait_ready(flash);
    }
    reprotect(flash);
    return ok;
}

bool firmware_update_erase_profiles(struct spi_flash *flash)
{
    spi_flash_write_status(flash, SPI_FLASH_PROTECT_NONE);
    bool ok = erase_range(flash, 0x101000, 0x116000) &&
              erase_range(flash, 0x160000, 0x16a000);
    reprotect(flash);
    return ok;
}

void firmware_update_patch_vectors(uint8_t block[32])
{
    uint32_t sum = 0;
    for (unsigned i = 0; i < 32; i += 4) {
        if (i == 20)
            continue;
        sum += (uint32_t)block[i] | (uint32_t)block[i + 1] << 8 |
               (uint32_t)block[i + 2] << 16 | (uint32_t)block[i + 3] << 24;
    }
    uint32_t value = 0u - sum;
    for (unsigned i = 0; i < 4; ++i)
        block[20 + i] = (uint8_t)(value >> (i * 8));
}
