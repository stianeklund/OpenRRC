/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RRC_SYSTEM_FIRMWARE_UPDATE_H
#define RRC_SYSTEM_FIRMWARE_UPDATE_H
#include <stdbool.h>
#include <stdint.h>
#include "../io/spi_flash.h"

enum firmware_update_action { FW_UPDATE_NONE = 0, FW_UPDATE_APPLICATION = 1, FW_UPDATE_BOOTLOADER = 2 };
struct firmware_update {
    uint8_t countdown;
    enum firmware_update_action action;
};
struct firmware_update_hal {
    void *ctx;
    void (*reset_after)(void *, unsigned delay, unsigned reason);
    void (*replace_bootloader)(void *);
};
/* Called by a validated upload: application -> action 1, countdown 4; bootloader -> action 2,
 * countdown 3. The countdown is decremented by the 1 s slot. */
void firmware_update_arm(struct firmware_update *state, bool bootloader);
void firmware_update_tick(struct firmware_update *state, const struct firmware_update_hal *hal);
bool firmware_update_erase_staging(struct spi_flash *flash);
bool firmware_update_erase_profiles(struct spi_flash *flash);
/* Patch the first eight little-endian vectors for the LPC ROM checksum. */
void firmware_update_patch_vectors(uint8_t block[32]);
#endif
