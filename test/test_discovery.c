/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for discovery.c: request parsing, reply bytes against optional reference vectors, Config rules and the security policy. */
#include <stdarg.h>
#include <stdio.h>

#include "fw_discovery_vectors.h"
#include "net/discovery.h"
#include "test.h"

struct fake {
    uint8_t sent[4][DISCOVERY_REPLY_MAX + 8];
    size_t sent_len[4];
    uint16_t sent_port[4];
    int sent_count;
    int store_count;
    bool store_ok;
    struct discovery_settings stored;
    int reboot_count;
    uint32_t reboot_delay;
    uint8_t reboot_reason;
    int order[8];
    int order_count;
};

enum { EV_SEND = 1, EV_STORE, EV_REBOOT };

static bool fake_send(void *ctx, const uint8_t *data, size_t len, uint16_t port)
{
    struct fake *f = ctx;
    if (f->sent_count < 4) {
        memcpy(f->sent[f->sent_count], data, len);
        f->sent_len[f->sent_count] = len;
        f->sent_port[f->sent_count] = port;
    }
    ++f->sent_count;
    f->order[f->order_count++] = EV_SEND;
    return true;
}

static bool fake_store(void *ctx, const struct discovery_settings *s)
{
    struct fake *f = ctx;
    ++f->store_count;
    f->order[f->order_count++] = EV_STORE;
    if (f->store_ok) {
        f->stored = *s;
    }
    return f->store_ok;
}

static void fake_reboot(void *ctx, uint32_t delay_ms, uint8_t reason)
{
    struct fake *f = ctx;
    ++f->reboot_count;
    f->reboot_delay = delay_ms;
    f->reboot_reason = reason;
    f->order[f->order_count++] = EV_REBOOT;
}

static void setup(struct discovery *d, struct fake *f, bool panel)
{
    struct discovery_settings s = {
        .serial = 4242, .ip = {192, 168, 1, 50}, .netmask = {255, 255, 255, 0},
        .gateway = {192, 168, 1, 1}, .dns = {8, 8, 8, 8}, .dhcp = 0, .web_port = 80,
        .control_panel = panel};
    struct discovery_hal hal = {f, fake_send, fake_store, fake_reboot};
    memset(f, 0, sizeof *f);
    f->store_ok = true;
    discovery_init(d, &s, "2.95", &hal);
}

/* Build a request: magic, one separator, then the text as given. */
static size_t request(uint8_t *out, const char *text)
{
    static const uint8_t magic[4] = {0xA1, 0xB2, 0xC3, 0xD4};
    size_t n = strlen(text);
    memcpy(out, magic, 4);
    out[4] = '|';
    memcpy(out + 5, text, n);
    return 5 + n;
}

static enum discovery_result send_text(struct discovery *d, const char *text, uint16_t port)
{
    uint8_t buf[DISCOVERY_RX_MAX];
    return discovery_receive(d, buf, request(buf, text), port);
}

/* Reference discovery reply formatter using the optional vector format string. */
static size_t oracle_reply(uint8_t *out, const char *ack, const char *ver, const char *typ,
                           unsigned long ser, const unsigned ip[4], unsigned dhcp, unsigned wp)
{
    out[0] = 0xA1; out[1] = 0xB2; out[2] = 0xC3; out[3] = 0xD4;
    int n = sprintf((char *)out + 4, FW_DISC_REPLY_FMT, ack, ver, typ, ser, ip[0], ip[1], ip[2],
                    ip[3], dhcp, wp);
    return 4 + (size_t)n;
}

static void test_constants_match_reference(void)
{
    CHECK_EQ_INT(FW_DISC_PORT, DISCOVERY_PORT);
    CHECK_EQ_INT(FW_DISC_REPLY_SIZE, DISCOVERY_REPLY_MAX);
    CHECK_EQ_INT(FW_DISC_REBOOT_DELAY_MS, DISCOVERY_REBOOT_DELAY_MS);
    CHECK_EQ_INT(FW_DISC_REBOOT_REASON, DISCOVERY_REBOOT_REASON);
    CHECK_EQ_INT(0xa1b2c3d4u, FW_DISC_MAGIC_LE);
}

static void test_scan_reply_bytes(void)
{
    struct discovery d;
    struct fake f;
    uint8_t expect[DISCOVERY_REPLY_MAX];
    const unsigned ip[4] = {192, 168, 1, 50};
    setup(&d, &f, true);
    CHECK_EQ_INT(DISCOVERY_SCAN_ANSWERED, send_text(&d, "Cmd=" FW_DISC_VAL_SCAN "|", 5555));
    CHECK_EQ_INT(1, f.sent_count);
    CHECK_EQ_INT(5555, f.sent_port[0]);
    size_t n = oracle_reply(expect, FW_DISC_ACK_1, "2.95", FW_DISC_TYP_CONTROL, 4242, ip, 0, 80);
    CHECK_EQ_INT(n, f.sent_len[0]);
    CHECK(memcmp(expect, f.sent[0], n) == 0);
    {
        char text[DISCOVERY_REPLY_MAX] = {0};
        memcpy(text, f.sent[0] + 4, f.sent_len[0] - 4);
        CHECK_EQ_STR("|Cmd=ScanAck|Dev=RRC-1258|Ver=2.95|Typ=Control|Ser=4242|IP=192.168.1.50|DHCP=0|WP=80|",
                     text);
    }
    /* radio unit, case-insensitive Cmd value, '=' / '|' are interchangeable */
    setup(&d, &f, false);
    CHECK_EQ_INT(DISCOVERY_SCAN_ANSWERED, send_text(&d, "Cmd|sCaN|", 1));
    n = oracle_reply(expect, FW_DISC_ACK_1, "2.95", FW_DISC_TYP_RADIO, 4242, ip, 0, 80);
    CHECK_EQ_INT(n, f.sent_len[0]);
    CHECK(memcmp(expect, f.sent[0], n) == 0);
}

static void test_request_rules(void)
{
    struct discovery d;
    struct fake f;
    uint8_t buf[DISCOVERY_RX_MAX];
    setup(&d, &f, false);
    /* last value needs a delimiter inside the datagram */
    CHECK_EQ_INT(DISCOVERY_IGNORED, send_text(&d, "Cmd=Scan", 1));
    /* key names are case sensitive */
    CHECK_EQ_INT(DISCOVERY_IGNORED, send_text(&d, "cmd=Scan|", 1));
    /* a value in key position does not match */
    CHECK_EQ_INT(DISCOVERY_IGNORED, send_text(&d, "X=Cmd|Y=Scan|", 1));
    /* first matching key wins */
    CHECK_EQ_INT(DISCOVERY_SCAN_ANSWERED, send_text(&d, "Cmd=Scan|Cmd=Config|", 1));
    /* other keys before it are skipped */
    CHECK_EQ_INT(DISCOVERY_SCAN_ANSWERED, send_text(&d, "A=1|B=2|Cmd=Scan|", 1));
    /* unknown command, missing Cmd */
    CHECK_EQ_INT(DISCOVERY_IGNORED, send_text(&d, "Cmd=Reboot|", 1));
    CHECK_EQ_INT(DISCOVERY_IGNORED, send_text(&d, "Dev=RRC-1258|", 1));
    /* bad magic, too short, too long */
    size_t n = request(buf, "Cmd=Scan|");
    buf[0] = 0xA2;
    CHECK_EQ_INT(DISCOVERY_IGNORED, discovery_receive(&d, buf, n, 1));
    n = request(buf, "Cmd=Scan|");
    CHECK_EQ_INT(DISCOVERY_IGNORED, discovery_receive(&d, buf, 4, 1));
    CHECK_EQ_INT(DISCOVERY_IGNORED, discovery_receive(&d, buf, 0, 1));
    CHECK_EQ_INT(DISCOVERY_IGNORED, discovery_receive(&d, buf, 5, 1));
    {
        uint8_t big[DISCOVERY_RX_MAX + 1];
        memcpy(big, buf, 5);
        memset(big + 5, 'a', sizeof big - 5);
        CHECK_EQ_INT(DISCOVERY_IGNORED, discovery_receive(&d, big, sizeof big, 1));
    }
    CHECK_EQ_INT(0, f.reboot_count);
}

static void test_config_applies_and_reboots(void)
{
    struct discovery d;
    struct fake f;
    uint8_t expect[DISCOVERY_REPLY_MAX];
    const unsigned ip[4] = {10, 0, 0, 7};
    setup(&d, &f, false);
    d.allow_config = true;
    CHECK_EQ_INT(DISCOVERY_CONFIG_APPLIED,
                 send_text(&d, "Cmd=Config|Dev=RRC-1258|Ser=4242|IP=10.0.0.7|GW=10.0.0.1|NM=255.255.0.0|"
                               "DNS=1.1.1.1|DHCP=1|", 777));
    CHECK(memcmp(d.settings.ip, (uint8_t[]){10, 0, 0, 7}, 4) == 0);
    CHECK(memcmp(d.settings.gateway, (uint8_t[]){10, 0, 0, 1}, 4) == 0);
    CHECK(memcmp(d.settings.netmask, (uint8_t[]){255, 255, 0, 0}, 4) == 0);
    CHECK(memcmp(d.settings.dns, (uint8_t[]){1, 1, 1, 1}, 4) == 0);
    CHECK_EQ_INT(1, d.settings.dhcp);
    CHECK(memcmp(&f.stored, &d.settings, sizeof d.settings) == 0);
    /* store, then reply, then reboot */
    CHECK_EQ_INT(3, f.order_count);
    CHECK_EQ_INT(EV_STORE, f.order[0]);
    CHECK_EQ_INT(EV_SEND, f.order[1]);
    CHECK_EQ_INT(EV_REBOOT, f.order[2]);
    CHECK_EQ_INT(500, f.reboot_delay);
    CHECK_EQ_INT(0x11, f.reboot_reason);
    CHECK_EQ_INT(777, f.sent_port[0]);
    size_t n = oracle_reply(expect, FW_DISC_ACK_2, "2.95", FW_DISC_TYP_RADIO, 4242, ip, 1, 80);
    CHECK_EQ_INT(n, f.sent_len[0]);
    CHECK(memcmp(expect, f.sent[0], n) == 0);
}

static void test_config_partial_and_dhcp_only(void)
{
    struct discovery d;
    struct fake f;
    setup(&d, &f, false);
    d.allow_config = true;
    /* bad IP is skipped, the valid GW still applies */
    CHECK_EQ_INT(DISCOVERY_CONFIG_APPLIED,
                 send_text(&d, "Cmd=config|Dev=RRC-1258|Ser=4242|IP=300.1.1.1|GW=192.168.1.254|", 1));
    CHECK(memcmp(d.settings.ip, (uint8_t[]){192, 168, 1, 50}, 4) == 0);
    CHECK(memcmp(d.settings.gateway, (uint8_t[]){192, 168, 1, 254}, 4) == 0);
    /* DHCP alone is a valid change */
    setup(&d, &f, false);
    d.allow_config = true;
    CHECK_EQ_INT(DISCOVERY_CONFIG_APPLIED, send_text(&d, "Cmd=Config|Dev=RRC-1258|Ser=4242|DHCP=1|", 1));
    CHECK_EQ_INT(1, d.settings.dhcp);
}

static void test_config_nack(void)
{
    struct discovery d;
    struct fake f;
    uint8_t expect[DISCOVERY_REPLY_MAX];
    const unsigned ip[4] = {192, 168, 1, 50};
    setup(&d, &f, false);
    d.allow_config = true;
    CHECK_EQ_INT(DISCOVERY_CONFIG_REFUSED,
                 send_text(&d, "Cmd=Config|Dev=RRC-1258|Ser=4242|IP=bogus|DHCP=7|", 9));
    CHECK_EQ_INT(0, f.reboot_count);
    CHECK_EQ_INT(0, f.store_count);
    size_t n = oracle_reply(expect, FW_DISC_ACK_3, "2.95", FW_DISC_TYP_RADIO, 4242, ip, 0, 80);
    CHECK_EQ_INT(n, f.sent_len[0]);
    CHECK(memcmp(expect, f.sent[0], n) == 0);
    /* nothing at all to change */
    f.sent_count = 0;
    CHECK_EQ_INT(DISCOVERY_CONFIG_REFUSED, send_text(&d, "Cmd=Config|Dev=RRC-1258|Ser=4242|", 9));
    /* non-numeric DHCP does not switch DHCP off */
    d.settings.dhcp = 1;
    CHECK_EQ_INT(DISCOVERY_CONFIG_REFUSED, send_text(&d, "Cmd=Config|Dev=RRC-1258|Ser=4242|DHCP=abc|", 9));
    CHECK_EQ_INT(1, d.settings.dhcp);
    /* a failing store leaves the live settings alone */
    f.store_ok = false;
    CHECK_EQ_INT(DISCOVERY_CONFIG_REFUSED, send_text(&d, "Cmd=Config|Dev=RRC-1258|Ser=4242|IP=1.2.3.4|", 9));
    CHECK(memcmp(d.settings.ip, (uint8_t[]){192, 168, 1, 50}, 4) == 0);
    CHECK_EQ_INT(0, f.reboot_count);
}

static void test_config_identity_and_policy(void)
{
    struct discovery d;
    struct fake f;
    setup(&d, &f, false);
    /* disabled by default, even with the right serial */
    CHECK_EQ_INT(DISCOVERY_IGNORED, send_text(&d, "Cmd=Config|Dev=RRC-1258|Ser=4242|IP=1.2.3.4|", 1));
    d.allow_config = true;
    CHECK_EQ_INT(DISCOVERY_IGNORED, send_text(&d, "Cmd=Config|Dev=RRC-1258|Ser=4243|IP=1.2.3.4|", 1));
    CHECK_EQ_INT(DISCOVERY_IGNORED, send_text(&d, "Cmd=Config|Dev=RRC-1258|Ser=04242|IP=1.2.3.4|", 1));
    CHECK_EQ_INT(DISCOVERY_IGNORED, send_text(&d, "Cmd=Config|Dev=rrc-1258|Ser=4242|IP=1.2.3.4|", 1));
    CHECK_EQ_INT(DISCOVERY_IGNORED, send_text(&d, "Cmd=Config|Ser=4242|IP=1.2.3.4|", 1));
    CHECK_EQ_INT(DISCOVERY_IGNORED, send_text(&d, "Cmd=Config|Dev=RRC-1258|IP=1.2.3.4|", 1));
    CHECK_EQ_INT(0, f.sent_count);
    CHECK_EQ_INT(0, f.reboot_count);
    CHECK(memcmp(d.settings.ip, (uint8_t[]){192, 168, 1, 50}, 4) == 0);
}

static void test_ip_assignability(void)
{
    struct discovery d;
    struct fake f;
    static const char *const bad_ip[] = {"0.0.0.0", "224.0.0.1", "255.255.255.255"};
    for (size_t i = 0; i < 3; ++i) {
        char text[128];
        setup(&d, &f, false);
        d.allow_config = true;
        (void)snprintf(text, sizeof text, "Cmd=Config|Dev=RRC-1258|Ser=4242|IP=%s|", bad_ip[i]);
        CHECK_EQ_INT(DISCOVERY_CONFIG_REFUSED, send_text(&d, text, 1));
    }
}

int main(void)
{
    RUN(test_constants_match_reference);
    RUN(test_scan_reply_bytes);
    RUN(test_request_rules);
    RUN(test_config_applies_and_reboots);
    RUN(test_config_partial_and_dhcp_only);
    RUN(test_config_nack);
    RUN(test_config_identity_and_policy);
    RUN(test_ip_assignability);
    return test_report("discovery");
}
