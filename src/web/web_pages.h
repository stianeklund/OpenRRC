/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Page generators of the RRC-1258 web UI: every page of the GET table that is text, built into a bounded
 * sink as a complete HTTP answer (status line, headers, document).
 * Markup is this project's own; URIs, frame and form-field names, query formats and behaviours
 * follow v2.95.
 *
 * A page is a pure function of a `web_snapshot` and the query string, so the same answer can be
 * rebuilt for every piece of a streamed response (web_server.h). Nothing here touches the network,
 * flash or the unit state. */
#ifndef RRC_NET_WEB_PAGES_H
#define RRC_NET_WEB_PAGES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "system/system_info.h"
#include "web/html_sink.h"
#include "web/http_server.h"
#include "web/status_page.h"
#include "settings/ddns_slots.h"
#include "settings/openrrc_backup.h"
#include "settings/settings.h"

enum {
    WEB_MESSAGE_MAX = 512,
    WEB_WIFI_MAX = 32,
    WEB_SSID_MAX = 33,
    WEB_PROFILE_COUNT = 5,
    WEB_PROFILE_NAME_MAX = 26    /* 25 characters + NUL */
};

struct web_wifi_network {
    char ssid[WEB_SSID_MAX];
    char security[16];
    char rssi[16];
    uint8_t channel;
};

struct web_profile_entry {
    bool exists;
    char name[WEB_PROFILE_NAME_MAX];
};

enum { WEB_TS590_PASS_NONE = 0xff, WEB_AUDIO_OFF_NONE = 0xff };   /* above every pass-through value (enum modes_d_ts590_pass) */
/* OpenRRC receive playout options as bits (web_snapshot.rx_playout); NONE: not offered. */
enum { WEB_RX_SMOOTH = 1, WEB_RX_CONCEAL = 2, WEB_RX_ADAPT = 4, WEB_RX_PLAYOUT_NONE = 0xff };
/* OpenRRC local sidetone sources as bits (web_snapshot.sidetone_sources; deviation from v2.95); NONE: not offered. */
enum { WEB_ST_KEY_INPUT = 1, WEB_ST_PADDLE = 2, WEB_ST_WINKEYER = 4, WEB_SIDETONE_SOURCES_NONE = 0xff };

/* Everything a page prints. The status struct points into the string arrays that follow it
 * (web_snapshot_link_strings repairs the pointers after a copy). The system-info strings are not copied:
 * web_env.system_info hands out text that stays valid while a page is served (web_server.h). */
/* OpenRRC option "leave radio on"; NONE: not offered (control unit, or a program mode without it). */
/* web_snapshot.ddns_slot_current: the live DDNS account is in no slot; the page does not offer the slots. */
enum { WEB_DDNS_SLOT_NONE = -1, WEB_DDNS_SLOTS_NOT_OFFERED = -2 };
enum web_leave_radio_on { WEB_LEAVE_RADIO_ON_NONE = 0, WEB_LEAVE_RADIO_ON_OFF, WEB_LEAVE_RADIO_ON_ON };

struct web_snapshot {
    struct settings settings;
    bool is_panel;
    uint8_t hw_rev;
    bool mini_variant;
    bool settings_dirty;             /* a setting changed since boot: the Apply button shows */
    enum http_auth_level auth;       /* login level of the requester */
    bool device_role_writable;       /* primary admin and a platform that can save and restart */
    uint8_t ts590_pass;              /* TS-590 twin pass-through, running value; WEB_TS590_PASS_NONE: option not offered */
    uint8_t leave_radio_on;          /* enum web_leave_radio_on */
    uint8_t audio_off;               /* OpenRRC option "audio stream off": 0 on, 1 off; WEB_AUDIO_OFF_NONE: option not offered */
    uint8_t rx_playout;              /* OpenRRC receive playout options, WEB_RX_* bits; WEB_RX_PLAYOUT_NONE: not offered */
    uint8_t sidetone_sources;        /* OpenRRC local sidetone sources, WEB_ST_* bits; WEB_SIDETONE_SOURCES_NONE: not offered */

    int8_t ddns_slot_current;        /* slot that equals the live DDNS account, or WEB_DDNS_SLOT_NONE / WEB_DDNS_SLOTS_NOT_OFFERED */
    char ddns_slots[DDNS_SLOTS_COUNT][SETTINGS_DDNS_NAME_MAX + 1];   /* host names of the saved DDNS accounts; "" = free */

    struct status_page_input status;
    char status_dns[64], status_profile[32], status_external_ip[48], status_nat[32], status_quality[24], status_agent[48];
    struct system_info_data info;

    bool wifi_present;
    size_t wifi_count;
    const struct web_wifi_network *wifi;   /* wifi_count entries; the owner (web_env.wifi_storage) outlives the page */

    size_t backup_len;               /* bytes in `backup`; 0 except in the answer of /exportFull */
    union {                          /* a full backup prints no profiles and no message: no RAM of its own */
        struct {
            struct web_profile_entry profiles[WEB_PROFILE_COUNT];
            uint8_t profile_selected;        /* 0 = Default */
            bool profile_exists_any;         /* a profile slot is in use */

            char message[WEB_MESSAGE_MAX];   /* text of the answer pages (import result, DDNS message, ...); on a settings page the DDNS status line */
        };
        uint8_t backup[OPENRRC_BACKUP_MAX];  /* the OpenRRC part of a full backup */
    };
};

/* Points the string members of `snap->status` and `snap->info` at the snapshot's own arrays. */
void web_snapshot_link_strings(struct web_snapshot *snap);

/* Row captions and option lists of the setup table, which the table itself does not carry. Both
 * callbacks are optional (NULL): the key is the caption and a text field is the control. */
struct web_text {
    void *ctx;
    const char *(*label)(void *ctx, enum settings_id id);
    /* Option `index` of a drop-down (value and caption); false at the end. False at index 0: no drop-down. */
    bool (*option)(void *ctx, enum settings_id id, size_t index, char *value, size_t value_cap, char *caption,
                   size_t caption_cap);
};

/* Short text of the banner / frameset title: "RRC-1258[ MkII]: Control|Radio [unit id]" (unit id escaped). */
void web_page_unit_title(struct html_sink *out, const struct web_snapshot *snap);

/* Navigation. */
void web_page_frameset(struct html_sink *out, const struct web_snapshot *snap);
void web_page_menu(struct html_sink *out, const struct web_snapshot *snap);
void web_page_banner(struct html_sink *out, const struct web_snapshot *snap);
void web_page_empty(struct html_sink *out);

/* Static assets. */
void web_page_robots(struct html_sink *out);
void web_page_main_css(struct html_sink *out);
void web_page_contents_css(struct html_sink *out);
void web_page_utils_js(struct html_sink *out);

/* Data pages. */
void web_page_info_table(struct html_sink *out, const struct system_info_data *info);   /* body only */
void web_page_info(struct html_sink *out, const struct web_snapshot *snap);
/* OpenRRC option page of program mode 20 (Kenwood CAT controller): the filter bit and its pass-through groups. */
void web_page_twin_cat(struct html_sink *out, const struct web_snapshot *snap);
void web_page_status(struct html_sink *out, const struct web_snapshot *snap);
void web_page_wifiscan(struct html_sink *out, const struct web_snapshot *snap);
void web_page_profiles(struct html_sink *out, const struct web_snapshot *snap, const char *query);
/* Returns false (nothing written) when the query is not `<c><digit>` (answer: "No valid parameter"). */
bool web_page_settings(struct html_sink *out, const struct web_snapshot *snap, const struct web_text *text,
                       const char *query);
/* Preformatted, escaped `snap->message`. */
void web_page_dyndns(struct html_sink *out, const struct web_snapshot *snap);

/* Help and forms. The settings and profile help is on the pages themselves; /helpsettings.htm and /profilehlp.htm answer
 * with web_page_empty(). */
void web_page_help_export(struct html_sink *out);
/* Device role page (Maintenance): the role form, for a primary web administrator. */
void web_page_device_role(struct html_sink *out, const struct web_snapshot *snap);
/* Backup & firmware page (settings exports and import, application and bootloader uploads), and the confirmation page of
 * Restart device. */
void web_page_maintenance(struct html_sink *out);
void web_page_restart_prompt(struct html_sink *out);

/* Answers with a text of their own. `text` is placed in the body as given (callers pass trusted
 * markup or escape it first); no-cache. */
void web_page_message(struct html_sink *out, const char *text);
/* Meta-refresh answer (LF framed, as in v2.95) to a relative URL. */
void web_page_redirect(struct html_sink *out, const char *url);
/* "Apply changes" form answer of the settings POST. */
void web_page_apply_prompt(struct html_sink *out);
/* Plain error answers. */
void web_page_error(struct html_sink *out, unsigned code, const char *reason);

#endif
