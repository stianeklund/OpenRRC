/* SPDX-License-Identifier: GPL-3.0-or-later */
/* LPC2387 internal flash sector map as the bootloader's installer uses it.
 * Sector layout per NXP UM10211 (LPC2387: sectors 0-7 4 KiB, 8-21 32 KiB, 22-27 4 KiB).
 * A wrong entry is caught by the installer's IAP compare and CRC check, never silently accepted. */
#ifndef RRC_BOOTLOADER_FLASH_MAP_H
#define RRC_BOOTLOADER_FLASH_MAP_H

#include <stdbool.h>
#include <stdint.h>

enum {
    FLASH_MAP_SECTORS = 28,
    FLASH_MAP_USER_END = 0x7e000,   /* the boot ROM occupies the top 8 KiB of the 512 KiB part */
};

/* False when `addr` is at or above FLASH_MAP_USER_END. */
bool flash_map_sector_of(uint32_t addr, uint32_t *sector);
/* Start address and size; UINT32_MAX and 0 for a sector number out of range. */
uint32_t flash_map_sector_start(uint32_t sector);
uint32_t flash_map_sector_size(uint32_t sector);

#endif
