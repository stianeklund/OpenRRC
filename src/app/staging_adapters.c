/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/staging_adapters.h"

/* ---- HTTP path ---- */

static void http_erase(void *ctx) { fw_staging_begin(ctx); }

static void http_write_byte(void *ctx, uint32_t address, uint8_t byte)
{
    fw_staging_write(ctx, address - FW_IMAGE_STAGING_BASE, &byte, 1);
}

static void http_end(void *ctx) { fw_staging_end(ctx); }
static void http_reject(void *ctx) { fw_staging_reject(ctx); }
static bool http_accept(void *ctx, bool bootloader) { return fw_staging_accept(ctx, bootloader); }

void fw_staging_fill_http(struct fw_staging *st, struct http_hal *hal)
{
    fw_staging_image_env(st, &hal->fw_image);
    hal->staging_ctx = st;
    hal->erase_staging = http_erase;
    hal->write_staging_byte = http_write_byte;
    hal->end_staging = http_end;
    hal->reject_staging = http_reject;
    hal->accept_staging = http_accept;
}

/* ---- HID path ---- */

static void hid_begin(void *ctx) { fw_staging_begin(ctx); }
static void hid_write(void *ctx, uint32_t offset, const uint8_t *data, size_t len) { fw_staging_write(ctx, offset, data, len); }
static void hid_end(void *ctx) { fw_staging_end(ctx); }
static void hid_read(void *ctx, uint32_t offset, uint8_t *dst, size_t len) { fw_staging_read(ctx, offset, dst, len); }
static void hid_discard(void *ctx) { fw_staging_reject(ctx); }
static bool hid_validate(void *ctx, uint32_t len, bool bootloader) { return fw_staging_validate(ctx, len, bootloader); }

void fw_staging_fill_hid(struct fw_staging *st, struct hid_cmd_hal *hal)
{
    hal->staging_ctx = st;
    hal->staging_begin = hid_begin;
    hal->staging_write = hid_write;
    hal->staging_end = hid_end;
    hal->staging_read = hid_read;
    hal->staging_discard = hid_discard;
    hal->validate_image = hid_validate;
}
