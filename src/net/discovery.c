/* SPDX-License-Identifier: GPL-3.0-or-later */
/* UDP discovery / config responder. */
#include "net/discovery.h"
#include "util/fmt.h"
#include "util/ipv4.h"

#include <string.h>

enum { MAGIC_LEN = 4, LIST_START = 5 };

static const uint8_t magic[MAGIC_LEN] = {0xA1, 0xB2, 0xC3, 0xD4};

enum ack_kind { ACK_SCAN = 1, ACK_CONFIG = 2, ACK_REFUSED = 3 };

static const char *const ack_names[] = {NULL, "ScanAck", "ConfAck", "ConfNack"};

static bool equals_nocase(const char *a, const char *b)
{
    for (; *a != '\0' && *b != '\0'; ++a, ++b) {
        char ca = (*a >= 'a' && *a <= 'z') ? (char)(*a - 'a' + 'A') : *a;
        char cb = (*b >= 'a' && *b <= 'z') ? (char)(*b - 'a' + 'A') : *b;
        if (ca != cb) {
            return false;
        }
    }
    return *a == *b;
}

static size_t bounded_len(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n] != '\0') {
        ++n;
    }
    return n;
}

/* First value whose key equals `key`; strings are positional pairs and every terminator
 * must lie inside the datagram. */
static const char *find_value(const char *buf, size_t end, const char *key)
{
    size_t pos = LIST_START;
    while (pos < end) {
        const char *k = buf + pos;
        size_t klen = bounded_len(k, end - pos);
        size_t vpos = pos + klen + 1;
        if (vpos >= end) {
            return NULL;
        }
        const char *v = buf + vpos;
        size_t vlen = bounded_len(v, end - vpos);
        if (vpos + vlen >= end) {
            return NULL;
        }
        if (strcmp(k, key) == 0) {
            return v;
        }
        pos = vpos + vlen + 1;
    }
    return NULL;
}

static bool ip_is_assignable(const uint8_t ip[4])
{
    const bool zero = (ip[0] | ip[1] | ip[2] | ip[3]) == 0;
    return !zero && ip[0] < 224;
}

static void send_reply(struct discovery *d, enum ack_kind kind, uint16_t dst_port)
{
    uint8_t reply[DISCOVERY_REPLY_MAX];
    const struct discovery_settings *s = &d->settings;
    memcpy(reply, magic, MAGIC_LEN);
    int n = fmt_snprintf((char *)reply + MAGIC_LEN, sizeof reply - MAGIC_LEN,
                     "|Cmd=%s|Dev=RRC-1258|Ver=%s|Typ=%s|Ser=%lu|IP=%u.%u.%u.%u|DHCP=%u|WP=%u|",
                     ack_names[kind], d->fw_version, s->control_panel ? "Control" : "Radio",
                     (unsigned long)s->serial, (unsigned)s->ip[0], (unsigned)s->ip[1],
                     (unsigned)s->ip[2], (unsigned)s->ip[3], (unsigned)s->dhcp,
                     (unsigned)s->web_port);
    if (n < 0 || (size_t)n >= sizeof reply - MAGIC_LEN) {
        return;
    }
    (void)d->hal.send_broadcast(d->hal.ctx, reply, MAGIC_LEN + (size_t)n, dst_port);
}

static bool identity_matches(const struct discovery *d, const char *buf, size_t end)
{
    const char *dev = find_value(buf, end, "Dev");
    const char *ser = find_value(buf, end, "Ser");
    char own[16];
    if (dev == NULL || strcmp(dev, "RRC-1258") != 0 || ser == NULL) {
        return false;
    }
    (void)fmt_snprintf(own, sizeof own, "%u", (unsigned)d->settings.serial);
    return strcmp(ser, own) == 0;
}

static bool apply_address(const char *buf, size_t end, const char *key, uint8_t dst[4],
                          bool check_assignable)
{
    const char *v = find_value(buf, end, key);
    uint8_t ip[4];
    if (v == NULL || !ipv4_parse(v, ip) || (check_assignable && !ip_is_assignable(ip))) {
        return false;
    }
    memcpy(dst, ip, 4);
    return true;
}

static enum discovery_result handle_config(struct discovery *d, const char *buf, size_t end,
                                           uint16_t src_port)
{
    struct discovery_settings next = d->settings;
    const char *dhcp = find_value(buf, end, "DHCP");
    bool changed = false;

    if (!d->allow_config || !identity_matches(d, buf, end)) {
        return DISCOVERY_IGNORED;
    }
    changed |= apply_address(buf, end, "IP", next.ip, true);
    changed |= apply_address(buf, end, "GW", next.gateway, false);
    changed |= apply_address(buf, end, "NM", next.netmask, false);
    changed |= apply_address(buf, end, "DNS", next.dns, false);
    if (dhcp != NULL && (strcmp(dhcp, "0") == 0 || strcmp(dhcp, "1") == 0)) {
        next.dhcp = (uint8_t)(dhcp[0] - '0');
        changed = true;
    }

    if (!changed || !d->hal.store_settings(d->hal.ctx, &next)) {
        send_reply(d, ACK_REFUSED, src_port);
        return DISCOVERY_CONFIG_REFUSED;
    }
    d->settings = next;
    send_reply(d, ACK_CONFIG, src_port);
    d->hal.reboot(d->hal.ctx, DISCOVERY_REBOOT_DELAY_MS, DISCOVERY_REBOOT_REASON);
    return DISCOVERY_CONFIG_APPLIED;
}

void discovery_init(struct discovery *d, const struct discovery_settings *settings,
                    const char *fw_version, const struct discovery_hal *hal)
{
    d->settings = *settings;
    d->fw_version = fw_version;
    d->allow_config = false;
    d->hal = *hal;
}

enum discovery_result discovery_receive(struct discovery *d, const uint8_t *data, size_t len,
                                        uint16_t src_port)
{
    char buf[DISCOVERY_RX_MAX];
    const char *cmd;

    if (len < LIST_START || len > sizeof buf || memcmp(data, magic, MAGIC_LEN) != 0) {
        return DISCOVERY_IGNORED;
    }
    memcpy(buf, data, len);
    for (size_t i = MAGIC_LEN; i < len; ++i) {
        if (buf[i] == '|' || buf[i] == '=') {
            buf[i] = '\0';
        }
    }

    cmd = find_value(buf, len, "Cmd");
    if (cmd == NULL) {
        return DISCOVERY_IGNORED;
    }
    if (equals_nocase(cmd, "Scan")) {
        send_reply(d, ACK_SCAN, src_port);
        return DISCOVERY_SCAN_ANSWERED;
    }
    if (equals_nocase(cmd, "Config")) {
        return handle_config(d, buf, len, src_port);
    }
    return DISCOVERY_IGNORED;
}
