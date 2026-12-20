/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Adapter from the serial flash command layer (io/spi_flash) to the settings store's flash interface.
 * Every wait is bounded (spi_flash_wait_ready); writes are verified by reading them back, which v2.95
 * does not do. */
#ifndef RRC_SETTINGS_SETTINGS_SPI_FLASH_H
#define RRC_SETTINGS_SETTINGS_SPI_FLASH_H

#include "io/spi_flash.h"
#include "settings/settings_store.h"

enum {
    /* Highest byte the settings map uses is the end of the import staging area, 0x180000 + 0x80000 (hid_cmd.h). */
    SETTINGS_SPI_FLASH_LIMIT = 0x200000
};

/* `flash` must outlive the HAL; it is the HAL context. */
void settings_spi_flash_hal(struct settings_flash_hal *hal, struct spi_flash *flash);

#endif
