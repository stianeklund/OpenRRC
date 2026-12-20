/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "crc.h"

uint16_t crc16_table_entry(uint8_t index)
{
    uint16_t c = (uint16_t)((unsigned)index << 8);
    for (int bit = 0; bit < 8; ++bit)
        c = (uint16_t)((c & 0x8000u) ? (((uint32_t)c << 1) ^ 0x1021u) : ((uint32_t)c << 1));
    return c;
}

uint32_t crc32_table_entry(uint8_t index)
{
    uint32_t c = index;
    for (int bit = 0; bit < 8; ++bit)
        c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
    return c;
}

uint16_t crc16_xmodem(const uint8_t *data, size_t len)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < len; ++i)
        crc = (uint16_t)(crc16_table_entry((uint8_t)(data[i] ^ (crc >> 8))) ^ (crc << 8));
    return crc;
}

uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; ++i)
        crc = crc32_table_entry((uint8_t)((data[i] ^ crc) & 0xffu)) ^ (crc >> 8);
    return crc;
}

uint32_t crc32_raw(const uint8_t *data, size_t len)
{
    return crc32_update(0, data, len);
}

uint32_t crc32_stream(const struct crc32_stream_io *io, uint32_t addr, uint32_t len)
{
    uint32_t crc = 0;
    for (uint32_t i = 0; i < len; ++i) {
        uint8_t byte = io->read_byte(io->ctx, addr + i);
        crc = crc32_table_entry((uint8_t)((byte ^ crc) & 0xffu)) ^ (crc >> 8);
        if (i % CRC32_FLASH_WATCHDOG_INTERVAL == 0 && io->kick != NULL)
            io->kick(io->ctx);
    }
    return crc;
}
