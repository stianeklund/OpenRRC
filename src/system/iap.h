/* SPDX-License-Identifier: GPL-3.0-or-later */
/* In-Application Programming of the LPC2387/88 internal flash.
 *
 * The LPC23xx IAP boot ROM entry (0x7FFFFFF1, NXP UM10211) takes one shared word buffer for command
 * and result. `struct iap_hal.call` models exactly that: frame[0] holds the command code on entry and
 * the status on return; frame[1..4] carry parameters in and results out. RAM addresses are plain
 * 32-bit values so that a host fake can map them. */
#ifndef RRC_SYSTEM_IAP_H
#define RRC_SYSTEM_IAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum iap_command {
    IAP_CMD_PREPARE = 50,
    IAP_CMD_COPY_RAM_TO_FLASH = 51,
    IAP_CMD_ERASE = 52,
    IAP_CMD_COMPARE = 56,
};

/* IAP status codes per NXP UM10211. */
enum iap_status {
    IAP_STATUS_OK = 0,
    IAP_STATUS_INVALID_COMMAND = 1,
    IAP_STATUS_SRC_ADDR_ERROR = 2,
    IAP_STATUS_DST_ADDR_ERROR = 3,
    IAP_STATUS_SRC_NOT_MAPPED = 4,
    IAP_STATUS_DST_NOT_MAPPED = 5,
    IAP_STATUS_COUNT_ERROR = 6,
    IAP_STATUS_INVALID_SECTOR = 7,
    IAP_STATUS_SECTOR_NOT_BLANK = 8,
    IAP_STATUS_NOT_PREPARED = 9,
    IAP_STATUS_COMPARE_ERROR = 10,
    IAP_STATUS_BUSY = 11,
};

enum {
    IAP_FRAME_WORDS = 5,
    IAP_BOOT_SECTOR_BYTES = 0x3000,
};

struct iap_hal {
    void *ctx;
    void (*call)(void *ctx, uint32_t frame[IAP_FRAME_WORDS]);
};

/* Only the first three 4 KiB sectors are modeled; other sectors require manual verification. */
bool iap_sector_of(uint32_t flash_addr, uint32_t *sector);
uint32_t iap_sector_start(uint32_t sector);
uint32_t iap_sector_size(uint32_t sector);

uint32_t iap_prepare(const struct iap_hal *hal, uint32_t first_sector, uint32_t last_sector);
uint32_t iap_erase(const struct iap_hal *hal, uint32_t first_sector, uint32_t last_sector, uint32_t cclk_khz);
uint32_t iap_copy(const struct iap_hal *hal, uint32_t flash_dst, uint32_t ram_src, uint32_t len, uint32_t cclk_khz);
/* On IAP_STATUS_COMPARE_ERROR, *mismatch_offset (may be NULL) is the offset of the first difference. */
uint32_t iap_compare(const struct iap_hal *hal, uint32_t flash_addr, uint32_t ram_addr, uint32_t len,
                     uint32_t *mismatch_offset);

#endif
