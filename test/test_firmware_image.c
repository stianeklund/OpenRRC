/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test.h"
#include "../src/system/firmware_image.h"
#include "../src/util/crc.h"

struct fake {
    uint8_t mem[0x400];
    unsigned kicks;
};

static void read_staging(void *ctx, uint32_t offset, uint8_t *dst, size_t len)
{
    struct fake *f = ctx;
    for (size_t i = 0; i < len; ++i)
        dst[i] = (offset + i < sizeof f->mem) ? f->mem[offset + i] : 0xff;
}

static void kick(void *ctx) { ++((struct fake *)ctx)->kicks; }

static void put_be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static void put_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* Build a well-formed staged image of `len` total bytes. */
static void build(struct fake *f, uint32_t len, uint8_t type, uint32_t min_boot)
{
    memset(f->mem, 0, sizeof f->mem);
    for (uint32_t i = 16; i < len; ++i)
        f->mem[i] = (uint8_t)(i * 7 + 1);
    put_le(f->mem + 16 + FW_IMAGE_MARKER_OFFSET, FW_IMAGE_MARKER);
    put_le(f->mem + 16 + FW_IMAGE_MIN_BOOTLOADER_OFFSET, min_boot);
    put_be(f->mem, len);
    put_be(f->mem + 4, crc32_raw(f->mem + 16, len - 16));
    put_be(f->mem + 8, 0x5ccd31fb);
    f->mem[12] = type;
    f->kicks = 0;
}

static struct fw_image_env env_for(struct fake *f, uint8_t hw)
{
    struct fw_image_env e = { f, read_staging, kick, hw, FW_IMAGE_BOOT_MAGIC, 0x0205 };
    return e;
}

static void test_accepts_application(void)
{
    struct fake f;
    build(&f, 0x200, FW_IMAGE_TYPE_APPLICATION, 0);
    struct fw_image_env e = env_for(&f, 7);
    CHECK_EQ_INT(FW_IMAGE_OK, fw_image_validate(&e, 0x200, false).verdict);
    CHECK(f.kicks >= 3);
}

static void test_accepts_bootloader_without_hw_checks(void)
{
    struct fake f;
    build(&f, 0x300, FW_IMAGE_TYPE_BOOTLOADER, 0xffff);
    memset(f.mem + 16 + FW_IMAGE_MARKER_OFFSET, 0, 4);
    put_be(f.mem + 4, crc32_raw(f.mem + 16, 0x300 - 16));
    struct fw_image_env e = env_for(&f, 9);
    CHECK_EQ_INT(FW_IMAGE_OK, fw_image_validate(&e, 0x300, true).verdict);
}

static void test_header_errors(void)
{
    struct fake f;
    struct fw_image_result r;
    build(&f, 0x200, FW_IMAGE_TYPE_APPLICATION, 0);
    struct fw_image_env e = env_for(&f, 4);

    CHECK_EQ_INT(FW_IMAGE_NO_DATA, fw_image_validate(&e, 16, false).verdict);
    CHECK_EQ_INT(FW_IMAGE_NO_DATA, fw_image_validate(&e, 0, false).verdict);

    r = fw_image_validate(&e, 0x200, true);
    CHECK_EQ_INT(FW_IMAGE_WRONG_TYPE, r.verdict);
    CHECK_EQ_INT(0x23, r.a); CHECK_EQ_INT(0x24, r.b);

    f.mem[13] = 3;
    r = fw_image_validate(&e, 0x200, false);
    CHECK_EQ_INT(FW_IMAGE_WRONG_SUBTYPE, r.verdict);
    CHECK_EQ_INT(3, r.a);
    f.mem[13] = 0;

    r = fw_image_validate(&e, 0x1ff, false);
    CHECK_EQ_INT(FW_IMAGE_SIZE_MISMATCH, r.verdict);
    CHECK_EQ_INT(0x200, r.a); CHECK_EQ_INT(0x1ff, r.b);

    CHECK_EQ_INT(FW_IMAGE_TOO_LARGE, fw_image_validate(&e, FW_IMAGE_STAGING_SIZE + 1, false).verdict);
}

static void test_crc_is_checked_last_and_detects_corruption(void)
{
    struct fake f;
    build(&f, 0x200, FW_IMAGE_TYPE_APPLICATION, 0);
    uint32_t good = crc32_raw(f.mem + 16, 0x200 - 16);
    f.mem[100] ^= 1;
    struct fw_image_env e = env_for(&f, 1);
    struct fw_image_result r = fw_image_validate(&e, 0x200, false);
    CHECK_EQ_INT(FW_IMAGE_CRC_MISMATCH, r.verdict);
    CHECK_EQ_INT(good, r.a);
    CHECK(r.b != good);
    /* The type check wins over a bad CRC. */
    f.mem[12] = 0x99;
    CHECK_EQ_INT(FW_IMAGE_WRONG_TYPE, fw_image_validate(&e, 0x200, false).verdict);
}

static void test_hardware_gate_applies_above_revision_6(void)
{
    struct fake f;
    build(&f, 0x200, FW_IMAGE_TYPE_APPLICATION, 0);
    memset(f.mem + 16 + FW_IMAGE_MARKER_OFFSET, 0, 4);
    put_be(f.mem + 4, crc32_raw(f.mem + 16, 0x200 - 16));

    struct fw_image_env e = env_for(&f, 6);
    CHECK_EQ_INT(FW_IMAGE_OK, fw_image_validate(&e, 0x200, false).verdict);
    e = env_for(&f, 7);
    struct fw_image_result r = fw_image_validate(&e, 0x200, false);
    CHECK_EQ_INT(FW_IMAGE_DOWNGRADE_BLOCKED, r.verdict);
    CHECK_EQ_INT(6, r.a); CHECK_EQ_INT(7, r.b);
}

static void test_minimum_bootloader_version(void)
{
    struct fake f;
    struct fw_image_env e;
    struct fw_image_result r;

    build(&f, 0x200, FW_IMAGE_TYPE_APPLICATION, 0x0206);   /* needs 2.6, installed 2.5 */
    e = env_for(&f, 8);
    r = fw_image_validate(&e, 0x200, false);
    CHECK_EQ_INT(FW_IMAGE_BOOTLOADER_TOO_OLD, r.verdict);
    CHECK_EQ_INT(2, r.a); CHECK_EQ_INT(6, r.b);

    build(&f, 0x200, FW_IMAGE_TYPE_APPLICATION, 0x0205);
    CHECK_EQ_INT(FW_IMAGE_OK, fw_image_validate(&e, 0x200, false).verdict);

    /* Upper 16 bits of the word are ignored. */
    build(&f, 0x200, FW_IMAGE_TYPE_APPLICATION, 0xabcd0205);
    CHECK_EQ_INT(FW_IMAGE_OK, fw_image_validate(&e, 0x200, false).verdict);

    /* Without the 0xaabbccdd marker the installed version is taken as 1.7. */
    e.boot_magic_word = 0xffffffffu;
    CHECK_EQ_INT(0x0107, fw_image_bootloader_version(&e));
    build(&f, 0x200, FW_IMAGE_TYPE_APPLICATION, 0x0108);
    r = fw_image_validate(&e, 0x200, false);
    CHECK_EQ_INT(FW_IMAGE_BOOTLOADER_TOO_OLD, r.verdict);
    CHECK_EQ_INT(1, r.a); CHECK_EQ_INT(8, r.b);
    build(&f, 0x200, FW_IMAGE_TYPE_APPLICATION, 0x0107);
    CHECK_EQ_INT(FW_IMAGE_OK, fw_image_validate(&e, 0x200, false).verdict);
}

static void test_messages_match_reference_text(void)
{
    char buf[160];
    struct fw_image_result r = { FW_IMAGE_WRONG_TYPE, 0x24, 0x23 };
    fw_image_describe(&r, buf, sizeof buf);
    CHECK_EQ_STR("Not a firmware file for this unit: type 36, expected 35.\n", buf);   /* OpenRRC wording, not v2.95 */
    r = (struct fw_image_result){ FW_IMAGE_SIZE_MISMATCH, 100, 99 };
    fw_image_describe(&r, buf, sizeof buf);
    CHECK_EQ_STR("File size does not match its header: header says 100 bytes, received 99.\n", buf);
    r = (struct fw_image_result){ FW_IMAGE_CRC_MISMATCH, 0xfffffffeu, 5 };
    fw_image_describe(&r, buf, sizeof buf);
    CHECK_EQ_STR("Checksum error: header CRC fffffffe, computed 00000005.\n", buf);   /* unsigned hex, not a negative number */
    r = (struct fw_image_result){ FW_IMAGE_BOOTLOADER_TOO_OLD, 2, 6 };
    fw_image_describe(&r, buf, sizeof buf);
    CHECK_EQ_STR("Update the bootloader to version 2.6 or later before installing this firmware.\n", buf);
    r = (struct fw_image_result){ FW_IMAGE_DOWNGRADE_BLOCKED, 6, 7 };
    fw_image_describe(&r, buf, sizeof buf);
    CHECK_EQ_STR("Downgrade not allowed: the file is for hardware revision 6 or older, this unit is revision 7.\n", buf);
    r = (struct fw_image_result){ FW_IMAGE_NO_DATA, 0, 0 };
    fw_image_describe(&r, buf, sizeof buf);
    CHECK_EQ_STR("The upload contained no firmware data.", buf);
}

int main(void)
{
    RUN(test_accepts_application);
    RUN(test_accepts_bootloader_without_hw_checks);
    RUN(test_header_errors);
    RUN(test_crc_is_checked_last_and_detects_corruption);
    RUN(test_hardware_gate_applies_above_revision_6);
    RUN(test_minimum_bootloader_version);
    RUN(test_messages_match_reference_text);
    return test_report("firmware_image");
}
