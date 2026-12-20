/* SPDX-License-Identifier: GPL-3.0-or-later */
/* platform_services_hal: the services outside the portable composition. Only the USB ones are wired. */
#ifndef RRC_PORT_SERVICES_H
#define RRC_PORT_SERVICES_H

#include "app/app_main.h"
#include "hal/platform_hal.h"

/* `app` is the context of the services that read the settings (the DNS status check). */
void port_services_fill(struct platform_services_hal *hal, struct app *app);

#endif
