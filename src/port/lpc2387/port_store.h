/* SPDX-License-Identifier: GPL-3.0-or-later */
/* platform_store_hal on the LPC2387: the settings store over the SPI flash. */
#ifndef RRC_PORT_STORE_H
#define RRC_PORT_STORE_H

#include "hal/platform_hal.h"

/* `app` supplies the serial flash (app->flash), the hardware revision and the Mini-variant pin once boot has read them; it must outlive the HAL. */
struct app;
void port_store_fill(struct platform_store_hal *hal, struct app *app);

/* The store instance behind the HAL, for the USB settings write, profile selection and profile table (port_hid.c). Valid after port_store_fill. */
struct settings_platform_store;
struct settings_platform_store *port_store_instance(void);

#endif
