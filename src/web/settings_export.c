/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web/settings_export.h"

#include <string.h>

#include "web/html_sink.h"
#include "settings/settings_file.h"
#include "util/fmt.h"

/* Text between the content type and Content-Length in the two download heads. */
#define HEAD_COMMON                                                                                  \
    "HTTP/1.0 200 OK\r\nExpires: Thu, 19 Nov 1981 08:52:00 GMT\r\n"                                  \
    "Cache-Control: no-store, no-cache, must-revalidate, post-check=0, pre-check=0\r\n"              \
    "Pragma: no-cache\r\n"

/* Head of a download named "<stem><extension>", or "<stem>-<version>-<build ID><extension>" when `info` has a build ID. */
static size_t put_head(char *out, size_t cap, const struct system_info_data *info, const char *stem, const char *extension,
                       const char *type, unsigned long length)
{
    char tag[SETTINGS_EXPORT_BUILD_MAX + sizeof "-255.255-"] = "";

    if (info != NULL && info->openrrc_build != NULL && info->openrrc_build[0] != '\0')
        (void)fmt_snprintf(tag, sizeof tag, "-%u.%u-%.*s", (unsigned)info->sw_major, (unsigned)info->sw_minor,
                           (int)SETTINGS_EXPORT_BUILD_MAX, info->openrrc_build);
    int n = fmt_snprintf(out, cap,
                         HEAD_COMMON "Content-disposition: attachment; filename=%s%s%s\r\n"
                                     "Content-Type: %s\r\nContent-Length: %lu\r\n\r\n",
                         stem, tag, extension, type, length);
    if (n < 0 || (size_t)n >= cap) {
        if (cap > 0) {
            out[0] = '\0';
        }
        return 0;
    }
    return (size_t)n;
}

size_t settings_export_bin_head(char *out, size_t cap, const struct system_info_data *info)
{
    return put_head(out, cap, info, "RRC-1258-settings", ".bin", "application/octet-stream", SETTINGS_FILE_SIZE);
}

size_t settings_export_full_head(char *out, size_t cap, const struct system_info_data *info, size_t extra_len)
{
    return put_head(out, cap, info, "OpenRRC-backup", ".bin", "application/octet-stream",
                    (unsigned long)(SETTINGS_FILE_SIZE + extra_len));
}

size_t settings_export_html_head(char *out, size_t cap, const struct system_info_data *info, size_t body_len)
{
    return put_head(out, cap, info, "RRCsettings", ".html", "application/x-octet-stream", (unsigned long)body_len);
}

/* Report body; the value of a row is what settings_format gives. */
void settings_export_html_write(struct html_sink *s, const struct settings_export_html *env)
{
    if (env->write_info != NULL) {
        env->write_info(env->write_ctx, s);
    } else {
        html_sink_put(s, env->info_html);
    }
    html_sink_put(s, "<h3>Settings</h3><table>");
    for (int i = 0; i < (int)SETTING_COUNT; ++i) {
        enum settings_id id = (enum settings_id)i;
        const struct settings_field *f = settings_field(id);
        if (f->kind == SETTING_KIND_ACTION) {
            continue;
        }
        char value[128];
        if (f->kind == SETTING_KIND_PASSWORD && !env->include_passwords) {
            (void)settings_format(env->settings, id, value, sizeof value);
            if (value[0] != '\0') {
                (void)fmt_snprintf(value, sizeof value, "********");
            }
        } else {
            (void)settings_format(env->settings, id, value, sizeof value);
        }
        const char *label = env->label != NULL ? env->label(env->label_ctx, id) : NULL;
        html_sink_row(s, label != NULL ? label : f->key, value);
    }
    html_sink_put(s, "</table>");
    if (env->write_status != NULL) {
        env->write_status(env->write_ctx, s);
    } else {
        html_sink_put(s, env->status_html);
    }
}

size_t settings_export_html_body(char *out, size_t cap, const struct settings_export_html *env)
{
    struct html_sink s;
    html_sink_init(&s, out, cap);
    settings_export_html_write(&s, env);
    return html_sink_finish(&s);
}
