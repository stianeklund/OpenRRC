/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <string.h>

#include "../src/settings/openrrc_options.h"
#include "../src/util/crc.h"
#include "test.h"

/* RAM flash: erase sets 0xff, program can only clear bits (as NOR flash), a read-only switch refuses writes. */
static uint8_t flash[OPENRRC_OPTIONS_FLASH_ADDR + 0x1000];
static bool read_only;
static int protect_calls;
static int erases;

static bool f_read(void *c, uint32_t addr, uint8_t *buf, size_t len)
{
    (void)c;
    if (addr + len > sizeof flash)
        return false;
    memcpy(buf, flash + addr, len);
    return true;
}
static bool f_erase(void *c, uint32_t addr)
{
    (void)c;
    if (read_only)
        return true;   /* the real driver's erase does not report a lock; the verified program does */
    ++erases;
    memset(flash + (addr & ~0xfffu), 0xff, 0x1000);
    return true;
}
static bool f_program(void *c, uint32_t addr, const uint8_t *d, size_t len)
{
    (void)c;
    if (!read_only) {
        for (size_t i = 0; i < len; ++i)
            flash[addr + i] &= d[i];
    }
    return memcmp(flash + addr, d, len) == 0;
}
static void f_protect(void *c, bool p)
{
    (void)c;
    (void)p;
    ++protect_calls;
}

static const struct settings_flash_hal hal = {NULL, f_read, f_erase, f_program, f_protect};

static void reset_flash(void)
{
    memset(flash, 0xff, sizeof flash);
    read_only = false;
    protect_calls = 0;
    erases = 0;
}

static void encode_decode_round_trip(void)
{
    struct openrrc_options o = {0x2d, true, true, true, true, OPENRRC_SIDETONE_PADDLE | OPENRRC_SIDETONE_WINKEYER,
                              true}, back;
    uint8_t rec[OPENRRC_OPTIONS_RECORD_MAX];
    const size_t n = openrrc_options_encode(&o, rec, sizeof rec);

    CHECK_EQ_INT(OPENRRC_OPTIONS_HEADER + OPENRRC_OPTIONS_PAYLOAD + 2, n);
    CHECK(memcmp(rec, "ORRC", 4) == 0);
    CHECK_EQ_INT(OPENRRC_OPTIONS_VERSION, rec[4]);
    CHECK(openrrc_options_decode(&back, rec, n));
    CHECK_EQ_INT(0x2d, back.ts590_pass);
    CHECK(back.audio_off);
    CHECK(back.smooth_playout);
    CHECK(back.concealment);
    CHECK(back.adaptive_delay);
    CHECK_EQ_INT(OPENRRC_SIDETONE_PADDLE | OPENRRC_SIDETONE_WINKEYER, back.sidetone_sources);
    CHECK(back.leave_radio_on);
    CHECK_EQ_INT(0, openrrc_options_encode(&o, rec, n - 1));

    o.sidetone_sources = 0;
    CHECK_EQ_INT(n, openrrc_options_encode(&o, rec, sizeof rec));
    CHECK(openrrc_options_decode(&back, rec, n));
    CHECK_EQ_INT(0, back.sidetone_sources);

    /* High bits outside the known source mask are cleared on encode. */
    o.sidetone_sources = 0xffu;
    CHECK_EQ_INT(n, openrrc_options_encode(&o, rec, sizeof rec));
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, rec[OPENRRC_OPTIONS_HEADER + 5]);
    CHECK(openrrc_options_decode(&back, rec, n));
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, back.sidetone_sources);
}

/* A record written by the first version (one payload byte): the audio stream stays on and all sidetone sources stay on. */
static void decode_accepts_v1_record(void)
{
    uint8_t rec[16] = {'O', 'R', 'R', 'C', 1, 1, 0x05};
    const uint16_t crc = crc16_xmodem(rec, 7);
    struct openrrc_options back = {0, true, true, true, true, 0, true};

    rec[7] = (uint8_t)crc;
    rec[8] = (uint8_t)(crc >> 8);
    CHECK(openrrc_options_decode(&back, rec, sizeof rec));
    CHECK_EQ_INT(0x05, back.ts590_pass);
    CHECK(!back.audio_off);
    CHECK(!back.leave_radio_on);
    CHECK(back.smooth_playout);    /* not in a v1 record: the default */
    CHECK(!back.concealment);
    CHECK(!back.adaptive_delay);
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, back.sidetone_sources);
}

/* A record written by version 5 (five payload bytes): all sidetone sources stay on. */
static void decode_accepts_v5_record(void)
{
    uint8_t rec[16] = {'O', 'R', 'R', 'C', 5, 5, 0x03, 1, 0, 1, 1};
    const uint16_t crc = crc16_xmodem(rec, 11);
    struct openrrc_options back = {0, false, true, false, false, 0, false};

    rec[11] = (uint8_t)crc;
    rec[12] = (uint8_t)(crc >> 8);
    CHECK(openrrc_options_decode(&back, rec, sizeof rec));
    CHECK_EQ_INT(0x03, back.ts590_pass);
    CHECK(back.audio_off);
    CHECK(!back.smooth_playout);
    CHECK(back.concealment);
    CHECK(back.adaptive_delay);
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, back.sidetone_sources);
}

/* Smooth playout and all sidetone sources are on by default; the other options keep the v2.95 behaviour. Erased flash gives defaults. */
static void defaults_turn_smooth_playout_on(void)
{
    struct openrrc_options o;

    openrrc_options_defaults(&o);
    CHECK(o.smooth_playout);
    CHECK(!o.concealment);
    CHECK(!o.adaptive_delay);
    CHECK(!o.audio_off);
    CHECK(!o.leave_radio_on);
    CHECK_EQ_INT(0, o.ts590_pass);
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, o.sidetone_sources);
    reset_flash();
    o.smooth_playout = false;
    o.sidetone_sources = 0;
    CHECK(!openrrc_options_load(&o, &hal));
    CHECK(o.smooth_playout);
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, o.sidetone_sources);
}

static void decode_rejects_damage(void)
{
    struct openrrc_options o = {0x01, false, false, false, false, 0, false}, back;
    uint8_t rec[OPENRRC_OPTIONS_RECORD_MAX];
    const size_t n = openrrc_options_encode(&o, rec, sizeof rec);

    rec[6] ^= 0x02;                 /* payload changed, CRC not */
    CHECK(!openrrc_options_decode(&back, rec, n));
    CHECK_EQ_INT(0, back.ts590_pass);
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, back.sidetone_sources);
    rec[6] ^= 0x02;
    rec[0] = 'X';
    CHECK(!openrrc_options_decode(&back, rec, n));
    memset(rec, 0xff, sizeof rec);  /* erased flash */
    CHECK(!openrrc_options_decode(&back, rec, sizeof rec));
    CHECK_EQ_INT(0, back.ts590_pass);
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, back.sidetone_sources);
}

/* v2 has no smooth playout byte, even if the payload is longer than expected. Later versions keep known fields. */
static void decode_accepts_longer_payload(void)
{
    uint8_t rec[16] = {'O', 'R', 'R', 'C', 2, 7, 0x05, 0xaa, 0x00, 0xcc, 0xdd, 0xee, 0xff};   /* smooth playout stored off */
    struct openrrc_options back;

    for (uint8_t version = 2; version <= 7; ++version) {
        rec[4] = version;
        const uint16_t crc = crc16_xmodem(rec, 13);
        rec[13] = (uint8_t)crc;
        rec[14] = (uint8_t)(crc >> 8);
        CHECK(openrrc_options_decode(&back, rec, sizeof rec));
        CHECK_EQ_INT(0x05, back.ts590_pass);
        CHECK(back.audio_off);
        CHECK_EQ_INT(version < 3, back.smooth_playout);   /* v2 has no such byte: the default (on) */
        CHECK_EQ_INT(version >= 4, back.concealment);
        CHECK_EQ_INT(version >= 5, back.adaptive_delay);
        CHECK_EQ_INT(version >= 6 ? (0xee & OPENRRC_SIDETONE_ALL) : OPENRRC_SIDETONE_ALL, back.sidetone_sources);
        CHECK_EQ_INT(version >= 7, back.leave_radio_on);
    }
}

static void flash_save_and_load(void)
{
    struct openrrc_options o = {0x3f, false, false, false, false, OPENRRC_SIDETONE_KEY_INPUT, false},
                           back = {0x11, false, false, false, false, 0, false};

    reset_flash();
    CHECK(!openrrc_options_load(&back, &hal));       /* blank flash: defaults */
    CHECK_EQ_INT(0, back.ts590_pass);
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, back.sidetone_sources);
    CHECK(openrrc_options_save(&o, &hal));
    CHECK_EQ_INT(2, protect_calls);                  /* lifted and restored */
    CHECK(openrrc_options_load(&back, &hal));
    CHECK_EQ_INT(0x3f, back.ts590_pass);
    CHECK_EQ_INT(OPENRRC_SIDETONE_KEY_INPUT, back.sidetone_sources);
    o.ts590_pass = 0x04;                             /* a second save erases first */
    CHECK(openrrc_options_save(&o, &hal));
    CHECK(openrrc_options_load(&back, &hal));
    CHECK_EQ_INT(0x04, back.ts590_pass);
    CHECK_EQ_INT(2, erases);
    CHECK(openrrc_options_save(&o, &hal));           /* unchanged: no erase, no protection toggle */
    CHECK_EQ_INT(2, erases);
    CHECK_EQ_INT(4, protect_calls);
    /* nothing outside the record's sector is touched */
    CHECK_EQ_INT(0xff, flash[OPENRRC_OPTIONS_FLASH_ADDR - 1]);
}

static void read_only_flash_reports_failure(void)
{
    struct openrrc_options o = {0x01, false, false, false, false, 0, false}, back;

    reset_flash();
    read_only = true;
    CHECK(!openrrc_options_save(&o, &hal));
    CHECK(!openrrc_options_load(&back, &hal));
    CHECK_EQ_INT(0, back.ts590_pass);
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, back.sidetone_sources);
}

int main(void)
{
    RUN(encode_decode_round_trip);
    RUN(decode_accepts_v1_record);
    RUN(decode_accepts_v5_record);
    RUN(defaults_turn_smooth_playout_on);
    RUN(decode_rejects_damage);
    RUN(decode_accepts_longer_payload);
    RUN(flash_save_and_load);
    RUN(read_only_flash_reports_failure);
    return test_report("openrrc_options");
}
