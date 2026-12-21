/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_services.h"

#include <stddef.h>

#include "app/app_main.h"
#include "io/cw_pot.h"
#include "port/lpc2387/port_gpio.h"
#include "port/lpc2387/port_store.h"
#include "settings/settings_platform_store.h"
#include "port/lpc2387/port_console.h"
#include "port/lpc2387/port_hid.h"
#include "port/lpc2387/port_lwip.h"
#include "port/lpc2387/port_net.h"
#include "port/lpc2387/port_staging.h"
#include "port/lpc2387/port_tcp_services.h"
#include "port/lpc2387/port_usb.h"

static bool dns_server_configured(const struct app *a)
{
    struct platform_net_lease lease;
    uint8_t server[4];

    if (a->hw->net.lease != NULL && a->hw->net.lease(a->hw->net.ctx, &lease))
        return (lease.dns[0] | lease.dns[1] | lease.dns[2] | lease.dns[3]) != 0;
    settings_get_ipv4(&a->settings, SETTING_DNSSERVER, server);
    return (server[0] | server[1] | server[2] | server[3]) != 0;
}

/* The DNS self-check of the SIP contact name runs on the minute tick; the app raises MINUTE right after every link-up edge as well. */
static void port_dns_status_poll(const struct app *app)
{
    port_lwip_dns_status_poll(dns_server_configured(app), settings_get_string(&app->settings, SETTING_SIP_CONTACT));
}

/* Wired: DNS (the resolver tick), MINUTE (the DNS status), USB_INIT, USB_SOF (the CDC 1 ms retry), USB_100MS (the USB 100 ms disconnect timer and the HID command timeouts), USB_POLL (the HID command processor), CONSOLE (10 ms key poll), SIP_AUDIO_NOTICE,
 * NET_100MS, FLASH_UPDATE (the upload countdown) and NET_1S (wired link poll), plus the TCP users: LINK_UP (telnet listener, DynDNS load),
 * TELNET_10MS, DYNDNS (DynDNS state machine) and the web server timeouts in NET_100MS (port_tcp_services.c).
 * Every other enum app_service is accepted and ignored. */
static void services_run(void *ctx, enum app_service service)
{
    switch (service) {
    case APP_SERVICE_DNS:
        port_lwip_set_debug_level(((const struct app *)ctx)->debug_level);
        port_lwip_dns_tick();
        break;
    case APP_SERVICE_MINUTE:
        port_dns_status_poll(ctx);
        break;
    case APP_SERVICE_USB_INIT:
        (void)port_usb_start();
        break;
    case APP_SERVICE_USB_SOF:
        port_usb_tick_1ms();
        break;
    case APP_SERVICE_CONSOLE:
        port_console_poll();
        break;
    case APP_SERVICE_SIP_AUDIO_NOTICE:
        port_console_sip_audio_notice();
        break;
    case APP_SERVICE_NET_100MS:
        port_net_tick_100ms();
        break;
    case APP_SERVICE_LINK_UP:
    case APP_SERVICE_TELNET_10MS:
    case APP_SERVICE_TCP_100MS:
    case APP_SERVICE_WEB_POLL:
    case APP_SERVICE_DYNDNS:
        port_tcp_services_run(service);
        break;
    case APP_SERVICE_NET_1S:
        port_net_tick_1s();
        break;
    case APP_SERVICE_FLASH_UPDATE:
        port_staging_tick_1s();
        break;
    case APP_SERVICE_USB_100MS:
        (void)port_usb_tick_100ms();
        port_hid_tick_100ms();
        break;
    case APP_SERVICE_USB_POLL:
        port_hid_poll();
        break;
    default:
        break;
    }
}

static void services_register_ports(void *ctx) { (void)ctx; }   /* port_usb_setup() already bound the four CDC ports */

/* The CW-pot profile selection at boot: the profile table lives in the settings flash. */
static uint8_t services_stored_profile(void *ctx, bool *valid)
{
    (void)ctx;
    return settings_platform_store_stored_profile(port_store_instance(), valid);
}

static void services_store_profile(void *ctx, uint8_t profile)
{
    struct app *app = ctx;

    (void)settings_platform_store_switch_profile(port_store_instance(), &app->settings, profile);
}

/* The three status LEDs show the candidate profile. */
static void services_profile_leds(void *ctx, uint8_t profile)
{
    const struct app *app = ctx;
    struct cw_pot_pin_write w[CW_POT_LED_PINS];

    cw_pot_led_pin_writes(profile, app->hw_rev, w);
    for (unsigned i = 0; i < CW_POT_LED_PINS; ++i)
        gpio_write(w[i].port, w[i].bit, w[i].level);
}

void port_services_fill(struct platform_services_hal *hal, struct app *app)
{
    hal->ctx = app;
    hal->run = services_run;
    hal->usb_cdc_register_ports = services_register_ports;
    hal->stored_profile = services_stored_profile;
    hal->store_profile = services_store_profile;
    hal->profile_leds = services_profile_leds;
}
