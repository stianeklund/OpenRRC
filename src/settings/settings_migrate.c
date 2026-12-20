/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings image migration and normalisation after load.
 *
 * A stored image carries the firmware version that wrote it in bytes 2 (major) and 3 (minor). Fields
 * that were added in later versions are put back to their defaults when the image is older than the
 * field ("version ladder"); then a tail of clamps, forced constants and derived values runs for
 * every image. The version byte itself is left alone: only a save (settings_seal) rewrites it.
 *
 * Offsets are used directly because most of the touched bytes are either outside the setup table
 * or only part of a table entry. */
#include <string.h>

#include "settings/settings.h"

enum {
    NEVER = -1,             /* the field group does not exist in this version family's ladder */
    ALWAYS = 255,           /* every image of this version family is older than the group */
    MAJOR_LEGACY = 1,
    MAJOR_CURRENT = 2,
    MAJOR_UNSET_ERASED = 0xff,
    SAVE_UNTIL_MINOR = 80   /* current-family images up to this minor are rewritten after migration */
};

enum {
    OFF_DAC_GAIN_LEGACY = 0x13a,
    OFF_WIFI = 0x2af,
    WIFI_LEN = 0x210,
    DAC_GAIN_LIMIT = 0x106
};

static const uint8_t sip_marker[6] = {'x', '5', 'a', 't', 'd', 0};
static const uint8_t sip_user[5] = {'1', '2', '5', '8', 0};
static const uint8_t sip_realm[9] = {'m', 'i', 'c', 'r', 'o', 'b', 'i', 't', 0};

struct image_age {
    bool blank;   /* major 0 or 0xff: the block was never written, every group is stale */
    uint8_t major;
    uint8_t minor;
};

static bool stale(const struct image_age *a, int legacy_max_minor, int current_max_minor)
{
    if (a->blank) {
        return true;
    }
    if (a->major == MAJOR_LEGACY) {
        return a->minor <= legacy_max_minor;
    }
    if (a->major == MAJOR_CURRENT) {
        return a->minor <= current_max_minor;
    }
    return false;
}

static void put(struct settings *s, size_t off, unsigned v) { s->raw[off] = (uint8_t)v; }
static void put16(struct settings *s, size_t off, unsigned v)
{
    s->raw[off] = (uint8_t)v;
    s->raw[off + 1] = (uint8_t)(v >> 8);
}
static void zero(struct settings *s, size_t off, size_t len) { memset(&s->raw[off], 0, len); }
static unsigned get16(const struct settings *s, size_t off) { return (unsigned)s->raw[off] | ((unsigned)s->raw[off + 1] << 8); }
static bool panel_unit(const struct settings *s) { return s->raw[settings_off_device_type] != 0; }

/* ---- version ladder -------------------------------------------------------------------------- */

static void ladder_transport(struct settings *s, const struct image_age *a)
{
    if (stale(a, 16, NEVER)) {
        static const uint8_t ports[10] = {0xca, 0x32, 0xc9, 0x32, 0xc8, 0x32, 0x50, 0, 0x17, 0};
        memcpy(&s->raw[0x147], ports, sizeof ports);   /* cmd 13002, audio 13001, sip 13000, web 80, telnet 23 */
    }
    if (stale(a, 22, NEVER)) {
        put(s, 0x151, 4);
        put(s, 0x152, 3);
    }
    if (stale(a, 31, NEVER)) {
        put(s, 0x153, 40);
    }
    if (stale(a, 32, NEVER)) {
        zero(s, 0x154, 2);
        put(s, 0x13c, s->raw[0x13c] >= 3 ? 2 : 0);   /* narrows "Audio quality" to 0 or 2 */
        put(s, 0x198, 0);
        put(s, 0x1b9, 0);
        put(s, 0x1da, 0);
    }
    if (stale(a, 33, NEVER)) {
        zero(s, 0x1fc, 2);
    }
    if (stale(a, 34, NEVER)) {
        static const uint8_t line[6] = {0, 0, 0x96, 8, 1, 0};   /* COM1: mode 0, 38400 baud, 8 data, 1 stop, no parity */
        memcpy(&s->raw[0x21e], line, sizeof line);
    }
    if (stale(a, 39, NEVER)) {
        put(s, 0x224, 0);
        put(s, 0x235, 0);
    }
}

static void ladder_keyer(struct settings *s, const struct image_age *a)
{
    if (stale(a, 42, NEVER)) {
        memcpy(&s->raw[settings_off_sip_marker], sip_marker, sizeof sip_marker);
        put(s, 0x248, 1);
        put(s, 0x24a, 30);
        put(s, 0x24b, 0x20);
        put(s, 0x24c, 3);
        put(s, 0x24d, 20);
        put(s, 0x250, 50);
        put(s, 0x246, 0);
        put(s, 0x247, 0);
        put(s, 0x249, 0);
        zero(s, 0x24e, 2);
        put(s, 0x251, 0);
    }
}

/* The constants every unit carries; the marker is also repaired alone when it differs. */
static void force_sip_constants(struct settings *s)
{
    if (memcmp(&s->raw[settings_off_sip_marker], sip_marker, 5) != 0) {
        memcpy(&s->raw[settings_off_sip_marker], sip_marker, sizeof sip_marker);
    }
    memcpy(&s->raw[settings_off_sip_user], sip_user, sizeof sip_user);
}

static void ladder_serial_and_identity(struct settings *s, const struct image_age *a)
{
    if (stale(a, 45, NEVER)) {
        put(s, 0x273, 0);
    }
    if (stale(a, 46, NEVER)) {
        zero(s, settings_off_product_id, 4);
    }
}

static void ladder_audio_and_io(struct settings *s, const struct image_age *a, bool panel)
{
    if (stale(a, ALWAYS, 3)) {
        zero(s, 0x27f, 3);
        put(s, 0x282, a->blank ? 0xff : s->raw[OFF_DAC_GAIN_LEGACY]);
        put(s, 0x283, 0);
    }
    if (stale(a, ALWAYS, 7)) {
        zero(s, 0x284, 3);
        zero(s, 0x287, 8);
        if (panel && !a->blank) {
            put(s, 0x287, 3);
        }
    }
    if (stale(a, ALWAYS, 8)) {
        put(s, 0x28f, 0);
    }
    if (stale(a, ALWAYS, 9)) {
        put(s, 0x290, 0);
    }
    if (stale(a, ALWAYS, 15)) {
        put(s, 0x291, 0);
    }
    if (stale(a, ALWAYS, 19)) {
        put(s, 0x292, 3);
    }
    if (stale(a, ALWAYS, 21)) {
        put(s, 0x293, 0);
    }
    if (stale(a, ALWAYS, 25)) {
        zero(s, 0x294, 5);
        put16(s, 0x299, 300);
        put16(s, 0x29b, 300);
        put(s, 0x29d, 3);
    }
    if (stale(a, ALWAYS, 34)) {
        put(s, 0x29e, 0);
    }
    if (stale(a, ALWAYS, 38)) {
        put(s, 0x29f, 2);
    }
    if (stale(a, ALWAYS, 40)) {
        zero(s, 0x2a0, 2);
    }
    if (stale(a, ALWAYS, 44)) {
        if (s->raw[0x28d] == 4) {
            put(s, 0x28d, 0);
        }
        if (s->raw[0x28e] == 4) {
            put(s, 0x28e, 0);
        }
        zero(s, 0x2a2, 3);
    }
}

static void ladder_keyer_pot_and_wifi(struct settings *s, const struct image_age *a)
{
    if (stale(a, ALWAYS, 45)) {
        put(s, 0x2a5, 0);
    }
    if (stale(a, ALWAYS, 46)) {
        zero(s, 0x2a6, 2);
    }
    if (stale(a, ALWAYS, 49)) {
        zero(s, 0x2a8, 2);
    }
    if (stale(a, ALWAYS, 51)) {
        zero(s, 0x2aa, 2);
        put(s, 0x2ac, 10);
        put(s, 0x2ad, 40);
    }
    if (stale(a, ALWAYS, 56)) {
        zero(s, OFF_WIFI, WIFI_LEN);
    }
}

static void ladder_extensions(struct settings *s, const struct image_age *a)
{
    if (stale(a, ALWAYS, 63)) {
        put(s, 0x4bf, 0);
    }
    if (stale(a, ALWAYS, 64)) {
        put(s, 0x4c2, 0);
    }
    if (stale(a, ALWAYS, 65)) {
        put(s, 0x4c3, 0);
        put16(s, 0x4c4, 13010);
    }
    if (stale(a, ALWAYS, 70)) {
        put(s, 0x4c6, 30);
        put(s, 0x4c7, 10);
    }
    if (stale(a, ALWAYS, 71)) {
        put(s, 0x4c8, 0);
    }
    if (stale(a, ALWAYS, 78)) {
        zero(s, 0x4ca, 1);
        zero(s, 0x4db, 1);
    }
    if (stale(a, ALWAYS, 80)) {
        zero(s, 0x4ec, 2);
    }
    if (stale(a, ALWAYS, 92)) {
        put(s, settings_off_usb_serial, 0);
    }
}

/* ---- tail: runs for every image -------------------------------------------------------------- */

static void follow_serial_for_mac(struct settings *s)
{
    if (s->raw[0x01a] != 0) {
        return;
    }
    uint32_t serial = (uint32_t)s->raw[settings_off_serial] | ((uint32_t)s->raw[settings_off_serial + 1] << 8) |
                      ((uint32_t)s->raw[settings_off_serial + 2] << 16) | ((uint32_t)s->raw[settings_off_serial + 3] << 24);
    uint8_t mac[6];
    if (settings_mac_from_serial(serial, mac)) {
        memcpy(&s->raw[settings_off_mac], mac, sizeof mac);
    }
}

static void copy_com0_line_to_com2(struct settings *s)
{
    memcpy(&s->raw[0x274], &s->raw[0x13d], 2);   /* baud */
    put(s, 0x276, s->raw[0x13f]);
    put(s, 0x277, s->raw[0x140]);
    put(s, 0x278, s->raw[0x141]);
}

/* COM2 mode 9 means "mirror the COM0 line settings"; which program modes allow it, and which force
 * it, is decided here. Mode 6/7 on COM2 is cleared except for the K3 mini. */
static void tail_com2_and_modes(struct settings *s, const struct settings_migrate_params *p)
{
    const bool panel = panel_unit(s);
    const bool mini = panel && p->mini_variant;
    const uint32_t licence = (uint32_t)s->raw[settings_off_product_id];
    uint8_t mode = s->raw[0x142];

    if (mode == 6 && (licence & 1u) == 0) {
        mode = 0;
        put(s, 0x142, 0);
    }
    if ((licence & 4u) == 0) {
        put(s, 0x291, 0);
    }

    if (mode == 10) {
        put(s, 0x290, 0);
        put(s, 0x273, 9);
        copy_com0_line_to_com2(s);
    } else {
        if (mode == 14) {
            put(s, 0x290, 0);
            if (!mini) {
                put(s, 0x273, 9);
            }
            if (!panel) {
                put(s, 0x287, 3);
            }
        }
        if (mode == 15) {
            put(s, 0x13f, 8);
            put(s, 0x140, 1);
            put(s, 0x141, 0);
        }
        const uint8_t com2 = s->raw[0x273];
        const bool never_mirrors = mode == 2 || mode == 5 || mode == 6 || mode == 7 || mode == 8 || mode == 9 || mode == 12;
        if (com2 == 9) {
            if (never_mirrors) {
                put(s, 0x273, 0);
            } else {
                copy_com0_line_to_com2(s);
            }
        } else if ((com2 == 6 || com2 == 7) && !(mini && mode == 14)) {
            put(s, 0x273, 0);
        }
    }
    if (mode != 0 && mode != 1 && mode != 3 && mode != 4 && mode != 11) {
        put(s, 0x2a0, 0);   /* COM0 over USB exists only for program modes 0, 1, 3, 4 and 11 */
    }
}

static void tail_ranges(struct settings *s)
{
    if (get16(s, 0x282) > DAC_GAIN_LIMIT) {
        put16(s, 0x282, DAC_GAIN_LIMIT);
    }
    if (s->raw[0x13b] >= 0x40) {
        put(s, 0x13b, 0x3f);
    }
    if (s->raw[0x248] >= 4) {
        put(s, 0x248, 1);
    }
    if (panel_unit(s)) {
        zero(s, 0x285, 2);
        if (s->raw[0x287] != 3 && s->raw[0x287] != 1) {
            put(s, 0x287, 3);
        }
        zero(s, 0x28a, 3);
        put(s, 0x294, 0);
    } else {
        if (s->raw[0x287] != 4) {
            put(s, 0x28a, 0);
        }
        zero(s, 0x284, 3);
        if (s->raw[0x288] != 4) {
            put(s, 0x28b, 0);
        }
        if (s->raw[0x289] != 4) {
            put(s, 0x28c, 0);
        }
        if (s->raw[0x294] == 2 && get16(s, 0x29b) < 300) {
            put16(s, 0x29b, 300);
        }
        if (s->raw[0x29d] == 0) {
            put(s, 0x29d, 1);
        }
    }
    if (s->raw[0x29f] <= 1) {
        put(s, 0x29f, 2);
    }
    unsigned pot_min = s->raw[0x2ac];
    unsigned pot_max = s->raw[0x2ad];
    if (pot_min <= 4) {
        pot_min = 5;
    }
    if (pot_max >= 100) {
        pot_max = 99;
    }
    if (pot_min >= pot_max) {
        pot_min = 10;
        pot_max = 40;
    }
    put(s, 0x2ac, pot_min);
    put(s, 0x2ad, pot_max);
    if (s->raw[0x151] <= s->raw[0x152]) {
        put(s, 0x152, s->raw[0x151] - 1u);   /* receive delay stays below the jitter buffer size */
    }
}

bool settings_migrate(struct settings *s, const struct settings_migrate_params *p)
{
    const struct image_age age = {s->raw[2] == 0 || s->raw[2] == MAJOR_UNSET_ERASED, s->raw[2], s->raw[3]};
    const bool panel = panel_unit(s);

    follow_serial_for_mac(s);
    if (p->hw_rev >= 4) {
        put(s, 0x247, 0);
    } else {
        put(s, 0x273, 0);
    }

    ladder_transport(s, &age);
    ladder_keyer(s, &age);
    force_sip_constants(s);
    ladder_serial_and_identity(s, &age);
    ladder_audio_and_io(s, &age, panel);
    ladder_keyer_pot_and_wifi(s, &age);
    ladder_extensions(s, &age);
    if (stale(&age, ALWAYS, SAVE_UNTIL_MINOR) && p->common_checkpoint != NULL) {
        p->common_checkpoint(p->checkpoint_ctx, s);
    }
    /* Dual receive (0x291) is cleared for old images, on hardware before revision 6 and on panels. */
    if (p->hw_rev <= 5 || panel) {
        put(s, 0x291, 0);
    }

    if (s->raw[0x4c3] >= 2) {
        put(s, 0x4c3, 0);
    }
    tail_com2_and_modes(s, p);
    tail_ranges(s);
    settings_apply_ddns(s);
    memcpy(&s->raw[settings_off_sip_realm], sip_realm, sizeof sip_realm);

    return age.blank || age.major == MAJOR_LEGACY || (age.major == MAJOR_CURRENT && age.minor <= SAVE_UNTIL_MINOR);
}
