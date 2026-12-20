/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/setup_editor.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "app/console_fmt.h"
#include "util/fmt.h"
#include "util/ipv4.h"

enum row_kind {
    ROW_STRING,    /* edited in place, `max` characters */
    ROW_U8,        /* decimal text, stored as one byte */
    ROW_U16,       /* decimal text, stored little endian */
    ROW_HEX8,      /* two hex digits */
    ROW_IPV4,      /* dotted text */
    ROW_SERIAL,    /* decimal u32; also derives the MAC for serials above 0x577 */
    ROW_MAC,       /* six hex groups */
    ROW_PRODUCT,   /* decimal u32 */
    ROW_GAIN63,    /* u8 limited to 63 */
    ROW_DDNS_HOST, /* u8; the DDNS servers are refreshed right after */
    ROW_WIFI       /* the eight SSID / key pairs */
};

struct row {
    const char *section;   /* banner printed before the row, or NULL */
    const char *label;
    uint16_t offset;
    uint8_t kind;
    uint8_t max;           /* typed characters; for number rows the digit count, not the stored size */
    uint8_t lo, hi;        /* valid range, re-asked while outside it (edit mode only); hi == 0: none */
    uint16_t requires;     /* image offset of an enable byte that must be non-zero, 0: always */
    const char *hint;      /* printed before the prompt on every attempt */
};

#define PARITY_HINT(com) "\n" com " parity: 0 none, 1 odd, 2 even, 3 mark (1), 4 space (0)"

/* clang-format off */
static const struct row rows[] = {
    {"\n----- IDENTITY ----------", "Serial number          ", settings_off_serial, ROW_SERIAL, 10, 0, 0, 0, NULL},
    {NULL, "MAC address            ", settings_off_mac, ROW_MAC, 17, 0, 0, 0, NULL},
    {NULL, "Product ID             ", settings_off_product_id, ROW_PRODUCT, 10, 0, 0, 0, NULL},
    {"\n----- NETWORK -----------", "Unit ID (banner text)  ", SETTING_OFFSET_UNIT_ID, ROW_STRING, 32, 0, 0, 0, NULL},
    {NULL, "DHCP                   ", SETTING_OFFSET_DHCP, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "IP address             ", SETTING_OFFSET_IP, ROW_IPV4, 15, 0, 0, 0, NULL},
    {NULL, "Netmask                ", SETTING_OFFSET_NETMASK, ROW_IPV4, 15, 0, 0, 0, NULL},
    {NULL, "Gateway                ", SETTING_OFFSET_GATEWAY, ROW_IPV4, 15, 0, 0, 0, NULL},
    {NULL, "DNS server             ", SETTING_OFFSET_DNSSERVER, ROW_IPV4, 15, 0, 0, 0, NULL},
    {NULL, "STUN server            ", settings_off_stun_server, ROW_STRING, 32, 0, 0, 0, NULL},
    {NULL, "External IP or host    ", settings_off_extern_host, ROW_STRING, 32, 0, 0, 0, NULL},
    {NULL, "Ethernet type          ", SETTING_OFFSET_ETH_T, ROW_U8, 2, 0, 0, 0, NULL},
    {NULL, "IP interface           ", SETTING_OFFSET_IP_INTERFACE, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "Web user               ", SETTING_OFFSET_WEBUSR1, ROW_STRING, 16, 0, 0, 0, NULL},
    {NULL, "Web password           ", SETTING_OFFSET_WEBPWD1, ROW_STRING, 16, 0, 0, 0, NULL},
    {NULL, "Settings save user     ", SETTING_OFFSET_WEBUSR2, ROW_STRING, 16, 0, 0, 0, NULL},
    {NULL, "Settings save password ", SETTING_OFFSET_WEBPWD2, ROW_STRING, 16, 0, 0, 0, NULL},
    {"\n----- RADIO -------------", "Program mode           ", SETTING_OFFSET_MODE, ROW_U8, 2, 0, 0, 0, NULL},
    {NULL, "Control panel          ", SETTING_OFFSET_CTRL_PANEL, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "SIP password           ", SETTING_OFFSET_SIP_PASSWORD, ROW_STRING, 11, 0, 0, 0, NULL},
    {NULL, "SIP realm              ", settings_off_sip_realm, ROW_STRING, 32, 0, 0, 0, NULL},
    {NULL, "SIP contact            ", SETTING_OFFSET_SIP_CONTACT, ROW_STRING, 32, 0, 0, 0, NULL},
    {NULL, "Auto connect           ", SETTING_OFFSET_AUTO_CONNECT, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "Audio quality          ", SETTING_OFFSET_AUDIO_Q, ROW_U8, 3, 0, 0, 0, NULL},
    {NULL, "Dual RX audio          ", SETTING_OFFSET_AUDIO_DUAL_RX, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "Codec output gain      ", SETTING_OFFSET_DACDIGVOL16, ROW_U16, 3, 0, 0, 0, NULL},
    {NULL, "Codec input gain       ", SETTING_OFFSET_INPPGA, ROW_GAIN63, 2, 0, 0, 0, NULL},
    {NULL, "Codec input high-pass  ", SETTING_OFFSET_HIGH_FILTER, ROW_U8, 2, 0, 0, 0, NULL},
    {NULL, "Codec input preamp     ", SETTING_OFFSET_INPPREAMP, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "Codec input attenuation", SETTING_OFFSET_INP_ATTENUATION, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "COM0 baud rate         ", SETTING_OFFSET_UART2_BAUD_RATE, ROW_U16, 5, 0, 0, 0, NULL},
    {NULL, "COM0 data bits (5-8)   ", SETTING_OFFSET_UART2_DATA_BITS, ROW_U8, 1, 5, 8, 0, NULL},
    {NULL, "COM0 stop bits (1-2)   ", SETTING_OFFSET_UART2_STOP_BITS, ROW_U8, 1, 1, 2, 0, NULL},
    {NULL, "COM0 parity (0-4)      ", SETTING_OFFSET_UART2_PARITY, ROW_U8, 1, 0, 4, 0, PARITY_HINT("COM0")},
    {"\n----- SERIAL ------------", "COM1 mode              ", SETTING_OFFSET_UART0_MODE, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "COM1 baud rate         ", SETTING_OFFSET_UART0_BAUD_RATE, ROW_U16, 5, 0, 0, 0, NULL},
    {NULL, "COM1 data bits (5-8)   ", SETTING_OFFSET_UART0_DATA_BITS, ROW_U8, 1, 5, 8, 0, NULL},
    {NULL, "COM1 stop bits (1-2)   ", SETTING_OFFSET_UART0_STOP_BITS, ROW_U8, 1, 1, 2, 0, NULL},
    {NULL, "COM1 parity (0-4)      ", SETTING_OFFSET_UART0_PARITY, ROW_U8, 1, 0, 4, 0, PARITY_HINT("COM1")},
    {NULL, "COM1 RTS/CTS           ", SETTING_OFFSET_UART0_RTS_CTS, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "COM1 terminator (hex)  ", SETTING_OFFSET_UART0_TERMINATOR, ROW_HEX8, 2, 0, 0, 0, NULL},
    {NULL, "COM1 routed to USB     ", SETTING_OFFSET_COM1_USB, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "COM2 mode              ", SETTING_OFFSET_COM2_MODE, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "COM2 baud rate         ", SETTING_OFFSET_COM2_BAUD_RATE, ROW_U16, 5, 0, 0, 0, NULL},
    {NULL, "COM2 data bits (5-8)   ", SETTING_OFFSET_COM2_DATA_BITS, ROW_U8, 1, 5, 8, 0, NULL},
    {NULL, "COM2 stop bits (1-2)   ", SETTING_OFFSET_COM2_STOP_BITS, ROW_U8, 1, 1, 2, 0, NULL},
    {NULL, "COM2 parity (0-4)      ", SETTING_OFFSET_COM2_PARITY, ROW_U8, 1, 0, 4, 0, PARITY_HINT("COM2")},
    {NULL, "COM2 terminator (hex)  ", SETTING_OFFSET_COM2_TERMINATOR, ROW_HEX8, 2, 0, 0, 0, NULL},
    {NULL, "COM3 mode              ", SETTING_OFFSET_COM3_MODE, ROW_U8, 1, 0, 0, 0, NULL},
    {"\n----- ADVANCED ----------", "UDP command port       ", SETTING_OFFSET_CMD_PORT, ROW_U16, 5, 0, 0, 0, NULL},
    {NULL, "UDP audio port         ", SETTING_OFFSET_AUDIO_PORT, ROW_U16, 5, 0, 0, 0, NULL},
    {NULL, "SIP port               ", SETTING_OFFSET_SIP_PORT, ROW_U16, 5, 0, 0, 0, NULL},
    {NULL, "Web server port        ", SETTING_OFFSET_HTTP_PORT, ROW_U16, 5, 0, 0, 0, NULL},
    {NULL, "Telnet port            ", SETTING_OFFSET_TELNET_PORT, ROW_U16, 5, 0, 0, 0, NULL},
    {NULL, "RX jitter buffer size  ", SETTING_OFFSET_JITTER_BUF_SIZE, ROW_U8, 3, 0, 0, 0, NULL},
    {NULL, "RX jitter delay        ", SETTING_OFFSET_JITTER_DELAY, ROW_U8, 3, 0, 0, 0, NULL},
    {NULL, "Audio packet size (ms) ", SETTING_OFFSET_AUDIO_PACKET_SIZE, ROW_U8, 3, 0, 0, 0, NULL},
    {NULL, "RTP TX mode            ", SETTING_OFFSET_RTP_TX_MODE, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "Tone level -dB (0-70)  ", SETTING_OFFSET_AUDIO_TONE_DB, ROW_U8, 2, 0, 0, 0, NULL},
    {NULL, "IP identification      ", SETTING_OFFSET_IP_IDENTIFICATION, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "Mute delay after PTT   ", SETTING_OFFSET_PTT_OFF_MUTE_DELAY, ROW_U16, 3, 0, 0, 0, NULL},
    {NULL, "IP type of service     ", SETTING_OFFSET_TYPE_OF_SERVICE, ROW_U8, 2, 0, 0, 0, NULL},
    {NULL, "Yaesu power on         ", SETTING_OFFSET_YAESU_POWER_ON_OFF, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "Antenna switch UDP port", SETTING_OFFSET_ANTENNA_SWITCH_PORT, ROW_U16, 5, 0, 0, 0, NULL},
    {NULL, "UDP command min size   ", SETTING_OFFSET_CMD_PORT_MIN_DATA_SIZE, ROW_U8, 2, 0, 0, 0, NULL},
    {"\n----- DYNAMIC DNS -------", "DDNS check interval    ", SETTING_OFFSET_CHECK_INTERVAL, ROW_U16, 5, 0, 0, 0, NULL},
    {NULL, "DDNS service (0-2)     ", SETTING_OFFSET_HOST_SELECT, ROW_DDNS_HOST, 1, 0, 0, 0, NULL},
    {NULL, "DDNS host name         ", settings_off_ddns_server, ROW_STRING, 32, 0, 0, 0, NULL},
    {NULL, "IP check host          ", settings_off_ddns_check, ROW_STRING, 32, 0, 0, 0, NULL},
    /* The three DDNS account strings sit in 33-byte slots and take 32 characters here. The setup table (settings_table.h)
     * gives them 31, which the web form, import and export use: a 32-character value typed here works for DynDNS, but
     * the web page shows 31 characters and saving that page drops the last one. */
    {NULL, "Own host name          ", SETTING_OFFSET_HOST_NAME_OWN, ROW_STRING, 32, 0, 0, 0, NULL},
    {NULL, "User name              ", SETTING_OFFSET_USERNAME, ROW_STRING, 32, 0, 0, 0, NULL},
    {NULL, "Password               ", SETTING_OFFSET_PASSWD, ROW_STRING, 32, 0, 0, 0, NULL},
    {"\n----- KEYER -------------", "Keyer on (0-1)         ", SETTING_OFFSET_ENABLE, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "Speed WPM (0, 10-40)   ", SETTING_OFFSET_SPEED_WPM, ROW_U8, 2, 0, 0, SETTING_OFFSET_ENABLE, NULL},
    {NULL, "Iambic mode (0-3)      ", SETTING_OFFSET_IAMBIC, ROW_U8, 1, 0, 0, SETTING_OFFSET_ENABLE, NULL},
    {NULL, "Reverse paddles (0-1)  ", SETTING_OFFSET_PADDLE_REVERSE, ROW_U8, 1, 0, 0, SETTING_OFFSET_ENABLE, NULL},
    {NULL, "Weight (25-40)         ", SETTING_OFFSET_WEIGHT, ROW_U8, 2, 0, 0, SETTING_OFFSET_ENABLE, NULL},
    {NULL, "Sidetone Hz (500-1500) ", SETTING_OFFSET_SIDE_TONE_HZ, ROW_U16, 4, 0, 0, SETTING_OFFSET_ENABLE, NULL},
    {NULL, "Sidetone -dB (0-50)    ", SETTING_OFFSET_SIDE_TONE_DB, ROW_U8, 2, 0, 0, SETTING_OFFSET_ENABLE, NULL},
    {NULL, "LF delay ms (0-500)    ", SETTING_OFFSET_LF_DELAY_MS, ROW_U16, 3, 0, 0, SETTING_OFFSET_ENABLE, NULL},
    {NULL, "Key delay ms (0-250)   ", SETTING_OFFSET_KEY_DELAY_MS, ROW_U16, 3, 0, 0, SETTING_OFFSET_ENABLE, NULL},
    {NULL, "PTT tail delay (0-999) ", SETTING_OFFSET_KEYER_PTT_TAIL_DELAY, ROW_U16, 3, 0, 0, SETTING_OFFSET_ENABLE, NULL},
    {NULL, "Speed knob min (5-99)  ", SETTING_OFFSET_SPEED_POT_MIN, ROW_U8, 2, 0, 0, SETTING_OFFSET_ENABLE, NULL},
    {NULL, "Speed knob max (5-99)  ", SETTING_OFFSET_SPEED_POT_MAX, ROW_U8, 2, 0, 0, SETTING_OFFSET_ENABLE, NULL},
    {"\n----- I/O ---------------", "IN0 mode               ", SETTING_OFFSET_IN0_MODE, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "OUT0 mode              ", SETTING_OFFSET_OUT0_MODE_RADIO, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "OUT0 on/off            ", SETTING_OFFSET_OUT0_ON_OFF, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "OUT1 mode              ", SETTING_OFFSET_OUT1_MODE_RADIO, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "OUT1 on/off            ", SETTING_OFFSET_OUT1_ON_OFF, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "OUT2 mode              ", SETTING_OFFSET_OUT2_MODE_RADIO, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "OUT2 on/off            ", SETTING_OFFSET_OUT2_ON_OFF, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "USB RTS keys PTT (0-1) ", SETTING_OFFSET_USB_RTS_AS_PTT, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "USB DTR keys CW (0-1)  ", SETTING_OFFSET_USB_DTR_AS_CW, ROW_U8, 1, 0, 0, 0, NULL},
    {"\n----- PING WATCHDOG -----", "Ping watchdog on (0-1) ", SETTING_OFFSET_PING_ENABLE, ROW_U8, 1, 0, 0, 0, NULL},
    {NULL, "Address to ping        ", SETTING_OFFSET_PING_IP_ADDR, ROW_IPV4, 15, 0, 0, SETTING_OFFSET_PING_ENABLE, NULL},
    {NULL, "Ping interval          ", SETTING_OFFSET_PING_INTERVAL, ROW_U16, 5, 0, 0, SETTING_OFFSET_PING_ENABLE, NULL},
    {NULL, "Start delay            ", SETTING_OFFSET_PING_START_DELAY, ROW_U16, 5, 0, 0, SETTING_OFFSET_PING_ENABLE, NULL},
    {NULL, "Failures before reboot ", SETTING_OFFSET_PING_FAIL_COUNT_REBOOT, ROW_U8, 3, 0, 0, SETTING_OFFSET_PING_ENABLE, NULL},
    {"\n----- WI-FI -------------", NULL, SETTING_OFFSET_WIFI_SSID1, ROW_WIFI, 32, 0, 0, 0, NULL},
    {"\n----- USB ---------------", "Shared USB serial no.  ", settings_off_usb_serial, ROW_U8, 1, 0, 0, 0, NULL},
};
/* clang-format on */

enum {
    WIFI_NETWORKS = 8,
    WIFI_STRIDE = 0x42,
    WIFI_KEY_OFFSET = 0x21,
    NUMBER_TEXT_MAX = 26,       /* the scratch buffer of the number editors */
    KEY_BACKSPACE = 8,
    KEY_CR = 13,
    KEY_ESC = 27
};

static const char *const closing_rule = "\n-------------------------\n";

static void say(const struct setup_editor_io *io, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    (void)console_vprint(io->put, io->ctx, fmt, ap);
    va_end(ap);
}

/* ---- text conversion (decimal, hex, IPv4) -------------------------------------------------------- */

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool is_hex(char c)
{
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

/* atoi: optional blanks, sign, digits; wraps like a 32-bit int. */
static int32_t parse_decimal(const char *t)
{
    while (*t == ' ' || (*t >= '\t' && *t <= '\r')) {
        ++t;
    }
    bool neg = false;
    if (*t == '-' || *t == '+') {
        neg = *t == '-';
        ++t;
    }
    uint32_t v = 0;
    while (is_digit(*t)) {
        v = v * 10u + (uint32_t)(*t - '0');
        ++t;
    }
    return (int32_t)(neg ? 0u - v : v);
}

/* Hex parser: digits until the first other character. */
static uint32_t parse_hex(const char *t)
{
    uint32_t v = 0;
    for (; is_hex(*t); ++t) {
        char c = *t;
        uint32_t d = is_digit(c) ? (uint32_t)(c - '0') : (uint32_t)((c | 0x20) - 'a' + 10);
        v = v * 16u + d;
    }
    return v;
}

static bool parse_mac(const char *t, uint8_t out[6])
{
    uint8_t v[6];
    for (int i = 0; i < 6; ++i) {
        if (!is_hex(*t)) {
            return false;
        }
        uint32_t n = parse_hex(t);
        if (n > 255) {
            return false;
        }
        v[i] = (uint8_t)n;
        while (is_hex(*t)) {
            ++t;
        }
        while (*t != '\0' && !is_hex(*t)) {
            ++t;
        }
    }
    memcpy(out, v, 6);
    return true;
}

/* ---- line reader --------------------------------------------------------------------------------- */

static bool printable(int c)
{
    return c >= 0x20 && c < 0x7f;
}

/* Prints "\n<label> : <text>" and, when `editable`, lets the user change `text` (capacity max + 1). */
static void edit_line(const struct setup_editor_io *io, const char *label, char *text, size_t max, bool editable)
{
    say(io, "\n%s : %s", label, text);
    if (!editable) {
        return;
    }
    size_t len = strlen(text);
    for (;;) {
        int c = io->get(io->ctx);
        if (c < 0) {
            c = KEY_ESC;
        }
        if (len < max && printable(c)) {
            text[len++] = (char)c;
            io->put(io->ctx, (uint8_t)c);
        } else if (c == KEY_BACKSPACE && len != 0) {
            text[--len] = '\0';
            say(io, "\b \b");
        } else if (c == KEY_CR || c == KEY_ESC) {
            text[len] = '\0';
            return;
        }
    }
}

/* ---- field access -------------------------------------------------------------------------------- */

static uint32_t load_le(const uint8_t *p, size_t n)
{
    uint32_t v = 0;
    for (size_t i = 0; i < n; ++i) {
        v |= (uint32_t)p[i] << (8u * i);
    }
    return v;
}

static void store_le(uint8_t *p, size_t n, uint32_t v)
{
    for (size_t i = 0; i < n; ++i) {
        p[i] = (uint8_t)(v >> (8u * i));
    }
}

struct run {
    struct settings *s;
    const struct setup_editor_options *opt;
    const struct setup_editor_io *io;
};

/* An identity item may be changed only when its checksum is wrong or the unlock flag is set. */
static bool identity_editable(const struct run *r, size_t value_offset, size_t len, size_t crc_offset)
{
    uint16_t stored = (uint16_t)load_le(&r->s->raw[crc_offset], 2);
    bool crc_good = settings_crc16(&r->s->raw[value_offset], len) == stored;
    return r->opt->edit && (!crc_good || r->opt->identity_unlocked);
}

/* Number rows: show the stored value, edit, convert back. Returns the new value. */
static uint32_t number_row(const struct run *r, const struct row *row, size_t width, const char *format,
                           bool editable)
{
    uint8_t *field = &r->s->raw[row->offset];
    char text[NUMBER_TEXT_MAX];
    (void)fmt_snprintf(text, sizeof text, format, (unsigned)load_le(field, width));
    edit_line(r->io, row->label, text, row->max, editable);
    return (uint32_t)parse_decimal(text);
}

static bool in_range(const struct row *row, uint32_t v)
{
    return row->hi == 0 || (v >= row->lo && v <= row->hi);
}

static void run_serial(const struct run *r, const struct row *row, bool *mac_free)
{
    char text[NUMBER_TEXT_MAX];
    (void)fmt_snprintf(text, sizeof text, "%lu", (unsigned long)load_le(&r->s->raw[row->offset], 4));
    edit_line(r->io, row->label, text, row->max,
              identity_editable(r, settings_off_serial, 4, settings_off_serial_crc));
    uint32_t serial = (uint32_t)parse_decimal(text);
    store_le(&r->s->raw[settings_off_serial], 4, serial);
    uint8_t mac[6];
    if (settings_mac_from_serial(serial, mac)) {
        memcpy(&r->s->raw[settings_off_mac], mac, 6);
    }
    *mac_free = serial <= 0x577u;
}

static void run_mac(const struct run *r, const struct row *row, bool mac_free)
{
    const uint8_t *m = &r->s->raw[settings_off_mac];
    char text[NUMBER_TEXT_MAX];
    (void)fmt_snprintf(text, sizeof text, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
    edit_line(r->io, row->label, text, row->max,
              mac_free && identity_editable(r, settings_off_mac, 6, settings_off_mac_crc));
    uint8_t parsed[6];
    if (parse_mac(text, parsed)) {
        memcpy(&r->s->raw[settings_off_mac], parsed, 6);
    }
}

static void run_row(const struct run *r, const struct row *row)
{
    uint8_t *field = &r->s->raw[row->offset];
    bool edit = r->opt->edit;
    char text[NUMBER_TEXT_MAX];

    switch ((enum row_kind)row->kind) {
    case ROW_STRING:
        field[row->max] = '\0';   /* an unterminated field is cut at the row limit */
        edit_line(r->io, row->label, (char *)field, row->max, edit);
        break;
    case ROW_U8:
    case ROW_GAIN63:
    case ROW_DDNS_HOST: {
        uint32_t v;
        do {
            if (row->hint != NULL) {
                say(r->io, "%s", row->hint);
            }
            v = number_row(r, row, 1, "%u", edit);
            field[0] = (uint8_t)v;
        } while (edit && !in_range(row, (uint8_t)v));
        if (row->kind == ROW_GAIN63 && (uint8_t)v >= 0x40) {
            field[0] = 0x3f;
        }
        if (row->kind == ROW_DDNS_HOST) {
            settings_apply_ddns(r->s);
        }
        break;
    }
    case ROW_U16:
        store_le(field, 2, number_row(r, row, 2, "%u", edit));
        break;
    case ROW_HEX8:
        /* Hex digits are shown in lower case: the unit shows "ff". */
        (void)fmt_snprintf(text, sizeof text, "%02x", field[0]);
        edit_line(r->io, row->label, text, row->max, edit);
        field[0] = (uint8_t)parse_hex(text);
        break;
    case ROW_IPV4: {
        (void)fmt_snprintf(text, sizeof text, "%u.%u.%u.%u", field[0], field[1], field[2], field[3]);
        edit_line(r->io, row->label, text, row->max, edit);
        /* Any separator between the four numbers is accepted and nothing after the fourth is checked.
         * OpenRRC deliberately differs on odd values: a number above 255 is refused, where v2.95 took 32768..65535 and
         * multiples of 65536 and kept the low byte. A refused text leaves the field as it was. */
        uint8_t parsed[4];
        if (ipv4_parse_loose(text, parsed)) {
            memcpy(field, parsed, 4);
        }
        break;
    }
    case ROW_PRODUCT: {
        (void)fmt_snprintf(text, sizeof text, "%lu", (unsigned long)load_le(field, 4));
        edit_line(r->io, row->label, text, row->max,
                  identity_editable(r, settings_off_product_id, 4, settings_off_product_id_crc));
        store_le(field, 4, (uint32_t)parse_decimal(text));
        break;
    }
    case ROW_SERIAL:
    case ROW_MAC:
    case ROW_WIFI:
        break;
    }
}

static void run_wifi(const struct run *r)
{
    for (unsigned n = 0; n < WIFI_NETWORKS; ++n) {
        char label[40];
        uint8_t *ssid = &r->s->raw[SETTING_OFFSET_WIFI_SSID1 + n * WIFI_STRIDE];
        (void)fmt_snprintf(label, sizeof label, "%u: Name (SSID)         ", n + 1);
        ssid[32] = '\0';
        ssid[WIFI_KEY_OFFSET + 32] = '\0';
        edit_line(r->io, label, (char *)ssid, 32, r->opt->edit);
        (void)fmt_snprintf(label, sizeof label, "%u: Password (PSK)      ", n + 1);
        edit_line(r->io, label, (char *)ssid + WIFI_KEY_OFFSET, 32, r->opt->edit);
    }
}

void setup_editor_run(struct settings *s, const struct setup_editor_options *opt, const struct setup_editor_io *io)
{
    struct run r = {s, opt, io};
    bool mac_free = false;
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; ++i) {
        const struct row *row = &rows[i];
        if (row->section != NULL) {
            say(io, "%s", row->section);
        }
        if (row->requires != 0 && s->raw[row->requires] == 0) {
            continue;
        }
        if (row->kind == ROW_SERIAL) {
            run_serial(&r, row, &mac_free);
        } else if (row->kind == ROW_MAC) {
            run_mac(&r, row, mac_free);
        } else if (row->kind == ROW_WIFI) {
            run_wifi(&r);
        } else {
            run_row(&r, row);
        }
    }
    say(io, "%s", closing_rule);
}

size_t setup_editor_row_count(void)
{
    return sizeof rows / sizeof rows[0];
}

bool setup_editor_row_info(size_t index, struct setup_editor_row_info *out)
{
    if (index >= sizeof rows / sizeof rows[0] || rows[index].label == NULL) {
        return false;
    }
    out->label = rows[index].label;
    out->offset = rows[index].offset;
    out->max_chars = rows[index].max;
    return true;
}
