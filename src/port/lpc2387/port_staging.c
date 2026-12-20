/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_staging.h"

#include "app/staging_adapters.h"
#include "system/staging_flash.h"

enum {
    BOOT_MAGIC_ADDRESS = 0x20,     /* internal flash words of the installed bootloader, read only */
    BOOT_VERSION_ADDRESS = 0x24,
    RESET_DELAY_MS = 10,           /* reset delay after the update countdown */
    RESET_REASON_FIRMWARE_UPDATE = 2
};

static struct app *g_app;
static struct fw_staging g_staging;
static struct firmware_update g_update;

static uint8_t hardware_revision(void *ctx) { return ((const struct app *)ctx)->hw_rev; }

void port_staging_bootloader_words(uint32_t *magic, uint32_t *version)
{
    *magic = *(const volatile uint32_t *)BOOT_MAGIC_ADDRESS;
    *version = *(const volatile uint32_t *)BOOT_VERSION_ADDRESS;
}

static void bootloader_words(void *ctx, uint32_t *magic, uint32_t *version)
{
    (void)ctx;
    port_staging_bootloader_words(magic, version);
}

static void kick_watchdog(void *ctx)
{
    const struct app *a = ctx;

    a->hw->system.watchdog_feed(a->hw->system.ctx);
}

static void log_line(void *ctx, uint8_t tag, const char *line) { app_log(ctx, tag, line); }

void port_staging_init(struct app *app)
{
    const struct fw_staging_hal hal = {app, hardware_revision, bootloader_words, kick_watchdog, log_line};

    g_app = app;
    /* allow_bootloader is false: the port never writes the internal bootloader sectors (a deviation). */
    fw_staging_init(&g_staging, &app->flash, &g_update, &hal, false);
}

void port_staging_fill_http(struct http_hal *hal) { fw_staging_fill_http(&g_staging, hal); }

void port_staging_fill_hid(struct hid_cmd_hal *hal) { fw_staging_fill_hid(&g_staging, hal); }

static void reset_after(void *ctx, unsigned delay_ms, unsigned reason)
{
    struct app *a = ctx;

    app_log(a, LOG_TAG(LOG_FLASH, LOG_INFO), "firmware staged, restarting");
    a->hw->system.reset_after(a->hw->system.ctx, delay_ms, (uint8_t)reason);
}

/* The bootloader action never arms on this port (see port_staging_init); the hook only keeps the tick total. */
static void replace_bootloader(void *ctx) { (void)ctx; }

void port_staging_tick_1s(void)
{
    const struct firmware_update_hal hal = {g_app, reset_after, replace_bootloader};

    if (g_app != NULL)
        firmware_update_tick(&g_update, &hal);
}
