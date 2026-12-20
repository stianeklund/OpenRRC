/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "loader_staging.h"

#include "util/crc.h"

enum {
    CHUNK = 64,   /* read-back and CRC buffer; on the bootloader stack */
};

static struct loader_verdict verdict(enum loader_result result, uint32_t a, uint32_t b)
{
    return (struct loader_verdict){result, a, b};
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool fail(struct loader_staging *st, enum loader_result result, uint32_t a, uint32_t b)
{
    if (st->failure.result == LOADER_OK)
        st->failure = verdict(result, a, b);
    return false;
}

struct loader_verdict loader_staging_begin(struct loader_staging *st, struct spi_flash *flash)
{
    *st = (struct loader_staging){.flash = flash};
    if (!spi_flash_init(flash)) {   /* write-disable, ID; only the IDs the application accepts */
        fail(st, LOADER_FLASH_UNKNOWN, flash->id, 0);
        return st->failure;
    }
    spi_flash_write_status(flash, SPI_FLASH_PROTECT_NONE);
    st->unprotected = true;
    if (!spi_flash_wait_ready(flash)) {
        fail(st, LOADER_FLASH_TIMEOUT, LOADER_STAGING_BASE, 0);
        return st->failure;
    }
    uint8_t status = spi_flash_read_status(flash);
    if (status & SPI_FLASH_PROTECT_ALL) {   /* protection did not clear (e.g. write-protect pin): nothing could be written */
        fail(st, LOADER_VERIFY_FAILED, LOADER_STAGING_BASE, status);
        return st->failure;
    }
    for (uint32_t addr = LOADER_STAGING_BASE; addr < LOADER_STAGING_BASE + LOADER_STAGING_SIZE; addr += LOADER_ERASE_BLOCK) {
        spi_flash_erase_block64(flash, addr);
        if (!spi_flash_wait_ready(flash)) {
            fail(st, LOADER_FLASH_TIMEOUT, addr, 0);
            return st->failure;
        }
    }
    return verdict(LOADER_OK, 0, 0);
}

bool loader_staging_block(void *ctx, uint32_t offset, const uint8_t *data, size_t len)
{
    struct loader_staging *st = ctx;
    if (!st->unprotected || st->failure.result != LOADER_OK)
        return false;
    if (offset > LOADER_STAGING_SIZE || len > LOADER_STAGING_SIZE - offset)
        return fail(st, LOADER_TOO_LARGE, offset + (uint32_t)len, 0);

    const uint32_t base = LOADER_STAGING_BASE + offset;
    for (size_t i = 0; i < len; ++i) {
        if (data[i] == 0xff)   /* erased already */
            continue;
        spi_flash_program_byte(st->flash, base + (uint32_t)i, data[i]);
        if (!spi_flash_wait_ready(st->flash))
            return fail(st, LOADER_FLASH_TIMEOUT, base + (uint32_t)i, 0);
    }
    uint8_t back[CHUNK];
    for (size_t done = 0; done < len; done += CHUNK) {
        size_t n = len - done < CHUNK ? len - done : CHUNK;
        spi_flash_read(st->flash, base + (uint32_t)done, back, n);
        for (size_t i = 0; i < n; ++i)
            if (back[i] != data[done + i])
                return fail(st, LOADER_VERIFY_FAILED, base + (uint32_t)(done + i), back[i]);
    }
    return true;
}

static struct loader_verdict validate_staged(struct spi_flash *flash, uint32_t max_len, bool is_transfer)
{
    uint8_t header[LOADER_HEADER_SIZE];
    if (max_len < LOADER_HEADER_SIZE)
        return verdict(LOADER_NO_DATA, 0, max_len);
    spi_flash_read(flash, LOADER_STAGING_BASE, header, sizeof header);
    const uint32_t length = be32(header);
    const uint32_t expected_crc = be32(header + 4);
    if (header[12] != LOADER_TYPE_APPLICATION || header[13] != LOADER_SUBTYPE)
        return verdict(LOADER_WRONG_TYPE, header[12], header[13]);
    if (length <= LOADER_HEADER_SIZE)
        return verdict(LOADER_NO_DATA, length, max_len);
    if (length > max_len)
        return verdict(is_transfer ? LOADER_LENGTH : LOADER_TOO_LARGE, length, max_len);

    uint32_t crc = 0;
    uint8_t chunk[CHUNK];
    for (uint32_t done = LOADER_HEADER_SIZE; done < length; done += CHUNK) {
        uint32_t n = length - done < CHUNK ? length - done : CHUNK;
        spi_flash_read(flash, LOADER_STAGING_BASE + done, chunk, n);
        crc = crc32_update(crc, chunk, n);
    }
    if (crc != expected_crc)
        return verdict(LOADER_CRC_MISMATCH, expected_crc, crc);
    return verdict(LOADER_OK, length, crc);
}

bool loader_staging_present(struct spi_flash *flash)
{
    if (!spi_flash_init(flash))
        return false;
    uint8_t header[LOADER_HEADER_SIZE];
    spi_flash_read(flash, LOADER_STAGING_BASE, header, sizeof header);
    return header[12] == LOADER_TYPE_APPLICATION &&
           header[13] == LOADER_SUBTYPE &&
           be32(header) > LOADER_HEADER_SIZE;
}

struct loader_verdict loader_staging_check(struct spi_flash *flash)
{
    if (!spi_flash_init(flash))
        return verdict(LOADER_FLASH_UNKNOWN, flash->id, 0);
    return validate_staged(flash, LOADER_STAGING_SIZE, false);
}

struct loader_verdict loader_staging_retire(struct spi_flash *flash)
{
    if (!spi_flash_init(flash))
        return verdict(LOADER_FLASH_UNKNOWN, flash->id, 0);
    struct loader_verdict v = verdict(LOADER_OK, 0, 0);
    spi_flash_write_status(flash, SPI_FLASH_PROTECT_NONE);
    if (!spi_flash_wait_ready(flash)) {
        v = verdict(LOADER_FLASH_TIMEOUT, LOADER_STAGING_BASE, 0);
    } else {
        uint8_t status = spi_flash_read_status(flash);
        if (status & SPI_FLASH_PROTECT_ALL) {
            v = verdict(LOADER_VERIFY_FAILED, LOADER_STAGING_BASE, status);
        } else {
            spi_flash_erase_sector(flash, LOADER_STAGING_BASE);
            if (!spi_flash_wait_ready(flash))
                v = verdict(LOADER_FLASH_TIMEOUT, LOADER_STAGING_BASE, 0);
        }
    }
    spi_flash_write_status(flash, SPI_FLASH_PROTECT_ALL);
    (void)spi_flash_wait_ready(flash);
    return v;
}

struct loader_verdict loader_staging_finish(struct loader_staging *st, bool transfer_ok, uint32_t received)
{
    if (!st->unprotected)   /* begin refused the chip: it was never written */
        return st->failure;
    struct loader_verdict v = st->failure.result != LOADER_OK ? st->failure
                              : !transfer_ok                  ? verdict(LOADER_TRANSFER_FAILED, received, 0)
                                                              : validate_staged(st->flash, received, true);
    if (v.result != LOADER_OK) {   /* as the application's reject: no plausible header stays behind */
        spi_flash_erase_sector(st->flash, LOADER_STAGING_BASE);
        (void)spi_flash_wait_ready(st->flash);
    }
    spi_flash_write_status(st->flash, SPI_FLASH_PROTECT_ALL);
    (void)spi_flash_wait_ready(st->flash);
    st->unprotected = false;
    return v;
}
