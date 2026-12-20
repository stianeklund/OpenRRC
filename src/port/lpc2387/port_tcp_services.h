/* SPDX-License-Identifier: GPL-3.0-or-later */
/* TCP users of the LPC2387 port: the Telnet console, the DynDNS client and the router that gives them the platform's TCP,
 * and the web server, which is built and starts listening on the configured HTTP port at the first link-up. */
#ifndef RRC_PORT_TCP_SERVICES_H
#define RRC_PORT_TCP_SERVICES_H

#include "app/app_main.h"
#include "hal/platform_hal.h"

/* After app_init(): installs the router on `net`. The services below are ignored before this call. */
void port_tcp_services_start(struct app *app, const struct platform_net_hal *net);

/* APP_SERVICE_LINK_UP, APP_SERVICE_TELNET_10MS, APP_SERVICE_NET_100MS, APP_SERVICE_DYNDNS; other services are ignored. */
void port_tcp_services_run(enum app_service service);

#endif
