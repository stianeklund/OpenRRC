/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Saved Dynamic DNS accounts (OpenRRC, not in v2.95): copies of the DDNS fields of the settings image, so that a user can try
 * another provider and go back. The DDNS client reads the live settings only and does not know the slots.
 *
 * They live in a record of their own, two copies in two serial-flash sectors that neither v2.95 nor Setup Manager uses. They are
 * shared by all profiles and are not part of the v2.95 settings file (a full backup has them: openrrc_backup.h). They hold passwords: a factory reset erases them.
 *
 * Record: "ODNS", version, slot count, the slots, CRC-16/XMODEM (little endian) over everything before it.
 * Slot: the settings bytes from the check interval to the DDNS password, then the provider byte. No host name: free. */
#ifndef RRC_SETTINGS_DDNS_SLOTS_H
#define RRC_SETTINGS_DDNS_SLOTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "settings/settings.h"
#include "settings/settings_store.h"

enum {
    DDNS_SLOTS_FLASH_A = 0x119000,   /* after the OpenRRC options (settings/openrrc_options.h) */
    DDNS_SLOTS_FLASH_B = 0x11a000,
    DDNS_SLOTS_VERSION = 1,
    DDNS_SLOTS_COUNT = 3,
    DDNS_SLOTS_HEADER = 6,
    DDNS_SLOT_SIZE = 168,
    DDNS_SLOTS_RECORD = DDNS_SLOTS_HEADER + DDNS_SLOTS_COUNT * DDNS_SLOT_SIZE + 2
};

struct ddns_slots {
    uint8_t rec[DDNS_SLOTS_RECORD];
};

enum ddns_slots_status {
    DDNS_SLOTS_OK = 0,
    DDNS_SLOTS_FULL,       /* no free slot for the live account */
    DDNS_SLOTS_NO_HOST,    /* the live account has no host name: nothing to keep */
    DDNS_SLOTS_BAD_SLOT,   /* out of range, or free */
    DDNS_SLOTS_FLASH_ERROR
};

/* Reads the record; without a valid copy all slots are free. false: a flash read failed. */
bool ddns_slots_load(struct ddns_slots *d, const struct settings_flash_hal *flash);

/* Host name of a slot, "" for a free one or an index out of range. */
const char *ddns_slots_host(const struct ddns_slots *d, unsigned slot);
/* The slot that equals the live account, or -1. */
int ddns_slots_current(const struct ddns_slots *d, const struct settings *live);

/* Each of these reads the record, changes it and writes it back. On any status but OK neither the record nor `live` changed
 * (after FLASH_ERROR during the write, one of the two copies can hold the new record). The caller saves the changed `live`
 * (Apply changes).
 *
 * keep: copies the live account to the slot with the same host name and update server, else to a free one.
 * use: keeps the live account the same way, unless `slot` is its own older copy, then loads the slot into `live`.
 * add: keeps the live account, then empties it for a new one; the check interval stays. FULL when no slot is left for the new one.
 * remove: frees the slot of the live account, if it has one, and empties the live account. */
enum ddns_slots_status ddns_slots_keep(const struct settings_flash_hal *flash, const struct settings *live);
enum ddns_slots_status ddns_slots_use(const struct settings_flash_hal *flash, struct settings *live, unsigned slot);
enum ddns_slots_status ddns_slots_add(const struct settings_flash_hal *flash, struct settings *live);
enum ddns_slots_status ddns_slots_remove(const struct settings_flash_hal *flash, struct settings *live);

/* Backup (settings/openrrc_backup.h). seal: writes the CRC of the DDNS_SLOTS_RECORD bytes at `rec`. check: `rec` is a whole
 * record. restore: replaces all slots with those of a checked record; false when the flash did not take it. */
void ddns_slots_seal(uint8_t *rec);
bool ddns_slots_check(const uint8_t *rec, size_t len);
bool ddns_slots_restore(const struct settings_flash_hal *flash, const uint8_t *rec);

/* Factory reset. Leaves sectors alone that hold no record. */
bool ddns_slots_erase(const struct settings_flash_hal *flash);

#endif
