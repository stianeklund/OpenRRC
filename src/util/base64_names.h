/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Base64 decoder and Elecraft K3 CAT line filter of the RRC-1258 firmware. */
#ifndef RRC_BASE64_NAMES_H
#define RRC_BASE64_NAMES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

#define BASE64_ERROR (-1L)

/* Decode `src` (whitespace tolerant, padding mandatory) into `out`.
 * Returns the decoded length, or BASE64_ERROR. `out` may be NULL to only
 * validate and measure. Quirk: unless the input is a
 * whole number of 4-character groups, one byte beyond the returned length is
 * written, so `cap` must exceed the length by 1 or the call fails. */
long base64_decode(const char *src, uint8_t *out, size_t cap);

enum { K3_PS_HOLDOFF = 10000 };
enum { K3_CAT_LINE_MAX = 47 };

struct k3_cat_hal {
    void *ctx;
    log_fn log;
    void (*set_keyer_wpm)(void *ctx, uint8_t wpm);
};

struct k3_cat {
    struct k3_cat_hal hal;
    bool ctrl_panel;          /* setting CtrlPanel */
    bool keyer_enabled;       /* only effective with ctrl_panel */
    bool k3_remote_seen;      /* ID17 received from the network */
    bool k3_local_seen;       /* ID17 received from the radio */
    uint8_t ps_state[2];
    uint16_t ps_holdoff;      /* counted down by the caller's timer tick */
};

void k3_cat_init(struct k3_cat *k, const struct k3_cat_hal *hal);

/* Filter one CAT line. `buf` holds `len` bytes and room for a terminating NUL
 * at buf[len], which is written. Returns the length to forward, 0 = drop. */
size_t k3_cat_filter(struct k3_cat *k, bool from_network, char *buf, size_t len);

#endif
