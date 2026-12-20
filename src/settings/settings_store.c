/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings persistence. */
#include "settings/settings_store.h"
#include "util/fmt.h"

#include <string.h>

enum {
    SECTOR = 0x1000,
    COMMON_WIFI_LEN = 0x210,
    COMMON_OFF_DHCP = 0x210,
    COMMON_OFF_IP = 0x211,
    COMMON_OFF_NETMASK = 0x215,
    COMMON_OFF_GATEWAY = 0x219,
    COMMON_OFF_DNS = 0x21d,
    COMMON_OFF_ETH_TYPE = 0x221,
    COMMON_OFF_IP_INTERFACE = 0x222,
    COMMON_OFF_WEB_USER1 = 0x223,
    COMMON_OFF_WEB_PASS1 = 0x234,
    COMMON_OFF_WEB_USER2 = 0x245,
    COMMON_OFF_WEB_PASS2 = 0x256,
    COMMON_OFF_FLAGS = 0x267,
    COMMON_STRING_FIELD = 0x11,      /* 16 characters + NUL, both in the record and in the image */
    COMMON_STRING_CHARS = 0x10,
    COMMON_FLAG_ENABLED = 1,
    COMMON_FLAG_SECOND = 2,
    IMG_WIFI = 0x2af,
    IMG_DHCP = 0x01a,
    IMG_ETH_TYPE = 0x01b,
    IMG_IP = 0x00e,
    IMG_NETMASK = 0x012,
    IMG_GATEWAY = 0x016,
    IMG_DNS = 0x114,
    IMG_IP_INTERFACE = 0x4c3,
    IMG_WEB_USER1 = 0x224,
    IMG_WEB_PASS1 = 0x235,
    IMG_WEB_USER2 = 0x4ca,
    IMG_WEB_PASS2 = 0x4db,
    IMG_COMMON_ENABLED = 0x4ed,
    IMG_COMMON_SECOND = 0x4ee,
    IMG_DEVICE_TYPE_MIN_HW = 4       /* hardware revision with a device-select strap */
};

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void say(const struct settings_store *st, const char *text)
{
    if (st->print != NULL)
        st->print(st->print_ctx, text);
}

void settings_store_init(struct settings_store *st, const struct settings_flash_hal *flash,
                         const struct settings_platform *platform)
{
    memset(st, 0, sizeof *st);
    st->flash = *flash;
    st->platform = *platform;
}

/* ---- profile addressing --------------------------------------------------------------------- */

void settings_store_profile_addresses(uint8_t profile, uint32_t *primary, uint32_t *backup)
{
    if (profile < 1 || profile > SETTINGS_PROFILE_MAX) {
        *primary = SETTINGS_FLASH_PRIMARY_DEFAULT;
        *backup = SETTINGS_FLASH_BACKUP_DEFAULT;
        return;
    }
    *primary = SETTINGS_FLASH_PROFILE_PRIMARY + (uint32_t)(profile - 1) * SETTINGS_FLASH_PROFILE_STRIDE;
    *backup = SETTINGS_FLASH_PROFILE_BACKUP + (uint32_t)(profile - 1) * SETTINGS_FLASH_PROFILE_STRIDE;
}

void settings_store_select(struct settings_store *st, uint8_t profile)
{
    st->selected_profile = profile;
    st->active_profile = profile;
}

void settings_store_use(struct settings_store *st, uint8_t profile) { st->active_profile = profile; }

void settings_store_use_selected(struct settings_store *st) { st->active_profile = st->selected_profile; }

/* ---- flash helpers -------------------------------------------------------------------------- */

static bool flash_read(struct settings_store *st, uint32_t addr, uint8_t *buf, size_t len)
{
    return st->flash.read(st->flash.ctx, addr, buf, len);
}

/* Erases the sector at `addr` and programs `len` bytes. The caller has lifted the protection. */
static bool flash_rewrite_sector(struct settings_store *st, uint32_t addr, const uint8_t *data, size_t len)
{
    return st->flash.erase_sector(st->flash.ctx, addr) && st->flash.program(st->flash.ctx, addr, data, len);
}

static bool primary_address(const struct settings_store *st)
{
    return st->active_profile >= 1 && st->active_profile <= SETTINGS_PROFILE_MAX;
}

static void active_addresses(const struct settings_store *st, uint32_t *primary, uint32_t *backup)
{
    settings_store_profile_addresses(st->active_profile, primary, backup);
}

/* ---- common-network record ------------------------------------------------------------------ */

static void copy_string_field(uint8_t *dst, const uint8_t *src)
{
    size_t n = 0;
    memset(dst, 0, COMMON_STRING_FIELD);
    while (n < COMMON_STRING_CHARS && src[n] != 0) {
        dst[n] = src[n];
        ++n;
    }
}

bool settings_store_save_common(struct settings_store *st, const struct settings *s)
{
    uint8_t rec[SETTINGS_COMMON_RECORD_SIZE];
    memset(rec, 0, sizeof rec);
    memcpy(rec, &s->raw[IMG_WIFI], COMMON_WIFI_LEN);
    rec[COMMON_OFF_DHCP] = s->raw[IMG_DHCP];
    rec[COMMON_OFF_ETH_TYPE] = s->raw[IMG_ETH_TYPE];
    rec[COMMON_OFF_IP_INTERFACE] = s->raw[IMG_IP_INTERFACE];
    memcpy(&rec[COMMON_OFF_IP], &s->raw[IMG_IP], 4);
    memcpy(&rec[COMMON_OFF_NETMASK], &s->raw[IMG_NETMASK], 4);
    memcpy(&rec[COMMON_OFF_GATEWAY], &s->raw[IMG_GATEWAY], 4);
    memcpy(&rec[COMMON_OFF_DNS], &s->raw[IMG_DNS], 4);
    copy_string_field(&rec[COMMON_OFF_WEB_USER1], &s->raw[IMG_WEB_USER1]);
    copy_string_field(&rec[COMMON_OFF_WEB_PASS1], &s->raw[IMG_WEB_PASS1]);
    copy_string_field(&rec[COMMON_OFF_WEB_USER2], &s->raw[IMG_WEB_USER2]);
    copy_string_field(&rec[COMMON_OFF_WEB_PASS2], &s->raw[IMG_WEB_PASS2]);
    /* Only these two bits of byte 0x267 are used; the other bits are written as zero (the CRC covers
     * the byte). */
    rec[COMMON_OFF_FLAGS] = (uint8_t)((s->raw[IMG_COMMON_ENABLED] != 0 ? COMMON_FLAG_ENABLED : 0) |
                                      (s->raw[IMG_COMMON_SECOND] != 0 ? COMMON_FLAG_SECOND : 0));
    put_le16(&rec[SETTINGS_COMMON_DATA_SIZE], settings_crc16(rec, SETTINGS_COMMON_DATA_SIZE));

    st->flash.set_write_protect(st->flash.ctx, false);
    bool ok = flash_rewrite_sector(st, SETTINGS_FLASH_COMMON_A, rec, sizeof rec) &&
              flash_rewrite_sector(st, SETTINGS_FLASH_COMMON_B, rec, sizeof rec);
    st->flash.set_write_protect(st->flash.ctx, true);
    char line[48];
    (void)fmt_snprintf(line, sizeof line, "settings: Wi-Fi block saved, CRC %u\n", (unsigned)le16(&rec[SETTINGS_COMMON_DATA_SIZE]));
    say(st, line);
    return ok;
}

static void restore_string_field(uint8_t *dst, const uint8_t *src)
{
    copy_string_field(dst, src);
}

bool settings_store_load_common(struct settings_store *st, struct settings *s, bool *applied)
{
    uint8_t rec[SETTINGS_COMMON_RECORD_SIZE];
    bool valid = false;
    *applied = false;
    static const uint32_t copies[2] = {SETTINGS_FLASH_COMMON_A, SETTINGS_FLASH_COMMON_B};
    for (size_t i = 0; i < 2 && !valid; ++i) {
        if (!flash_read(st, copies[i], rec, sizeof rec)) {
            return false;
        }
        valid = settings_crc16(rec, SETTINGS_COMMON_DATA_SIZE) == le16(&rec[SETTINGS_COMMON_DATA_SIZE]);
    }
    const uint8_t flags = rec[COMMON_OFF_FLAGS];
    if (!valid) {
        /* Neither copy is intact: the enable flag still follows bit 0 of the last copy read. */
        s->raw[IMG_COMMON_ENABLED] = flags & COMMON_FLAG_ENABLED;
        return true;
    }
    if ((flags & COMMON_FLAG_ENABLED) != 0) {
        memcpy(&s->raw[IMG_WIFI], rec, COMMON_WIFI_LEN);
        s->raw[IMG_IP_INTERFACE] = rec[COMMON_OFF_IP_INTERFACE];
        s->raw[IMG_DHCP] = rec[COMMON_OFF_DHCP];
        s->raw[IMG_ETH_TYPE] = rec[COMMON_OFF_ETH_TYPE];
        memcpy(&s->raw[IMG_IP], &rec[COMMON_OFF_IP], 4);
        memcpy(&s->raw[IMG_NETMASK], &rec[COMMON_OFF_NETMASK], 4);
        memcpy(&s->raw[IMG_GATEWAY], &rec[COMMON_OFF_GATEWAY], 4);
        memcpy(&s->raw[IMG_DNS], &rec[COMMON_OFF_DNS], 4);
        restore_string_field(&s->raw[IMG_WEB_USER1], &rec[COMMON_OFF_WEB_USER1]);
        restore_string_field(&s->raw[IMG_WEB_PASS1], &rec[COMMON_OFF_WEB_PASS1]);
        restore_string_field(&s->raw[IMG_WEB_USER2], &rec[COMMON_OFF_WEB_USER2]);
        restore_string_field(&s->raw[IMG_WEB_PASS2], &rec[COMMON_OFF_WEB_PASS2]);
        *applied = true;
    }
    s->raw[IMG_COMMON_ENABLED] = flags & COMMON_FLAG_ENABLED;
    s->raw[IMG_COMMON_SECOND] = (flags & COMMON_FLAG_SECOND) != 0 ? 1 : 0;
    return true;
}

/* ---- save ----------------------------------------------------------------------------------- */

bool settings_store_save(struct settings_store *st, struct settings *s, bool stamp_version)
{
    uint32_t primary;
    uint32_t backup;
    active_addresses(st, &primary, &backup);
    settings_seal(s, stamp_version);

    st->flash.set_write_protect(st->flash.ctx, false);
    bool ok = flash_rewrite_sector(st, primary, s->raw, SETTINGS_IMAGE_SIZE);
    if (ok && st->write_backup) {
        say(st, "settings: writing the backup copy\n");
        ok = flash_rewrite_sector(st, backup, s->raw, SETTINGS_IMAGE_SIZE);
    }
    st->flash.set_write_protect(st->flash.ctx, true);
    return ok && settings_store_save_common(st, s);
}

/* ---- load ----------------------------------------------------------------------------------- */

/* The backup copy is read into `s` and probed; `s` is restored by the
 * caller re-reading the primary record. */
struct identity_state {
    uint16_t calc[4];
    uint16_t stored[4];
};

static bool all_zero(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != 0) {
            return false;
        }
    }
    return true;
}

static bool read_image(struct settings_store *st, uint32_t addr, struct settings *s)
{
    return flash_read(st, addr, s->raw, SETTINGS_IMAGE_SIZE);
}

/* Saves a repaired identity item, then prints `done` (the save prints its own line first). */
static bool resave_identity(struct settings_store *st, struct settings *s, uint32_t primary, const char *done)
{
    (void)primary;
    const bool ok = settings_store_save(st, s, false);
    say(st, done);
    return ok;
}

/* Identity items 0..3: serial, MAC, product id, device type (see settings_identity). */
static bool recover_serial(struct settings_store *st, struct settings *s, uint32_t primary, uint32_t backup,
                           const struct identity_state *id, struct settings_load_report *r)
{
    const bool bad = id->calc[0] != id->stored[0] || all_zero(&s->raw[settings_off_serial], 4);
    if (!bad) {
        return true;
    }
    say(st, "settings: serial number CRC is bad, trying the backup: ");
    uint8_t serial[4];
    if (!read_image(st, backup, s)) {
        return false;
    }
    const bool backup_ok = settings_crc16(&s->raw[settings_off_serial], 4) == le16(&s->raw[settings_off_serial_crc]) &&
                           !all_zero(&s->raw[settings_off_serial], 4);
    memcpy(serial, &s->raw[settings_off_serial], 4);
    if (!read_image(st, primary, s)) {
        return false;
    }
    if (!backup_ok) {
        say(st, "no usable copy\n");
        r->identity_lost |= SETTINGS_IDENTITY_SERIAL;
        return true;
    }
    memcpy(&s->raw[settings_off_serial], serial, 4);
    r->identity_recovered |= SETTINGS_IDENTITY_SERIAL;
    return resave_identity(st, s, primary, "restored\n");
}

static bool recover_mac(struct settings_store *st, struct settings *s, uint32_t primary, uint32_t backup,
                        const struct identity_state *id, struct settings_load_report *r)
{
    const bool bad = id->calc[1] != id->stored[1] || all_zero(&s->raw[settings_off_mac], 6);
    if (!bad) {
        return true;
    }
    say(st, "settings: MAC address CRC is bad, trying the backup: ");
    uint8_t mac[6];
    if (!read_image(st, backup, s)) {
        return false;
    }
    const bool backup_ok = settings_crc16(&s->raw[settings_off_mac], 6) == le16(&s->raw[settings_off_mac_crc]) &&
                           !all_zero(&s->raw[settings_off_mac], 6);
    memcpy(mac, &s->raw[settings_off_mac], 6);
    if (!read_image(st, primary, s)) {
        return false;
    }
    if (!backup_ok) {
        say(st, "no usable copy\n");
        r->identity_lost |= SETTINGS_IDENTITY_MAC;
        return true;
    }
    memcpy(&s->raw[settings_off_mac], mac, 6);
    r->identity_recovered |= SETTINGS_IDENTITY_MAC;
    return resave_identity(st, s, primary, "restored\n");
}

static bool recover_product_id(struct settings_store *st, struct settings *s, uint32_t primary, uint32_t backup,
                               const struct identity_state *id, struct settings_load_report *r)
{
    if (id->calc[2] == id->stored[2]) {
        return true;
    }
    say(st, "settings: product ID CRC is bad, trying the backup: ");
    uint8_t pid[4];
    if (!read_image(st, backup, s)) {
        return false;
    }
    const bool backup_ok = settings_crc16(&s->raw[settings_off_product_id], 4) == le16(&s->raw[settings_off_product_id_crc]);
    memcpy(pid, &s->raw[settings_off_product_id], 4);
    if (!read_image(st, primary, s)) {
        return false;
    }
    if (!backup_ok) {
        say(st, "no usable copy\n");
        r->identity_lost |= SETTINGS_IDENTITY_PRODUCT_ID;
        return true;
    }
    memcpy(&s->raw[settings_off_product_id], pid, 4);
    r->identity_recovered |= SETTINGS_IDENTITY_PRODUCT_ID;
    return resave_identity(st, s, primary, "restored\n");
}

static bool recover_device_type(struct settings_store *st, struct settings *s, uint32_t primary, uint32_t backup,
                                const struct identity_state *id, struct settings_load_report *r)
{
    if (id->calc[3] == id->stored[3]) {
        return true;
    }
    say(st, "settings: device type CRC is bad, trying the backup: ");
    if (!read_image(st, backup, s)) {
        return false;
    }
    const bool backup_ok = settings_crc16(&s->raw[settings_off_device_type], 1) == le16(&s->raw[settings_off_device_type_crc]);
    const uint8_t device_type = s->raw[settings_off_device_type];
    if (!read_image(st, primary, s)) {
        return false;
    }
    if (backup_ok) {
        s->raw[settings_off_device_type] = device_type;
        r->identity_recovered |= SETTINGS_IDENTITY_DEVICE_TYPE;
        return resave_identity(st, s, primary, "restored\n");
    }
    say(st, "no usable copy\n");
    r->identity_lost |= SETTINGS_IDENTITY_DEVICE_TYPE;
    if (st->platform.hw_rev >= IMG_DEVICE_TYPE_MIN_HW) {
        /* No usable copy: the strap on the board decides between Control panel and radio unit. */
        s->raw[settings_off_device_type] = st->platform.unit_select_high ? 0 : 1;
        return resave_identity(st, s, primary, "using the board's unit-select strap instead\n");
    }
    return true;
}

static void read_identity_state(const struct settings *s, struct identity_state *id)
{
    id->calc[0] = settings_crc16(&s->raw[settings_off_serial], 4);
    id->stored[0] = le16(&s->raw[settings_off_serial_crc]);
    id->calc[1] = settings_crc16(&s->raw[settings_off_mac], 6);
    id->stored[1] = le16(&s->raw[settings_off_mac_crc]);
    id->calc[2] = settings_crc16(&s->raw[settings_off_product_id], 4);
    id->stored[2] = le16(&s->raw[settings_off_product_id_crc]);
    id->calc[3] = settings_crc16(&s->raw[settings_off_device_type], 1);
    id->stored[3] = le16(&s->raw[settings_off_device_type_crc]);
}

static void migrate_common_checkpoint(void *ctx, const struct settings *s)
{
    (void)settings_store_save_common(ctx, s);   /* no error path here; the save that follows reports */
}

bool settings_store_load(struct settings_store *st, struct settings *s, struct settings_load_report *report)
{
    struct settings_load_report local;
    struct settings_load_report *r = report != NULL ? report : &local;
    memset(r, 0, sizeof *r);
    uint32_t primary;
    uint32_t backup;
    active_addresses(st, &primary, &backup);

    if (!read_image(st, backup, s)) {
        r->flash_error = true;
        return false;
    }
    const bool backup_crc_ok = settings_crc16(s->raw, SETTINGS_CRC_OFFSET) == le16(&s->raw[SETTINGS_CRC_OFFSET]);
    if (!read_image(st, SETTINGS_FLASH_PRIMARY_DEFAULT, s)) {
        r->flash_error = true;
        return false;
    }

    if (primary_address(st)) {
        /* An extension profile shares the identity of the default profile. */
        uint8_t serial[4];
        uint8_t pid[4];
        uint8_t mac[6];
        const uint8_t device_type = s->raw[settings_off_device_type];
        memcpy(serial, &s->raw[settings_off_serial], 4);
        memcpy(pid, &s->raw[settings_off_product_id], 4);
        memcpy(mac, &s->raw[settings_off_mac], 6);
        if (!read_image(st, primary, s)) {
            r->flash_error = true;
            return false;
        }
        memcpy(&s->raw[settings_off_serial], serial, 4);
        memcpy(&s->raw[settings_off_product_id], pid, 4);
        memcpy(&s->raw[settings_off_mac], mac, 6);
        const bool role_changed = s->raw[settings_off_device_type] != device_type;
        const bool crc_ok_before_role = role_changed && settings_block_crc_ok(s);
        s->raw[settings_off_device_type] = device_type;
        if (crc_ok_before_role)   /* role belongs to Default, not the independently sealed profile */
            settings_seal(s, false);
    } else {
        struct identity_state id;
        read_identity_state(s, &id);
        if (!recover_serial(st, s, primary, backup, &id, r) || !recover_mac(st, s, primary, backup, &id, r) ||
            !recover_product_id(st, s, primary, backup, &id, r) ||
            !recover_device_type(st, s, primary, backup, &id, r)) {
            r->flash_error = true;
            return false;
        }
    }

    r->stored_crc_ok = settings_block_crc_ok(s);
    const struct settings_migrate_params mp = {st->platform.hw_rev, st->platform.mini_variant, migrate_common_checkpoint, st};
    if (settings_migrate(s, &mp) && !settings_store_save(st, s, true)) {
        r->flash_error = true;
        return false;
    }
    r->crc_ok = settings_block_crc_ok(s);
    if (r->crc_ok && !backup_crc_ok) {
        const bool saved_flag = st->write_backup;
        st->write_backup = true;
        r->backup_rewritten = true;
        say(st, "settings: backup copy CRC is bad, writing a new copy\n");
        const bool ok = settings_store_save(st, s, true);
        st->write_backup = saved_flag;
        if (!ok) {
            r->flash_error = true;
            return false;
        }
    }
    if (!settings_store_load_common(st, s, &r->common_overlay_applied)) {
        r->flash_error = true;
        return false;
    }
    return r->crc_ok;
}

/* Load that also accepts a record whose only fault is the stale post-migration CRC: the normalised
 * image is sealed and saved so later plain loads succeed. */
static bool load_and_settle(struct settings_store *st, struct settings *s, struct settings_load_report *r)
{
    if (settings_store_load(st, s, r)) {
        return true;
    }
    if (r->flash_error || !r->stored_crc_ok) {
        return false;
    }
    if (!settings_store_save(st, s, true)) {
        r->flash_error = true;
        return false;
    }
    r->crc_ok = settings_block_crc_ok(s);
    return r->crc_ok;
}

bool settings_store_load_or_recover(struct settings_store *st, struct settings *s, enum settings_unit unit,
                                    uint8_t program_mode, struct settings_load_report *report,
                                    unsigned *recovered_from)
{
    struct settings_load_report local;
    struct settings_load_report *r = report != NULL ? report : &local;
    unsigned from_local;
    unsigned *from = recovered_from != NULL ? recovered_from : &from_local;
    *from = 0;
    if (load_and_settle(st, s, r)) {
        return true;
    }
    if (r->flash_error) {
        return false;
    }
    uint32_t primary;
    uint32_t backup;
    active_addresses(st, &primary, &backup);
    struct settings candidate;
    if (read_image(st, backup, &candidate) && settings_block_crc_ok(&candidate)) {
        /* Rewrite the primary record from the intact backup, then run the normal load again. */
        st->flash.set_write_protect(st->flash.ctx, false);
        const bool ok = flash_rewrite_sector(st, primary, candidate.raw, SETTINGS_IMAGE_SIZE);
        st->flash.set_write_protect(st->flash.ctx, true);
        if (ok && load_and_settle(st, s, r)) {
            *from = 1;
            return true;
        }
    }
    *from = 2;
    return settings_store_factory_reset(st, s, unit, program_mode) && load_and_settle(st, s, r);
}

/* ---- factory defaults ----------------------------------------------------------------------- */

bool settings_store_factory_reset(struct settings_store *st, struct settings *s, enum settings_unit unit,
                                  uint8_t program_mode)
{
    const struct settings_default_params p = {unit, program_mode, st->platform.hw_rev,
                                              st->platform.mini_variant};
    settings_set_defaults(s, &p);
    return settings_store_save(st, s, true);
}

/* ---- profile table -------------------------------------------------------------------------- */

static void profiles_from_bytes(const uint8_t *raw, struct settings_profile_table *t)
{
    for (size_t i = 0; i < SETTINGS_PROFILE_MAX; ++i) {
        const uint8_t *e = raw + i * SETTINGS_PROFILE_ENTRY_SIZE;
        t->entry[i].marker = le16(e);
        memcpy(t->entry[i].name, e + 2, SETTINGS_PROFILE_NAME_SIZE);
    }
}

static void profiles_to_bytes(const struct settings_profile_table *t, uint8_t *raw)
{
    for (size_t i = 0; i < SETTINGS_PROFILE_MAX; ++i) {
        uint8_t *e = raw + i * SETTINGS_PROFILE_ENTRY_SIZE;
        put_le16(e, t->entry[i].marker);
        memcpy(e + 2, t->entry[i].name, SETTINGS_PROFILE_NAME_SIZE);
    }
}

bool settings_store_read_profiles(struct settings_store *st, struct settings_profile_table *table)
{
    uint8_t raw[SETTINGS_PROFILE_TABLE_SIZE];
    if (!flash_read(st, SETTINGS_FLASH_PROFILE_TABLE, raw, sizeof raw)) {
        return false;
    }
    profiles_from_bytes(raw, table);
    return true;
}

static bool write_profiles(struct settings_store *st, const struct settings_profile_table *table)
{
    uint8_t raw[SETTINGS_PROFILE_TABLE_SIZE];
    profiles_to_bytes(table, raw);
    st->flash.set_write_protect(st->flash.ctx, false);
    const bool ok = flash_rewrite_sector(st, SETTINGS_FLASH_PROFILE_TABLE, raw, sizeof raw);
    st->flash.set_write_protect(st->flash.ctx, true);
    return ok;
}

static bool profile_in_use(uint16_t marker)
{
    return marker == SETTINGS_PROFILE_PRESENT || marker == SETTINGS_PROFILE_SELECTED;
}

uint8_t settings_profiles_selected(const struct settings_profile_table *table, bool *any_present)
{
    bool seen = false;
    for (size_t i = 0; i < SETTINGS_PROFILE_MAX; ++i) {
        seen = seen || profile_in_use(table->entry[i].marker);
        if (table->entry[i].marker == SETTINGS_PROFILE_SELECTED) {
            if (any_present != NULL) {
                *any_present = true;
            }
            return (uint8_t)(i + 1);
        }
    }
    if (any_present != NULL) {
        *any_present = seen;
    }
    return 0;
}

/* Unused profile `index` (0-based) starts as a copy of the default profile. */
static bool create_profile(struct settings_store *st, struct settings *s, struct settings_profile_entry *entry,
                           size_t index)
{
    const size_t number = index + 1;
    /* "Profile N" with its NUL; the rest of the name field keeps whatever the flash held. */
    static const char prefix[] = "Profile ";
    memcpy(entry->name, prefix, sizeof prefix - 1);
    entry->name[sizeof prefix - 1] = (char)('0' + number);
    entry->name[sizeof prefix] = 0;
    settings_store_use(st, 0);
    struct settings_load_report r;
    (void)settings_store_load(st, s, &r);
    if (r.flash_error) {
        return false;
    }
    settings_store_use(st, (uint8_t)number);
    const bool saved_flag = st->write_backup;
    st->write_backup = true;
    const bool ok = settings_store_save(st, s, true);
    st->write_backup = saved_flag;
    return ok;
}

bool settings_store_switch_profile(struct settings_store *st, struct settings *s, uint8_t profile,
                                   struct settings_load_report *report)
{
    struct settings_profile_table table;
    if (!settings_store_read_profiles(st, &table)) {
        return false;
    }
    bool changed = false;
    if (profile >= 1 && profile <= SETTINGS_PROFILE_MAX) {
        for (size_t i = 0; i < SETTINGS_PROFILE_MAX; ++i) {
            struct settings_profile_entry *e = &table.entry[i];
            const bool wanted = i + 1 == profile;
            if (!profile_in_use(e->marker)) {
                if (!create_profile(st, s, e, i)) {
                    return false;
                }
                changed = true;
                e->marker = SETTINGS_PROFILE_PRESENT;
            }
            const uint16_t target = wanted ? SETTINGS_PROFILE_SELECTED : SETTINGS_PROFILE_PRESENT;
            if (e->marker != target) {
                e->marker = target;
                changed = true;
            }
        }
    } else {
        profile = 0;
        for (size_t i = 0; i < SETTINGS_PROFILE_MAX; ++i) {
            if (table.entry[i].marker == SETTINGS_PROFILE_SELECTED) {
                table.entry[i].marker = SETTINGS_PROFILE_PRESENT;
                changed = true;
            }
        }
    }
    if (changed && !write_profiles(st, &table)) {
        return false;
    }
    settings_store_select(st, profile);
    return settings_store_load(st, s, report);
}

bool settings_store_set_profile_name(struct settings_store *st, size_t index, const char *name)
{
    struct settings_profile_table table;
    struct settings_profile_entry *e;
    size_t n;

    if (index >= SETTINGS_PROFILE_MAX || !settings_store_read_profiles(st, &table)) {
        return false;
    }
    e = &table.entry[index];
    if (!profile_in_use(e->marker)) {
        return false;
    }
    n = strlen(name);
    if (n > SETTINGS_PROFILE_NAME_SIZE - 1) {
        n = SETTINGS_PROFILE_NAME_SIZE - 1;
    }
    memset(e->name, 0, sizeof e->name);
    memcpy(e->name, name, n);
    return write_profiles(st, &table);
}

static bool save_through_default_profile(struct settings_store *st, struct settings *live)
{
    /* The backup record follows the identity change, otherwise a recovery from it would bring the old value back. */
    const bool saved_flag = st->write_backup;

    settings_store_use(st, 0);
    st->write_backup = true;
    const bool ok = settings_store_save(st, live, true);
    st->write_backup = saved_flag;
    settings_store_use_selected(st);
    return ok;
}

bool settings_store_write_device_type(struct settings_store *st, struct settings *live, enum settings_device_role role)
{
    if (role != SETTINGS_DEVICE_ROLE_RADIO && role != SETTINGS_DEVICE_ROLE_CONTROL)
        return false;
    struct settings saved;
    if (!read_image(st, SETTINGS_FLASH_PRIMARY_DEFAULT, &saved) || !settings_block_crc_ok(&saved))
        return false;

    /* The role is shared across profiles. Do not copy the active profile or unsaved edits into Default. */
    saved.raw[settings_off_device_type] = (uint8_t)role;
    settings_seal(&saved, false);
    st->flash.set_write_protect(st->flash.ctx, false);
    const bool ok = flash_rewrite_sector(st, SETTINGS_FLASH_BACKUP_DEFAULT, saved.raw, SETTINGS_IMAGE_SIZE) &&
                    flash_rewrite_sector(st, SETTINGS_FLASH_PRIMARY_DEFAULT, saved.raw, SETTINGS_IMAGE_SIZE);
    st->flash.set_write_protect(st->flash.ctx, true);
    if (ok) {
        live->raw[settings_off_device_type] = (uint8_t)role;
        settings_seal(live, false);
    }
    return ok;
}

bool settings_store_write_product_id(struct settings_store *st, struct settings *live, uint32_t product_id)
{
    for (unsigned i = 0; i < 4; ++i) {
        live->raw[settings_off_product_id + i] = (uint8_t)(product_id >> (8 * i));
    }
    return save_through_default_profile(st, live);
}

bool settings_store_clear_message_log(struct settings_store *st)
{
    st->flash.set_write_protect(st->flash.ctx, false);
    const bool ok = st->flash.erase_sector(st->flash.ctx, SETTINGS_FLASH_MESSAGE_LOG);
    st->flash.set_write_protect(st->flash.ctx, true);
    return ok;
}

bool settings_store_boot(struct settings_store *st, struct settings *s, struct settings_load_report *report)
{
    struct settings_profile_table table;
    if (!settings_store_read_profiles(st, &table)) {
        return false;
    }
    const uint8_t selected = settings_profiles_selected(&table, NULL);
    for (size_t i = 0; i < SETTINGS_PROFILE_MAX; ++i) {
        if (!profile_in_use(table.entry[i].marker)) {
            continue;
        }
        settings_store_use(st, (uint8_t)(i + 1));
        struct settings_load_report r;
        if (!settings_store_load(st, s, &r) && r.flash_error) {
            return false;
        }
        if (!r.crc_ok) {
            /* Re-seal whatever was read so the profile carries a valid CRC again. */
            const bool saved_flag = st->write_backup;
            st->write_backup = true;
            const bool ok = settings_store_save(st, s, true);
            st->write_backup = saved_flag;
            if (!ok) {
                return false;
            }
        }
    }
    settings_store_select(st, selected);
    return settings_store_load(st, s, report);
}
