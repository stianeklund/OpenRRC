/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "usb/hid_cmd.h"

#include <stdarg.h>
#include <string.h>

#include "hal/wifi_types.h"
#include "settings/settings.h"
#include "system/firmware_image.h"
#include "util/crc.h"
#include "util/firmware_version.h"
#include "util/fmt.h"

_Static_assert((int)HID_CMD_SETTINGS_LEN == (int)SETTINGS_IMAGE_SIZE, "settings image length");
_Static_assert((int)HID_CMD_MAX_UPLOAD == (int)FW_IMAGE_STAGING_SIZE, "staging size");

enum {
    LAYOUT_MAJOR_BYTE = SETTINGS_VERSION_MAJOR,   /* settings layout 2.95: the header of the settings replies */
    LAYOUT_MINOR_BYTE = SETTINGS_VERSION_MINOR,
    PACKET = HID_CMD_REPORT_LEN,
    TERMINAL_ENTER = 1,
    TERMINAL_LEAVE = 2,
};

static void logf_(const struct hid_cmd *h, const char *fmt, ...)
{
    char text[96];
    va_list ap;

    if (h->hal.log == NULL) {
        return;
    }
    va_start(ap, fmt);
    (void)fmt_vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    h->hal.log(h->hal.ctx, LOG_TAG(LOG_USB, LOG_DEBUG), text);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t round_up_packet(size_t len)
{
    return (uint16_t)((len + (PACKET - 1)) / PACKET * PACKET);
}

static void send(struct hid_cmd *h, const uint8_t report[PACKET])
{
    (void)h->hal.send_report(h->hal.ctx, report);
}

/* Status reply: type byte, then the text (at most 63 characters), rest zero. */
static void send_status(struct hid_cmd *h, uint8_t type, const char *text)
{
    uint8_t report[PACKET] = {0};
    report[0] = type;
    if (text != NULL) {
        size_t n = strlen(text);
        if (n > PACKET - 1) {
            n = PACKET - 1;
        }
        memcpy(&report[1], text, n);
    }
    send(h, report);
}

/* Header of a bulk reply: type, u16 length, two zero bytes, settings layout version 2.95 (Setup Manager's Wi-Fi tab needs
 * >= 2.57 here). This stays the layout version, not the firmware version of op 2. Netinfo
 * replies carry only type and length; the other bytes are zero. */
static void send_bulk_header(struct hid_cmd *h, uint8_t type, uint16_t len, bool with_version)
{
    uint8_t report[PACKET] = {0};
    report[0] = type;
    report[1] = (uint8_t)len;
    report[2] = (uint8_t)(len >> 8);
    if (with_version) {
        report[5] = LAYOUT_MAJOR_BYTE;
        report[6] = LAYOUT_MINOR_BYTE;
    }
    send(h, report);
}

static bool tx_idle(const struct hid_cmd *h)
{
    return !h->tx_armed && h->tx_remaining == 0;
}

static void tx_arm(struct hid_cmd *h, enum hid_tx_kind kind, size_t data_len)
{
    h->tx_kind = kind;
    h->tx_armed = true;
    h->tx_remaining = round_up_packet(data_len);
    h->tx_pos = 0;
    h->tx_len = (uint16_t)data_len;
}

static void tx_cancel(struct hid_cmd *h)
{
    h->tx_kind = HID_TX_NONE;
    h->tx_armed = false;
    h->tx_remaining = 0;
}

static void end_command(struct hid_cmd *h)
{
    h->state = HID_CMD_NONE;
    h->timeout = 0;
}

static void wait_for_stream(struct hid_cmd *h, enum hid_cmd_opcode op)
{
    h->state = (uint8_t)op;
    h->timeout = HID_CMD_STREAM_TIMEOUT_TICKS;
}

/* Next packet of the active bulk reply; the source is zero padded to a whole packet. */
static void fill_packet(struct hid_cmd *h, uint8_t out[PACKET])
{
    const uint8_t *src = NULL;
    size_t total = 0;

    memset(out, 0, PACKET);
    switch (h->tx_kind) {
    case HID_TX_SETTINGS:
        src = h->hal.settings_image(h->hal.ctx);
        total = HID_CMD_SETTINGS_LEN;
        break;
    case HID_TX_NETINFO:
        src = h->netinfo;
        total = h->tx_len;
        break;
    case HID_TX_SCAN:
        src = h->scan;
        total = h->tx_len;
        break;
    case HID_TX_PROFILE_TABLE:
        h->hal.profile_table_read(h->hal.ctx, h->profile_cache, sizeof h->profile_cache);
        src = h->profile_cache;
        total = HID_CMD_PROFILE_TABLE_LEN;
        break;
    case HID_TX_NONE:
        break;
    }
    if (src != NULL && h->tx_pos < total) {
        size_t n = total - h->tx_pos;
        memcpy(out, src + h->tx_pos, n < PACKET ? n : PACKET);
    }
}

void hid_cmd_init(struct hid_cmd *h, const struct hid_cmd_hal *hal)
{
    memset(h, 0, sizeof *h);
    h->hal = *hal;
}

static void *staging_ctx(const struct hid_cmd *h)
{
    return h->hal.staging_ctx != NULL ? h->hal.staging_ctx : h->hal.ctx;
}

void hid_cmd_on_out_report(void *ctx, const uint8_t report[HID_CMD_REPORT_LEN])
{
    struct hid_cmd *h = ctx;
    memcpy(h->report, report, HID_CMD_REPORT_LEN);
    h->pending = true;
}

void hid_cmd_on_in_complete(void *ctx)
{
    struct hid_cmd *h = ctx;
    uint8_t packet[PACKET];

    if (h->state != HID_CMD_SETTINGS_READ && h->state != HID_CMD_NETINFO &&
        h->state != HID_CMD_PROFILE_TABLE && h->state != HID_CMD_WIFI_SCAN) {
        return;
    }
    if (h->tx_remaining < PACKET || !h->tx_armed) {
        end_command(h);
        return;
    }
    fill_packet(h, packet);
    send(h, packet);
    h->tx_remaining = (uint16_t)(h->tx_remaining - PACKET);
    h->tx_pos = (uint16_t)(h->tx_pos + PACKET);
    if (h->tx_remaining < PACKET) {
        h->tx_armed = false;
    }
    h->timeout = HID_CMD_STREAM_TIMEOUT_TICKS;
}

/* ---- commands ---- */

static void cmd_upload(struct hid_cmd *h, enum hid_cmd_opcode op, const uint8_t *data, size_t len)
{
    size_t n;

    if (h->state == HID_CMD_NONE) {
        h->hal.staging_begin(staging_ctx(h));
        h->staging_open = true;
        h->write_pos = 0;
        h->received = 0;
    }
    /* Refuse an upload larger than the staging area. Deviation from v2.95: also a restart header whose data would run past
     * the end of the area into the next flash block. */
    if (h->remaining > HID_CMD_MAX_UPLOAD || h->write_pos + h->remaining > HID_CMD_MAX_UPLOAD) {
        h->remaining = 0;
        h->received = 0;
        h->write_pos = 0;
        end_command(h);
        send_status(h, HID_REPLY_NAK, NULL);
        return;
    }
    n = len < h->remaining ? len : h->remaining;
    if (n != 0) {
        h->hal.staging_write(staging_ctx(h), h->write_pos, data, n);
        for (size_t i = 0; i < n; ++i) {
            ++h->received;
            if (h->received % HID_CMD_WATCHDOG_BYTES == 0 && h->hal.kick_watchdog != NULL) {
                h->hal.kick_watchdog(h->hal.ctx);
            }
        }
        h->write_pos += (uint32_t)n;
        h->remaining -= (uint32_t)n;
    }
    h->state = (uint8_t)op;
    h->timeout = HID_CMD_UPLOAD_TIMEOUT_TICKS;
}

static void reset_upload(struct hid_cmd *h)
{
    h->write_pos = 0;
    h->received = 0;
}

static void finish_firmware(struct hid_cmd *h)
{
    if (h->hal.validate_image(staging_ctx(h), h->received, true) ||
        h->hal.validate_image(staging_ctx(h), h->received, false)) {
        send_status(h, HID_REPLY_ACK, NULL);
    } else {
        send_status(h, HID_REPLY_NAK, NULL);
        h->hal.staging_discard(staging_ctx(h));
    }
    reset_upload(h);
}

static bool identity_differs(const uint8_t *live, const uint8_t *incoming)
{
    return memcmp(live + settings_off_serial, incoming + settings_off_serial, 4) != 0 ||
           memcmp(live + settings_off_product_id, incoming + settings_off_product_id, 4) != 0 ||
           memcmp(live + settings_off_mac, incoming + settings_off_mac, 6) != 0;
}

static void finish_settings(struct hid_cmd *h)
{
    uint8_t incoming[HID_CMD_SETTINGS_LEN];
    uint8_t *live = h->hal.settings_image(h->hal.ctx);
    uint16_t calc, stored;

    /* Reads 0x4f1 bytes whatever length was uploaded (the erased tail is 0xff). */
    h->hal.staging_read(staging_ctx(h), 0, incoming, sizeof incoming);
    if (identity_differs(live, incoming)) {
        h->hal.settings_mark_identity_changed(h->hal.ctx);
    }
    calc = crc16_xmodem(incoming, SETTINGS_CRC_OFFSET);
    stored = (uint16_t)(incoming[SETTINGS_CRC_OFFSET] | incoming[SETTINGS_CRC_OFFSET + 1] << 8);
    if (calc != stored) {
        logf_(h, "usb: settings upload has a bad CRC (computed %x, stored %x), restarting", (unsigned)calc, (unsigned)stored);
        send_status(h, HID_REPLY_NAK, NULL);
        h->hal.reset_after(h->hal.ctx, HID_CMD_RESET_DELAY_MS, HID_RESET_SETTINGS_BAD_CRC);
        reset_upload(h);
        return;
    }
    logf_(h, "usb: settings saved, restarting");
    memcpy(live, incoming, sizeof incoming);
    send_status(h, HID_REPLY_ACK, NULL);
    h->hal.settings_save(h->hal.ctx);
    h->hal.reset_after(h->hal.ctx, HID_CMD_RESET_DELAY_MS, HID_RESET_SETTINGS_SAVED);
    reset_upload(h);
}

static void finish_upload(struct hid_cmd *h, enum hid_cmd_opcode op)
{
    if (h->staging_open) {
        h->staging_open = false;
        h->hal.staging_end(staging_ctx(h));
    }
    end_command(h);
    if (op == HID_CMD_FIRMWARE_UPLOAD) {
        finish_firmware(h);
    } else {
        finish_settings(h);
    }
}

static void cmd_version(struct hid_cmd *h)
{
    struct hid_cmd_version_info info;
    char text[40];
    unsigned boot_major = 0, boot_minor = 0;

    h->hal.version_info(h->hal.ctx, &info);
    if (info.bootloader_marker) {
        boot_major = (info.bootloader_word >> 8) & 0xffu;
        boot_minor = info.bootloader_word & 0xffu;
    }
    (void)fmt_snprintf(text, sizeof text, "%03u.%03u.%03u.%03u%s", boot_major, boot_minor,
                   (unsigned)FIRMWARE_VERSION_MAJOR, (unsigned)FIRMWARE_VERSION_MINOR,
                   info.eth_running ? "|P=N" : "|P=U");
    send_status(h, HID_REPLY_ACK, text);
    end_command(h);
}

static void cmd_settings_read(struct hid_cmd *h)
{
    if (tx_idle(h)) {
        tx_arm(h, HID_TX_SETTINGS, HID_CMD_SETTINGS_LEN);
        send_bulk_header(h, HID_REPLY_ACK, HID_CMD_SETTINGS_LEN, true);
    }
    wait_for_stream(h, HID_CMD_SETTINGS_READ);
}

static void cmd_hardware_revision(struct hid_cmd *h)
{
    struct hid_cmd_version_info info;
    char text[24];

    h->hal.version_info(h->hal.ctx, &info);
    (void)fmt_snprintf(text, sizeof text, "%03u\t\t%03u", (unsigned)info.hardware_revision,
                   (unsigned)info.hardware_revision - 1u);
    send_status(h, HID_REPLY_ACK, text);
    end_command(h);
}

static void cmd_netinfo(struct hid_cmd *h)
{
    size_t len;

    if (!tx_idle(h)) {
        logf_(h, "usb: network info not sent, send queue busy");
        return;
    }
    memset(h->netinfo, 0, sizeof h->netinfo);
    len = h->hal.netinfo_text(h->hal.ctx, (char *)h->netinfo, HID_CMD_NETINFO_CAP);
    if (len > HID_CMD_NETINFO_CAP) {
        len = HID_CMD_NETINFO_CAP;
    }
    tx_arm(h, HID_TX_NETINFO, len);
    send_bulk_header(h, HID_REPLY_ACK, (uint16_t)len, false);
    wait_for_stream(h, HID_CMD_NETINFO);
}

static void cmd_terminal_mode(struct hid_cmd *h, uint8_t arg)
{
    if (arg == TERMINAL_ENTER) {
        logf_(h, "usb: terminal mode on");
        h->terminal_ticks = HID_CMD_TERMINAL_TICKS;
        h->hal.terminal_attach(h->hal.ctx, true);
        send_status(h, HID_REPLY_ACK, NULL);
    } else if (arg == TERMINAL_LEAVE) {
        logf_(h, "usb: terminal mode off");
        h->terminal_ticks = 0;
        h->hal.terminal_attach(h->hal.ctx, false);
        send_status(h, HID_REPLY_ACK, NULL);
    } else {
        send_status(h, HID_REPLY_NAK, NULL);
    }
    end_command(h);
}

static void cmd_terminal_input(struct hid_cmd *h, uint8_t byte)
{
    if (h->terminal_ticks == 0) {
        send_status(h, HID_REPLY_NAK, NULL);
        end_command(h);
        return;
    }
    h->terminal_ticks = HID_CMD_TERMINAL_TICKS;
    send_status(h, HID_REPLY_ACK, NULL);
    {
        uint16_t next = (uint16_t)(h->in_wr + 1);
        if (next >= HID_CMD_TERMINAL_IN_SLOTS) {
            next = 0;
        }
        if (next != h->in_rd) {   /* full: the byte is dropped silently */
            h->in_wr = next;
            h->in_ring[next] = byte;
        }
    }
    end_command(h);
}

static void cmd_terminal_output(struct hid_cmd *h)
{
    uint8_t report[PACKET] = {0};
    size_t n = 0;

    if (h->terminal_ticks == 0) {
        send_status(h, HID_REPLY_NAK, NULL);
        end_command(h);
        return;
    }
    report[0] = HID_REPLY_ACK;
    while (h->out_rd != h->out_wr && n < HID_CMD_TERMINAL_POLL_MAX) {
        uint16_t next = (uint16_t)(h->out_rd + 1);
        if (next >= HID_CMD_TERMINAL_OUT_SLOTS) {
            next = 0;
        }
        h->out_rd = next;
        report[1 + n++] = h->out_ring[next];
    }
    send(h, report);
    end_command(h);
}

static void cmd_factory_defaults(struct hid_cmd *h)
{
    const uint8_t *image = h->hal.settings_image(h->hal.ctx);

    send_status(h, HID_REPLY_ACK, NULL);
    logf_(h, "usb: restoring factory defaults, restarting");
    h->hal.select_profile(h->hal.ctx, 0);
    /* Argument 2 of the factory defaults is the "Program mode" byte. */
    h->hal.factory_defaults(h->hal.ctx, image[settings_off_device_type], image[SETTING_OFFSET_MODE]);
    h->hal.reset_after(h->hal.ctx, HID_CMD_RESET_DELAY_MS, HID_RESET_DEFAULTS);
    end_command(h);
}

static void cmd_profile_table(struct hid_cmd *h)
{
    if (tx_idle(h)) {
        send_bulk_header(h, HID_REPLY_ACK, HID_CMD_PROFILE_TABLE_LEN, true);
        tx_arm(h, HID_TX_PROFILE_TABLE, HID_CMD_PROFILE_TABLE_LEN);   /* 0xc0 padded bytes */
    }
    wait_for_stream(h, HID_CMD_PROFILE_TABLE);
}

static void cmd_profile_select(struct hid_cmd *h, uint8_t profile)
{
    if (profile > HID_CMD_PROFILE_MAX) {
        send_status(h, HID_REPLY_NAK, NULL);
    } else {
        logf_(h, "usb: profile %u selected, restarting", (unsigned)profile);
        send_status(h, HID_REPLY_ACK, NULL);
        h->hal.select_profile(h->hal.ctx, profile);
        h->hal.reset_after(h->hal.ctx, HID_CMD_RESET_DELAY_MS, HID_RESET_PROFILE);
    }
    end_command(h);
}

static const char *security_name(uint8_t security)
{
    static const char *const names[] = {"Open", "WPA", "WPA2", "WEP"};
    return security < 4 ? names[security] : "";   /* unknown value: empty name */
}

static void cmd_wifi_scan(struct hid_cmd *h, uint8_t index)
{
    struct wifi_scan_entry entry;
    uint8_t type = HID_REPLY_ACK;
    uint16_t len = 0;

    if (index > HID_CMD_SCAN_MAX_INDEX) {
        type = HID_REPLY_SCAN_INDEX;
    } else if (index == 0 && h->hal.wifi_scan_start(h->hal.ctx) < 0) {
        type = HID_REPLY_SCAN_FAILED;
    } else if (index < WIFI_SCAN_MAX && h->hal.wifi_scan_entry(h->hal.ctx, index, &entry)) {
        char text[HID_CMD_SCAN_TEXT_CAP];
        int n;
        entry.ssid[WIFI_SSID_CAP - 1] = '\0';
        n = fmt_snprintf(text, sizeof text, "%s\t%s\t-%udBm\t%u\t", entry.ssid,
                         security_name(entry.security), (unsigned)entry.rssi_magnitude,
                         (unsigned)entry.channel);
        /* "ssid\tsec\trssi\tch\t" plus its NUL: the reply length counts exactly these bytes. */
        size_t data_len = (size_t)n + 1;
        if (n > 0 && data_len <= sizeof h->scan) {
            memset(h->scan, 0, sizeof h->scan);
            memcpy(h->scan, text, data_len);
            len = round_up_packet(data_len);
            if (tx_idle(h)) {
                tx_arm(h, HID_TX_SCAN, data_len);
            }
        }
    }
    send_bulk_header(h, type, len, true);
    wait_for_stream(h, HID_CMD_WIFI_SCAN);
}

void hid_cmd_poll(struct hid_cmd *h)
{
    const uint8_t *r = h->report;
    const uint8_t *payload;
    size_t payload_len;
    uint8_t op;

    if (!h->pending) {
        return;
    }
    const uint8_t inverse_of_op = (uint8_t)(r[3] ^ 0xffu);

    if (r[0] == HID_CMD_MAGIC0 && r[1] == HID_CMD_MAGIC1 && r[2] == inverse_of_op && r[2] != 0) {
        h->remaining = le32(r + 4);
        op = r[2];
        payload = r + HID_CMD_HEADER_LEN;
        payload_len = HID_CMD_FIRST_PAYLOAD;
    } else {
        op = h->state;
        payload = r;
        payload_len = PACKET;
    }

    switch (op) {
    case HID_CMD_FIRMWARE_UPLOAD:
    case HID_CMD_SETTINGS_WRITE:
        cmd_upload(h, (enum hid_cmd_opcode)op, payload, payload_len);
        break;
    case HID_CMD_VERSION: cmd_version(h); break;
    case HID_CMD_SETTINGS_READ: cmd_settings_read(h); break;
    case HID_CMD_HARDWARE_REVISION: cmd_hardware_revision(h); break;
    case HID_CMD_NETINFO: cmd_netinfo(h); break;
    case HID_CMD_TERMINAL_MODE: cmd_terminal_mode(h, payload[0]); break;
    case HID_CMD_TERMINAL_INPUT: cmd_terminal_input(h, payload[0]); break;
    case HID_CMD_TERMINAL_OUTPUT: cmd_terminal_output(h); break;
    case HID_CMD_FACTORY_DEFAULTS: cmd_factory_defaults(h); break;
    case HID_CMD_PROFILE_TABLE: cmd_profile_table(h); break;
    case HID_CMD_PROFILE_SELECT: cmd_profile_select(h, payload[0]); break;
    case HID_CMD_WIFI_SCAN: cmd_wifi_scan(h, payload[0]); break;
    default: break;   /* unknown opcode: no reply, state unchanged */
    }

    h->pending = false;
    if (h->remaining == 0 && (op == HID_CMD_FIRMWARE_UPLOAD || op == HID_CMD_SETTINGS_WRITE)) {
        finish_upload(h, (enum hid_cmd_opcode)op);
    }
}

void hid_cmd_tick_100ms(struct hid_cmd *h)
{
    if (h->timeout != 0 && --h->timeout == 0) {
        if (h->staging_open) {
            h->staging_open = false;
            h->hal.staging_end(staging_ctx(h));
        }
        reset_upload(h);
        if (h->state == HID_CMD_FIRMWARE_UPLOAD) {
            send_status(h, HID_REPLY_NAK, NULL);
        }
        h->state = HID_CMD_NONE;
        tx_cancel(h);
    }
    if (h->terminal_ticks != 0 && --h->terminal_ticks == 0) {
        logf_(h, "usb: terminal mode off after a timeout");
        h->hal.terminal_attach(h->hal.ctx, false);
    }
}

int hid_cmd_terminal_getc(struct hid_cmd *h)
{
    uint16_t next;

    if (h->in_rd == h->in_wr) {
        return -1;
    }
    next = (uint16_t)(h->in_rd + 1);
    if (next >= HID_CMD_TERMINAL_IN_SLOTS) {
        next = 0;
    }
    h->in_rd = next;
    return h->in_ring[next];
}

bool hid_cmd_terminal_putc(struct hid_cmd *h, uint8_t c)
{
    uint16_t next = (uint16_t)(h->out_wr + 1);

    if (next >= HID_CMD_TERMINAL_OUT_SLOTS) {
        next = 0;
    }
    if (next == h->out_rd) {
        return false;
    }
    h->out_ring[next] = c;
    h->out_wr = next;
    return true;
}
