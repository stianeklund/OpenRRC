/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Persistence of the settings image in the serial flash: primary and backup records, the five
 * extension profiles, the common-network record, load with identity recovery, factory defaults.
 *
 * All flash access goes through settings_flash_hal; there are no globals. The settings image is
 * not kept in battery-backed RAM: the only battery RAM word holds the
 * last reset reason, so no battery RAM access exists here. */
#ifndef RRC_SETTINGS_STORE_H
#define RRC_SETTINGS_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "settings/settings.h"

/* Serial flash map of the settings (byte addresses, 4 KB erase sectors). */
enum settings_flash_map {
    SETTINGS_FLASH_PRIMARY_DEFAULT = 0x000000,   /* profile 0 (the "default profile") */
    SETTINGS_FLASH_BACKUP_DEFAULT = 0x080000,
    SETTINGS_FLASH_MESSAGE_LOG = 0x100000,       /* one 4 KB sector, erased by the web "clearmsgs" query */
    SETTINGS_FLASH_PROFILE_TABLE = 0x101000,     /* five profile entries */
    SETTINGS_FLASH_PROFILE_PRIMARY = 0x102000,   /* profile n: + (n - 1) * stride */
    SETTINGS_FLASH_PROFILE_BACKUP = 0x160000,
    SETTINGS_FLASH_PROFILE_STRIDE = 0x2000,
    SETTINGS_FLASH_COMMON_A = 0x116000,          /* common-network record, two copies */
    SETTINGS_FLASH_COMMON_B = 0x117000,
    SETTINGS_FLASH_IMPORT_STAGING = 0x180000,    /* uploaded settings file, 16 byte header + image */
    SETTINGS_PROFILE_MAX = 5,
    SETTINGS_PROFILE_ENTRY_SIZE = 28,            /* u16 marker + 26 byte name */
    SETTINGS_PROFILE_NAME_SIZE = 26,
    SETTINGS_PROFILE_TABLE_SIZE = 5 * 28,
    SETTINGS_PROFILE_PRESENT = 0x1234,
    SETTINGS_PROFILE_SELECTED = 0x4321,
    SETTINGS_COMMON_RECORD_SIZE = 0x26a,         /* 0x268 bytes of data + CRC-16 */
    SETTINGS_COMMON_DATA_SIZE = 0x268
};

struct settings_flash_hal {
    void *ctx;
    bool (*read)(void *ctx, uint32_t addr, uint8_t *buf, size_t len);
    bool (*erase_sector)(void *ctx, uint32_t addr);   /* the 4 KB sector containing addr */
    /* Programs bytes of an erased range (flash can only clear bits). */
    bool (*program)(void *ctx, uint32_t addr, const uint8_t *data, size_t len);
    /* Lifts (false) or restores (true) the status register block protection around writes. */
    void (*set_write_protect)(void *ctx, bool protect);
};

/* Inputs from the board that the load path consults. */
struct settings_platform {
    uint8_t hw_rev;
    bool mini_variant;          /* K3/0 Mini detected (only counts on a Control panel unit) */
    bool unit_select_high;      /* GPIO P1.29 "device select" strap: low = Control panel; used when revision >= 4 */
};

struct settings_store {
    struct settings_flash_hal flash;
    struct settings_platform platform;
    uint8_t selected_profile;   /* 0 = default profile, 1..5 */
    uint8_t active_profile;     /* the profile that load/save currently address */
    /* Also write the backup record on every save and trust identity edits.
     * Set when the console unlocks the identity fields, after USB/web imports
     * and around the internal repair saves. */
    bool write_backup;
    /* Debug output for the load and save messages: text as printed,
     * newlines included. NULL = silent. */
    void (*print)(void *ctx, const char *text);
    void *print_ctx;
};

/* A profile table entry as stored in flash. */
struct settings_profile_entry {
    uint16_t marker;            /* 0x1234 present, 0x4321 selected, anything else: unused */
    char name[SETTINGS_PROFILE_NAME_SIZE];
};

struct settings_profile_table {
    struct settings_profile_entry entry[SETTINGS_PROFILE_MAX];
};

struct settings_load_report {
    bool crc_ok;                /* image CRC valid after migration */
    bool stored_crc_ok;         /* CRC of the record as read, before migration touched it */
    bool backup_rewritten;      /* the backup copy was bad and a new copy was saved */
    unsigned identity_recovered;/* mask of enum settings_identity items taken from the backup */
    unsigned identity_lost;     /* items that were invalid in both copies */
    bool common_overlay_applied;
    bool flash_error;
};

void settings_store_init(struct settings_store *st, const struct settings_flash_hal *flash,
                         const struct settings_platform *platform);

/* Addresses of the primary and backup records for a profile number (> 5 behaves as 0). */
void settings_store_profile_addresses(uint8_t profile, uint32_t *primary, uint32_t *backup);

/* Mode 0 (select), mode 2 (use temporarily), mode 1 (go back to the selection). */
void settings_store_select(struct settings_store *st, uint8_t profile);
void settings_store_use(struct settings_store *st, uint8_t profile);
void settings_store_use_selected(struct settings_store *st);

/* Seals and writes the image to the active profile (and its backup when
 * write_backup is set), then the common-network record. */
bool settings_store_save(struct settings_store *st, struct settings *s, bool stamp_version);

/* Save and load of the common-network record. */
bool settings_store_save_common(struct settings_store *st, const struct settings *s);
bool settings_store_load_common(struct settings_store *st, struct settings *s, bool *applied);

/* Reads the active profile, recovers identity items from the backup, migrates,
 * checks the CRC, refreshes a bad backup copy and overlays the common-network record. The image
 * is left as read when the CRC does not match (report->crc_ok false); nothing is rewritten then.
 * Quirk, kept: the CRC is judged after migration, so a record that migration
 * changes without saving (for instance fresh factory defaults, which lack the SIP user string
 * and the DDNS names) reports crc_ok false although stored_crc_ok is true. */
bool settings_store_load(struct settings_store *st, struct settings *s, struct settings_load_report *report);

/* Extension (not in v2.95): when the active profile fails its CRC, take the backup copy if
 * that one is valid; when both fail, fall back to factory defaults for `unit`/`program_mode`.
 * `recovered_from` reports 0 = primary, 1 = backup, 2 = defaults. */
bool settings_store_load_or_recover(struct settings_store *st, struct settings *s, enum settings_unit unit,
                                    uint8_t program_mode, struct settings_load_report *report,
                                    unsigned *recovered_from);

/* Factory defaults written to the active profile. */
bool settings_store_factory_reset(struct settings_store *st, struct settings *s, enum settings_unit unit,
                                  uint8_t program_mode);

/* Profile table (flash 0x101000). */
bool settings_store_read_profiles(struct settings_store *st, struct settings_profile_table *table);
/* Selected profile (1..5, 0 = none). `any_present` (optional) reports whether a
 * profile entry up to and including the selected one is in use. */
uint8_t settings_profiles_selected(const struct settings_profile_table *table, bool *any_present);
/* Makes `profile` (0..5, larger = 0) the selected profile, creating unused
 * profiles below it from the default profile, then loads it. Returns false on a flash error. */
bool settings_store_switch_profile(struct settings_store *st, struct settings *s, uint8_t profile,
                                   struct settings_load_report *report);
/* Web "name<N>": stores the name of profile `index` + 1 (0..4) in the table. At most SETTINGS_PROFILE_NAME_SIZE - 1
 * characters are kept; the rest of the field is zeroed and the marker stays. Refuses (false) an index out of range, a profile that is
 * not in use (the web page offers only existing profiles) and a flash error. */
bool settings_store_set_profile_name(struct settings_store *st, size_t index, const char *name);

/* Save the shared role in Default without replacing its settings with the active profile. Update live on success. */
bool settings_store_write_device_type(struct settings_store *st, struct settings *live, enum settings_device_role role);
/* Legacy /pid saves the live image through the default profile and restores the profile selection. */
bool settings_store_write_product_id(struct settings_store *st, struct settings *live, uint32_t product_id);

/* The web "clearmsgs" query: erases the message log sector (0x100000). */
bool settings_store_clear_message_log(struct settings_store *st);

/* Boot: verifies every present profile, restores the
 * selection and loads the selected profile. */
bool settings_store_boot(struct settings_store *st, struct settings *s, struct settings_load_report *report);

#endif
