/* SPDX-License-Identifier: GPL-3.0-or-later */
/* OpenRRC's own options: settings that v2.95 does not have. They live in a record of their own in a serial-flash sector
 * that neither v2.95 nor Setup Manager uses, so the vendor settings image, its file format and its migration stay
 * untouched. A missing or damaged record gives the defaults: the v2.95 behaviour, except smooth RTP playout, which is on.
 *
 * Record (little endian): "ORRC", version, payload length, payload, CRC-16/XMODEM over everything before it.
 * Payload v1: [0] program mode 20 CAT filter and pass-through bits (radio/modes_d.h, enum modes_d_ts590_pass).
 * Payload v2: [1] audio stream off (0 = on, anything else = off). A v1 record reads as audio stream on.
 * Payload v3: [2] smooth RTP playout (0 = off, anything else = on). Older records, and no record, give on (the default).
 * Payload v4: [3] RTP loss concealment (0 = off; older records read as off).
 * Payload v5: [4] RTP adaptive delay (0 = off; older records read as off).
 * Payload v6: [5] local sidetone sources bitmask (enum openrrc_sidetone_source; bit 0 key input, bit 1 paddle, bit 2 WinKeyer).
 *             Older records, and no record, give all three on (v2.95 behaviour).
 * Payload v7: [6] leave the radio on when a call ends (0 = off, the v2.95 behaviour; older records read as off).
 * A newer, longer payload is accepted: the bytes this version knows are read and the rest ignored. */
#ifndef RRC_SETTINGS_OPENRRC_OPTIONS_H
#define RRC_SETTINGS_OPENRRC_OPTIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "settings/settings_store.h"

enum {
    OPENRRC_OPTIONS_FLASH_ADDR = 0x118000,   /* first sector of the unused gap 0x118000-0x15ffff; settings/ddns_slots.h has the next two */
    OPENRRC_OPTIONS_VERSION = 7,
    OPENRRC_OPTIONS_HEADER = 6,              /* magic, version, payload length */
    OPENRRC_OPTIONS_PAYLOAD = 7,             /* payload bytes this version writes */
    OPENRRC_OPTIONS_RECORD_MAX = 64          /* longest record read back */
};

/* Deviation from v2.95, which plays local sidetone from all three sources whenever Sidetone Hz != 0. */
enum openrrc_sidetone_source {
    OPENRRC_SIDETONE_KEY_INPUT = 1u << 0,    /* straight key on IN0 (incl. external keyer) and USB DTR as CW */
    OPENRRC_SIDETONE_PADDLE = 1u << 1,       /* built-in iambic paddle keyer */
    OPENRRC_SIDETONE_WINKEYER = 1u << 2,     /* built-in WinKeyer (text and Tune) */
    OPENRRC_SIDETONE_ALL = OPENRRC_SIDETONE_KEY_INPUT | OPENRRC_SIDETONE_PADDLE | OPENRRC_SIDETONE_WINKEYER
};

struct openrrc_options {
    uint8_t ts590_pass;       /* program mode 20; 0 = unchanged CAT; mode 18 ignores it */
    bool audio_off;           /* no audio stream: keep-alive frames only, received audio dropped (rtp_env.audio_off) */
    bool smooth_playout;      /* smooth RTP receive playout, applied on the next call; on by default */
    bool concealment;         /* fill short RTP gaps with noise instead of silence */
    bool adaptive_delay;      /* RTP playout delay follows the link (rtp_set_adaptive_delay) */
    uint8_t sidetone_sources; /* deviation from v2.95: enum openrrc_sidetone_source bits; all on by default */
    bool leave_radio_on;      /* radio unit: the end of a call does not switch the radio off (radio_modes_env.leave_radio_on) */
};

void openrrc_options_defaults(struct openrrc_options *o);

/* The record for `o`; returns its length, 0 if `cap` is too small. */
size_t openrrc_options_encode(const struct openrrc_options *o, uint8_t *out, size_t cap);

/* Fills `o` from a record. false (and the defaults) for a bad magic, length or CRC. */
bool openrrc_options_decode(struct openrrc_options *o, const uint8_t *rec, size_t len);

/* Reads the record from flash. false: no valid record, `o` holds the defaults. */
bool openrrc_options_load(struct openrrc_options *o, const struct settings_flash_hal *flash);

/* Erases the sector and writes the record (protection lifted around the write). A record that flash already holds is not
 * written again. false: the write failed, for example with the read-only flash build. */
bool openrrc_options_save(const struct openrrc_options *o, const struct settings_flash_hal *flash);

#endif
