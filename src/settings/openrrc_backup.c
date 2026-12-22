/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "settings/openrrc_backup.h"

#include <string.h>

static const uint8_t k_magic[4] = {'O', 'R', 'E', 'X'};

static uint32_t get_le(const uint8_t *p, unsigned bytes)
{
    uint32_t v = 0;
    while (bytes-- > 0)
        v = (v << 8) | p[bytes];
    return v;
}

static void put_le(uint8_t *p, uint32_t v, unsigned bytes)
{
    for (unsigned i = 0; i < bytes; ++i, v >>= 8)
        p[i] = (uint8_t)(v & 0xffu);
}

static uint8_t *put_record(uint8_t *p, uint8_t id, const uint8_t *data, size_t len)
{
    p[0] = id;
    put_le(&p[1], (uint32_t)len, 2);
    memcpy(&p[OPENRRC_BACKUP_RECORD_HEADER], data, len);
    return p + OPENRRC_BACKUP_RECORD_HEADER + len;
}

size_t openrrc_backup_build(uint8_t *out, size_t cap, const struct openrrc_options *o, const struct ddns_slots *slots)
{
    uint8_t rec[OPENRRC_OPTIONS_RECORD_MAX];
    const size_t rec_len = openrrc_options_encode(o, rec, sizeof rec);
    uint8_t *p = out + OPENRRC_BACKUP_HEADER;

    if (cap < OPENRRC_BACKUP_MAX || rec_len == 0)
        return 0;
    p = put_record(p, OPENRRC_BACKUP_OPTIONS, rec, rec_len);
    if (slots != NULL) {
        /* ddns_slots_load gives a blank record no CRC: seal a copy in place */
        uint8_t *const at = p + OPENRRC_BACKUP_RECORD_HEADER;
        p = put_record(p, OPENRRC_BACKUP_DDNS_SLOTS, slots->rec, sizeof slots->rec);
        ddns_slots_seal(at);
    }
    memcpy(out, k_magic, sizeof k_magic);
    out[4] = OPENRRC_BACKUP_VERSION;
    out[5] = 0;
    put_le(&out[6], (uint32_t)(p - out) - OPENRRC_BACKUP_HEADER, 2);
    put_le(p, settings_crc32(out, (size_t)(p - out)), OPENRRC_BACKUP_CRC);
    return (size_t)(p - out) + OPENRRC_BACKUP_CRC;
}

static bool read_records(const uint8_t *p, size_t left, struct openrrc_backup *out)
{
    while (left > 0) {
        if (left < OPENRRC_BACKUP_RECORD_HEADER)
            return false;
        const uint8_t id = p[0];
        const size_t len = get_le(&p[1], 2);
        p += OPENRRC_BACKUP_RECORD_HEADER;
        left -= OPENRRC_BACKUP_RECORD_HEADER;
        if (len > left)
            return false;
        if (id == OPENRRC_BACKUP_OPTIONS) {
            if (!openrrc_options_decode(&out->options, p, len))
                return false;
            out->has_options = true;
        } else if (id == OPENRRC_BACKUP_DDNS_SLOTS) {
            if (!ddns_slots_check(p, len))
                return false;
            out->slots = p;
        }
        p += len;
        left -= len;
    }
    return true;
}

enum openrrc_backup_status openrrc_backup_split(struct settings_file_input *file, struct openrrc_backup *out)
{
    memset(out, 0, sizeof *out);
    if (file->stored < SETTINGS_FILE_HEADER_SIZE || memcmp(file->data, "JrA", 3) != 0)
        return OPENRRC_BACKUP_NONE;
    const uint32_t image = get_le(&file->data[8], 4);
    if (image > SETTINGS_IMAGE_SIZE)
        return OPENRRC_BACKUP_NONE;
    const size_t plain = SETTINGS_FILE_HEADER_SIZE + (size_t)image;
    if (file->stored < plain + sizeof k_magic || memcmp(&file->data[plain], k_magic, sizeof k_magic) != 0)
        return OPENRRC_BACKUP_NONE;

    const uint8_t *part = &file->data[plain];
    const size_t have = file->stored - plain;
    if (have > 4 && part[4] > OPENRRC_BACKUP_VERSION)
        return OPENRRC_BACKUP_TOO_NEW;
    if (have < OPENRRC_BACKUP_HEADER + OPENRRC_BACKUP_CRC || file->received != file->stored)
        return OPENRRC_BACKUP_DAMAGED;
    const size_t body = OPENRRC_BACKUP_HEADER + get_le(&part[6], 2);
    if (have != body + OPENRRC_BACKUP_CRC || settings_crc32(part, body) != get_le(&part[body], 4) ||
        !read_records(&part[OPENRRC_BACKUP_HEADER], body - OPENRRC_BACKUP_HEADER, out)) {
        memset(out, 0, sizeof *out);
        return OPENRRC_BACKUP_DAMAGED;
    }
    file->stored = plain;
    file->received = (uint32_t)plain;
    return OPENRRC_BACKUP_OK;
}
