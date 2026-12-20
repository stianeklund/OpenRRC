/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Replacement of the internal-flash bootloader from a staged type-0x24 image.
 *
 * The staged payload (external flash 0x180010 onward) is copied to internal flash 0x0000..0x2fff
 * (sectors 0-2). Order: arm the watchdog, mask interrupts, prepare + erase
 * sectors 0..2, copy blocks 0x200..0x2e00 (each preceded by a prepare), copy block 0 last with the
 * LPC ROM vector checksum patched in, unmask, request a reset (1000 ms, reason 1).
 *
 * Deviations from v2.95: every IAP status is checked, each copied block is compared
 * with the RAM buffer, the payload length must cover all 0x3000 bytes, and any failure returns
 * without requesting a reset. v2.95 ignores all IAP statuses. */
#ifndef RRC_SYSTEM_BOOTLOADER_UPDATE_H
#define RRC_SYSTEM_BOOTLOADER_UPDATE_H

#include <stddef.h>
#include <stdint.h>
#include "iap.h"

enum {
    BOOTLOADER_FLASH_SIZE = 0x3000,
    BOOTLOADER_BLOCK_SIZE = 0x200,
    BOOTLOADER_CCLK_KHZ = 0x11000,        /* constant passed to IAP erase and copy (69632 kHz) */
    BOOTLOADER_WATCHDOG_MS = 0x3a98,      /* 15 s timeout armed for the whole operation */
    BOOTLOADER_RESET_DELAY_MS = 1000,
    BOOTLOADER_RESET_REASON = 1,
};

enum bootloader_update_result {
    BOOTLOADER_UPDATE_OK = 0,
    BOOTLOADER_UPDATE_TOO_SHORT,       /* payload shorter than 0x3000; nothing was touched */
    BOOTLOADER_UPDATE_PREPARE_FAILED,
    BOOTLOADER_UPDATE_ERASE_FAILED,    /* flash may be partly erased */
    BOOTLOADER_UPDATE_COPY_FAILED,     /* flash is erased or partly written; block 0 not yet valid */
    BOOTLOADER_UPDATE_COMPARE_FAILED,
};

struct bootloader_update_hal {
    void *ctx;
    struct iap_hal iap;
    /* Read from the staged payload (offset 0 = flash address 0x180010). */
    void (*read_payload)(void *ctx, uint32_t offset, uint8_t *dst, size_t len);
    void (*watchdog_start)(void *ctx, uint32_t timeout_ms);
    void (*watchdog_feed)(void *ctx);
    /* Mask all VIC channels and select user-flash vectors; restore undoes both. */
    void (*irq_mask)(void *ctx);
    void (*irq_restore)(void *ctx);
    void (*reset_after)(void *ctx, uint32_t delay_ms, uint32_t reason);
    /* 512-byte RAM buffer used as IAP source, and the address IAP sees it at. */
    uint8_t *block;
    uint32_t block_addr;
};

enum bootloader_update_result bootloader_update_run(const struct bootloader_update_hal *hal, uint32_t payload_len);

#endif
