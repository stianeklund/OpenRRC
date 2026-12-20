/* SPDX-License-Identifier: GPL-3.0-or-later */
/* USB HID command processor.
 *
 * The host sends 64-byte reports (no report id) on the vendor HID interface. A report that starts
 * with 55 aa <op> <~op> is a command; any other report is raw continuation data for the command
 * that is currently in progress (firmware upload). Replies are 64-byte reports on the interrupt IN
 * endpoint; bulk data (settings, text) follows in further 64-byte reports, one per IN completion.
 * No command is authenticated.
 *
 * Wiring: usb_cdc_set_hid(cdc, h, hid_cmd_on_out_report, hid_cmd_on_in_complete). The main loop
 * calls hid_cmd_poll and a 100 ms timer calls hid_cmd_tick_100ms.
 * Concurrency: the caller serializes every entry point. All HAL pointers except the optional
 * ones must be set. */
#ifndef RRC_USB_HID_CMD_H
#define RRC_USB_HID_CMD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hal/wifi_types.h"
#include "util/log_line.h"

enum {
    HID_CMD_REPORT_LEN = 64,
    HID_CMD_HEADER_LEN = 8,                 /* 55 aa op ~op, u32 little-endian length */
    HID_CMD_FIRST_PAYLOAD = HID_CMD_REPORT_LEN - HID_CMD_HEADER_LEN,
    HID_CMD_MAGIC0 = 0x55,
    HID_CMD_MAGIC1 = 0xaa,
    HID_CMD_MAX_UPLOAD = 0x80000,           /* staging area 0x180000..0x1fffff */
    HID_CMD_SETTINGS_LEN = 0x4f1,           /* SETTINGS_IMAGE_SIZE */
    HID_CMD_PROFILE_TABLE_LEN = 0x8c,       /* five 28-byte entries at flash 0x101000 */
    HID_CMD_NETINFO_CAP = 250,              /* netinfo text buffer */
    HID_CMD_SCAN_TEXT_CAP = 128,
    HID_CMD_SCAN_MAX_INDEX = 31,            /* index >= 32 is refused */
    HID_CMD_PROFILE_MAX = 5,                /* highest profile index; 0 is the base profile */
    HID_CMD_UPLOAD_TIMEOUT_TICKS = 30,      /* 3 s between upload reports */
    HID_CMD_STREAM_TIMEOUT_TICKS = 10,      /* 1 s between reply reports */
    HID_CMD_TERMINAL_TICKS = 36000,         /* 1 h without terminal traffic */
    HID_CMD_TERMINAL_IN_SLOTS = 20,
    HID_CMD_TERMINAL_OUT_SLOTS = 256,
    HID_CMD_TERMINAL_POLL_MAX = 62,         /* bytes per terminal-output reply */
    HID_CMD_WATCHDOG_BYTES = 200,
    HID_CMD_RESET_DELAY_MS = 500,
};

enum hid_cmd_opcode {
    HID_CMD_NONE = 0,
    HID_CMD_FIRMWARE_UPLOAD = 1,
    HID_CMD_VERSION = 2,
    HID_CMD_SETTINGS_READ = 3,
    HID_CMD_SETTINGS_WRITE = 4,
    HID_CMD_HARDWARE_REVISION = 5,
    HID_CMD_NETINFO = 6,
    HID_CMD_TERMINAL_MODE = 7,
    HID_CMD_TERMINAL_INPUT = 8,
    HID_CMD_TERMINAL_OUTPUT = 9,
    HID_CMD_FACTORY_DEFAULTS = 10,
    HID_CMD_PROFILE_TABLE = 11,
    HID_CMD_PROFILE_SELECT = 12,
    HID_CMD_WIFI_SCAN = 13,
};

/* First byte of every reply report. */
enum hid_cmd_reply {
    HID_REPLY_ACK = 0x06,
    HID_REPLY_NAK = 0x0f,
    HID_REPLY_SCAN_INDEX = 0x10,     /* scan index > 31 */
    HID_REPLY_SCAN_FAILED = 0x11,    /* scan could not start */
    HID_REPLY_SCAN_NO_MEMORY = 0x12, /* v2.95 reply code; never produced here */
};

/* Reset reasons passed to reset_after. */
enum hid_cmd_reset_reason {
    HID_RESET_DEFAULTS = 13,
    HID_RESET_PROFILE = 14,
    HID_RESET_SETTINGS_BAD_CRC = 15,
    HID_RESET_SETTINGS_SAVED = 16,
};

struct hid_cmd_version_info {
    bool bootloader_marker;      /* internal flash word 0x20 == 0xaabbccdd */
    uint32_t bootloader_word;    /* internal flash word 0x24 (major << 8 | minor) */
    bool eth_running;            /* app->eth_running: true prints "|P=N", false "|P=U" */
    uint8_t hardware_revision;
};

struct hid_cmd_hal {
    void *ctx;
    /* Write one 64-byte report to the interrupt IN endpoint (0x81). The result is ignored:
     * a report that is not collected is overwritten by the next one. */
    bool (*send_report)(void *ctx, const uint8_t report[HID_CMD_REPORT_LEN]);

    /* Staging flash 0x180000 (offsets are relative to it). */
    void (*staging_begin)(void *ctx);    /* remove write protection, erase all 8 x 64 KB blocks */
    void (*staging_write)(void *ctx, uint32_t offset, const uint8_t *data, size_t len);
    void (*staging_end)(void *ctx);      /* write disable, restore protection */
    void (*staging_read)(void *ctx, uint32_t offset, uint8_t *dst, size_t len);
    void (*staging_discard)(void *ctx);  /* rejected image: erase the staging header */
    void (*profile_table_read)(void *ctx, uint8_t *dst, size_t len);  /* flash 0x101000 */
    void (*kick_watchdog)(void *ctx);    /* optional; every 200 uploaded bytes */

    /* Image validator: true when the staged image is acceptable (and the update is armed). */
    bool (*validate_image)(void *ctx, uint32_t received_len, bool bootloader);

    /* Live settings image, HID_CMD_SETTINGS_LEN bytes. */
    uint8_t *(*settings_image)(void *ctx);
    void (*settings_mark_identity_changed)(void *ctx);  /* serial, product id or MAC differs */
    void (*settings_save)(void *ctx);                   /* save with the version stamp */
    void (*select_profile)(void *ctx, uint8_t profile);
    void (*factory_defaults)(void *ctx, uint8_t device_type, uint8_t program_mode);
    void (*reset_after)(void *ctx, unsigned delay_ms, unsigned reason);

    void (*version_info)(void *ctx, struct hid_cmd_version_info *out);
    /* Text for the netinfo command; returns its length (excluding the NUL), 0 on failure. */
    size_t (*netinfo_text)(void *ctx, char *buf, size_t cap);

    int (*wifi_scan_start)(void *ctx);      /* < 0: failure, 0 or 1: results available */
    bool (*wifi_scan_entry)(void *ctx, unsigned index, struct wifi_scan_entry *out);

    /* Console redirection: true = console now talks over the HID terminal. */
    void (*terminal_attach)(void *ctx, bool attached);

    /* Context of staging_* and validate_image: the staging flash is its own component. NULL means `ctx`. */
    void *staging_ctx;
    log_fn log;
};

enum hid_tx_kind {
    HID_TX_NONE = 0,
    HID_TX_SETTINGS,
    HID_TX_NETINFO,
    HID_TX_SCAN,
    HID_TX_PROFILE_TABLE,
};

struct hid_cmd {
    struct hid_cmd_hal hal;

    uint8_t report[HID_CMD_REPORT_LEN];
    bool pending;
    uint8_t state;                       /* enum hid_cmd_opcode in progress */
    uint8_t timeout;                     /* 100 ms ticks left */
    uint32_t remaining;                  /* upload bytes still expected */
    bool staging_open;                   /* flash erased and unprotected */
    uint32_t write_pos;                  /* next staging offset */
    uint32_t received;                   /* bytes staged */

    enum hid_tx_kind tx_kind;
    bool tx_armed;                       /* source pointer nonzero */
    uint16_t tx_remaining;               /* padded bytes still to send */
    uint16_t tx_pos;                     /* offset of the next packet in the source */
    uint16_t tx_len;                     /* real data length of netinfo/scan sources */

    uint16_t terminal_ticks;             /* 0 = terminal mode off */
    uint16_t in_rd, in_wr;               /* terminal input ring */
    uint8_t in_ring[HID_CMD_TERMINAL_IN_SLOTS];
    uint16_t out_rd, out_wr;             /* terminal output ring */
    uint8_t out_ring[HID_CMD_TERMINAL_OUT_SLOTS];

    uint8_t netinfo[HID_CMD_NETINFO_CAP + 6];
    uint8_t scan[HID_CMD_SCAN_TEXT_CAP];
    uint8_t profile_cache[HID_CMD_PROFILE_TABLE_LEN];
};

void hid_cmd_init(struct hid_cmd *h, const struct hid_cmd_hal *hal);

/* Signatures match usb_cdc_set_hid; `ctx` is the struct hid_cmd. */
void hid_cmd_on_out_report(void *ctx, const uint8_t report[HID_CMD_REPORT_LEN]);
void hid_cmd_on_in_complete(void *ctx);

/* Main loop: executes the stored report when one is pending. */
void hid_cmd_poll(struct hid_cmd *h);
/* 100 ms timer: command timeout and terminal-mode timeout. */
void hid_cmd_tick_100ms(struct hid_cmd *h);

/* Console side of terminal mode. getc returns -1 when empty. putc returns false when the output
 * ring is full. */
int hid_cmd_terminal_getc(struct hid_cmd *h);
bool hid_cmd_terminal_putc(struct hid_cmd *h, uint8_t c);

#endif
