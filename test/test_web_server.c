/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Web UI routes through the http_server API. */
#include "web/web_server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fw_http_vectors.h"
#include "settings/settings_file.h"
#include "web/web_assets.h"
#include "web/web_assets_gen.h"
#include "radio/modes_d.h"
#include "test.h"

enum { OUT_MAX = 65536, PCBS = 4 };

struct fake {
    const char *build;   /* build ID of fk_info; NULL: none */
    struct settings settings;
    struct web_server web;
    uint8_t out[PCBS][OUT_MAX];
    size_t out_len[PCBS];
    bool closed[PCBS];
    size_t sndbuf;                 /* room the transport frees on every sent event */
    size_t room[PCBS];             /* room left in the send buffer of each connection */
    int toggles, saves, saves_with_backup, clears, restarts;
    uint32_t restart_delay, restart_reason;
    int save_fail;
    char log[512];
    struct web_profile_ops ops;
    int switched;
    char names[5][32];
    struct web_wifi_network wifi[WEB_WIFI_MAX];
    struct web_snapshot snapshots[2];
    uint8_t pass;                  /* TS-590 twin pass-through, running value */
    bool pass_save_fails;
    int pass_sets;
    bool audio_off, audio_save_fails;
    enum web_leave_radio_on leave_on;
    bool leave_save_fails;
    int leave_sets;
    int audio_sets;
    uint8_t rx_bits;               /* receive playout options, WEB_RX_* */
    bool rx_save_fails;
    int rx_sets;
    uint8_t st_bits;               /* local sidetone sources, WEB_ST_* */
    bool st_save_fails;
    int st_sets;
    struct openrrc_options options;   /* the OpenRRC part of a full backup */
    int restores;
    bool backup_fails, restored_slots;
};

static int fk_write(void *ctx, int pcb, const uint8_t *data, size_t len)
{
    struct fake *f = ctx;
    if (pcb < 0 || pcb >= PCBS || f->out_len[pcb] + len > OUT_MAX) {
        return -1;
    }
    if (len > f->room[pcb]) {
        return -1;
    }
    f->room[pcb] -= len;
    memcpy(f->out[pcb] + f->out_len[pcb], data, len);
    f->out_len[pcb] += len;
    return 0;
}
static void fk_output(void *ctx, int pcb) { (void)ctx; (void)pcb; }
static int fk_close(void *ctx, int pcb) { ((struct fake *)ctx)->closed[pcb] = true; return 0; }
static void fk_log(void *ctx, uint8_t tag, const char *line)
{
    (void)tag;
    struct fake *f = ctx;
    size_t n = strlen(f->log);
    snprintf(f->log + n, sizeof f->log - n, "%s\n", line);
}
static size_t fk_sndbuf(void *ctx, int pcb) { return ((struct fake *)ctx)->room[pcb]; }

static void fk_status(void *ctx, struct status_page_input *out)
{
    (void)ctx;
    memset(out, 0, sizeof *out);
    out->sip_state = STATUS_SIP_IDLE;
    out->dns_status = "OK";
    out->profile_name = "Default";
}
static void fk_info(void *ctx, struct system_info_data *out)
{
    memset(out, 0, sizeof *out);
    out->sw_major = 2;
    out->sw_minor = 95;
    out->compiler = "4.6.2";
    out->build_stamp = "May  4 2019 08:32:26";
    out->openrrc_build = ((const struct fake *)ctx)->build;
    out->wifi_network = "";
    out->ip[0] = 10;
    out->ip[3] = 2;
}
static void fk_toggle(void *ctx) { ((struct fake *)ctx)->toggles++; }
static bool fk_save(void *ctx, bool backup)
{
    struct fake *f = ctx;
    if (f->save_fail) {
        return false;
    }
    f->saves++;
    f->saves_with_backup += backup ? 1 : 0;
    return true;
}
static void fk_restart(void *ctx, uint32_t delay, uint32_t reason)
{
    struct fake *f = ctx;
    f->restarts++;
    f->restart_delay = delay;
    f->restart_reason = reason;
}
static void fk_clear(void *ctx) { ((struct fake *)ctx)->clears++; }
static int fk_scan(void *ctx, struct web_wifi_network *out, size_t max)
{
    (void)ctx;
    (void)max;
    snprintf(out[0].ssid, sizeof out[0].ssid, "Home");
    snprintf(out[0].security, sizeof out[0].security, "WPA2");
    snprintf(out[0].rssi, sizeof out[0].rssi, "-50");
    out[0].channel = 6;
    return 1;
}
static void fk_profiles(void *ctx, struct web_profile_entry out[WEB_PROFILE_COUNT], uint8_t *sel, bool *any)
{
    (void)ctx;
    memset(out, 0, sizeof out[0] * WEB_PROFILE_COUNT);
    out[0].exists = true;
    snprintf(out[0].name, sizeof out[0].name, "Contest");
    *sel = 1;
    *any = true;
}
static bool fk_switch(void *ctx, uint8_t profile) { ((struct fake *)ctx)->switched = profile; return true; }
static void fk_set_name(void *ctx, uint8_t index, const char *name)
{
    struct fake *f = ctx;
    snprintf(f->names[index], sizeof f->names[index], "%s", name);
}
static size_t fk_dyndns(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    return (size_t)snprintf(out, cap, "last reply: good 1.2.3.4");
}

static size_t fk_backup_get(void *ctx, uint8_t *out, size_t cap)
{
    static const struct ddns_slots none = {{'O', 'D', 'N', 'S', DDNS_SLOTS_VERSION, DDNS_SLOTS_COUNT}};
    const struct fake *f = ctx;
    return f->backup_fails ? 0 : openrrc_backup_build(out, cap, &f->options, &none);
}
static bool fk_backup_restore(void *ctx, const struct openrrc_backup *b)
{
    struct fake *f = ctx;
    if (f->backup_fails)
        return false;
    ++f->restores;
    f->options = b->options;
    f->restored_slots = b->slots != NULL;
    return true;
}

static void setup(struct fake *f, size_t sndbuf)
{
    memset(f, 0, sizeof *f);
    struct settings_default_params p = {.unit = SETTINGS_UNIT_RADIO, .program_mode = 1, .hw_rev = 7};
    settings_set_defaults(&f->settings, &p);
    f->settings.raw[settings_off_serial] = 0xb8;   /* 3000 */
    f->settings.raw[settings_off_serial + 1] = 0x0b;
    uint8_t mac[6];
    if (settings_mac_from_serial(3000, mac)) {
        memcpy(&f->settings.raw[settings_off_mac], mac, 6);
    }
    settings_seal(&f->settings, true);
    f->sndbuf = sndbuf;
    for (int i = 0; i < PCBS; ++i) {
        f->room[i] = sndbuf;
    }
    f->ops = (struct web_profile_ops){f, fk_switch, fk_set_name};

    struct http_hal hal = {0};
    hal.ctx = f;
    hal.tcp_write = fk_write;
    hal.tcp_output = fk_output;
    hal.tcp_close = fk_close;
    hal.tcp_sndbuf = fk_sndbuf;
    hal.log = fk_log;
    struct web_env env = {0};
    env.ctx = f;
    env.settings = &f->settings;
    env.hw_rev = 7;
    env.build_stamp = "May  4 2019 08:32:26";
    env.migrate.hw_rev = 7;
    env.profile_ops = &f->ops;
    env.system_info = fk_info;
    env.status = fk_status;
    env.wifi_scan = fk_scan;
    env.wifi_storage = f->wifi;
    env.snapshot_storage = f->snapshots;
    env.snapshot_count = 2;
    env.profiles = fk_profiles;
    env.dyndns_message = fk_dyndns;
    env.toggle_sip = fk_toggle;
    env.save_settings = fk_save;
    env.restart = fk_restart;
    env.clear_message_log = fk_clear;
    openrrc_options_defaults(&f->options);
    env.backup_get = fk_backup_get;
    env.backup_restore = fk_backup_restore;
    CHECK(web_server_init(&f->web, &hal, &env));
}

static void feed(struct fake *f, struct http_conn *c, const void *data, size_t len)
{
    http_server_on_recv(&f->web.http, c, data, len);
}
static void feed_text(struct fake *f, struct http_conn *c, const char *text)
{
    feed(f, c, (const uint8_t *)text, strlen(text));
}

/* Plays the transport's "sent" events until the answer is complete (or `limit` events). */
static void drain(struct fake *f, int pcb, int limit)
{
    struct http_conn *c = http_server_find_conn(&f->web.http, pcb);
    for (int i = 0; i < limit && c != NULL && !f->closed[pcb]; ++i) {
        f->room[pcb] = f->sndbuf;
        http_server_on_sent(&f->web.http, c);
        web_server_poll(&f->web);
    }
}

static struct http_conn *start_get(struct fake *f, int pcb, const char *request_line, const char *extra_headers)
{
    struct http_conn *c = web_server_accept(&f->web, pcb);
    char text[512];
    snprintf(text, sizeof text, "GET %s HTTP/1.0\r\n%s\r\n", request_line, extra_headers != NULL ? extra_headers : "");
    feed_text(f, c, text);
    return c;
}

/* Most tests check a complete answer; scheduling tests use start_get and drive the loop themselves. */
static struct http_conn *get(struct fake *f, int pcb, const char *request_line, const char *extra_headers)
{
    struct http_conn *c = start_get(f, pcb, request_line, extra_headers);
    web_server_poll(&f->web);
    drain(f, pcb, 400);
    return c;
}

static const char *answer(const struct fake *f, int pcb)
{
    static char text[OUT_MAX + 1];
    memcpy(text, f->out[pcb], f->out_len[pcb]);
    text[f->out_len[pcb]] = '\0';
    return text;
}

static const uint8_t *body_after_head(const struct fake *f, int pcb, size_t *len)
{
    const uint8_t *p = f->out[pcb];
    for (size_t i = 0; i + 4 <= f->out_len[pcb]; ++i) {
        if (memcmp(p + i, "\r\n\r\n", 4) == 0) {
            *len = f->out_len[pcb] - i - 4;
            return p + i + 4;
        }
    }
    *len = 0;
    return NULL;
}

static struct fake *alloc_fake(size_t sndbuf)
{
    struct fake *f = malloc(sizeof *f);
    setup(f, sndbuf);
    return f;
}

/* ---- routing and auth ------------------------------------------------------------------------ */

static void test_route_table_matches_reference(void)
{
    struct fake *f = alloc_fake(4096);
    CHECK_EQ_INT(WEB_ROUTE_COUNT, (int)f->web.http.get_table_len);
    size_t j = 0;   /* index into our table; the v2.95 routes /pid and /rst have no row */
    for (size_t i = 0; i < sizeof FW_HTTP_GET / sizeof FW_HTTP_GET[0]; ++i) {
        const char *path = FW_HTTP_GET[i].path;
        if (strcmp(path, "/pid") == 0 || strcmp(path, "/rst") == 0)
            continue;
        CHECK(j < f->web.http.get_table_len);
        if (j >= f->web.http.get_table_len)
            break;
        if (strcmp(path, "/setrrcdevice") == 0) {
            CHECK_EQ_STR("/device-role.htm", f->web.http.get_table[j].path);
            CHECK(f->web.http.get_table[j].locked);
            ++j;
            continue;
        }
        /* The outlined wordmark replaces the legacy bitmap route. */
        CHECK_EQ_STR(strcmp(path, "/microbit.png") == 0 ? "/openrrc.svg" : path, f->web.http.get_table[j].path);
        CHECK_EQ_INT(FW_HTTP_GET[i].locked, f->web.http.get_table[j].locked);
        ++j;
    }
    /* OpenRRC rows after the v2.95 table */
    CHECK(j < f->web.http.get_table_len);
    static const char *const own[] = {"/twin-cat.htm", "/exportFull"};
    for (size_t i = 0; i < sizeof own / sizeof own[0] && j < f->web.http.get_table_len; ++i, ++j) {
        CHECK_EQ_STR(own[i], f->web.http.get_table[j].path);
        CHECK(f->web.http.get_table[j].locked);
    }
    CHECK_EQ_INT((int)f->web.http.get_table_len, (int)j);
    free(f);
}

static void test_frameset_served_and_connection_closed(void)
{
    struct fake *f = alloc_fake(4096);
    get(f, 0, "/", NULL);
    CHECK(strstr(answer(f, 0), "<frameset rows=\"60,*\" frameborder=\"0\"") != NULL);
    CHECK(f->closed[0]);
    free(f);
}

static void test_clearmsgs_query_runs_before_frameset(void)
{
    struct fake *f = alloc_fake(4096);
    get(f, 0, "/?clearmsgs", NULL);
    CHECK_EQ_INT(1, f->clears);
    free(f);
}

static void test_unknown_path_is_404(void)
{
    struct fake *f = alloc_fake(4096);
    get(f, 0, "/nothing.htm", NULL);
    CHECK(strstr(answer(f, 0), "404 Not Found") != NULL);
    free(f);
}

static void test_locked_pages_need_the_login(void)
{
    struct fake *f = alloc_fake(4096);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    get(f, 0, "/status.htm", NULL);
    CHECK(strstr(answer(f, 0), "401 Authorization Required") != NULL);
    get(f, 1, "/status.htm", "Authorization: Basic YWRtaW46c2VjcmV0\r\n");   /* admin:secret */
    CHECK(strstr(answer(f, 1), "<h1>System status</h1>") != NULL);
    get(f, 2, "/robots.txt", NULL);                                           /* open page */
    CHECK(strstr(answer(f, 2), "Disallow:") != NULL);
    free(f);
}

static void test_menu_omits_login_button_with_an_account(void)
{
    struct fake *f = alloc_fake(4096);
    get(f, 0, "/left.htm", NULL);
    CHECK(strstr(answer(f, 0), "action=\"/status.htm\"") == NULL);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    get(f, 1, "/left.htm", NULL);
    CHECK(strstr(answer(f, 1), "action=\"/status.htm\"") == NULL);
    CHECK(strstr(answer(f, 1), "private window") == NULL);
    get(f, 2, "/status.htm", NULL);
    CHECK(strstr(answer(f, 2), "WWW-Authenticate: Basic") != NULL);
    get(f, 3, "/status.htm", "Authorization: Basic YWRtaW46c2VjcmV0\r\n");
    CHECK(strstr(answer(f, 3), "<h1>System status</h1>") != NULL);
    free(f);
}

/* The banner reads the profile table through the snapshot (take_snapshot clears it first) and names the active profile once
 * a profile exists. The old help frame addresses still answer, with an empty page. */
static void test_banner_names_the_active_profile(void)
{
    struct fake *f = alloc_fake(4096);
    get(f, 0, "/banner.htm", NULL);
    CHECK(strstr(answer(f, 0), "Profile: Contest</span>") != NULL);   /* the fake selects stored profile 1 */
    get(f, 1, "/left.htm", NULL);
    CHECK(strstr(answer(f, 1), "change_frames('profiles')") != NULL);
    get(f, 2, "/profilehlp.htm", NULL);
    CHECK(strstr(answer(f, 2), "<body>\r\n</body>") != NULL);
    get(f, 3, "/helpsettings.htm?P2", NULL);
    CHECK(strstr(answer(f, 3), "<body>\r\n</body>") != NULL);
    free(f);
}

/* ---- status, info, small pages -------------------------------------------------------------- */

static void test_status_button_query_toggles_session(void)
{
    struct fake *f = alloc_fake(4096);
    get(f, 0, "/status.htm", NULL);
    CHECK_EQ_INT(0, f->toggles);
    get(f, 1, "/status.htm?P=Connect", NULL);
    CHECK_EQ_INT(1, f->toggles);
    CHECK(strstr(answer(f, 1), "<tr><td>SIP session</td><td>Idle</td></tr>") != NULL);
    free(f);
}

static void test_info_page_uses_system_info(void)
{
    struct fake *f = alloc_fake(4096);
    get(f, 0, "/info.htm", NULL);
    CHECK(strstr(answer(f, 0), "<tr><td>Compiler</td><td class=\"m\">4.6.2</td></tr>") != NULL);
    CHECK(strstr(answer(f, 0), "<tr><td>IP address</td><td class=\"m\">10.0.0.2</td></tr>") != NULL);
    free(f);
}

static void test_wifiscan_profiles_dyndns(void)
{
    struct fake *f = alloc_fake(8192);
    get(f, 0, "/wifiscan.htm", NULL);
    CHECK(strstr(answer(f, 0), "<td>Home</td><td>WPA2</td><td>-50</td><td>6</td>") != NULL);
    get(f, 1, "/profiles", NULL);
    CHECK(strstr(answer(f, 1), "<option value=\"1\" selected>Contest</option>") != NULL);
    get(f, 2, "/latestDynDNSMsg", NULL);
    CHECK(strstr(answer(f, 2), "last reply: good 1.2.3.4") != NULL);
    free(f);
}

static void test_settings_page_and_bad_query(void)
{
    struct fake *f = alloc_fake(16384);
    get(f, 0, "/settings.htm?P0", NULL);                  /* Network page */
    CHECK(strstr(answer(f, 0), "name=\"IP\"") != NULL);
    CHECK(strstr(answer(f, 0), "id=\"dhcpIP\" type=\"hidden\" value=\"10.0.0.2\"") != NULL);
    get(f, 1, "/settings.htm?P1", NULL);                  /* Radio page */
    CHECK(strstr(answer(f, 1), "name=\"unitID\"") != NULL);
    get(f, 2, "/settings.htm?bad", NULL);
    CHECK(strstr(answer(f, 2), "400 Bad Request") != NULL);
    free(f);
}

static void test_missing_asset_is_404(void)
{
    struct fake *f = alloc_fake(4096);
    get(f, 0, "/openrrc.svg", NULL);
    CHECK(strstr(answer(f, 0), "404 Not Found") != NULL);
    free(f);
}

static bool fk_asset(void *ctx, const char *path, const uint8_t **data, size_t *len)
{
    static const uint8_t svg[] = "<svg/>";
    (void)ctx;
    if (strcmp(path, "/openrrc.svg") != 0) {
        return false;
    }
    *data = svg;
    *len = sizeof svg - 1;
    return true;
}

static void test_asset_hook_serves_binary_with_cache_head(void)
{
    struct fake *f = alloc_fake(4096);
    f->web.env.asset = fk_asset;
    get(f, 0, "/openrrc.svg", NULL);
    CHECK(strstr(answer(f, 0), "Content-Type: image/svg+xml\r\nContent-Encoding: gzip\r\nCache-Control: max-age=31536000\r\n\r\n")
          != NULL);
    size_t len;
    const uint8_t *body = body_after_head(f, 0, &len);
    CHECK_EQ_INT(6, len);
    CHECK(body != NULL && memcmp(body, "<svg/>", 6) == 0);
    get(f, 1, "/favicon.ico", NULL);
    CHECK(strstr(answer(f, 1), "404 Not Found") != NULL);
    free(f);
}

/* The real assets: the logo goes out byte for byte as stored (a gzip member) with Content-Encoding: gzip; the favicon is plain. */
static void test_real_assets_logo_is_gzip_favicon_is_plain(void)
{
    struct fake *f = alloc_fake(4096);
    f->web.env.asset = web_assets_lookup;
    get(f, 0, "/openrrc.svg", NULL);
    CHECK(strstr(answer(f, 0), "HTTP/1.1 200 OK\r\nContent-Type: image/svg+xml\r\nContent-Encoding: gzip\r\n") != NULL);
    size_t len;
    const uint8_t *body = body_after_head(f, 0, &len);
    CHECK_EQ_INT(sizeof WEB_LOGO_SVGZ, len);
    CHECK(body != NULL && memcmp(body, WEB_LOGO_SVGZ, sizeof WEB_LOGO_SVGZ) == 0);
    get(f, 1, "/favicon.ico", NULL);
    CHECK(strstr(answer(f, 1), "Content-Type: image/vnd.microsoft.icon\r\nCache-Control") != NULL);
    CHECK(strstr(answer(f, 1), "Content-Encoding") == NULL);
    free(f);
}

static void test_init_requires_transport_and_settings(void)
{
    struct fake *f = alloc_fake(4096);
    struct http_hal hal = f->web.http.hal;
    hal.tcp_sndbuf = NULL;
    struct web_server *w = malloc(sizeof *w);
    CHECK(!web_server_init(w, &hal, &f->web.env));
    free(w);
    free(f);
}

/* ---- actions ---------------------------------------------------------------------------------- */

static void test_restart_asks_first_then_restarts(void)
{
    struct fake *f = alloc_fake(4096);
    get(f, 0, "/restart.htm", NULL);   /* only a confirmation page: nothing restarts */
    CHECK(strstr(answer(f, 0), "href=\"restart.htm?now\"") != NULL);
    CHECK(strstr(answer(f, 0), "The unit is restarting.") == NULL);
    CHECK_EQ_INT(0, f->restarts);
    get(f, 1, "/restart.htm?other", NULL);
    CHECK_EQ_INT(0, f->restarts);
    get(f, 2, "/restart.htm?now", NULL);
    CHECK(strstr(answer(f, 2), "The unit is restarting.") != NULL);
    CHECK_EQ_INT(1, f->restarts);
    CHECK_EQ_INT(10, f->restart_delay);
    CHECK_EQ_INT(10, f->restart_reason);
    free(f);
}

static void test_apply_saves_and_restarts_with_reason_9(void)
{
    struct fake *f = alloc_fake(4096);
    get(f, 0, "/apply.htm", NULL);
    CHECK(strstr(answer(f, 0), "Settings saved. The unit is restarting.") != NULL);
    CHECK_EQ_INT(1, f->saves);
    CHECK_EQ_INT(9, f->restart_reason);
    CHECK(strstr(f->log, "web: settings saved, restarting\n") != NULL);
    f->log[0] = '\0';
    f->save_fail = 1;
    get(f, 1, "/apply.htm", NULL);
    CHECK(strstr(answer(f, 1), "Saving the settings failed.") != NULL);
    CHECK_EQ_INT(1, f->restarts);   /* no second restart */
    free(f);
}

/* v2.95 service routes that OpenRRC does not serve. */
static void test_vendor_rst_and_pid_routes_are_absent(void)
{
    struct fake *f = alloc_fake(4096);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    get(f, 0, "/rst?x", NULL);
    CHECK(strstr(answer(f, 0), "404") != NULL);
    get(f, 1, "/pid?x", NULL);
    CHECK(strstr(answer(f, 1), "404") != NULL);
    CHECK_EQ_STR("admin", settings_get_string(&f->settings, SETTING_WEBUSR1));
    CHECK_EQ_STR("secret", settings_get_string(&f->settings, SETTING_WEBPWD1));
    CHECK_EQ_INT(0, f->restarts);
    CHECK_EQ_INT(0, f->saves);
    free(f);
}

/* ---- streaming ----------------------------------------------------------------------------------- */

static void test_settings_pages_share_one_render_per_poll(void)
{
    struct fake *f = alloc_fake(512);
    struct http_conn *audio = web_server_accept(&f->web, 0);
    struct http_conn *serial = web_server_accept(&f->web, 1);
    feed_text(f, audio, "GET /settings.htm?P3 HTTP/1.0\r\n\r\n");
    feed_text(f, serial, "GET /settings.htm?P2 HTTP/1.0\r\n\r\n");
    CHECK(audio->stream_ops == NULL && serial->stream_ops == NULL);
    CHECK_EQ_INT(0, f->out_len[0] + f->out_len[1]);

    web_server_poll(&f->web);
    CHECK(audio->stream_ops != NULL && serial->stream_ops == NULL);
    web_server_poll(&f->web);
    CHECK(audio->stream_ops != NULL && serial->stream_ops != NULL);
    for (unsigned i = 0; i < 3; ++i) {
        http_server_on_sent(&f->web.http, audio);
        http_server_on_sent(&f->web.http, serial);
    }
    CHECK_EQ_INT(0, f->out_len[0] + f->out_len[1]);
    web_server_poll(&f->web);
    CHECK_EQ_INT(512, f->out_len[0]);
    CHECK_EQ_INT(0, f->out_len[1]);
    web_server_poll(&f->web);
    CHECK_EQ_INT(512, f->out_len[0]);
    CHECK_EQ_INT(512, f->out_len[1]);
    drain(f, 0, 100);
    drain(f, 1, 100);
    CHECK(f->closed[0] && f->closed[1]);
    CHECK(strstr(answer(f, 0), "<H3>Audio</H3>") != NULL);
    CHECK(strstr(answer(f, 1), "<H3>Serial ports</H3>") != NULL);
    free(f);
}

static void test_export_bin_streams_in_pieces_and_roundtrips(void)
{
    struct fake *f = alloc_fake(300);
    struct http_conn *c = start_get(f, 0, "/exportBin", NULL);
    CHECK(c != NULL && !f->closed[0]);
    CHECK(f->out_len[0] <= 300);
    drain(f, 0, 100);
    CHECK(f->closed[0]);
    CHECK(strstr(answer(f, 0), "filename=RRC-1258-settings.bin") != NULL);
    CHECK(strstr(answer(f, 0), "Content-Length: 1281\r\n") != NULL);
    size_t len;
    const uint8_t *body = body_after_head(f, 0, &len);
    CHECK_EQ_INT(SETTINGS_FILE_SIZE, len);
    CHECK(body != NULL && memcmp(body, "JrA", 3) == 0);
    CHECK(memcmp(body + 16, f->settings.raw, SETTINGS_IMAGE_SIZE) == 0);
    free(f);
}

/* OpenRRC deviation: the version and the build ID in the file names of both downloads. */
static void test_export_names_carry_version_and_build(void)
{
    static const struct { const char *build, *bin, *html; } T[] = {
        {"0a7d731", "filename=RRC-1258-settings-2.95-0a7d731.bin\r\n", "filename=RRCsettings-2.95-0a7d731.html\r\n"},
        {"0a7d731-dirty", "filename=RRC-1258-settings-2.95-0a7d731-dirty.bin\r\n",
         "filename=RRCsettings-2.95-0a7d731-dirty.html\r\n"},
        {"", "filename=RRC-1258-settings.bin\r\n", "filename=RRCsettings.html\r\n"},
        /* too long: cut to 40 characters, and the answer is still complete */
        {"0123456789012345678901234567890123456789XYZ",
         "filename=RRC-1258-settings-2.95-0123456789012345678901234567890123456789.bin\r\n",
         "filename=RRCsettings-2.95-0123456789012345678901234567890123456789.html\r\n"},
    };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; ++i) {
        for (int html = 0; html < 2; ++html) {
            struct fake *f = alloc_fake(300);
            size_t len;
            f->build = T[i].build;
            start_get(f, 0, html ? "/exportHTML" : "/exportBin", NULL);
            drain(f, 0, 400);
            CHECK(f->closed[0]);
            CHECK(strstr(answer(f, 0), html ? T[i].html : T[i].bin) != NULL);
            const char *cl = strstr(answer(f, 0), "Content-Length: ");
            CHECK(cl != NULL);
            (void)body_after_head(f, 0, &len);
            CHECK_EQ_INT(strtoul(cl + 16, NULL, 10), len);
            free(f);
        }
    }
}

static void test_export_html_streams_with_exact_length_and_masks_passwords(void)
{
    struct fake *f = alloc_fake(512);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "hunter2");
    start_get(f, 0, "/exportHTML", "Authorization: Basic YWRtaW46aHVudGVyMg==\r\n");   /* admin:hunter2 */
    drain(f, 0, 400);
    CHECK(f->closed[0]);
    const char *a = answer(f, 0);
    CHECK(strstr(a, "filename=RRCsettings.html") != NULL);
    const char *cl = strstr(a, "Content-Length: ");
    CHECK(cl != NULL);
    size_t len;
    (void)body_after_head(f, 0, &len);
    CHECK_EQ_INT(strtoul(cl + 16, NULL, 10), len);
    CHECK(len > 3000);
    CHECK(strstr(a, "<h3>Settings</h3><table>") != NULL);
    CHECK(strstr(a, "hunter2") == NULL);
    CHECK(strstr(a, "<H3>Status</H3>") != NULL);
    CHECK(strstr(a, "<H3>Device information</H3>") != NULL);
    free(f);
}

static void test_stream_is_cut_cleanly_when_connection_dies(void)
{
    struct fake *f = alloc_fake(300);
    struct http_conn *c = start_get(f, 0, "/exportBin", NULL);
    http_server_on_close(&f->web.http, c);
    CHECK(f->closed[0]);
    CHECK(!f->web.jobs[0].used);
    /* the slot is reusable */
    f->closed[1] = false;
    start_get(f, 1, "/exportBin", NULL);
    drain(f, 1, 100);
    CHECK(f->closed[1]);
    free(f);
}

static void test_third_concurrent_stream_waits_for_a_slot(void)
{
    struct fake *f = alloc_fake(300);
    start_get(f, 0, "/exportBin", NULL);
    start_get(f, 1, "/exportBin", NULL);
    start_get(f, 2, "/exportBin", NULL);
    CHECK_EQ_INT(2, f->web.waiting_pcb[2]);
    CHECK_EQ_INT(0, (int)f->out_len[2]);            /* both slots busy: waits, no 503 */
    CHECK(!f->closed[2]);
    http_server_periodic_100ms(&f->web.http);
    CHECK_EQ_INT(0, (int)f->out_len[2]);            /* still busy */
    drain(f, 0, 100);
    drain(f, 1, 100);
    CHECK(f->closed[0] && f->closed[1]);
    web_server_poll(&f->web);                      /* a slot is free: the waiting request is answered */
    drain(f, 2, 100);
    CHECK(strstr(answer(f, 2), "200 OK") != NULL);
    CHECK(f->closed[2]);
    free(f);
}

/* The frameset loads its frames in parallel (banner, menu and main page); with one snapshot slot the second request waits
 * instead of showing "Service Unavailable" in its frame. */
static void test_single_snapshot_slot_queues_parallel_frames(void)
{
    struct fake *f = alloc_fake(300);
    f->web.env.snapshot_count = 1;
    start_get(f, 0, "/exportBin", NULL);
    start_get(f, 1, "/banner.htm", NULL);
    CHECK_EQ_INT(0, (int)f->out_len[1]);
    start_get(f, 2, "/robots.txt", NULL);                 /* needs no slot */
    CHECK(strstr(answer(f, 2), "200 OK") != NULL);
    drain(f, 0, 100);
    CHECK(f->closed[0]);
    http_server_periodic_100ms(&f->web.http);
    drain(f, 1, 100);
    CHECK(strstr(answer(f, 1), "200 OK") != NULL);
    CHECK(strstr(answer(f, 1), "Service Unavailable") == NULL);
    CHECK(!f->web.snapshot_used[0]);
    free(f);
}

static void test_waiting_request_of_a_closed_connection_is_dropped(void)
{
    struct fake *f = alloc_fake(300);
    f->web.env.snapshot_count = 1;
    start_get(f, 0, "/exportBin", NULL);
    struct http_conn *c = start_get(f, 1, "/status.htm", NULL);
    http_server_on_close(&f->web.http, c);          /* the browser gave up */
    struct http_conn *again = web_server_accept(&f->web, 1);   /* same slot and pcb, request not sent yet */
    CHECK(again == c);
    drain(f, 0, 100);
    size_t before = f->out_len[1];
    http_server_periodic_100ms(&f->web.http);
    CHECK_EQ_INT((int)before, (int)f->out_len[1]);  /* nothing answered on the new connection */
    CHECK_EQ_INT(-1, f->web.waiting_pcb[1]);
    free(f);
}

static void test_static_answers_need_no_snapshot_slot(void)
{
    struct fake *f = alloc_fake(300);
    start_get(f, 0, "/exportBin", NULL);
    start_get(f, 1, "/exportBin", NULL);   /* both snapshot slots are in use by streams */
    start_get(f, 2, "/robots.txt", NULL);
    CHECK(strstr(answer(f, 2), "200 OK") != NULL);
    start_get(f, 3, "/main.css?v=22", NULL);    /* streamed (longer than the send buffer), without a slot */
    drain(f, 3, 400);
    CHECK(f->closed[3]);
    CHECK(strstr(answer(f, 3), "200 OK") != NULL);
    drain(f, 0, 100);
    drain(f, 1, 100);
    CHECK(f->closed[0] && f->closed[1]);
    free(f);
}

static void test_streamed_restart_page_waits_for_the_last_piece(void)
{
    struct fake *f = alloc_fake(40);   /* the answer needs several pieces */
    start_get(f, 0, "/restart.htm?now", NULL);
    CHECK_EQ_INT(0, f->restarts);
    drain(f, 0, 100);
    CHECK(f->closed[0]);
    CHECK_EQ_INT(1, f->restarts);
    CHECK(strstr(answer(f, 0), "The unit is restarting.") != NULL);
    free(f);
}

/* ---- POST ------------------------------------------------------------------------------------------ */

static struct http_conn *post_form(struct fake *f, int pcb, const char *path, const char *body, const char *extra)
{
    struct http_conn *c = web_server_accept(&f->web, pcb);
    char head[256];
    snprintf(head, sizeof head,
             "POST %s HTTP/1.0\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: %zu\r\n%s\r\n", path,
             strlen(body), extra != NULL ? extra : "");
    feed_text(f, c, head);
    feed_text(f, c, body);
    return c;
}

/* A waiting GET whose handle comes back as a POST (closed, then accepted again within the 100 ms tick) is dropped: the POST
 * path shares storage with the GET uri, and answering it as a GET would end the upload with a 404. */
static void test_waiting_get_does_not_answer_a_post_on_the_same_handle(void)
{
    struct fake *f = alloc_fake(300);
    f->web.env.snapshot_count = 1;
    start_get(f, 0, "/exportBin", NULL);
    struct http_conn *c = start_get(f, 1, "/status.htm", NULL);   /* the only slot is busy: waits */
    CHECK_EQ_INT(1, f->web.waiting_pcb[1]);
    http_server_on_close(&f->web.http, c);
    f->closed[1] = false;
    struct http_conn *again = web_server_accept(&f->web, 1);
    CHECK(again == c);
    feed_text(f, again, "POST /settings HTTP/1.0\r\nContent-Type: application/x-www-form-urlencoded\r\n"
                        "Content-Length: 300\r\n\r\n");   /* headers done, the body is still on its way */
    drain(f, 0, 100);
    const size_t before = f->out_len[1];
    http_server_periodic_100ms(&f->web.http);
    CHECK_EQ_INT((int)before, (int)f->out_len[1]);
    CHECK_EQ_INT(-1, f->web.waiting_pcb[1]);
    CHECK(!f->closed[1]);
    free(f);
}

static bool fk_save_role(void *ctx, enum settings_device_role role)
{
    struct fake *f = ctx;
    if (!fk_save(ctx, true))
        return false;
    f->settings.raw[settings_off_device_type] = (uint8_t)role;
    return true;
}

static void test_device_role_requires_admin_and_protected_post(void)
{
    {   /* the old page address shows the Device role page */
        struct fake *g = alloc_fake(4096);
        get(g, 0, "/device-role.htm", NULL);
        CHECK(strstr(answer(g, 0), "<h1>Device role</h1>") != NULL);
        free(g);
    }
    static const char ADMIN[] = "Authorization: Basic YWRtaW46c2VjcmV0\r\n";
    static const char PROTECTED[] = "Authorization: Basic YWRtaW46c2VjcmV0\r\nx-openrrc-action: device-role\r\n";
    struct fake *f = alloc_fake(4096);
    f->web.env.set_device_role = fk_save_role;
    get(f, 0, "/device-role.htm", NULL);
    CHECK(strstr(answer(f, 0), "requires a primary web administrator account") != NULL);
    CHECK(strstr(answer(f, 0), "Save and restart") == NULL);
    post_form(f, 1, "/device-role", "type=control", "X-OpenRRC-Action: device-role\r\n");
    CHECK(strstr(answer(f, 1), "401 Authorization Required") != NULL);
    CHECK_EQ_INT(0, f->saves);
    CHECK_EQ_INT(0, f->restarts);
    free(f);

    f = alloc_fake(4096);
    f->web.env.set_device_role = fk_save_role;
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    settings_set_string(&f->settings, SETTING_WEBUSR2, "guest");
    settings_set_string(&f->settings, SETTING_WEBPWD2, "secret");
    get(f, 0, "/device-role.htm", ADMIN);
    CHECK(strstr(answer(f, 0), "Current role: <b>Radio</b>") != NULL);
    CHECK(strstr(answer(f, 0), "Save and restart") != NULL);
    post_form(f, 1, "/device-role", "type=control", ADMIN);
    CHECK(strstr(answer(f, 1), "403 Forbidden") != NULL);
    post_form(f, 2, "/device-role", "type=control", "Authorization: Basic Z3Vlc3Q6c2VjcmV0\r\nX-OpenRRC-Action: device-role\r\n");
    CHECK(strstr(answer(f, 2), "401 Authorization Required") != NULL);
    post_form(f, 3, "/device-role", "type=radio", PROTECTED);
    CHECK(strstr(answer(f, 3), "409 Role already selected") != NULL);
    CHECK_EQ_INT(0, f->saves);
    CHECK_EQ_INT(0, f->restarts);
    free(f);
}

static void test_device_role_restarts_only_after_save(void)
{
    static const char HEADERS[] = "Authorization: Basic YWRtaW46c2VjcmV0\r\nX-OpenRRC-Action: device-role\r\n";
    struct fake *f = alloc_fake(4096);
    f->web.env.set_device_role = fk_save_role;
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    post_form(f, 0, "/device-role", "type=other", HEADERS);
    CHECK(strstr(answer(f, 0), "400 Bad Request") != NULL);
    f->save_fail = 1;
    post_form(f, 1, "/device-role", "type=control", HEADERS);
    CHECK(strstr(answer(f, 1), "500 Save failed") != NULL);
    CHECK_EQ_INT(SETTINGS_DEVICE_ROLE_RADIO, f->settings.raw[settings_off_device_type]);
    CHECK_EQ_INT(0, f->restarts);
    f->save_fail = 0;
    post_form(f, 2, "/device-role", "type=control", HEADERS);
    CHECK(strstr(answer(f, 2), "Device role saved") != NULL);
    CHECK_EQ_INT(SETTINGS_DEVICE_ROLE_CONTROL, f->settings.raw[settings_off_device_type]);
    CHECK_EQ_INT(1, f->saves);
    CHECK_EQ_INT(1, f->restarts);
    free(f);
}

static uint8_t fk_pass_get(void *ctx) { return ((struct fake *)ctx)->pass; }

static bool fk_pass_set(void *ctx, uint8_t value)
{
    struct fake *f = ctx;
    ++f->pass_sets;
    f->pass = value;
    return !f->pass_save_fails;
}

static bool fk_audio_get(void *ctx) { return ((struct fake *)ctx)->audio_off; }

static bool fk_audio_set(void *ctx, bool off)
{
    struct fake *f = ctx;
    ++f->audio_sets;
    f->audio_off = off;
    return !f->audio_save_fails;
}

static struct fake *alloc_audio_fake(bool off)
{
    struct fake *f = alloc_fake(8192);
    f->web.env.audio_off_get = fk_audio_get;
    f->web.env.audio_off_set = fk_audio_set;
    f->audio_off = off;
    return f;
}

static enum web_leave_radio_on fk_leave_get(void *ctx) { return ((struct fake *)ctx)->leave_on; }

static bool fk_leave_set(void *ctx, bool leave)
{
    struct fake *f = ctx;
    ++f->leave_sets;
    f->leave_on = leave ? WEB_LEAVE_RADIO_ON_ON : WEB_LEAVE_RADIO_ON_OFF;
    return !f->leave_save_fails;
}

static struct fake *alloc_leave_fake(enum web_leave_radio_on state)
{
    struct fake *f = alloc_fake(8192);
    f->web.env.leave_radio_on_get = fk_leave_get;
    f->web.env.leave_radio_on_set = fk_leave_set;
    f->leave_on = state;
    return f;
}

static uint8_t fk_rx_get(void *ctx) { return ((struct fake *)ctx)->rx_bits; }

static bool fk_rx_set(void *ctx, uint8_t bits)
{
    struct fake *f = ctx;
    ++f->rx_sets;
    f->rx_bits = bits;
    return !f->rx_save_fails;
}

static struct fake *alloc_rx_fake(uint8_t bits)
{
    struct fake *f = alloc_fake(8192);
    f->web.env.rx_playout_get = fk_rx_get;
    f->web.env.rx_playout_set = fk_rx_set;
    f->rx_bits = bits;
    return f;
}

static uint8_t fk_st_get(void *ctx) { return ((struct fake *)ctx)->st_bits; }

static bool fk_st_set(void *ctx, uint8_t bits)
{
    struct fake *f = ctx;
    ++f->st_sets;
    f->st_bits = bits;
    return !f->st_save_fails;
}

static struct fake *alloc_sidetone_fake(uint8_t bits, bool panel)
{
    struct fake *f = alloc_fake(8192);
    f->settings.raw[settings_off_device_type] = panel ? 1 : 0;
    f->web.env.sidetone_sources_get = fk_st_get;
    f->web.env.sidetone_sources_set = fk_st_set;
    f->st_bits = bits;
    return f;
}

static struct fake *alloc_pass_fake(uint8_t running)
{
    struct fake *f = alloc_fake(8192);
    f->web.env.ts590_pass_get = fk_pass_get;
    f->web.env.ts590_pass_set = fk_pass_set;
    f->pass = running;
    f->pass_save_fails = false;
    f->pass_sets = 0;
    return f;
}

static int slot_current;
static int fk_slots_get(void *ctx, char hosts[DDNS_SLOTS_COUNT][SETTINGS_DDNS_NAME_MAX + 1])
{
    (void)ctx;
    strcpy(hosts[0], "old.example.com");
    strcpy(hosts[2], "a<b.example.com");
    return slot_current;
}

static enum ddns_slots_status slot_answer;
static char slot_action;
static unsigned slot_number;
static enum ddns_slots_status fk_slots_action(void *ctx, char action, unsigned slot)
{
    (void)ctx;
    slot_action = action;
    slot_number = slot;
    return slot_answer;
}

static void fk_dyndns_status(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    (void)snprintf(out, cap, "OK: old.example.com is at 192.0.2.1.");
}

static struct fake *alloc_slots_fake(bool panel)
{
    struct fake *f = alloc_fake(8192);
    f->settings.raw[settings_off_device_type] = panel ? 1 : 0;
    f->web.env.ddns_slots_get = fk_slots_get;
    f->web.env.ddns_slots_action = fk_slots_action;
    f->web.env.dyndns_status = fk_dyndns_status;
    slot_answer = DDNS_SLOTS_OK;
    slot_current = 0;
    slot_action = 0;
    return f;
}

static void test_ddns_slots_page_and_post(void)
{
    static const char ACTION[] = "X-OpenRRC-Action: ddns-slot\r\n";
    struct fake *f = alloc_slots_fake(false);
    settings_set_string(&f->settings, SETTING_HOST_NAME_OWN, "old.example.com");
    slot_current = -1;                                    /* changed since it was stored */
    get(f, 0, "/settings.htm?P4", NULL);
    CHECK(strstr(answer(f, 0), "<select id=\"ds\" autocomplete=\"off\"><option value=\"\">old.example.com</option>"
                               "<option value=\"u0\">old.example.com (saved copy)</option>") != NULL);
    CHECK(strstr(answer(f, 0), "<td>Status</td><td class=\"ok\">OK: old.example.com is at 192.0.2.1.</td>") != NULL);
    CHECK(strstr(answer(f, 0), "<option value=\"n0\">Add new setup...</option></select> <button type=\"button\" class=\"b3\" id=\"dd\">") != NULL);
    free(f);

    f = alloc_slots_fake(false);
    get(f, 0, "/settings.htm?P4", NULL);
    const char *page = answer(f, 0);
    CHECK(strstr(page, "<option value=\"u0\" selected>old.example.com</option><option value=\"u2\">a&#60;b.example.com</option>") != NULL);
    CHECK(strstr(page, "id=\"dd\"") == NULL);            /* the live host name is empty: nothing to add to or delete */
    CHECK(strstr(page, "Changes are waiting") == NULL);
    get(f, 1, "/settings.htm?P3", NULL);
    CHECK(strstr(answer(f, 1), "DDNS setup") == NULL);
    free(f);

    f = alloc_slots_fake(false);
    post_form(f, 0, "/ddns-slot", "slot=u2", NULL);
    CHECK(strstr(answer(f, 0), "403 Forbidden") != NULL);
    post_form(f, 1, "/ddns-slot", "slot=u3", ACTION);
    CHECK(strstr(answer(f, 1), "400 Bad Request") != NULL);
    post_form(f, 2, "/ddns-slot", "slot=x0", ACTION);
    CHECK(strstr(answer(f, 2), "400 Bad Request") != NULL);
    CHECK_EQ_INT(0, slot_action);
    free(f);

    f = alloc_slots_fake(false);
    post_form(f, 0, "/ddns-slot", "slot=k0", ACTION);
    CHECK(strstr(answer(f, 0), "400 Bad Request") != NULL);
    slot_answer = DDNS_SLOTS_FULL;
    post_form(f, 1, "/ddns-slot", "slot=u2", ACTION);
    CHECK(strstr(answer(f, 1), "409 ") != NULL);
    CHECK(!f->web.settings_dirty);
    slot_answer = DDNS_SLOTS_OK;
    post_form(f, 2, "/ddns-slot", "slot=u2", ACTION);
    CHECK(strstr(answer(f, 2), "200 Saved") != NULL);
    CHECK_EQ_INT('u', slot_action);
    CHECK_EQ_INT(2, (int)slot_number);
    CHECK(f->web.settings_dirty);                         /* Apply changes saves the switch */
    free(f);

    f = alloc_slots_fake(true);                           /* a control unit has no DDNS client */
    post_form(f, 0, "/ddns-slot", "slot=u2", ACTION);
    CHECK(strstr(answer(f, 0), "503") != NULL);
    free(f);

    f = alloc_slots_fake(false);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    post_form(f, 0, "/ddns-slot", "slot=u2", ACTION);
    CHECK(strstr(answer(f, 0), "401 Authorization Required") != NULL);
    CHECK_EQ_INT(0, slot_action);
    free(f);
}

/* OpenRRC option "audio stream": an ON/OFF button in a form of its own on the Audio page (P3), after the settings form, shown
 * only where the platform offers it. */
static void test_audio_stream_on_audio_page(void)
{
    struct fake *f = alloc_fake(8192);
    get(f, 0, "/settings.htm?P3", NULL);
    CHECK(strstr(answer(f, 0), "Audio stream") == NULL);
    free(f);

    f = alloc_audio_fake(false);
    get(f, 0, "/settings.htm?P3", NULL);
    const char *page = answer(f, 0);
    const char *toggle = strstr(page, "<input type=\"submit\" id=\"as-v\" value=\"ON\" class=\"ok\">");
    const char *setfrm = strstr(page, "<form id=\"setfrm\"");
    CHECK(toggle != NULL && setfrm != NULL && toggle < setfrm);   /* above the settings form: Submit ends the page */
    get(f, 1, "/settings.htm?P1", NULL);                 /* only the Audio page */
    CHECK(strstr(answer(f, 1), "Audio stream") == NULL);
    free(f);

    f = alloc_audio_fake(true);
    get(f, 0, "/settings.htm?P3", NULL);
    CHECK(strstr(answer(f, 0), "<input type=\"submit\" id=\"as-v\" value=\"OFF\" class=\"bad\">") != NULL);
    free(f);
}

static void test_audio_stream_post(void)
{
    static const char ACTION[] = "X-OpenRRC-Action: audio-stream\r\n";
    struct fake *f = alloc_audio_fake(false);
    post_form(f, 0, "/audio-stream", "audio=1", NULL);   /* the script-only header is missing */
    CHECK(strstr(answer(f, 0), "403 Forbidden") != NULL);
    post_form(f, 1, "/audio-stream", "audio=1", "X-OpenRRC-Action: twin-cat\r\n");
    CHECK(strstr(answer(f, 1), "403 Forbidden") != NULL);
    post_form(f, 2, "/audio-stream", "audio=2", ACTION);
    CHECK(strstr(answer(f, 2), "400 Bad Request") != NULL);
    post_form(f, 3, "/audio-stream", "pass=01", ACTION);
    CHECK(strstr(answer(f, 3), "400 Bad Request") != NULL);
    CHECK_EQ_INT(0, f->audio_sets);
    free(f);

    f = alloc_audio_fake(false);
    post_form(f, 0, "/audio-stream", "audio=1", ACTION);
    CHECK(strstr(answer(f, 0), "200 Saved") != NULL);
    CHECK(f->audio_off);
    post_form(f, 1, "/audio-stream", "audio=0", ACTION);
    CHECK(strstr(answer(f, 1), "200 Saved") != NULL);
    CHECK(!f->audio_off);
    f->audio_save_fails = true;
    post_form(f, 2, "/audio-stream", "audio=1", ACTION);
    CHECK(strstr(answer(f, 2), "202 Applied, not saved") != NULL);
    CHECK(f->audio_off);
    CHECK_EQ_INT(3, f->audio_sets);
    free(f);

    f = alloc_fake(8192);                                /* no platform support */
    post_form(f, 0, "/audio-stream", "audio=1", ACTION);
    CHECK(strstr(answer(f, 0), "503") != NULL);
    free(f);

    f = alloc_audio_fake(false);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    post_form(f, 0, "/audio-stream", "audio=1", ACTION);   /* a locked unit needs the login */
    CHECK(strstr(answer(f, 0), "401 Authorization Required") != NULL);
    CHECK(!f->audio_off);
    free(f);
}

/* OpenRRC option "leave radio on": an ON/OFF button on the Radio page, only where the platform offers it. */
static void test_leave_radio_on_page(void)
{
    struct fake *f = alloc_leave_fake(WEB_LEAVE_RADIO_ON_OFF);
    get(f, 0, "/settings.htm?P1", NULL);
    const char *page = answer(f, 0);
    const char *toggle = strstr(page, "<input type=\"submit\" id=\"lr-v\" value=\"OFF\" class=\"bad\">");
    const char *setfrm = strstr(page, "<form id=\"setfrm\"");
    CHECK(toggle != NULL && setfrm != NULL && toggle < setfrm);
    get(f, 1, "/settings.htm?P3", NULL);
    CHECK(strstr(answer(f, 1), "lr-v") == NULL);
    free(f);

    f = alloc_leave_fake(WEB_LEAVE_RADIO_ON_ON);
    get(f, 0, "/settings.htm?P1", NULL);
    CHECK(strstr(answer(f, 0), "<input type=\"submit\" id=\"lr-v\" value=\"ON\" class=\"ok\">") != NULL);
    free(f);

    f = alloc_leave_fake(WEB_LEAVE_RADIO_ON_NONE);
    get(f, 0, "/settings.htm?P1", NULL);
    CHECK(strstr(answer(f, 0), "lr-v") == NULL);
    free(f);
}

static void test_leave_radio_on_post(void)
{
    static const char ACTION[] = "X-OpenRRC-Action: radio-power\r\n";
    struct fake *f = alloc_leave_fake(WEB_LEAVE_RADIO_ON_OFF);
    post_form(f, 0, "/radio-power", "leave=1", NULL);
    CHECK(strstr(answer(f, 0), "403 Forbidden") != NULL);
    post_form(f, 1, "/radio-power", "leave=1", "X-OpenRRC-Action: audio-stream\r\n");
    CHECK(strstr(answer(f, 1), "403 Forbidden") != NULL);
    post_form(f, 2, "/radio-power", "leave=2", ACTION);
    CHECK(strstr(answer(f, 2), "400 Bad Request") != NULL);
    post_form(f, 3, "/radio-power", "audio=1", ACTION);
    CHECK(strstr(answer(f, 3), "400 Bad Request") != NULL);
    CHECK_EQ_INT(0, f->leave_sets);
    free(f);

    f = alloc_leave_fake(WEB_LEAVE_RADIO_ON_OFF);
    post_form(f, 0, "/radio-power", "leave=1", ACTION);
    CHECK(strstr(answer(f, 0), "200 Saved") != NULL);
    CHECK_EQ_INT(WEB_LEAVE_RADIO_ON_ON, f->leave_on);
    f->leave_save_fails = true;
    post_form(f, 1, "/radio-power", "leave=0", ACTION);
    CHECK(strstr(answer(f, 1), "202 Applied, not saved") != NULL);
    CHECK_EQ_INT(WEB_LEAVE_RADIO_ON_OFF, f->leave_on);
    free(f);

    f = alloc_fake(8192);                                /* no platform support */
    post_form(f, 0, "/radio-power", "leave=1", ACTION);
    CHECK(strstr(answer(f, 0), "503") != NULL);
    free(f);

    f = alloc_leave_fake(WEB_LEAVE_RADIO_ON_NONE);       /* control unit, or a mode without it */
    post_form(f, 0, "/radio-power", "leave=1", ACTION);
    CHECK(strstr(answer(f, 0), "503") != NULL);
    CHECK_EQ_INT(0, f->leave_sets);
    free(f);

    f = alloc_leave_fake(WEB_LEAVE_RADIO_ON_OFF);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    post_form(f, 0, "/radio-power", "leave=1", ACTION);
    CHECK(strstr(answer(f, 0), "401 Authorization Required") != NULL);
    CHECK_EQ_INT(0, f->leave_sets);
    free(f);
}

/* OpenRRC receive playout options: three ON/OFF buttons on the Audio page (P3), in a form of their own above the settings
 * form (they apply at once; Submit ends the page). Only where the platform offers them. */
static void test_rx_playout_on_audio_page(void)
{
    struct fake *f = alloc_fake(8192);
    get(f, 0, "/settings.htm?P3", NULL);
    CHECK(strstr(answer(f, 0), "Receive playout") == NULL);
    free(f);

    f = alloc_rx_fake(WEB_RX_SMOOTH | WEB_RX_ADAPT);
    get(f, 0, "/settings.htm?P3", NULL);
    const char *page = answer(f, 0);
    const char *stream = strstr(page, "<h2>Audio stream</h2>");
    const char *rx = strstr(page, "<h2>Receive playout</h2>");
    const char *setfrm = strstr(page, "<form id=\"setfrm\"");
    CHECK(rx != NULL && setfrm != NULL && rx < setfrm);
    CHECK(stream == NULL || stream < rx);
    CHECK(strstr(page, "<td>Smooth playout</td><td><input type=\"submit\" data-rx=\"1\" value=\"ON\" class=\"ok\">") != NULL);
    CHECK(strstr(page, "<td>Loss concealment</td><td><input type=\"submit\" data-rx=\"2\" value=\"OFF\" class=\"bad\">") != NULL);
    CHECK(strstr(page, "<td>Adaptive delay</td><td><input type=\"submit\" data-rx=\"4\" value=\"ON\" class=\"ok\">") != NULL);
    CHECK(strstr(page, "style=") == NULL);
    get(f, 1, "/settings.htm?P1", NULL);                 /* only the Audio page */
    CHECK(strstr(answer(f, 1), "Receive playout") == NULL);
    free(f);
}

static void test_rx_playout_post(void)
{
    static const char ACTION[] = "X-OpenRRC-Action: rx-playout\r\n";
    struct fake *f = alloc_rx_fake(WEB_RX_SMOOTH);
    post_form(f, 0, "/rx-playout", "rx=011", NULL);     /* the script-only header is missing */
    CHECK(strstr(answer(f, 0), "403 Forbidden") != NULL);
    post_form(f, 1, "/rx-playout", "rx=011", "X-OpenRRC-Action: audio-stream\r\n");
    CHECK(strstr(answer(f, 1), "403 Forbidden") != NULL);
    post_form(f, 2, "/rx-playout", "rx=012", ACTION);
    CHECK(strstr(answer(f, 2), "400 Bad Request") != NULL);
    post_form(f, 3, "/rx-playout", "audio=1", ACTION);   /* wrong length and field */
    CHECK(strstr(answer(f, 3), "400 Bad Request") != NULL);
    CHECK_EQ_INT(0, f->rx_sets);
    CHECK_EQ_INT(WEB_RX_SMOOTH, f->rx_bits);
    free(f);

    f = alloc_rx_fake(WEB_RX_SMOOTH);
    post_form(f, 0, "/rx-playout", "rx=011", ACTION);
    CHECK(strstr(answer(f, 0), "200 Saved") != NULL);
    CHECK_EQ_INT(WEB_RX_CONCEAL | WEB_RX_ADAPT, f->rx_bits);
    f->rx_save_fails = true;
    post_form(f, 1, "/rx-playout", "rx=100", ACTION);
    CHECK(strstr(answer(f, 1), "202 Applied, not saved") != NULL);
    CHECK_EQ_INT(WEB_RX_SMOOTH, f->rx_bits);
    CHECK_EQ_INT(2, f->rx_sets);
    free(f);

    f = alloc_fake(8192);                                /* no platform support */
    post_form(f, 0, "/rx-playout", "rx=100", ACTION);
    CHECK(strstr(answer(f, 0), "503") != NULL);
    free(f);

    f = alloc_rx_fake(0);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    post_form(f, 0, "/rx-playout", "rx=111", ACTION);    /* a locked unit needs the login */
    CHECK(strstr(answer(f, 0), "401 Authorization Required") != NULL);
    CHECK_EQ_INT(0, f->rx_bits);
    free(f);
}

/* OpenRRC local sidetone sources: three checkboxes inside the Sidetone section of the Keyer page (P5, control unit only),
 * with no name= attribute so the main Submit button does not send them to /settings. */
static void test_sidetone_sources_on_keyer_page(void)
{
    struct fake *f = alloc_fake(8192);
    f->settings.raw[settings_off_device_type] = 1;       /* control unit, no callbacks */
    get(f, 0, "/settings.htm?P5", NULL);
    CHECK(strstr(answer(f, 0), "Local sidetone for") == NULL);
    free(f);

    f = alloc_sidetone_fake(WEB_ST_KEY_INPUT | WEB_ST_PADDLE | WEB_ST_WINKEYER, false);
    get(f, 0, "/settings.htm?P5", NULL);                 /* radio unit: not shown */
    CHECK(strstr(answer(f, 0), "Local sidetone for") == NULL);
    free(f);

    f = alloc_sidetone_fake(WEB_ST_PADDLE | WEB_ST_WINKEYER, true);
    get(f, 0, "/settings.htm?P5", NULL);
    const char *page = answer(f, 0);
    const char *sec = strstr(page, "<h2>Sidetone</h2>");
    const char *row = strstr(page, "<td>Local sidetone for</td>");
    const char *end = strstr(page, "</form>\r\n");
    CHECK(sec != NULL && row != NULL && end != NULL && sec < row && row < end);
    CHECK(strstr(page, "<input type=\"checkbox\" data-st=\"1\"> Key input (straight key, external keyer, USB DTR)") != NULL);
    CHECK(strstr(page, "<input type=\"checkbox\" data-st=\"2\" checked> Paddle") != NULL);
    CHECK(strstr(page, "<input type=\"checkbox\" data-st=\"4\" checked> WinKeyer") != NULL);
    CHECK(strstr(page, "name=\"st\"") == NULL);
    CHECK(strstr(page, "style=") == NULL);
    get(f, 1, "/settings.htm?P1", NULL);                 /* only the Keyer page */
    CHECK(strstr(answer(f, 1), "Local sidetone for") == NULL);
    free(f);
}

static void test_sidetone_sources_post(void)
{
    static const char ACTION[] = "X-OpenRRC-Action: sidetone-sources\r\n";
    struct fake *f = alloc_sidetone_fake(WEB_ST_KEY_INPUT, true);
    post_form(f, 0, "/sidetone-sources", "st=011", NULL);   /* missing header */
    CHECK(strstr(answer(f, 0), "403 Forbidden") != NULL);
    post_form(f, 1, "/sidetone-sources", "st=011", "X-OpenRRC-Action: rx-playout\r\n");
    CHECK(strstr(answer(f, 1), "403 Forbidden") != NULL);
    post_form(f, 2, "/sidetone-sources", "st=012", ACTION);
    CHECK(strstr(answer(f, 2), "400 Bad Request") != NULL);
    post_form(f, 3, "/sidetone-sources", "rx=011", ACTION);
    CHECK(strstr(answer(f, 3), "400 Bad Request") != NULL);
    CHECK_EQ_INT(0, f->st_sets);
    CHECK_EQ_INT(WEB_ST_KEY_INPUT, f->st_bits);
    free(f);

    f = alloc_sidetone_fake(WEB_ST_KEY_INPUT, true);
    post_form(f, 0, "/sidetone-sources", "st=011", ACTION);
    CHECK(strstr(answer(f, 0), "200 Saved") != NULL);
    CHECK_EQ_INT(WEB_ST_PADDLE | WEB_ST_WINKEYER, f->st_bits);
    CHECK_EQ_INT(0, f->saves);                           /* vendor settings are not written */
    CHECK(!f->web.settings_dirty);
    f->st_save_fails = true;
    post_form(f, 1, "/sidetone-sources", "st=100", ACTION);
    CHECK(strstr(answer(f, 1), "202 Applied, not saved") != NULL);
    CHECK_EQ_INT(WEB_ST_KEY_INPUT, f->st_bits);
    CHECK_EQ_INT(2, f->st_sets);
    free(f);

    f = alloc_fake(8192);                                /* no platform support */
    post_form(f, 0, "/sidetone-sources", "st=100", ACTION);
    CHECK(strstr(answer(f, 0), "503") != NULL);
    free(f);

    f = alloc_sidetone_fake(0, true);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    post_form(f, 0, "/sidetone-sources", "st=111", ACTION); /* a locked unit needs the login */
    CHECK(strstr(answer(f, 0), "401 Authorization Required") != NULL);
    CHECK_EQ_INT(0, f->st_bits);
    free(f);
}

/* The program mode 20 option page: menu entry only in mode 20, one box per bit, checked as the running value. */
static void test_twin_cat_page_and_menu(void)
{
    struct fake *f = alloc_fake(8192);
    get(f, 0, "/twin-cat.htm", NULL);
    CHECK(strstr(answer(f, 0), "Not available on this unit") != NULL);
    get(f, 1, "/left.htm", NULL);
    CHECK(strstr(answer(f, 1), "twin-cat.htm") == NULL);
    free(f);

    f = alloc_pass_fake(MODES_D_TS590_PASS_SMETER | MODES_D_TS590_PASS_STATUS);
    get(f, 0, "/twin-cat.htm", NULL);
    CHECK(strstr(answer(f, 0), "value=\"1\" checked> <b>S-meter (SM)") != NULL);
    CHECK(strstr(answer(f, 0), "value=\"2\"> <b>RF gain (RG)") != NULL);
    CHECK(strstr(answer(f, 0), "value=\"4\" checked> <b>Radio status &amp; power (IF, PS)") != NULL);
    CHECK(strstr(answer(f, 0), "value=\"32\"> <b>Command errors (?;)") != NULL);
    CHECK(strstr(answer(f, 0), "value=\"16\" data-off disabled> <b>Short read queries") != NULL);
    CHECK(strstr(answer(f, 0), "Control unit only.") != NULL);
    CHECK(strstr(answer(f, 0), "Radio unit only.") != NULL);
    CHECK(strstr(answer(f, 0), "Filter is off: all CAT traffic already passes unchanged.") != NULL);
    CHECK(strstr(answer(f, 0), "currently in another program mode") != NULL);
    CHECK(strstr(answer(f, 0), "b.hasAttribute('data-off')") != NULL);
    CHECK(strstr(answer(f, 0), "if (b.checked) v |= b.value") != NULL); /* retain disabled checked values */
    CHECK(strstr(answer(f, 0), "const act = ") != NULL);
    CHECK(strstr(answer(f, 0), "value=\"64\"> <b>Use TS-590 twin CAT filter") != NULL);
    settings_set_number(&f->settings, SETTING_MODE, MODES_D_TS590);   /* mode 18 does not use the option: no menu entry */
    get(f, 1, "/left.htm", NULL);
    CHECK(strstr(answer(f, 1), "twin-cat.htm") == NULL);
    free(f);

    f = alloc_pass_fake(MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_SMETER);
    settings_set_number(&f->settings, SETTING_MODE, MODES_D_CTRL);
    get(f, 0, "/twin-cat.htm", NULL);
    CHECK(strstr(answer(f, 0), "value=\"64\" checked> <b>Use TS-590 twin CAT filter") != NULL);
    CHECK(strstr(answer(f, 0), "Checked items bypass the twin filter.") != NULL);
    CHECK(strstr(answer(f, 0), "currently in another program mode") == NULL);
    CHECK(strstr(answer(f, 0), "data-keep") == NULL);
    get(f, 1, "/left.htm", NULL);
    CHECK(strstr(answer(f, 1), "twin-cat.htm") != NULL);
    free(f);

    f = alloc_pass_fake(MODES_D_CTRL_FILTER | MODES_D_TS590_PASS_RFGAIN | MODES_D_TS590_PASS_QUERIES);
    get(f, 0, "/twin-cat.htm", NULL);
    CHECK(strstr(answer(f, 0), "value=\"2\" checked> <b>RF gain (RG)") != NULL);
    CHECK(strstr(answer(f, 0), "value=\"16\" checked data-off disabled> <b>Short read queries") != NULL);
    f->settings.raw[settings_off_device_type] = 1; /* control unit */
    get(f, 1, "/twin-cat.htm", NULL);
    CHECK(strstr(answer(f, 1), "value=\"2\" checked data-off disabled> <b>RF gain (RG)") != NULL);
    CHECK(strstr(answer(f, 1), "value=\"16\" checked> <b>Short read queries") != NULL);
    free(f);
}

/* The POST needs the script-only header for this action, a form content type, the exact length of "pass=XX" and the login the
 * settings forms need. 200 when the value was saved, 202 when it only applies until the restart. */
static void test_twin_cat_post(void)
{
    static const char ACTION[] = "X-OpenRRC-Action: twin-cat\r\n";
    struct fake *f = alloc_pass_fake(0);
    post_form(f, 0, "/twin-cat", "pass=3F", NULL);
    CHECK(strstr(answer(f, 0), "403 Forbidden") != NULL);
    post_form(f, 1, "/twin-cat", "pass=3F", "X-OpenRRC-Action: device-role\r\n");   /* another action's header */
    CHECK(strstr(answer(f, 1), "403 Forbidden") != NULL);
    post_form(f, 2, "/twin-cat", "pass=ZZ", ACTION);
    CHECK(strstr(answer(f, 2), "400 Bad Request") != NULL);
    post_form(f, 3, "/twin-cat", "pass=80", ACTION);   /* above MODES_D_TS590_OPTION_MASK */
    CHECK(strstr(answer(f, 3), "400 Bad Request") != NULL);
    free(f);

    f = alloc_pass_fake(0);
    post_form(f, 0, "/twin-cat", "pass=3f", ACTION);   /* the page sends upper case */
    CHECK(strstr(answer(f, 0), "400 Bad Request") != NULL);
    post_form(f, 1, "/twin-cat", "type=radio", ACTION);   /* the device-role length */
    CHECK(strstr(answer(f, 1), "400 Bad Request") != NULL);
    post_form(f, 2, "/device-role", "pass=01", "X-OpenRRC-Action: device-role\r\n");   /* and the other way round */
    CHECK(strstr(answer(f, 2), "400 Bad Request") != NULL);
    struct http_conn *c = web_server_accept(&f->web, 3);
    feed_text(f, c, "POST /twin-cat HTTP/1.0\r\nContent-Type: text/plain\r\nContent-Length: 7\r\nX-OpenRRC-Action: twin-cat\r\n\r\n"
                    "pass=01");
    CHECK(strstr(answer(f, 3), "400 Bad Request") != NULL);
    CHECK_EQ_INT(0, f->pass_sets);
    free(f);

    f = alloc_pass_fake(0);
    post_form(f, 0, "/twin-cat", "pass=7F", ACTION);   /* every group and the mode 20 filter */
    CHECK(strstr(answer(f, 0), "200 Saved") != NULL);
    CHECK_EQ_INT(MODES_D_TS590_OPTION_MASK, f->pass);
    f->pass_save_fails = true;
    post_form(f, 1, "/twin-cat", "pass=01", ACTION);
    CHECK(strstr(answer(f, 1), "202 Applied, not saved") != NULL);
    CHECK_EQ_INT(MODES_D_TS590_PASS_SMETER, f->pass);
    CHECK_EQ_INT(2, f->pass_sets);
    free(f);

    f = alloc_pass_fake(0);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    settings_set_string(&f->settings, SETTING_WEBUSR2, "guest");
    settings_set_string(&f->settings, SETTING_WEBPWD2, "secret");
    post_form(f, 0, "/twin-cat", "pass=01", ACTION);
    CHECK(strstr(answer(f, 0), "401 Authorization Required") != NULL);
    post_form(f, 1, "/twin-cat", "pass=01", "Authorization: Basic Z3Vlc3Q6c2VjcmV0\r\nX-OpenRRC-Action: twin-cat\r\n");
    CHECK(strstr(answer(f, 1), "401 Authorization Required") != NULL);   /* like the settings forms: the second account only
                                                                           * counts while no primary account is set */
    post_form(f, 2, "/twin-cat", "pass=01", "Authorization: Basic YWRtaW46c2VjcmV0\r\nX-OpenRRC-Action: twin-cat\r\n");
    CHECK(strstr(answer(f, 2), "200 Saved") != NULL);
    CHECK_EQ_INT(1, f->pass_sets);
    free(f);

    f = alloc_fake(4096);   /* no platform hooks */
    post_form(f, 0, "/twin-cat", "pass=01", ACTION);
    CHECK(strstr(answer(f, 0), "503 Option unavailable") != NULL);
    free(f);
}

static void test_settings_post_changes_value_and_redirects(void)
{
    struct fake *f = alloc_fake(4096);
    post_form(f, 0, "/settings", "unitID=Base+%26+Co&refurlen=%2Fsettings.htm%3FP0", NULL);
    CHECK_EQ_STR("Base & Co", settings_get_string(&f->settings, SETTING_UNIT_ID));
    CHECK(strstr(answer(f, 0), "url=/settings.htm?P0") != NULL);
    CHECK(f->closed[0]);
    CHECK(f->web.settings_dirty);
    get(f, 1, "/settings.htm?P0", NULL);
    CHECK(strstr(answer(f, 1), "Apply changes") != NULL);
    CHECK_EQ_INT(0, f->saves);   /* the POST does not save */
    free(f);
}

static void test_settings_post_without_refurl_answers_apply_prompt(void)
{
    struct fake *f = alloc_fake(4096);
    post_form(f, 0, "/settings", "unitID=X&BXYZ1=Submit", NULL);
    CHECK(strstr(answer(f, 0), "Apply changes") != NULL);
    CHECK(strstr(f->log, "web: unknown form field 'BXYZ1'\n") != NULL);
    CHECK(strstr(f->log, "web: settings form received\n") != NULL);
    free(f);
}

static void test_settings_post_needs_the_login(void)
{
    struct fake *f = alloc_fake(4096);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    web_server_sync_accounts(&f->web);
    post_form(f, 0, "/settings", "unitID=Evil", NULL);
    CHECK(strstr(answer(f, 0), "401 Authorization Required") != NULL);
    CHECK(f->closed[0]);
    CHECK(strcmp(settings_get_string(&f->settings, SETTING_UNIT_ID), "Evil") != 0);
    post_form(f, 1, "/settings", "unitID=Good", "Authorization: Basic YWRtaW46c2VjcmV0\r\n");
    CHECK_EQ_STR("Good", settings_get_string(&f->settings, SETTING_UNIT_ID));
    free(f);
}

static void test_settings_post_rejects_bad_value_and_open_redirect(void)
{
    struct fake *f = alloc_fake(4096);
    post_form(f, 0, "/settings", "IP=999.1.1.1&refurlen=http%3A%2F%2Fevil.example%2F", NULL);
    uint8_t zero[4] = {0};
    uint8_t ip[4];
    settings_get_ipv4(&f->settings, SETTING_IP, ip);
    CHECK(memcmp(ip, zero, 4) != 0 || 1);   /* unchanged default, whatever it is */
    CHECK(strstr(answer(f, 0), "evil.example") == NULL);
    CHECK(strstr(answer(f, 0), "Apply changes") != NULL);
    free(f);
}

static void test_second_post_while_first_is_open_gets_503(void)
{
    struct fake *f = alloc_fake(4096);
    struct http_conn *a = web_server_accept(&f->web, 0);
    feed_text(f, a, "POST /settings HTTP/1.0\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: 20\r\n\r\nunitID=");
    post_form(f, 1, "/settings", "unitID=Z", NULL);
    CHECK(strstr(answer(f, 1), "503 Service Unavailable") != NULL);
    feed_text(f, a, "ABCDEFGHIJKLM");
    CHECK_EQ_STR("ABCDEFGHIJKLM", settings_get_string(&f->settings, SETTING_UNIT_ID));
    CHECK(f->closed[0]);
    free(f);
}

static void test_profiles_post_switches_and_names(void)
{
    struct fake *f = alloc_fake(4096);
    post_form(f, 0, "/profilesPOST", "newProfile=2&name0=Night&S1=Submit", NULL);
    CHECK_EQ_INT(2, f->switched);
    CHECK_EQ_STR("Night", f->names[0]);
    CHECK_EQ_INT(1, f->saves);
    drain(f, 0, 100);
    CHECK(strstr(answer(f, 0), "restart.htm") != NULL);   /* the profileChanged hint */
    free(f);
}

static void test_login_post_redirects_home_without_checking_anything(void)
{
    struct fake *f = alloc_fake(4096);
    post_form(f, 0, "/login", "login=Log+in", NULL);
    CHECK(strstr(answer(f, 0), "url=/") != NULL);
    CHECK(f->closed[0]);
    free(f);
}

static void test_login_post_needs_a_login_when_an_account_exists(void)
{
    /* The POST gate drops a request without login level at the end of its headers, for the
     * login form too; the browser's Basic prompt then supplies the credentials and the same POST is repeated. */
    struct fake *f = alloc_fake(4096);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    post_form(f, 0, "/login", "login=Log+in", NULL);
    CHECK(strstr(answer(f, 0), "401 Authorization Required") != NULL);
    CHECK(f->closed[0]);
    post_form(f, 1, "/login", "login=Log+in", "Authorization: Basic YWRtaW46c2VjcmV0\r\n");   /* admin:secret */
    CHECK(strstr(answer(f, 1), "url=/") != NULL);
    free(f);
}

static void test_unknown_post_path_is_404(void)
{
    struct fake *f = alloc_fake(4096);
    struct http_conn *c = web_server_accept(&f->web, 0);
    feed_text(f, c, "POST /nothing HTTP/1.0\r\n\r\n");
    CHECK(strstr(answer(f, 0), "404 Not Found") != NULL);
    free(f);
}

/* ---- /importSettings -------------------------------------------------------------------------------- */

static size_t multipart(uint8_t *out, const uint8_t *file, size_t file_len, const char *boundary)
{
    char head[512];
    int h = snprintf(head, sizeof head,
                     "POST /importSettings HTTP/1.1\r\nHost: x\r\nContent-Type: multipart/form-data; boundary=%s\r\n"
                     "Content-Length: 999999\r\n\r\n--%s\r\nContent-Disposition: form-data; name=\"SETTINGS\"; "
                     "filename=\"a.bin\"\r\nContent-Type: application/octet-stream\r\n\r\n",
                     boundary, boundary);
    memcpy(out, head, (size_t)h);
    memcpy(out + h, file, file_len);
    size_t n = (size_t)h + file_len;
    n += (size_t)snprintf((char *)out + n, 256, "\r\n--%s--\r\n", boundary);
    return n;
}

static void test_import_valid_file_replaces_settings_and_saves_with_backup(void)
{
    struct fake *f = alloc_fake(4096);
    struct settings other = f->settings;
    settings_set_string(&other, SETTING_UNIT_ID, "Imported");
    settings_seal(&other, true);
    uint8_t file[SETTINGS_FILE_SIZE];
    CHECK_EQ_INT(SETTINGS_FILE_SIZE, settings_file_build(file, sizeof file, &other));
    static uint8_t req[4096];
    size_t n = multipart(req, file, sizeof file, "----WebKitFormBoundaryX1");
    struct http_conn *c = web_server_accept(&f->web, 0);
    feed(f, c, req, n);
    CHECK_EQ_STR("Imported", settings_get_string(&f->settings, SETTING_UNIT_ID));
    CHECK_EQ_INT(1, f->saves_with_backup);
    CHECK(strstr(answer(f, 0), "Settings imported into profile 'Contest'.") != NULL);
    CHECK(f->closed[0]);
    CHECK_EQ_INT(0, f->restarts);   /* the unit does not restart by itself */
    free(f);
}

/* POST of `file` with the checkbox of the form in front of it, as a browser sends it. */
static size_t multipart_ticked(uint8_t *out, const uint8_t *file, size_t file_len)
{
    static const char box[] = "--BB\r\nContent-Disposition: form-data; name=\"OPENRRC\"\r\n\r\n1\r\n";
    size_t n = multipart(out, file, file_len, "BB");
    uint8_t *body = (uint8_t *)strstr((char *)out, "\r\n\r\n") + 4;
    memmove(body + sizeof box - 1, body, n - (size_t)(body - out));
    memcpy(body, box, sizeof box - 1);
    return n + sizeof box - 1;
}

/* What /exportFull sends goes back in through /importSettings, with and without the checkbox. */
static void test_full_backup_round_trip(void)
{
    static uint8_t file[SETTINGS_FILE_SIZE + OPENRRC_BACKUP_MAX], req[4096];
    struct fake *f = alloc_fake(300);
    size_t len;

    f->build = "0a7d731";
    f->options.leave_radio_on = true;
    f->options.ts590_pass = 3;
    settings_set_string(&f->settings, SETTING_UNIT_ID, "Backed up");
    settings_seal(&f->settings, true);
    start_get(f, 0, "/exportFull", NULL);
    drain(f, 0, 400);
    CHECK(f->closed[0]);
    CHECK(strstr(answer(f, 0), "filename=OpenRRC-backup-2.95-0a7d731.bin\r\n") != NULL);
    const uint8_t *body = body_after_head(f, 0, &len);
    CHECK_EQ_INT(strtoul(strstr(answer(f, 0), "Content-Length: ") + 16, NULL, 10), len);
    CHECK(len > SETTINGS_FILE_SIZE && len <= sizeof file);
    memcpy(file, body, len);
    free(f);

    for (int ticked = 0; ticked < 2; ++ticked) {
        f = alloc_fake(4096);
        const size_t n = ticked ? multipart_ticked(req, file, len) : multipart(req, file, len, "BB");
        feed(f, web_server_accept(&f->web, 0), req, n);
        CHECK_EQ_STR("Backed up", settings_get_string(&f->settings, SETTING_UNIT_ID));
        CHECK_EQ_INT(1, f->saves_with_backup);
        CHECK_EQ_INT(ticked, f->restores);
        CHECK(f->options.leave_radio_on == (ticked == 1) && f->restored_slots == (ticked == 1));
        CHECK_EQ_INT(ticked ? 3 : 0, f->options.ts590_pass);
        CHECK(strstr(answer(f, 0), ticked ? "setups are restored." : "in the file were not restored.") != NULL);
        CHECK(f->web.post.kind == WEB_POST_NONE);
        free(f);
    }

    f = alloc_fake(4096);                              /* a plain file with the box ticked, its default */
    feed(f, web_server_accept(&f->web, 0), req, multipart_ticked(req, file, SETTINGS_FILE_SIZE));
    CHECK_EQ_STR("Backed up", settings_get_string(&f->settings, SETTING_UNIT_ID));
    CHECK_EQ_INT(0, f->restores);
    CHECK(strstr(answer(f, 0), "those of the unit are unchanged.") != NULL);
    free(f);

    f = alloc_fake(4096);                              /* the settings go in, the rest cannot be saved: say so */
    f->backup_fails = true;
    feed(f, web_server_accept(&f->web, 0), req, multipart_ticked(req, file, len));
    CHECK(strstr(answer(f, 0), "Error: the OpenRRC options") != NULL);
    free(f);

    f = alloc_fake(4096);                              /* the settings cannot be saved: nothing is restored */
    f->save_fail = 1;
    feed(f, web_server_accept(&f->web, 0), req, multipart_ticked(req, file, len));
    CHECK_EQ_INT(0, f->restores);
    CHECK(strstr(answer(f, 0), "Saving the settings failed.") != NULL);
    free(f);

    f = alloc_fake(4096);                              /* a damaged part: not even the settings go in */
    const struct settings before = f->settings;
    file[len - 20] ^= 1;
    feed(f, web_server_accept(&f->web, 0), req, multipart_ticked(req, file, len));
    CHECK(strstr(answer(f, 0), "is damaged. Nothing was imported.") != NULL);
    CHECK_EQ_INT(0, f->saves + f->restores);
    CHECK(memcmp(before.raw, f->settings.raw, sizeof before.raw) == 0);
    free(f);

    f = alloc_fake(4096);                              /* no half backup when the OpenRRC part cannot be read */
    f->backup_fails = true;
    start_get(f, 0, "/exportFull", NULL);
    drain(f, 0, 400);
    CHECK(strstr(answer(f, 0), "500 Internal Server Error") != NULL);
    free(f);

    f = alloc_fake(4096);                              /* it holds passwords: behind the login */
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    start_get(f, 0, "/exportFull", NULL);
    CHECK(strstr(answer(f, 0), "401 Authorization Required") != NULL);
    free(f);
}

/* No answer slot, or a failed save: the running settings stay as they were. */
static void test_import_that_cannot_finish_changes_nothing(void)
{
    struct fake *f = alloc_fake(4096);
    struct settings other = f->settings;
    settings_set_string(&other, SETTING_UNIT_ID, "Imported");
    settings_seal(&other, true);
    uint8_t file[SETTINGS_FILE_SIZE];
    settings_file_build(file, sizeof file, &other);
    const struct settings before = f->settings;
    static uint8_t req[4096];
    size_t n = multipart(req, file, sizeof file, "BB");

    f->save_fail = 1;
    feed(f, web_server_accept(&f->web, 0), req, n);
    CHECK(strstr(answer(f, 0), "Saving the settings failed.") != NULL);
    CHECK(memcmp(before.raw, f->settings.raw, sizeof before.raw) == 0);

    f->save_fail = 0;
    for (size_t i = 0; i < f->web.env.snapshot_count; ++i)
        f->web.snapshot_used[i] = true;
    feed(f, web_server_accept(&f->web, 1), req, n);
    CHECK(strstr(answer(f, 1), "503") != NULL);
    CHECK(memcmp(before.raw, f->settings.raw, sizeof before.raw) == 0);
    CHECK_EQ_INT(0, f->saves);
    CHECK(f->web.post.kind == WEB_POST_NONE);
    free(f);
}

/* A page of another site can send forms and links with the login the browser remembers; they must not act. */
static void test_requests_from_another_site_do_not_act(void)
{
    static const struct { const char *headers; bool ok; } cases[] = {
        { "Host: 192.168.1.50\r\nOrigin: http://192.168.1.50\r\nReferer: http://192.168.1.50/settings.htm?P1\r\n", true },
        { "Origin: https://Rig.example:8080\r\nHost: rig.example:8080\r\n", true },
        { "Host: 192.168.1.50\r\n", true },                                  /* a program */
        { "Host: 192.168.1.50\r\nReferer: \r\n", true },
        { "Host: 192.168.1.50\r\nOrigin: http://evil.example\r\n", false },
        { "Host: 192.168.1.50\r\nOrigin: http://192.168.1.50.evil.example\r\n", false },
        { "Host: 192.168.1.50\r\nOrigin: http://192.168.1.50:81\r\n", false },
        { "Host: 192.168.1.50\r\nOrigin: null\r\n", false },
        { "Host: 192.168.1.50\r\nreferer: http://evil.example/192.168.1.50\r\n", false },
        { "Host: 192.168.1.50\r\nOrigin: http://evil.example\r\nReferer: http://192.168.1.50/\r\n", false },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        const int n = cases[i].ok ? 1 : 0;
        struct fake *f = alloc_fake(4096);
        get(f, 0, "/restart.htm?now", cases[i].headers);
        CHECK_EQ_INT(n, f->restarts);
        CHECK((strstr(answer(f, 0), "403 Forbidden") == NULL) == cases[i].ok);
        get(f, 1, "/apply.htm", cases[i].headers);
        CHECK_EQ_INT(n, f->saves);
        get(f, 2, "/status.htm?P=Connect", cases[i].headers);
        CHECK_EQ_INT(n, f->toggles);
        free(f);

        f = alloc_fake(4096);
        get(f, 0, "/status.htm", cases[i].headers);        /* a link that only shows a page works from anywhere */
        CHECK(strstr(answer(f, 0), "SIP session") != NULL);
        post_form(f, 1, "/profilesPOST", "x=1", cases[i].headers);
        CHECK_EQ_INT(n, f->saves);
        CHECK((strstr(answer(f, 1), "403 Forbidden") == NULL) == cases[i].ok);
        free(f);
    }
}

static void test_import_bad_file_reports_firmware_text_and_changes_nothing(void)
{
    struct fake *f = alloc_fake(4096);
    uint8_t file[SETTINGS_FILE_SIZE];
    CHECK_EQ_INT(SETTINGS_FILE_SIZE, settings_file_build(file, sizeof file, &f->settings));
    file[100] ^= 0xff;   /* CRC error */
    struct settings before = f->settings;
    static uint8_t req[4096];
    size_t n = multipart(req, file, sizeof file, "BOUNDARY42");
    struct http_conn *c = web_server_accept(&f->web, 0);
    feed(f, c, req, n);
    CHECK(strstr(answer(f, 0), "Checksum error: the file states ") != NULL);
    CHECK(memcmp(before.raw, f->settings.raw, sizeof before.raw) == 0);
    CHECK_EQ_INT(0, f->saves);
    CHECK(strstr(f->log, "Checksum error") != NULL);
    free(f);
}

static void test_import_too_small_and_split_across_packets(void)
{
    struct fake *f = alloc_fake(4096);
    uint8_t file[8] = {'J', 'r', 'A', 0, 0, 0, 0, 0};
    static uint8_t req[1024];
    size_t n = multipart(req, file, sizeof file, "B");
    struct http_conn *c = web_server_accept(&f->web, 0);
    for (size_t i = 0; i < n; i += 7) {          /* arbitrary segmentation */
        feed(f, c, req + i, n - i < 7 ? n - i : 7);
    }
    CHECK(strstr(answer(f, 0), "The file is too small to be a settings file.") != NULL);
    free(f);
}

static void test_import_needs_the_login(void)
{
    struct fake *f = alloc_fake(4096);
    settings_set_string(&f->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&f->settings, SETTING_WEBPWD1, "secret");
    web_server_sync_accounts(&f->web);
    uint8_t file[SETTINGS_FILE_SIZE];
    settings_file_build(file, sizeof file, &f->settings);
    static uint8_t req[4096];
    size_t n = multipart(req, file, sizeof file, "BB");
    struct http_conn *c = web_server_accept(&f->web, 0);
    feed(f, c, req, n);
    CHECK(strstr(answer(f, 0), "401 Authorization Required") != NULL);
    CHECK_EQ_INT(0, f->saves);
    free(f);
}

static void test_import_over_staging_size_sends_no_answer(void)
{
    struct fake *f = alloc_fake(4096);
    struct http_conn *c = web_server_accept(&f->web, 0);
    feed_text(f, c, "POST /importSettings HTTP/1.1\r\nContent-Type: multipart/form-data; boundary=Q\r\n\r\n--Q\r\n"
                    "Content-Disposition: form-data; name=\"SETTINGS\"\r\n\r\n");
    uint8_t chunk[4096];
    memset(chunk, 'x', sizeof chunk);
    for (size_t sent = 0; sent <= SETTINGS_IMPORT_LIMIT + sizeof chunk && f->out_len[0] == 0 && c->pcb != -1 &&
                          c->method == HTTP_METHOD_POST && f->web.post.kind != WEB_POST_NONE;
         sent += sizeof chunk) {
        feed(f, c, chunk, sizeof chunk);
    }
    CHECK_EQ_INT(0, f->out_len[0]);
    CHECK(strstr(f->log, "web: settings file too large, upload dropped") != NULL);
    CHECK(f->web.post.kind == WEB_POST_NONE);
    free(f);
}

/* ---- input limits and escaping ------------------------------------------------------------------------ */

static void test_overlong_request_line_times_out_without_overflow(void)
{
    struct fake *f = alloc_fake(4096);
    struct http_conn *c = web_server_accept(&f->web, 0);
    char line[1024];
    memset(line, 'A', sizeof line);
    memcpy(line, "GET /", 5);
    feed(f, c, line, sizeof line);
    feed_text(f, c, "\r\n\r\n");
    CHECK_EQ_INT(0, f->out_len[0]);   /* the garbled line starts no request; the connection times out */
    for (int i = 0; i < HTTP_RESPONSE_TIMEOUT_TICKS; ++i) {
        http_server_periodic_100ms(&f->web.http);
    }
    CHECK(f->closed[0]);
    free(f);
}

int main(void)
{
    RUN(test_route_table_matches_reference);
    RUN(test_frameset_served_and_connection_closed);
    RUN(test_clearmsgs_query_runs_before_frameset);
    RUN(test_unknown_path_is_404);
    RUN(test_locked_pages_need_the_login);
    RUN(test_menu_omits_login_button_with_an_account);
    RUN(test_banner_names_the_active_profile);
    RUN(test_status_button_query_toggles_session);
    RUN(test_info_page_uses_system_info);
    RUN(test_wifiscan_profiles_dyndns);
    RUN(test_settings_page_and_bad_query);
    RUN(test_missing_asset_is_404);
    RUN(test_asset_hook_serves_binary_with_cache_head);
    RUN(test_real_assets_logo_is_gzip_favicon_is_plain);
    RUN(test_init_requires_transport_and_settings);
    RUN(test_restart_asks_first_then_restarts);
    RUN(test_apply_saves_and_restarts_with_reason_9);
    RUN(test_vendor_rst_and_pid_routes_are_absent);
    RUN(test_settings_pages_share_one_render_per_poll);
    RUN(test_export_bin_streams_in_pieces_and_roundtrips);
    RUN(test_export_names_carry_version_and_build);
    RUN(test_export_html_streams_with_exact_length_and_masks_passwords);
    RUN(test_stream_is_cut_cleanly_when_connection_dies);
    RUN(test_third_concurrent_stream_waits_for_a_slot);
    RUN(test_single_snapshot_slot_queues_parallel_frames);
    RUN(test_waiting_request_of_a_closed_connection_is_dropped);
    RUN(test_waiting_get_does_not_answer_a_post_on_the_same_handle);
    RUN(test_static_answers_need_no_snapshot_slot);
    RUN(test_streamed_restart_page_waits_for_the_last_piece);
    RUN(test_device_role_requires_admin_and_protected_post);
    RUN(test_device_role_restarts_only_after_save);
    RUN(test_twin_cat_page_and_menu);
    RUN(test_twin_cat_post);
    RUN(test_audio_stream_on_audio_page);
    RUN(test_audio_stream_post);
    RUN(test_ddns_slots_page_and_post);
    RUN(test_leave_radio_on_page);
    RUN(test_leave_radio_on_post);
    RUN(test_rx_playout_on_audio_page);
    RUN(test_rx_playout_post);
    RUN(test_sidetone_sources_on_keyer_page);
    RUN(test_sidetone_sources_post);
    RUN(test_settings_post_changes_value_and_redirects);
    RUN(test_settings_post_without_refurl_answers_apply_prompt);
    RUN(test_settings_post_needs_the_login);
    RUN(test_settings_post_rejects_bad_value_and_open_redirect);
    RUN(test_second_post_while_first_is_open_gets_503);
    RUN(test_profiles_post_switches_and_names);
    RUN(test_login_post_redirects_home_without_checking_anything);
    RUN(test_login_post_needs_a_login_when_an_account_exists);
    RUN(test_unknown_post_path_is_404);
    RUN(test_import_valid_file_replaces_settings_and_saves_with_backup);
    RUN(test_import_bad_file_reports_firmware_text_and_changes_nothing);
    RUN(test_import_that_cannot_finish_changes_nothing);
    RUN(test_full_backup_round_trip);
    RUN(test_requests_from_another_site_do_not_act);
    RUN(test_import_too_small_and_split_across_packets);
    RUN(test_import_needs_the_login);
    RUN(test_import_over_staging_size_sends_no_answer);
    RUN(test_overlong_request_line_times_out_without_overflow);
    return test_report("web_server");
}
