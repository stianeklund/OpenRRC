/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Serial-flash staging of the bootloader's serial loader.
 *
 * begin:  identify the flash (only the IDs the application accepts), unprotect, erase staging 0x180000-0x1fffff.
 * block:  XMODEM sink: program one block at 0x180000 + offset and read it back.
 * finish: validate the staged container (type 0x23, subtype 0, header length within what arrived, payload CRC), erase the header
 *         sector when the result is not OK, and protect the chip again.
 * Nothing outside 0x180000-0x1fffff is ever erased or programmed. */
#ifndef RRC_BOOTLOADER_LOADER_STAGING_H
#define RRC_BOOTLOADER_LOADER_STAGING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "io/spi_flash.h"

enum {
    LOADER_STAGING_BASE = 0x180000,
    LOADER_STAGING_SIZE = 0x80000,
    LOADER_ERASE_BLOCK = 0x10000,
    LOADER_HEADER_SIZE = 16,
    LOADER_TYPE_APPLICATION = 0x23,
    LOADER_SUBTYPE = 0,
};

enum loader_result {
    LOADER_OK = 0,
    LOADER_FLASH_UNKNOWN,    /* a = ID read; nothing was erased */
    LOADER_FLASH_TIMEOUT,    /* the chip stayed busy; a = address */
    LOADER_VERIFY_FAILED,    /* read-back differs; a = address */
    LOADER_TOO_LARGE,        /* a = end offset of the refused block */
    LOADER_TRANSFER_FAILED,  /* the XMODEM transfer did not complete */
    LOADER_NO_DATA,          /* a = header length; nothing beyond a header */
    LOADER_WRONG_TYPE,       /* a = type, b = subtype */
    LOADER_LENGTH,           /* a = header length, b = bytes received */
    LOADER_CRC_MISMATCH,     /* a = header CRC, b = computed CRC */
};

struct loader_verdict {
    enum loader_result result;
    uint32_t a;
    uint32_t b;
};

struct loader_staging {
    struct spi_flash *flash;
    bool unprotected;               /* begin succeeded up to the unprotect step: finish must protect again */
    struct loader_verdict failure;  /* first error seen by the block sink */
};

/* `flash` must be constructed (spi_flash_construct). */
struct loader_verdict loader_staging_begin(struct loader_staging *st, struct spi_flash *flash);

/* struct xm_rx_sink callback; `ctx` is the struct loader_staging. */
bool loader_staging_block(void *ctx, uint32_t offset, const uint8_t *data, size_t len);

/* Quick read-only header check: identifies the flash and reports whether staging 0x180000 holds
 * a non-empty type-0x23/subtype-0 header (without computing the payload CRC). */
bool loader_staging_present(struct spi_flash *flash);

/* Read-only validation of whatever sits in staging 0x180000: identifies the flash (accepted IDs only),
 * checks the header and the payload CRC. Never writes either flash. On LOADER_OK: a = total length, b = CRC. */
struct loader_verdict loader_staging_check(struct spi_flash *flash);

/* Retire a validated staged image: unprotect, erase the 4 KiB header sector at 0x180000, re-protect.
 * Leaves the flash protected even when an erase/poll fails. */
struct loader_verdict loader_staging_retire(struct spi_flash *flash);

/* `transfer_ok`: the receiver reported XM_RX_DONE. `received`: bytes delivered (sender padding included). */
struct loader_verdict loader_staging_finish(struct loader_staging *st, bool transfer_ok, uint32_t received);

#endif
