/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Setup row captions and drop-down option lists.
 * All strings live in .rodata so they use no RAM. */
#ifndef RRC_NET_WEB_TEXT_H
#define RRC_NET_WEB_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "settings/settings.h"

struct web_text_params {
    bool is_panel;
    bool mini_variant;
    uint32_t product_id;
};

/* Human-readable row caption for `id` (NULL if out of range). */
const char *web_text_label(enum settings_id id);

/* Drop-down option `index` for `id`. Writes value/caption and returns true while options remain;
 * returns false at the end or when `id` uses a free-text/action control instead of a select box. */
bool web_text_option(const struct web_text_params *p, enum settings_id id, size_t index,
                     char *value, size_t value_cap, char *caption, size_t caption_cap);

#endif
