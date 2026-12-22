/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_tcp_services.h"

#include <string.h>

#include "net/dns_client.h"
#include "net/dyndns.h"
#include "net/tcp_router.h"
#include "net/telnet.h"
#include "web/web_server.h"
#include "port/lpc2387/port_console.h"
#include "port/lpc2387/port_lwip.h"
#include "port/lpc2387/port_lwip_tcp.h"
#include "port/lpc2387/port_staging.h"
#include "port/lpc2387/port_store.h"
#include "port/lpc2387/port_web.h"
#include "util/fmt.h"
#include "util/ipv4.h"

static struct app *g_app;
static const struct platform_net_hal *g_net;
static struct tcp_router g_router;
static struct telnet_session g_telnet;
static struct dyndns g_dyndns __attribute__((section(".ethram_free"), aligned(4))); /* Ethernet RAM, initialized on first link-up */
static struct port_web_ctx g_web_ctx;
static struct web_server g_web __attribute__((section(".usbram"), aligned(4)));   /* USB RAM, see rrc_lpc2387.ld */
static bool g_started;
static bool g_dyndns_ready;
static bool g_telnet_listening;
static bool g_web_ready;
static bool g_web_listening;

/* RAM budget: the web server state sits in USB RAM, and the
 * snapshot slot plus DynDNS client live in the unused words of Ethernet RAM (rrc_lpc2387.ld, 3984 bytes free between
 * the RX buffers and the descriptors). CPU access to Ethernet RAM is assumed to need the EMAC clock, so both objects are
 * initialized only on the first link-up (after eth_start sets PCONP bit 30). */
static struct web_snapshot g_web_snapshot __attribute__((section(".ethram_free"), aligned(4)));
_Static_assert(sizeof g_web_snapshot + sizeof g_dyndns <= 3984, "snapshot + dyndns do not fit the free Ethernet RAM");
_Static_assert(sizeof(struct web_server) <= 6 * 1024, "web server state exceeds its share of USB RAM");

/* ---- telnet: console redirection ---- */

static int telnet_key(void *ctx)
{
    (void)ctx;
    return telnet_console_getchar(&g_telnet);
}

static void telnet_text(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    for (size_t i = 0; i < len; ++i)
        (void)telnet_putchar(&g_telnet, data[i]);
}

static size_t telnet_room(void *ctx)
{
    (void)ctx;
    return telnet_tx_room(&g_telnet);
}

static void telnet_console_on(void *ctx)
{
    (void)ctx;
    port_console_redirect(telnet_key, telnet_text, telnet_room, NULL);
}

static void telnet_console_off(void *ctx)
{
    (void)ctx;
    port_console_redirect(NULL, NULL, NULL, NULL);
}

static void telnet_print(void *ctx, const char *text)
{
    (void)ctx;
    port_console_print_serial(text);
}

/* false while lwIP runs a TCP callback: the network cannot move, so waiting for room is no use. */
static bool telnet_yield(void *ctx)
{
    (void)ctx;
    if (port_lwip_tcp_busy())
        return false;
    if (g_app->hw->net.poll != NULL)
        g_app->hw->net.poll(g_app->hw->net.ctx);
    if (g_app->hw->system.watchdog_feed != NULL)
        g_app->hw->system.watchdog_feed(g_app->hw->system.ctx);
    if (g_app->hw->system.idle != NULL)
        g_app->hw->system.idle(g_app->hw->system.ctx);
    return true;
}

/* ---- dyndns: the platform resolver, the settings and the console ---- */

static void dyndns_dns_submit(void *ctx, const char *host)
{
    (void)ctx;
    g_net->dns_request(g_net->ctx, host);
}

static bool dyndns_dns_idle(void *ctx)
{
    (void)ctx;
    return g_net->dns_idle != NULL ? g_net->dns_idle(g_net->ctx) : true;
}

/* A dotted quad needs no query. */
static bool dyndns_dns_lookup(void *ctx, const char *host, uint8_t ip[4])
{
    (void)ctx;
    if (ipv4_parse(host, ip))
        return true;
    if (g_net->dns_lookup != NULL)
        return g_net->dns_lookup(g_net->ctx, host, ip);
    return g_net->dns_result(g_net->ctx, ip);
}

static bool dyndns_control_panel(void *ctx)
{
    (void)ctx;
    return settings_is_control_panel(&g_app->settings);
}

static void copy_text(char *out, size_t cap, const char *text)
{
    strncpy(out, text, cap - 1);
    out[cap - 1] = '\0';
}

static void copy_setting(char *out, size_t cap, enum settings_id id) { copy_text(out, cap, settings_get_string(&g_app->settings, id)); }

/* Names as the setup editor labels them (own host, IP check host, provider, user, password).
 * hostSelect 1 = manual host name (the key names are not confirmed). */
static void dyndns_settings(void *ctx, struct dyndns_config *cfg)
{
    char ddns_name[SETTINGS_DDNS_NAME_MAX + 1];

    (void)ctx;
    memset(cfg, 0, sizeof *cfg);
    copy_setting(cfg->hostname, sizeof cfg->hostname, SETTING_HOST_NAME_OWN);
    settings_get_ddns_name(&g_app->settings, SETTINGS_DDNS_CHECK, ddns_name);
    copy_text(cfg->ip_check_host, sizeof cfg->ip_check_host, ddns_name);
    settings_get_ddns_name(&g_app->settings, SETTINGS_DDNS_SERVER, ddns_name);
    copy_text(cfg->dyndns_update_host, sizeof cfg->dyndns_update_host, ddns_name);
    copy_setting(cfg->username, sizeof cfg->username, SETTING_USERNAME);
    copy_setting(cfg->password, sizeof cfg->password, SETTING_PASSWD);
    cfg->check_interval_minutes = (uint16_t)settings_get_number(&g_app->settings, SETTING_CHECK_INTERVAL);
    cfg->manual_host = settings_get_number(&g_app->settings, SETTING_HOST_SELECT) == 1;
}

static uint8_t dyndns_debug_level(void *ctx)
{
    (void)ctx;
    return g_app->debug_level;
}

static void dyndns_print(void *ctx, const char *text)
{
    (void)ctx;
    if (g_app->hw->system.print != NULL)
        g_app->hw->system.print(g_app->hw->system.ctx, text);
}

static void dyndns_on_external_ip(void *ctx, const char *ip_text)
{
    (void)ctx;
    settings_store_extern_host_truncated(&g_app->settings, ip_text);
}

/* ---- web server ---- */

static void web_log(void *ctx, uint8_t tag, const char *line)
{
    (void)ctx;
    app_log(g_app, tag, line);
}

static void web_suspend_call(void *app) { app_suspend_call(app); }
static void web_resume_call(void *app) { app_resume_call(app); }

static struct http_conn *web_accept(void *ctx, int pcb)
{
    return web_server_accept(ctx, pcb);
}

/* Built at the first link-up, not at start: the environment copies the hardware revision and the Mini variant, which app_boot()
 * reads. The router ignores the web table until it is attached. */
static bool web_build(void)
{
    struct http_hal hal;
    struct web_env env;
    struct tcp_router_web route;

    memset(&hal, 0, sizeof hal);
    tcp_router_fill_http_hal(&g_router, &hal);
    hal.log = web_log;
    hal.debug_level = dyndns_debug_level;
    port_staging_fill_http(&hal);
    hal.suspend_call = web_suspend_call;
    hal.resume_call = web_resume_call;
    hal.suspend_ctx = g_app;
    g_web_ctx.app = g_app;
    g_web_ctx.dns_status_text = port_lwip_dns_status_text;
    g_web_ctx.dyndns = &g_dyndns;
    g_web_ctx.store = port_store_instance();
    port_web_env_fill(&env, &g_web_ctx);
    env.snapshot_storage = &g_web_snapshot;
    env.snapshot_count = 1;
    if (!web_server_init(&g_web, &hal, &env))
        return false;
    route.http = &g_web.http;
    route.accept = web_accept;
    route.ctx = &g_web;
    tcp_router_attach_web(&g_router, &route);
    return true;
}

/* Port 0 keeps the web interface off. */
static void web_start(void)
{
    const uint16_t port = (uint16_t)settings_get_number(&g_app->settings, SETTING_HTTP_PORT);

    if (g_web_listening || port == 0)
        return;
    if (!g_web_ready)
        g_web_ready = web_build();
    if (g_web_ready) {
        g_web_listening = tcp_router_listen_web(&g_router, port);
        if (g_web_listening) {
            char msg[40];
            (void)fmt_snprintf(msg, sizeof msg, "http: listening on port %d", (int)port);
            app_log(g_app, LOG_TAG(LOG_WEB, LOG_INFO), msg);
        }
    }
}

/* ---- start and services ---- */

static void dyndns_start(void)
{
    struct tcp_client_hal client_hal;
    const struct dyndns_hal dyndns_hal = { NULL, dyndns_dns_submit, dyndns_dns_idle, dyndns_dns_lookup, dyndns_control_panel,
                                           dyndns_settings, dyndns_debug_level, dyndns_print, dyndns_on_external_ip };

    if (g_dyndns_ready)
        return;
    memset(&client_hal, 0, sizeof client_hal);
    tcp_router_fill_client_hal(&g_router, &client_hal);
    client_hal.debug_level = dyndns_debug_level;
    client_hal.print = dyndns_print;
    dyndns_init(&g_dyndns, &dyndns_hal, &client_hal);
    tcp_router_attach_client(&g_router, &g_dyndns.tcp);
    g_dyndns_ready = true;
}

void port_tcp_services_start(struct app *app, const struct platform_net_hal *net)
{
    struct telnet_hal telnet_hal;

    g_app = app;
    g_net = net;
    tcp_router_init(&g_router, net, &g_telnet, NULL, NULL);
    memset(&telnet_hal, 0, sizeof telnet_hal);
    tcp_router_fill_telnet_hal(&g_router, &telnet_hal);
    telnet_hal.debug_level = dyndns_debug_level;
    telnet_hal.print = telnet_print;
    telnet_hal.console_attach = telnet_console_on;
    telnet_hal.console_detach = telnet_console_off;
    telnet_hal.yield = telnet_yield;
    telnet_init(&g_telnet, &telnet_hal, settings_get_string(&app->settings, SETTING_WEBPWD1));
    g_started = true;
}

/* Telnet asks for the primary web password. With an empty one it asks for none. Telnet port 0 keeps the listener
 * closed. */
static void telnet_start(void)
{
    const uint16_t port = (uint16_t)settings_get_number(&g_app->settings, SETTING_TELNET_PORT);

    g_telnet.configured_password = settings_get_string(&g_app->settings, SETTING_WEBPWD1);
    if (g_telnet_listening || port == 0)
        return;
    g_telnet_listening = telnet_listen(&g_telnet, port);
}

void port_tcp_services_run(enum app_service service)
{
    if (!g_started)
        return;
    switch (service) {
    case APP_SERVICE_LINK_UP:
        dyndns_start();
        telnet_start();
        web_start();
        break;
    case APP_SERVICE_TELNET_10MS:
        telnet_periodic_10ms(&g_telnet);
        break;
    case APP_SERVICE_WEB_POLL:
        if (g_web_ready)
            web_server_poll(&g_web);
        break;
    case APP_SERVICE_TCP_100MS:
        tcp_router_tick_100ms(&g_router);
        break;
    case APP_SERVICE_DYNDNS:
        if (g_dyndns_ready)
            dyndns_tick(&g_dyndns);
        break;
    default:
        break;
    }
}
