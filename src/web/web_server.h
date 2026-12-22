/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The RRC-1258 web UI: routes, authorisation, snapshots and chunked answers on top of `http_server`.
 *
 * `web_server` owns an `http_server` and fills in its GET/POST tables and its page callbacks. Every
 * answer is a pure function of a snapshot taken when the request arrives (web_pages.h). It is built into
 * a window of the sink in the transport's own piece buffer (html_sink_init_window), so no buffer for a whole page exists:
 * an answer that does not fit the transport's send buffer at once is streamed, and every piece is built by running the
 * generator again over the job's snapshot and keeping the bytes of that piece.
 * All unit state (save, restart, SIP session,
 * Wi-Fi, profile flash, message log) is reached through `web_env`; nothing here is global.
 *
 * Use: web_server_init(), then feed the transport events to `w->http` with http_server_on_recv /
 * http_server_on_sent / http_server_on_close, and web_server_accept() for new connections. Call web_server_poll() once per main-loop pass. */
#ifndef RRC_NET_WEB_SERVER_H
#define RRC_NET_WEB_SERVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "web/http_server.h"
#include "web/settings_import.h"
#include "web/web_forms.h"
#include "web/web_pages.h"

enum {
    WEB_JOBS = HTTP_MAX_CONNECTIONS,   /* streamed answers: one per connection */
    WEB_SNAPSHOTS_MAX = 4,             /* most snapshot slots a platform can hand over */
    WEB_QUERY_MAX = 64,
    WEB_ROUTE_COUNT = 29,
    WEB_POST_ROUTE_COUNT = 12
};

enum web_route {
    WEB_ROUTE_FRAMESET, WEB_ROUTE_ROBOTS, WEB_ROUTE_MENU, WEB_ROUTE_BANNER, WEB_ROUTE_UTILS_JS,
    WEB_ROUTE_CONTENTS_CSS, WEB_ROUTE_MAIN_CSS, WEB_ROUTE_LOGO, WEB_ROUTE_INFO, WEB_ROUTE_UPDATE,
    WEB_ROUTE_SETTINGS, WEB_ROUTE_BOOT, WEB_ROUTE_HELP_SETTINGS, WEB_ROUTE_EMPTY, WEB_ROUTE_STATUS,
    WEB_ROUTE_WIFISCAN, WEB_ROUTE_RESTART, WEB_ROUTE_APPLY, WEB_ROUTE_FAVICON, WEB_ROUTE_EXPORT_HTML,
    WEB_ROUTE_DYNDNS, WEB_ROUTE_EXPORT_BIN, WEB_ROUTE_IMPORT_FORM, WEB_ROUTE_PROFILES,
    WEB_ROUTE_HELP_EXPORT, WEB_ROUTE_DEVICE_ROLE, WEB_ROUTE_HELP_PROFILE, WEB_ROUTE_TWIN_CAT, WEB_ROUTE_EXPORT_FULL,
    /* answers produced by POST handlers and actions */
    WEB_ROUTE_MESSAGE, WEB_ROUTE_REDIRECT, WEB_ROUTE_APPLY_PROMPT, WEB_ROUTE_RESTART_PROMPT
};

/* Platform services. Everything is optional unless marked; a missing provider shows as "not available". */
struct web_env {
    void *ctx;
    struct settings *settings;              /* required: the live image, changed by POSTs and imports */
    uint8_t hw_rev;
    bool mini_variant;
    const char *build_stamp;                /* required: "May  4 2019 08:32:26" style build date and time */
    struct settings_migrate_params migrate; /* version migration of imported files */
    struct web_text text;                   /* row captions and option lists of the setup pages */
    const struct web_profile_ops *profile_ops;

    /* The strings it sets (compiler, build stamp, build ID, Wi-Fi network) are kept by reference in the snapshot, so
     * they must stay valid and unchanged until the page is served: constants, or storage that outlives the request. */
    void (*system_info)(void *ctx, struct system_info_data *out);
    void (*status)(void *ctx, struct status_page_input *out);
    /* Fills up to `max` results; returns the count, or -1 when there is no Wi-Fi module. */
    int (*wifi_scan)(void *ctx, struct web_wifi_network *out, size_t max);
    /* Where wifi_scan writes (WEB_WIFI_MAX entries, shared by the answers, one scan at a time). NULL: as without a Wi-Fi module. */
    struct web_wifi_network *wifi_storage;
    /* Memory for the snapshots of the answers in flight (unit state copied when a request arrives; a streamed answer keeps its slot
     * until it ends). Required: 1 to WEB_SNAPSHOTS_MAX slots, each about 2.6 KB; with all slots busy a new answer that reads the
     * unit state is refused with 503. */
    struct web_snapshot *snapshot_storage;
    size_t snapshot_count;
    void (*profiles)(void *ctx, struct web_profile_entry out[WEB_PROFILE_COUNT], uint8_t *selected, bool *any_exists);
    size_t (*dyndns_message)(void *ctx, char *out, size_t cap);
    void (*dyndns_status)(void *ctx, char *out, size_t cap);   /* one sentence for the Dynamic DNS page; may be NULL */
    /* Binary assets by URI ("/openrrc.svg", "/favicon.ico"); false: not available (404). */
    bool (*asset)(void *ctx, const char *path, const uint8_t **data, size_t *len);

    void (*toggle_sip)(void *ctx);                           /* /status.htm?P... */
    bool (*save_settings)(void *ctx, bool write_backup);     /* false: not saved */
    void (*restart)(void *ctx, uint32_t delay_ms, uint32_t reason);
    void (*clear_message_log)(void *ctx);                    /* /?clearmsgs */
    /* Saves the role shared by all profiles; false leaves the live settings unchanged. */
    bool (*set_device_role)(void *ctx, enum settings_device_role role);
    /* OpenRRC option of program mode 20 (deviation, not in v2.95): CAT filter and pass-through (radio/modes_d.h enum modes_d_ts590_pass).
     * get: the running value. set: applies `value` at once and saves it; false when the save failed (the running value
     * still changed). Both NULL: the page says the option is not available. */
    uint8_t (*ts590_pass_get)(void *ctx);
    bool (*ts590_pass_set)(void *ctx, uint8_t value);
    /* OpenRRC option (deviation, not in v2.95): audio stream off, any program mode (app_audio_off_set). get: the running state.
     * set: applies it at once and saves it; false when the save failed (the running state still changed). Both NULL: the
     * Advanced page does not show the option. */
    bool (*audio_off_get)(void *ctx);
    bool (*audio_off_set)(void *ctx, bool off);
    /* OpenRRC option (deviation from v2.95), radio unit: leave the radio on when a call ends. set: applies at once and saves;
     * false when the save failed. Both NULL, or get answers NONE: the Radio page does not show it and the POST is refused. */
    enum web_leave_radio_on (*leave_radio_on_get)(void *ctx);
    bool (*leave_radio_on_set)(void *ctx, bool leave);
    /* OpenRRC options (deviation, not in v2.95): receive playout, WEB_RX_* bits (web_pages.h). set: takes effect on the next
     * call and saves; false when the save failed. Both NULL: the Audio page does not show them. */
    uint8_t (*rx_playout_get)(void *ctx);
    bool (*rx_playout_set)(void *ctx, uint8_t bits);
    /* OpenRRC options (deviation, not in v2.95): per-source local sidetone switches, WEB_ST_* bits (web_pages.h).
     * set: applies at once and saves only the OpenRRC options record; false when the save failed. Both NULL: not shown. */
    uint8_t (*sidetone_sources_get)(void *ctx);
    bool (*sidetone_sources_set)(void *ctx, uint8_t bits);
    /* Saved DDNS accounts (OpenRRC, settings/ddns_slots.h), radio unit. get: fills the host names, returns the slot that equals the
     * live account or -1. action, on the live settings (not saved: Apply changes): 'u' loads `slot`, 'n' starts a new account,
     * 'd' deletes the live account and its slot. Both NULL: the page does not show them. */
    int (*ddns_slots_get)(void *ctx, char hosts[DDNS_SLOTS_COUNT][SETTINGS_DDNS_NAME_MAX + 1]);
    enum ddns_slots_status (*ddns_slots_action)(void *ctx, char action, unsigned slot);
    /* OpenRRC part of a full backup (settings/openrrc_backup.h). get: builds it (at most OPENRRC_BACKUP_MAX bytes); returns the
     * length, 0 when it cannot be read. restore: applies it at once and saves it; false when a save failed. NULL: the full
     * backup answers an error, and an import leaves the part of the file alone. */
    size_t (*backup_get)(void *ctx, uint8_t *out, size_t cap);
    bool (*backup_restore)(void *ctx, const struct openrrc_backup *b);
};

struct web_request {
    enum web_route route;
    char query[WEB_QUERY_MAX];
    bool restart;                    /* call env->restart once the answer has ended */
    uint32_t restart_delay_ms;
    uint32_t restart_reason;
};

struct web_server;

struct web_job {
    bool used;
    struct web_server *owner;
    size_t offset;                   /* bytes of the answer already handed to the transport */
    size_t total;
    struct web_request request;
    struct web_snapshot *snapshot;   /* slot of env.snapshot_storage, owned by the job; NULL for answers that read no unit state */
};

/* The POST currently being received (one at a time). */
enum web_post_kind {
    WEB_POST_NONE, WEB_POST_KIND_SETTINGS, WEB_POST_KIND_PROFILES, WEB_POST_KIND_LOGIN, WEB_POST_KIND_IMPORT,
    WEB_POST_KIND_DEVICE_ROLE, WEB_POST_KIND_TWIN_CAT, WEB_POST_KIND_AUDIO_STREAM, WEB_POST_KIND_RADIO_POWER, WEB_POST_KIND_RX_PLAYOUT,
    WEB_POST_KIND_SIDETONE_SOURCES, WEB_POST_KIND_DDNS_SLOT
};

struct web_post {
    enum web_post_kind kind;
    int owner_pcb;
    union {                          /* one POST at a time: the forms and the file upload never overlap */
        struct {
            struct web_settings_post form;   /* header phase and field buffer of the three urlencoded forms */
            struct web_profiles_result profiles;
            bool same_origin_header;        /* the script-only POSTs require a non-CORS-safelisted header */
        };
        struct settings_import import;
    };
};

struct web_server {
    struct http_server http;
    struct web_env env;
    bool settings_dirty;             /* a field changed and is not saved yet */
    struct web_post post;
    struct web_job jobs[WEB_JOBS];
    bool snapshot_used[WEB_SNAPSHOTS_MAX];   /* slots of env.snapshot_storage held by an answer in flight */
    /* Per connection slot: pcb of a deferred settings GET or one waiting for a snapshot (-1: none). The
     * request itself stays in the connection's uri. The GET waits because
     * the port has fewer snapshot slots than connections, and the frameset loads its frames in parallel
     * (main + help), so a refusal showed "Service Unavailable" in a frame. */
    int waiting_pcb[HTTP_MAX_CONNECTIONS];
};

/* `hal` is the transport: tcp_write, tcp_output, tcp_close, tcp_sndbuf (required), log and the /flash
 * staging callbacks; its get_dispatch / post_dispatch / post_byte / route_ctx are replaced. Returns false
 * when a required member is missing. */
bool web_server_init(struct web_server *w, const struct http_hal *hal, const struct web_env *env);

/* Serve one deferred GET or one streaming piece, outside the network callbacks. */
void web_server_poll(struct web_server *w);

/* New connection: refreshes the web accounts from the settings first, then http_server_on_accept. */
struct http_conn *web_server_accept(struct web_server *w, int pcb);
/* Call after the settings changed behind the server's back (console editor). */
void web_server_sync_accounts(struct web_server *w);

#endif
