/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "settings/settings_spi_flash.h"

#include <stddef.h>
#include <string.h>

static bool in_range(uint32_t addr, size_t len)
{
    return addr < SETTINGS_SPI_FLASH_LIMIT && len <= SETTINGS_SPI_FLASH_LIMIT - addr;
}

static bool flash_read(void *ctx, uint32_t addr, uint8_t *buf, size_t len)
{
    struct spi_flash *f = ctx;
    if (!in_range(addr, len) || !spi_flash_wait_ready(f)) {
        return false;
    }
    spi_flash_read(f, addr, buf, len);
    return true;
}

static bool flash_erase_sector(void *ctx, uint32_t addr)
{
    struct spi_flash *f = ctx;
    if (!in_range(addr, SPI_FLASH_SECTOR_SIZE)) {
        return false;
    }
    spi_flash_erase_sector(f, addr);
    return spi_flash_wait_ready(f);
}

/* Byte program: write enable + command 0x02 for every byte (0xff included), one busy wait each.
 * Deviation: the range is then read back in 256-byte READ commands and compared, so a protected or unerased
 * destination is reported; v2.95 does not verify. */
static bool flash_program(void *ctx, uint32_t addr, const uint8_t *data, size_t len)
{
    struct spi_flash *f = ctx;
    if (!in_range(addr, len)) {
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        spi_flash_program_byte(f, addr + (uint32_t)i, data[i]);
        if (!spi_flash_wait_ready(f)) {
            return false;
        }
    }
    uint8_t back[256];
    for (size_t done = 0; done < len; done += sizeof back) {
        const size_t n = len - done < sizeof back ? len - done : sizeof back;
        spi_flash_read(f, addr + (uint32_t)done, back, n);
        if (memcmp(back, data + done, n) != 0) {
            return false;
        }
    }
    return true;
}

static void flash_set_write_protect(void *ctx, bool protect)
{
    struct spi_flash *f = ctx;
    spi_flash_write_status(f, protect ? SPI_FLASH_PROTECT_ALL : SPI_FLASH_PROTECT_NONE);
    (void)spi_flash_wait_ready(f);
}

void settings_spi_flash_hal(struct settings_flash_hal *hal, struct spi_flash *flash)
{
    hal->ctx = flash;
    hal->read = flash_read;
    hal->erase_sector = flash_erase_sector;
    hal->program = flash_program;
    hal->set_write_protect = flash_set_write_protect;
}
