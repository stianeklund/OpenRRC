/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "net/wifi.h"
#include "fake_wifi_module.h"
#include "test.h"

static void selection(void)
{
    struct wifi_scan_entry entries[3] = {{.ssid="other"}, {.ssid="b"}, {.ssid="a"}};
    struct wifi_config slots[WIFI_SLOTS] = {{.ssid="a"}, {.ssid="b"}, {.ssid="b"}};
    struct wifi_match m = {0};
    CHECK(wifi_select_network(entries, 3, slots, &m));
    CHECK_EQ_INT(1, m.scan_index); CHECK_EQ_INT(1, m.slot_index);
    memset(entries[1].ssid, 'x', sizeof entries[1].ssid);
    CHECK(wifi_select_network(entries, 3, slots, &m));
    CHECK_EQ_INT(2, m.scan_index); CHECK_EQ_INT(0, m.slot_index);
    CHECK(!wifi_select_network(entries, WIFI_SCAN_MAX+1, slots, &m));
    CHECK(!wifi_select_network(NULL, 1, slots, &m));
    CHECK(!wifi_select_network(NULL, 0, slots, &m));
}
static void periodic(void)
{
    struct wifi_periodic t = {0};
    for (int n=0; n<29; ++n) CHECK_EQ_INT(WIFI_ACTION_NONE, wifi_periodic_step(&t, 1));
    CHECK_EQ_INT(WIFI_ACTION_JOIN, wifi_periodic_step(&t, 1));
    for (int n=0; n<29; ++n) (void)wifi_periodic_step(&t, 2);
    CHECK_EQ_INT(WIFI_ACTION_CHECK_LINK, wifi_periodic_step(&t, 2));
    CHECK_EQ_INT(WIFI_ACTION_NONE, wifi_periodic_step(NULL, 1));
}

static const uint8_t LOADER_A[16] = {1, 2, 3, 4};
static const uint8_t LOADER_B[8] = {9};
static const uint8_t MAIN_IMG[12] = {7, 7, 7};
static const struct wifi_fw_segment LOADER[2] = {{0x100, LOADER_A, sizeof LOADER_A}, {0x2014010, LOADER_B, sizeof LOADER_B}};
static const struct wifi_firmware FIRMWARE = {LOADER, 2, {0x0200f800u, MAIN_IMG, sizeof MAIN_IMG}};

struct rig {
    struct fake_wifi mod;
    struct wifi_hal hal;
    struct wifi_driver drv;
    struct wifi_config slots[WIFI_SLOTS];
    uint8_t scan[WIFI_PAYLOAD_MAX];
    char log[256];
};

static struct rig *log_rig;
static void rig_log(void *ctx, uint8_t tag, const char *text)
{
    (void)tag;
    (void)ctx;
    strncat(log_rig->log, text, sizeof log_rig->log - strlen(log_rig->log) - 1);
}

static void net(struct fake_wifi *f, int i, uint8_t ch, uint8_t sec, uint8_t rssi, const char *ssid)
{
    f->nets[i].channel = ch;
    f->nets[i].security = sec;
    f->nets[i].rssi = rssi;
    snprintf(f->nets[i].ssid, sizeof f->nets[i].ssid, "%s", ssid);
    f->net_count = (uint32_t)i + 1u;
}

static void rig_init(struct rig *r, bool resident)
{
    memset(r, 0, sizeof *r);
    r->mod.alive = true;
    r->mod.main_address = FIRMWARE.main.address;
    r->mod.resident = resident;
    r->mod.booted = resident;
    r->mod.link = 1;
    memcpy(r->mod.mac, "\x02\x11\x22\x33\x44\x55", 6);
    net(&r->mod, 0, 1, WIFI_SECURITY_OPEN, 80, "cafe");
    net(&r->mod, 1, 6, WIFI_SECURITY_WPA2, 55, "home");
    net(&r->mod, 2, 11, WIFI_SECURITY_WEP, 70, "old");
    snprintf(r->mod.join_ssid, sizeof r->mod.join_ssid, "home");
    snprintf(r->mod.join_psk, sizeof r->mod.join_psk, "secret");
    snprintf(r->slots[3].ssid, WIFI_SSID_CAP, "home");
    snprintf(r->slots[3].psk, WIFI_SSID_CAP, "secret");
    r->hal = fake_hal(&r->mod);
    r->hal.log = rig_log;
    log_rig = r;
    wifi_driver_setup(&r->drv, &r->hal, &FIRMWARE, resident);
    r->drv.scan_buf = r->scan;
}

/* Console lines of the Wi-Fi start: the resident probe (board revision <= 6) reports either way; a cold start prints only the firmware
 * version; with no module at all a revision <= 6 board prints "module not running" and a newer board nothing. */
static void start_console_lines(void)
{
    static struct rig r;
    rig_init(&r, true);
    CHECK(wifi_driver_start(&r.drv));
    CHECK_EQ_STR("wifi: module already running\n", r.log);

    rig_init(&r, true);
    r.mod.alive = false;
    CHECK(!wifi_driver_start(&r.drv));
    CHECK_EQ_STR("wifi: module not running, loading its firmware\n", r.log);
    CHECK(r.mod.reset_ms >= 30);

    rig_init(&r, false);
    r.mod.alive = false;
    CHECK(!wifi_driver_start(&r.drv));
    CHECK_EQ_STR("", r.log);

    rig_init(&r, false);
    CHECK(wifi_driver_start(&r.drv));
    CHECK_EQ_STR("wifi: module firmware fw1.0\n", r.log);

    rig_init(&r, false);
    r.drv.scan_buf = NULL;
    CHECK(wifi_driver_start(&r.drv));
    CHECK_EQ_INT(-1, wifi_driver_scan(&r.drv));
}

static void transport(void)
{
    struct rig r;
    rig_init(&r, false);
    r.mod.booted = true;
    CHECK_EQ_INT(WIFI_OK, wifi_spi_ping(&r.hal));
    r.mod.nacks = 3;
    CHECK_EQ_INT(WIFI_OK, wifi_spi_handshake(&r.hal, WIFI_OP_WRITE_BLOCK, 4));
    CHECK_EQ_INT(0, r.mod.nacks);
    r.mod.phase = PH_IDLE;
    r.mod.reject = true;
    CHECK_EQ_INT(WIFI_ERR_REJECTED, wifi_spi_handshake(&r.hal, WIFI_OP_READ_BLOCK, 0));
    r.mod.reject = false;
    r.mod.alive = false;
    CHECK_EQ_INT(WIFI_ERR_TIMEOUT, wifi_spi_handshake(&r.hal, WIFI_OP_READ_BLOCK, 0));
    CHECK_EQ_INT(WIFI_ERR_TIMEOUT, wifi_spi_ping(&r.hal));
    CHECK_EQ_INT(WIFI_ERR_ARG, wifi_spi_read_block(&r.hal, NULL, 4));
    CHECK_EQ_INT(WIFI_ERR_ARG, wifi_spi_write_block(&r.hal, 4, NULL, 4));
    CHECK_EQ_INT(0, (long long)(wifi_spi_pad4(0)));
    CHECK_EQ_INT(4, (long long)(wifi_spi_pad4(1)));
    CHECK_EQ_INT(72, (long long)(wifi_spi_pad4(70)));
    r.mod.alive = true;
    r.mod.phase = PH_IDLE;
    CHECK_EQ_INT(WIFI_ERR_TIMEOUT, wifi_spi_wait_ready(&r.hal, 5));
}

static void start_cold(void)
{
    struct rig r;
    rig_init(&r, false);
    CHECK(wifi_driver_start(&r.drv));
    CHECK_EQ_INT(WIFI_MODULE_IDLE, r.drv.state);
    CHECK(r.mod.reset_ms >= 30);
    CHECK_EQ_INT(5, r.mod.mem_count);
    CHECK_EQ_INT(0x22000004u, r.mod.mem[0].address);
    CHECK_EQ_INT(1, r.mod.mem[0].first);
    CHECK_EQ_INT(0x100, r.mod.mem[1].address);
    CHECK_EQ_INT(16, r.mod.mem[1].length);
    CHECK_EQ_INT(0x2014010, r.mod.mem[2].address);
    CHECK_EQ_INT(0x22000004u, r.mod.mem[3].address);
    CHECK_EQ_INT(0, r.mod.mem[3].first);
    CHECK_EQ_INT(0x0200f800, r.mod.mem[4].address);
    CHECK(r.mod.booted);
    /* start, set-param, init, firmware query in order */
    CHECK_EQ_INT(4, r.mod.cmd_count);
    CHECK_EQ_INT(WIFI_CMD_START, r.mod.cmd_ids[0]);
    CHECK_EQ_INT(WIFI_CMD_SET_PARAM, r.mod.cmd_ids[1]);
    CHECK_EQ_INT(WIFI_CMD_INIT, r.mod.cmd_ids[2]);
    CHECK_EQ_INT(WIFI_CMD_QUERY, r.mod.cmd_ids[3]);
    CHECK_EQ_INT(0, fake_pending(&r.mod));
}

static void start_variants(void)
{
    struct rig r;
    rig_init(&r, true);
    CHECK(wifi_driver_start(&r.drv));
    CHECK_EQ_INT(0, r.mod.mem_count);
    CHECK_EQ_INT(WIFI_MODULE_IDLE, r.drv.state);
    CHECK_EQ_INT(1, r.mod.cmd_count);

    rig_init(&r, true);
    r.mod.resident = false; /* resident probe unanswered after reset: falls back to a cold load */
    r.mod.booted = false;
    r.drv.try_resident = true;
    r.mod.nacks = 0;
    CHECK(wifi_driver_start(&r.drv));
    CHECK_EQ_INT(5, r.mod.mem_count);
    CHECK_EQ_INT(WIFI_MODULE_IDLE, r.drv.state);

    rig_init(&r, false);
    r.mod.alive = false;
    CHECK(!wifi_driver_start(&r.drv));
    CHECK_EQ_INT(WIFI_MODULE_ABSENT, r.drv.state);
    CHECK_EQ_STR("no module found", wifi_driver_status_text(&r.drv, r.slots));

    rig_init(&r, false);
    r.drv.firmware = NULL;
    CHECK(!wifi_driver_start(&r.drv));
}

static void scanning(void)
{
    struct rig r;
    struct wifi_scan_entry e;
    rig_init(&r, false);
    CHECK_EQ_INT(-1, wifi_driver_scan(&r.drv));
    CHECK(wifi_driver_start(&r.drv));
    CHECK_EQ_INT(1, wifi_driver_scan(&r.drv));
    CHECK_EQ_INT(3, wifi_driver_scan_entry(&r.drv, 1, &e));
    CHECK_EQ_STR("home", e.ssid);
    CHECK_EQ_INT(6, e.channel);
    CHECK_EQ_INT(WIFI_SECURITY_WPA2, e.security);
    CHECK_EQ_INT(55, e.rssi_magnitude);
    CHECK_EQ_INT(0, wifi_driver_scan_entry(&r.drv, 3, &e));
    r.drv.state = WIFI_MODULE_CONNECTED;
    CHECK_EQ_INT(0, wifi_driver_scan(&r.drv));
    r.drv.scan_valid = false;
    CHECK_EQ_INT(-1, wifi_driver_scan(&r.drv));
    CHECK_EQ_INT(0, wifi_driver_scan_entry(&r.drv, 0, &e));

    rig_init(&r, true);
    CHECK(wifi_driver_start(&r.drv));
    r.mod.scan_status = 5;
    CHECK_EQ_INT(-1, wifi_driver_scan(&r.drv));
    CHECK(!r.drv.scan_valid);
    CHECK_EQ_INT(0, fake_pending(&r.mod));

    rig_init(&r, true);
    r.mod.net_count = 15;
    for (int i = 0; i < 15; ++i) net(&r.mod, i, (uint8_t)i, 0, 1, "n");
    r.mod.net_count = 40; /* count above the table: entries beyond 15 are never exposed */
    CHECK(wifi_driver_start(&r.drv));
    CHECK_EQ_INT(1, wifi_driver_scan(&r.drv));
    CHECK_EQ_INT(40, wifi_driver_scan_entry(&r.drv, 14, &e));
    CHECK_EQ_INT(0, wifi_driver_scan_entry(&r.drv, 15, &e));
}

static void joining(void)
{
    struct rig r;
    rig_init(&r, true);
    CHECK(wifi_driver_start(&r.drv));
    CHECK(wifi_driver_connect(&r.drv, r.slots));
    CHECK_EQ_INT(WIFI_MODULE_CONNECTED, r.drv.state);
    CHECK(r.drv.link_up);
    CHECK_EQ_INT(1, r.mod.join_count);
    CHECK_EQ_INT(1, r.mod.last_join[0]);
    CHECK_EQ_INT(WIFI_SECURITY_WPA2, r.mod.last_join[1]);
    CHECK_EQ_INT(0, r.mod.last_join[2]);
    CHECK_EQ_INT(2, r.mod.last_join[3]);
    CHECK_EQ_STR("secret", (const char *)&r.mod.last_join[4]);
    CHECK_EQ_STR("home", (const char *)&r.mod.last_join[36]);
    CHECK_EQ_STR("home", wifi_driver_status_text(&r.drv, r.slots));

    rig_init(&r, true);
    CHECK(wifi_driver_start(&r.drv));
    snprintf(r.slots[3].psk, WIFI_SSID_CAP, "wrong");
    CHECK(!wifi_driver_connect(&r.drv, r.slots));
    CHECK_EQ_INT(WIFI_MODULE_IDLE, r.drv.state);
    CHECK(!r.drv.link_up);
    CHECK_EQ_STR("not connected", wifi_driver_status_text(&r.drv, r.slots));

    rig_init(&r, true);
    CHECK(wifi_driver_start(&r.drv));
    snprintf(r.slots[3].ssid, WIFI_SSID_CAP, "nowhere");
    CHECK(!wifi_driver_connect(&r.drv, r.slots));
    CHECK_EQ_INT(0, r.mod.join_count);
    CHECK_EQ_INT(1, r.mod.scan_count_seen);

    /* a 32 character passphrase fills its field with no terminator and must not disturb the SSID */
    rig_init(&r, true);
    memset(r.slots[3].psk, 'p', 32);
    memset(r.mod.join_psk, 'p', 32);
    CHECK(wifi_driver_start(&r.drv));
    CHECK(wifi_driver_connect(&r.drv, r.slots));
    CHECK_EQ_STR("home", (const char *)&r.mod.last_join[36]);
}

static void netif_bringup(void)
{
    struct rig r;
    uint8_t mac[6];
    rig_init(&r, true);
    CHECK(wifi_driver_start(&r.drv));
    CHECK(wifi_driver_netif_up(&r.drv, r.slots, mac));
    CHECK(memcmp(mac, "\x02\x11\x22\x33\x44\x55", 6) == 0);
    CHECK_EQ_INT(WIFI_MODULE_CONNECTED, r.drv.state);
    rig_init(&r, false);
    r.mod.alive = false;
    CHECK(!wifi_driver_netif_up(&r.drv, r.slots, mac));
    CHECK_EQ_INT(WIFI_MODULE_ABSENT, r.drv.state);
}

static void periodic_driver(void)
{
    struct rig r;
    rig_init(&r, true);
    CHECK(wifi_driver_start(&r.drv));
    for (int i = 0; i < 29; ++i) wifi_driver_periodic(&r.drv, r.slots);
    CHECK_EQ_INT(0, r.mod.join_count);
    wifi_driver_periodic(&r.drv, r.slots);
    CHECK_EQ_INT(1, r.mod.join_count);
    CHECK_EQ_INT(WIFI_MODULE_CONNECTED, r.drv.state);

    for (int i = 0; i < 30; ++i) wifi_driver_periodic(&r.drv, r.slots);
    CHECK_EQ_INT(1, r.mod.link_queries);
    CHECK(r.drv.link_up);

    r.mod.link = 0;
    for (int i = 0; i < 30; ++i) wifi_driver_periodic(&r.drv, r.slots);
    CHECK_EQ_INT(2, r.mod.link_queries);
    CHECK(!r.drv.link_up);
    CHECK_EQ_INT(WIFI_MODULE_IDLE, r.drv.state); /* restarted */
}

static void frames(void)
{
    struct rig r;
    uint8_t f[61];
    for (size_t i = 0; i < sizeof f; ++i) f[i] = (uint8_t)i;
    rig_init(&r, true);
    CHECK(wifi_driver_start(&r.drv));
    CHECK(wifi_driver_connect(&r.drv, r.slots));
    CHECK_EQ_INT(WIFI_OK, wifi_driver_send_frame(&r.drv, f, sizeof f));
    CHECK_EQ_INT(1, r.mod.tx_count);
    CHECK_EQ_INT(64, r.mod.tx_lengths[0]);
    CHECK_EQ_INT(61, r.mod.tx_header[0]);
    CHECK_EQ_INT(0, r.mod.tx_header[1]);
    CHECK_EQ_INT(2, r.mod.tx_header[14]);
    CHECK(memcmp(r.mod.tx_frames[0], f, sizeof f) == 0);
    CHECK_EQ_INT(0, r.mod.tx_frames[0][61]);

    uint8_t big[1500] = {0};
    CHECK_EQ_INT(WIFI_OK, wifi_driver_send_frame(&r.drv, big, sizeof big));
    CHECK_EQ_INT(1500 >> 8, r.mod.tx_header[1]);
    CHECK_EQ_INT(WIFI_ERR_ARG, wifi_driver_send_frame(&r.drv, NULL, 4));
    CHECK_EQ_INT(WIFI_ERR_ARG, wifi_driver_send_frame(&r.drv, big, 0));
    r.mod.tx_busy = true;
    CHECK_EQ_INT(WIFI_ERR_BUSY, wifi_driver_send_frame(&r.drv, f, sizeof f));
    CHECK_EQ_INT(2, r.mod.tx_count);
    r.mod.tx_busy = false;

    /* receive: a data-class response without the query tag is an Ethernet frame */
    fake_enqueue(&r.mod, 0, 0, 0, 2, f, sizeof f);
    CHECK_EQ_INT(1, wifi_driver_poll_rx(&r.drv));
    CHECK_EQ_INT(sizeof f, r.mod.rx_seen_len);
    CHECK(memcmp(r.mod.rx_seen, f, sizeof f) == 0);
    CHECK_EQ_INT(0, wifi_driver_poll_rx(&r.drv));
    CHECK_EQ_INT(1, r.mod.rx_calls);

    fake_enqueue(&r.mod, 0, 0, 0x44, 2, f, 4); /* control reply is consumed, not delivered */
    CHECK_EQ_INT(0, wifi_driver_poll_rx(&r.drv));
    CHECK_EQ_INT(0, fake_pending(&r.mod));
    CHECK_EQ_INT(1, r.mod.rx_calls);

    fake_enqueue(&r.mod, 0, 0, 0, 2, f, sizeof f);
    r.drv.link_up = false;
    CHECK_EQ_INT(0, wifi_driver_poll_rx(&r.drv));
    CHECK_EQ_INT(1, r.mod.rx_calls);
}

static void silent_module(void)
{
    struct rig r;
    uint8_t f[4] = {0};
    rig_init(&r, true);
    CHECK(wifi_driver_start(&r.drv));
    r.mod.alive = false;
    /* an unanswered status poll reads as 0xff, so the module looks busy */
    CHECK_EQ_INT(WIFI_ERR_BUSY, wifi_driver_send_frame(&r.drv, f, sizeof f));
    CHECK_EQ_INT(0xff, r.drv.status_byte);
}

int main(void)
{
    RUN(selection);
    RUN(periodic);
    RUN(transport);
    RUN(start_cold);
    RUN(start_variants);
    RUN(start_console_lines);
    RUN(scanning);
    RUN(joining);
    RUN(netif_bringup);
    RUN(periodic_driver);
    RUN(frames);
    RUN(silent_module);
    return test_report("wifi");
}
