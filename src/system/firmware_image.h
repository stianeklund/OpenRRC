/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Upload validator for the staged firmware image.
 *
 * A received file is first stored in the serial flash at 0x180000 (see FW_IMAGE_STAGING_BASE).
 * The validator reads the 16-byte file header back from there and checks, in this order:
 * length > 16, type, subtype, length equality, (application only, hardware revision > 6) the
 * 0xfedcba98 marker and the minimum bootloader version, and finally the raw CRC-32 of the payload.
 * It contains no signature or authentication check; the CRC only detects corruption. */
#ifndef RRC_SYSTEM_FIRMWARE_IMAGE_H
#define RRC_SYSTEM_FIRMWARE_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    FW_IMAGE_STAGING_BASE = 0x180000,
    FW_IMAGE_STAGING_SIZE = 0x80000,  /* 0x180000..0x1fffff; both upload paths stop at this limit */
    FW_IMAGE_HEADER_SIZE = 16,
    FW_IMAGE_TYPE_APPLICATION = 0x23,
    FW_IMAGE_TYPE_BOOTLOADER = 0x24,
    FW_IMAGE_SUBTYPE = 0,
    FW_IMAGE_MARKER_OFFSET = 0x2c,           /* payload offset of the 0xfedcba98 word */
    FW_IMAGE_MIN_BOOTLOADER_OFFSET = 0x34,   /* payload offset of the minimum bootloader version */
    FW_IMAGE_HW_REVISION_CHECKED_ABOVE = 6,
    FW_IMAGE_DEFAULT_BOOTLOADER_VERSION = 0x0107,
    FW_IMAGE_CRC_KICK_INTERVAL = 500,
};

#define FW_IMAGE_MARKER UINT32_C(0xfedcba98)
#define FW_IMAGE_BOOT_MAGIC UINT32_C(0xaabbccdd)

struct fw_image_header {
    uint32_t length;     /* big-endian on the wire; includes the 16 header bytes */
    uint32_t crc;        /* big-endian on the wire; raw CRC-32 of the payload */
    uint32_t timestamp;  /* big-endian on the wire; not inspected by the validator */
    uint8_t type;
    uint8_t subtype;
};

enum fw_image_verdict {
    FW_IMAGE_OK = 0,
    FW_IMAGE_NO_DATA,            /* received length <= 16 */
    FW_IMAGE_WRONG_TYPE,         /* a = got, b = expected */
    FW_IMAGE_WRONG_SUBTYPE,      /* a = got, b = 0 */
    FW_IMAGE_SIZE_MISMATCH,      /* a = header length, b = received length */
    FW_IMAGE_DOWNGRADE_BLOCKED,  /* a = hardware revision - 1, b = hardware revision */
    FW_IMAGE_BOOTLOADER_TOO_OLD, /* a = required major, b = required minor */
    FW_IMAGE_CRC_MISMATCH,       /* a = header CRC, b = calculated CRC */
    FW_IMAGE_TOO_LARGE,          /* received length exceeds the staging area */
};

struct fw_image_result {
    enum fw_image_verdict verdict;
    uint32_t a;
    uint32_t b;
};

struct fw_image_env {
    void *ctx;
    /* Read `len` bytes at `offset` from the start of the staging area (flash address 0x180000). */
    void (*read_staging)(void *ctx, uint32_t offset, uint8_t *dst, size_t len);
    void (*kick_watchdog)(void *ctx);   /* may be NULL */
    uint8_t hardware_revision;
    uint32_t boot_magic_word;           /* internal flash word at 0x20 */
    uint32_t boot_version_word;         /* internal flash word at 0x24 */
};

void fw_image_header_parse(const uint8_t raw[FW_IMAGE_HEADER_SIZE], struct fw_image_header *out);
struct fw_image_result fw_image_check_type(const struct fw_image_header *header, bool bootloader);

/* Minimum-bootloader check input: the installed bootloader version (major << 8 | minor), 1.7 when
 * the 0x20 marker is absent. */
uint16_t fw_image_bootloader_version(const struct fw_image_env *env);

/* `received_len` is the number of bytes in staging including the header. `bootloader` selects the
 * expected type (0x24) and skips the application-only hardware checks. */
struct fw_image_result fw_image_validate(const struct fw_image_env *env, uint32_t received_len, bool bootloader);

/* Text v2.95 prints and returns to the uploader for a result (exact format strings). */
size_t fw_image_describe(const struct fw_image_result *result, char *buf, size_t cap);

#endif
