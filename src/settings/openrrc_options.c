/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "settings/openrrc_options.h"

#include <string.h>

#include "util/crc.h"

static const uint8_t k_magic[4] = {'O', 'R', 'R', 'C'};

void openrrc_options_defaults(struct openrrc_options *o)
{
    memset(o, 0, sizeof *o);
    o->smooth_playout = true;                /* deviation from v2.95 playout, on by default (rtp_set_smooth_playout) */
    o->sidetone_sources = OPENRRC_SIDETONE_ALL; /* deviation from v2.95: per-source switches, all on by default */
}

size_t openrrc_options_encode(const struct openrrc_options *o, uint8_t *out, size_t cap)
{
    const size_t body = OPENRRC_OPTIONS_HEADER + OPENRRC_OPTIONS_PAYLOAD;

    if (cap < body + 2)
        return 0;
    memcpy(out, k_magic, sizeof k_magic);
    out[4] = OPENRRC_OPTIONS_VERSION;
    out[5] = OPENRRC_OPTIONS_PAYLOAD;
    out[6] = o->ts590_pass;
    out[7] = o->audio_off ? 1 : 0;
    out[8] = o->smooth_playout ? 1 : 0;
    out[9] = o->concealment ? 1 : 0;
    out[10] = o->adaptive_delay ? 1 : 0;
    out[11] = (uint8_t)(o->sidetone_sources & OPENRRC_SIDETONE_ALL);
    out[12] = o->leave_radio_on ? 1 : 0;
    const uint16_t crc = crc16_xmodem(out, body);
    out[body] = (uint8_t)(crc & 0xffu);
    out[body + 1] = (uint8_t)(crc >> 8);
    return body + 2;
}

bool openrrc_options_decode(struct openrrc_options *o, const uint8_t *rec, size_t len)
{
    openrrc_options_defaults(o);
    if (len < OPENRRC_OPTIONS_HEADER + 2 || memcmp(rec, k_magic, sizeof k_magic) != 0 || rec[4] == 0)
        return false;
    const size_t payload = rec[5];
    const size_t body = OPENRRC_OPTIONS_HEADER + payload;
    if (payload < 1 || body + 2 > len)
        return false;
    const uint16_t crc = (uint16_t)(rec[body] | (rec[body + 1] << 8));
    if (crc16_xmodem(rec, body) != crc)
        return false;
    o->ts590_pass = rec[OPENRRC_OPTIONS_HEADER];
    if (payload >= 2)
        o->audio_off = rec[OPENRRC_OPTIONS_HEADER + 1] != 0;
    if (rec[4] >= 3 && payload >= 3)
        o->smooth_playout = rec[OPENRRC_OPTIONS_HEADER + 2] != 0;
    if (rec[4] >= 4 && payload >= 4)
        o->concealment = rec[OPENRRC_OPTIONS_HEADER + 3] != 0;
    if (rec[4] >= 5 && payload >= 5)
        o->adaptive_delay = rec[OPENRRC_OPTIONS_HEADER + 4] != 0;
    if (rec[4] >= 6 && payload >= 6)
        o->sidetone_sources = (uint8_t)(rec[OPENRRC_OPTIONS_HEADER + 5] & OPENRRC_SIDETONE_ALL);
    if (rec[4] >= 7 && payload >= 7)
        o->leave_radio_on = rec[OPENRRC_OPTIONS_HEADER + 6] != 0;
    return true;
}

bool openrrc_options_load(struct openrrc_options *o, const struct settings_flash_hal *flash)
{
    uint8_t rec[OPENRRC_OPTIONS_RECORD_MAX];

    openrrc_options_defaults(o);
    if (flash == NULL || flash->read == NULL || !flash->read(flash->ctx, OPENRRC_OPTIONS_FLASH_ADDR, rec, sizeof rec))
        return false;
    return openrrc_options_decode(o, rec, sizeof rec);
}

bool openrrc_options_save(const struct openrrc_options *o, const struct settings_flash_hal *flash)
{
    uint8_t rec[OPENRRC_OPTIONS_RECORD_MAX];
    const size_t len = openrrc_options_encode(o, rec, sizeof rec);

    if (len == 0 || flash == NULL || flash->erase_sector == NULL || flash->program == NULL)
        return false;
    /* A sector erase stalls the unit for tens of milliseconds: skip it when flash already holds this record. */
    uint8_t now[OPENRRC_OPTIONS_HEADER + OPENRRC_OPTIONS_PAYLOAD + 2];
    if (len == sizeof now && flash->read != NULL && flash->read(flash->ctx, OPENRRC_OPTIONS_FLASH_ADDR, now, len) &&
        memcmp(now, rec, len) == 0)
        return true;
    if (flash->set_write_protect != NULL)
        flash->set_write_protect(flash->ctx, false);
    const bool ok = flash->erase_sector(flash->ctx, OPENRRC_OPTIONS_FLASH_ADDR) &&
                    flash->program(flash->ctx, OPENRRC_OPTIONS_FLASH_ADDR, rec, len);
    if (flash->set_write_protect != NULL)
        flash->set_write_protect(flash->ctx, true);
    return ok;
}
