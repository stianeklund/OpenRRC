/* SPDX-License-Identifier: GPL-3.0-or-later */
/* RRC-1258 settings image. */
#include "settings/settings.h"

#include <string.h>

#include "util/fw_atoi.h"
#include "util/crc.h"
#include "util/fmt.h"
#include "util/ipv4.h"

#define SETTINGS_FIELD_ROW(id, key, offset, size, kind, page, audience, variant, hw_gate, lo, hi, zero_ok) \
    {key, offset, size, kind, page, audience, variant, hw_gate, lo, hi, zero_ok},
static const struct settings_field field_table[SETTING_COUNT] = {SETTINGS_FIELDS(SETTINGS_FIELD_ROW)};
#undef SETTINGS_FIELD_ROW

static const char sip_marker[] = "x5atd";
static const char sip_realm[] = "microbit";

/* ---- little-endian helpers -------------------------------------------------------------- */

static uint32_t load_le(const uint8_t *p, size_t n)
{
    uint32_t v = 0;
    for (size_t i = n; i-- > 0;) {
        v = (v << 8) | p[i];
    }
    return v;
}

static void store_le(uint8_t *p, size_t n, uint32_t v)
{
    for (size_t i = 0; i < n; ++i) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

static void put_u8(struct settings *s, size_t off, uint32_t v) { store_le(&s->raw[off], 1, v); }
static void put_u16(struct settings *s, size_t off, uint32_t v) { store_le(&s->raw[off], 2, v); }
static uint32_t get_u16(const struct settings *s, size_t off) { return load_le(&s->raw[off], 2); }

static void put_text(struct settings *s, size_t off, const char *text, size_t field_len)
{
    memset(&s->raw[off], 0, field_len);
    size_t n = strlen(text);
    memcpy(&s->raw[off], text, n < field_len ? n : field_len);
}

static void put_ipv4(struct settings *s, size_t off, uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    s->raw[off] = a;
    s->raw[off + 1] = b;
    s->raw[off + 2] = c;
    s->raw[off + 3] = d;
}

/* ---- table access ----------------------------------------------------------------------- */

const struct settings_field *settings_field(enum settings_id id)
{
    return (unsigned)id < SETTING_COUNT ? &field_table[id] : NULL;
}

size_t settings_field_width(const struct settings_field *field)
{
    switch ((enum settings_kind)field->kind) {
    case SETTING_KIND_STRING:
    case SETTING_KIND_PASSWORD:
        return (size_t)field->size + 1u;
    case SETTING_KIND_IPV4:
    case SETTING_KIND_U32:
        return 4;
    case SETTING_KIND_U16:
        return 2;
    case SETTING_KIND_BYTE:
    case SETTING_KIND_HEXBYTE:
    case SETTING_KIND_ACTION:
        return 1;
    }
    return 0;
}

bool settings_find(const char *key, enum settings_audience audience, enum settings_id *id)
{
    bool found = false;
    for (unsigned i = 0; i < SETTING_COUNT; ++i) {
        if (strcmp(field_table[i].key, key) != 0) {
            continue;
        }
        if (!found || field_table[i].audience == (uint8_t)audience) {
            *id = (enum settings_id)i;
            found = true;
        }
        if (field_table[i].audience == (uint8_t)audience) {
            break;
        }
    }
    return found;
}

bool settings_visible(enum settings_id id, bool is_panel, uint8_t hw_rev)
{
    const struct settings_field *f = settings_field(id);
    if (f == NULL) {
        return false;
    }
    if (f->audience != SETTING_AUDIENCE_BOTH && f->audience != (is_panel ? SETTING_AUDIENCE_PANEL : SETTING_AUDIENCE_RADIO)) {
        return false;
    }
    return f->hw_gate >= 0 ? hw_rev >= (unsigned)f->hw_gate : hw_rev < (unsigned)-f->hw_gate;
}

/* ---- typed access ----------------------------------------------------------------------- */

uint32_t settings_get_number(const struct settings *s, enum settings_id id)
{
    const struct settings_field *f = settings_field(id);
    size_t w = settings_field_width(f);
    if (f->kind == SETTING_KIND_STRING || f->kind == SETTING_KIND_PASSWORD || f->kind == SETTING_KIND_IPV4) {
        return 0;
    }
    return load_le(&s->raw[f->offset], w);
}

void settings_set_number(struct settings *s, enum settings_id id, uint32_t value)
{
    const struct settings_field *f = settings_field(id);
    if (f->kind == SETTING_KIND_STRING || f->kind == SETTING_KIND_PASSWORD || f->kind == SETTING_KIND_IPV4) {
        return;
    }
    store_le(&s->raw[f->offset], settings_field_width(f), value);
}

const char *settings_get_string(const struct settings *s, enum settings_id id)
{
    const struct settings_field *f = settings_field(id);
    if (f->kind != SETTING_KIND_STRING && f->kind != SETTING_KIND_PASSWORD) {
        return "";
    }
    return (const char *)&s->raw[f->offset];
}

bool settings_set_string(struct settings *s, enum settings_id id, const char *text)
{
    const struct settings_field *f = settings_field(id);
    if (f->kind != SETTING_KIND_STRING && f->kind != SETTING_KIND_PASSWORD) {
        return false;
    }
    size_t n = strlen(text);
    put_text(s, f->offset, text, (size_t)f->size + 1u);
    s->raw[f->offset + f->size] = 0;
    return n <= f->size;
}

void settings_get_ipv4(const struct settings *s, enum settings_id id, uint8_t out[4])
{
    memcpy(out, &s->raw[settings_field(id)->offset], 4);
}

void settings_set_ipv4(struct settings *s, enum settings_id id, const uint8_t in[4])
{
    memcpy(&s->raw[settings_field(id)->offset], in, 4);
}

/* ---- text conversion -------------------------------------------------------------------- */

size_t settings_format(const struct settings *s, enum settings_id id, char *out, size_t len)
{
    if (len == 0) {
        return 0;
    }
    const struct settings_field *f = settings_field(id);
    const uint8_t *p = &s->raw[f->offset];
    char tmp[64];
    tmp[0] = 0;
    switch ((enum settings_kind)f->kind) {
    case SETTING_KIND_STRING:
    case SETTING_KIND_PASSWORD: {
        const char *end = memchr(p, '\0', f->size);
        size_t n = end != NULL ? (size_t)(end - (const char *)p) : f->size;
        size_t c = n < len - 1 ? n : len - 1;
        memcpy(out, p, c);
        out[c] = 0;
        return c;
    }
    case SETTING_KIND_IPV4:
        if (load_le(p, 4) != 0) {
            (void)fmt_snprintf(tmp, sizeof tmp, "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
        }
        break;
    case SETTING_KIND_BYTE:
        (void)fmt_snprintf(tmp, sizeof tmp, "%u", p[0]);
        break;
    case SETTING_KIND_U16:
        (void)fmt_snprintf(tmp, sizeof tmp, "%u", (unsigned)load_le(p, 2));
        break;
    case SETTING_KIND_HEXBYTE:
        (void)fmt_snprintf(tmp, sizeof tmp, "%02x", p[0]);
        break;
    case SETTING_KIND_U32:
        (void)fmt_snprintf(tmp, sizeof tmp, "%lu", (unsigned long)load_le(p, 4));
        break;
    case SETTING_KIND_ACTION:
        break;
    }
    size_t n = strlen(tmp);
    size_t c = n < len - 1 ? n : len - 1;
    memcpy(out, tmp, c);
    out[c] = 0;
    return c;
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static uint32_t parse_hex(const char *p)
{
    uint32_t v = 0;
    for (;; ++p) {
        char c = *p;
        if (c >= '0' && c <= '9') {
            v = v * 16u + (uint32_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            v = v * 16u + (uint32_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            v = v * 16u + (uint32_t)(c - 'A' + 10);
        } else {
            return v;
        }
    }
}

bool settings_parse(struct settings *s, enum settings_id id, const char *text, bool *changed)
{
    const struct settings_field *f = settings_field(id);
    uint8_t before[SETTINGS_IMAGE_SIZE - 1];
    size_t w = settings_field_width(f);
    memcpy(before, &s->raw[f->offset], w);
    bool ok = true;
    switch ((enum settings_kind)f->kind) {
    case SETTING_KIND_STRING:
    case SETTING_KIND_PASSWORD:
        (void)settings_set_string(s, id, text);
        break;
    case SETTING_KIND_IPV4: {
        uint8_t ip[4] = {0, 0, 0, 0};
        /* Like v2.95, any separator between the four numbers is accepted and nothing after the fourth is checked.
         * OpenRRC deliberately differs on odd values: a number above 255 is refused, where v2.95 took 32768..65535 and
         * multiples of 65536 and kept the low byte. The result is not checked: the groups read before a bad one are
         * stored and the rest stay zero. */
        (void)ipv4_parse_loose(text, ip);
        memcpy(&s->raw[f->offset], ip, 4);
        break;
    }
    case SETTING_KIND_BYTE:
        s->raw[f->offset] = (uint8_t)fw_atoi(text);
        break;
    case SETTING_KIND_U16: {
        int32_t v = fw_atoi(text);
        bool placeholder = (strcmp(f->key, "CMDPort") == 0 || strcmp(f->key, "AudioPort") == 0 ||
                            strcmp(f->key, "SIPPort") == 0) && (v & 0xffff) == 12999;
        if (placeholder) {
            ok = false;
        } else {
            store_le(&s->raw[f->offset], 2, (uint32_t)v);
        }
        break;
    }
    case SETTING_KIND_HEXBYTE:
        s->raw[f->offset] = (uint8_t)parse_hex(text);
        break;
    case SETTING_KIND_ACTION:
    case SETTING_KIND_U32:
        ok = false;
        break;
    }
    if (changed != NULL) {
        *changed = memcmp(before, &s->raw[f->offset], w) != 0;
    }
    return ok;
}

/* ---- validation ------------------------------------------------------------------------- */

enum settings_status settings_check_number(enum settings_id id, uint32_t value)
{
    const struct settings_field *f = settings_field(id);
    if (f == NULL) {
        return SETTINGS_ERR_KIND;
    }
    switch ((enum settings_kind)f->kind) {
    case SETTING_KIND_BYTE:
    case SETTING_KIND_HEXBYTE:
        if (value > 0xffu) {
            return SETTINGS_ERR_RANGE;
        }
        break;
    case SETTING_KIND_U16:
        if (value > 0xffffu) {
            return SETTINGS_ERR_RANGE;
        }
        break;
    case SETTING_KIND_U32:
        break;
    default:
        return SETTINGS_ERR_KIND;
    }
    if (f->hi != 0 && (value > f->hi || (value < f->lo && !(value == 0 && f->zero_ok)))) {
        return SETTINGS_ERR_RANGE;
    }
    return SETTINGS_OK;
}

static bool parse_decimal(const char *text, uint32_t *out)
{
    if (!is_digit(*text)) {
        return false;
    }
    uint64_t v = 0;
    for (; is_digit(*text); ++text) {
        v = v * 10u + (uint64_t)(*text - '0');
        if (v > 0xffffffffu) {
            return false;
        }
    }
    *out = (uint32_t)v;
    return *text == 0;
}

static bool parse_strict_ipv4(const char *text, uint8_t out[4])
{
    for (int i = 0; i < 4; ++i) {
        if (!is_digit(*text)) {
            return false;
        }
        unsigned v = 0;
        for (; is_digit(*text); ++text) {
            v = v * 10u + (unsigned)(*text - '0');
            if (v > 255u) {
                return false;
            }
        }
        out[i] = (uint8_t)v;
        if (i < 3) {
            if (*text != '.') {
                return false;
            }
            ++text;
        }
    }
    return *text == 0;
}

static bool parse_strict_hex(const char *text, uint32_t *out)
{
    uint32_t v = 0;
    size_t n = 0;
    for (; text[n] != 0; ++n) {
        const char c = text[n];
        const bool digit = is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!digit || n >= 2) {
            return false;
        }
        v = v * 16u + (uint32_t)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
    }
    *out = v;
    return n > 0;
}

/* A UUID (8-4-4-4-12 characters with hyphens, the form of a DuckDNS token) without its hyphens: 32 characters. */
static bool uuid_without_hyphens(const char *text, char out[33])
{
    size_t n = 0;

    if (strlen(text) != 36) {
        return false;
    }
    for (size_t i = 0; i < 36; ++i) {
        const bool hyphen = i == 8 || i == 13 || i == 18 || i == 23;
        if ((text[i] == '-') != hyphen) {
            return false;
        }
        if (!hyphen) {
            out[n++] = text[i];
        }
    }
    out[n] = '\0';
    return true;
}

enum settings_status settings_set_checked(struct settings *s, enum settings_id id, const char *text)
{
    const struct settings_field *f = settings_field(id);
    uint32_t value = 0;
    if (f == NULL) {
        return SETTINGS_ERR_KIND;
    }
    switch ((enum settings_kind)f->kind) {
    case SETTING_KIND_STRING:
    case SETTING_KIND_PASSWORD: {
        /* A DuckDNS token fits the 32-character DDNS password only without its hyphens; the DDNS client puts them back. */
        char token[33];
        if (id == SETTING_PASSWD && uuid_without_hyphens(text, token)) {
            text = token;
        }
        if (strlen(text) > f->size) {
            return SETTINGS_ERR_LENGTH;
        }
        (void)settings_set_string(s, id, text);
        return SETTINGS_OK;
    }
    case SETTING_KIND_IPV4: {
        uint8_t ip[4] = {0, 0, 0, 0};
        if (*text != 0 && !parse_strict_ipv4(text, ip)) {
            return SETTINGS_ERR_FORMAT;
        }
        settings_set_ipv4(s, id, ip);
        return SETTINGS_OK;
    }
    case SETTING_KIND_HEXBYTE:
        if (!parse_strict_hex(text, &value)) {
            return SETTINGS_ERR_FORMAT;
        }
        break;
    case SETTING_KIND_BYTE:
    case SETTING_KIND_U16:
    case SETTING_KIND_U32:
        if (!parse_decimal(text, &value)) {
            return SETTINGS_ERR_FORMAT;
        }
        break;
    case SETTING_KIND_ACTION:
        return SETTINGS_ERR_KIND;
    }
    const enum settings_status st = settings_check_number(id, value);
    if (st == SETTINGS_OK) {
        settings_set_number(s, id, value);
    }
    return st;
}

/* ---- checksums -------------------------------------------------------------------------- */

uint16_t settings_crc16(const uint8_t *data, size_t len) { return crc16_xmodem(data, len); }

uint32_t settings_crc32(const uint8_t *data, size_t len) { return crc32_raw(data, len); }

/* ---- identity --------------------------------------------------------------------------- */

struct identity_item {
    unsigned mask;
    uint16_t value_offset;
    uint8_t value_len;
    uint16_t crc_offset;
};

static const struct identity_item identity_items[] = {
    {SETTINGS_IDENTITY_SERIAL, settings_off_serial, 4, settings_off_serial_crc},
    {SETTINGS_IDENTITY_MAC, settings_off_mac, 6, settings_off_mac_crc},
    {SETTINGS_IDENTITY_PRODUCT_ID, settings_off_product_id, 4, settings_off_product_id_crc},
    {SETTINGS_IDENTITY_DEVICE_TYPE, settings_off_device_type, 1, settings_off_device_type_crc},
};

static bool all_zero(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != 0) {
            return false;
        }
    }
    return true;
}

static bool identity_crc_ok(const struct settings *s, const struct identity_item *it)
{
    return settings_crc16(&s->raw[it->value_offset], it->value_len) == get_u16(s, it->crc_offset);
}

unsigned settings_identity_valid(const struct settings *s)
{
    unsigned mask = 0;
    for (size_t i = 0; i < sizeof identity_items / sizeof identity_items[0]; ++i) {
        const struct identity_item *it = &identity_items[i];
        bool ok = identity_crc_ok(s, it);
        if ((it->mask == SETTINGS_IDENTITY_SERIAL || it->mask == SETTINGS_IDENTITY_MAC) &&
            all_zero(&s->raw[it->value_offset], it->value_len)) {
            ok = false;
        }
        if (ok) {
            mask |= it->mask;
        }
    }
    return mask;
}

void settings_identity_copy(struct settings *dst, const struct settings *src, unsigned mask)
{
    for (size_t i = 0; i < sizeof identity_items / sizeof identity_items[0]; ++i) {
        const struct identity_item *it = &identity_items[i];
        if ((mask & it->mask) != 0) {
            memcpy(&dst->raw[it->value_offset], &src->raw[it->value_offset], it->value_len);
        }
    }
}

void settings_clear(struct settings *s, uint8_t fill)
{
    struct settings keep = *s;
    memset(s->raw, fill, sizeof s->raw);
    for (size_t i = 0; i < sizeof identity_items / sizeof identity_items[0]; ++i) {
        const struct identity_item *it = &identity_items[i];
        if (!identity_crc_ok(&keep, it)) {
            continue;
        }
        /* v2.95 quirks: a MAC is kept when either of its first two bytes is non-zero;
         * the device type is kept whatever its value, serial and product id only when non-zero. */
        bool keep_it;
        if (it->mask == SETTINGS_IDENTITY_MAC) {
            keep_it = keep.raw[it->value_offset] != 0 || keep.raw[it->value_offset + 1] != 0;
        } else if (it->mask == SETTINGS_IDENTITY_DEVICE_TYPE) {
            keep_it = true;
        } else {
            keep_it = !all_zero(&keep.raw[it->value_offset], it->value_len);
        }
        if (keep_it) {
            memcpy(&s->raw[it->value_offset], &keep.raw[it->value_offset], it->value_len);
            memcpy(&s->raw[it->crc_offset], &keep.raw[it->crc_offset], 2);
        }
    }
}

bool settings_mac_from_serial(uint32_t serial, uint8_t mac[6])
{
    if (serial >= 0x830u) {
        uint32_t v = serial + 0x176a0u;
        const uint8_t m[6] = {0x00, 0x1e, 0xfd, (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
        memcpy(mac, m, 6);
        return true;
    }
    if (serial >= 0x578u) {
        uint32_t v = serial + 0x87d0u;
        const uint8_t m[6] = {0x00, 0x50, 0xc2, 0x11, (uint8_t)(v >> 8), (uint8_t)v};
        memcpy(mac, m, 6);
        return true;
    }
    return false;
}

void settings_seal(struct settings *s, bool write_header)
{
    if (write_header) {
        s->raw[0] = 0;
        s->raw[1] = 0;
        s->raw[2] = SETTINGS_VERSION_MAJOR;
        s->raw[3] = SETTINGS_VERSION_MINOR;
    }
    for (size_t i = 0; i < sizeof identity_items / sizeof identity_items[0]; ++i) {
        const struct identity_item *it = &identity_items[i];
        put_u16(s, it->crc_offset, settings_crc16(&s->raw[it->value_offset], it->value_len));
    }
    put_u16(s, SETTINGS_CRC_OFFSET, settings_crc16(s->raw, SETTINGS_CRC_OFFSET));
}

bool settings_block_crc_ok(const struct settings *s)
{
    return settings_crc16(s->raw, SETTINGS_CRC_OFFSET) == get_u16(s, SETTINGS_CRC_OFFSET);
}

/* ---- defaults --------------------------------------------------------------------------- */

static uint16_t default_baud(uint8_t mode)
{
    switch (mode) {
    case 2:
    case 9:
        return 19200;
    case 5:
    case 8:
        return 57600;
    case 10:
    case 14:
        return 38400;
    case 15:
        return 64000;
    default:
        return 9600;
    }
}

void settings_set_defaults(struct settings *s, const struct settings_default_params *p)
{
    const bool panel = p->unit == SETTINGS_UNIT_PANEL;
    const uint8_t mode = p->program_mode;
    const bool mode11 = mode == 11;
    const uint8_t usb_serial = s->raw[settings_off_usb_serial];

    settings_clear(s, 0);

    /* Network */
    put_ipv4(s, 0x00e, 192, 168, 0, panel ? 227 : 228);
    put_ipv4(s, 0x012, 255, 255, 255, 0);
    put_ipv4(s, 0x016, 192, 168, 0, 1);
    put_ipv4(s, 0x114, 192, 168, 0, 1);
    put_u8(s, 0x01a, 0);
    put_u8(s, 0x01b, 5);

    /* Identity items that failed their check (the valid ones survived settings_clear) */
    unsigned valid = settings_identity_valid(s);
    if ((valid & SETTINGS_IDENTITY_SERIAL) == 0) {
        store_le(&s->raw[settings_off_serial], 4, 1);
    }
    if ((valid & SETTINGS_IDENTITY_MAC) == 0) {
        /* Locally administered unicast address (bit 1 of the first octet set): a unit with no factory MAC must not
         * take an address from a vendor's range, where it could collide with a real unit. */
        static const uint8_t default_mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x00};
        memcpy(&s->raw[settings_off_mac], default_mac, 6);
    }
    if ((valid & SETTINGS_IDENTITY_PRODUCT_ID) == 0) {
        memset(&s->raw[settings_off_product_id], 0, 4);
    }

    /* Ports, audio transport */
    put_u16(s, 0x147, 13002);
    put_u16(s, 0x149, 13001);
    put_u16(s, 0x14b, 13000);
    put_u16(s, 0x14d, 80);
    put_u16(s, 0x14f, 23);
    put_u8(s, 0x151, 4);
    put_u8(s, 0x152, 3);
    put_u8(s, 0x153, 20);
    put_u8(s, 0x13c, 2);
    put_u8(s, 0x4c6, 30);
    put_u16(s, 0x4c4, 13010);

    /* Unit type, program mode, codec input gain */
    put_u8(s, settings_off_device_type, panel ? 1 : 0);
    if (panel) {
        put_text(s, 0x0b8, "192.168.0.228", 0x21);
        put_u8(s, 0x13b, mode != 14 ? 18 : 14);
    } else {
        put_u8(s, 0x13b, 0);
    }
    put_u8(s, 0x142, mode);
    if (mode11) {
        put_u8(s, 0x13b, 14);
        put_u8(s, 0x1fc, 1);
    }
    put_u16(s, 0x282, 0xff);

    /* Serial ports: one baud rate for COM0, COM1 and COM2 chosen by program mode */
    const uint16_t baud = default_baud(mode);
    put_u16(s, 0x13d, baud);
    put_u16(s, 0x21f, baud);
    put_u16(s, 0x274, baud);
    put_u8(s, 0x13f, 8);
    put_u8(s, 0x221, 8);
    put_u8(s, 0x276, 8);
    put_u8(s, 0x140, 1);
    put_u8(s, 0x222, 1);
    put_u8(s, 0x277, 1);
    put_u8(s, 0x4c7, 10);

    /* SIP constants and realm, keyer */
    put_text(s, settings_off_sip_marker, sip_marker, 6);
    put_text(s, settings_off_sip_realm, sip_realm, 9);
    const bool keyer_on = panel && !mode11;
    put_u8(s, 0x246, keyer_on ? 1 : 0);
    put_u8(s, 0x248, 1);
    put_u8(s, 0x24a, 30);
    put_u16(s, 0x24b, 800);
    put_u8(s, 0x24d, 20);
    put_u16(s, 0x250, 50);
    put_u8(s, 0x2ac, 10);
    put_u8(s, 0x2ad, 40);

    /* I/O, ping watchdog, misc */
    put_u8(s, 0x287, panel ? 3 : 0);
    put_u8(s, 0x289, (!mode11 && !panel) ? 1 : 0);
    put_u8(s, 0x292, 3);
    put_u16(s, 0x299, 300);
    put_u16(s, 0x29b, 300);
    put_u8(s, 0x29d, 3);
    put_u8(s, 0x28f, p->hw_rev >= 5 ? 1 : 0);
    put_u8(s, 0x290, mode11 ? 1 : 0);
    put_u8(s, 0x29f, 2);
    if (panel && p->mini_variant) {
        put_u8(s, 0x246, 1);
        put_u8(s, 0x2a1, 1);
        put_u8(s, 0x29e, 1);
    }
    s->raw[settings_off_usb_serial] = usb_serial;
}

void settings_apply_mini_variant(struct settings *s)
{
    put_u16(s, 0x13d, 38400);
    put_u8(s, 0x142, 14);
    put_u8(s, 0x13f, 8);
    put_u8(s, 0x290, 0);
    put_u8(s, 0x140, 1);
    put_u8(s, 0x141, 0);
    put_u8(s, 0x29f, 2);
    put_u8(s, 0x2a0, 0);
    put_u8(s, 0x4c8, 0);
    put_u8(s, 0x287, 0);
    put_u8(s, 0x288, 0);
    put_u8(s, 0x289, 0);
    put_u8(s, 0x28f, 1);
}

/* ---- dynamic DNS ------------------------------------------------------------------------ */

static void put_cstr(struct settings *s, size_t off, const char *text)
{
    memcpy(&s->raw[off], text, strlen(text) + 1);
}

void settings_apply_ddns(struct settings *s)
{
    /* Provider 0 fills in the dyndns.org servers. Any other value keeps the server, host name and account exactly as
     * stored (deviation: v2.95 fills in its own DDNS service and account for provider 1). */
    if (s->raw[0x2a7] == 0) {
        put_cstr(s, settings_off_ddns_server, "members.dyndns.org");
        put_cstr(s, settings_off_ddns_check, "checkip.dyndns.org");
    }
}

static size_t ddns_name_offset(enum settings_ddns_name which)
{
    return which == SETTINGS_DDNS_CHECK ? settings_off_ddns_check : settings_off_ddns_server;
}

void settings_get_ddns_name(const struct settings *s, enum settings_ddns_name which, char out[SETTINGS_DDNS_NAME_MAX + 1])
{
    const uint8_t *p = &s->raw[ddns_name_offset(which)];
    size_t n = 0;

    while (n < SETTINGS_DDNS_NAME_MAX && p[n] != 0) {
        out[n] = (char)p[n];
        ++n;
    }
    out[n] = '\0';
}

enum settings_status settings_set_ddns_name(struct settings *s, enum settings_ddns_name which, const char *text)
{
    const size_t n = strlen(text);

    if (n > SETTINGS_DDNS_NAME_MAX)
        return SETTINGS_ERR_LENGTH;
    for (size_t i = 0; i < n; ++i) {
        if (text[i] <= ' ' || text[i] > '~')
            return SETTINGS_ERR_FORMAT;
    }
    memset(&s->raw[ddns_name_offset(which)], 0, SETTINGS_DDNS_NAME_MAX + 1);
    memcpy(&s->raw[ddns_name_offset(which)], text, n);
    return SETTINGS_OK;
}

/* ---- fields that are not in the setup table --------------------------------------------------------------------- */

bool settings_is_control_panel(const struct settings *s) { return s->raw[settings_off_device_type] != 0; }

enum settings_device_role settings_device_role(const struct settings *s)
{
    return settings_is_control_panel(s) ? SETTINGS_DEVICE_ROLE_CONTROL : SETTINGS_DEVICE_ROLE_RADIO;
}

uint32_t settings_get_serial(const struct settings *s) { return load_le(&s->raw[settings_off_serial], 4); }

uint32_t settings_get_product_id(const struct settings *s) { return load_le(&s->raw[settings_off_product_id], 4); }

const uint8_t *settings_mac(const struct settings *s) { return &s->raw[settings_off_mac]; }

bool settings_usb_serial_fixed(const struct settings *s) { return s->raw[settings_off_usb_serial] != 0; }

void settings_set_usb_serial_fixed(struct settings *s, bool fixed) { s->raw[settings_off_usb_serial] = fixed ? 1 : 0; }

const char *settings_sip_user(const struct settings *s) { return (const char *)&s->raw[settings_off_sip_user]; }

const char *settings_sip_digest_secret(const struct settings *s) { return (const char *)&s->raw[settings_off_sip_marker]; }

const char *settings_sip_realm(const struct settings *s) { return (const char *)&s->raw[settings_off_sip_realm]; }

const char *settings_sip_caller_user(const struct settings *s) { return (const char *)&s->raw[settings_off_sip_caller_user]; }

void settings_clear_sip_boot_names(struct settings *s)
{
    s->raw[settings_off_sip_own_host] = 0;
    s->raw[settings_off_sip_caller_user] = 0;
}

static void get_host(const struct settings *s, size_t off, char out[SETTINGS_HOST_MAX + 1])
{
    memcpy(out, &s->raw[off], SETTINGS_HOST_MAX);
    out[SETTINGS_HOST_MAX] = '\0';
}

void settings_get_extern_host(const struct settings *s, char out[SETTINGS_HOST_MAX + 1])
{
    get_host(s, settings_off_extern_host, out);
}

void settings_get_stun_server(const struct settings *s, char out[SETTINGS_HOST_MAX + 1])
{
    get_host(s, settings_off_stun_server, out);
}

bool settings_set_extern_host(struct settings *s, const char *host)
{
    const size_t n = strlen(host);

    if (n > SETTINGS_HOST_MAX)
        return false;
    memcpy(&s->raw[settings_off_extern_host], host, n + 1);
    return true;
}

void settings_store_extern_host_truncated(struct settings *s, const char *host)
{
    char *dst = (char *)&s->raw[settings_off_extern_host];

    strncpy(dst, host, SETTINGS_HOST_MAX);
    dst[SETTINGS_HOST_MAX] = '\0';
}

bool settings_stun_server_configured(const struct settings *s) { return s->raw[settings_off_stun_server] != 0; }

void settings_clear_stun_server(struct settings *s) { s->raw[settings_off_stun_server] = 0; }

const uint8_t *settings_sntp_server(const struct settings *s) { return &s->raw[settings_off_sntp_server]; }

int8_t settings_sntp_zone_hours(const struct settings *s) { return (int8_t)s->raw[settings_off_sntp_zone]; }

uint8_t settings_default_spk_volume(const struct settings *s) { return s->raw[settings_off_default_spk_volume]; }

uint8_t settings_default_mic_volume(const struct settings *s) { return s->raw[settings_off_default_mic_volume]; }

uint8_t settings_get_use_cw_pot(const struct settings *s) { return s->raw[settings_off_common_flag2]; }

void settings_set_use_cw_pot(struct settings *s, uint8_t value) { s->raw[settings_off_common_flag2] = value; }

bool settings_report_when_inactive(const struct settings *s) { return s->raw[settings_off_report_when_inactive] != 0; }

void settings_set_report_when_inactive(struct settings *s, bool on) { s->raw[settings_off_report_when_inactive] = on ? 1 : 0; }
