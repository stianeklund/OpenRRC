/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_store.h"

#include "app/app_main.h"
#include "port/lpc2387/port_gpio.h"
#include "settings/settings_platform_store.h"

enum { PIN_PORT_DEVICE_SELECT = 1, PIN_BIT_DEVICE_SELECT = 29 };   /* P1.29, the "HW-device" strap (port_system.c hw_device_strap) */

static struct settings_platform_store g_store;

/* The values are only valid after boot read them (revision, keyer pin), so they are sampled per operation, not at wiring time. */
static void sample_board(void *ctx, struct settings_platform *out)
{
    const struct app *app = ctx;
    out->hw_rev = app->hw_rev;
    out->mini_variant = app->keyer_pin;
    out->unit_select_high = gpio_read(PIN_PORT_DEVICE_SELECT, PIN_BIT_DEVICE_SELECT);
}

/* The store's load and save messages go to the debug output as printed (they carry their own newlines). */
static void store_print(void *ctx, const char *text)
{
    const struct app *app = ctx;
    if (app->hw->system.print != NULL)
        app->hw->system.print(app->hw->system.ctx, text);
}

void port_store_fill(struct platform_store_hal *hal, struct app *app)
{
    settings_platform_store_init(&g_store, &app->flash, app, sample_board);
    g_store.store.print = store_print;
    g_store.store.print_ctx = app;
    settings_platform_store_fill(hal, &g_store);
}

struct settings_platform_store *port_store_instance(void) { return &g_store; }
