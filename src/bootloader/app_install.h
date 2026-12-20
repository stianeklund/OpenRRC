/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Power-cut safe installer for a validated application image staged in serial flash 0x180000.
 *
 * Pre-flight checks run before the first erase: flash ID, staging header and CRC-32, payload
 * length <= APP_INSTALL_MAX_PAYLOAD, and boot_app_check on the first 36 bytes. Any failure there
 * leaves both flashes untouched.
 *
 * Install order: erase sector 3 (head), erase sectors 4..27, program 256-byte blocks 1..N-1
 * ascending (prepare, copy, compare each), program block 0 last, verify CRC-32 over internal
 * flash, then retire the staging header sector. Any failure during erase/program/verify re-erases
 * sector 3 and leaves staging intact so the next boot can recover. Sectors 0-2 are never touched. */
#ifndef RRC_BOOTLOADER_APP_INSTALL_H
#define RRC_BOOTLOADER_APP_INSTALL_H

#include <stddef.h>
#include <stdint.h>

#include "bootloader/boot_app_check.h"
#include "bootloader/flash_map.h"
#include "io/spi_flash.h"
#include "system/iap.h"

enum {
    APP_INSTALL_BLOCK_SIZE = 256,
    APP_INSTALL_BASE = BOOT_APP_BASE,
    APP_INSTALL_MAX_PAYLOAD = FLASH_MAP_USER_END - BOOT_APP_BASE,
    APP_INSTALL_CCLK_KHZ = 4000,
    APP_INSTALL_FIRST_SECTOR = 3,
    APP_INSTALL_LAST_SECTOR = FLASH_MAP_SECTORS - 1,
};

enum app_install_result {
    APP_INSTALL_OK = 0,
    APP_INSTALL_STAGING_INVALID,  /* a = loader_result, b = detail; neither flash touched */
    APP_INSTALL_TOO_LARGE,        /* a = payload_len, b = APP_INSTALL_MAX_PAYLOAD */
    APP_INSTALL_BAD_HEAD,         /* a = word 0, b = word 8 (0x3020) */
    APP_INSTALL_IAP_PREPARE,      /* a = sector, b = iap_status */
    APP_INSTALL_IAP_ERASE,        /* a = sector, b = iap_status */
    APP_INSTALL_IAP_COPY,         /* a = flash_dst, b = iap_status */
    APP_INSTALL_IAP_COMPARE,      /* a = flash_dst, b = iap_status */
    APP_INSTALL_VERIFY_CRC,       /* a = expected_crc, b = computed_crc */
    APP_INSTALL_RETIRE_FAILED,    /* a = loader_result, b = detail */
};

struct app_install_verdict {
    enum app_install_result result;
    uint32_t a;
    uint32_t b;
};

struct app_install_hal {
    void *ctx;
    struct iap_hal iap;
    void (*flash_read)(void *ctx, uint32_t addr, uint8_t *dst, size_t len);
    uint8_t *ram_buf;     /* APP_INSTALL_BLOCK_SIZE-byte word-aligned scratch buffer */
    uint32_t ram_addr;    /* target RAM address of ram_buf passed to IAP */
    uint32_t cclk_khz;    /* CPU clock in kHz (APP_INSTALL_CCLK_KHZ = 4000) */
};

/* On APP_INSTALL_OK: a = payload bytes installed, b = verified CRC-32. */
struct app_install_verdict app_install_run(const struct app_install_hal *hal, struct spi_flash *flash);

#endif
