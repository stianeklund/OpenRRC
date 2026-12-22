/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "settings/ddns_slots.h"
#include "settings/settings_platform_store.h"

#include <string.h>

#include "settings/settings_spi_flash.h"
#include "system/firmware_update.h"

static void refresh_platform(struct settings_platform_store *p)
{
    p->sample_platform(p->sample_ctx, &p->store.platform);
}

static enum settings_unit unit_from_strap(const struct settings_platform *platform)
{
    return platform->unit_select_high ? SETTINGS_UNIT_RADIO : SETTINGS_UNIT_PANEL;   /* strap low = control panel */
}

static void fill_defaults(const struct settings_platform *platform, struct settings *out)
{
    const struct settings_default_params params = {unit_from_strap(platform), SETTINGS_PLATFORM_DEFAULT_PROGRAM_MODE,
                                                   platform->hw_rev, platform->mini_variant};
    settings_set_defaults(out, &params);
}

/* Boot check of the profiles, then the load. A record whose stored CRC is good is usable even when migration left the
 * image unsealed (the CRC is judged after migration). Otherwise nothing is written to flash: `out` gets the defaults in RAM
 * and the caller reports "setup load error"; the factory-reset pin is the way to rewrite the flash. */
static bool store_load(void *ctx, struct settings *out)
{
    struct settings_platform_store *p = ctx;
    refresh_platform(p);
    memset(&p->last_load, 0, sizeof p->last_load);
    const bool read_ok = settings_store_boot(&p->store, out, &p->last_load);
    if (read_ok || (!p->last_load.flash_error && p->last_load.stored_crc_ok)) {
        return true;
    }
    fill_defaults(&p->store.platform, out);
    return false;
}

bool settings_platform_store_save(struct settings_platform_store *p, const struct settings *s, bool stamp_version,
                                  bool write_backup)
{
    struct settings image = *s;   /* the store seals its argument */
    refresh_platform(p);
    const bool saved_flag = p->store.write_backup;
    p->store.write_backup = saved_flag || write_backup;
    const bool ok = settings_store_save(&p->store, &image, stamp_version);
    p->store.write_backup = saved_flag;
    return ok;
}

static bool store_save(void *ctx, const struct settings *s)
{
    return settings_platform_store_save(ctx, s, false, false);
}

static bool store_save_backup(void *ctx, const struct settings *s)
{
    return settings_platform_store_save(ctx, s, false, true);
}

bool settings_platform_store_save_common(struct settings_platform_store *p, const struct settings *s)
{
    refresh_platform(p);
    return settings_store_save_common(&p->store, s);
}

bool settings_platform_store_switch_profile(struct settings_platform_store *p, struct settings *live, uint8_t profile)
{
    struct settings_load_report report;
    refresh_platform(p);
    return settings_store_switch_profile(&p->store, live, profile, &report);
}

bool settings_platform_store_set_profile_name(struct settings_platform_store *p, size_t index, const char *name)
{
    refresh_platform(p);
    return settings_store_set_profile_name(&p->store, index, name);
}

bool settings_platform_store_write_device_type(struct settings_platform_store *p, struct settings *live,
                                               enum settings_device_role role)
{
    refresh_platform(p);
    return settings_store_write_device_type(&p->store, live, role);
}

bool settings_platform_store_write_product_id(struct settings_platform_store *p, struct settings *live, uint32_t product_id)
{
    refresh_platform(p);
    return settings_store_write_product_id(&p->store, live, product_id);
}

bool settings_platform_store_clear_message_log(struct settings_platform_store *p)
{
    refresh_platform(p);
    return settings_store_clear_message_log(&p->store);
}

void settings_platform_store_read_profile_table(struct settings_platform_store *p, uint8_t *dst, size_t len)
{
    if (len > SETTINGS_PROFILE_TABLE_SIZE) {
        len = SETTINGS_PROFILE_TABLE_SIZE;
    }
    spi_flash_read(p->flash, SETTINGS_FLASH_PROFILE_TABLE, dst, len);
}

uint8_t settings_platform_store_stored_profile(struct settings_platform_store *p, bool *valid)
{
    uint8_t raw[SETTINGS_PROFILE_TABLE_SIZE];
    bool seen = false;

    settings_platform_store_read_profile_table(p, raw, sizeof raw);
    for (unsigned i = 0; i < SETTINGS_PROFILE_MAX; ++i) {
        const uint16_t marker = (uint16_t)(raw[i * SETTINGS_PROFILE_ENTRY_SIZE] | raw[i * SETTINGS_PROFILE_ENTRY_SIZE + 1] << 8);

        seen = seen || marker == SETTINGS_PROFILE_PRESENT || marker == SETTINGS_PROFILE_SELECTED;
        if (marker == SETTINGS_PROFILE_SELECTED) {
            *valid = true;
            return (uint8_t)(i + 1);
        }
    }
    *valid = seen;
    return 0;
}

/* Defaults for the unit type to the active profile, then every stored profile and the saved DDNS accounts erased. */
static void store_factory_reset(void *ctx, uint8_t device_type, uint8_t program_mode)
{
    struct settings_platform_store *p = ctx;
    struct settings image;
    refresh_platform(p);
    memset(&image, 0, sizeof image);
    const enum settings_unit unit = device_type == SETTINGS_PLATFORM_DEVICE_TYPE_PANEL ? SETTINGS_UNIT_PANEL : SETTINGS_UNIT_RADIO;
    if (settings_store_factory_reset(&p->store, &image, unit, program_mode)) {
        (void)firmware_update_erase_profiles(p->flash);
        (void)ddns_slots_erase(&p->store.flash);
    }
}

/* Defaults only: the defaults replace the live image and go to the active profile; no stored profile is erased. */
static bool store_defaults_to_live(void *ctx, struct settings *live, uint8_t device_type, uint8_t program_mode)
{
    struct settings_platform_store *p = ctx;
    refresh_platform(p);
    const enum settings_unit unit = device_type == SETTINGS_PLATFORM_DEVICE_TYPE_PANEL ? SETTINGS_UNIT_PANEL : SETTINGS_UNIT_RADIO;
    return settings_store_factory_reset(&p->store, live, unit, program_mode);
}

static bool store_select_profile(void *ctx, struct settings *live, uint8_t profile)
{
    return settings_platform_store_switch_profile(ctx, live, profile);
}

void settings_platform_store_init(struct settings_platform_store *p, struct spi_flash *flash, void *sample_ctx,
                                  void (*sample_platform)(void *ctx, struct settings_platform *out))
{
    struct settings_flash_hal hal;
    struct settings_platform platform;
    memset(p, 0, sizeof *p);
    memset(&platform, 0, sizeof platform);
    p->flash = flash;
    p->sample_ctx = sample_ctx;
    p->sample_platform = sample_platform;
    settings_spi_flash_hal(&hal, flash);
    settings_store_init(&p->store, &hal, &platform);
}

void settings_platform_store_fill(struct platform_store_hal *hal, struct settings_platform_store *p)
{
    hal->ctx = p;
    hal->settings_load = store_load;
    hal->settings_save = store_save;
    hal->settings_save_backup = store_save_backup;
    hal->factory_reset = store_factory_reset;
    hal->defaults_to_live = store_defaults_to_live;
    hal->select_profile = store_select_profile;
}
