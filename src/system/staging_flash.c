/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "system/staging_flash.h"

static void log_line(const struct fw_staging *st, const char *line)
{
    if (st->hal.log != NULL)
        st->hal.log(st->hal.ctx, LOG_TAG(LOG_FLASH, LOG_INFO), line);
}

static void kick(const struct fw_staging *st)
{
    if (st->hal.kick_watchdog != NULL)
        st->hal.kick_watchdog(st->hal.ctx);
}

static void wait_chip(struct fw_staging *st)
{
    if (!spi_flash_wait_ready(st->flash)) {
        st->failed = true;
        log_line(st, "staging: serial flash timed out\n");
    }
}

void fw_staging_init(struct fw_staging *st, struct spi_flash *flash, struct firmware_update *update,
                     const struct fw_staging_hal *hal, bool allow_bootloader)
{
    st->hal = *hal;
    st->flash = flash;
    st->update = update;
    st->allow_bootloader = allow_bootloader;
    st->failed = false;
    st->written = 0;
}

void fw_staging_begin(struct fw_staging *st)
{
    st->failed = false;
    st->written = 0;
    spi_flash_write_status(st->flash, SPI_FLASH_PROTECT_NONE);
    for (uint32_t block = 0; block < FW_STAGING_BLOCKS; ++block) {
        spi_flash_erase_block64(st->flash, FW_IMAGE_STAGING_BASE + block * FW_STAGING_BLOCK_SIZE);
        kick(st);
        wait_chip(st);
    }
}

void fw_staging_write(struct fw_staging *st, uint32_t offset, const uint8_t *data, size_t len)
{
    if (offset > FW_IMAGE_STAGING_SIZE || len > FW_IMAGE_STAGING_SIZE - offset) {
        st->failed = true;   /* the callers stop at the window size; never program past it into the next flash area */
        return;
    }
    for (size_t i = 0; i < len && !st->failed; ++i) {
        spi_flash_program_byte(st->flash, FW_IMAGE_STAGING_BASE + offset + (uint32_t)i, data[i]);
        wait_chip(st);
        if (++st->written % FW_STAGING_KICK_BYTES == 0)
            kick(st);
    }
}

void fw_staging_end(struct fw_staging *st)
{
    spi_flash_write_disable(st->flash);
    spi_flash_write_status(st->flash, SPI_FLASH_PROTECT_ALL);
}

void fw_staging_read(struct fw_staging *st, uint32_t offset, uint8_t *dst, size_t len)
{
    spi_flash_read(st->flash, FW_IMAGE_STAGING_BASE + offset, dst, len);
}

void fw_staging_reject(struct fw_staging *st)
{
    (void)firmware_update_erase_staging(st->flash);
}

bool fw_staging_accept(struct fw_staging *st, bool bootloader)
{
    if (bootloader && !st->allow_bootloader) {
        log_line(st, "staging: bootloader updates are not supported\n");
        return false;
    }
    firmware_update_arm(st->update, bootloader);
    return true;
}

static void read_for_validator(void *ctx, uint32_t offset, uint8_t *dst, size_t len)
{
    fw_staging_read(ctx, offset, dst, len);
}

static void kick_for_validator(void *ctx) { kick(ctx); }

void fw_staging_image_env(struct fw_staging *st, struct fw_image_env *env)
{
    env->ctx = st;
    env->read_staging = read_for_validator;
    env->kick_watchdog = kick_for_validator;
    env->hardware_revision = st->hal.hardware_revision(st->hal.ctx);
    st->hal.bootloader_words(st->hal.ctx, &env->boot_magic_word, &env->boot_version_word);
}

bool fw_staging_validate(struct fw_staging *st, uint32_t received_len, bool bootloader)
{
    struct fw_image_env env;

    if (st->failed)
        return false;
    fw_staging_image_env(st, &env);
    if (fw_image_validate(&env, received_len, bootloader).verdict != FW_IMAGE_OK)
        return false;
    return fw_staging_accept(st, bootloader);
}
