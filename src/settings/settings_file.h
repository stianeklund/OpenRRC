/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings file of the web UI: the /exportBin download and the /importSettings upload check.
 *
 * File layout (little endian): a 16-byte header followed by the settings image.
 *   0..2  "JrA"          3..4  product id 1258       5  setup id 0
 *   6..7  version major, minor (2, 95)               8..11  image length
 *   12..15 CRC-32 of the image (reflected 0xEDB88320, init 0, no final xor)
 * Nothing here touches flash or TCP: the caller saves the returned image (with the backup copy)
 * and sends the answer page. */
#ifndef RRC_NET_SETTINGS_FILE_H
#define RRC_NET_SETTINGS_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "settings/settings.h"

enum {
    SETTINGS_FILE_HEADER_SIZE = 16,
    SETTINGS_FILE_SIZE = SETTINGS_FILE_HEADER_SIZE + SETTINGS_IMAGE_SIZE,   /* 0x501 */
    SETTINGS_FILE_PRODUCT = 1258,
    SETTINGS_FILE_MESSAGE_MAX = 300                                          /* firmware message buffer */
};

/* Builds the download body (header + image, CRC from the image as given). Returns the length
 * (SETTINGS_FILE_SIZE) or 0 when `cap` is too small. */
size_t settings_file_build(uint8_t *out, size_t cap, const struct settings *s);

enum settings_file_status {
    SETTINGS_FILE_OK = 0,
    SETTINGS_FILE_TOO_SMALL,     /* fewer than 16 bytes received */
    SETTINGS_FILE_BAD_TAG,
    SETTINGS_FILE_BAD_PRODUCT,
    SETTINGS_FILE_BAD_SETUP_ID,  /* byte 5 is not 0 */
    SETTINGS_FILE_BAD_SIZE,      /* header length differs from the bytes received after the header */
    SETTINGS_FILE_BAD_VERSION,   /* newer than 2.95 */
    SETTINGS_FILE_TOO_BIG,       /* image longer than 0x4f1 */
    SETTINGS_FILE_BAD_CRC,
    SETTINGS_FILE_BAD_OPENRRC    /* the OpenRRC part of a full backup (openrrc_backup.h); set by the web server */
};

struct settings_file_input {
    const uint8_t *data;     /* first bytes of the file, at least min(received, SETTINGS_FILE_SIZE) of them */
    size_t stored;           /* how many bytes `data` holds */
    uint32_t received;       /* length of the whole file as received (may exceed `stored`) */
};

struct settings_file_result {
    enum settings_file_status status;
    /* Text of the failure, line ends as CR LF;
     * empty on success. Plain text: HTML-escape it before it goes into a page. */
    char message[SETTINGS_FILE_MESSAGE_MAX];
};

/* Checks `in`; the first failed check is reported. On SETTINGS_FILE_OK, `target` is replaced by the imported
 * image: migrated for this unit, serial, MAC, product id and "Control panel" byte kept from `target`
 * as it was (identity never travels), version stamped and CRCs sealed. The caller saves it and must
 * also write the backup copy.
 * `target` is untouched on any failure. */
void settings_file_import(const struct settings_file_input *in, struct settings *target,
                          const struct settings_migrate_params *migrate, struct settings_file_result *result);

/* Answer after a successful import; `profile_name` is the active profile's name ("Default" for
 * profile 0). The name is HTML-escaped here. Returns the length,
 * 0 when `cap` is too small. */
size_t settings_file_success_message(char *out, size_t cap, const char *profile_name);

#endif
