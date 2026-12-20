/* SPDX-License-Identifier: GPL-3.0-or-later */
/* LPC2387 sector map of the installer. */
#include "test.h"
#include "bootloader/flash_map.h"

static void sectors_tile_user_flash(void)
{
    uint32_t next = 0;
    for (uint32_t s = 0; s < FLASH_MAP_SECTORS; ++s) {
        CHECK_EQ_INT(next, flash_map_sector_start(s));
        next += flash_map_sector_size(s);
    }
    CHECK_EQ_INT(FLASH_MAP_USER_END, next);
    CHECK_EQ_INT(UINT32_MAX, flash_map_sector_start(FLASH_MAP_SECTORS));
    CHECK_EQ_INT(0, flash_map_sector_size(FLASH_MAP_SECTORS));
}

static void lookup(void)
{
    static const struct { uint32_t addr, sector; } cases[] = {
        {0x0000, 0}, {0x2fff, 2}, {0x3000, 3}, {0x7fff, 7}, {0x8000, 8}, {0xffff, 8}, {0x10000, 9},
        {0x77fff, 21}, {0x78000, 22}, {0x7dfff, 27},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        uint32_t s = 99;
        CHECK(flash_map_sector_of(cases[i].addr, &s));
        CHECK_EQ_INT(cases[i].sector, s);
        CHECK(flash_map_sector_start(s) <= cases[i].addr);
        CHECK(cases[i].addr < flash_map_sector_start(s) + flash_map_sector_size(s));
    }
    uint32_t s = 99;
    CHECK(!flash_map_sector_of(0x7e000, &s));
    CHECK(!flash_map_sector_of(0xffffffffu, &s));
    CHECK_EQ_INT(99, s);
}

/* The application's own bootloader writer relies on sectors 0-2 = 0x0000-0x2fff; the map must agree. */
static void agrees_with_the_application(void)
{
    for (uint32_t s = 0; s < 3; ++s) {
        CHECK_EQ_INT(s * 0x1000, flash_map_sector_start(s));
        CHECK_EQ_INT(0x1000, flash_map_sector_size(s));
    }
}

int main(void)
{
    RUN(sectors_tile_user_flash);
    RUN(lookup);
    RUN(agrees_with_the_application);
    return test_report("flash_map");
}
