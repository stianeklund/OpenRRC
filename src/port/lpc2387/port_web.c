/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_web.h"

#include <stdint.h>
#include <string.h>

#include "system/system_info.h"
#include "audio/audio_coding.h"
#include "web/status_page.h"
#include "net/stun.h"
#include "web/web_assets.h"
#include "web/web_text.h"
#include "port/lpc2387/port_staging.h"
#include "port/lpc2387/port_system.h"
#include "settings/ddns_slots.h"
#include "settings/openrrc_backup.h"
#include "settings/settings_spi_flash.h"
#include "system/firmware_image.h"
#include "util/firmware_version.h"
#include "util/fmt.h"

/* Linker symbols of rrc_lpc2387.ld. */
extern char __rom_end[];
extern char __data_start[];
extern char __bss_end[];
extern char __usbram_start[];
extern char __usbram_end[];
extern char __ethram_free_start[];
extern char __ethram_free_end[];

_Static_assert((int)STUN_HOST_MAX == (int)SETTINGS_HOST_MAX, "the external address buffer holds the stored host name");

enum {
    BATTERY_RAM_USED = 4           /* one word: the reason of the last software reset */
};

/* "Dec 19 2026 14:02:11": the __DATE__ __TIME__ format, taken from the compile or passed by build.sh (PORT_BUILD_STAMP: the commit
 * time, so builds of one commit are reproducible). */
#ifdef PORT_BUILD_STAMP
static const char BUILD_STAMP[] = PORT_BUILD_STAMP;
#else
static const char BUILD_STAMP[] = __DATE__ " " __TIME__;
#endif

/* OpenRRC build ID ("<git hash>[-dirty]", from build.sh): shown next to the firmware version (util/firmware_version.h). */
#ifdef PORT_OPENRRC_BUILD
static const char OPENRRC_BUILD[] = PORT_OPENRRC_BUILD;
#else
static const char OPENRRC_BUILD[] = "unknown";
#endif

/* "4.6.2": the bare compiler version is shown, not the whole __VERSION__ text. */
#define VERSION_TEXT_(x) #x
#define VERSION_TEXT(x) VERSION_TEXT_(x)
static const char COMPILER[] = VERSION_TEXT(__GNUC__) "." VERSION_TEXT(__GNUC_MINOR__) "." VERSION_TEXT(__GNUC_PATCHLEVEL__);

static bool is_panel(const struct app *a)
{
    return settings_is_control_panel(&a->settings);
}

static struct port_web_ctx *self(void *ctx) { return ctx; }

void port_web_system_info(const struct app *a, struct system_info_data *out)
{
    struct port_reset_registers resets;
    uint32_t boot_magic;

    memset(out, 0, sizeof *out);
    out->mini_variant = is_panel(a) && a->keyer_pin;   /* a control panel with the P1.24 strap */
    out->hw_revision = a->hw_rev;
    out->sw_major = FIRMWARE_VERSION_MAJOR;
    out->sw_minor = FIRMWARE_VERSION_MINOR;
    port_staging_bootloader_words(&boot_magic, &out->bootloader_word);
    out->bootloader_magic_ok = boot_magic == FW_IMAGE_BOOT_MAGIC;
    out->compiler = COMPILER;
    out->build_stamp = BUILD_STAMP;
    out->openrrc_build = OPENRRC_BUILD;
    /* The ROM figure is the end address of the image (the same number as the sys 0 "rom" range), not a size. */
    out->rom_used = (uint32_t)(uintptr_t)__rom_end;
    out->ram_used = (uint32_t)(__bss_end - __data_start);
    out->eth_ram_used = (uint32_t)(__ethram_free_end - __ethram_free_start);
    out->usb_ram_used = (uint32_t)(__usbram_end - __usbram_start);
    out->battery_ram_used = BATTERY_RAM_USED;
    port_system_reset_registers(&resets);
    out->reset_source = resets.rsid;
    out->wdt_mode = resets.wdmod;
    out->last_wd_reset_code = resets.last_reset_reason;
    out->uptime_seconds = a->uptime_s;
    out->product_id = settings_get_product_id(&a->settings);
    out->serial = settings_get_serial(&a->settings);
    memcpy(out->mac, settings_mac(&a->settings), sizeof out->mac);
}

/* The Info page adds the network state to the system numbers. */
static void system_info(void *ctx, struct system_info_data *out)
{
    const struct app *a = self(ctx)->app;
    struct platform_net_lease lease;

    port_web_system_info(a, out);
    memcpy(out->ip, a->local_ip, sizeof out->ip);
    /* The mask, gateway and DNS the interface uses (the DHCP lease); the configured ones while the stack does not tell. */
    if (a->hw->net.lease != NULL && a->hw->net.lease(a->hw->net.ctx, &lease)) {
        memcpy(out->netmask, lease.netmask, sizeof out->netmask);
        memcpy(out->gateway, lease.gateway, sizeof out->gateway);
        memcpy(out->dns, lease.dns, sizeof out->dns);
    } else {
        memcpy(out->netmask, a->net_params.netmask, sizeof out->netmask);
        memcpy(out->gateway, a->net_params.gateway, sizeof out->gateway);
        memcpy(out->dns, a->net_params.dns, sizeof out->dns);
    }
    out->link_up = a->hw->net.link_up(a->hw->net.ctx);
    out->wifi_network = "";
    out->web_port = (uint16_t)settings_get_number(&a->settings, SETTING_HTTP_PORT);
}

static uint8_t status_sip_state(enum sip_state state)
{
    switch (state) {
    case SIP_STATE_IN_CALL:
        return STATUS_SIP_CONNECTED;
    case SIP_STATE_CALLING:
    case SIP_STATE_RINGING:
    case SIP_STATE_REGISTERING:
        return STATUS_SIP_CONNECT_REQUEST;
    case SIP_STATE_ERROR:
        return STATUS_SIP_ERROR;
    case SIP_STATE_IDLE:
    default:
        return STATUS_SIP_IDLE;
    }
}

/* The profile name shown on the page: the selected entry of the profile table, NULL (shown "Unknown") without one. */
static const char *selected_profile_name(struct port_web_ctx *c)
{
    uint8_t raw[SETTINGS_PROFILE_TABLE_SIZE];

    if (c->store == NULL)
        return NULL;
    settings_platform_store_read_profile_table(c->store, raw, sizeof raw);
    for (unsigned i = 0; i < SETTINGS_PROFILE_MAX; ++i) {
        const uint8_t *entry = &raw[i * SETTINGS_PROFILE_ENTRY_SIZE];

        if ((entry[0] | entry[1] << 8) == SETTINGS_PROFILE_SELECTED) {
            memcpy(c->profile_name, entry + 2, SETTINGS_PROFILE_NAME_SIZE);
            c->profile_name[SETTINGS_PROFILE_NAME_SIZE] = '\0';
            return c->profile_name;
        }
    }
    return NULL;
}

/* The four ping states of the watchdog map one to one onto the status rows. */
static uint8_t status_ping_state(const struct ping *p)
{
    switch (ping_state(p)) {
    case PING_STATE_WAITING: return STATUS_PING_UNKNOWN;
    case PING_STATE_OK: return STATUS_PING_OK;
    case PING_STATE_FAILING: return STATUS_PING_ERROR;
    case PING_STATE_OFF: break;
    }
    return STATUS_PING_OFF;
}

/* One line of the status page per value; where a value has no source yet the idle one is shown (retry later: the P5
 * pin and "Radio" rows). The text pointers stay valid until the server has copied them, which it does right after this returns. */
static void status(void *ctx, struct status_page_input *out)
{
    struct port_web_ctx *c = self(ctx);
    const struct app *a = c->app;
    const struct settings *s = &a->settings;
    const struct app_stun_result nat = app_stun_result(&a->stun);

    memset(out, 0, sizeof *out);
    out->is_panel = is_panel(a);
    out->program_mode = (uint8_t)settings_get_number(s, SETTING_MODE);
    out->pin_p5 = a->hw->gpio.read != NULL && a->hw->gpio.read(a->hw->gpio.ctx, RC_PIN_SENSE_P325);
    out->radio_on = radio_modes_radio_on(&a->radio);
    out->sip_state = status_sip_state(a->sip.state);
    out->sip_error = a->radio.rc.comm_lost_led;
    out->rtp_counter = rtp_activity_counter(&a->rtp);
    out->udp_cmd_counter = radioctrl_cmd_activity(&a->radio.rc);
    out->sip_command_timeout = a->sip.tx_timeout;
    out->jitter_buffer_size = a->rtp.jitter_depth;
    out->jitter_delay = a->rtp.jitter_start;
    out->dual_rx = (uint8_t)settings_get_number(s, SETTING_AUDIO_DUAL_RX);
    out->audio_packet_size = a->coding.packet_ms;
    out->audio_quality = (int8_t)a->coding.coding;
    out->audio_quality_name = audio_coding_name(a->coding.coding);
    settings_get_extern_host(s, c->extern_ip);
    out->external_ip = c->extern_ip;
    out->nat_known = settings_stun_server_configured(s);
    out->nat_type_name = stun_nat_type_name(nat.nat_type, c->nat_name);
    out->sip_out_port = a->sip.peer.port != 0 ? (int)a->sip.peer.port : (int)settings_get_number(s, SETTING_SIP_PORT);
    out->sip_in_port = (int)settings_get_number(s, SETTING_SIP_PORT);
    out->audio_out_port = a->rtp.tx_port != 0 ? (int)a->rtp.tx_port : (int)settings_get_number(s, SETTING_AUDIO_PORT);
    out->audio_in_port = a->rtp.local_port != 0 ? (int)a->rtp.local_port : (int)settings_get_number(s, SETTING_AUDIO_PORT);
    out->cmd_out_port = a->radio.rc.tx_port != 0 ? (int)a->radio.rc.tx_port : (int)settings_get_number(s, SETTING_CMD_PORT);
    out->cmd_in_port = a->radio.rc.cfg.cmd_port != 0 ? (int)a->radio.rc.cfg.cmd_port : (int)settings_get_number(s, SETTING_CMD_PORT);
    out->external_sip_port = nat.sip_port != 0 ? nat.sip_port : (int)a->sip_local_port;
    out->external_audio_port = nat.audio_port != 0 ? nat.audio_port : (int)a->rtp_audio_port;
    out->external_cmd_port = nat.cmd_port != 0 ? nat.cmd_port : (int)a->radio_data_port;
    memcpy(out->other_party_ip, a->sip.peer.ip, sizeof out->other_party_ip);
    out->peer_agent = a->sip.peer_user_agent;
    for (unsigned i = 0; i < 3; ++i) {
        out->input_high[i] = ext_io_input_high(&a->ext, (enum ext_io_line)i);
        out->output_high[i] = a->hw->gpio.read(a->hw->gpio.ctx, (enum radioctrl_pin)(RC_PIN_OUT0 + i));   /* OUT0..OUT2 are consecutive */
    }
    out->ddns_code = c->dyndns != NULL ? (unsigned)dyndns_last_error(c->dyndns) : 0;
    out->ping_state = status_ping_state(&a->ping.client);
    out->ping_ms = ping_round_trip_ms(&a->ping.client);
    c->dns_text[0] = '\0';
    if (c->dns_status_text != NULL) {
        struct platform_net_lease lease;
        uint8_t server[4];
        bool configured;

        if (a->hw->net.lease != NULL && a->hw->net.lease(a->hw->net.ctx, &lease))
            configured = (lease.dns[0] | lease.dns[1] | lease.dns[2] | lease.dns[3]) != 0;
        else {
            settings_get_ipv4(s, SETTING_DNSSERVER, server);
            configured = (server[0] | server[1] | server[2] | server[3]) != 0;
        }
        (void)c->dns_status_text(configured, settings_get_string(s, SETTING_SIP_CONTACT),
                                 c->dns_text, sizeof c->dns_text);
    }
    out->dns_status = c->dns_text;
    out->profile_name = selected_profile_name(c);
    out->ptt_on = radioctrl_ptt_on(&a->radio.rc);
    out->antenna_connected = radioctrl_switch_configured(&a->radio.rc);
    memcpy(out->antenna_ip, a->radio.rc.switch_ip, sizeof out->antenna_ip);
    out->antenna_port = a->radio.rc.switch_port;
    out->common_network = settings_get_number(s, SETTING_COMMON_NETWORK) != 0;
    out->calls = a->calls;
}

/* The /importSettings save runs the settings save with the version stamp and the backup flag forced to 1: the version header
 * is stamped and the backup record is written too (settings_save_backup writes the image and its backup). Other saves write the
 * image only and leave the header. */
static bool save_settings(void *ctx, bool write_backup)
{
    struct app *a = self(ctx)->app;
    const struct platform_store_hal *st = &a->hw->store;

    settings_seal(&a->settings, write_backup);
    if (write_backup && st->settings_save_backup != NULL)
        return st->settings_save_backup(st->ctx, &a->settings);
    return st->settings_save(st->ctx, &a->settings);
}

static void restart(void *ctx, uint32_t delay_ms, uint32_t reason)
{
    const struct app *a = self(ctx)->app;

    a->hw->system.reset_after(a->hw->system.ctx, delay_ms, (uint8_t)reason);
}

/* /status.htm?P...: the connect/disconnect button. v2.95 then waits for a countdown to clear; the
 * request is answered at once here: the page it returns shows the state as it is. */
static void toggle_sip(void *ctx) { radioctrl_remote_disconnect(&self(ctx)->app->radio.rc); }

static size_t dyndns_message(void *ctx, char *out, size_t cap)
{
    const struct port_web_ctx *c = self(ctx);
    size_t n;

    if (c->dyndns == NULL || cap == 0)
        return 0;
    n = dyndns_describe_status(c->dyndns, out, cap);
    return n < cap ? n : cap - 1;
}

static void dyndns_status(void *ctx, char *out, size_t cap)
{
    dyndns_status_text(self(ctx)->dyndns, out, cap);
}

/* ---- profiles and identity: the settings store ---- */

static void profiles(void *ctx, struct web_profile_entry out[WEB_PROFILE_COUNT], uint8_t *selected, bool *any_exists)
{
    const struct port_web_ctx *c = self(ctx);
    uint8_t raw[SETTINGS_PROFILE_TABLE_SIZE];

    *selected = 0;
    *any_exists = false;
    memset(out, 0, sizeof(struct web_profile_entry) * WEB_PROFILE_COUNT);
    if (c->store == NULL)
        return;
    settings_platform_store_read_profile_table(c->store, raw, sizeof raw);
    for (unsigned i = 0; i < WEB_PROFILE_COUNT; ++i) {
        const uint8_t *entry = &raw[i * SETTINGS_PROFILE_ENTRY_SIZE];
        const unsigned marker = (unsigned)(entry[0] | entry[1] << 8);

        if (marker != SETTINGS_PROFILE_PRESENT && marker != SETTINGS_PROFILE_SELECTED)
            continue;
        out[i].exists = true;
        *any_exists = true;
        memcpy(out[i].name, entry + 2, SETTINGS_PROFILE_NAME_SIZE);
        out[i].name[WEB_PROFILE_NAME_MAX - 1] = '\0';
        if (marker == SETTINGS_PROFILE_SELECTED)
            *selected = (uint8_t)(i + 1);
    }
}

static bool switch_profile(void *ctx, uint8_t profile)
{
    struct port_web_ctx *c = self(ctx);

    return settings_platform_store_switch_profile(c->store, &c->app->settings, profile);
}

static void set_profile_name(void *ctx, uint8_t index, const char *name)
{
    struct port_web_ctx *c = self(ctx);

    (void)settings_platform_store_set_profile_name(c->store, index, name);
}

static void clear_message_log(void *ctx) { (void)settings_platform_store_clear_message_log(self(ctx)->store); }

static bool set_device_role(void *ctx, enum settings_device_role role)
{
    struct port_web_ctx *c = self(ctx);
    const enum settings_device_role current = settings_device_role(&c->app->settings);

    if (role == current)
        return true;                                  /* unchanged: nothing to save */
    return settings_platform_store_write_device_type(c->store, &c->app->settings, role);
}

/* OpenRRC option: TS-590 twin CAT pass-through (web page /twin-cat.htm), the same value the console radio menu sets. */
static uint8_t ts590_pass_get(void *ctx) { return app_ts590_pass_get(self(ctx)->app); }

static bool ts590_pass_set(void *ctx, uint8_t value)
{
    struct app *app = self(ctx)->app;

    app_ts590_pass_set(app, value);
    return !app->flash.read_only && app_options_save(app);
}

/* OpenRRC option: audio stream off (Advanced page), the same value the console radio menu sets with key 4. */
static bool audio_off_get(void *ctx) { return app_audio_off_get(self(ctx)->app); }

/* OpenRRC options: receive playout (Audio page), the values the console audio menu sets with p, n and j. */
_Static_assert((int)WEB_RX_SMOOTH == (int)APP_RX_SMOOTH && (int)WEB_RX_CONCEAL == (int)APP_RX_CONCEAL &&
                   (int)WEB_RX_ADAPT == (int)APP_RX_ADAPT,
               "web and app use the same receive playout bits");
static uint8_t rx_playout_get(void *ctx) { return app_rx_playout_get(self(ctx)->app); }

static bool rx_playout_set(void *ctx, uint8_t bits)
{
    struct app *app = self(ctx)->app;

    app_rx_playout_set(app, bits);
    return !app->flash.read_only && app_options_save(app);
}

static bool audio_off_set(void *ctx, bool off)
{
    struct app *app = self(ctx)->app;

    app_audio_off_set(app, off);
    return !app->flash.read_only && app_options_save(app);
}

/* OpenRRC option: leave the radio on when a call ends (Radio page), the value the console radio menu sets with key 5. */
static enum web_leave_radio_on leave_radio_on_get(void *ctx)
{
    const struct app *app = self(ctx)->app;

    if (!app_leave_radio_on_offered(app))
        return WEB_LEAVE_RADIO_ON_NONE;
    return app_leave_radio_on_get(app) ? WEB_LEAVE_RADIO_ON_ON : WEB_LEAVE_RADIO_ON_OFF;
}

static bool leave_radio_on_set(void *ctx, bool leave)
{
    struct app *app = self(ctx)->app;

    app_leave_radio_on_set(app, leave);
    return !app->flash.read_only && app_options_save(app);
}

/* OpenRRC options: per-source local sidetone switches (Keyer page), the same bits the console radio menu sets with k, p, w. */
_Static_assert((int)WEB_ST_KEY_INPUT == (int)OPENRRC_SIDETONE_KEY_INPUT &&
                   (int)WEB_ST_PADDLE == (int)OPENRRC_SIDETONE_PADDLE &&
                   (int)WEB_ST_WINKEYER == (int)OPENRRC_SIDETONE_WINKEYER,
               "web and app use the same sidetone source bits");
static uint8_t sidetone_sources_get(void *ctx) { return app_sidetone_sources_get(self(ctx)->app); }

static bool sidetone_sources_set(void *ctx, uint8_t bits)
{
    struct app *app = self(ctx)->app;

    app_sidetone_sources_set(app, bits);
    return !app->flash.read_only && app_options_save(app);
}

/* Saved DDNS accounts (Dynamic DNS page). */
static int ddns_slots_get(void *ctx, char hosts[DDNS_SLOTS_COUNT][SETTINGS_DDNS_NAME_MAX + 1])
{
    struct app *app = self(ctx)->app;
    struct settings_flash_hal flash;
    struct ddns_slots d;

    settings_spi_flash_hal(&flash, &app->flash);
    (void)ddns_slots_load(&d, &flash);
    for (unsigned i = 0; i < DDNS_SLOTS_COUNT; ++i)
        (void)fmt_snprintf(hosts[i], sizeof hosts[i], "%s", ddns_slots_host(&d, i));
    return ddns_slots_current(&d, &app->settings);
}

static enum ddns_slots_status ddns_slots_action(void *ctx, char action, unsigned slot)
{
    struct app *app = self(ctx)->app;
    struct settings_flash_hal flash;

    settings_spi_flash_hal(&flash, &app->flash);
    return action == 'u'   ? ddns_slots_use(&flash, &app->settings, slot)
           : action == 'n' ? ddns_slots_add(&flash, &app->settings)
                           : ddns_slots_remove(&flash, &app->settings);
}

/* The OpenRRC part of a full backup. A control unit has no DDNS setups. */
static size_t backup_get(void *ctx, uint8_t *out, size_t cap)
{
    struct app *app = self(ctx)->app;
    struct settings_flash_hal flash;
    struct ddns_slots d;

    if (is_panel(app))
        return openrrc_backup_build(out, cap, &app->options, NULL);
    settings_spi_flash_hal(&flash, &app->flash);
    return ddns_slots_load(&d, &flash) ? openrrc_backup_build(out, cap, &app->options, &d) : 0;
}

/* The options take effect at once, as on their own web pages. */
static bool backup_restore(void *ctx, const struct openrrc_backup *b)
{
    struct app *app = self(ctx)->app;
    bool ok = !app->flash.read_only;

    if (b->has_options) {
        const struct openrrc_options *o = &b->options;
        app_ts590_pass_set(app, o->ts590_pass);
        app_audio_off_set(app, o->audio_off);
        app_leave_radio_on_set(app, o->leave_radio_on);
        app_sidetone_sources_set(app, o->sidetone_sources);
        app_rx_playout_set(app, (uint8_t)((o->smooth_playout ? APP_RX_SMOOTH : 0) | (o->concealment ? APP_RX_CONCEAL : 0) |
                                          (o->adaptive_delay ? APP_RX_ADAPT : 0)));
        ok = ok && app_options_save(app);
    }
    if (b->slots != NULL && !is_panel(app) && !app->flash.read_only) {
        struct settings_flash_hal flash;
        settings_spi_flash_hal(&flash, &app->flash);
        ok = ddns_slots_restore(&flash, b->slots) && ok;
    }
    return ok;
}

static void import_common_checkpoint(void *ctx, const struct settings *s)
{
    (void)settings_platform_store_save_common(ctx, s);
}

static const char *web_label_cb(void *ctx, enum settings_id id)
{
    (void)ctx;
    return web_text_label(id);
}

static bool web_option_cb(void *ctx, enum settings_id id, size_t index,
                          char *value, size_t value_cap, char *caption, size_t caption_cap)
{
    const struct app *app = self(ctx)->app;
    const struct web_text_params p = {
        .is_panel = is_panel(app),
        .mini_variant = is_panel(app) && app->keyer_pin,
        .product_id = settings_get_product_id(&app->settings),
    };
    return web_text_option(&p, id, index, value, value_cap, caption, caption_cap);
}

void port_web_env_fill(struct web_env *env, struct port_web_ctx *ctx)
{
    const struct app *app = ctx->app;

    memset(env, 0, sizeof *env);
    env->ctx = ctx;
    env->settings = &ctx->app->settings;
    env->hw_rev = app->hw_rev;
    env->mini_variant = app->keyer_pin;
    env->build_stamp = BUILD_STAMP;
    env->migrate.hw_rev = app->hw_rev;
    env->migrate.mini_variant = app->keyer_pin;
    env->text = (struct web_text){ ctx, web_label_cb, web_option_cb };
    env->asset = web_assets_lookup;
    env->system_info = system_info;
    env->status = status;
    env->save_settings = save_settings;
    env->restart = restart;
    env->toggle_sip = toggle_sip;
    if (ctx->dyndns != NULL) {
        env->dyndns_message = dyndns_message;
        env->dyndns_status = dyndns_status;
    }
    if (ctx->store != NULL) {
        env->migrate.common_checkpoint = import_common_checkpoint;
        env->migrate.checkpoint_ctx = ctx->store;
        ctx->profile_ops = (struct web_profile_ops){ ctx, switch_profile, set_profile_name };
        env->profile_ops = &ctx->profile_ops;
        env->profiles = profiles;
        env->clear_message_log = clear_message_log;
        if (!ctx->app->flash.read_only)
            env->set_device_role = set_device_role;
    }
    env->ts590_pass_get = ts590_pass_get;
    env->ts590_pass_set = ts590_pass_set;
    env->audio_off_get = audio_off_get;
    env->audio_off_set = audio_off_set;
    env->leave_radio_on_get = leave_radio_on_get;
    env->leave_radio_on_set = leave_radio_on_set;
    env->rx_playout_get = rx_playout_get;
    env->rx_playout_set = rx_playout_set;
    env->sidetone_sources_get = sidetone_sources_get;
    env->sidetone_sources_set = sidetone_sources_set;
    env->ddns_slots_get = ddns_slots_get;
    env->ddns_slots_action = ddns_slots_action;
    env->backup_get = backup_get;
    env->backup_restore = backup_restore;
}
