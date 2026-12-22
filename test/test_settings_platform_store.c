/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for settings_spi_flash and settings_platform_store: the settings store over a modelled 25-series flash, the way the port wires it.
 * The model refuses writes while the block protection is set, like the chip. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "io/spi_flash.h"
#include "settings/settings.h"
#include "settings/settings_platform_store.h"
#include "settings/settings_spi_flash.h"
#include "fake_flash_chip.h"
#include "test.h"

enum { IP_LAST_OCTET = 0x00e + 3 };

static struct spi_flash flash;
static struct settings_platform_store store;
static struct platform_store_hal hal;
static struct settings_platform board;
static unsigned samples;

static void sample(void *ctx, struct settings_platform *out)
{
    (void)ctx;
    ++samples;
    *out = board;
}

static void setup(bool strap_high)
{
    chip_reset();
    board = (struct settings_platform){7, false, strap_high};
    samples = 0;
    spi_flash_construct(&flash, &chip_hal);
    settings_platform_store_init(&store, &flash, NULL, sample);
    settings_platform_store_fill(&hal, &store);
}

static void test_blank_flash_boots_like_the_firmware(void)
{
    setup(false);
    struct settings s;
    memset(&s, 0x5a, sizeof s);
    CHECK(hal.settings_load(hal.ctx, &s));      /* the boot flow initialises a blank unit (migration of a blank image) */
    CHECK_EQ_INT(13002, settings_get_number(&s, SETTING_CMD_PORT));
    CHECK(chip.mem[0] != 0xff);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
    CHECK(samples > 0);
}

static void put_marker(unsigned entry, uint16_t marker)
{
    chip.mem[0x101000 + entry * SETTINGS_PROFILE_ENTRY_SIZE] = (uint8_t)marker;
    chip.mem[0x101000 + entry * SETTINGS_PROFILE_ENTRY_SIZE + 1] = (uint8_t)(marker >> 8);
}

static void test_stored_profile_reads_the_profile_table(void)
{
    bool valid = true;

    setup(false);
    CHECK_EQ_INT(0, settings_platform_store_stored_profile(&store, &valid));   /* erased table: no entries */
    CHECK(!valid);
    put_marker(1, SETTINGS_PROFILE_PRESENT);
    CHECK_EQ_INT(0, settings_platform_store_stored_profile(&store, &valid));
    CHECK(valid);
    put_marker(3, SETTINGS_PROFILE_SELECTED);
    CHECK_EQ_INT(4, settings_platform_store_stored_profile(&store, &valid));
    CHECK(valid);
}

static void test_factory_reset_save_and_load_round_trip(void)
{
    setup(false);
    memset(&chip.mem[0x101000], 0x00, 0x1000);   /* stale profile table and profiles */
    memset(&chip.mem[0x103000], 0x00, 0x1000);
    memset(&chip.mem[0x160000], 0x00, 0x1000);
    memset(&chip.mem[0x16a000], 0x11, 0x1000);   /* just outside the erased range */
    memset(&chip.mem[0x118000], 0x11, 0x1000);   /* the OpenRRC options stay */
    memset(&chip.mem[0x119000], 0x11, 0x2000);   /* saved DDNS accounts: they hold passwords */
    hal.factory_reset(hal.ctx, SETTINGS_PLATFORM_DEVICE_TYPE_PANEL, SETTINGS_PLATFORM_DEFAULT_PROGRAM_MODE);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
    CHECK_EQ_INT(0xff, chip.mem[0x101000]);
    CHECK_EQ_INT(0xff, chip.mem[0x103fff]);
    CHECK_EQ_INT(0xff, chip.mem[0x160000]);
    CHECK_EQ_INT(0x11, chip.mem[0x16a000]);
    CHECK_EQ_INT(0x11, chip.mem[0x118000]);
    CHECK_EQ_INT(0xff, chip.mem[0x119000]);
    CHECK_EQ_INT(0xff, chip.mem[0x11a000]);
    CHECK(chip.mem[0] != 0xff);                  /* profile 0 written */

    struct settings s;
    CHECK(hal.settings_load(hal.ctx, &s));
    CHECK_EQ_INT(227, s.raw[IP_LAST_OCTET]);
    CHECK(settings_set_string(&s, SETTING_WEBUSR1, "operator"));
    settings_seal(&s, false);
    CHECK(hal.settings_save(hal.ctx, &s));
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);

    struct settings again;
    memset(&again, 0, sizeof again);
    CHECK(hal.settings_load(hal.ctx, &again));
    CHECK_EQ_STR("operator", settings_get_string(&again, SETTING_WEBUSR1));
}

static void test_corrupt_record_gives_ram_defaults_without_a_write(void)
{
    setup(false);
    hal.factory_reset(hal.ctx, SETTINGS_PLATFORM_DEVICE_TYPE_PANEL, SETTINGS_PLATFORM_DEFAULT_PROGRAM_MODE);
    struct settings s;
    CHECK(hal.settings_load(hal.ctx, &s));

    chip.mem[0x20] ^= 0xff;                      /* damage the primary record only */
    uint8_t before[SETTINGS_IMAGE_SIZE];
    memcpy(before, chip.mem, sizeof before);
    CHECK(!hal.settings_load(hal.ctx, &s));      /* a damaged primary record is refused, not repaired */
    CHECK_EQ_INT(0, memcmp(before, chip.mem, sizeof before));   /* and the glue adds no write of its own */
    CHECK_EQ_INT(227, s.raw[IP_LAST_OCTET]);     /* the caller gets RAM defaults for the unit type */
}

static void test_adapter_bounds_and_verification(void)
{
    setup(false);
    struct settings_flash_hal fl;
    settings_spi_flash_hal(&fl, &flash);
    uint8_t data[4] = {1, 2, 3, 4};
    uint8_t back[4] = {0};

    CHECK(!fl.program(fl.ctx, 0x1000, data, sizeof data));     /* protected: the read-back check catches it */
    fl.set_write_protect(fl.ctx, false);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_NONE, chip.status);
    CHECK(fl.erase_sector(fl.ctx, 0x1000));
    CHECK(fl.program(fl.ctx, 0x1000, data, sizeof data));
    CHECK(fl.read(fl.ctx, 0x1000, back, sizeof back));
    CHECK_EQ_INT(0, memcmp(data, back, sizeof data));
    const uint8_t other[4] = {5, 6, 7, 8};
    CHECK(!fl.program(fl.ctx, 0x1000, other, sizeof other));   /* not erased: the AND of old and new differs from `other` */
    fl.set_write_protect(fl.ctx, true);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);

    CHECK(!fl.read(fl.ctx, SETTINGS_SPI_FLASH_LIMIT - 2, back, sizeof back));
    CHECK(!fl.erase_sector(fl.ctx, SETTINGS_SPI_FLASH_LIMIT));
    CHECK(fl.read(fl.ctx, SETTINGS_SPI_FLASH_LIMIT - 4, back, sizeof back));
}

/* Web profile page and query actions: names, identity bytes through the default profile, the message log sector. */
static void test_web_profile_and_identity_actions(void)
{
    struct settings s, loaded;
    struct settings_profile_table table;

    setup(false);
    hal.factory_reset(hal.ctx, SETTINGS_PLATFORM_DEVICE_TYPE_PANEL, SETTINGS_PLATFORM_DEFAULT_PROGRAM_MODE);
    CHECK(hal.settings_load(hal.ctx, &s));
    CHECK(!settings_platform_store_set_profile_name(&store, 0, "first"));   /* profile 1 does not exist yet */
    CHECK(settings_platform_store_switch_profile(&store, &s, 2));          /* creates 1 and 2, selects 2 */
    CHECK(settings_platform_store_set_profile_name(&store, 0, "Contest station with a very long name"));
    CHECK(!settings_platform_store_set_profile_name(&store, 5, "x"));
    CHECK(settings_store_read_profiles(&store.store, &table));
    CHECK_EQ_INT(SETTINGS_PROFILE_PRESENT, table.entry[0].marker);
    CHECK_EQ_INT(SETTINGS_PROFILE_SELECTED, table.entry[1].marker);
    CHECK_EQ_STR("Contest station with a ve", table.entry[0].name);          /* 25 characters kept */

    CHECK(settings_platform_store_write_device_type(&store, &s, SETTINGS_DEVICE_ROLE_RADIO));
    CHECK_EQ_INT(SETTINGS_DEVICE_ROLE_RADIO, s.raw[settings_off_device_type]);
    CHECK_EQ_INT(2, store.store.active_profile);                           /* selection restored */
    CHECK(settings_platform_store_write_product_id(&store, &s, 0x01020304));
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);

    CHECK(settings_platform_store_switch_profile(&store, &loaded, 0));     /* the default profile carries both */
    CHECK_EQ_INT(0, loaded.raw[settings_off_device_type]);
    CHECK_EQ_INT(0x04, loaded.raw[settings_off_product_id]);
    CHECK_EQ_INT(0x01, loaded.raw[settings_off_product_id + 3]);

    memset(&chip.mem[0x100000], 0x00, 0x1000);
    chip.mem[0x101000 - 1] = 0x00;
    CHECK(settings_platform_store_clear_message_log(&store));
    CHECK_EQ_INT(0xff, chip.mem[0x100000]);
    CHECK_EQ_INT(0xff, chip.mem[0x100fff]);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
}

static void test_role_save_preserves_profiles_and_survives_reload(void)
{
    struct settings live, loaded;
    setup(false);
    hal.factory_reset(hal.ctx, SETTINGS_PLATFORM_DEVICE_TYPE_PANEL, SETTINGS_PLATFORM_DEFAULT_PROGRAM_MODE);
    CHECK(hal.settings_load(hal.ctx, &live));
    settings_set_string(&live, SETTING_UNIT_ID, "Default station");
    CHECK(hal.settings_save(hal.ctx, &live));
    CHECK(settings_platform_store_switch_profile(&store, &live, 2));
    settings_set_string(&live, SETTING_UNIT_ID, "Portable station");
    CHECK(hal.settings_save(hal.ctx, &live));

    spi_flash_set_read_only(&flash, true);
    CHECK(!settings_platform_store_write_device_type(&store, &live, SETTINGS_DEVICE_ROLE_RADIO));
    CHECK_EQ_INT(SETTINGS_DEVICE_ROLE_CONTROL, live.raw[settings_off_device_type]);
    spi_flash_set_read_only(&flash, false);
    CHECK(!settings_platform_store_write_device_type(&store, &live, (enum settings_device_role)2));   /* not a role */
    CHECK(settings_platform_store_write_device_type(&store, &live, SETTINGS_DEVICE_ROLE_RADIO));
    CHECK_EQ_INT(2, store.store.active_profile);
    CHECK(hal.settings_load(hal.ctx, &loaded));
    CHECK_EQ_INT(SETTINGS_DEVICE_ROLE_RADIO, loaded.raw[settings_off_device_type]);
    CHECK_EQ_STR("Portable station", settings_get_string(&loaded, SETTING_UNIT_ID));
    CHECK(settings_platform_store_switch_profile(&store, &loaded, 0));
    CHECK_EQ_INT(SETTINGS_DEVICE_ROLE_RADIO, loaded.raw[settings_off_device_type]);
    CHECK_EQ_STR("Default station", settings_get_string(&loaded, SETTING_UNIT_ID));
}

static void test_spi_flash_read_only_blocks_all_mutations(void)
{
    struct spi_flash_hal ro_hal = chip_hal;
    uint8_t buf[4] = {0};

    chip_reset();
    chip.id = SPI_FLASH_ID_SST25VF016B;
    chip.mem[0x1000] = 0x12;
    chip.mem[0x1001] = 0x34;
    chip.mem[0x1002] = 0x56;
    chip.mem[0x1003] = 0x78;
    spi_flash_construct(&flash, &ro_hal);
    CHECK(spi_flash_init(&flash));

    spi_flash_set_read_only(&flash, true);
    spi_flash_write_enable(&flash);
    spi_flash_write_status(&flash, SPI_FLASH_PROTECT_NONE);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);

    spi_flash_program_byte(&flash, 0x1000, 0x00);
    spi_flash_erase_sector(&flash, 0x1000);
    spi_flash_erase_block64(&flash, 0);
    spi_flash_chip_erase(&flash);

    CHECK_EQ_INT(SPI_FLASH_ID_SST25VF016B, spi_flash_read_id(&flash));
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, spi_flash_read_status(&flash));
    CHECK_EQ_INT(0x12, spi_flash_read_byte(&flash, 0x1000));
    spi_flash_read(&flash, 0x1000, buf, sizeof buf);
    CHECK_EQ_INT(0x12, buf[0]);
    CHECK_EQ_INT(0x34, buf[1]);
    CHECK_EQ_INT(0x56, buf[2]);
    CHECK_EQ_INT(0x78, buf[3]);
}

int main(void)
{
    RUN(test_blank_flash_boots_like_the_firmware);
    RUN(test_stored_profile_reads_the_profile_table);
    RUN(test_factory_reset_save_and_load_round_trip);
    RUN(test_corrupt_record_gives_ram_defaults_without_a_write);
    RUN(test_adapter_bounds_and_verification);
    RUN(test_web_profile_and_identity_actions);
    RUN(test_role_save_preserves_profiles_and_survives_reload);
    RUN(test_spi_flash_read_only_blocks_all_mutations);
    return test_report("settings_platform_store");
}
