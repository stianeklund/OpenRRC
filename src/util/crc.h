/* SPDX-License-Identifier: GPL-3.0-or-later */
/* CRC-16 and CRC-32 as used by the RRC-1258 firmware v2.95.
 *
 * crc16:  CRC-16/XMODEM (poly 0x1021, MSB first, init 0, no final xor); protects the settings and
 *         profile blocks in the serial flash.
 * crc32:  the reflected CRC-32 polynomial 0xEDB88320 with init 0 and NO final xor (so it is not
 *         zlib's crc32; crc32_raw(d) == ~zlib.crc32(d, 0xffffffff)). It protects firmware
 *         images. */
#ifndef RRC_UTIL_CRC_H
#define RRC_UTIL_CRC_H

#include <stddef.h>
#include <stdint.h>

enum {
    CRC32_FLASH_WATCHDOG_INTERVAL = 500, /* the flash CRC kicks the watchdog every 500 bytes */
};

uint16_t crc16_xmodem(const uint8_t *data, size_t len);

/* Continue a CRC-32: crc32_update(0, d, n) gives the CRC-32 of the whole buffer. */
uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len);
uint32_t crc32_raw(const uint8_t *data, size_t len);

/* Table entries (constant tables; tests compare). */
uint16_t crc16_table_entry(uint8_t index);
uint32_t crc32_table_entry(uint8_t index);

/* CRC-32 over `len` bytes of a memory that is read one byte at a time (the serial flash).
 * `kick` (may be NULL) is called after byte 0, 500, 1000 ... (to kick the watchdog). */
struct crc32_stream_io {
    void *ctx;
    uint8_t (*read_byte)(void *ctx, uint32_t addr);
    void (*kick)(void *ctx);
};
uint32_t crc32_stream(const struct crc32_stream_io *io, uint32_t addr, uint32_t len);

#endif
