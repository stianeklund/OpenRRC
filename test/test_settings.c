/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings tests: typed access, validation, and optional compatibility vector checks. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fw_settings_vectors.h"
#include "settings/settings.h"
#include "settings/settings_store.h"
#include "test.h"
#include "util/crc.h"

#define FLASH_SIZE 0x200000u

struct mock_flash {
    uint8_t mem[FLASH_SIZE];
    int protect_depth;          /* > 0 while writes are unprotected */
    int stray_writes;           /* programs or erases outside the settings map */
    int writes_while_protected;
    int erases;
    long fail_program_after;    /* program calls left before failing, < 0 = never */
};

static bool in_settings_map(uint32_t addr)
{
    return addr < 0x1000 || (addr >= 0x80000 && addr < 0x81000) || (addr >= 0x101000 && addr < 0x102000) ||
           (addr >= 0x116000 && addr < 0x118000) || (addr >= 0x102000 && addr < 0x112000) ||
           (addr >= 0x160000 && addr < 0x170000);
}

static bool m_read(void *c, uint32_t addr, uint8_t *buf, size_t len)
{
    struct mock_flash *m = c;
    if (addr + len > FLASH_SIZE) {
        return false;
    }
    memcpy(buf, &m->mem[addr], len);
    return true;
}

static bool m_erase(void *c, uint32_t addr)
{
    struct mock_flash *m = c;
    addr &= ~0xfffu;
    if (!in_settings_map(addr)) {
        ++m->stray_writes;
    }
    if (m->protect_depth <= 0) {
        ++m->writes_while_protected;
    }
    ++m->erases;
    memset(&m->mem[addr], 0xff, 0x1000);
    return true;
}

static bool m_program(void *c, uint32_t addr, const uint8_t *data, size_t len)
{
    struct mock_flash *m = c;
    if (m->fail_program_after == 0) {
        return false;
    }
    if (m->fail_program_after > 0) {
        --m->fail_program_after;
    }
    if (!in_settings_map(addr) || addr + len > FLASH_SIZE) {
        ++m->stray_writes;
        return false;
    }
    if (m->protect_depth <= 0) {
        ++m->writes_while_protected;
    }
    for (size_t i = 0; i < len; ++i) {
        m->mem[addr + i] &= data[i];
    }
    return true;
}

static void m_protect(void *c, bool protect)
{
    struct mock_flash *m = c;
    m->protect_depth += protect ? -1 : 1;
}

static void mock_reset(struct mock_flash *m)
{
    memset(m, 0, sizeof *m);
    memset(m->mem, 0xff, sizeof m->mem);
    m->fail_program_after = -1;
}

static struct settings_flash_hal hal_for(struct mock_flash *m)
{
    struct settings_flash_hal h = {m, m_read, m_erase, m_program, m_protect};
    return h;
}

/* ---- hex helpers ---------------------------------------------------------------------------- */

static int hex_val(char c)
{
    return c <= '9' ? c - '0' : c - 'a' + 10;
}

static void from_hex(const char *hex, uint8_t *out, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        out[i] = (uint8_t)(hex_val(hex[2 * i]) * 16 + hex_val(hex[2 * i + 1]));
    }
}

static void load_image_hex(struct settings *s, const char *hex)
{
    from_hex(hex, s->raw, SETTINGS_IMAGE_SIZE);
}

static int image_diff_raw(const struct settings *s, const uint8_t exp[SETTINGS_IMAGE_SIZE], const char *what, const char *name)
{
    int bad = 0;
    for (size_t i = 0; i < SETTINGS_IMAGE_SIZE; ++i) {
        if (s->raw[i] != exp[i]) {
            if (bad < 4) {
                fprintf(stderr, "%s [%s]: offset 0x%03zx: got %02x, firmware %02x\n", what, name, i, s->raw[i], exp[i]);
            }
            ++bad;
        }
    }
    return bad;
}

static int image_diff(const struct settings *s, const char *expected_hex, const char *what, const char *name)
{
    uint8_t exp[SETTINGS_IMAGE_SIZE];
    from_hex(expected_hex, exp, sizeof exp);
    return image_diff_raw(s, exp, what, name);
}

/* ---- basic behaviour ------------------------------------------------------------------------ */

static void test_crc_and_layout(void)
{
    static const uint8_t check[] = "123456789";
    CHECK_EQ_INT(0x31c3, settings_crc16(check, 9));
    CHECK(settings_crc32(check, 9) == crc32_raw(check, 9));
    CHECK(settings_crc16(check, 9) == crc16_xmodem(check, 9));
    CHECK_EQ_INT(0x4f1, SETTINGS_IMAGE_SIZE);
    CHECK_EQ_INT(117, SETTING_COUNT);
}

static void test_typed_access(void)
{
    struct settings s;
    memset(&s, 0, sizeof s);
    settings_set_number(&s, SETTING_SIP_PORT, 0x12345);
    CHECK_EQ_INT(0x2345, settings_get_number(&s, SETTING_SIP_PORT));   /* truncated to the field width */
    CHECK(s.raw[0x14b] == 0x45 && s.raw[0x14c] == 0x23);
    CHECK(settings_set_string(&s, SETTING_UNIT_ID, "Hello"));
    CHECK_EQ_STR("Hello", settings_get_string(&s, SETTING_UNIT_ID));
    CHECK(!settings_set_string(&s, SETTING_WEBUSR1, "0123456789abcdefXX"));
    CHECK_EQ_INT(0, s.raw[0x224 + 16]);
    const uint8_t ip[4] = {10, 0, 1, 7};
    settings_set_ipv4(&s, SETTING_IP, ip);
    char text[40];
    settings_format(&s, SETTING_IP, text, sizeof text);
    CHECK_EQ_STR("10.0.1.7", text);
    bool changed = false;
    CHECK(settings_parse(&s, SETTING_IP, "192.168.1.9", &changed) && changed);
    CHECK(s.raw[0xe] == 192 && s.raw[0x11] == 9);
    CHECK(settings_parse(&s, SETTING_GATEWAY, "garbage", &changed));   /* stores 0.0.0.0 */
    CHECK_EQ_INT(0, s.raw[0x16] | s.raw[0x17] | s.raw[0x18] | s.raw[0x19]);
    CHECK(!settings_parse(&s, SETTING_CMD_PORT, "12999", &changed) && !changed);
    CHECK(settings_parse(&s, SETTING_CMD_PORT, "13002", &changed) && changed);
    settings_format(&s, SETTING_UART0_TERMINATOR, text, sizeof text);
    CHECK_EQ_STR("00", text);
    CHECK(settings_parse(&s, SETTING_UART0_TERMINATOR, "0d", &changed));
    CHECK_EQ_INT(0x0d, s.raw[0x281]);
}

static void test_find_and_visibility(void)
{
    enum settings_id id;
    CHECK(settings_find("out0Mode", SETTING_AUDIENCE_RADIO, &id) && id == SETTING_OUT0_MODE_RADIO);
    CHECK(settings_find("out0Mode", SETTING_AUDIENCE_PANEL, &id) && id == SETTING_OUT0_MODE_PANEL);
    CHECK(settings_find("CMDPort", SETTING_AUDIENCE_BOTH, &id) && id == SETTING_CMD_PORT);
    CHECK(!settings_find("nope", SETTING_AUDIENCE_BOTH, &id));
    CHECK(settings_visible(SETTING_AUDIO_DUAL_RX, false, 6));
    CHECK(!settings_visible(SETTING_AUDIO_DUAL_RX, false, 5));
    CHECK(!settings_visible(SETTING_AUDIO_DUAL_RX, true, 7));
    /* Negative gate -4: the row shows only below revision 4, so revision 5 hides it. */
    CHECK(settings_visible(SETTING_CTRL_PANEL, false, 3));
    CHECK(!settings_visible(SETTING_CTRL_PANEL, false, 4));
    CHECK(!settings_visible(SETTING_CTRL_PANEL, true, 5));
    CHECK(settings_visible(SETTING_SPEED_WPM, true, 3));
    CHECK(!settings_visible(SETTING_SPEED_WPM, true, 4));
    CHECK(!settings_visible(SETTING_SPEED_WPM, true, 5));
}

/* Defaults set inppreamp (0x28f) from revision 5 on: 0 on revision 4, 1 on revision 5. */
static void test_defaults_input_preamp_by_revision(void)
{
    for (uint8_t hw = 3; hw <= 8; ++hw) {
        struct settings s;
        memset(&s, 0, sizeof s);
        const struct settings_default_params p = {SETTINGS_UNIT_PANEL, 18, hw, false};
        settings_set_defaults(&s, &p);
        CHECK_EQ_INT(hw >= 5 ? 1 : 0, s.raw[0x28f]);
    }
}

static void test_validation(void)
{
    struct settings s;
    memset(&s, 0, sizeof s);
    CHECK_EQ_INT(SETTINGS_OK, settings_check_number(SETTING_UART0_DATA_BITS, 8));
    CHECK_EQ_INT(SETTINGS_ERR_RANGE, settings_check_number(SETTING_UART0_DATA_BITS, 9));
    CHECK_EQ_INT(SETTINGS_ERR_RANGE, settings_check_number(SETTING_UART0_DATA_BITS, 4));
    CHECK_EQ_INT(SETTINGS_OK, settings_check_number(SETTING_SPEED_WPM, 0));      /* 0 allowed although range is 10..40 */
    CHECK_EQ_INT(SETTINGS_OK, settings_check_number(SETTING_SPEED_WPM, 25));
    CHECK_EQ_INT(SETTINGS_ERR_RANGE, settings_check_number(SETTING_SPEED_WPM, 5));
    CHECK_EQ_INT(SETTINGS_ERR_RANGE, settings_check_number(SETTING_SPEED_WPM, 41));
    CHECK_EQ_INT(SETTINGS_ERR_RANGE, settings_check_number(SETTING_CMD_PORT, 70000));
    CHECK_EQ_INT(SETTINGS_ERR_RANGE, settings_check_number(SETTING_DHCP, 256));
    CHECK_EQ_INT(SETTINGS_OK, settings_check_number(SETTING_INPPGA, 63));
    CHECK_EQ_INT(SETTINGS_ERR_RANGE, settings_check_number(SETTING_INPPGA, 64));
    CHECK_EQ_INT(SETTINGS_ERR_KIND, settings_check_number(SETTING_UNIT_ID, 1));

    CHECK_EQ_INT(SETTINGS_OK, settings_set_checked(&s, SETTING_SIP_PORT, "13000"));
    CHECK_EQ_INT(13000, settings_get_number(&s, SETTING_SIP_PORT));
    CHECK_EQ_INT(SETTINGS_ERR_FORMAT, settings_set_checked(&s, SETTING_SIP_PORT, "13x"));
    CHECK_EQ_INT(SETTINGS_ERR_FORMAT, settings_set_checked(&s, SETTING_SIP_PORT, ""));
    CHECK_EQ_INT(SETTINGS_ERR_RANGE, settings_set_checked(&s, SETTING_SIP_PORT, "70000"));
    CHECK_EQ_INT(13000, settings_get_number(&s, SETTING_SIP_PORT));            /* unchanged after a rejection */
    CHECK_EQ_INT(SETTINGS_ERR_RANGE, settings_set_checked(&s, SETTING_UART0_PARITY, "5"));
    CHECK_EQ_INT(SETTINGS_OK, settings_set_checked(&s, SETTING_UART0_PARITY, "4"));
    CHECK_EQ_INT(SETTINGS_OK, settings_set_checked(&s, SETTING_IP, "192.168.0.7"));
    CHECK_EQ_INT(SETTINGS_ERR_FORMAT, settings_set_checked(&s, SETTING_IP, "192.168.0"));
    CHECK_EQ_INT(SETTINGS_ERR_FORMAT, settings_set_checked(&s, SETTING_IP, "192.168.0.256"));
    CHECK_EQ_INT(SETTINGS_OK, settings_set_checked(&s, SETTING_IP, ""));        /* empty = 0.0.0.0 */
    CHECK_EQ_INT(SETTINGS_OK, settings_set_checked(&s, SETTING_UNIT_ID, "My unit"));
    CHECK_EQ_INT(SETTINGS_ERR_LENGTH, settings_set_checked(&s, SETTING_WEBUSR1, "0123456789abcdefg"));
    CHECK_EQ_INT(SETTINGS_OK, settings_set_checked(&s, SETTING_UART0_TERMINATOR, "0D"));
    CHECK_EQ_INT(SETTINGS_ERR_FORMAT, settings_set_checked(&s, SETTING_UART0_TERMINATOR, "0G"));
    CHECK_EQ_INT(SETTINGS_ERR_KIND, settings_set_checked(&s, SETTING_OUT0_ON_OFF, "1"));
}

/* ---- v2.95 vectors -------------------------------------------------------------------------- */

static void test_defaults_vectors(void)
{
    int bad = 0;
    for (size_t i = 0; i < FW_DEFAULTS_COUNT; ++i) {
        const struct fw_defaults_case *c = &FW_DEFAULTS[i];
        struct settings s;
        memset(&s, 0, sizeof s);
        for (size_t k = 0; k < 4; ++k) {
            s.raw[settings_off_serial + k] = (uint8_t)(c->serial >> (8 * k));
            s.raw[settings_off_product_id + k] = (uint8_t)(c->pid >> (8 * k));
        }
        memcpy(&s.raw[settings_off_mac], c->mac, 6);
        s.raw[settings_off_device_type] = c->device_type;
        s.raw[settings_off_usb_serial] = c->usb_serial;
        settings_seal(&s, false);
        static const uint16_t crc_offsets[4] = {settings_off_serial_crc, settings_off_mac_crc, settings_off_product_id_crc,
                                                settings_off_device_type_crc};
        for (int b = 0; b < 4; ++b) {
            if ((c->crc_ok_mask & (1u << b)) == 0) {
                s.raw[crc_offsets[b]] = 0xa5;
                s.raw[crc_offsets[b] + 1] = 0xa5;
            }
        }
        /* The role check reads the control panel byte; the defaults set it from the unit */
        const struct settings_default_params p = {c->unit == 1 ? SETTINGS_UNIT_PANEL : SETTINGS_UNIT_RADIO, c->mode, c->hw,
                                                  c->mini != 0};
        settings_set_defaults(&s, &p);
        settings_seal(&s, true);
        char name[48];
        (void)snprintf(name, sizeof name, "defaults #%zu u%d m%d hw%d mini%d", i, c->unit, c->mode, c->hw, c->mini);
        struct settings exp;
        from_hex(c->expected, exp.raw, sizeof exp.raw);
        /* Deviation: a unit with no valid MAC gets the locally administered 02:00:00:00:00:00, not v2.95's address. */
        static const uint8_t vendor_fallback[6] = {0x00, 0x50, 0xc2, 0x11, 0x00, 0x00};
        static const uint8_t fallback[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x00};
        if (memcmp(c->mac, vendor_fallback, 6) != 0 && memcmp(&exp.raw[settings_off_mac], vendor_fallback, 6) == 0) {
            memcpy(&exp.raw[settings_off_mac], fallback, 6);
            settings_seal(&exp, true);
        }
        bad += image_diff_raw(&s, exp.raw, "defaults", name);
    }
    CHECK_EQ_INT(0, bad);
}

enum { DDNS_FIRST = 0x156, DDNS_END = 0x1fb };

static void test_migrate_vectors(void)
{
    int bad = 0;
    int saves = 0;
    for (size_t i = 0; i < FW_MIGRATE_COUNT; ++i) {
        const struct fw_migrate_case *c = &FW_MIGRATE[i];
        struct settings s;
        load_image_hex(&s, c->in);
        const struct settings in = s;
        const struct settings_migrate_params p = {c->hw, c->mini != 0, NULL, NULL};
        const bool save = settings_migrate(&s, &p);
        if (save != (c->saved != 0)) {
            fprintf(stderr, "migrate #%zu: save decision %d, firmware %d (version %u.%u)\n", i, save, c->saved, s.raw[2], s.raw[3]);
            ++bad;
        }
        if (save) {
            settings_seal(&s, true);
            ++saves;
        }
        char name[32];
        (void)snprintf(name, sizeof name, "migrate #%zu", i);
        struct settings exp;
        from_hex(c->out, exp.raw, sizeof exp.raw);
        if (s.raw[0x2a7] == 1) {
            /* Deviation: DDNS provider 1 keeps the stored servers, host name and account (0x156-0x1fa). */
            memcpy(&exp.raw[DDNS_FIRST], &in.raw[DDNS_FIRST], DDNS_END - DDNS_FIRST);
            if (save)
                settings_seal(&exp, true);
        }
        bad += image_diff_raw(&s, exp.raw, "migrate", name);
    }
    CHECK_EQ_INT(0, bad);
    CHECK(saves > 20 && saves < (int)FW_MIGRATE_COUNT);
}

/* The flash image after an operation must equal v2.95's in every settings region, and
 * nothing else may be written. */
static int compare_flash(const struct mock_flash *m, const struct fw_region *regs, uint32_t n, const char *name)
{
    static const struct {
        uint32_t addr, len;
    } map[] = {{0x000000, 0x4f1}, {0x080000, 0x4f1}, {0x101000, 0x8c}, {0x116000, 0x26a}, {0x117000, 0x26a},
               {0x102000, 0x4f1}, {0x104000, 0x4f1}, {0x106000, 0x4f1}, {0x108000, 0x4f1}, {0x10a000, 0x4f1},
               {0x160000, 0x4f1}, {0x162000, 0x4f1}, {0x164000, 0x4f1}, {0x166000, 0x4f1}, {0x168000, 0x4f1}};
    int bad = 0;
    for (size_t r = 0; r < sizeof map / sizeof map[0]; ++r) {
        uint8_t expected[0x4f1];
        memset(expected, 0xff, sizeof expected);
        for (uint32_t k = 0; k < n; ++k) {
            if (regs[k].addr == map[r].addr) {
                from_hex(regs[k].hex, expected, regs[k].len);
            }
        }
        for (uint32_t i = 0; i < map[r].len; ++i) {
            if (m->mem[map[r].addr + i] != expected[i]) {
                if (bad < 6) {
                    fprintf(stderr, "flash [%s]: 0x%06x+0x%03x: got %02x, firmware %02x\n", name, map[r].addr, i,
                            m->mem[map[r].addr + i], expected[i]);
                }
                ++bad;
            }
        }
    }
    return bad;
}

/* Deviations from v2.95, which keeps (and at boot even seals) a damaged record while a good backup exists. True when the case
 * is one of them and was checked here. */
static bool store_deviation(const struct fw_store_case *c, const struct mock_flash *m, const struct mock_flash *before,
                            const struct settings *s, const struct settings_load_report *rep)
{
    static const char *const from_backup[] = {"load_primary_data", "load_primary_crc", "load_primary_blank",
                                              "load_profile1_primary_bad", "load_profile2_primary_bad",
                                              "load_profile5_primary_bad"};
    static const char *const default_identity[] = {"load_profile1_default_ident_bad", "load_profile2_default_ident_bad",
                                                   "load_profile5_default_ident_bad"};
    uint32_t primary;
    uint32_t backup;

    settings_store_profile_addresses(c->profile, &primary, &backup);
    for (size_t i = 0; i < sizeof from_backup / sizeof from_backup[0]; ++i) {
        if (strcmp(c->name, from_backup[i]) == 0) {
            CHECK(rep->restored_from_backup && rep->stored_crc_ok);
            CHECK(memcmp(&m->mem[primary], &before->mem[backup], SETTINGS_IMAGE_SIZE) == 0);
            CHECK(memcmp(&m->mem[backup], &before->mem[backup], SETTINGS_IMAGE_SIZE) == 0);
            return true;
        }
    }
    for (size_t i = 0; i < sizeof default_identity / sizeof default_identity[0]; ++i) {
        if (strcmp(c->name, default_identity[i]) == 0) {
            /* The profile gets the identity of Default's backup; nothing is written. */
            CHECK(rep->identity_recovered != 0 && rep->stored_crc_ok);
            CHECK(memcmp(&s->raw[settings_off_serial], &before->mem[SETTINGS_FLASH_BACKUP_DEFAULT + settings_off_serial], 4) == 0);
            CHECK(memcmp(m->mem, before->mem, sizeof m->mem) == 0);
            return true;
        }
    }
    if (strcmp(c->name, "boot_profile1_bad") == 0) {   /* an unselected profile with a good backup */
        settings_store_profile_addresses(1, &primary, &backup);
        CHECK(memcmp(&m->mem[primary], &before->mem[backup], SETTINGS_IMAGE_SIZE) == 0);
        return true;
    }
    if (strcmp(c->name, "boot_selected_bad") == 0) {   /* no usable copy: not sealed, left as it is */
        CHECK(!rep->stored_crc_ok && !rep->flash_error);
        CHECK(memcmp(m->mem, before->mem, sizeof m->mem) == 0);
        return true;
    }
    return false;
}

static void test_store_vectors(void)
{
    int bad = 0;
    for (size_t i = 0; i < FW_STORE_COUNT; ++i) {
        const struct fw_store_case *c = &FW_STORE[i];
        static struct mock_flash m;
        static struct mock_flash before;
        mock_reset(&m);
        for (uint32_t k = 0; k < c->n_in; ++k) {
            from_hex(c->flash_in[k].hex, &m.mem[c->flash_in[k].addr], c->flash_in[k].len);
        }
        before = m;
        struct settings_store st;
        const struct settings_flash_hal hal = hal_for(&m);
        const struct settings_platform pf = {c->hw, c->mini != 0, c->pin_high != 0};
        settings_store_init(&st, &hal, &pf);
        st.write_backup = c->write_backup != 0;
        struct settings s;
        memset(&s, 0, sizeof s);
        struct settings_load_report rep;
        memset(&rep, 0, sizeof rep);
        bool ok = true;
        switch (c->op) {
        case FW_OP_LOAD:
            settings_store_select(&st, c->profile);
            ok = settings_store_load(&st, &s, &rep);
            break;
        case FW_OP_SAVE:
            settings_store_select(&st, c->profile);
            load_image_hex(&s, c->image_in);
            ok = settings_store_save(&st, &s, c->mode != 0);
            break;
        case FW_OP_FACTORY:
            settings_store_select(&st, c->profile);
            load_image_hex(&s, c->image_in);
            ok = settings_store_factory_reset(&st, &s, c->unit == 1 ? SETTINGS_UNIT_PANEL : SETTINGS_UNIT_RADIO, c->mode);
            break;
        case FW_OP_SWITCH:
            ok = settings_store_switch_profile(&st, &s, c->profile, &rep);
            break;
        case FW_OP_BOOT:
            ok = settings_store_boot(&st, &s, &rep);
            break;
        }
        if (store_deviation(c, &m, &before, &s, &rep)) {
            continue;
        }
        if (c->op == FW_OP_LOAD && ok != (c->ret != 0)) {
            fprintf(stderr, "[%s] load result %d, firmware %d\n", c->name, ok, c->ret);
            ++bad;
        }
        bad += image_diff(&s, c->image_out, "store image", c->name);
        bad += compare_flash(&m, c->flash_out, c->n_out, c->name);
        if (m.stray_writes != 0 || m.protect_depth != 0 || m.writes_while_protected != 0) {
            fprintf(stderr, "[%s] stray=%d protect_depth=%d unprotected=%d\n", c->name, m.stray_writes, m.protect_depth,
                    m.writes_while_protected);
            ++bad;
        }
    }
    CHECK_EQ_INT(0, bad);
}

/* ---- behaviour that does not need the vectors ------------------------------------------------ */

static void make_device(struct mock_flash *m, struct settings_store *st, struct settings *s, uint8_t hw)
{
    mock_reset(m);
    const struct settings_flash_hal hal = hal_for(m);
    const struct settings_platform pf = {hw, false, true};
    settings_store_init(st, &hal, &pf);
    memset(s, 0, sizeof *s);
    st->write_backup = true;
    CHECK(settings_store_factory_reset(st, s, SETTINGS_UNIT_PANEL, 4));
    const struct settings_migrate_params mp = {hw, false, NULL, NULL};
    (void)settings_migrate(s, &mp);   /* the normalised image, as it is after a first load */
    CHECK(settings_store_save(st, s, true));
    st->write_backup = false;
}

static void test_round_trip(void)
{
    static struct mock_flash m;
    struct settings_store st;
    struct settings s;
    struct settings back;
    make_device(&m, &st, &s, 7);
    struct settings_load_report rep;
    CHECK(settings_store_load(&st, &back, &rep));
    CHECK(rep.crc_ok && rep.stored_crc_ok && !rep.backup_rewritten);
    CHECK(rep.identity_recovered == 0 && rep.identity_lost == 0);
    CHECK(memcmp(back.raw, s.raw, SETTINGS_IMAGE_SIZE) == 0);
    CHECK_EQ_INT(0, m.protect_depth);
}

static void test_primary_corrupt_falls_back_to_backup(void)
{
    static struct mock_flash m;
    struct settings_store st;
    struct settings s;
    struct settings good;
    make_device(&m, &st, &s, 7);
    good = s;
    m.mem[0x120] ^= 0x04;   /* primary data corrupted, CRC now wrong */
    struct settings_load_report rep;
    struct settings loaded;
    CHECK(settings_store_load(&st, &loaded, &rep));
    CHECK(rep.crc_ok && rep.restored_from_backup);
    CHECK(memcmp(loaded.raw, good.raw, SETTINGS_IMAGE_SIZE) == 0);
    CHECK(settings_store_load(&st, &loaded, &rep));   /* primary was repaired */
    CHECK(!rep.restored_from_backup);
}

/* Both copies damaged: nothing usable, and nothing is written that could make it look usable. */
static void test_both_corrupt_writes_nothing(void)
{
    static struct mock_flash m;
    static struct mock_flash before;
    struct settings_store st;
    struct settings s;
    make_device(&m, &st, &s, 7);
    m.mem[0x120] ^= 0x04;
    m.mem[settings_off_serial] ^= 0x04;
    m.mem[0x80000 + 0x130] ^= 0x04;
    before = m;
    struct settings_load_report rep;
    CHECK(!settings_store_boot(&st, &s, &rep));
    CHECK(!rep.stored_crc_ok && !rep.flash_error);
    CHECK(memcmp(before.mem, m.mem, sizeof m.mem) == 0);
}

/* A power cut during a save: the primary sector is erased and holds the first `cut` bytes of the new record. The next start
 * gives the settings of the backup, and keeps the common-network records. */
static void test_torn_save_is_recovered(void)
{
    static struct mock_flash whole;
    static struct mock_flash m;
    struct settings_store st;
    struct settings s;
    make_device(&whole, &st, &s, 7);
    const struct settings backup = s;
    st.write_backup = false;
    settings_set_number(&s, SETTING_CMD_PORT, 14002);
    CHECK(settings_store_save(&st, &s, true));
    for (size_t cut = 0; cut < SETTINGS_IMAGE_SIZE; cut += cut < 16 || cut > SETTINGS_IMAGE_SIZE - 16 ? 1 : 13) {
        m = whole;
        memset(&m.mem[cut], 0xff, SETTINGS_IMAGE_SIZE - cut);
        const struct settings_flash_hal hal = hal_for(&m);
        struct settings_store again;
        settings_store_init(&again, &hal, &st.platform);
        struct settings loaded;
        struct settings_load_report rep;
        CHECK(settings_store_boot(&again, &loaded, &rep));
        CHECK(settings_block_crc_ok(&loaded));
        const long port = settings_get_number(&loaded, SETTING_CMD_PORT);
        CHECK(port == 13002 || (port == 14002 && memcmp(loaded.raw, s.raw, SETTINGS_CRC_OFFSET) == 0));
        CHECK(memcmp(&loaded.raw[settings_off_mac], &backup.raw[settings_off_mac], 6) == 0);
        CHECK(memcmp(&m.mem[SETTINGS_FLASH_COMMON_A], &whole.mem[SETTINGS_FLASH_COMMON_A], SETTINGS_COMMON_RECORD_SIZE) == 0);
    }
}

/* The identity belongs to Default: a profile sealed with an older MAC address stays valid. */
static void test_profile_follows_the_default_identity(void)
{
    static struct mock_flash m;
    struct settings_store st;
    struct settings s;
    struct settings_load_report rep;
    make_device(&m, &st, &s, 7);
    CHECK(settings_store_switch_profile(&st, &s, 1, &rep));
    settings_store_select(&st, 0);
    CHECK(settings_store_load(&st, &s, &rep));
    s.raw[settings_off_mac + 5] ^= 0x11;
    st.write_backup = true;
    CHECK(settings_store_save(&st, &s, true));
    st.write_backup = false;
    const uint8_t mac5 = s.raw[settings_off_mac + 5];
    settings_store_select(&st, 1);
    CHECK(settings_store_load(&st, &s, &rep));
    CHECK(rep.stored_crc_ok);
    CHECK_EQ_INT(mac5, s.raw[settings_off_mac + 5]);
    memset(m.mem, 0xff, SETTINGS_IMAGE_SIZE);        /* power cut while Default was saved */
    CHECK(settings_store_load(&st, &s, &rep));
    CHECK_EQ_INT(mac5, s.raw[settings_off_mac + 5]);
}

static void test_identity_recovery(void)
{
    static struct mock_flash m;
    struct settings_store st;
    struct settings s;
    make_device(&m, &st, &s, 7);
    st.write_backup = true;
    s.raw[settings_off_serial] = 0x42;
    CHECK(settings_store_save(&st, &s, true));
    st.write_backup = false;
    m.mem[settings_off_serial] ^= 0xff;                     /* serial no longer matches its CRC in the primary */
    m.mem[settings_off_serial_crc] ^= 0x01;
    struct settings loaded;
    struct settings_load_report rep;
    CHECK(settings_store_load(&st, &loaded, &rep));
    CHECK((rep.identity_recovered & SETTINGS_IDENTITY_SERIAL) != 0);
    CHECK_EQ_INT(0x42, loaded.raw[settings_off_serial]);
}

static void test_blank_flash_boots_to_valid_defaults_state(void)
{
    static struct mock_flash m;
    struct settings_store st;
    struct settings s;
    mock_reset(&m);
    const struct settings_flash_hal hal = hal_for(&m);
    const struct settings_platform pf = {7, false, false};
    settings_store_init(&st, &hal, &pf);
    struct settings_load_report rep;
    CHECK(settings_store_boot(&st, &s, &rep));
    CHECK(rep.crc_ok);
    CHECK_EQ_INT(13002, settings_get_number(&s, SETTING_CMD_PORT));
    CHECK_EQ_INT(0, m.protect_depth);
    CHECK_EQ_INT(0, m.stray_writes);
}

struct print_capture {
    char text[1024];
};

static void capture_print(void *ctx, const char *text)
{
    struct print_capture *c = ctx;
    strncat(c->text, text, sizeof c->text - strlen(c->text) - 1);
}

/* The settings messages of a boot on all-0xff flash (hardware revision 7, strap low), before the system report. The third
 * save is a mid-migration record: OpenRRC writes the reserved bits 2..7 of its flags byte 0x267 as 0, so that save prints
 * the same CRC, 42206, as the final saves. */
static void test_blank_flash_prints_the_firmware_messages(void)
{
    static struct mock_flash m;
    static struct print_capture cap;
    struct settings_store st;
    struct settings s;
    mock_reset(&m);
    memset(&cap, 0, sizeof cap);
    const struct settings_flash_hal hal = hal_for(&m);
    const struct settings_platform pf = {7, false, false};
    settings_store_init(&st, &hal, &pf);
    st.print = capture_print;
    st.print_ctx = &cap;
    struct settings_load_report rep;
    CHECK(settings_store_boot(&st, &s, &rep));
    CHECK_EQ_STR("settings: serial number CRC is bad, trying the backup: no usable copy\n"
                 "settings: MAC address CRC is bad, trying the backup: no usable copy\n"
                 "settings: product ID CRC is bad, trying the backup: no usable copy\n"
                 "settings: device type CRC is bad, trying the backup: no usable copy\n"
                 "using the board's unit-select strap instead\n"
                 "settings: Wi-Fi block saved, CRC 16866\n"
                 "settings: Wi-Fi block saved, CRC 42206\n"
                 "settings: Wi-Fi block saved, CRC 42206\n"
                 "settings: backup copy CRC is bad, writing a new copy\n"
                 "settings: writing the backup copy\n"
                 "settings: Wi-Fi block saved, CRC 42206\n",
                 cap.text);
}

/* Device type with no valid copy: from revision 4 the P1.29 strap decides (high = radio unit) and the image is saved;
 * below revision 4 the byte it read is kept and nothing is said about the strap. */
static void boot_blank(uint8_t hw, bool strap_high, struct settings *s, struct print_capture *cap)
{
    static struct mock_flash m;
    struct settings_store st;
    struct settings_load_report rep;
    mock_reset(&m);
    memset(cap, 0, sizeof *cap);
    const struct settings_flash_hal hal = hal_for(&m);
    const struct settings_platform pf = {hw, false, strap_high};
    settings_store_init(&st, &hal, &pf);
    st.print = capture_print;
    st.print_ctx = cap;
    CHECK(settings_store_boot(&st, s, &rep));
}

static void test_device_type_strap_by_revision(void)
{
    static struct print_capture cap;
    struct settings s;

    boot_blank(5, true, &s, &cap);
    CHECK(strstr(cap.text, "using the board's unit-select strap instead\n") != NULL);
    CHECK_EQ_INT(0, s.raw[settings_off_device_type]);
    boot_blank(5, false, &s, &cap);
    CHECK(strstr(cap.text, "using the board's unit-select strap instead\n") != NULL);
    CHECK_EQ_INT(1, s.raw[settings_off_device_type]);
    boot_blank(3, true, &s, &cap);
    CHECK(strstr(cap.text, "settings: device type CRC is bad, trying the backup: no usable copy\n") != NULL);
    CHECK(strstr(cap.text, "unit-select strap") == NULL);
}

static void test_flash_errors_are_reported(void)
{
    static struct mock_flash m;
    struct settings_store st;
    struct settings s;
    make_device(&m, &st, &s, 7);
    m.fail_program_after = 0;
    CHECK(!settings_store_save(&st, &s, true));
    CHECK_EQ_INT(0, m.protect_depth);                       /* protection restored on failure */
    m.fail_program_after = -1;
    CHECK(settings_store_save(&st, &s, true));
}

static void test_profile_table_selection(void)
{
    struct settings_profile_table t;
    memset(&t, 0, sizeof t);
    bool present = true;
    CHECK_EQ_INT(0, settings_profiles_selected(&t, &present));
    CHECK(!present);
    t.entry[1].marker = SETTINGS_PROFILE_PRESENT;
    CHECK_EQ_INT(0, settings_profiles_selected(&t, &present));
    CHECK(present);
    t.entry[3].marker = SETTINGS_PROFILE_SELECTED;
    CHECK_EQ_INT(4, settings_profiles_selected(&t, &present));
    uint32_t p;
    uint32_t b;
    settings_store_profile_addresses(0, &p, &b);
    CHECK(p == 0 && b == 0x80000);
    settings_store_profile_addresses(1, &p, &b);
    CHECK(p == 0x102000 && b == 0x160000);
    settings_store_profile_addresses(5, &p, &b);
    CHECK(p == 0x108000 + 0x2000 && b == 0x168000);
    settings_store_profile_addresses(6, &p, &b);
    CHECK(p == 0 && b == 0x80000);
}

static void test_ddns_and_mac_helpers(void)
{
    struct settings s;
    memset(&s, 0, sizeof s);
    s.raw[0x2a7] = 0;
    settings_apply_ddns(&s);
    CHECK_EQ_STR("members.dyndns.org", (const char *)&s.raw[settings_off_ddns_server]);
    CHECK_EQ_STR("checkip.dyndns.org", (const char *)&s.raw[settings_off_ddns_check]);
    /* any other provider keeps the stored servers, host name and account */
    memset(&s, 0, sizeof s);
    s.raw[0x2a7] = 1;
    s.raw[settings_off_serial] = 0x39;
    s.raw[settings_off_serial + 1] = 0x30;
    settings_set_string(&s, SETTING_HOST_NAME_OWN, "me.example.net");
    settings_set_string(&s, SETTING_USERNAME, "user");
    memcpy(&s.raw[settings_off_ddns_server], "dyn.example.net", 16);
    struct settings before = s;
    settings_apply_ddns(&s);
    CHECK(memcmp(&before, &s, sizeof s) == 0);
    uint8_t mac[6];
    CHECK(settings_mac_from_serial(0x830, mac));
    CHECK(mac[0] == 0 && mac[1] == 0x1e && mac[2] == 0xfd);
    CHECK(settings_mac_from_serial(0x578, mac) && mac[1] == 0x50 && mac[2] == 0xc2 && mac[3] == 0x11);
    CHECK(!settings_mac_from_serial(0x100, mac));
}

/* A unit with no valid MAC gets a locally administered fallback address, never one from a vendor range. A valid MAC
 * survives the defaults. */
static void test_defaults_fallback_mac_is_locally_administered(void)
{
    static const uint8_t fallback[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x00};
    const struct settings_default_params p = {SETTINGS_UNIT_RADIO, 4, 8, false};
    struct settings s;
    memset(&s, 0, sizeof s);
    settings_set_defaults(&s, &p);
    CHECK(memcmp(&s.raw[settings_off_mac], fallback, 6) == 0);
    CHECK((s.raw[settings_off_mac] & 0x03u) == 0x02u);   /* locally administered, unicast */
    settings_seal(&s, true);
    CHECK((settings_identity_valid(&s) & SETTINGS_IDENTITY_MAC) != 0u);

    static const uint8_t factory[6] = {0x02, 0x00, 0x00, 0x00, 0x12, 0x34};
    memset(&s, 0, sizeof s);
    memcpy(&s.raw[settings_off_mac], factory, 6);
    settings_seal(&s, false);
    settings_set_defaults(&s, &p);
    CHECK(memcmp(&s.raw[settings_off_mac], factory, 6) == 0);
}

/* The Setup Manager rewrites serial, MAC, product id and device type, then asks for a save. The save path seals the image, so every
 * identity CRC must be refreshed, not only the block CRC. */
static void test_identity_edit_then_save_refreshes_item_crcs(void)
{
    struct settings s;
    memset(&s, 0, sizeof s);
    settings_seal(&s, true);
    CHECK(settings_identity_valid(&s) == (unsigned)(SETTINGS_IDENTITY_PRODUCT_ID | SETTINGS_IDENTITY_DEVICE_TYPE)); /* zero serial and MAC are never valid */
    s.raw[settings_off_serial] = 0x34;
    s.raw[settings_off_serial + 1] = 0x12;
    static const uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x12, 0x34};
    memcpy(&s.raw[settings_off_mac], mac, sizeof mac);
    s.raw[settings_off_product_id] = 0xea;
    s.raw[settings_off_product_id + 1] = 0x04;
    s.raw[settings_off_device_type] = 1;
    CHECK(settings_identity_valid(&s) == 0u);          /* stale CRCs: nothing is valid before the save */
    settings_seal(&s, false);
    CHECK(settings_identity_valid(&s) == (unsigned)SETTINGS_IDENTITY_ALL);
    CHECK(settings_block_crc_ok(&s));
    s.raw[settings_off_serial] ^= 1;                    /* a later edit without a save is detected again */
    CHECK((settings_identity_valid(&s) & SETTINGS_IDENTITY_SERIAL) == 0u);
}

int main(void)
{
    RUN(test_crc_and_layout);
    RUN(test_typed_access);
    RUN(test_find_and_visibility);
    RUN(test_validation);
    RUN(test_ddns_and_mac_helpers);
    RUN(test_profile_table_selection);
    RUN(test_round_trip);
    RUN(test_primary_corrupt_falls_back_to_backup);
    RUN(test_both_corrupt_writes_nothing);
    RUN(test_torn_save_is_recovered);
    RUN(test_profile_follows_the_default_identity);
    RUN(test_identity_recovery);
    RUN(test_identity_edit_then_save_refreshes_item_crcs);
    RUN(test_defaults_fallback_mac_is_locally_administered);
    RUN(test_blank_flash_boots_to_valid_defaults_state);
    RUN(test_blank_flash_prints_the_firmware_messages);
    RUN(test_flash_errors_are_reported);
    RUN(test_defaults_input_preamp_by_revision);
    RUN(test_device_type_strap_by_revision);
    RUN(test_defaults_vectors);
    RUN(test_migrate_vectors);
    RUN(test_store_vectors);
    return test_report("settings");
}
