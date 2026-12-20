/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "settings/settings_file.h"

#include <stdio.h>
#include <string.h>

#include "util/fmt.h"
#include "util/html_escape.h"

enum {
    HDR_TAG = 0,
    HDR_PRODUCT = 3,
    HDR_SETUP_ID = 5,
    HDR_VERSION = 6,
    HDR_LENGTH = 8,
    HDR_CRC = 12,
    VERSION_CURRENT = (SETTINGS_VERSION_MAJOR << 8) | SETTINGS_VERSION_MINOR
};

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

size_t settings_file_build(uint8_t *out, size_t cap, const struct settings *s)
{
    if (cap < SETTINGS_FILE_SIZE) {
        return 0;
    }
    out[HDR_TAG] = 'J';
    out[HDR_TAG + 1] = 'r';
    out[HDR_TAG + 2] = 'A';
    out[HDR_PRODUCT] = (uint8_t)(SETTINGS_FILE_PRODUCT & 0xff);
    out[HDR_PRODUCT + 1] = (uint8_t)(SETTINGS_FILE_PRODUCT >> 8);
    out[HDR_SETUP_ID] = 0;
    out[HDR_VERSION] = SETTINGS_VERSION_MAJOR;
    out[HDR_VERSION + 1] = SETTINGS_VERSION_MINOR;
    put_u32(&out[HDR_LENGTH], SETTINGS_IMAGE_SIZE);
    put_u32(&out[HDR_CRC], settings_crc32(s->raw, SETTINGS_IMAGE_SIZE));
    memcpy(&out[SETTINGS_FILE_HEADER_SIZE], s->raw, SETTINGS_IMAGE_SIZE);
    return SETTINGS_FILE_SIZE;
}

/* The message has CR LF line ends: a CR is written before every LF. */
static void format_message(struct settings_file_result *r, const char *text)
{
    size_t n = 0;
    for (; *text != '\0' && n + 2 < sizeof r->message; ++text) {
        if (*text == '\n') {
            r->message[n++] = '\r';
        }
        r->message[n++] = *text;
    }
    r->message[n] = '\0';
}

#define FAIL(result, code, ...)                                         \
    do {                                                                \
        char raw_[SETTINGS_FILE_MESSAGE_MAX];                           \
        (result)->status = (code);                                      \
        (void)fmt_snprintf(raw_, sizeof raw_, __VA_ARGS__);                 \
        format_message((result), raw_);                                 \
        return;                                                         \
    } while (0)

void settings_file_import(const struct settings_file_input *in, struct settings *target,
                          const struct settings_migrate_params *migrate, struct settings_file_result *result)
{
    result->status = SETTINGS_FILE_OK;
    result->message[0] = '\0';

    if (in->received < SETTINGS_FILE_HEADER_SIZE || in->stored < SETTINGS_FILE_HEADER_SIZE) {
        FAIL(result, SETTINGS_FILE_TOO_SMALL, "The file is too small to be a settings file.\n");
    }
    const uint8_t *h = in->data;
    if (h[HDR_TAG] != 'J' || h[HDR_TAG + 1] != 'r' || h[HDR_TAG + 2] != 'A') {
        FAIL(result, SETTINGS_FILE_BAD_TAG, "This is not a settings file (wrong file tag).\n");
    }
    unsigned product = (unsigned)h[HDR_PRODUCT] | ((unsigned)h[HDR_PRODUCT + 1] << 8);
    if (product != SETTINGS_FILE_PRODUCT) {
        FAIL(result, SETTINGS_FILE_BAD_PRODUCT, "The file is for product %u, not for the RRC-1258.\n", product);
    }
    if (h[HDR_SETUP_ID] != 0) {
        FAIL(result, SETTINGS_FILE_BAD_SETUP_ID, "The file has setup ID %u; only 0 (settings) can be imported.\n",
             (unsigned)h[HDR_SETUP_ID]);
    }
    uint32_t declared = get_u32(&h[HDR_LENGTH]);
    uint32_t actual = in->received - SETTINGS_FILE_HEADER_SIZE;
    if (declared != actual) {
        /* "got" is what arrived, "expected" what the header announces */
        FAIL(result, SETTINGS_FILE_BAD_SIZE, "Size mismatch: %lu bytes of data received, the header gives %lu.\n", (unsigned long)actual,
             (unsigned long)declared);
    }
    unsigned file_version = ((unsigned)h[HDR_VERSION] << 8) | h[HDR_VERSION + 1];
    if (file_version > VERSION_CURRENT) {
        FAIL(result, SETTINGS_FILE_BAD_VERSION, "Settings version too new: this firmware reads up to %u.%u, the file has %u.%u.\n",
             (unsigned)SETTINGS_VERSION_MAJOR, (unsigned)SETTINGS_VERSION_MINOR, (unsigned)h[HDR_VERSION],
             (unsigned)h[HDR_VERSION + 1]);
    }
    if (declared > SETTINGS_IMAGE_SIZE) {
        FAIL(result, SETTINGS_FILE_TOO_BIG, "Too much settings data: at most %u bytes are allowed, the file has %lu.\n",
             (unsigned)SETTINGS_IMAGE_SIZE, (unsigned long)declared);
    }
    /* declared == actual <= 0x4f1 here, so the image bytes are all in `data` unless the caller
     * stored fewer than it received. */
    if (in->stored < SETTINGS_FILE_HEADER_SIZE + (size_t)declared) {
        FAIL(result, SETTINGS_FILE_BAD_SIZE, "Size mismatch: %lu bytes of data received, the header gives %lu.\n",
             (unsigned long)(in->stored - SETTINGS_FILE_HEADER_SIZE), (unsigned long)declared);
    }

    /* A shorter image than the full settings block: the rest is zero, so nothing undefined goes through migration into
     * the settings. */
    struct settings imported;
    memset(&imported, 0, sizeof imported);
    memcpy(imported.raw, &in->data[SETTINGS_FILE_HEADER_SIZE], declared);

    uint32_t crc = settings_crc32(imported.raw, declared);
    uint32_t stated = get_u32(&h[HDR_CRC]);
    if (crc != stated) {
        FAIL(result, SETTINGS_FILE_BAD_CRC, "Checksum error: the file states %lu, the data gives %lu.\n", (unsigned long)stated,
             (unsigned long)crc);
    }

    (void)settings_migrate(&imported, migrate);
    settings_identity_copy(&imported, target, SETTINGS_IDENTITY_ALL);
    settings_seal(&imported, true);
    *target = imported;
}

size_t settings_file_success_message(char *out, size_t cap, const char *profile_name)
{
    char escaped[160];
    html_escape(profile_name, escaped, sizeof escaped);
    int n = fmt_snprintf(out, cap,
                     "<b>Settings imported into profile '%s'. Check them, then restart the unit to use them. "
                     "<a href=\"restart.htm\">Restart now</a></b>",
                     escaped);
    if (n < 0 || (size_t)n >= cap) {
        if (cap > 0) {
            out[0] = '\0';
        }
        return 0;
    }
    return (size_t)n;
}
