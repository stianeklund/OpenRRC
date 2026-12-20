/* SPDX-License-Identifier: GPL-3.0-or-later */
/* platform_store_hal over the settings store and the serial flash: the "store" interface of the application
 * (hal/platform_hal.h) with the boot, save and factory-reset flows.
 * Board inputs the store consults (hardware revision, K3/0 Mini pin, device-select strap) are sampled through a
 * callback at the start of every operation, because they are not known when the HAL is wired. */
#ifndef RRC_SETTINGS_SETTINGS_PLATFORM_STORE_H
#define RRC_SETTINGS_SETTINGS_PLATFORM_STORE_H

#include "hal/platform_hal.h"
#include "io/spi_flash.h"
#include "settings/settings_store.h"

enum {
    /* "Program mode" argument of the defaults routine on the factory-reset path. */
    SETTINGS_PLATFORM_DEFAULT_PROGRAM_MODE = 4,
    SETTINGS_PLATFORM_DEVICE_TYPE_PANEL = 1   /* first argument of factory_reset: 1 = control panel, 0 = radio */
};

struct settings_platform_store {
    struct settings_store store;
    struct spi_flash *flash;
    void *sample_ctx;
    void (*sample_platform)(void *ctx, struct settings_platform *out);
    struct settings_load_report last_load;   /* report of the most recent settings_load */
};

void settings_platform_store_init(struct settings_platform_store *p, struct spi_flash *flash, void *sample_ctx,
                                  void (*sample_platform)(void *ctx, struct settings_platform *out));

/* Fills settings_load, settings_save and factory_reset; ctx = `p`. */
void settings_platform_store_fill(struct platform_store_hal *hal, struct settings_platform_store *p);

/* Save of the USB settings write (with the version stamp): `write_backup` also writes the backup record (the identity-changed flag). */
bool settings_platform_store_save(struct settings_platform_store *p, const struct settings *s, bool stamp_version,
                                  bool write_backup);
/* Common-record checkpoint during settings migration. */
bool settings_platform_store_save_common(struct settings_platform_store *p, const struct settings *s);

/* Makes `profile` (0..5) the selected one and loads it into `live`. False on a flash error. */
bool settings_platform_store_switch_profile(struct settings_platform_store *p, struct settings *live, uint8_t profile);

/* Web profile page and query actions: same flows as settings_store.h, with the board inputs refreshed first. */
bool settings_platform_store_set_profile_name(struct settings_platform_store *p, size_t index, const char *name);
bool settings_platform_store_write_device_type(struct settings_platform_store *p, struct settings *live,
                                               enum settings_device_role role);
bool settings_platform_store_write_product_id(struct settings_platform_store *p, struct settings *live, uint32_t product_id);
bool settings_platform_store_clear_message_log(struct settings_platform_store *p);

/* The selected profile 1..5 (0 = none selected). `*valid` tells whether the table holds any profile entry. */
uint8_t settings_platform_store_stored_profile(struct settings_platform_store *p, bool *valid);

/* The raw profile table (flash 0x101000, five 28-byte entries); at most SETTINGS_PROFILE_TABLE_SIZE bytes. */
void settings_platform_store_read_profile_table(struct settings_platform_store *p, uint8_t *dst, size_t len);

#endif
