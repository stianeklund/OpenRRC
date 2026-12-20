/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web/web_forms.h"

#include <stdint.h>
#include <string.h>

#include "util/fmt.h"
#include "util/text_find.h"

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

/* atoi() for decimal text: leading digits only, 0 when there are none, saturating. */
static uint32_t decimal_prefix(const char *text)
{
    uint64_t v = 0;
    while (is_digit(*text)) {
        v = v * 10u + (uint64_t)(*text - '0');
        if (v > 0xffffffffu) return 0xffffffffu;
        ++text;
    }
    return (uint32_t)v;
}

/* Number parsing of the /profilesPOST handler: leading white space, an optional sign, digits, a
 * 32-bit long that saturates. The result is the int's bit pattern, so "-1" reads as 0xffffffff and the callers' `& 0xff` give 255. */
static uint32_t atoi_bits(const char *text)
{
    while (*text == ' ' || (*text >= '\t' && *text <= '\r')) ++text;
    bool negative = false;
    if (*text == '+' || *text == '-') {
        negative = *text == '-';
        ++text;
    }
    uint64_t v = 0;
    const uint64_t limit = negative ? UINT64_C(0x80000000) : UINT64_C(0x7fffffff);
    while (is_digit(*text)) {
        v = v * 10u + (uint64_t)(*text - '0');
        if (v > limit) v = limit;
        ++text;
    }
    return negative ? (uint32_t)(0u - (uint32_t)v) : (uint32_t)v;
}

/* ---- field decoding -------------------------------------------------------------------------- */

enum web_form_status web_form_decode_pair(const char *pair, size_t len, char *name, size_t name_cap,
                                          char *value, size_t value_cap)
{
    if (len == 0 || pair[0] == '&')
        return WEB_FORM_ERR_EMPTY;
    if (len > WEB_FORM_FIELD_MAX)
        return WEB_FORM_ERR_TOO_LONG;

    char decoded[WEB_FORM_FIELD_MAX + 1];
    size_t n = 0;
    size_t name_end = 0;
    size_t value_start = 0;
    bool have_value = false;
    for (size_t i = 0; i < len; ++i) {
        char c = pair[i];
        if (c == '=') {
            if (!have_value)
                name_end = n;
            have_value = true;
            decoded[n++] = '\0';
            value_start = n;
        } else if (c == '+') {
            decoded[n++] = ' ';
        } else if (c == '%') {
            if (len - i < 3)
                return WEB_FORM_ERR_ESCAPE;
            int hi = hex_value(pair[i + 1]);
            int lo = hex_value(pair[i + 2]);
            if (hi < 0 || lo < 0 || (hi == 0 && lo == 0))
                return WEB_FORM_ERR_ESCAPE;
            decoded[n++] = (char)(hi * 16 + lo);
            i += 2;
        } else {
            decoded[n++] = c;
        }
    }
    if (!have_value)
        return WEB_FORM_ERR_NO_VALUE;
    decoded[n] = '\0';
    if (name_end >= name_cap || (n - value_start) >= value_cap)
        return WEB_FORM_ERR_TOO_LONG;
    memcpy(name, decoded, name_end);
    name[name_end] = '\0';
    memcpy(value, decoded + value_start, n - value_start + 1);
    return WEB_FORM_OK;
}

/* ---- applying a field ------------------------------------------------------------------------ */

static bool account_field(enum settings_id id, bool *primary, bool *is_password)
{
    switch (id) {
    case SETTING_WEBUSR1: *primary = true; *is_password = false; return true;
    case SETTING_WEBPWD1: *primary = true; *is_password = true; return true;
    case SETTING_WEBUSR2: *primary = false; *is_password = false; return true;
    case SETTING_WEBPWD2: *primary = false; *is_password = true; return true;
    default: return false;
    }
}

bool web_form_account_field_writable(const struct settings *s, enum settings_id id, enum http_auth_level auth)
{
    bool primary, is_password;
    if (!account_field(id, &primary, &is_password))
        return true;
    /* The page shows an account row when the login level reaches the account's own level, when the
     * account has no user name, or when its password is empty (first byte 0). */
    enum http_auth_level need = primary ? HTTP_AUTH_PRIMARY : HTTP_AUTH_SECONDARY;
    if (auth >= need)
        return true;
    const enum settings_id user = primary ? SETTING_WEBUSR1 : SETTING_WEBUSR2;
    const enum settings_id pass = primary ? SETTING_WEBPWD1 : SETTING_WEBPWD2;
    return settings_get_string(s, user)[0] == '\0' || settings_get_string(s, pass)[0] == '\0';
}

static bool is_port_placeholder(const struct settings_field *f, const char *value)
{
    if (f->kind != SETTING_KIND_U16)
        return false;
    if (strcmp(f->key, "CMDPort") != 0 && strcmp(f->key, "AudioPort") != 0 && strcmp(f->key, "SIPPort") != 0)
        return false;
    return (decimal_prefix(value) & 0xffffu) == 12999u;
}

/* OpenRRC addition: the DDNS update server and IP check server, which v2.95 sets only on the serial console. They are used
 * with provider "Custom"; provider 0 (members.dyndns.org) fills in its own servers, so the fields are ignored then. */
static bool ddns_name_field(const char *name, enum settings_ddns_name *which)
{
    if (strcmp(name, WEB_FORM_DDNS_SERVER) == 0) {
        *which = SETTINGS_DDNS_SERVER;
        return true;
    }
    if (strcmp(name, WEB_FORM_DDNS_CHECK) == 0) {
        *which = SETTINGS_DDNS_CHECK;
        return true;
    }
    return false;
}

static enum web_form_outcome apply_ddns_name(const struct web_form_env *env, enum settings_ddns_name which, const char *value,
                                             enum settings_status *status)
{
    char before[SETTINGS_DDNS_NAME_MAX + 1];
    char after[SETTINGS_DDNS_NAME_MAX + 1];

    if (env->is_panel)
        return WEB_FORM_UNKNOWN_KEY;
    if (settings_get_number(env->settings, SETTING_HOST_SELECT) == 0)
        return WEB_FORM_IGNORED;
    settings_get_ddns_name(env->settings, which, before);
    const enum settings_status st = settings_set_ddns_name(env->settings, which, value);
    if (st != SETTINGS_OK) {
        if (status)
            *status = st;
        return WEB_FORM_REJECTED;
    }
    settings_get_ddns_name(env->settings, which, after);
    return strcmp(before, after) == 0 ? WEB_FORM_UNCHANGED : WEB_FORM_CHANGED;
}

enum web_form_outcome web_form_apply_field(const struct web_form_env *env, const char *name, const char *value,
                                           enum settings_status *status)
{
    enum settings_id id;
    enum settings_ddns_name ddns;
    if (ddns_name_field(name, &ddns))
        return apply_ddns_name(env, ddns, value, status);
    const enum settings_audience audience = env->is_panel ? SETTING_AUDIENCE_PANEL : SETTING_AUDIENCE_RADIO;
    if (!settings_find(name, audience, &id))
        return WEB_FORM_UNKNOWN_KEY;
    if (env->enforce_visibility && !settings_visible(id, env->is_panel, env->hw_rev))
        return WEB_FORM_UNKNOWN_KEY;
    if (!web_form_account_field_writable(env->settings, id, env->auth))
        return WEB_FORM_DENIED;

    const struct settings_field *f = settings_field(id);
    if (is_port_placeholder(f, value))
        return WEB_FORM_IGNORED;

    if (f->kind == SETTING_KIND_ACTION) {
        /* Button rows: any value flips the stored byte 0 -> 1, anything else -> 0. */
        const uint32_t old = settings_get_number(env->settings, id);
        settings_set_number(env->settings, id, old == 0 ? 1u : 0u);
        return WEB_FORM_CHANGED;
    }

    /* settings_set_checked validates before it writes and then writes only the field's own bytes (settings_field_width), so a
     * snapshot of those bytes tells "unchanged" apart; no copy of the whole image on the stack. */
    uint8_t before[UINT8_MAX + 1];
    const size_t width = settings_field_width(f);
    memcpy(before, &env->settings->raw[f->offset], width);
    const enum settings_status st = settings_set_checked(env->settings, id, value);
    if (st != SETTINGS_OK) {
        if (status)
            *status = st;
        return WEB_FORM_REJECTED;
    }
    if (id == SETTING_HOST_SELECT)
        settings_apply_ddns(env->settings);   /* provider 0 fills in its servers, as the console setup does */
    return memcmp(before, &env->settings->raw[f->offset], width) == 0 ? WEB_FORM_UNCHANGED : WEB_FORM_CHANGED;
}

/* ---- /settings POST -------------------------------------------------------------------------- */

void web_settings_post_init(struct web_settings_post *p)
{
    memset(p, 0, sizeof(*p));
}

static bool contains(const char *text, const char *needle) { return text_find(text, needle) != NULL; }

int web_settings_post_line(struct web_settings_post *p, int state, const char *line)
{
    switch (state) {
    case WEB_POST_START:
        web_settings_post_init(p);
        return WEB_POST_HEADERS;
    case WEB_POST_HEADERS: {
        if (contains(line, "Content-Type:") && contains(line, "application/x-www-form-urlencoded"))
            p->saw_urlencoded = true;
        const char *cl = text_find(line, "Content-Length:");
        if (cl != NULL) {
            cl += strlen("Content-Length:");
            while (*cl != '\0' && !is_digit(*cl))
                ++cl;
            const uint32_t n = decimal_prefix(cl);
            p->content_length = n > 0xffffu ? 0xffffu : (uint16_t)n;
        }
        if (p->saw_urlencoded && p->content_length != 0)
            return WEB_POST_BLANK;
        return WEB_POST_HEADERS;
    }
    case WEB_POST_BLANK:
        /* Any line that starts with CR or LF counts as the blank line. */
        if (line[0] == '\0' || line[0] == '\r' || line[0] == '\n') {
            p->field_len = 0;
            return WEB_POST_BODY;
        }
        return WEB_POST_BLANK;
    default:
        return state;
    }
}

static const char *safe_redirect(const char *url)
{
    if (url[0] != '/' || url[1] == '/')
        return "";
    for (const char *c = url; *c != '\0'; ++c) {
        const bool ok = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || is_digit(*c) || *c == '/' ||
                        *c == '.' || *c == '_' || *c == '-' || *c == '?' || *c == '=' || *c == '&';
        if (!ok)
            return "";
    }
    return url;
}

const char *web_settings_post_redirect(const struct web_settings_post *p)
{
    return safe_redirect(p->refurl);
}

static void post_log(const struct web_form_env *env, const char *line)
{
    if (env->log != NULL)
        env->log(env->log_ctx, LOG_TAG(LOG_WEB, LOG_INFO), line);
}

/* Logged on a lookup miss only. A field the page hides for this unit is found by v2.95 and stored (a deviation
 * rejects it here), so it is not logged. */
static void log_unknown(const struct web_form_env *env, const char *name)
{
    enum settings_id id;
    char line[WEB_FORM_NAME_MAX + 32];

    if (settings_find(name, env->is_panel ? SETTING_AUDIENCE_PANEL : SETTING_AUDIENCE_RADIO, &id))
        return;
    (void)fmt_snprintf(line, sizeof(line), "web: unknown form field '%s'\n", name);
    post_log(env, line);
}

static void settle_field(struct web_settings_post *p, const struct web_form_env *env)
{
    char name[WEB_FORM_NAME_MAX];
    char value[WEB_FORM_VALUE_MAX];
    const enum web_form_status st = web_form_decode_pair(p->field, p->field_len, name, sizeof(name), value, sizeof(value));
    p->field_len = 0;
    if (p->field_overflow || st != WEB_FORM_OK) {
        p->field_overflow = false;
        p->summary.malformed++;
        return;
    }
    if (strcmp(name, "refurlen") == 0) {
        /* A longer value is cut at the buffer. */
        fmt_snprintf(p->refurl, sizeof(p->refurl), "%s", value);
        return;
    }
    switch (web_form_apply_field(env, name, value, NULL)) {
    case WEB_FORM_CHANGED: p->summary.changed++; p->dirty = true; break;
    case WEB_FORM_UNCHANGED: p->summary.unchanged++; break;
    case WEB_FORM_IGNORED: p->summary.ignored++; break;
    case WEB_FORM_UNKNOWN_KEY:
        p->summary.unknown++;
        log_unknown(env, name);
        break;
    case WEB_FORM_REJECTED: p->summary.rejected++; break;
    case WEB_FORM_DENIED: p->summary.denied++; break;
    }
}

int web_settings_post_byte(struct web_settings_post *p, const struct web_form_env *env, uint8_t byte)
{
    if (p->content_length > 0)
        p->content_length--;
    if (byte != '&') {
        if (p->field_len < sizeof(p->field) - 1)
            p->field[p->field_len++] = (char)byte;
        else
            p->field_overflow = true;
    }
    if (byte == '&' || p->content_length == 0) {
        settle_field(p, env);
        if (p->content_length == 0) {
            p->finished = true;
            post_log(env, "web: settings form received\n");
            return WEB_POST_START;
        }
    }
    return WEB_POST_BODY;
}

size_t web_form_build_redirect(char *out, size_t cap, const char *url)
{
    const int n = fmt_snprintf(out, cap, "HTTP/1.0 200 OK\nContent-Type: text/html\nExpires: -1\n"
                                     "Cache-Control: no-cache, must-revalidate\nPragma: no-cache\n\n"
                                     "<html>\n<head>\n<meta HTTP-EQUIV=\"REFRESH\" content=\"0; url=%s\">\n</head>\n<body>\n</body>\n</html>\n",
                           url);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

size_t web_form_build_apply_prompt(char *out, size_t cap)
{
    const int n = fmt_snprintf(out, cap, "<form method=\"GET\" action=\"apply.htm\"><input type=\"submit\" value=\"Apply changes\"></form>");
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

/* ---- /profilesPOST --------------------------------------------------------------------------- */

void web_profiles_apply_field(const struct web_profile_ops *ops, struct settings *settings, const char *name,
                              const char *value, struct web_profiles_result *result)
{
    if (strcmp(name, "newProfile") == 0) {
        const uint32_t n = atoi_bits(value) & 0xffu;
        if (n > 5) {
            result->rejected++;
            return;
        }
        /* Only the result of the last switch is kept (it is overwritten by every newProfile field). */
        result->profile_changed = ops->switch_profile(ops->ctx, (uint8_t)n);
        if (!result->profile_changed) {
            result->rejected++;
        }
        return;
    }
    if (strcmp(name, "useCWpot") == 0) {
        settings_set_use_cw_pot(settings, (uint8_t)atoi_bits(value));
        result->use_cw_pot = settings_get_use_cw_pot(settings) != 0;
        return;
    }
    if (strlen(name) >= 5 && strncmp(name, "name", 4) == 0) {
        const uint32_t index = atoi_bits(name + 4) & 0xffu;
        if (index >= 5 || strlen(value) > WEB_FORM_PROFILE_NAME_MAX) {
            result->rejected++;
            return;
        }
        ops->set_name(ops->ctx, (uint8_t)index, value);
        result->names_set++;
    }
}
