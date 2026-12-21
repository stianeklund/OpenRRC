/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_hid.h"

#include <string.h>

#include "port/lpc2387/port_console.h"
#include "port/lpc2387/port_staging.h"
#include "port/lpc2387/port_store.h"
#include "port/lpc2387/port_system.h"
#include "port/lpc2387/port_usb.h"
#include "settings/settings_platform_store.h"
#include "system/firmware_image.h"
#include "util/fmt.h"

enum {
    TERMINAL_WRITE_WAIT_MS = 1000   /* console output waits this long for the host to drain a full terminal ring (v2.95 waits without limit) */
};

static struct hid_cmd g_hid;
static struct app *g_app;
static volatile uint8_t g_in_posted;       /* IN completions counted by the interrupt (written there only) ... */
static uint8_t g_in_handled;               /* ... and consumed by the main loop (written there only) */

/* ---- USB driver side (interrupt context) ---- */

static void on_out_report(void *ctx, const uint8_t report[HID_CMD_REPORT_LEN])
{
    hid_cmd_on_out_report(ctx, report);
}

static void on_in_complete(void *ctx)
{
    (void)ctx;
    ++g_in_posted;
}

/* ---- hid_cmd_hal ---- */

static bool hal_send_report(void *ctx, const uint8_t report[HID_CMD_REPORT_LEN])
{
    (void)ctx;
    return port_usb_hid_send(report);
}

static void hal_profile_table_read(void *ctx, uint8_t *dst, size_t len)
{
    (void)ctx;
    settings_platform_store_read_profile_table(port_store_instance(), dst, len);
}

static void hal_kick_watchdog(void *ctx)
{
    const struct app *a = ctx;

    a->hw->system.watchdog_feed(a->hw->system.ctx);
}

static uint8_t *hal_settings_image(void *ctx) { return ((struct app *)ctx)->settings.raw; }

static void hal_mark_identity_changed(void *ctx)
{
    ((struct app *)ctx)->identity_changed = true;
}

/* Settings save with the version stamp. The identity flag is consumed by the save (the backup record is written too). */
static void hal_settings_save(void *ctx)
{
    struct app *a = ctx;

    settings_seal(&a->settings, true);
    (void)settings_platform_store_save(port_store_instance(), &a->settings, true, a->identity_changed);
    a->identity_changed = false;
}

static void hal_select_profile(void *ctx, uint8_t profile)
{
    struct app *a = ctx;

    (void)settings_platform_store_switch_profile(port_store_instance(), &a->settings, profile);
}

static void hal_factory_defaults(void *ctx, uint8_t device_type, uint8_t program_mode)
{
    const struct app *a = ctx;

    a->hw->store.factory_reset(a->hw->store.ctx, device_type, program_mode);
}

static void hal_reset_after(void *ctx, unsigned delay_ms, unsigned reason)
{
    const struct app *a = ctx;

    a->hw->system.reset_after(a->hw->system.ctx, delay_ms, (uint8_t)reason);
}

static void hal_version_info(void *ctx, struct hid_cmd_version_info *out)
{
    const struct app *a = ctx;
    uint32_t magic;

    port_staging_bootloader_words(&magic, &out->bootloader_word);
    out->bootloader_marker = magic == FW_IMAGE_BOOT_MAGIC;
    out->eth_running = a->eth_running;    /* "|P=N" Ethernet running, "|P=U" USB powered only */
    out->hardware_revision = a->hw_rev;
}

/* Network info text as the Setup Manager reads it (it looks for "IP address: a.b.c.d"). Queries the live netif
 * address and DHCP lease first, falling back to the configured parameters. */
static size_t hal_netinfo_text(void *ctx, char *buf, size_t cap)
{
    const struct app *a = ctx;
    const uint8_t *mac = settings_mac(&a->settings);
    uint8_t ip_buf[4];
    struct platform_net_lease lease;
    const uint8_t *ip = a->local_ip;
    const uint8_t *mask = a->net_params.netmask;
    const uint8_t *gw = a->net_params.gateway;
    const uint8_t *dns = a->net_params.dns;
    int n;

    if (!a->hw->net.link_up(a->hw->net.ctx)) {
        n = fmt_snprintf(buf, cap, ">>> NETWORK DISCONNECTED! <<<\r\n");
    } else {
        if (a->hw->net.local_address != NULL && a->hw->net.local_address(a->hw->net.ctx, ip_buf)) {
            ip = ip_buf;
        }
        if (a->hw->net.lease != NULL && a->hw->net.lease(a->hw->net.ctx, &lease)) {
            mask = lease.netmask;
            gw = lease.gateway;
            dns = lease.dns;
        }
        n = fmt_snprintf(buf, cap,
                     "MAC       : %02x:%02x:%02x:%02x:%02x:%02x\r\nIP address: %u.%u.%u.%u\r\nNetmask   : %u.%u.%u.%u\r\n"
                     "Gateway   : %u.%u.%u.%u\r\nDNS       : %u.%u.%u.%u\r\n",
                     (unsigned)mac[0], (unsigned)mac[1], (unsigned)mac[2], (unsigned)mac[3], (unsigned)mac[4], (unsigned)mac[5],
                     (unsigned)ip[0], (unsigned)ip[1], (unsigned)ip[2], (unsigned)ip[3],
                     (unsigned)mask[0], (unsigned)mask[1], (unsigned)mask[2], (unsigned)mask[3],
                     (unsigned)gw[0], (unsigned)gw[1], (unsigned)gw[2], (unsigned)gw[3],
                     (unsigned)dns[0], (unsigned)dns[1], (unsigned)dns[2], (unsigned)dns[3]);
    }
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

/* The LPC2387 unit has no Wi-Fi radio of its own in this port: the scan "cannot start" (reply type 0x11, which the Setup Manager shows as
 * "no Wi-Fi card"). The answer is immediate, so the 2 s reply window of the host is met. A port with a radio
 * returns the cached or in-progress result here and starts the scan in the background. */
static int hal_wifi_scan_start(void *ctx)
{
    (void)ctx;
    return -1;
}

static bool hal_wifi_scan_entry(void *ctx, unsigned index, struct wifi_scan_entry *out)
{
    (void)ctx;
    (void)index;
    (void)out;
    return false;
}

/* ---- terminal passthrough: the console talks over the HID commands 8 and 9 ---- */

static int terminal_read_key(void *ctx)
{
    (void)ctx;
    return hid_cmd_terminal_getc(&g_hid);
}

/* A full output ring is drained by the host's opcode 9 polls, which run in port_hid_poll: wait for it,
 * bounded. The console is never called from inside hid_cmd_poll, so the re-entry is safe.
 * Deviation, output from an interrupt handler (the I2S tick logs "RX AC"): the polls arrive through the USB interrupt and the 1 ms
 * counter stands still, so the wait could never end and, feeding the watchdog, would hang the unit. The rest of the text is dropped
 * at once. v2.95 spins there without a feed until its watchdog resets the unit. */
static void terminal_write(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    for (size_t i = 0; i < len; ++i) {
        const uint32_t start = g_app->timers.sip_nonce_secret;   /* the 1 ms counter */

        while (!hid_cmd_terminal_putc(&g_hid, data[i])) {
            if (port_in_interrupt()) {
                return;
            }
            port_hid_poll();
            g_app->hw->system.watchdog_feed(g_app->hw->system.ctx);
            if (g_app->timers.sip_nonce_secret - start > TERMINAL_WRITE_WAIT_MS) {
                return;   /* the host left: drop the rest */
            }
        }
    }
}

static void hal_terminal_attach(void *ctx, bool attached)
{
    (void)ctx;
    if (attached) {
        port_console_redirect(terminal_read_key, terminal_write, NULL, NULL);
    } else {
        port_console_redirect(NULL, NULL, NULL, NULL);
    }
}

/* hid_cmd hands over one line without its LF; the console strings end in "\n". */
static void hal_log(void *ctx, uint8_t tag, const char *line)
{
    (void)ctx;
    (void)tag;
    port_console_print_serial(line);
    port_console_print_serial("\n");
}

/* ---- public ---- */

void port_hid_setup(struct app *app)
{
    struct hid_cmd_hal hal;

    g_app = app;
    app->identity_changed = false;
    g_in_posted = 0;
    g_in_handled = 0;
    memset(&hal, 0, sizeof hal);
    hal.ctx = app;
    hal.send_report = hal_send_report;
    hal.log = hal_log;
    hal.profile_table_read = hal_profile_table_read;
    hal.kick_watchdog = hal_kick_watchdog;
    hal.settings_image = hal_settings_image;
    hal.settings_mark_identity_changed = hal_mark_identity_changed;
    hal.settings_save = hal_settings_save;
    hal.select_profile = hal_select_profile;
    hal.factory_defaults = hal_factory_defaults;
    hal.reset_after = hal_reset_after;
    hal.version_info = hal_version_info;
    hal.netinfo_text = hal_netinfo_text;
    hal.wifi_scan_start = hal_wifi_scan_start;
    hal.wifi_scan_entry = hal_wifi_scan_entry;
    hal.terminal_attach = hal_terminal_attach;
    port_staging_fill_hid(&hal);   /* staging_*, validate_image, staging_ctx; opcode 4 reads its image back from the same window */
    hid_cmd_init(&g_hid, &hal);
    port_usb_attach_hid(&g_hid, on_out_report, on_in_complete);
}

void port_hid_poll(void)
{
    while (g_in_handled != g_in_posted) {
        ++g_in_handled;
        hid_cmd_on_in_complete(&g_hid);
    }
    if (g_hid.pending) {
        hid_cmd_poll(&g_hid);
        port_usb_hid_release();
    }
}

void port_hid_tick_100ms(void)
{
    hid_cmd_tick_100ms(&g_hid);
}
