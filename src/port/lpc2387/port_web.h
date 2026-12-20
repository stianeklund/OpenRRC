/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Platform services of the web server on the LPC2387 port: where the pages get the settings, the
 * status values and the system information, and how a save, restart, SIP toggle, profile or identity change reaches the unit.
 * Setup row captions, dropdown option lists and replacement assets are wired from web_text/web_assets (.rodata); Wi-Fi scan
 * stays NULL (wired MkII hardware has no Wi-Fi module), and DynDNS/profiles are NULL when their source in `port_web_ctx` is. */
#ifndef RRC_PORT_WEB_H
#define RRC_PORT_WEB_H

#include "app/app_main.h"
#include "net/dyndns.h"
#include "web/http_server.h"
#include "net/stun.h"
#include "web/web_forms.h"
#include "web/web_server.h"
#include "settings/settings_platform_store.h"

/* What the providers read. `app` is required; `dyndns` and `store` may be NULL. The strings of the status page are built in `nat_name`
 * and `profile_name` (the server copies them when the provider returns). Must outlive the web server. */
struct port_web_ctx {
    struct app *app;
    const struct dyndns *dyndns;
    struct settings_platform_store *store;
    struct web_profile_ops profile_ops;
    char extern_ip[STUN_HOST_MAX + 1];
    char nat_name[STUN_NAT_NAME_MAX];
    char profile_name[SETTINGS_PROFILE_NAME_SIZE + 1];
    char dns_text[64];
    /* DNS status line of the resolver; NULL shows an empty row. */
    size_t (*dns_status_text)(bool server_configured, const char *contact, char *out, size_t cap);
};

/* After app_boot(): the hardware revision and the Mini variant are read there. `env->ctx` is `ctx`. */
void port_web_env_fill(struct web_env *env, struct port_web_ctx *ctx);

/* The system numbers of the Info page, the console's root key v and the boot banner (system report), read from the unit. Leaves
 * the network fields zero: the banner runs before the Ethernet interface exists. */
void port_web_system_info(const struct app *a, struct system_info_data *out);

#endif
