/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings downloads of the web UI: /exportBin (binary settings file) and /exportHTML (report).
 * Only text and layout are produced here; sending the answer is the HTTP layer's job. */
#ifndef RRC_NET_SETTINGS_EXPORT_H
#define RRC_NET_SETTINGS_EXPORT_H

#include <stdbool.h>
#include <stddef.h>

#include "hal/system_info_data.h"
#include "web/html_sink.h"
#include "settings/settings.h"

enum { SETTINGS_EXPORT_BUILD_MAX = 40 };   /* a longer build ID is cut in the file names */

/* Deviation: the file names of the downloads carry the firmware version and the build ID of `info`, for example
 * RRC-1258-settings-3.1-0a7d731.bin, so a saved file shows which build wrote it. v2.95 always sends the plain names, which are
 * also used when `info` is NULL or has no build ID. An import does not look at the name. The build ID goes into the header as
 * it is: build.sh allows only letters, digits, '.', '_' and '-' in it. */

/* Response head of /exportBin up to and including the blank line: no-cache headers, attachment
 * RRC-1258-settings.bin (see above), octet-stream, Content-Length 1281 (CR LF framed). The body is
 * settings_file_build(). Returns the length, 0 when `cap` is too small. */
size_t settings_export_bin_head(char *out, size_t cap, const struct system_info_data *info);

/* The same for the full backup, /exportFull (OpenRRC addition): the settings file and `extra_len` bytes behind it, named
 * OpenRRC-backup-3.1-0a7d731.bin. */
size_t settings_export_full_head(char *out, size_t cap, const struct system_info_data *info, size_t extra_len);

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

/* Response head of /exportHTML for a body of `body_len` bytes (attachment RRCsettings.html, see above). Its
 * Content-Length is exact, also for bodies over 65535 bytes. */
size_t settings_export_html_head(char *out, size_t cap, const struct system_info_data *info, size_t body_len);

#endif
