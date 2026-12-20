/* SPDX-License-Identifier: GPL-3.0-or-later */
/* RRC-1258 settings image: typed access, text conversion, defaults, checksums.
 *
 * The settings live in one flat little-endian byte image of SETTINGS_IMAGE_SIZE bytes. The setup
 * table (settings_table.h) names the user-visible fields; the remaining bytes (header,
 * identity, SIP constants, DDNS names, flags) are reached through the settings_off_* constants.
 * No globals: every function takes the image explicitly. Persistence is in settings_store.h. */
#ifndef RRC_SETTINGS_H
#define RRC_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    SETTINGS_IMAGE_SIZE = 0x4f1,   /* bytes written to flash: 0x4ef of data + CRC-16 */
    SETTINGS_CRC_OFFSET = 0x4ef,
    SETTINGS_VERSION_MAJOR = 2,
    SETTINGS_VERSION_MINOR = 0x5f  /* "2.95" */
};

/* Offsets of bytes that are not in the setup table. */
enum settings_offset {
    settings_off_header = 0x000,        /* 00 00 major minor */
    settings_off_serial = 0x004,        /* u32, CRC-16 at settings_off_serial_crc */
    settings_off_mac = 0x008,           /* 6 bytes, CRC-16 at settings_off_mac_crc */
    settings_off_device_type = 0x0f2,   /* the "Control panel" byte, CRC-16 at settings_off_device_type_crc */
    settings_off_dhcp = 0x01a,
    settings_off_default_spk_volume = 0x01c,   /* speaker level applied when the audio mode is first set to IDLE */
    settings_off_default_mic_volume = 0x01d,   /* microphone level applied on every entry into IDLE */
    settings_off_serial_crc = 0x143,
    settings_off_mac_crc = 0x145,
    settings_off_sntp_server = 0x01e,   /* 4 bytes, wire order ("SNTP server") */
    settings_off_sntp_zone = 0x022,     /* signed byte, hours from UTC */
    settings_off_sip_caller_user = 0x023,   /* From/Contact user of the SIP identity, 33 bytes (cleared at boot) */
    settings_off_sip_marker = 0x044,    /* "x5atd" (5 + NUL; the NUL is the first byte of the Sip password) */
    settings_off_sip_user = 0x055,      /* "1258" */
    settings_off_sip_own_host = 0x097,  /* 33 bytes (cleared at boot) */
    settings_off_extern_host = 0x0f3,   /* "Extern IP/Host": 32 chars + NUL, written by the SIP STUN test */
    settings_off_stun_server = 0x119,   /* "Stun server (IP/Host)": 32 chars + NUL, the first byte is cleared at boot */
    settings_off_sip_realm = 0x252,     /* 32 chars + NUL */
    settings_off_report_when_inactive = 0x293,   /* COM1 function 0 still reports CTS (the "FT-8x7 TEST" byte; the test preset sets it to 1) */
    settings_off_ddns_server = 0x156,   /* 32 chars + NUL */
    settings_off_ddns_check = 0x177,    /* 32 chars + NUL */
    settings_off_product_id = 0x279,    /* u32, CRC-16 at settings_off_product_id_crc */
    settings_off_product_id_crc = 0x27d,
    settings_off_device_type_crc = 0x4c0,
    settings_off_usb_serial = 0x4c9,
    settings_off_common_enable = 0x4ed, /* "use common network settings" */
    settings_off_common_flag2 = 0x4ee
};

struct settings {
    uint8_t raw[SETTINGS_IMAGE_SIZE];
};

enum settings_kind {
    SETTING_KIND_STRING = 0,   /* size = max characters, stored size + 1 bytes (NUL padded) */
    SETTING_KIND_IPV4 = 1,     /* 4 bytes, all zero is shown as an empty string */
    SETTING_KIND_BYTE = 2,     /* 1 byte, size = max digits */
    SETTING_KIND_U16 = 3,      /* 2 bytes little endian, size = max digits */
    SETTING_KIND_HEXBYTE = 4,  /* 1 byte shown as two hex digits */
    SETTING_KIND_ACTION = 5,   /* 1 byte state of a button-like row */
    SETTING_KIND_PASSWORD = 7, /* like STRING, shown masked */
    SETTING_KIND_U32 = 8
};

enum settings_audience {
    SETTING_AUDIENCE_RADIO = 0,  /* only on a unit with Control panel = 0 */
    SETTING_AUDIENCE_PANEL = 1,  /* only on a unit with Control panel = 1 */
    SETTING_AUDIENCE_BOTH = 2
};

#include "settings_table.h"

struct settings_field {
    const char *key;       /* form / import-export name */
    uint16_t offset;       /* byte offset in the image */
    uint8_t size;          /* max characters / digits (see kind) */
    uint8_t kind;          /* enum settings_kind */
    uint8_t page;          /* setup page 0..8 */
    uint8_t audience;      /* enum settings_audience */
    uint8_t variant_gated; /* read-only on the "K3/0 Mini" variant */
    int8_t hw_gate;        /* >= 0: shown when hw revision >= v; < 0: shown when revision < -v */
    uint16_t lo;           /* documented range; hi == 0 means none (only the console editor enforces them) */
    uint16_t hi;
    uint8_t zero_ok;       /* 0 is also valid although lo > 0 */
};

#define SETTINGS_ID_ENUM(id, key, offset, size, kind, page, audience, variant, hw_gate, lo, hi, zero_ok) \
    SETTING_##id,
enum settings_id {
    SETTINGS_FIELDS(SETTINGS_ID_ENUM)
    SETTING_COUNT = SETTINGS_FIELD_COUNT
};
#undef SETTINGS_ID_ENUM

/* Byte offset of each setup-table field, for code that works on the raw image (the setup row table, the HID settings
 * block) and cannot call settings_field(). Generated from the table, so the offsets stay in one place. */
#define SETTINGS_OFFSET_ENUM(id, key, offset, size, kind, page, audience, variant, hw_gate, lo, hi, zero_ok) \
    SETTING_OFFSET_##id = offset,
enum settings_field_offset {
    SETTINGS_FIELDS(SETTINGS_OFFSET_ENUM)
};
#undef SETTINGS_OFFSET_ENUM

const struct settings_field *settings_field(enum settings_id id);
size_t settings_field_width(const struct settings_field *field);   /* bytes occupied in the image */

/* Finds a field by key. Keys that exist once for each audience (OUT0/1/2 mode) resolve to the
 * entry of `audience`; others ignore it. */
bool settings_find(const char *key, enum settings_audience audience, enum settings_id *id);

/* True when the setup page shows the field to a unit (audience / hardware gate). */
bool settings_visible(enum settings_id id, bool is_panel, uint8_t hw_rev);

/* Typed access. Numbers are truncated to the field width exactly like v2.95 stores them. */
uint32_t settings_get_number(const struct settings *s, enum settings_id id);
void settings_set_number(struct settings *s, enum settings_id id, uint32_t value);
const char *settings_get_string(const struct settings *s, enum settings_id id);
/* Stores at most `size` characters and zero-fills the rest; false when the text was truncated. */
bool settings_set_string(struct settings *s, enum settings_id id, const char *text);
void settings_get_ipv4(const struct settings *s, enum settings_id id, uint8_t out[4]);
void settings_set_ipv4(struct settings *s, enum settings_id id, const uint8_t in[4]);

/* Text form used by the web page, the console editor and the export file.
 * Returns the length written (excluding NUL), truncating to `len`. */
size_t settings_format(const struct settings *s, enum settings_id id, char *out, size_t len);
/* Parses form text into the field. `changed` (optional) reports whether the stored bytes differ.
 * v2.95 behaviour kept: IPv4 text that does not parse stores 0.0.0.0 (and returns true); the
 * placeholder 12999 on the three UDP/SIP port settings is ignored (false, field untouched);
 * kinds without data (ACTION, U32 on this path) return false. */
bool settings_parse(struct settings *s, enum settings_id id, const char *text, bool *changed);

/* Validation (an addition: the v2.95 web form only truncates to the field width and only the
 * console editor re-prompts for serial line framing). Ranges come from the setup table limits. */
enum settings_status {
    SETTINGS_OK = 0,
    SETTINGS_ERR_KIND,     /* the field has no value of this type (text for a number, number for a string, action) */
    SETTINGS_ERR_RANGE,    /* outside the width of the stored field or its documented limits */
    SETTINGS_ERR_LENGTH,   /* string longer than the field */
    SETTINGS_ERR_FORMAT    /* not a number / not a dotted IPv4 address / not a hex byte */
};

enum settings_status settings_check_number(enum settings_id id, uint32_t value);
/* Validates `text` for the field and stores it; the image is untouched on any error. */
enum settings_status settings_set_checked(struct settings *s, enum settings_id id, const char *text);

/* CRC-16/XMODEM (poly 0x1021, init 0) as used for the block and identity checks. */
uint16_t settings_crc16(const uint8_t *data, size_t len);
/* CRC-32 (reflected 0xedb88320, init 0, no final xor) of an imported settings file. */
uint32_t settings_crc32(const uint8_t *data, size_t len);

/* Identity data survives "clear" and "defaults": serial, MAC, product id, device type, each with its own CRC. */
enum settings_identity {
    SETTINGS_IDENTITY_SERIAL = 1u << 0,
    SETTINGS_IDENTITY_MAC = 1u << 1,
    SETTINGS_IDENTITY_PRODUCT_ID = 1u << 2,
    SETTINGS_IDENTITY_DEVICE_TYPE = 1u << 3,
    SETTINGS_IDENTITY_ALL = 0xf
};
/* Mask of identity items whose CRC (and, for serial and MAC, non-zero value) is valid. */
unsigned settings_identity_valid(const struct settings *s);
/* Copies the value bytes (not the CRC) of the items in `mask` from `src`. */
void settings_identity_copy(struct settings *dst, const struct settings *src, unsigned mask);
/* Fills the whole image with `fill`, keeping the valid identity items. */
void settings_clear(struct settings *s, uint8_t fill);
/* MAC address v2.95 derives from a serial number (false when the serial leaves it unchanged). */
bool settings_mac_from_serial(uint32_t serial, uint8_t mac[6]);

/* Writes the header (when requested), identity CRCs and the block CRC (the first step of a save). */
void settings_seal(struct settings *s, bool write_header);
/* True when the block CRC matches. */
bool settings_block_crc_ok(const struct settings *s);

enum settings_unit {
    SETTINGS_UNIT_PANEL = 1,  /* "Setup default 1 (Control)" */
    SETTINGS_UNIT_RADIO = 2   /* "Setup default 2 (Radio)" */
};

/* Stored value of the device-type byte (settings_off_device_type). One role applies to every profile. */
enum settings_device_role {
    SETTINGS_DEVICE_ROLE_RADIO = 0,   /* server: the unit at the transceiver, which the Control unit connects to */
    SETTINGS_DEVICE_ROLE_CONTROL = 1  /* client: the unit at the operator position */
};

/* ---- fields that are not in the setup table ---------------------------------------------------------------------- */

/* The device-type byte: any non-zero value is a Control panel (the byte is 0 or 1 on a valid image). */
bool settings_is_control_panel(const struct settings *s);
enum settings_device_role settings_device_role(const struct settings *s);

/* Identity values, little endian u32. */
uint32_t settings_get_serial(const struct settings *s);
uint32_t settings_get_product_id(const struct settings *s);
/* The six MAC address bytes in the image (valid while `s` is). */
const uint8_t *settings_mac(const struct settings *s);
/* Non-zero: the USB serial number is the fixed "125812345678" instead of the unit serial. */
bool settings_usb_serial_fixed(const struct settings *s);
void settings_set_usb_serial_fixed(struct settings *s, bool fixed);

/* SIP identity strings that stay in the image (each is NUL terminated inside the image). */
const char *settings_sip_user(const struct settings *s);          /* "1258": the digest user name */
const char *settings_sip_digest_secret(const struct settings *s); /* digest password (the NUL-terminated "x5atd" marker) */
const char *settings_sip_realm(const struct settings *s);         /* empty: the server uses the local address */
const char *settings_sip_caller_user(const struct settings *s);   /* From/Contact user */
/* The SIP own-host and caller-user strings are cleared in RAM at every boot. */
void settings_clear_sip_boot_names(struct settings *s);

/* "Extern IP/Host" and "Stun server (IP/Host)": host names of up to 32 characters. */
enum { SETTINGS_HOST_MAX = 32 };
/* Copies the stored 32 bytes (not stopping at a NUL) and terminates `out`. */
void settings_get_extern_host(const struct settings *s, char out[SETTINGS_HOST_MAX + 1]);
void settings_get_stun_server(const struct settings *s, char out[SETTINGS_HOST_MAX + 1]);
/* Stores `host` and its NUL (only those bytes change); false and untouched when it is longer than 32 characters. */
bool settings_set_extern_host(struct settings *s, const char *host);
/* Stores `host` cut to 32 characters, zero-filling the rest of the 33 bytes (what the dynamic DNS update does with the address it found). */
void settings_store_extern_host_truncated(struct settings *s, const char *host);
bool settings_stun_server_configured(const struct settings *s);   /* first byte is not NUL */
void settings_clear_stun_server(struct settings *s);              /* zeroes the first byte only */

const uint8_t *settings_sntp_server(const struct settings *s);    /* 4 bytes, wire order */
int8_t settings_sntp_zone_hours(const struct settings *s);

uint8_t settings_default_spk_volume(const struct settings *s);
uint8_t settings_default_mic_volume(const struct settings *s);

/* The "Change profile with the CW pot" byte (web form useCWpot). Any non-zero value counts as on. */
uint8_t settings_get_use_cw_pot(const struct settings *s);
void settings_set_use_cw_pot(struct settings *s, uint8_t value);

/* COM1 function 0 still reports CTS (the "FT-8x7 TEST" byte). */
bool settings_report_when_inactive(const struct settings *s);
void settings_set_report_when_inactive(struct settings *s, bool on);

struct settings_default_params {
    enum settings_unit unit;
    uint8_t program_mode;     /* the "Program mode" typed at the prompt */
    uint8_t hw_rev;           /* hardware revision */
    bool mini_variant;        /* K3/0 Mini hardware variant */
};

/* Factory defaults for a unit type and program mode (without the flash write). */
void settings_set_defaults(struct settings *s, const struct settings_default_params *params);
/* Overrides applied on the Mini variant. */
void settings_apply_mini_variant(struct settings *s);

struct settings_migrate_params {
    uint8_t hw_rev;           /* hardware revision */
    bool mini_variant;        /* K3/0 Mini hardware variant; only counts on a Control panel unit */
    /* Optional. v2.95 writes the common-network record in the middle of a migration that needs a save,
     * after the version ladder and before the clamps every image gets; called at that point. */
    void (*common_checkpoint)(void *ctx, const struct settings *s);
    void *checkpoint_ctx;
};

/* Version migration plus the clamps/derived values that every load applies.
 * Does not touch the version bytes or CRCs and does not write flash. Returns true
 * when the image should be saved afterwards (it came from an older version family). */
bool settings_migrate(struct settings *s, const struct settings_migrate_params *params);

/* Dynamic DNS servers for the selected provider: 0 sets the dyndns.org servers, other values keep the stored ones. */
void settings_apply_ddns(struct settings *s);

/* The two DDNS server names (32 characters + NUL each), which the v2.95 setup table has no key for. */
enum settings_ddns_name { SETTINGS_DDNS_SERVER, SETTINGS_DDNS_CHECK };
enum { SETTINGS_DDNS_NAME_MAX = 32 };
void settings_get_ddns_name(const struct settings *s, enum settings_ddns_name which, char out[SETTINGS_DDNS_NAME_MAX + 1]);
/* Stores `text` (empty, or up to 32 printable characters without spaces); the image is untouched on any error. */
enum settings_status settings_set_ddns_name(struct settings *s, enum settings_ddns_name which, const char *text);

#endif
