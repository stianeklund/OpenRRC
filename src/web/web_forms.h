/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Web form handling of the RRC-1258 setup pages: urlencoded POST bodies, field-to-setting mapping,
 * validation and apply logic for /settings, /profilesPOST and /login, plus the small query actions
 * (/rst token, /pid). The vendor's /setrrcdevice query is not served; the device-role POST in
 * web_server.c replaces it.
 *
 * Nothing here touches TCP or flash: the HTTP layer feeds header lines and body bytes, the typed
 * settings image (settings/settings.h) is changed in place, and everything with a side effect on
 * the unit (save, restart, profile switch) is reported in the result for the caller to carry out. */
#ifndef RRC_NET_WEB_FORMS_H
#define RRC_NET_WEB_FORMS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "web/http_server.h"
#include "settings/settings.h"
#include "util/log_line.h"

enum {
    WEB_FORM_NAME_MAX = 32,        /* longest settings key is 20 characters */
    WEB_FORM_VALUE_MAX = 256,      /* decoded value; the longest settings string is 32 characters */
    WEB_FORM_FIELD_MAX = 3 * WEB_FORM_VALUE_MAX + WEB_FORM_NAME_MAX, /* one encoded name=value pair */
    WEB_FORM_REFURL_MAX = 64,      /* size of the redirect target buffer */
    WEB_FORM_PROFILE_NAME_MAX = 25 /* names shorter than 26 characters are accepted */
};

/* ---- field decoding ------------------------------------------------------------------------ */

enum web_form_status {
    WEB_FORM_OK = 0,
    WEB_FORM_ERR_EMPTY,       /* empty field, or a field that starts with '&' ("Missing variable data") */
    WEB_FORM_ERR_NO_VALUE,    /* no '=' in the field */
    WEB_FORM_ERR_ESCAPE,      /* '%' without two hex digits */
    WEB_FORM_ERR_TOO_LONG     /* name or value does not fit the output buffers */
};

/* Decodes one "name=value" pair (no '&'): '+' becomes a space, %XX a byte. The name
 * ends at the first '=', and a further literal '=' moves the start of the value (the value is the
 * text after the last literal '='); an encoded %3D never splits. */
enum web_form_status web_form_decode_pair(const char *pair, size_t len, char *name, size_t name_cap,
                                          char *value, size_t value_cap);

/* ---- applying one field to the settings image ---------------------------------------------- */

enum web_form_outcome {
    WEB_FORM_CHANGED,      /* stored, bytes differ */
    WEB_FORM_UNCHANGED,    /* stored, same bytes */
    WEB_FORM_IGNORED,      /* firmware placeholder: port 12999 keeps the old value */
    WEB_FORM_UNKNOWN_KEY,  /* no such setting for this unit ("Unknown form variable") */
    WEB_FORM_REJECTED,     /* failed validation, field untouched (see `status`) */
    WEB_FORM_DENIED        /* field not writable for this login (web account rules) */
};

/* Field names of the DDNS server rows on settings page 4 (an OpenRRC addition, not in the v2.95 setup table). */
#define WEB_FORM_DDNS_SERVER "ddnsServer"
#define WEB_FORM_DDNS_CHECK "ddnsCheck"

struct web_form_env {
    struct settings *settings;
    bool is_panel;                 /* "Control panel" unit: picks the OUTn mode table and visibility */
    uint8_t hw_rev;                /* hardware revision, hides fields of other revisions */
    enum http_auth_level auth;     /* login level of the submitting connection */
    bool enforce_visibility;       /* true: fields the setup page would not show are UNKNOWN_KEY */
    /* Console debug sink for the /settings POST lines (may be NULL); each line ends in '\n'. */
    log_fn log;
    void *log_ctx;
};

/* An account field is writable only when the setup page shows it for this login level, so a
 * secondary account cannot change the primary credentials. */
bool web_form_account_field_writable(const struct settings *s, enum settings_id id, enum http_auth_level auth);

/* `status` (optional) receives the validation result for WEB_FORM_REJECTED. Action fields (the
 * OUTn on/off buttons) toggle the stored byte whatever the value is. */
enum web_form_outcome web_form_apply_field(const struct web_form_env *env, const char *name, const char *value,
                                           enum settings_status *status);

/* ---- /settings POST ------------------------------------------------------------------------ */

enum web_post_state {
    WEB_POST_START = 0,       /* handler returns this when finished (or on a fresh request) */
    WEB_POST_HEADERS = 1,     /* header lines: Content-Type and Content-Length */
    WEB_POST_BLANK = 2,       /* waiting for the blank line that ends the headers */
    WEB_POST_BODY = 3         /* body bytes, fed one at a time */
};

struct web_post_summary {
    unsigned changed, unchanged, ignored, unknown, rejected, denied, malformed;
};

struct web_settings_post {
    int state;
    bool saw_urlencoded;
    uint16_t content_length;     /* remaining body bytes */
    char field[WEB_FORM_FIELD_MAX];
    size_t field_len;
    bool field_overflow;
    char refurl[WEB_FORM_REFURL_MAX];
    struct web_post_summary summary;
    bool dirty;                  /* a field changed since boot, the apply button shows */
    bool finished;               /* the last body byte was consumed; read the result */
};

void web_settings_post_init(struct web_settings_post *p);

/* Header phase: `line` is one header line without its line terminator. Returns the new state. */
int web_settings_post_line(struct web_settings_post *p, int state, const char *line);
/* Body phase: one byte per call. Fields are applied at every '&' and at the last byte. Returns the
 * new state (WEB_POST_START once the body is complete). */
int web_settings_post_byte(struct web_settings_post *p, const struct web_form_env *env, uint8_t byte);

/* The redirect target is only used when it is a relative path made of URL-safe characters
 * (Deviation: v2.95 copies any text into the page). Returns "" when there is none. */
const char *web_settings_post_redirect(const struct web_settings_post *p);

/* Minimal neutral answers. Both return the length written, 0 when `cap` is too small. */
size_t web_form_build_redirect(char *out, size_t cap, const char *url);
size_t web_form_build_apply_prompt(char *out, size_t cap);

/* ---- /profilesPOST ------------------------------------------------------------------------- */

struct web_profile_ops {
    void *ctx;
    /* "newProfile": make profile 0..5 the active one (settings_store_switch_profile). */
    bool (*switch_profile)(void *ctx, uint8_t profile);
    /* "name<i>": store the name of profile i + 1 (flash profile table). */
    void (*set_name)(void *ctx, uint8_t index, const char *name);
};

struct web_profiles_result {
    bool profile_changed;   /* newProfile switched: the page shows the restart hint */
    bool use_cw_pot;        /* new value of the CW pot selector byte */
    unsigned names_set;
    unsigned rejected;
};

/* Applies one decoded pair; "useCWpot" is stored in settings image byte 0x4ee. */
void web_profiles_apply_field(const struct web_profile_ops *ops, struct settings *settings, const char *name,
                              const char *value, struct web_profiles_result *result);

#endif
