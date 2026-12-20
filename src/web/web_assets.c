/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web/web_assets.h"

#include <string.h>

/* The logo, /openrrc.svg: the 110 x 26 Orbital Link lockup (docs/logo/openrrc-logo-web.svg), drawn for the sidebar size, with the
 * name as outlines. The neutral paths follow the browser's colour scheme; the Industrial Orange segment and "RRC" are the same in both
 * themes. It is stored gzip-compressed (about 1.4 KB instead of 3.2 KB) and sent as is with Content-Encoding: gzip.
 * Favicon, /favicon.ico: the ring on a rounded dark tile (readable on light and dark tabs), one 16 x 16 palette PNG in an ICO
 * container. Both arrays come from tools/gen_logo.py and tools/gen_web_assets.py. */
#include "web/web_assets_gen.h"

bool web_assets_lookup(void *ctx, const char *path, const uint8_t **data, size_t *len)
{
    (void)ctx;
    if (path == NULL || data == NULL || len == NULL) {
        return false;
    }
    if (strcmp(path, "/openrrc.svg") == 0) {
        *data = WEB_LOGO_SVGZ;
        *len = sizeof WEB_LOGO_SVGZ;
        return true;
    }
    if (strcmp(path, "/favicon.ico") == 0) {
        *data = WEB_FAVICON_ICO;
        *len = sizeof WEB_FAVICON_ICO;
        return true;
    }
    return false;
}
