/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Serial flash command layer of the RRC-1258, on top of the SPI0 byte exchange.
 *
 * The device is a JEDEC style 25-series flash (SST25VF or Spansion S25FL) on SPI0, chip select 2.
 * It holds the settings, the five profiles and the staged firmware image. All access goes through
 * `struct spi_flash_hal`: one chip select line and a full-duplex byte exchange. Nothing here blocks
 * except spi_flash_wait_ready(), which polls the busy bit through the `idle` hook for a bounded number of polls. */
#ifndef RRC_IO_SPI_FLASH_H
#define RRC_IO_SPI_FLASH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum spi_flash_cmd {
    SPI_FLASH_CMD_WRSR = 0x01,
    SPI_FLASH_CMD_PROGRAM_BYTE = 0x02,
    SPI_FLASH_CMD_READ = 0x03,
    SPI_FLASH_CMD_WRDI = 0x04,
    SPI_FLASH_CMD_RDSR = 0x05,
    SPI_FLASH_CMD_WREN = 0x06,
    SPI_FLASH_CMD_SECTOR_ERASE_4K = 0x20,
    SPI_FLASH_CMD_REG_33 = 0x33,   /* read on 0x0114 parts only; meaning not established */
    SPI_FLASH_CMD_RDSR2 = 0x35,    /* second status/configuration register of 0x0114 parts */
    SPI_FLASH_CMD_EWSR = 0x50,
    SPI_FLASH_CMD_CHIP_ERASE = 0x60,
    SPI_FLASH_CMD_READ_ID = 0x90,
    SPI_FLASH_CMD_BLOCK_ERASE_64K = 0xd8,
};

enum {
    SPI_FLASH_STATUS_BUSY = 0x01,
    SPI_FLASH_PROTECT_ALL = 0x1c,  /* BP0|BP1|BP2 in the status register */
    SPI_FLASH_PROTECT_NONE = 0x00,
    SPI_FLASH_SECTOR_SIZE = 0x1000,
    SPI_FLASH_ID_SST25VF016B = 0xbf41,
    SPI_FLASH_ID_SST25VF040B = 0xbf8d,
    SPI_FLASH_ID_SST25VF080B = 0xbf8e,
    SPI_FLASH_ID_SPANSION = 0x0114, /* needs the extra status registers in write_status */
    SPI_FLASH_DEFAULT_MAX_POLLS = 1000000,
};

struct spi_flash_hal {
    void *ctx;
    bool (*bus_init)(void *ctx);                    /* SPI0 set-up; may be NULL */
    void (*select)(void *ctx, bool asserted);       /* chip select 2: assert = pin low */
    void (*exchange)(void *ctx, uint8_t *buf, size_t len); /* clock len bytes out of buf and the replies back into it */
    void (*idle)(void *ctx);                        /* called between busy polls; may be NULL */
    log_fn log;       /* may be NULL */
};

struct spi_flash {
    struct spi_flash_hal hal;
    uint16_t id;          /* manufacturer << 8 | device, as read by command 0x90 */
    uint8_t reg_35;       /* filled on Spansion parts only */
    uint8_t reg_33;
    bool read_only;       /* compile-time/bring-up safety lock: blocks all erase/program writes */
    uint32_t max_polls;   /* bound for spi_flash_wait_ready; 0 selects the default */
};

void spi_flash_construct(struct spi_flash *f, const struct spi_flash_hal *hal);
void spi_flash_set_read_only(struct spi_flash *f, bool read_only);

/* Write-disable, read the ID, accept the four known IDs. The ID is stored even when it
 * is not accepted. */
bool spi_flash_init(struct spi_flash *f);

/* Bus set-up (hal->bus_init), then spi_flash_init, as at boot; logs "Init flash failed!\n" on failure. */
bool spi_flash_start(struct spi_flash *f);

uint8_t spi_flash_read_status(struct spi_flash *f);
bool spi_flash_busy(struct spi_flash *f);
bool spi_flash_wait_ready(struct spi_flash *f);          /* `while (busy)` with a bound; false on poll limit */
uint16_t spi_flash_read_id(struct spi_flash *f);
void spi_flash_write_enable(struct spi_flash *f);
void spi_flash_write_disable(struct spi_flash *f);

/* Command 0x50, then write the status register (plus the saved reg_35 / reg_33 on 0x0114
 * parts). Use SPI_FLASH_PROTECT_NONE before writing and SPI_FLASH_PROTECT_ALL afterwards. */
void spi_flash_write_status(struct spi_flash *f, uint8_t value);

void spi_flash_read(struct spi_flash *f, uint32_t addr, uint8_t *buf, size_t len);
uint8_t spi_flash_read_byte(struct spi_flash *f, uint32_t addr);
void spi_flash_program_byte(struct spi_flash *f, uint32_t addr, uint8_t value);
void spi_flash_chip_erase(struct spi_flash *f);
void spi_flash_erase_sector(struct spi_flash *f, uint32_t addr);                     /* 4 KB */
void spi_flash_erase_block64(struct spi_flash *f, uint32_t addr);                    /* 64 KB */

#endif
