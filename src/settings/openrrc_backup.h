/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The OpenRRC part of a full backup: what the v2.95 settings file has no place for (OpenRRC's own options and the saved DDNS
 * accounts). A full backup is a normal settings file (settings/settings_file.h) with this part behind it. The settings file
 * itself is unchanged, but v2.95 and older OpenRRC versions refuse a full backup, because the length in its header is not the
 * length of the whole file; for them there is the plain file (/exportBin).
 *
 * Layout (little endian): "OREX", version, 0, length of the records (2 bytes), the records, CRC-32 (settings_crc32) over
 * everything before it. Record: id, length (2 bytes), data. A reader ignores ids it does not know, so a new record needs no new
 * version. Record data is the flash record of its owner, with magic and CRC. Holds DDNS passwords in clear, as the settings do. */
#ifndef RRC_SETTINGS_OPENRRC_BACKUP_H
#define RRC_SETTINGS_OPENRRC_BACKUP_H

#include <stddef.h>
#include <stdint.h>

#include "settings/ddns_slots.h"
#include "settings/openrrc_options.h"
#include "settings/settings_file.h"

enum {
    OPENRRC_BACKUP_VERSION = 1,
    OPENRRC_BACKUP_HEADER = 8,
    OPENRRC_BACKUP_RECORD_HEADER = 3,
    OPENRRC_BACKUP_CRC = 4,
    OPENRRC_BACKUP_OPTIONS = 1,       /* record ids: openrrc_options_encode */
    OPENRRC_BACKUP_DDNS_SLOTS = 2,    /* struct ddns_slots; absent in the backup of a control unit */
    /* longest part, with room for a longer options record */
    OPENRRC_BACKUP_MAX = OPENRRC_BACKUP_HEADER + OPENRRC_BACKUP_RECORD_HEADER + OPENRRC_OPTIONS_RECORD_MAX +
                         OPENRRC_BACKUP_RECORD_HEADER + DDNS_SLOTS_RECORD + OPENRRC_BACKUP_CRC
};

/* The part for `o` and, unless NULL, `slots` (as ddns_slots_load gives them). Returns its length, 0 when `cap` is too small. */
size_t openrrc_backup_build(uint8_t *out, size_t cap, const struct openrrc_options *o, const struct ddns_slots *slots);

struct openrrc_backup {
    bool has_options;
    struct openrrc_options options;
    const uint8_t *slots;   /* DDNS_SLOTS_RECORD bytes inside the file, checked; NULL: none */
};

enum openrrc_backup_status {
    OPENRRC_BACKUP_NONE = 0,   /* a plain settings file, or no settings file at all */
    OPENRRC_BACKUP_OK,
    OPENRRC_BACKUP_DAMAGED,
    OPENRRC_BACKUP_TOO_NEW
};

/* Looks for the part behind the settings file. OK: `file` is cut to the plain settings file, for settings_file_import. On any
 * other status `file` is unchanged. Changes nothing on the unit. */
enum openrrc_backup_status openrrc_backup_split(struct settings_file_input *file, struct openrrc_backup *out);

#endif
