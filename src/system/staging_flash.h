/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Serial-flash staging of an uploaded firmware image.
 *
 * Both upload paths (HTTP POST /flash and USB HID opcode 1) stream the file into serial flash 0x180000, validate it with
 * fw_image_validate and arm the reset countdown. The application never programs internal flash from 0x3000 on: the bootloader
 * copies the staged image after the reset (reset reason in battery RAM, written by the platform's reset_after).
 *
 * The flash command order is that of v2.95 (test_staging_flash checks it):
 *   start of upload  status 0x00, 64 KiB erase of the eight blocks 0x180000..0x1f0000
 *   every body byte  byte program at 0x180000 + n (boundary text included on the HTTP path)
 *   end of body      write disable, status 0x1c
 *   rejected image   status 0x00, 4 KiB erase at 0x180000, 16 bytes of 0xff programmed, write disable, status 0x1c
 *
 * Deviation: `allow_bootloader` is false on the port. A type 0x24 image is then refused instead of armed, because nothing in
 * this tree writes the internal bootloader sectors. */
#ifndef RRC_SYSTEM_STAGING_FLASH_H
#define RRC_SYSTEM_STAGING_FLASH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "io/spi_flash.h"
#include "system/firmware_image.h"
#include "system/firmware_update.h"
#include "util/log_line.h"

enum {
    FW_STAGING_BLOCK_SIZE = 0x10000,                                         /* the 64 KiB erase unit */
    FW_STAGING_BLOCKS = FW_IMAGE_STAGING_SIZE / FW_STAGING_BLOCK_SIZE,
    FW_STAGING_KICK_BYTES = FW_IMAGE_CRC_KICK_INTERVAL                       /* watchdog feed interval in bytes */
};

struct fw_staging_hal {
    void *ctx;
    uint8_t (*hardware_revision)(void *ctx);
    /* Internal flash words 0x20 and 0x24 (bootloader marker and version), read only. */
    void (*bootloader_words)(void *ctx, uint32_t *magic, uint32_t *version);
    void (*kick_watchdog)(void *ctx);                                        /* may be NULL */
    log_fn log;                                /* may be NULL */
};

struct fw_staging {
    struct fw_staging_hal hal;
    struct spi_flash *flash;
    struct firmware_update *update;   /* armed on an accepted image; ticked once a second by the platform */
    bool allow_bootloader;
    bool failed;                      /* a flash operation timed out since the last begin: the image is not trusted */
    uint32_t written;                 /* bytes programmed since the last begin */
};

void fw_staging_init(struct fw_staging *st, struct spi_flash *flash, struct firmware_update *update,
                     const struct fw_staging_hal *hal, bool allow_bootloader);

/* Upload start: remove write protection, erase the eight 64 KiB blocks. */
void fw_staging_begin(struct fw_staging *st);
/* Program `len` bytes at `offset` (relative to 0x180000) one by one, waiting for the chip after each. */
void fw_staging_write(struct fw_staging *st, uint32_t offset, const uint8_t *data, size_t len);
/* End of the body or an aborted upload: write disable, protection back on. */
void fw_staging_end(struct fw_staging *st);
void fw_staging_read(struct fw_staging *st, uint32_t offset, uint8_t *dst, size_t len);
/* Refused image: erase the header sector so a half-valid image cannot be mistaken for a staged update. */
void fw_staging_reject(struct fw_staging *st);
/* Accepted image: true and the update armed (application: action 1, countdown 4; bootloader: action 2, countdown 3), false when
 * the port does not take that kind of image (the caller then rejects). */
bool fw_staging_accept(struct fw_staging *st, bool bootloader);
/* The HID path's validator callback: validate the staged `received_len` bytes, arm when acceptable. */
bool fw_staging_validate(struct fw_staging *st, uint32_t received_len, bool bootloader);

/* Fill the environment of fw_image_validate for this staging area: the staging reader, the watchdog kick, the hardware
 * revision and the installed bootloader words. The upload paths (app/staging_adapters.h) hand it to their validators. */
void fw_staging_image_env(struct fw_staging *st, struct fw_image_env *env);

#endif
