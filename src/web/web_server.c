/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web/web_server.h"

#include <string.h>

#include "web/settings_export.h"
#include "settings/settings_file.h"
#include "radio/modes_d.h"
#include "util/fmt.h"

/* GET table: order and lock flags as in v2.95. Deviations: /openrrc.svg replaces /microbit.png, the
 * locked /device-role.htm replaces the open /setrrcdevice (it shows the Device role page; the role is changed by an authenticated
 * POST instead), /helpsettings.htm and /profilehlp.htm answer with an empty page (the help is on the pages themselves), and
 * the vendor service routes /pid and /rst are not served. OpenRRC addition: the locked /twin-cat.htm page and its /twin-cat POST
 * (TS-590 twin CAT pass-through option). One list gives both constant tables: the paths and lock flags
 * that http_server matches, and the route of each row. */
#define WEB_GET_ROUTES(X) \
    X("/", false, WEB_ROUTE_FRAMESET) \
    X("/robots.txt", false, WEB_ROUTE_ROBOTS) \
    X("/left.htm", false, WEB_ROUTE_MENU) \
    X("/banner.htm", false, WEB_ROUTE_BANNER) \
    X("/utils.js", false, WEB_ROUTE_UTILS_JS) \
    X("/contents.css", false, WEB_ROUTE_CONTENTS_CSS) \
    X("/main.css", false, WEB_ROUTE_MAIN_CSS) \
    X("/openrrc.svg", false, WEB_ROUTE_LOGO) \
    X("/info.htm", false, WEB_ROUTE_INFO) \
    X("/update.htm", true, WEB_ROUTE_UPDATE) \
    X("/settings.htm", true, WEB_ROUTE_SETTINGS) \
    X("/boot.htm", true, WEB_ROUTE_BOOT) \
    X("/helpsettings.htm", false, WEB_ROUTE_HELP_SETTINGS) \
    X("/empty.htm", false, WEB_ROUTE_EMPTY) \
    X("/status.htm", true, WEB_ROUTE_STATUS) \
    X("/wifiscan.htm", true, WEB_ROUTE_WIFISCAN) \
    X("/restart.htm", true, WEB_ROUTE_RESTART) \
    X("/apply.htm", true, WEB_ROUTE_APPLY) \
    X("/favicon.ico", false, WEB_ROUTE_FAVICON) \
    X("/exportHTML", true, WEB_ROUTE_EXPORT_HTML) \
    X("/latestDynDNSMsg", false, WEB_ROUTE_DYNDNS) \
    X("/exportBin", true, WEB_ROUTE_EXPORT_BIN) \
    X("/importBin", true, WEB_ROUTE_IMPORT_FORM) \
    X("/profiles", true, WEB_ROUTE_PROFILES) \
    X("/settingsHelp.htm", false, WEB_ROUTE_HELP_EXPORT) \
    X("/device-role.htm", true, WEB_ROUTE_DEVICE_ROLE) \
    X("/profilehlp.htm", false, WEB_ROUTE_HELP_PROFILE) \
    X("/twin-cat.htm", true, WEB_ROUTE_TWIN_CAT) \
    X("/exportFull", true, WEB_ROUTE_EXPORT_FULL)

#define AS_GET_ENTRY(path, locked, route) {path, locked},
#define AS_ROUTE(path, locked, route) route,
static const struct http_get_entry GET_TABLE[] = { WEB_GET_ROUTES(AS_GET_ENTRY) };
static const uint8_t GET_ROUTE[] = { WEB_GET_ROUTES(AS_ROUTE) };   /* enum web_route of GET_TABLE[i] */
#undef AS_GET_ENTRY
#undef AS_ROUTE
_Static_assert(sizeof GET_TABLE / sizeof GET_TABLE[0] == WEB_ROUTE_COUNT, "GET table size");
_Static_assert(WEB_ROUTE_MESSAGE <= UINT8_MAX, "routes fit GET_ROUTE");

static const struct http_post_entry POST_TABLE[WEB_POST_ROUTE_COUNT] = {
    {"/flash"}, {"/settings"}, {"/importSettings"}, {"/profilesPOST"}, {"/login"}, {"/device-role"}, {"/twin-cat"}, {"/audio-stream"}, {"/radio-power"},
    {"/rx-playout"}, {"/sidetone-sources"}, {"/ddns-slot"},
};

enum {
    NEED_INFO = 1u << 0,
    NEED_STATUS = 1u << 1,
    NEED_WIFI = 1u << 2,
    NEED_PROFILES = 1u << 3,
    NEED_DYNDNS = 1u << 4,
    NEED_DDNS_SLOTS = 1u << 5,
    NEED_BACKUP = 1u << 6,
    EXPORT_HEAD_MAX = 384        /* the response head of /exportHTML is at most about 340 bytes */
};

static void log_line(struct web_server *w, const char *text)
{
    if (w->http.hal.log != NULL) {
        w->http.hal.log(w->http.hal.ctx, LOG_TAG(LOG_WEB, LOG_INFO), text);
    }
}

static void copy_text(char *dst, size_t cap, const char *src)
{
    (void)fmt_snprintf(dst, cap, "%s", src != NULL ? src : "");
}

static bool is_panel(const struct settings *s)
{
    return settings_is_control_panel(s);
}

/* ---- accounts ------------------------------------------------------------------------------------- */

static void fill_accounts(struct http_accounts *a, const struct settings *s)
{
    copy_text(a->primary_user, sizeof a->primary_user, settings_get_string(s, SETTING_WEBUSR1));
    copy_text(a->primary_pass, sizeof a->primary_pass, settings_get_string(s, SETTING_WEBPWD1));
    copy_text(a->secondary_user, sizeof a->secondary_user, settings_get_string(s, SETTING_WEBUSR2));
    copy_text(a->secondary_pass, sizeof a->secondary_pass, settings_get_string(s, SETTING_WEBPWD2));
}

void web_server_sync_accounts(struct web_server *w)
{
    fill_accounts(&w->http.accounts, w->env.settings);
}

struct http_conn *web_server_accept(struct web_server *w, int pcb)
{
    web_server_sync_accounts(w);
    struct http_conn *c = http_server_on_accept(&w->http, pcb);
    if (c != NULL)
        w->waiting_pcb[c - w->http.conns] = -1;
    return c;
}

/* ---- snapshot -------------------------------------------------------------------------------------- */

static void snapshot_status(struct web_server *w, struct web_snapshot *snap)
{
    struct status_page_input *st = &snap->status;
    if (w->env.status == NULL) {
        return;
    }
    w->env.status(w->env.ctx, st);
    copy_text(snap->status_dns, sizeof snap->status_dns, st->dns_status);
    copy_text(snap->status_profile, sizeof snap->status_profile, st->profile_name != NULL ? st->profile_name : "Unknown");
    copy_text(snap->status_external_ip, sizeof snap->status_external_ip, st->external_ip);
    copy_text(snap->status_nat, sizeof snap->status_nat, st->nat_type_name);
    copy_text(snap->status_quality, sizeof snap->status_quality, st->audio_quality_name);
    copy_text(snap->status_agent, sizeof snap->status_agent, st->peer_agent);
}

static void snapshot_info(struct web_server *w, struct web_snapshot *snap)
{
    if (w->env.system_info == NULL) {
        return;
    }
    w->env.system_info(w->env.ctx, &snap->info);   /* its strings are kept by reference (web_server.h) */
}

/* Answers that print nothing of the unit state: they need no snapshot slot and are never refused for lack of one. */
static bool route_reads_unit_state(enum web_route route)
{
    switch (route) {
    case WEB_ROUTE_ROBOTS:
    case WEB_ROUTE_UTILS_JS:
    case WEB_ROUTE_CONTENTS_CSS:
    case WEB_ROUTE_MAIN_CSS:
    case WEB_ROUTE_LOGO:
    case WEB_ROUTE_FAVICON:
    case WEB_ROUTE_UPDATE:
    case WEB_ROUTE_BOOT:
    case WEB_ROUTE_IMPORT_FORM:
    case WEB_ROUTE_EMPTY:
    case WEB_ROUTE_HELP_SETTINGS:
    case WEB_ROUTE_HELP_PROFILE:
    case WEB_ROUTE_HELP_EXPORT:
    case WEB_ROUTE_REDIRECT:
    case WEB_ROUTE_APPLY_PROMPT:
        return false;
    default:
        return true;
    }
}

static bool snapshot_available(const struct web_server *w)
{
    for (size_t i = 0; i < w->env.snapshot_count; ++i) {
        if (!w->snapshot_used[i]) {
            return true;
        }
    }
    return false;
}

static void snapshot_release(struct web_server *w, const struct web_snapshot *snap)
{
    if (snap != NULL) {
        w->snapshot_used[snap - w->env.snapshot_storage] = false;
    }
}

static enum web_leave_radio_on leave_radio_on_state(const struct web_server *w)
{
    if (w->env.leave_radio_on_get == NULL || w->env.leave_radio_on_set == NULL)
        return WEB_LEAVE_RADIO_ON_NONE;
    return w->env.leave_radio_on_get(w->env.ctx);
}

/* Fills a free slot with the unit state the route needs; NULL when every slot is in use. */
static struct web_snapshot *take_snapshot(struct web_server *w, const struct http_conn *c, unsigned needs)
{
    struct web_snapshot *snap = NULL;
    for (size_t i = 0; i < w->env.snapshot_count && snap == NULL; ++i) {
        if (!w->snapshot_used[i]) {
            w->snapshot_used[i] = true;
            snap = &w->env.snapshot_storage[i];
        }
    }
    if (snap == NULL) {
        return NULL;
    }
    memset(snap, 0, sizeof *snap);
    snap->settings = *w->env.settings;
    snap->is_panel = is_panel(&snap->settings);
    snap->hw_rev = w->env.hw_rev;
    snap->mini_variant = w->env.mini_variant;
    snap->settings_dirty = w->settings_dirty;
    snap->auth = c->auth;
    snap->device_role_writable = c->auth == HTTP_AUTH_PRIMARY && w->env.set_device_role != NULL && w->env.restart != NULL;
    snap->ts590_pass = w->env.ts590_pass_get != NULL && w->env.ts590_pass_set != NULL ? w->env.ts590_pass_get(w->env.ctx)
                                                                                      : WEB_TS590_PASS_NONE;
    snap->audio_off = w->env.audio_off_get != NULL && w->env.audio_off_set != NULL ? (w->env.audio_off_get(w->env.ctx) ? 1 : 0)
                                                                                    : WEB_AUDIO_OFF_NONE;
    snap->leave_radio_on = (uint8_t)leave_radio_on_state(w);
    snap->rx_playout = w->env.rx_playout_get != NULL && w->env.rx_playout_set != NULL
                           ? (uint8_t)(w->env.rx_playout_get(w->env.ctx) & (WEB_RX_SMOOTH | WEB_RX_CONCEAL | WEB_RX_ADAPT))
                           : WEB_RX_PLAYOUT_NONE;
    snap->sidetone_sources =
        w->env.sidetone_sources_get != NULL && w->env.sidetone_sources_set != NULL
            ? (uint8_t)(w->env.sidetone_sources_get(w->env.ctx) & (WEB_ST_KEY_INPUT | WEB_ST_PADDLE | WEB_ST_WINKEYER))
            : WEB_SIDETONE_SOURCES_NONE;
    snap->ddns_slot_current = WEB_DDNS_SLOTS_NOT_OFFERED;
    if ((needs & NEED_DDNS_SLOTS) && !snap->is_panel && w->env.ddns_slots_get != NULL && w->env.ddns_slots_action != NULL) {
        snap->ddns_slot_current = (int8_t)w->env.ddns_slots_get(w->env.ctx, snap->ddns_slots);
    }
    if ((needs & NEED_DDNS_SLOTS) && !snap->is_panel && w->env.dyndns_status != NULL) {
        w->env.dyndns_status(w->env.ctx, snap->message, sizeof snap->message);
    }

    if (needs & (NEED_INFO | NEED_STATUS)) {
        snapshot_info(w, snap);
    }
    if (needs & NEED_STATUS) {
        snapshot_status(w, snap);
    }
    if ((needs & NEED_WIFI) && w->env.wifi_scan != NULL && w->env.wifi_storage != NULL) {
        int n = w->env.wifi_scan(w->env.ctx, w->env.wifi_storage, WEB_WIFI_MAX);
        snap->wifi_present = n >= 0;
        snap->wifi_count = n > 0 ? (size_t)n : 0;
        snap->wifi = w->env.wifi_storage;
    }
    if ((needs & NEED_PROFILES) && w->env.profiles != NULL) {
        w->env.profiles(w->env.ctx, snap->profiles, &snap->profile_selected, &snap->profile_exists_any);
    }
    if ((needs & NEED_DYNDNS) && w->env.dyndns_message != NULL) {
        size_t n = w->env.dyndns_message(w->env.ctx, snap->message, sizeof snap->message);
        snap->message[n < sizeof snap->message ? n : sizeof snap->message - 1] = '\0';
    }
    if ((needs & NEED_BACKUP) && w->env.backup_get != NULL) {   /* shares its bytes with profiles and message */
        snap->backup_len = w->env.backup_get(w->env.ctx, snap->backup, sizeof snap->backup);
    }
    web_snapshot_link_strings(snap);
    return snap;
}

/* Text of the answer pages; `escape` for text that is not this module's own markup. */
static void set_message(struct web_snapshot *snap, const char *text, bool escape)
{
    struct html_sink s;
    html_sink_init(&s, snap->message, sizeof snap->message);
    if (escape) {
        html_sink_put_escaped(&s, text);
    } else {
        html_sink_put(&s, text);
    }
    if (s.overflow) {
        snap->message[sizeof snap->message - 1] = '\0';
    }
}

/* ---- page generation -------------------------------------------------------------------------------- */

/* `full`: with the OpenRRC part behind the settings file. */
static void generate_export_bin(struct html_sink *out, const struct web_snapshot *snap, bool full)
{
    char head[400];
    uint8_t file[SETTINGS_FILE_SIZE];
    size_t head_len = full ? settings_export_full_head(head, sizeof head, &snap->info, snap->backup_len)
                           : settings_export_bin_head(head, sizeof head, &snap->info);
    size_t file_len = settings_file_build(file, sizeof file, &snap->settings);
    if (head_len == 0 || file_len != sizeof file || (full && snap->backup_len == 0)) {   /* no half backup */
        out->overflow = true;
        return;
    }
    html_sink_put_bytes(out, head, head_len);
    html_sink_put_bytes(out, file, file_len);
    if (full)
        html_sink_put_bytes(out, snap->backup, snap->backup_len);
}

static void write_export_info(const void *ctx, struct html_sink *out)
{
    web_page_info_table(out, &((const struct web_snapshot *)ctx)->info);
}

static void write_export_status(const void *ctx, struct html_sink *out)
{
    status_page_write(out, &((const struct web_snapshot *)ctx)->status);
}

/* The head carries the body length, so the body is measured first (a window of no bytes) and then written behind the head. */
static void generate_export_html(struct web_server *w, struct html_sink *out, const struct web_snapshot *snap)
{
    const struct settings_export_html env = {
        .settings = &snap->settings,
        .write_info = write_export_info,
        .write_status = write_export_status,
        .write_ctx = snap,
        .label = w->env.text.label,
        .label_ctx = w->env.text.ctx,
        .include_passwords = false,
    };
    struct html_sink measure;
    html_sink_init_window(&measure, NULL, 0, 0);
    settings_export_html_write(&measure, &env);
    const size_t body_len = html_sink_finish(&measure);
    char head[EXPORT_HEAD_MAX];
    const size_t head_len = settings_export_html_head(head, sizeof head, &snap->info, body_len);
    if (body_len == 0 || head_len == 0) {
        out->overflow = true;
        return;
    }
    html_sink_put_bytes(out, head, head_len);
    settings_export_html_write(out, &env);
}

static void generate_asset(struct web_server *w, struct html_sink *out, const char *path, const char *head)
{
    const uint8_t *data = NULL;
    size_t len = 0;
    if (w->env.asset == NULL || !w->env.asset(w->env.ctx, path, &data, &len) || data == NULL) {
        web_page_error(out, 404, "Not Found");
        return;
    }
    html_sink_put(out, head);
    html_sink_put_bytes(out, data, len);
}

/* `snap` is NULL only for the routes route_reads_unit_state() rejects. */
static void generate(struct web_server *w, const struct web_request *rq, const struct web_snapshot *snap,
                     struct html_sink *out)
{
    switch (rq->route) {
    case WEB_ROUTE_FRAMESET: web_page_frameset(out, snap); break;
    case WEB_ROUTE_ROBOTS: web_page_robots(out); break;
    case WEB_ROUTE_MENU: web_page_menu(out, snap); break;
    case WEB_ROUTE_BANNER: web_page_banner(out, snap); break;
    case WEB_ROUTE_UTILS_JS: web_page_utils_js(out); break;
    case WEB_ROUTE_CONTENTS_CSS: web_page_contents_css(out); break;
    case WEB_ROUTE_MAIN_CSS: web_page_main_css(out); break;
    case WEB_ROUTE_LOGO:
        /* The asset is stored gzip-compressed (web_assets.c). Every browser accepts a gzip image; the answer does not depend on
         * Accept-Encoding, since no plain copy is kept. */
        generate_asset(w, out, "/openrrc.svg",
                       "HTTP/1.1 200 OK\r\nContent-Type: image/svg+xml\r\nContent-Encoding: gzip\r\n"
                       "Cache-Control: max-age=31536000\r\n\r\n");
        break;
    case WEB_ROUTE_FAVICON:
        generate_asset(w, out, "/favicon.ico",
                       "HTTP/1.1 200 OK\r\nContent-Type: image/vnd.microsoft.icon\r\nCache-Control: max-age=31536000\r\n\r\n");
        break;
    case WEB_ROUTE_INFO: web_page_info(out, snap); break;
    case WEB_ROUTE_DEVICE_ROLE: web_page_device_role(out, snap); break;
    case WEB_ROUTE_TWIN_CAT: web_page_twin_cat(out, snap); break;
    case WEB_ROUTE_UPDATE:
    case WEB_ROUTE_BOOT:
    case WEB_ROUTE_IMPORT_FORM: web_page_maintenance(out); break;
    case WEB_ROUTE_SETTINGS:
        if (!web_page_settings(out, snap, &w->env.text, rq->query)) {
            web_page_error(out, 400, "Bad Request");
        }
        break;
    case WEB_ROUTE_HELP_SETTINGS:
    case WEB_ROUTE_HELP_PROFILE:
    case WEB_ROUTE_EMPTY: web_page_empty(out); break;
    case WEB_ROUTE_STATUS: web_page_status(out, snap); break;
    case WEB_ROUTE_WIFISCAN: web_page_wifiscan(out, snap); break;
    case WEB_ROUTE_EXPORT_HTML: generate_export_html(w, out, snap); break;
    case WEB_ROUTE_EXPORT_BIN: generate_export_bin(out, snap, false); break;
    case WEB_ROUTE_EXPORT_FULL: generate_export_bin(out, snap, true); break;
    case WEB_ROUTE_DYNDNS: web_page_dyndns(out, snap); break;
    case WEB_ROUTE_PROFILES: web_page_profiles(out, snap, rq->query); break;
    case WEB_ROUTE_HELP_EXPORT: web_page_help_export(out); break;
    case WEB_ROUTE_MESSAGE: web_page_message(out, snap->message); break;
    case WEB_ROUTE_REDIRECT: web_page_redirect(out, rq->query); break;
    case WEB_ROUTE_APPLY_PROMPT: web_page_apply_prompt(out); break;
    case WEB_ROUTE_RESTART_PROMPT: web_page_restart_prompt(out); break;
    case WEB_ROUTE_RESTART:
    case WEB_ROUTE_APPLY:
    default:
        web_page_error(out, 404, "Not Found");   /* the action routes become WEB_ROUTE_MESSAGE before generation */
        break;
    }
}

/* ---- sending ---------------------------------------------------------------------------------------- */

static void run_request_actions(struct web_server *w, const struct web_request *rq)
{
    if (rq->restart && w->env.restart != NULL) {
        w->env.restart(w->env.ctx, rq->restart_delay_ms, rq->restart_reason);
    }
}

static size_t job_produce(void *ctx, uint8_t *buf, size_t cap)
{
    struct web_job *job = ctx;
    struct web_server *w = job->owner;
    struct html_sink sink;
    if (job->offset >= job->total) {
        return 0;
    }
    html_sink_init_window(&sink, (char *)buf, cap, job->offset);
    generate(w, &job->request, job->snapshot, &sink);
    if (html_sink_finish(&sink) != job->total) {
        /* The answer is a pure function of the snapshot; a different length means the generator is not. */
        log_line(w, "web: answer changed during streaming, cut short");
        return 0;
    }
    job->offset += sink.len;
    return sink.len;
}

static void job_finish(void *ctx)
{
    struct web_job *job = ctx;
    struct web_server *w = job->owner;
    snapshot_release(w, job->snapshot);
    job->used = false;
    if (job->offset >= job->total) {
        run_request_actions(w, &job->request);   /* an answer cut short does not restart the unit */
    }
}

static const struct http_stream_ops JOB_OPS = {job_produce, job_finish};

static void send_status(struct web_server *w, struct http_conn *c, unsigned code, const char *reason)
{
    char text[96];
    struct html_sink s;
    html_sink_init(&s, text, sizeof text);
    web_page_error(&s, code, reason);
    http_send(&w->http, c, text, s.len);
    http_finish(&w->http, c);
}

/* Sends the answer for `rq`. It is generated once into the transport's piece buffer; when it fits there and in the
 * send buffer it goes out at once, otherwise the first run only measured it and a streaming job (which keeps `snap`)
 * produces it piece by piece. `snap` (may be NULL) belongs to the answer from here on. */
static void respond(struct web_server *w, struct http_conn *c, const struct web_request *rq, struct web_snapshot *snap)
{
    struct html_sink sink;
    html_sink_init_window(&sink, (char *)w->http.stream_buf, sizeof w->http.stream_buf, 0);
    generate(w, rq, snap, &sink);
    const size_t len = html_sink_finish(&sink);
    if (len == 0) {
        log_line(w, "web: could not build the answer");
        snapshot_release(w, snap);
        send_status(w, c, 500, "Internal Server Error");
        return;
    }
    const size_t room = w->http.hal.tcp_sndbuf(w->http.hal.ctx, c->pcb);
    if (len <= sink.len && len <= room) {
        http_send(&w->http, c, (const char *)w->http.stream_buf, len);
        http_finish(&w->http, c);
        snapshot_release(w, snap);
        run_request_actions(w, rq);
        return;
    }
    struct web_job *job = NULL;
    for (size_t i = 0; i < WEB_JOBS; ++i) {
        if (!w->jobs[i].used) {
            job = &w->jobs[i];
            break;
        }
    }
    if (job == NULL) {
        snapshot_release(w, snap);
        send_status(w, c, 503, "Service Unavailable");
        return;
    }
    job->used = true;
    job->owner = w;
    job->offset = 0;
    job->total = len;
    job->request = *rq;
    job->snapshot = snap;
    if (!http_start_stream(&w->http, c, NULL, 0, &JOB_OPS, job)) {
        job->used = false;
        snapshot_release(w, snap);
        send_status(w, c, 503, "Service Unavailable");
    }
}

/* ---- GET --------------------------------------------------------------------------------------------- */

static unsigned route_needs(enum web_route route)
{
    switch (route) {
    case WEB_ROUTE_MENU: return NEED_INFO;                   /* the build ID in the footer */
    case WEB_ROUTE_BANNER: return NEED_PROFILES;             /* the active profile */
    case WEB_ROUTE_INFO: return NEED_INFO;
    case WEB_ROUTE_SETTINGS: return NEED_INFO | NEED_DDNS_SLOTS;
    case WEB_ROUTE_STATUS: return NEED_STATUS;
    case WEB_ROUTE_EXPORT_HTML: return NEED_INFO | NEED_STATUS;
    case WEB_ROUTE_EXPORT_BIN: return NEED_INFO;             /* version and build ID in the file name */
    case WEB_ROUTE_EXPORT_FULL: return NEED_INFO | NEED_BACKUP;
    case WEB_ROUTE_WIFISCAN: return NEED_WIFI;
    case WEB_ROUTE_PROFILES: return NEED_PROFILES;
    case WEB_ROUTE_DYNDNS: return NEED_DYNDNS;
    default: return 0;
    }
}

static void plan_restart(struct web_request *rq, uint32_t delay_ms, uint32_t reason)
{
    rq->restart = true;
    rq->restart_delay_ms = delay_ms;
    rq->restart_reason = reason;
}

/* Turns an action route into the message answer it produces; the actions run here. */
static void prepare_action(struct web_server *w, struct web_snapshot *snap, struct web_request *rq)
{
    const struct web_env *env = &w->env;

    switch (rq->route) {
    case WEB_ROUTE_RESTART:
        if (strcmp(rq->query, "now") != 0) {   /* a plain /restart.htm asks first */
            rq->route = WEB_ROUTE_RESTART_PROMPT;
            return;
        }
        set_message(snap, "The unit is restarting.\r\n", false);
        plan_restart(rq, 10, 10);
        break;
    case WEB_ROUTE_APPLY:
        if (env->save_settings != NULL && env->save_settings(env->ctx, false)) {
            w->settings_dirty = false;
            log_line(w, "web: settings saved, restarting\n");   /* after the save */
            set_message(snap, "Settings saved. The unit is restarting.\r\n", false);
            plan_restart(rq, 10, 9);
        } else {
            set_message(snap, "Saving the settings failed.\r\n", false);
        }
        break;
    default:
        return;
    }
    rq->route = WEB_ROUTE_MESSAGE;
}

static void serve_get(struct web_server *w, int pcb, const char *path, const char *query, bool in_callback)
{
    struct http_conn *c = http_server_find_conn(&w->http, pcb);
    if (c == NULL) {
        return;
    }
    size_t row = 0;
    while (row < WEB_ROUTE_COUNT && strcmp(GET_TABLE[row].path, path) != 0) {
        ++row;
    }
    if (row == WEB_ROUTE_COUNT) {
        http_send_404(&w->http, c);
        http_finish(&w->http, c);
        return;
    }

    const enum web_route route = (enum web_route)GET_ROUTE[row];
    struct web_request rq;
    memset(&rq, 0, sizeof rq);
    rq.route = route;
    copy_text(rq.query, sizeof rq.query, query);

    if ((in_callback && route == WEB_ROUTE_SETTINGS) ||
        (route_reads_unit_state(route) && !snapshot_available(w))) {
        w->waiting_pcb[c - w->http.conns] = pcb;   /* answered by web_server_poll */
        return;
    }

    /* Deviation from v2.95: the GETs that act are refused when a page of another site made them. This covers a browser that
     * names that site, which is the default; a page can tell it not to. */
    const bool acts = route == WEB_ROUTE_APPLY || (route == WEB_ROUTE_RESTART && strcmp(rq.query, "now") == 0) ||
                      (route == WEB_ROUTE_STATUS && rq.query[0] == 'P');
    if (acts && http_server_conn_foreign(c)) {
        log_line(w, "web: action from another web site refused\n");
        http_send_403(&w->http, c);
        http_finish(&w->http, c);
        return;
    }

    /* Actions that change what the page shows run before the snapshot. */
    if (route == WEB_ROUTE_FRAMESET && query != NULL && strcmp(query, "clearmsgs") == 0 &&
        w->env.clear_message_log != NULL) {
        w->env.clear_message_log(w->env.ctx);
    }
    if (route == WEB_ROUTE_STATUS && query != NULL && query[0] == 'P' && w->env.toggle_sip != NULL) {
        w->env.toggle_sip(w->env.ctx);
    }
    struct web_snapshot *snap = NULL;
    if (route_reads_unit_state(route)) {
        snap = take_snapshot(w, c, route_needs(route));
        prepare_action(w, snap, &rq);
    }
    respond(w, c, &rq, snap);
}

static void get_dispatch(void *ctx, int pcb, const char *path, const char *query)
{
    serve_get(ctx, pcb, path, query, true);
}

/* Serves GETs that waited for a snapshot slot, in connection-slot order. A waiting request is dropped when its
 * connection closed meanwhile (pcb changed, or the slot was taken by a new connection that has not sent its
 * request yet, or that sent a POST under a reused handle: its path shares storage with uri); the connection's own
 * 10 s idle timeout bounds the wait. */
void web_server_poll(struct web_server *w)
{

    for (size_t i = 0; i < HTTP_MAX_CONNECTIONS; ++i) {
        const int pcb = w->waiting_pcb[i];
        const struct http_conn *c = &w->http.conns[i];

        if (pcb == -1)
            continue;
        if (c->pcb != pcb || c->method != HTTP_METHOD_GET || !c->header_done || c->stream_ops != NULL) {
            w->waiting_pcb[i] = -1;
            continue;
        }
        if (!snapshot_available(w))
            break;
        w->waiting_pcb[i] = -1;
        char path[HTTP_URI_MAX + 1];
        copy_text(path, sizeof path, c->uri);
        char *q = strchr(path, '?');
        if (q != NULL)
            *q++ = '\0';
        serve_get(w, pcb, path, q, false);
        return;
    }
    (void)http_server_poll_stream(&w->http);
}

/* ---- POST --------------------------------------------------------------------------------------------- */

static void answer_simple(struct web_server *w, struct http_conn *c, enum web_route route, const char *query)
{
    struct web_request rq;
    memset(&rq, 0, sizeof rq);
    rq.route = route;
    copy_text(rq.query, sizeof rq.query, query);
    struct web_snapshot *snap = NULL;
    if (route_reads_unit_state(route)) {
        snap = take_snapshot(w, c, route_needs(route));
        if (snap == NULL) {
            send_status(w, c, 503, "Service Unavailable");
            return;
        }
    }
    respond(w, c, &rq, snap);
}

static void post_release(struct web_server *w)
{
    w->post.kind = WEB_POST_NONE;
    w->post.owner_pcb = -1;
}

/* The slot is busy while another live connection is still inside a POST. */
static bool post_slot_busy(struct web_server *w, int pcb)
{
    if (w->post.kind == WEB_POST_NONE || w->post.owner_pcb == pcb) {
        return false;
    }
    const struct http_conn *owner = http_server_find_conn(&w->http, w->post.owner_pcb);
    return owner != NULL && owner->method == HTTP_METHOD_POST && owner->post_state != 0;
}

static int post_deny(struct web_server *w, struct http_conn *c)
{
    http_send_401(&w->http, c);
    http_finish(&w->http, c);
    post_release(w);
    return 0;
}

static enum web_post_kind post_kind_of(const char *path)
{
    if (strcmp(path, "/settings") == 0) return WEB_POST_KIND_SETTINGS;
    if (strcmp(path, "/profilesPOST") == 0) return WEB_POST_KIND_PROFILES;
    if (strcmp(path, "/login") == 0) return WEB_POST_KIND_LOGIN;
    if (strcmp(path, "/importSettings") == 0) return WEB_POST_KIND_IMPORT;
    if (strcmp(path, "/device-role") == 0) return WEB_POST_KIND_DEVICE_ROLE;
    if (strcmp(path, "/twin-cat") == 0) return WEB_POST_KIND_TWIN_CAT;
    if (strcmp(path, "/audio-stream") == 0) return WEB_POST_KIND_AUDIO_STREAM;
    if (strcmp(path, "/radio-power") == 0) return WEB_POST_KIND_RADIO_POWER;
    if (strcmp(path, "/rx-playout") == 0) return WEB_POST_KIND_RX_PLAYOUT;
    if (strcmp(path, "/sidetone-sources") == 0) return WEB_POST_KIND_SIDETONE_SOURCES;
    if (strcmp(path, "/ddns-slot") == 0) return WEB_POST_KIND_DDNS_SLOT;
    return WEB_POST_NONE;
}

static void finish_settings(struct web_server *w, struct http_conn *c)
{
    char target[WEB_QUERY_MAX];
    copy_text(target, sizeof target, web_settings_post_redirect(&w->post.form));
    if (w->post.form.dirty) {
        w->settings_dirty = true;
        web_server_sync_accounts(w);
    }
    post_release(w);
    if (target[0] != '\0') {
        answer_simple(w, c, WEB_ROUTE_REDIRECT, target);
    } else {
        answer_simple(w, c, WEB_ROUTE_APPLY_PROMPT, NULL);
    }
}

static void profile_field(struct web_server *w)
{
    struct web_settings_post *p = &w->post.form;
    char name[WEB_FORM_NAME_MAX];
    char value[WEB_FORM_VALUE_MAX];
    enum web_form_status st = web_form_decode_pair(p->field, p->field_len, name, sizeof name, value, sizeof value);
    p->field_len = 0;
    if (p->field_overflow || st != WEB_FORM_OK) {
        p->field_overflow = false;
        w->post.profiles.rejected++;
        return;
    }
    if (w->env.profile_ops != NULL) {
        web_profiles_apply_field(w->env.profile_ops, w->env.settings, name, value, &w->post.profiles);
    }
}

static void finish_profiles(struct web_server *w, struct http_conn *c)
{
    const struct web_profiles_result r = w->post.profiles;
    post_release(w);
    if (w->env.save_settings != NULL && !w->env.save_settings(w->env.ctx, false)) {
        log_line(w, "web: saving the profile settings failed");
    }
    web_server_sync_accounts(w);
    answer_simple(w, c, WEB_ROUTE_PROFILES, r.profile_changed ? "profileChanged" : NULL);
}

static void finish_import(struct web_server *w, struct http_conn *c)
{
    struct settings_import *imp = &w->post.import;
    if (imp->aborted || !imp->complete) {
        /* No answer for a file over the staging size; the connection times out. */
        log_line(w, "web: settings file too large, upload dropped");
        post_release(w);
        return;
    }
    /* The answer needs a slot: without one nothing is imported. Its copy of the settings also undoes an import that cannot be
     * saved. */
    struct web_snapshot *snap = take_snapshot(w, c, 0);
    if (snap == NULL) {
        post_release(w);
        send_status(w, c, 503, "Service Unavailable");
        return;
    }
    struct settings_file_input in = settings_import_file(imp);
    struct settings_file_result result;
    struct openrrc_backup extra;
    const enum openrrc_backup_status part = openrrc_backup_split(&in, &extra);   /* points into the upload */
    if (part == OPENRRC_BACKUP_DAMAGED || part == OPENRRC_BACKUP_TOO_NEW) {
        result.status = SETTINGS_FILE_BAD_OPENRRC;
        copy_text(result.message, sizeof result.message,
                  part == OPENRRC_BACKUP_DAMAGED ? "The OpenRRC part of the backup is damaged. Nothing was imported.\r\n"
                                                 : "The backup is from a newer OpenRRC version. Nothing was imported.\r\n");
    } else {
        settings_file_import(&in, w->env.settings, &w->env.migrate, &result);
    }

    const bool saved = result.status == SETTINGS_FILE_OK && w->env.save_settings != NULL &&
                       w->env.save_settings(w->env.ctx, true);
    if (result.status == SETTINGS_FILE_OK && !saved)
        *w->env.settings = snap->settings;
    const char *note = "The file has no OpenRRC options or DDNS setups; those of the unit are unchanged.";
    if (saved && part == OPENRRC_BACKUP_OK) {
        if (!imp->with_openrrc)
            note = "The OpenRRC options and saved DDNS setups in the file were not restored.";
        else if (w->env.backup_restore != NULL && w->env.backup_restore(w->env.ctx, &extra))
            note = "The OpenRRC options and saved DDNS setups are restored.";
        else
            note = "Error: the OpenRRC options or saved DDNS setups could not be saved.";
    }
    post_release(w);
    snapshot_release(w, snap);
    snap = take_snapshot(w, c, NEED_PROFILES);   /* the slot just released */
    if (result.status != SETTINGS_FILE_OK) {
        log_line(w, result.message);
        set_message(snap, result.message, true);
    } else if (!saved) {
        set_message(snap, "Saving the settings failed.\r\n", false);
    } else {
        web_server_sync_accounts(w);
        const char *name = "Default";
        if (snap->profile_selected >= 1 && snap->profile_selected <= WEB_PROFILE_COUNT) {
            name = snap->profiles[snap->profile_selected - 1].name;
        }
        char text[WEB_MESSAGE_MAX];
        size_t n = settings_file_success_message(text, sizeof text, name);
        (void)fmt_snprintf(text + n, sizeof text - n, "<p>%s</p>", note);
        set_message(snap, text, false);
    }
    struct web_request rq;
    memset(&rq, 0, sizeof rq);
    rq.route = WEB_ROUTE_MESSAGE;
    respond(w, c, &rq, snap);
}

static int post_start(struct web_server *w, struct http_conn *c, const char *path, const char *line)
{
    enum web_post_kind kind = post_kind_of(path);
    if (kind == WEB_POST_NONE) {
        http_send_404(&w->http, c);
        http_finish(&w->http, c);
        return 0;
    }
    if (post_slot_busy(w, c->pcb)) {
        send_status(w, c, 503, "Service Unavailable");
        return 0;
    }
    memset(&w->post, 0, sizeof w->post);
    w->post.kind = kind;
    w->post.owner_pcb = c->pcb;
    if (kind == WEB_POST_KIND_DEVICE_ROLE || kind == WEB_POST_KIND_TWIN_CAT || kind == WEB_POST_KIND_AUDIO_STREAM ||
        kind == WEB_POST_KIND_RADIO_POWER || kind == WEB_POST_KIND_RX_PLAYOUT || kind == WEB_POST_KIND_SIDETONE_SOURCES ||
        kind == WEB_POST_KIND_DDNS_SLOT)
        return WEB_POST_HEADERS;
    if (kind == WEB_POST_KIND_IMPORT) {
        settings_import_init(&w->post.import);
        return settings_import_line(&w->post.import, line);
    }
    return web_settings_post_line(&w->post.form, WEB_POST_START, line);
}

/* Browsers cannot send this non-safelisted header cross-origin without a CORS preflight.
 * The HTTP server grants no CORS permissions. Ordinary cross-origin forms cannot set it. */
static const char *header_value(const char *line, const char *name)
{
    for (size_t i = 0; name[i] != '\0'; ++i) {
        char ch = *line++;
        if (ch >= 'A' && ch <= 'Z')
            ch += 'a' - 'A';
        if (ch != name[i])
            return NULL;
    }
    while (*line == ' ' || *line == '\t')
        ++line;
    return line;
}

/* The fixed body lengths of the script-only POSTs: "type=radio" / "type=control", "pass=XX", "audio=X", "leave=X", "slot=XX", "rx=XXX", "st=XXX". 0: not
 * accepted. */
static size_t action_body_length(enum web_post_kind kind, const char *value)
{
    if (kind == WEB_POST_KIND_DEVICE_ROLE) {
        if (strcmp(value, "10") == 0)
            return sizeof "type=radio" - 1;
        if (strcmp(value, "12") == 0)
            return sizeof "type=control" - 1;
        return 0;
    }
    if (kind == WEB_POST_KIND_RX_PLAYOUT || kind == WEB_POST_KIND_SIDETONE_SOURCES)
        return strcmp(value, "6") == 0 ? sizeof "rx=000" - 1 : 0;   /* "rx=000" and "st=000" are both 6 bytes */
    return strcmp(value, "7") == 0 ? sizeof "pass=00" - 1 : 0;   /* "pass=XX", "audio=0", "leave=0" and "slot=u0" are all 7 bytes */
}

static int post_dispatch(void *ctx, int pcb, const char *path, int state, const char *line)
{
    struct web_server *w = ctx;
    struct http_conn *c = http_server_find_conn(&w->http, pcb);
    if (c == NULL) {
        return state;
    }
    if (state == 0) {
        return post_start(w, c, path, line);
    }
    if (w->post.kind == WEB_POST_NONE || w->post.owner_pcb != pcb) {
        return 0;
    }
    if (w->post.kind == WEB_POST_KIND_DEVICE_ROLE || w->post.kind == WEB_POST_KIND_TWIN_CAT ||
        w->post.kind == WEB_POST_KIND_AUDIO_STREAM || w->post.kind == WEB_POST_KIND_RX_PLAYOUT ||
        w->post.kind == WEB_POST_KIND_SIDETONE_SOURCES || w->post.kind == WEB_POST_KIND_RADIO_POWER ||
        w->post.kind == WEB_POST_KIND_DDNS_SLOT) {
        const bool role = w->post.kind == WEB_POST_KIND_DEVICE_ROLE;
        const char *action = role                                              ? "device-role"
                             : w->post.kind == WEB_POST_KIND_TWIN_CAT          ? "twin-cat"
                             : w->post.kind == WEB_POST_KIND_RADIO_POWER       ? "radio-power"
                             : w->post.kind == WEB_POST_KIND_RX_PLAYOUT        ? "rx-playout"
                             : w->post.kind == WEB_POST_KIND_SIDETONE_SOURCES  ? "sidetone-sources"
                             : w->post.kind == WEB_POST_KIND_DDNS_SLOT         ? "ddns-slot"
                                                                               : "audio-stream";
        struct web_settings_post *p = &w->post.form;
        if (line[0] != '\0') {
            const char *value = header_value(line, "x-openrrc-action:");
            if (value != NULL && strcmp(value, action) == 0)
                w->post.same_origin_header = true;
            value = header_value(line, "content-type:");
            if (value != NULL && strcmp(value, "application/x-www-form-urlencoded") == 0)
                p->saw_urlencoded = true;
            value = header_value(line, "content-length:");
            if (value != NULL) {
                const size_t len = action_body_length(w->post.kind, value);
                if (p->content_length != 0 || len == 0) {
                    post_release(w);
                    send_status(w, c, 400, "Bad Request");
                    return 0;
                }
                p->content_length = (uint16_t)len;   /* 6, 7, 10 or 12 */
            }
            return WEB_POST_HEADERS;
        }
        /* the role needs the primary account; the pass-through option the login the settings forms need */
        if (role ? c->auth != HTTP_AUTH_PRIMARY : !http_server_conn_authorized(&w->http, c))
            return post_deny(w, c);
        if (!w->post.same_origin_header) {
            post_release(w);
            send_status(w, c, 403, "Forbidden");
            return 0;
        }
        if (!p->saw_urlencoded || p->content_length == 0) {
            post_release(w);
            send_status(w, c, 400, "Bad Request");
            return 0;
        }
        return HTTP_POST_BODY_STATE;
    }
    int next;
    if (w->post.kind == WEB_POST_KIND_IMPORT) {
        next = settings_import_line(&w->post.import, line);
    } else {
        next = web_settings_post_line(&w->post.form, state, line);
    }
    /* The headers are complete, Authorization included: every POST but /login needs the login a locked page needs. */
    if (next == HTTP_POST_BODY_STATE && state != next && w->post.kind != WEB_POST_KIND_LOGIN &&
        !http_server_conn_authorized(&w->http, c)) {
        return post_deny(w, c);
    }
    return next;
}

static bool field_is(const struct web_settings_post *p, const char *text)
{
    const size_t n = strlen(text);
    return p->field_len == n && memcmp(p->field, text, n) == 0;
}

/* Body of the device-role POST: "type=radio" or "type=control". */
static bool parse_device_role(const struct web_settings_post *p, enum settings_device_role *role)
{
    if (field_is(p, "type=radio")) {
        *role = SETTINGS_DEVICE_ROLE_RADIO;
        return true;
    }
    if (field_is(p, "type=control")) {
        *role = SETTINGS_DEVICE_ROLE_CONTROL;
        return true;
    }
    return false;
}

static void finish_device_role(struct web_server *w, struct http_conn *c)
{
    enum settings_device_role role;
    const bool valid = parse_device_role(&w->post.form, &role);
    post_release(w);
    if (!valid) {
        send_status(w, c, 400, "Bad Request");
        return;
    }
    const enum settings_device_role current =
        is_panel(w->env.settings) ? SETTINGS_DEVICE_ROLE_CONTROL : SETTINGS_DEVICE_ROLE_RADIO;
    if (role == current) {
        send_status(w, c, 409, "Role already selected");
        return;
    }
    if (w->env.set_device_role == NULL || w->env.restart == NULL) {
        send_status(w, c, 503, "Role change unavailable");
        return;
    }
    struct web_snapshot *snap = take_snapshot(w, c, 0);
    if (snap == NULL) {
        send_status(w, c, 503, "Service Unavailable");
        return;
    }
    if (!w->env.set_device_role(w->env.ctx, role)) {
        snapshot_release(w, snap);
        send_status(w, c, 500, "Save failed");
        return;
    }
    struct web_request rq = {.route = WEB_ROUTE_MESSAGE};
    set_message(snap, "Device role saved. The unit is restarting.", false);
    plan_restart(&rq, 10, 10);
    respond(w, c, &rq, snap);
}

static int hex_value(char ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;   /* the page sends upper case */
}

/* Body of the twin-cat POST: "pass=XX", two upper-case hex digits, at most MODES_D_TS590_OPTION_MASK. The value applies at once:
 * 200 when it was also saved, 202 when the save failed (read-only flash). The reason phrase is the page's message. */
static void finish_twin_cat(struct web_server *w, struct http_conn *c)
{
    const struct web_settings_post *p = &w->post.form;
    int value = -1;
    if (p->field_len == sizeof "pass=00" - 1 && memcmp(p->field, "pass=", 5) == 0) {
        const int hi = hex_value(p->field[5]);
        const int lo = hex_value(p->field[6]);
        if (hi >= 0 && lo >= 0)
            value = hi * 16 + lo;
    }
    post_release(w);
    if (value < 0 || value > MODES_D_TS590_OPTION_MASK) {
        send_status(w, c, 400, "Bad Request");
        return;
    }
    if (w->env.ts590_pass_set == NULL) {
        send_status(w, c, 503, "Option unavailable");
        return;
    }
    if (w->env.ts590_pass_set(w->env.ctx, (uint8_t)value))
        send_status(w, c, 200, "Saved");
    else
        send_status(w, c, 202, "Applied, not saved");
}

/* Body of the audio-stream POST: "audio=0" (stream on) or "audio=1" (stream off). Answers like the twin-cat POST: 200 saved, 202
 * applied but not saved. */
static void finish_audio_stream(struct web_server *w, struct http_conn *c)
{
    const struct web_settings_post *p = &w->post.form;
    const bool valid = p->field_len == sizeof "audio=0" - 1 && memcmp(p->field, "audio=", 6) == 0 &&
                       (p->field[6] == '0' || p->field[6] == '1');
    const bool off = valid && p->field[6] == '1';
    post_release(w);
    if (!valid) {
        send_status(w, c, 400, "Bad Request");
        return;
    }
    if (w->env.audio_off_set == NULL) {
        send_status(w, c, 503, "Option unavailable");
        return;
    }
    if (w->env.audio_off_set(w->env.ctx, off))
        send_status(w, c, 200, "Saved");
    else
        send_status(w, c, 202, "Applied, not saved");
}

/* Body of the radio-power POST: "leave=1" (the end of a call leaves the radio on) or "leave=0". Answers like the audio-stream POST. */
static void finish_radio_power(struct web_server *w, struct http_conn *c)
{
    const struct web_settings_post *p = &w->post.form;
    const bool valid = p->field_len == sizeof "leave=0" - 1 && memcmp(p->field, "leave=", 6) == 0 &&
                       (p->field[6] == '0' || p->field[6] == '1');
    const bool leave = valid && p->field[6] == '1';
    post_release(w);
    if (!valid) {
        send_status(w, c, 400, "Bad Request");
        return;
    }
    if (leave_radio_on_state(w) == WEB_LEAVE_RADIO_ON_NONE) {
        send_status(w, c, 503, "Option unavailable");
        return;
    }
    if (w->env.leave_radio_on_set(w->env.ctx, leave))
        send_status(w, c, 200, "Saved");
    else
        send_status(w, c, 202, "Applied, not saved");
}

/* Body of the rx-playout POST: "rx=" and one digit each for smooth playout, loss concealment and adaptive delay ("rx=101").
 * Answers like the audio-stream POST. */
static void finish_rx_playout(struct web_server *w, struct http_conn *c)
{
    const struct web_settings_post *p = &w->post.form;
    bool valid = p->field_len == sizeof "rx=000" - 1 && memcmp(p->field, "rx=", 3) == 0;
    uint8_t bits = 0;
    static const uint8_t BIT[3] = {WEB_RX_SMOOTH, WEB_RX_CONCEAL, WEB_RX_ADAPT};
    for (unsigned i = 0; valid && i < 3; ++i) {
        const char d = p->field[3 + i];
        valid = d == '0' || d == '1';
        if (d == '1')
            bits |= BIT[i];
    }
    post_release(w);
    if (!valid) {
        send_status(w, c, 400, "Bad Request");
        return;
    }
    if (w->env.rx_playout_set == NULL) {
        send_status(w, c, 503, "Option unavailable");
        return;
    }
    if (w->env.rx_playout_set(w->env.ctx, bits))
        send_status(w, c, 200, "Saved");
    else
        send_status(w, c, 202, "Applied, not saved");
}

/* Body of the sidetone-sources POST (deviation from v2.95): "st=" and one digit each for key input, paddle and WinKeyer
 * ("st=011"). Writes only the OpenRRC options record; answers like the audio-stream POST. */
static void finish_sidetone_sources(struct web_server *w, struct http_conn *c)
{
    const struct web_settings_post *p = &w->post.form;
    bool valid = p->field_len == sizeof "st=000" - 1 && memcmp(p->field, "st=", 3) == 0;
    uint8_t bits = 0;
    static const uint8_t BIT[3] = {WEB_ST_KEY_INPUT, WEB_ST_PADDLE, WEB_ST_WINKEYER};
    for (unsigned i = 0; valid && i < 3; ++i) {
        const char d = p->field[3 + i];
        valid = d == '0' || d == '1';
        if (d == '1')
            bits |= BIT[i];
    }
    post_release(w);
    if (!valid) {
        send_status(w, c, 400, "Bad Request");
        return;
    }
    if (w->env.sidetone_sources_set == NULL) {
        send_status(w, c, 503, "Option unavailable");
        return;
    }
    if (w->env.sidetone_sources_set(w->env.ctx, bits))
        send_status(w, c, 200, "Saved");
    else
        send_status(w, c, 202, "Applied, not saved");
}

/* Body of the ddns-slot POST: "slot=" and the action with its slot number, "u1", "n0" or "d0" (new and delete do not use the number). */
static void finish_ddns_slot(struct web_server *w, struct http_conn *c)
{
    const struct web_settings_post *p = &w->post.form;
    const bool valid = p->field_len == sizeof "slot=u0" - 1 && memcmp(p->field, "slot=", 5) == 0 &&
                       (p->field[5] == 'n' || p->field[5] == 'u' || p->field[5] == 'd') &&
                       p->field[6] >= '0' && p->field[6] < '0' + DDNS_SLOTS_COUNT;
    const char action = valid ? p->field[5] : '\0';
    const unsigned slot = valid ? (unsigned)(p->field[6] - '0') : 0;
    post_release(w);
    if (!valid) {
        send_status(w, c, 400, "Bad Request");
        return;
    }
    if (is_panel(w->env.settings) || w->env.ddns_slots_action == NULL) {
        send_status(w, c, 503, "Option unavailable");
        return;
    }
    switch (w->env.ddns_slots_action(w->env.ctx, action, slot)) {
    case DDNS_SLOTS_OK:
        w->settings_dirty = true;
        send_status(w, c, 200, "Saved");
        break;
    case DDNS_SLOTS_FULL: send_status(w, c, 409, "No free slot"); break;
    case DDNS_SLOTS_NO_HOST: send_status(w, c, 422, "No host name"); break;
    case DDNS_SLOTS_BAD_SLOT: send_status(w, c, 404, "Empty slot"); break;
    case DDNS_SLOTS_FLASH_ERROR: send_status(w, c, 500, "Not saved"); break;
    }
}

static int post_byte(void *ctx, int pcb, const char *path, int state, uint8_t byte)
{
    (void)path;
    (void)state;
    struct web_server *w = ctx;
    struct http_conn *c = http_server_find_conn(&w->http, pcb);
    if (c == NULL || w->post.kind == WEB_POST_NONE || w->post.owner_pcb != pcb) {
        return 0;
    }
    struct web_settings_post *p = &w->post.form;
    switch (w->post.kind) {
    case WEB_POST_KIND_SETTINGS: {
        struct web_form_env fe = {
            .settings = w->env.settings,
            .is_panel = is_panel(w->env.settings),
            .hw_rev = w->env.hw_rev,
            .auth = c->auth,
            .enforce_visibility = true,
            .log = w->http.hal.log,
            .log_ctx = w->http.hal.ctx,
        };
        if (web_settings_post_byte(p, &fe, byte) == WEB_POST_START) {
            finish_settings(w, c);
            return 0;
        }
        return HTTP_POST_BODY_STATE;
    }
    case WEB_POST_KIND_DEVICE_ROLE:
    case WEB_POST_KIND_TWIN_CAT:
    case WEB_POST_KIND_AUDIO_STREAM:
    case WEB_POST_KIND_RADIO_POWER:
    case WEB_POST_KIND_RX_PLAYOUT:
    case WEB_POST_KIND_SIDETONE_SOURCES:
    case WEB_POST_KIND_DDNS_SLOT:
        p->field[p->field_len++] = (char)byte;   /* header phase limits this body to one short field */
        if (--p->content_length != 0)
            return HTTP_POST_BODY_STATE;
        if (w->post.kind == WEB_POST_KIND_DEVICE_ROLE)
            finish_device_role(w, c);
        else if (w->post.kind == WEB_POST_KIND_AUDIO_STREAM)
            finish_audio_stream(w, c);
        else if (w->post.kind == WEB_POST_KIND_RADIO_POWER)
            finish_radio_power(w, c);
        else if (w->post.kind == WEB_POST_KIND_RX_PLAYOUT)
            finish_rx_playout(w, c);
        else if (w->post.kind == WEB_POST_KIND_SIDETONE_SOURCES)
            finish_sidetone_sources(w, c);
        else if (w->post.kind == WEB_POST_KIND_DDNS_SLOT)
            finish_ddns_slot(w, c);
        else
            finish_twin_cat(w, c);
        return 0;
    case WEB_POST_KIND_PROFILES:
    case WEB_POST_KIND_LOGIN:
        if (p->content_length > 0) {
            p->content_length--;
        }
        if (w->post.kind == WEB_POST_KIND_PROFILES) {
            if (byte != '&') {
                if (p->field_len < sizeof p->field - 1) {
                    p->field[p->field_len++] = (char)byte;
                } else {
                    p->field_overflow = true;
                }
            }
            if (byte == '&' || p->content_length == 0) {
                profile_field(w);
            }
        }
        if (p->content_length > 0) {
            return HTTP_POST_BODY_STATE;
        }
        if (w->post.kind == WEB_POST_KIND_PROFILES) {
            finish_profiles(w, c);
        } else {
            post_release(w);
            answer_simple(w, c, WEB_ROUTE_REDIRECT, "/");
        }
        return 0;
    case WEB_POST_KIND_IMPORT:
        if (settings_import_byte(&w->post.import, byte) == SETTINGS_IMPORT_STATE_DONE) {
            finish_import(w, c);
            return 0;
        }
        return HTTP_POST_BODY_STATE;
    case WEB_POST_NONE:
    default:
        return 0;
    }
}

/* ---- init ----------------------------------------------------------------------------------------------- */

bool web_server_init(struct web_server *w, const struct http_hal *hal, const struct web_env *env)
{
    if (hal->tcp_write == NULL || hal->tcp_output == NULL || hal->tcp_close == NULL || hal->tcp_sndbuf == NULL ||
        env->settings == NULL || env->build_stamp == NULL || env->snapshot_storage == NULL || env->snapshot_count == 0 ||
        env->snapshot_count > WEB_SNAPSHOTS_MAX) {
        return false;
    }
    memset(w, 0, sizeof *w);
    w->env = *env;
    struct http_hal h = *hal;
    h.route_ctx = w;
    h.get_dispatch = get_dispatch;
    h.post_dispatch = post_dispatch;
    h.post_byte = post_byte;
    for (size_t i = 0; i < HTTP_MAX_CONNECTIONS; ++i)
        w->waiting_pcb[i] = -1;

    struct http_accounts accounts;
    memset(&accounts, 0, sizeof accounts);
    fill_accounts(&accounts, env->settings);
    http_server_init(&w->http, &h, &accounts, GET_TABLE, WEB_ROUTE_COUNT, POST_TABLE, WEB_POST_ROUTE_COUNT);
    post_release(w);
    return true;
}
