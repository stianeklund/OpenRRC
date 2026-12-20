/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "spi_flash.h"

#include <string.h>

static void exchange_one(struct spi_flash *f, uint8_t *buf, size_t len)
{
    f->hal.select(f->hal.ctx, true);
    f->hal.exchange(f->hal.ctx, buf, len);
    f->hal.select(f->hal.ctx, false);
}

static void command_with_address(struct spi_flash *f, uint8_t cmd, uint32_t addr)
{
    uint8_t frame[4] = {cmd, (uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr};
    exchange_one(f, frame, sizeof frame);
}

void spi_flash_construct(struct spi_flash *f, const struct spi_flash_hal *hal)
{
    memset(f, 0, sizeof *f);
    f->hal = *hal;
}

void spi_flash_set_read_only(struct spi_flash *f, bool read_only)
{
    f->read_only = read_only;
}

uint8_t spi_flash_read_status(struct spi_flash *f)
{
    uint8_t frame[2] = {SPI_FLASH_CMD_RDSR, 0};
    exchange_one(f, frame, sizeof frame);
    return frame[1];
}

bool spi_flash_busy(struct spi_flash *f)
{
    return (spi_flash_read_status(f) & SPI_FLASH_STATUS_BUSY) != 0;
}

bool spi_flash_wait_ready(struct spi_flash *f)
{
    uint32_t polls = f->max_polls != 0 ? f->max_polls : SPI_FLASH_DEFAULT_MAX_POLLS;
    while (spi_flash_busy(f)) {
        if (polls-- == 0)
            return false;
        if (f->hal.idle != NULL)
            f->hal.idle(f->hal.ctx);
    }
    return true;
}

uint16_t spi_flash_read_id(struct spi_flash *f)
{
    uint8_t frame[6] = {SPI_FLASH_CMD_READ_ID, 0, 0, 0, 0, 0};
    exchange_one(f, frame, sizeof frame);
    return (uint16_t)((frame[4] << 8) | frame[5]);
}

void spi_flash_write_enable(struct spi_flash *f)
{
    if (f->read_only)
        return;
    uint8_t cmd = SPI_FLASH_CMD_WREN;
    exchange_one(f, &cmd, 1);
}

void spi_flash_write_disable(struct spi_flash *f)
{
    uint8_t cmd = SPI_FLASH_CMD_WRDI;
    exchange_one(f, &cmd, 1);
}

static uint8_t read_register(struct spi_flash *f, uint8_t cmd)
{
    uint8_t frame[2] = {cmd, 0};
    exchange_one(f, frame, sizeof frame);
    return frame[1];
}

void spi_flash_write_status(struct spi_flash *f, uint8_t value)
{
    if (f->read_only && value != SPI_FLASH_PROTECT_ALL)
        return;
    uint8_t ewsr = SPI_FLASH_CMD_EWSR;
    exchange_one(f, &ewsr, 1);
    if (f->id == SPI_FLASH_ID_SPANSION) {
        uint8_t frame[4] = {SPI_FLASH_CMD_WRSR, value, f->reg_35, f->reg_33};
        exchange_one(f, frame, sizeof frame);
    } else {
        uint8_t frame[2] = {SPI_FLASH_CMD_WRSR, value};
        exchange_one(f, frame, sizeof frame);
    }
}

bool spi_flash_init(struct spi_flash *f)
{
    spi_flash_write_disable(f);
    f->id = spi_flash_read_id(f);
    switch (f->id) {
    case SPI_FLASH_ID_SPANSION:
        f->reg_35 = read_register(f, SPI_FLASH_CMD_RDSR2);
        f->reg_33 = read_register(f, SPI_FLASH_CMD_REG_33);
        return true;
    case SPI_FLASH_ID_SST25VF016B:
    case SPI_FLASH_ID_SST25VF040B:
    case SPI_FLASH_ID_SST25VF080B:
        return true;
    default:
        return false;
    }
}

bool spi_flash_start(struct spi_flash *f)
{
    if (f->hal.bus_init != NULL)
        (void)f->hal.bus_init(f->hal.ctx);
    if (spi_flash_init(f))
        return true;
    if (f->hal.log != NULL)
        f->hal.log(f->hal.ctx, LOG_TAG(LOG_FLASH, LOG_ERROR), "flash: serial flash does not respond");
    return false;
}

void spi_flash_read(struct spi_flash *f, uint32_t addr, uint8_t *buf, size_t len)
{
    uint8_t head[4] = {SPI_FLASH_CMD_READ, (uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr};
    f->hal.select(f->hal.ctx, true);
    f->hal.exchange(f->hal.ctx, head, sizeof head);
    f->hal.exchange(f->hal.ctx, buf, len);
    f->hal.select(f->hal.ctx, false);
}

uint8_t spi_flash_read_byte(struct spi_flash *f, uint32_t addr)
{
    uint8_t value = 0;
    spi_flash_read(f, addr, &value, 1);
    return value;
}

void spi_flash_program_byte(struct spi_flash *f, uint32_t addr, uint8_t value)
{
    if (f->read_only)
        return;
    uint8_t frame[5] = {SPI_FLASH_CMD_PROGRAM_BYTE, (uint8_t)(addr >> 16), (uint8_t)(addr >> 8),
                        (uint8_t)addr, value};
    spi_flash_write_enable(f);
    exchange_one(f, frame, sizeof frame);
}

void spi_flash_chip_erase(struct spi_flash *f)
{
    if (f->read_only)
        return;
    uint8_t cmd = SPI_FLASH_CMD_CHIP_ERASE;
    spi_flash_write_enable(f);
    exchange_one(f, &cmd, 1);
}

void spi_flash_erase_sector(struct spi_flash *f, uint32_t addr)
{
    if (f->read_only)
        return;
    spi_flash_write_enable(f);
    command_with_address(f, SPI_FLASH_CMD_SECTOR_ERASE_4K, addr);
}

void spi_flash_erase_block64(struct spi_flash *f, uint32_t addr)
{
    if (f->read_only)
        return;
    spi_flash_write_enable(f);
    command_with_address(f, SPI_FLASH_CMD_BLOCK_ERASE_64K, addr);
}
