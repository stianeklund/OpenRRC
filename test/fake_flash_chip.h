/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Model of a 25-series serial flash behind the spi_flash HAL for the settings store tests: 2 MiB, block protection set at power-up (writes are refused
 * while it is set, like the chip), writes complete at once. Include once per test program. */
#ifndef RRC_TEST_FAKE_FLASH_CHIP_H
#define RRC_TEST_FAKE_FLASH_CHIP_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "io/spi_flash.h"

enum { FLASH_BYTES = 0x200000 };

static struct model {
    uint8_t mem[FLASH_BYTES];
    uint8_t status;
    bool wel, ewsr;
    uint32_t read_ptr;
    int txn_exchanges;
    unsigned programs, erases;
    uint16_t id;            /* answer to READ_ID (0x90); 0 = no chip identified */
    bool busy_forever;      /* fault: the status register always reports busy */
    bool stuck;             /* fault: programming `stuck_addr` has no effect */
    uint32_t stuck_addr;
    bool wp;                /* fault: status register refuses writes (write-protect pin) */
} chip;

static void m_select(void *ctx, bool on)
{
    (void)ctx;
    if (on) {
        chip.txn_exchanges = 0;
    }
}

static uint32_t addr_of(const uint8_t *b) { return ((uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]) % FLASH_BYTES; }

static void m_exchange(void *ctx, uint8_t *buf, size_t len)
{
    (void)ctx;
    if (chip.txn_exchanges++ > 0) {   /* data phase of a read */
        for (size_t i = 0; i < len; ++i) {
            buf[i] = chip.mem[chip.read_ptr++ % FLASH_BYTES];
        }
        return;
    }
    switch (buf[0]) {
    case SPI_FLASH_CMD_RDSR: buf[1] = (uint8_t)(chip.status | (chip.busy_forever ? SPI_FLASH_STATUS_BUSY : 0)); break;   /* writes complete at once */
    case SPI_FLASH_CMD_READ_ID:
        if (len >= 6) {
            buf[4] = (uint8_t)(chip.id >> 8);
            buf[5] = (uint8_t)chip.id;
        }
        break;
    case SPI_FLASH_CMD_WREN: chip.wel = true; break;
    case SPI_FLASH_CMD_WRDI: chip.wel = false; break;
    case SPI_FLASH_CMD_EWSR: chip.ewsr = true; break;
    case SPI_FLASH_CMD_WRSR:
        if (chip.ewsr && !chip.wp) {
            chip.status = buf[1];
        }
        chip.ewsr = false;
        break;
    case SPI_FLASH_CMD_READ: chip.read_ptr = addr_of(buf); break;
    case SPI_FLASH_CMD_PROGRAM_BYTE:
        if (chip.wel && chip.status == 0 && !(chip.stuck && addr_of(buf) == chip.stuck_addr)) {
            chip.mem[addr_of(buf)] &= buf[4];
            ++chip.programs;
        }
        chip.wel = false;
        break;
    case SPI_FLASH_CMD_SECTOR_ERASE_4K:
        if (chip.wel && chip.status == 0) {
            memset(&chip.mem[addr_of(buf) & ~0xfffu], 0xff, SPI_FLASH_SECTOR_SIZE);
            ++chip.erases;
        }
        chip.wel = false;
        break;
    case SPI_FLASH_CMD_BLOCK_ERASE_64K:
        if (chip.wel && chip.status == 0) {
            memset(&chip.mem[addr_of(buf) & ~0xffffu], 0xff, 0x10000);
            ++chip.erases;
        }
        chip.wel = false;
        break;
    default: break;
    }
}

static void chip_reset(void)
{
    memset(&chip, 0, sizeof chip);
    memset(chip.mem, 0xff, sizeof chip.mem);
    chip.status = SPI_FLASH_PROTECT_ALL;
}

static const struct spi_flash_hal chip_hal = {NULL, NULL, m_select, m_exchange, NULL, NULL};

#endif
