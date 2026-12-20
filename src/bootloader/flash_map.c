/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "flash_map.h"

/* 0-7: 4 KiB, 8-21: 32 KiB, 22-27: 4 KiB. */
enum {
    SMALL = 0x1000,
    LARGE = 0x8000,
    FIRST_LARGE = 8,
    FIRST_TOP_SMALL = 22,
    LARGE_START = FIRST_LARGE * SMALL,                                     /* 0x08000 */
    TOP_SMALL_START = LARGE_START + (FIRST_TOP_SMALL - FIRST_LARGE) * LARGE, /* 0x78000 */
};

uint32_t flash_map_sector_start(uint32_t sector)
{
    if (sector < FIRST_LARGE)
        return sector * SMALL;
    if (sector < FIRST_TOP_SMALL)
        return LARGE_START + (sector - FIRST_LARGE) * LARGE;
    if (sector < FLASH_MAP_SECTORS)
        return TOP_SMALL_START + (sector - FIRST_TOP_SMALL) * SMALL;
    return UINT32_MAX;
}

uint32_t flash_map_sector_size(uint32_t sector)
{
    if (sector >= FLASH_MAP_SECTORS)
        return 0;
    return sector >= FIRST_LARGE && sector < FIRST_TOP_SMALL ? LARGE : SMALL;
}

bool flash_map_sector_of(uint32_t addr, uint32_t *sector)
{
    if (addr >= FLASH_MAP_USER_END)
        return false;
    if (addr < LARGE_START)
        *sector = addr / SMALL;
    else if (addr < TOP_SMALL_START)
        *sector = FIRST_LARGE + (addr - LARGE_START) / LARGE;
    else
        *sector = FIRST_TOP_SMALL + (addr - TOP_SMALL_START) / SMALL;
    return true;
}
