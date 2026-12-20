/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Original clean-room replacement web assets (.rodata, 0 RAM). */
#ifndef RRC_NET_WEB_ASSETS_H
#define RRC_NET_WEB_ASSETS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Lookup compatible with struct web_env.asset: serves "/openrrc.svg" and "/favicon.ico". The SVG comes back gzip-compressed: the
 * answer must carry "Content-Encoding: gzip" (web_server.c does). */
bool web_assets_lookup(void *ctx, const char *path, const uint8_t **data, size_t *len);

#endif
