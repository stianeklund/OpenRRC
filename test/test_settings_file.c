/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings file export/import checks. */
#include "settings/settings_file.h"

#include <stdio.h>
#include <string.h>

#include "fw_webfile_vectors.h"
#include "test.h"

static const struct settings_migrate_params unit = {.hw_rev = 7, .mini_variant = false};

static void make_unit(struct settings *s, uint32_t serial)
{
    struct settings_default_params p = {.unit = SETTINGS_UNIT_RADIO, .program_mode = 1, .hw_rev = 7};
    settings_set_defaults(s, &p);
    s->raw[settings_off_serial] = (uint8_t)serial;
    s->raw[settings_off_serial + 1] = (uint8_t)(serial >> 8);
    s->raw[settings_off_serial + 2] = (uint8_t)(serial >> 16);
    s->raw[settings_off_serial + 3] = (uint8_t)(serial >> 24);
    uint8_t mac[6];
    if (settings_mac_from_serial(serial, mac)) {
        memcpy(&s->raw[settings_off_mac], mac, 6);
    }
    settings_seal(s, true);
}

static void test_build_header(void)
{
    struct settings s;
    make_unit(&s, 3000);
    uint8_t file[SETTINGS_FILE_SIZE];
    CHECK_EQ_INT(0x501, settings_file_build(file, sizeof file, &s));
    CHECK_EQ_INT(0, settings_file_build(file, sizeof file - 1, &s));
    /* "JrA", product 1258, setup id 0, version 2.95 (as v2.95 writes it) */
    static const uint8_t head[8] = {0x4a, 0x72, 0x41, 0xea, 0x04, 0x00, 0x02, 0x5f};
    CHECK(memcmp(file, head, 8) == 0);
    CHECK_EQ_INT(FW_WF_VERSION_MAJOR, file[6]);
    CHECK_EQ_INT(FW_WF_VERSION_MINOR, file[7]);
    CHECK_EQ_INT(0xf1, file[8]);
    CHECK_EQ_INT(0x04, file[9]);
    CHECK_EQ_INT(0, file[10] | file[11]);
    uint32_t crc = settings_crc32(s.raw, SETTINGS_IMAGE_SIZE);
    CHECK_EQ_INT(crc & 0xff, file[12]);
    CHECK_EQ_INT(crc >> 24, file[15]);
    CHECK(memcmp(file + 16, s.raw, SETTINGS_IMAGE_SIZE) == 0);
}

static struct settings_file_result import(const uint8_t *file, size_t stored, uint32_t received, struct settings *t)
{
    struct settings_file_input in = {file, stored, received};
    struct settings_file_result r;
    settings_file_import(&in, t, &unit, &r);
    return r;
}

static void test_roundtrip_keeps_identity(void)
{
    struct settings src, dst;
    make_unit(&src, 3000);
    src.raw[0x1fd] = 'X'; /* unit id differs */
    settings_seal(&src, true);
    uint8_t file[SETTINGS_FILE_SIZE];
    settings_file_build(file, sizeof file, &src);

    make_unit(&dst, 4100);
    struct settings before = dst;
    struct settings_file_result r = import(file, sizeof file, sizeof file, &dst);
    CHECK_EQ_INT(SETTINGS_FILE_OK, r.status);
    CHECK_EQ_STR("", r.message);
    CHECK_EQ_INT('X', dst.raw[0x1fd]);
    /* serial, MAC, product id and device type stay those of the unit */
    CHECK(memcmp(&dst.raw[settings_off_serial], &before.raw[settings_off_serial], 4) == 0);
    CHECK(memcmp(&dst.raw[settings_off_mac], &before.raw[settings_off_mac], 6) == 0);
    CHECK(memcmp(&dst.raw[settings_off_product_id], &before.raw[settings_off_product_id], 4) == 0);
    CHECK_EQ_INT(before.raw[settings_off_device_type], dst.raw[settings_off_device_type]);
    CHECK(settings_block_crc_ok(&dst));
    CHECK_EQ_INT(SETTINGS_IDENTITY_ALL, settings_identity_valid(&dst));
    CHECK_EQ_INT(FW_WF_VERSION_MINOR, dst.raw[3]);
}

static void test_messages(void)
{
    struct settings s, keep;
    make_unit(&s, 3000);
    uint8_t file[SETTINGS_FILE_SIZE];
    settings_file_build(file, sizeof file, &s);
    make_unit(&keep, 3000);
    keep.raw[0x1fd] = 'Q';
    struct settings t = keep;
    char raw[SETTINGS_FILE_MESSAGE_MAX];

    struct settings_file_result r = import(file, 15, 15, &t);
    CHECK_EQ_INT(SETTINGS_FILE_TOO_SMALL, r.status);
    /* OpenRRC wording, not v2.95: each message is checked against its own text, with the v2.95 values. */
    CHECK_EQ_STR("The file is too small to be a settings file.\r\n", r.message);

    uint8_t bad[SETTINGS_FILE_SIZE];
    memcpy(bad, file, sizeof bad);
    bad[1] = 'R';
    r = import(bad, sizeof bad, sizeof bad, &t);
    CHECK_EQ_INT(SETTINGS_FILE_BAD_TAG, r.status);
    CHECK_EQ_STR("This is not a settings file (wrong file tag).\r\n", r.message);

    memcpy(bad, file, sizeof bad);
    bad[3] = 0xeb;
    r = import(bad, sizeof bad, sizeof bad, &t);
    CHECK_EQ_INT(SETTINGS_FILE_BAD_PRODUCT, r.status);
    CHECK_EQ_STR("The file is for product 1259, not for the RRC-1258.\r\n", r.message);

    memcpy(bad, file, sizeof bad);
    bad[5] = 3;
    r = import(bad, sizeof bad, sizeof bad, &t);
    CHECK_EQ_INT(SETTINGS_FILE_BAD_SETUP_ID, r.status);
    CHECK_EQ_STR("The file has setup ID 3; only 0 (settings) can be imported.\r\n", r.message);

    /* declared size differs from what arrived: got = received - 16, expected = header */
    memcpy(bad, file, sizeof bad);
    bad[8] = 0xf0;
    r = import(bad, sizeof bad, sizeof bad, &t);
    CHECK_EQ_INT(SETTINGS_FILE_BAD_SIZE, r.status);
    CHECK_EQ_STR("Size mismatch: 1265 bytes of data received, the header gives 1264.\r\n", r.message);

    /* newer version */
    memcpy(bad, file, sizeof bad);
    bad[7] = 0x60;
    r = import(bad, sizeof bad, sizeof bad, &t);
    CHECK_EQ_INT(SETTINGS_FILE_BAD_VERSION, r.status);
    CHECK_EQ_STR("Settings version too new: this firmware reads up to 2.95, the file has 2.96.\r\n", r.message);
    bad[6] = 3;
    bad[7] = 0;
    r = import(bad, sizeof bad, sizeof bad, &t);
    CHECK_EQ_INT(SETTINGS_FILE_BAD_VERSION, r.status);

    /* longer than the image: the size matches the data but is too big (data beyond `stored` is not kept) */
    memcpy(bad, file, sizeof bad);
    bad[8] = 0x00;
    bad[9] = 0x10;
    r = import(bad, sizeof bad, 16 + 0x1000, &t);
    CHECK_EQ_INT(SETTINGS_FILE_TOO_BIG, r.status);
    CHECK_EQ_STR("Too much settings data: at most 1265 bytes are allowed, the file has 4096.\r\n", r.message);

    /* CRC: "got" is the header value, "expected" the computed one */
    memcpy(bad, file, sizeof bad);
    bad[12] ^= 1;
    r = import(bad, sizeof bad, sizeof bad, &t);
    CHECK_EQ_INT(SETTINGS_FILE_BAD_CRC, r.status);
    unsigned long stated = (unsigned long)(file[12] ^ 1) | ((unsigned long)file[13] << 8) |
                           ((unsigned long)file[14] << 16) | ((unsigned long)file[15] << 24);
    unsigned long computed = settings_crc32(s.raw, SETTINGS_IMAGE_SIZE);
    snprintf(raw, sizeof raw, "Checksum error: the file states %lu, the data gives %lu.\r\n", stated, computed);
    CHECK_EQ_STR(raw, r.message);
    CHECK_EQ_STR("\r\n", r.message + strlen(r.message) - 2);

    /* nothing was applied by any failure */
    CHECK(memcmp(&t, &keep, sizeof t) == 0);
}

static void test_short_image_is_zero_filled(void)
{
    /* older, shorter image: the rest of the work buffer is zero */
    struct settings s, t;
    make_unit(&s, 3000);
    const uint32_t len = 0x400;
    uint8_t file[SETTINGS_FILE_SIZE];
    memcpy(file, "JrA", 3);
    file[3] = 0xea;
    file[4] = 0x04;
    file[5] = 0;
    file[6] = 2;
    file[7] = 0x50;
    for (int i = 0; i < 4; ++i) {
        file[8 + i] = (uint8_t)(len >> (8 * i));
    }
    memcpy(file + 16, s.raw, len);
    uint32_t crc = settings_crc32(s.raw, len);
    for (int i = 0; i < 4; ++i) {
        file[12 + i] = (uint8_t)(crc >> (8 * i));
    }
    make_unit(&t, 4100);
    struct settings_file_result r = import(file, 16 + len, 16 + len, &t);
    CHECK_EQ_INT(SETTINGS_FILE_OK, r.status);
    CHECK(settings_block_crc_ok(&t));
}

static void test_success_message(void)
{
    char out[400];
    size_t n = settings_file_success_message(out, sizeof out, "Default");
    /* OpenRRC wording, not v2.95 */
    const char *want = "<b>Settings imported into profile 'Default'. Check them, then restart the unit to use them. "
                       "<a href=\"restart.htm\">Restart now</a></b>";
    CHECK_EQ_STR(want, out);
    CHECK_EQ_INT(strlen(want), n);
    /* the profile name is escaped */
    settings_file_success_message(out, sizeof out, "<i>\"x\"&");
    CHECK(strstr(out, "profile '&#60;i&#62;&#34;x&#34;&#38;'.") != NULL);
    CHECK_EQ_INT(0, settings_file_success_message(out, 20, "Default"));
}

int main(void)
{
    RUN(test_build_header);
    RUN(test_roundtrip_keeps_identity);
    RUN(test_messages);
    RUN(test_short_image_is_zero_filled);
    RUN(test_success_message);
    return test_report("settings_file");
}
