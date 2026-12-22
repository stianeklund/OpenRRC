/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Web server services of the LPC2387 port (src/port/lpc2387/port_web.c) against a fake platform. */
#include "port/lpc2387/port_web.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fake_flash_chip.h"
#include "port/lpc2387/port_staging.h"
#include "port/lpc2387/port_system.h"
#include "system/firmware_image.h"
#include "test.h"

/* Linker symbols the port file reads. */
#if !defined(__linux__)
char __data_start[64];
#else
extern char __data_start[];
#endif
char __rom_end[1];
char __bss_end[4096];
char __usbram_start[1];
char __usbram_end[1];
char __ethram_free_start[1];
char __ethram_free_end[1];

/* Hardware reads of port_staging.c and port_system.c: the words of bootloader V1.14 and the registers after a watchdog reset. */
void port_staging_bootloader_words(uint32_t *magic, uint32_t *version)
{
    *magic = FW_IMAGE_BOOT_MAGIC;
    *version = 0x010e;
}

void port_system_reset_registers(struct port_reset_registers *out)
{
    out->rsid = 4;
    out->wdmod = 3;
    out->last_reset_reason = 2;
}

struct rig {
    struct app app;
    struct platform_hal hal;
    struct spi_flash flash;
    struct settings_platform_store store;
    struct port_web_ctx ctx;
    struct dyndns dyndns;
    bool gpio_level[RC_PIN_COUNT];
    uint8_t port2_byte1;
    bool lease_known;
    int saves;
    int backup_saves;
    bool save_ok;
    bool saved_sealed;
    uint32_t reset_delay;
    uint8_t reset_reason;
    bool link;
};

static bool fk_link_up(void *ctx) { return ((struct rig *)ctx)->link; }

static bool fk_lease(void *ctx, struct platform_net_lease *out)
{
    const struct rig *r = ctx;

    if (!r->lease_known)
        return false;
    memcpy(out->netmask, (uint8_t[]){ 255, 255, 0, 0 }, 4);
    memcpy(out->gateway, (uint8_t[]){ 10, 1, 0, 1 }, 4);
    memcpy(out->dns, (uint8_t[]){ 10, 1, 0, 2 }, 4);
    out->dns_leased = true;
    return true;
}

static bool fk_gpio_read(void *ctx, enum radioctrl_pin pin) { return ((struct rig *)ctx)->gpio_level[pin]; }
static uint8_t fk_port2_byte1(void *ctx) { return ((struct rig *)ctx)->port2_byte1; }
static void fk_sample(void *ctx, struct settings_platform *out)
{
    (void)ctx;
    *out = (struct settings_platform){ 7, false, false };
}

static bool fk_save(void *ctx, const struct settings *s)
{
    struct rig *r = ctx;
    ++r->saves;
    r->saved_sealed = settings_block_crc_ok(s);
    return r->save_ok;
}

static bool fk_save_backup(void *ctx, const struct settings *s)
{
    struct rig *r = ctx;
    ++r->backup_saves;
    r->saved_sealed = settings_block_crc_ok(s);
    return r->save_ok;
}

static void fk_reset(void *ctx, uint32_t delay_ms, uint8_t reason)
{
    struct rig *r = ctx;
    r->reset_delay = delay_ms;
    r->reset_reason = reason;
}

static struct rig *make_rig_with_store(bool with_store);

static struct rig *make_rig(void) { return make_rig_with_store(false); }

static struct rig *make_rig_with_store(bool with_store)
{
    struct rig *r = calloc(1, sizeof *r);
    struct settings_default_params p = {.unit = SETTINGS_UNIT_RADIO, .program_mode = 1, .hw_rev = 7};
    settings_set_defaults(&r->app.settings, &p);
    settings_seal(&r->app.settings, true);
    r->hal.net.ctx = r;
    r->hal.net.link_up = fk_link_up;
    r->hal.net.lease = fk_lease;
    r->hal.gpio.ctx = r;
    r->hal.gpio.read = fk_gpio_read;
    r->app.ext.hal.ctx = r;
    r->app.ext.hal.read_port2_byte1 = fk_port2_byte1;
    r->hal.store.ctx = r;
    r->hal.store.settings_save = fk_save;
    r->hal.store.settings_save_backup = fk_save_backup;
    r->hal.system.ctx = r;
    r->hal.system.reset_after = fk_reset;
    r->app.hw = &r->hal;
    r->app.hw_rev = 7;
    r->save_ok = true;
    r->ctx.app = &r->app;
    if (with_store) {
        chip_reset();
        spi_flash_construct(&r->flash, &chip_hal);
        settings_platform_store_init(&r->store, &r->flash, NULL, fk_sample);
        r->ctx.store = &r->store;
    }
    return r;
}

static void test_env_has_the_required_members(void)
{
    struct rig *r = make_rig();
    struct web_env env;
    port_web_env_fill(&env, &r->ctx);
    CHECK(env.settings == &r->app.settings);
    CHECK(env.build_stamp != NULL && strlen(env.build_stamp) == 20);   /* "May  4 2019 08:32:26" */
    CHECK_EQ_INT(7, env.hw_rev);
    CHECK_EQ_INT(7, env.migrate.hw_rev);
    CHECK(env.system_info != NULL && env.status != NULL && env.save_settings != NULL && env.restart != NULL);
    CHECK(env.profile_ops == NULL && env.wifi_scan == NULL);
    CHECK(env.asset != NULL && env.text.label != NULL && env.text.option != NULL);
    free(r);
}

static void test_system_info_reports_unit_state(void)
{
    struct rig *r = make_rig();
    struct web_env env;
    struct system_info_data d;
    port_web_env_fill(&env, &r->ctx);
    r->app.uptime_s = 3725;
    r->app.local_ip[0] = 10;
    r->app.local_ip[3] = 7;
    r->link = true;
    env.system_info(env.ctx, &d);
    CHECK_EQ_INT(3, d.sw_major);    /* OpenRRC firmware version 3.1 (util/firmware_version.h) */
    CHECK_EQ_INT(1, d.sw_minor);
    CHECK_EQ_INT(7, d.hw_revision);
    CHECK_EQ_INT(3725, d.uptime_seconds);
    CHECK(d.link_up);
    CHECK(d.ip[0] == 10 && d.ip[3] == 7);
    CHECK_EQ_INT(__bss_end - __data_start, d.ram_used);
    CHECK_EQ_INT(__usbram_end - __usbram_start, d.usb_ram_used);
    CHECK_EQ_INT((int)(uint32_t)(uintptr_t)__rom_end, (int)d.rom_used);
    CHECK_EQ_INT(__ethram_free_end - __ethram_free_start, d.eth_ram_used);
    CHECK_EQ_INT(4, d.battery_ram_used);
    CHECK(d.bootloader_magic_ok);
    CHECK_EQ_INT(0x010e, d.bootloader_word);
    CHECK_EQ_INT(4, d.reset_source);
    CHECK_EQ_INT(3, d.wdt_mode);
    CHECK_EQ_INT(2, d.last_wd_reset_code);
    CHECK(strchr(d.compiler, ' ') == NULL); /* "4.6.2", not the whole __VERSION__ text */
    /* "K3/0 Mini" needs the keyer strap AND the control panel role */
    r->app.keyer_pin = true;
    r->app.settings.raw[settings_off_device_type] = 0;
    env.system_info(env.ctx, &d);
    CHECK(!d.mini_variant);
    r->app.settings.raw[settings_off_device_type] = 1;
    env.system_info(env.ctx, &d);
    CHECK(d.mini_variant);
    CHECK(memcmp(d.mac, &r->app.settings.raw[settings_off_mac], 6) == 0);
    CHECK_EQ_INT(settings_get_number(&r->app.settings, SETTING_HTTP_PORT), d.web_port);
    free(r);
}

static void test_status_follows_call_state_and_ports(void)
{
    struct rig *r = make_rig();
    struct web_env env;
    struct status_page_input st;
    port_web_env_fill(&env, &r->ctx);
    env.status(env.ctx, &st);
    CHECK_EQ_INT(STATUS_SIP_IDLE, st.sip_state);
    CHECK(!st.is_panel);
    CHECK_EQ_INT(settings_get_number(&r->app.settings, SETTING_SIP_PORT), st.sip_in_port);
    CHECK_EQ_INT(settings_get_number(&r->app.settings, SETTING_CMD_PORT), st.cmd_out_port);
    r->app.sip.state = SIP_STATE_IN_CALL;
    env.status(env.ctx, &st);
    CHECK_EQ_INT(STATUS_SIP_CONNECTED, st.sip_state);
    r->app.sip.state = SIP_STATE_ERROR;
    env.status(env.ctx, &st);
    CHECK_EQ_INT(STATUS_SIP_ERROR, st.sip_state);
    CHECK_EQ_INT(0, st.sip_error);          /* the SIP state does not set the last SIP error */
    r->app.radio.rc.comm_lost_led = 2;
    env.status(env.ctx, &st);
    CHECK_EQ_INT(2, st.sip_error);
    r->app.radio.rc.comm_lost_led = 0;

    r->gpio_level[RC_PIN_SENSE_P325] = true;
    r->app.radio.rc.cfg.mode = 5;
    r->app.radio.rc.panel_activity = 2;
    r->app.sip.peer.port = 15060;
    r->app.rtp.tx_port = 13001;
    r->app.rtp.local_port = 13002;
    r->app.radio.rc.tx_port = 14001;
    r->app.radio.rc.cfg.cmd_port = 14002;
    r->app.sip_local_port = 25060;
    r->app.rtp_audio_port = 23002;
    r->app.radio_data_port = 24002;
    env.status(env.ctx, &st);
    CHECK(st.pin_p5);
    CHECK(st.radio_on);
    CHECK_EQ_INT(15060, st.sip_out_port);
    CHECK_EQ_INT(13001, st.audio_out_port);
    CHECK_EQ_INT(13002, st.audio_in_port);
    CHECK_EQ_INT(14001, st.cmd_out_port);
    CHECK_EQ_INT(14002, st.cmd_in_port);
    CHECK_EQ_INT(25060, st.external_sip_port);
    CHECK_EQ_INT(23002, st.external_audio_port);
    CHECK_EQ_INT(24002, st.external_cmd_port);
    free(r);
}

static void test_save_seals_and_restart_reaches_the_platform(void)
{
    struct rig *r = make_rig();
    struct web_env env;
    port_web_env_fill(&env, &r->ctx);
    r->app.settings.raw[0x300] ^= 0xff;   /* changed behind the CRC */
    CHECK(env.save_settings(env.ctx, false));
    CHECK_EQ_INT(1, r->saves);
    CHECK(r->saved_sealed);
    CHECK_EQ_INT(0, r->backup_saves);
    /* /importSettings saves the image with the stamp and backup flags forced: the version header is stamped
     * and the backup record is rewritten as well. A plain save leaves the header alone. */
    r->app.settings.raw[2] = 0x55;
    r->app.settings.raw[3] = 0x66;
    CHECK(env.save_settings(env.ctx, false));
    CHECK_EQ_INT(0x55, r->app.settings.raw[2]);
    CHECK(env.save_settings(env.ctx, true));
    CHECK_EQ_INT(SETTINGS_VERSION_MAJOR, r->app.settings.raw[2]);
    CHECK_EQ_INT(SETTINGS_VERSION_MINOR, r->app.settings.raw[3]);
    CHECK(r->saved_sealed);
    CHECK_EQ_INT(1, r->backup_saves);
    CHECK_EQ_INT(2, r->saves);
    r->save_ok = false;
    CHECK(!env.save_settings(env.ctx, true));
    env.restart(env.ctx, 100, 18);
    CHECK_EQ_INT(100, r->reset_delay);
    CHECK_EQ_INT(18, r->reset_reason);
    free(r);
}

/* Back up options and DDNS setups, change them, restore: all is as before, in RAM and in flash. */
static void test_backup_and_restore_of_the_openrrc_part(void)
{
    static uint8_t file[SETTINGS_FILE_SIZE + OPENRRC_BACKUP_MAX];
    struct rig *r = make_rig();
    struct app *a = &r->app;
    struct web_env env;
    struct openrrc_backup b;
    struct openrrc_options stored;
    char hosts[DDNS_SLOTS_COUNT][SETTINGS_DDNS_NAME_MAX + 1];

    chip_reset();
    spi_flash_construct(&a->flash, &chip_hal);
    port_web_env_fill(&env, &r->ctx);
    settings_set_string(&a->settings, SETTING_HOST_NAME_OWN, "one.duckdns.org");
    CHECK_EQ_INT(DDNS_SLOTS_OK, env.ddns_slots_action(env.ctx, 'n', 0));
    settings_set_string(&a->settings, SETTING_HOST_NAME_OWN, "two.example.org");
    CHECK_EQ_INT(DDNS_SLOTS_OK, env.ddns_slots_action(env.ctx, 'n', 0));
    CHECK(env.leave_radio_on_set(env.ctx, true) && env.audio_off_set(env.ctx, true) && env.rx_playout_set(env.ctx, WEB_RX_CONCEAL));

    settings_file_build(file, sizeof file, &a->settings);
    const size_t n = SETTINGS_FILE_SIZE + env.backup_get(env.ctx, &file[SETTINGS_FILE_SIZE], OPENRRC_BACKUP_MAX);
    CHECK(n > SETTINGS_FILE_SIZE);
    struct settings_file_input in = {.data = file, .stored = n, .received = (uint32_t)n};
    CHECK_EQ_INT(OPENRRC_BACKUP_OK, openrrc_backup_split(&in, &b));

    chip_reset();                                        /* another unit, or a factory reset */
    spi_flash_construct(&a->flash, &chip_hal);
    env.leave_radio_on_set(env.ctx, false);
    env.audio_off_set(env.ctx, false);
    env.rx_playout_set(env.ctx, WEB_RX_SMOOTH);
    env.ddns_slots_get(env.ctx, hosts);
    CHECK_EQ_STR("", hosts[0]);

    CHECK(env.backup_restore(env.ctx, &b));
    env.ddns_slots_get(env.ctx, hosts);
    CHECK_EQ_STR("one.duckdns.org", hosts[0]);
    CHECK_EQ_STR("two.example.org", hosts[1]);
    CHECK_EQ_STR("", hosts[2]);
    CHECK(a->radio.env.leave_radio_on && a->rtp_env.audio_off);
    CHECK_EQ_INT(WEB_RX_CONCEAL, env.rx_playout_get(env.ctx));
    CHECK(app_options_read_stored(a, &stored));
    CHECK(stored.leave_radio_on && stored.audio_off && stored.concealment && !stored.smooth_playout);

    spi_flash_set_read_only(&a->flash, true);
    CHECK(!env.backup_restore(env.ctx, &b));
    free(r);
}

static void test_system_info_uses_the_lease_when_known(void)
{
    struct rig *r = make_rig();
    struct web_env env;
    struct system_info_data d;

    port_web_env_fill(&env, &r->ctx);
    memcpy(r->app.net_params.netmask, (uint8_t[]){ 255, 255, 255, 0 }, 4);
    memcpy(r->app.net_params.dns, (uint8_t[]){ 8, 8, 8, 8 }, 4);
    env.system_info(env.ctx, &d);
    CHECK_EQ_INT(0, d.netmask[3]);                       /* configured values while the stack does not know */
    CHECK_EQ_INT(8, d.dns[0]);
    r->lease_known = true;
    env.system_info(env.ctx, &d);
    CHECK(memcmp(d.netmask, (uint8_t[]){ 255, 255, 0, 0 }, 4) == 0);
    CHECK(memcmp(d.gateway, (uint8_t[]){ 10, 1, 0, 1 }, 4) == 0);
    CHECK(memcmp(d.dns, (uint8_t[]){ 10, 1, 0, 2 }, 4) == 0);
    free(r);
}

static void test_status_reads_counters_pins_ptt_and_nat(void)
{
    struct rig *r = make_rig_with_store(true);
    struct web_env env;
    struct status_page_input st;

    port_web_env_fill(&env, &r->ctx);
    r->app.rtp.rx_timeout = 60;
    r->app.radio.rc.rx_alive = 45;
    r->app.radio.rc.mute_flag = 1;   /* status.htm PTT reads this flag */
    r->app.radio.rc.comm_lost_led = 1;   /* status.htm "Last link error" prints this byte */
    r->app.sip.tx_timeout = 7;
    r->app.rtp.jitter_depth = 6;
    r->app.rtp.jitter_start = 3;
    r->app.coding.packet_ms = 20;
    r->port2_byte1 = EXT_IO_FIO2PIN1_IN0 | EXT_IO_FIO2PIN1_IN2;
    r->gpio_level[RC_PIN_OUT1] = true;
    r->app.radio.rc.switch_ttl = 5;
    memcpy(r->app.radio.rc.switch_ip, (uint8_t[]){ 192, 168, 1, 9 }, 4);
    r->app.radio.rc.switch_port = 4040;
    r->app.settings.raw[0x119] = 's';                    /* Stun server set */
    strcpy((char *)&r->app.settings.raw[0x0f3], "203.0.113.7");
    r->app.stun.endpoints.nat_type = STUN_NAT_PORT_RESTRICTED;
    r->app.stun.endpoints.sip_port = 40001;
    r->app.stun.endpoints.audio_port = 40002;
    r->app.stun.endpoints.cmd_port = 40003;

    env.status(env.ctx, &st);
    CHECK_EQ_INT(60, st.rtp_counter);
    CHECK_EQ_INT(45, st.udp_cmd_counter);
    CHECK(st.ptt_on);
    CHECK_EQ_INT(1, st.sip_error);          /* "Communication timeout" */
    CHECK_EQ_INT(7, st.sip_command_timeout);
    CHECK_EQ_INT(6, st.jitter_buffer_size);
    CHECK_EQ_INT(3, st.jitter_delay);
    CHECK_EQ_INT(20, st.audio_packet_size);
    CHECK(st.input_high[0] && !st.input_high[1] && st.input_high[2]);
    CHECK(!st.output_high[0] && st.output_high[1] && !st.output_high[2]);
    CHECK(st.nat_known);
    CHECK_EQ_STR("Port-restricted cone NAT", st.nat_type_name);
    CHECK_EQ_STR("203.0.113.7", st.external_ip);
    CHECK_EQ_INT(40001, st.external_sip_port);
    CHECK_EQ_INT(40002, st.external_audio_port);
    CHECK_EQ_INT(40003, st.external_cmd_port);
    CHECK(st.antenna_connected && st.antenna_ip[3] == 9 && st.antenna_port == 4040);
    CHECK(st.profile_name == NULL);                      /* no profile selected */
    free(r);
}

static void test_toggle_sip_asks_the_panel_to_connect(void)
{
    struct rig *r = make_rig();
    struct web_env env;

    port_web_env_fill(&env, &r->ctx);
    r->app.radio.rc.cfg.control_panel = true;
    CHECK(!r->app.radio.rc.disconnect_request);
    env.toggle_sip(env.ctx);
    CHECK(r->app.radio.rc.disconnect_request);
    free(r);
}

static void test_dyndns_status_and_code_come_from_the_client(void)
{
    struct rig *r = make_rig();
    struct web_env env;
    struct status_page_input st;
    char text[160];
    size_t n;

    port_web_env_fill(&env, &r->ctx);
    CHECK(env.dyndns_message == NULL);                   /* no client */
    r->dyndns.cfg.manual_host = true;
    r->dyndns.own_ip[0] = 1;
    r->dyndns.last_error = DYNDNS_ERR_ANSWER_TIMEOUT;
    r->ctx.dyndns = &r->dyndns;
    port_web_env_fill(&env, &r->ctx);
    n = env.dyndns_message(env.ctx, text, sizeof text);
    CHECK(n > 0 && strncmp(text, "Own IP: 1.0.0.0\r\n", 17) == 0);
    CHECK(strstr(text, "Last reply:") != NULL);
    r->dyndns.loaded = true;
    env.dyndns_status(env.ctx, text, sizeof text);
    CHECK(strncmp(text, "Error: no usable answer", 23) == 0);
    n = env.dyndns_message(env.ctx, text, 20);
    CHECK_EQ_INT(19, n);                                 /* truncated, never beyond the buffer */
    env.status(env.ctx, &st);
    CHECK_EQ_INT(DYNDNS_ERR_ANSWER_TIMEOUT, st.ddns_code);
    free(r);
}

static size_t fake_dns_text(bool server_configured, const char *contact, char *out, size_t cap)
{
    return (size_t)snprintf(out, cap, "%s %s", server_configured ? "server" : "none", contact);
}

static void test_status_shows_ping_watchdog_and_dns_text(void)
{
    struct rig *r = make_rig();
    struct web_env env;
    struct status_page_input st;

    port_web_env_fill(&env, &r->ctx);
    env.status(env.ctx, &st);
    CHECK_EQ_INT(STATUS_PING_OFF, st.ping_state);
    CHECK_EQ_STR("", st.dns_status);                     /* no resolver hook */

    r->app.ping.client.mode = PING_COUNT;
    r->app.ping.client.round_trip_ms = PING_NO_REPLY;
    env.status(env.ctx, &st);
    CHECK_EQ_INT(STATUS_PING_UNKNOWN, st.ping_state);
    r->app.ping.client.round_trip_ms = 12;
    env.status(env.ctx, &st);
    CHECK_EQ_INT(STATUS_PING_OK, st.ping_state);
    CHECK_EQ_INT(12, st.ping_ms);
    r->app.ping.client.failures = 2;
    env.status(env.ctx, &st);
    CHECK_EQ_INT(STATUS_PING_ERROR, st.ping_state);

    r->ctx.dns_status_text = fake_dns_text;
    settings_set_string(&r->app.settings, SETTING_SIP_CONTACT, "unit.example");
    settings_set_ipv4(&r->app.settings, SETTING_DNSSERVER, (const uint8_t[4]){0, 0, 0, 0});
    env.status(env.ctx, &st);
    CHECK_EQ_STR("none unit.example", st.dns_status);
    settings_set_ipv4(&r->app.settings, SETTING_DNSSERVER, (const uint8_t[4]){9, 9, 9, 9});
    env.status(env.ctx, &st);
    CHECK_EQ_STR("server unit.example", st.dns_status);
    free(r);
}

static void test_profiles_names_and_actions_go_through_the_store(void)
{
    struct rig *r = make_rig_with_store(true);
    struct web_env env;
    struct web_profile_entry entries[WEB_PROFILE_COUNT];
    struct status_page_input st;
    uint8_t selected = 9;
    bool any = true;

    port_web_env_fill(&env, &r->ctx);
    CHECK(env.profile_ops != NULL && env.profiles != NULL && env.clear_message_log != NULL);
    settings_set_defaults(&r->app.settings, &(struct settings_default_params){ .unit = SETTINGS_UNIT_RADIO, .program_mode = 1, .hw_rev = 7 });
    settings_seal(&r->app.settings, true);
    env.profiles(env.ctx, entries, &selected, &any);
    CHECK_EQ_INT(0, selected);
    CHECK(!any && !entries[0].exists);

    CHECK(env.profile_ops->switch_profile(env.profile_ops->ctx, 2));
    env.profile_ops->set_name(env.profile_ops->ctx, 1, "Portable");
    env.profiles(env.ctx, entries, &selected, &any);
    CHECK_EQ_INT(2, selected);
    CHECK(any && entries[0].exists && entries[1].exists && entries[4].exists);   /* switching creates every missing profile */
    CHECK_EQ_STR("Portable", entries[1].name);
    env.status(env.ctx, &st);
    CHECK_EQ_STR("Portable", st.profile_name);

    CHECK(env.set_device_role(env.ctx, SETTINGS_DEVICE_ROLE_RADIO));     /* unchanged: no flash write */
    CHECK(env.set_device_role(env.ctx, SETTINGS_DEVICE_ROLE_CONTROL));
    CHECK_EQ_INT(SETTINGS_DEVICE_ROLE_CONTROL, r->app.settings.raw[settings_off_device_type]);

    memset(&chip.mem[0x100000], 0, 16);
    env.clear_message_log(env.ctx);
    CHECK_EQ_INT(0xff, chip.mem[0x100000]);

    /* Active audio coding label and import migration common-record checkpoint. */
    r->app.coding.coding = 108;
    env.status(env.ctx, &st);
    CHECK_EQ_INT(108, st.audio_quality);
    CHECK_EQ_STR("8 - Linear 16 bits 16 kHz", st.audio_quality_name);
    CHECK(env.migrate.common_checkpoint != NULL);
    memset(&chip.mem[SETTINGS_FLASH_COMMON_A], 0xff, 0x100);
    env.migrate.common_checkpoint(env.migrate.checkpoint_ctx, &r->app.settings);
    CHECK(chip.mem[SETTINGS_FLASH_COMMON_A] != 0xff);
    free(r);
}

static void test_web_text_and_assets_are_wired(void)
{
    struct rig *r = make_rig();
    struct web_env env;
    const uint8_t *data = NULL;
    size_t len = 0;
    char val[32], cap[64];

    port_web_env_fill(&env, &r->ctx);
    CHECK(env.text.label != NULL && env.text.option != NULL && env.asset != NULL);
    CHECK_EQ_STR("DHCP", env.text.label(env.text.ctx, SETTING_DHCP));
    CHECK(env.text.option(env.text.ctx, SETTING_DHCP, 1, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("1", val);
    CHECK_EQ_STR("Yes", cap);

    /* Product-ID bit 0 gates Aurora (mode 6) through live app settings. */
    CHECK(env.text.option(env.text.ctx, SETTING_MODE, 6, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("7", val);
    r->app.settings.raw[settings_off_product_id] = 1;
    CHECK(env.text.option(env.text.ctx, SETTING_MODE, 6, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("6", val);

    CHECK(env.asset(env.ctx, "/openrrc.svg", &data, &len));
    CHECK(data != NULL && len > 33u);
    CHECK(env.asset(env.ctx, "/favicon.ico", &data, &len));
    CHECK(data != NULL && len > 62u);
    free(r);
}

static void test_sidetone_sources_save_only_openrrc_options(void)
{
    struct rig *r = make_rig_with_store(true);
    struct web_env env;
    struct openrrc_options stored;

    openrrc_options_defaults(&r->app.options);
    r->app.flash.hal = (struct spi_flash_hal){0};
    spi_flash_construct(&r->app.flash, &chip_hal);
    port_web_env_fill(&env, &r->ctx);
    CHECK(env.sidetone_sources_get != NULL && env.sidetone_sources_set != NULL);
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, env.sidetone_sources_get(env.ctx));

    CHECK(env.sidetone_sources_set(env.ctx, WEB_ST_PADDLE | WEB_ST_WINKEYER));
    CHECK_EQ_INT(0, r->saves);                           /* vendor settings untouched */
    CHECK_EQ_INT(OPENRRC_SIDETONE_PADDLE | OPENRRC_SIDETONE_WINKEYER, env.sidetone_sources_get(env.ctx));
    CHECK(app_options_read_stored(&r->app, &stored));
    CHECK_EQ_INT(OPENRRC_SIDETONE_PADDLE | OPENRRC_SIDETONE_WINKEYER, stored.sidetone_sources);

    /* Read-only flash: returns false, running state still changes, stored record stays intact. */
    spi_flash_set_read_only(&r->app.flash, true);
    CHECK(!env.sidetone_sources_set(env.ctx, WEB_ST_KEY_INPUT));
    CHECK_EQ_INT(OPENRRC_SIDETONE_KEY_INPUT, env.sidetone_sources_get(env.ctx));
    CHECK(app_options_read_stored(&r->app, &stored));
    CHECK_EQ_INT(OPENRRC_SIDETONE_PADDLE | OPENRRC_SIDETONE_WINKEYER, stored.sidetone_sources);
    free(r);
}

static void test_ddns_slots_reach_flash(void)
{
    struct rig *r = make_rig_with_store(false);
    struct web_env env;
    char hosts[DDNS_SLOTS_COUNT][SETTINGS_DDNS_NAME_MAX + 1];

    r->app.flash.hal = (struct spi_flash_hal){0};
    spi_flash_construct(&r->app.flash, &chip_hal);
    port_web_env_fill(&env, &r->ctx);
    settings_set_string(&r->app.settings, SETTING_HOST_NAME_OWN, "one.example.com");
    CHECK_EQ_INT(-1, env.ddns_slots_get(env.ctx, hosts));
    CHECK_EQ_STR("", hosts[0]);
    CHECK_EQ_INT(DDNS_SLOTS_OK, env.ddns_slots_action(env.ctx, 'n', 0));
    CHECK_EQ_STR("", settings_get_string(&r->app.settings, SETTING_HOST_NAME_OWN));
    CHECK_EQ_INT(DDNS_SLOTS_OK, env.ddns_slots_action(env.ctx, 'u', 0));
    CHECK_EQ_INT(0, env.ddns_slots_get(env.ctx, hosts));
    CHECK_EQ_STR("one.example.com", hosts[0]);
    settings_set_string(&r->app.settings, SETTING_HOST_NAME_OWN, "two.example.com");
    spi_flash_set_read_only(&r->app.flash, true);        /* the live account cannot be kept: no switch */
    CHECK_EQ_INT(DDNS_SLOTS_FLASH_ERROR, env.ddns_slots_action(env.ctx, 'u', 0));
    CHECK_EQ_STR("two.example.com", settings_get_string(&r->app.settings, SETTING_HOST_NAME_OWN));
    spi_flash_set_read_only(&r->app.flash, false);
    CHECK_EQ_INT(DDNS_SLOTS_OK, env.ddns_slots_action(env.ctx, 'u', 0));
    CHECK_EQ_STR("one.example.com", settings_get_string(&r->app.settings, SETTING_HOST_NAME_OWN));
    CHECK_EQ_INT(DDNS_SLOTS_OK, env.ddns_slots_action(env.ctx, 'd', 0));
    CHECK_EQ_INT(-1, env.ddns_slots_get(env.ctx, hosts));
    CHECK_EQ_STR("", hosts[0]);
    CHECK_EQ_STR("two.example.com", hosts[1]);
    CHECK_EQ_INT(0, r->saves);                           /* the settings image is saved by Apply changes only */
    free(r);
}

int main(void)
{
    RUN(test_env_has_the_required_members);
    RUN(test_system_info_reports_unit_state);
    RUN(test_status_follows_call_state_and_ports);
    RUN(test_save_seals_and_restart_reaches_the_platform);
    RUN(test_system_info_uses_the_lease_when_known);
    RUN(test_backup_and_restore_of_the_openrrc_part);
    RUN(test_status_reads_counters_pins_ptt_and_nat);
    RUN(test_toggle_sip_asks_the_panel_to_connect);
    RUN(test_dyndns_status_and_code_come_from_the_client);
    RUN(test_status_shows_ping_watchdog_and_dns_text);
    RUN(test_profiles_names_and_actions_go_through_the_store);
    RUN(test_web_text_and_assets_are_wired);
    RUN(test_ddns_slots_reach_flash);
    RUN(test_sidetone_sources_save_only_openrrc_options);
    return test_report("port_web");
}
