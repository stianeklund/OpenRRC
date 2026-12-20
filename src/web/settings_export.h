/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings downloads of the web UI: /exportBin (binary settings file) and /exportHTML (report).
 * Only text and layout are produced here; sending the answer is the HTTP layer's job. */
#ifndef RRC_NET_SETTINGS_EXPORT_H
#define RRC_NET_SETTINGS_EXPORT_H

#include <stdbool.h>
#include <stddef.h>

#include "web/html_sink.h"
#include "settings/settings.h"

/* Response head of /exportBin up to and including the blank line: no-cache headers, attachment
 * RRC-1258-settings.bin, octet-stream, Content-Length 1281 (CR LF framed). The body is
 * settings_file_build(). Returns the length, 0 when `cap` is too small. */
size_t settings_export_bin_head(char *out, size_t cap);

struct settings_export_html {
    const struct settings *settings;
    /* The pages the report starts and ends with: the info table (system_info) and the status table (status_page),
     * as pre-rendered text or, when the writer is set, appended by it (the writer wins; it lets a windowed sink
     * produce the report without a buffer for either page). One of the two is required for each. */
    const char *info_html;
    const char *status_html;
    void (*write_info)(const void *ctx, struct html_sink *out);
    void (*write_status)(const void *ctx, struct html_sink *out);
    const void *write_ctx;
    /* Row caption of a setting (the setup table's own label). NULL: the key is used. */
    const char *(*label)(void *ctx, enum settings_id id);
    void *label_ctx;
    /* Deviation: v2.95 prints password fields in clear text; by default they are masked. */
    bool include_passwords;
};

/* Report body: info table, "<h3>Settings</h3><table>", one row per setup-table entry in table order
 * (every kind except the OUTn on/off buttons, whatever the unit type, page or hardware revision; text
 * and password rows included even when empty), "</table>", status table. Returns the length, 0 when
 * `cap` is too small. */
size_t settings_export_html_body(char *out, size_t cap, const struct settings_export_html *env);
/* The same report appended to a sink. */
void settings_export_html_write(struct html_sink *out, const struct settings_export_html *env);

/* Response head of /exportHTML for a body of `body_len` bytes (attachment RRCsettings.html). Its
 * Content-Length is exact, also for bodies over 65535 bytes. */
size_t settings_export_html_head(char *out, size_t cap, size_t body_len);

#endif
