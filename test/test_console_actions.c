/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Console actions against the application with a fake console UART and fake codec bus. */
#include <stdint.h>
#include <string.h>

#include "app/app_main.h"
#include "app/console_actions.h"
#include "radio/modes_d.h"
#include "fake_flash_chip.h"
#include "test.h"

struct rig {
    bool dns_answers;
    unsigned dns_requests;
    char dns_host[64];
    unsigned udp_sends, udp_opens;
    uint16_t udp_open_port;
    enum platform_socket udp_open_socket;
    uint8_t keys[128];
    unsigned key_count, key_pos;
    char out[4096];
    size_t out_len;
    uint8_t codec[64][2];
    unsigned codec_count;
    struct rtc_time clock;
    bool clock_set;
    unsigned rtc_writes;
    struct rtc_time written;
    unsigned saves, backup_saves;
    bool save_ok;
    unsigned defaults_calls;
    uint8_t defaults_unit, defaults_mode;
    unsigned profile_calls;
    uint8_t profile_selected;
    unsigned wdt_arms;
    unsigned usb_register_calls;
    unsigned gpio_writes;
    enum radioctrl_pin last_pin;
    bool last_pin_level;
    uint8_t last_sent_packet[48];
    uint8_t last_sent_ip[4];
    struct platform_hal hw;
    struct app app;
    struct audio_platform audio;
    struct console_actions con;
    unsigned main_polls;        /* console_io.main_poll calls */
    const char *late_keys;      /* io_read_late: the keys, each released by main-loop progress */
    unsigned late_pos;
    unsigned starved_reads;
    const char *nested_trace;   /* io_write: a trace line raised while the console writes (a Telnet writer polling the network) */
    bool nested_printed;
    unsigned write_ms_per_100_bytes;   /* io_write: uptime the write takes (a full UART ring drains at the baud rate) */
    unsigned write_cost;               /* io_write: the part of a millisecond not counted yet, in 1/100 ms */
};

static int io_read(void *c)
{
    struct rig *r = c;

    return r->key_pos < r->key_count ? r->keys[r->key_pos++] : -1;
}

static void io_write(void *c, const uint8_t *d, size_t n)
{
    struct rig *r = c;

    for (size_t i = 0; i < n && r->out_len + 1 < sizeof r->out; ++i)
        r->out[r->out_len++] = (char)d[i];
    r->out[r->out_len] = '\0';
    r->write_cost += (unsigned)n * r->write_ms_per_100_bytes;
    r->app.uptime_ms += r->write_cost / 100u;
    r->write_cost %= 100u;
    if (r->nested_trace != NULL) {
        const char *line = r->nested_trace;
        r->nested_trace = NULL;
        r->nested_printed = console_actions_trace(&r->con, line, SIZE_MAX);
    }
}

static void bus_write(void *c, uint8_t b0, uint8_t b1)
{
    struct rig *r = c;

    if (r->codec_count < 64) {
        r->codec[r->codec_count][0] = b0;
        r->codec[r->codec_count][1] = b1;
    }
    ++r->codec_count;
}

static bool i2s_pending(void *c) { (void)c; return false; }
static uint32_t i2s_read(void *c) { (void)c; return 0; }
static void i2s_write(void *c, uint32_t w) { (void)c; (void)w; }
static void i2s_end(void *c) { (void)c; }
static bool i2s_step(void *c, enum i2s_hw_step s) { (void)c; (void)s; return true; }

static bool net_address(void *c, uint8_t ip[4])
{
    (void)c;
    memcpy(ip, (uint8_t[]){ 10, 0, 0, 5 }, 4);
    return true;
}
static void net_dns_request(void *c, const char *host)
{
    struct rig *r = c;

    ++r->dns_requests;
    strncpy(r->dns_host, host, sizeof r->dns_host - 1);
}
static bool net_dns_result(void *c, uint8_t ip[4])
{
    const struct rig *r = c;

    memcpy(ip, (uint8_t[]){ 198, 51, 100, 7 }, 4);
    return r->dns_answers;
}
static bool net_udp_open(void *c, enum platform_socket s, uint16_t port, uint8_t tos)
{
    struct rig *r = c;

    (void)tos;
    ++r->udp_opens;
    r->udp_open_socket = s;
    r->udp_open_port = port;
    return true;
}
static void net_udp_close(void *c, enum platform_socket s) { (void)c; (void)s; }
static bool net_udp_send(void *c, enum platform_socket s, const uint8_t ip[4], uint16_t port, const uint8_t *d, size_t n)
{
    struct rig *r = c;

    (void)port;
    ++r->udp_sends;
    if (s == PLATFORM_SOCKET_SNTP && n == sizeof r->last_sent_packet) {
        memcpy(r->last_sent_packet, d, n);
        memcpy(r->last_sent_ip, ip, 4);
    }
    return true;
}
static void net_poll(void *c) { (void)c; }

static uint8_t svc_profile(void *c, bool *valid) { (void)c; *valid = false; return 0; }
static void svc_usb_register(void *c) { ++((struct rig *)c)->usb_register_calls; }
static void gpio_write_rec(void *c, enum radioctrl_pin pin, bool level)
{
    struct rig *r = c;

    ++r->gpio_writes;
    r->last_pin = pin;
    r->last_pin_level = level;
}

static void sys_log(void *c, const char *line) { console_actions_log(&((struct rig *)c)->con, line); }
static void sys_idle(void *c) { (void)c; }
static void sys_feed(void *c) { (void)c; }
static void sys_wdt(void *c, uint32_t ms) { (void)ms; ++((struct rig *)c)->wdt_arms; }
static bool sys_rtc_read(void *c, struct rtc_time *t)
{
    const struct rig *r = c;

    *t = r->clock;
    return r->clock_set;
}
static void sys_rtc_write(void *c, const struct rtc_time *t)
{
    struct rig *r = c;

    r->written = *t;
    ++r->rtc_writes;
}
static bool st_save(void *c, const struct settings *s) { (void)s; ++((struct rig *)c)->saves; return ((struct rig *)c)->save_ok; }
static bool st_save_backup(void *c, const struct settings *s) { (void)s; ++((struct rig *)c)->backup_saves; return true; }
static bool st_defaults(void *c, struct settings *live, uint8_t unit, uint8_t mode)
{
    struct rig *r = c;

    ++r->defaults_calls;
    r->defaults_unit = unit;
    r->defaults_mode = mode;
    memset(live->raw, 0x55, 0x20);     /* stands for the defaults: the test only looks at what the console changes afterwards */
    return true;
}
static bool st_profile(void *c, struct settings *live, uint8_t profile)
{
    struct rig *r = c;

    (void)live;
    ++r->profile_calls;
    r->profile_selected = profile;
    return true;
}

/* A Telnet or HID console: each key arrives only after two more main-loop passes (the network or USB must be polled). The old
 * busy wait never polls; after 100000 empty reads the key is given anyway so that case ends and is counted. */
static int io_read_late(void *c)
{
    struct rig *r = c;
    const unsigned i = r->late_pos;

    if (r->late_keys[i] == '\0')
        return -1;
    if (r->main_polls >= 2u * (i + 1u) || ++r->starved_reads > 100000u) {
        r->starved_reads = 0;
        ++r->late_pos;
        return r->late_keys[i];
    }
    return -1;
}

/* What the port wires to app_poll; here it also runs the console service as the scheduler would, to see that it leaves the
 * waiting prompt's keys alone. */
static void io_main_poll(void *c)
{
    struct rig *r = c;

    ++r->main_polls;
    console_actions_poll(&r->con);
}

static void rig_init(struct rig *r)
{
    struct audio_platform_env env;
    struct console_io io;
    struct audio_control_settings cs;
    struct audio_coding_hal coding_hal;

    memset(r, 0, sizeof *r);
    r->hw.audio.i2s = (struct i2s_audio_hal){ r, i2s_pending, i2s_read, i2s_write, i2s_end, i2s_step };
    r->hw.gpio.ctx = r;
    r->hw.gpio.write = gpio_write_rec;
    r->hw.services.stored_profile = svc_profile;
    r->hw.services.usb_cdc_register_ports = svc_usb_register;
    r->hw.net = (struct platform_net_hal){ .ctx = r, .local_address = net_address, .dns_request = net_dns_request, .dns_result = net_dns_result,
                                           .udp_open = net_udp_open, .udp_close = net_udp_close, .udp_send = net_udp_send, .poll = net_poll };
    r->hw.system.ctx = r;
    r->hw.system.log = sys_log;
    r->hw.system.idle = sys_idle;
    r->hw.system.watchdog_feed = sys_feed;
    r->hw.system.watchdog_start = sys_wdt;
    r->hw.system.rtc_read = sys_rtc_read;
    r->hw.system.rtc_write = sys_rtc_write;
    r->hw.store = (struct platform_store_hal){ .ctx = r, .settings_save = st_save, .settings_save_backup = st_save_backup,
                                               .defaults_to_live = st_defaults, .select_profile = st_profile };
    r->hw.services.ctx = r;
    r->save_ok = true;
    app_init(&r->app, &r->hw);
    env = (struct audio_platform_env){ &r->app.settings, &r->app.hw_rev, &r->app.mixer, &r->app.flash, r, bus_write, NULL, NULL };
    audio_platform_init(&r->audio, &env);
    audio_platform_fill(&r->audio, &r->hw.audio);
    memset(&cs, 0, sizeof cs);
    coding_hal = (struct audio_coding_hal){ &r->app.audio, audio_control_coding_set_rate, audio_control_coding_apply_highpass,
                                              audio_control_coding_current_rate, NULL, NULL };
    audio_coding_init(&r->app.coding, &coding_hal);
    i2s_audio_init(&r->app.i2s, &r->hw.audio.i2s, &r->app.mixer);
    audio_control_init(&r->app.audio, &r->hw.audio.control, &cs, &r->app.mixer.sw, &r->app.i2s);
    io = (struct console_io){ r, io_read, io_write, NULL, NULL, NULL, NULL, "abc1234" };
    console_actions_init(&r->con, &r->app, &r->audio, &io);
    console_actions_attach(&r->con);
}

static void type(struct rig *r, const char *keys)
{
    r->key_count = (unsigned)strlen(keys);
    memcpy(r->keys, keys, r->key_count);
    r->key_pos = 0;
    while (r->key_pos < r->key_count)
        console_actions_poll(&r->con);
    console_actions_poll(&r->con);   /* a finished prompt line starts its action on the next poll */
}

static void test_banner_uses_crlf(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, " ");
    CHECK(strstr(r.out, "a  audio\r\n") != NULL);
    CHECK(strstr(r.out, "OpenRRC abc1234  RRC-1258 MkII  ") != NULL);
    CHECK(strchr(r.out, '\n') != NULL && strstr(r.out, "\r\r") == NULL);
}

/* Expected text: flash keys 0, 1, 2 in the console format, with marker bytes at the second and staging windows so a wrong
 * address shows. */
static void test_flash_keys_print_format(void)
{
    static const uint8_t settings_head[8] = {0x00, 0x00, 0x02, 0x5f, 0x34, 0x12, 0x00, 0x00};
    char staging_a[18 + 300 + 3] = "staging: ";
    char staging_b[18 + 300 + 3] = "staging +10000: ";
    struct rig r;

    rig_init(&r);
    chip_reset();
    memcpy(chip.mem, settings_head, sizeof settings_head);
    chip.mem[0x1000] = 0x11;
    chip.mem[0x180000] = 0xa5;
    chip.mem[0x180000 + 99] = 0xa6;
    chip.mem[0x180000 + 100] = 0xee;   /* one past the window: never printed */
    chip.mem[0x182710] = 0x5a;
    chip.id = 0xbf41;
    chip.status = 0x00;
    spi_flash_construct(&r.app.flash, &chip_hal);

    type(&r, "f0");
    for (int i = 0; i < 100; ++i)
        strcat(staging_a, i == 0 ? "a5 " : i == 99 ? "a6 " : "ff ");
    for (int i = 0; i < 100; ++i)
        strcat(staging_b, i == 0 ? "5a " : "ff ");
    strcat(staging_a, "\r\n");
    strcat(staging_b, "\r\n");
    CHECK(strstr(r.out, "\r\n00 00 02 5f 34 12 00 00 \r\n11 ff ff ff ff ff ff ff \r\n") != NULL);
    CHECK(strstr(r.out, staging_a) != NULL);
    CHECK(strstr(r.out, staging_b) != NULL);   /* each window ends after 100 bytes: 0xee at +100 would break the line */

    r.out_len = 0;
    type(&r, "1");
    CHECK(strstr(r.out, "\r\nbf41\r\n") != NULL);
    r.out_len = 0;
    type(&r, "2");
    CHECK(strstr(r.out, "\r\n00\r\n") != NULL);
}

static void test_tone_keys_drive_voices(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "a4");
    CHECK(tone_voices_playing(&r.audio.tones, 0));
    CHECK(!tone_voices_playing(&r.audio.tones, 1));
    type(&r, "8");
    CHECK(!tone_voices_playing(&r.audio.tones, 0));
    type(&r, "5");
    CHECK(tone_voices_playing(&r.audio.tones, 1));
}

static void test_codec_register_write_and_read(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "c1" "7\r" "1ff\r");
    CHECK_EQ_INT(1, r.codec_count);
    CHECK_EQ_INT(0x0f, r.codec[0][0]);   /* register 7, data bit 8 */
    CHECK_EQ_INT(0xff, r.codec[0][1]);
    r.out_len = 0;
    type(&r, "4" "7\r" "0\r");
    CHECK(strstr(r.out, "Reg[07]=1ff") != NULL);
}

static void test_debug_level_steps_and_clamps(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "d+");
    CHECK_EQ_INT(1, r.app.debug_level);
    CHECK(strstr(r.out, "debug level 1\r\nopenrrc/debug> ") != NULL);
    type(&r, "+++++");
    CHECK_EQ_INT(3, r.app.debug_level);
    r.out_len = 0;
    r.out[0] = '\0';
    type(&r, "+");
    CHECK_EQ_INT(3, r.app.debug_level);
    CHECK(strstr(r.out, "Debug level") == NULL);       /* prints only when the level changed */
    type(&r, "-");
    CHECK_EQ_INT(2, r.app.debug_level);
    CHECK_EQ_INT(2, r.app.uart[UART_ID_0].debug_level);
}

static void test_debug_menu_toggles_print_the_new_value(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "d" "0");
    CHECK(strstr(r.out, "com0 debug  on\r\n") != NULL);
    CHECK(r.app.radio.env.com0_dump);
    type(&r, "0");
    CHECK(strstr(r.out, "com0 debug  off\r\n") != NULL);
    CHECK(!r.app.radio.env.com0_dump);
    type(&r, "6");
    CHECK(strstr(r.out, "com2 ascii  on\r\n") != NULL);
    CHECK(com_debug_get_ascii(&r.app.com_debug, 2));
    type(&r, "8");
    CHECK(strstr(r.out, "debug2  on\r\n") != NULL);
    CHECK(r.app.radio.env.sip_debug);
    type(&r, "m");
    CHECK(strstr(r.out, "mode 10  on\r\n") != NULL);
    CHECK(r.app.radio.env.slow_poll);
    type(&r, "t");
    CHECK(strstr(r.out, "timestamps  on\r\n") != NULL);
    type(&r, "w");
    CHECK(strstr(r.out, "winkeyer  on\r\n") != NULL);
    CHECK(r.app.winkeyer_debug);
    type(&r, "i");
    CHECK(strstr(r.out, "icom mic  on\r\n") != NULL);
}

struct com0_capture {
    char bytes[256];
    size_t len;
};

static uint8_t cap_lsr(void *c) { (void)c; return 0x20; }
static void cap_thr(void *c, uint8_t b)
{
    struct com0_capture *cap = c;

    if (cap->len + 1 < sizeof cap->bytes)
        cap->bytes[cap->len++] = (char)b;
}
static void cap_ier(void *c, uint8_t bits) { (void)c; (void)bits; }

/* Debug menu 'y': echoes printable keys, '+' / '-' send "RG0nnn;" and "RG1nnn;" to COM0, ESC leaves. */
static void test_yaesu_rg_test_sends_both_units_and_ends_on_esc(void)
{
    struct rig r;
    struct com0_capture cap = { { 0 }, 0 };

    rig_init(&r);
    r.app.uart[UART_ID_2].hal = (struct uart_hal){ .ctx = &cap, .read_lsr = cap_lsr, .write_thr = cap_thr, .ier_clear = cap_ier,
                                                   .ier_set = cap_ier };
    type(&r, "dy+a-\r-\x1b");
    CHECK(strstr(r.out, "yaesu rg0/1 test, esc to exit\r\n") != NULL);
    CHECK(strstr(r.out, "+\r\na\r\n-\r\n") != NULL);
    CHECK(strstr(r.out, "\r\r\n\r\n") == NULL);              /* CR is not printable: no echo line for it */
    /* The counter is a 32-bit unsigned: 1, 0, then -1 = 4294967295, of which the 7 byte message keeps "RG04294" / "RG14294". */
    CHECK_EQ_STR("RG0001;RG1001;RG0000;RG1000;RG04294RG14294", cap.bytes);
    type(&r, "0");
    CHECK(strstr(r.out, "com0 debug  on\r\n") != NULL);          /* back in the debug menu, keys work again */
}

static void test_led_patterns(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "l3");
    CHECK_EQ_INT(STATUS_LED_PATTERN_NORMAL, status_led_get(&r.app.led, STATUS_LED_CALL));
    type(&r, "5");
    CHECK_EQ_INT(STATUS_LED_PATTERN_SUPERFAST, status_led_get(&r.app.led, STATUS_LED_STATUS));
}

static void test_audio_quality_key(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "kb");
    CHECK_EQ_INT(10, r.app.audio_quality);
    CHECK(strstr(r.out, "b\r\naudio quality  24k lin12\r\nopenrrc/quality> ") != NULL);
    type(&r, "?");
    CHECK(strstr(r.out, "now 24k lin12\r\n") != NULL && strstr(r.out, "\r\n 16 kHz") != NULL);
}

static void test_detached_when_uart0_carries_com1(void)
{
    struct rig r;

    rig_init(&r);
    settings_set_number(&r.app.settings, SETTING_UART0_MODE, 1);
    console_actions_attach(&r.con);
    CHECK(!r.con.attached);
    r.keys[0] = ' ';
    r.key_count = 1;
    console_actions_poll(&r.con);
    CHECK_EQ_INT(0, r.key_pos);   /* the ring belongs to COM1 */
    console_actions_log(&r.con, "x\n");
    CHECK_EQ_INT(0, r.out_len);
}

/* The pending SIP notice becomes a tone on the local voice or stops it; the SIP menu and "Disable audio tones" mute it. */
static void test_sip_notices_drive_the_tone_player(void)
{
    struct rig r;

    rig_init(&r);
    r.app.audio.settings.control_panel = true;
    r.app.sip.notice = SIP_NOTICE_INCOMING_CALL;
    console_actions_sip_audio_notice(&r.con);
    CHECK(audio_control_tone_active(&r.app.audio) || r.app.audio.tone.index == 4);
    CHECK_EQ_INT(4, r.app.audio.tone.index);
    CHECK_EQ_INT(5000, r.app.audio.tone.duration_ms);
    CHECK_EQ_INT(6, r.app.audio.tone.repeat);
    CHECK_EQ_INT(SIP_NOTICE_NONE, r.app.sip.notice);              /* taken */
    r.app.sip.notice = SIP_NOTICE_REMOTE_RINGING;
    console_actions_sip_audio_notice(&r.con);
    CHECK_EQ_INT(3, r.app.audio.tone.index);
    r.app.sip.notice = SIP_NOTICE_CALL_REJECTED;
    console_actions_sip_audio_notice(&r.con);
    CHECK_EQ_INT(5, r.app.audio.tone.index);
    CHECK_EQ_INT(500, r.app.audio.tone.duration_ms);
    r.app.sip.notice = SIP_NOTICE_FAILED;
    console_actions_sip_audio_notice(&r.con);
    CHECK_EQ_INT(7, r.app.audio.tone.index);
    CHECK_EQ_INT(0x5d2, r.app.audio.tone.duration_ms);
    CHECK_EQ_INT(3, r.app.audio.tone.repeat);
    r.app.sip.notice = SIP_NOTICE_CONNECTED;
    console_actions_sip_audio_notice(&r.con);
    CHECK_EQ_INT(0xff, r.app.audio.tone.index);                   /* stopped */

    r.app.sip.notice = SIP_NOTICE_INCOMING_CALL;
    r.con.menu.state = CONSOLE_MENU_SIP;                          /* the SIP menu polls the notice itself */
    console_actions_sip_audio_notice(&r.con);
    CHECK_EQ_INT(SIP_NOTICE_INCOMING_CALL, r.app.sip.notice);
    r.con.menu.state = CONSOLE_MENU_ROOT;
    r.app.settings.raw[0x2a2] = 1;                                /* Disable audio tones */
    console_actions_sip_audio_notice(&r.con);
    CHECK_EQ_INT(SIP_NOTICE_INCOMING_CALL, r.app.sip.notice);

    r.app.settings.raw[0x2a2] = 0;
    r.app.debug_level = 2;
    r.out_len = 0;
    r.app.sip.notice = SIP_NOTICE_REMOTE_HANGUP;
    console_actions_sip_audio_notice(&r.con);
    CHECK(strstr(r.out, "sip status 2") != NULL);
}

static void test_unavailable_action_says_so(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "f");
    r.out_len = 0;
    r.out[0] = '\0';
    type(&r, "c");      /* flash menu: there is no CRC-corrupt key here, so nothing runs */
    CHECK(strstr(r.out, "not available") == NULL);
    CHECK(strstr(r.out, "openrrc/flash> ") != NULL);
}

static void test_sys_network_info_prints_the_report(void)
{
    struct rig r;

    rig_init(&r);
    memcpy(r.app.net_params.netmask, (uint8_t[]){ 255, 255, 255, 0 }, 4);
    type(&r, "s8");
    CHECK(strstr(r.out, "ip      : 10.0.0.5\r\n") != NULL);
    CHECK(strstr(r.out, "netmask : 255.255.255.0\r\n") != NULL);
    CHECK(strstr(r.out, "eth     not started  status 0  mdio 0x000\r\n") != NULL);
}

static void test_sys_stun_test_queues_a_test_of_the_sip_port(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "s9" "192.0.2.9\r");
    CHECK(strstr(r.out, "stun: request 1 sent") != NULL);
    CHECK_EQ_STR("192.0.2.9", r.app.stun.client.slots[0].host);
    CHECK_EQ_INT((int)settings_get_number(&r.app.settings, SETTING_SIP_PORT), r.app.stun.client.slots[0].local_port);
    r.out_len = 0;
    type(&r, "9" "\r");                                  /* empty: the default server */
    CHECK(strstr(r.out, "STUN server (empty: stun.sipgate.net)") != NULL);
    CHECK_EQ_STR("stun.sipgate.net", r.app.stun.client.slots[1].host);
}

static void test_sys_stun_callback_prints_the_result(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "s9" "192.0.2.9\r");
    r.out_len = 0;
    r.app.stun.client.slots[0].done(r.app.stun.client.slots[0].user, 1, STUN_NAT_FULL_CONE, (uint8_t[]){ 203, 0, 113, 9 }, 40000);
    CHECK(strstr(r.out, "stun: Full cone NAT, id 1, 203.0.113.9:40000") != NULL);
    r.out_len = 0;
    r.app.stun.client.slots[0].done(r.app.stun.client.slots[0].user, 1, STUN_NAT_UDP_BLOCKED, NULL, 0);
    CHECK(strstr(r.out, "stun: no answer") != NULL);
}

static void test_sys_dns_query_waits_for_the_resolver_then_prints(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "s7" "sip.example.org\r");
    CHECK_EQ_INT(1, r.dns_requests);
    CHECK_EQ_STR("sip.example.org", r.dns_host);
    CHECK(strstr(r.out, "dns: sip.example.org") == NULL);
    r.dns_answers = true;
    console_actions_poll(&r.con);
    CHECK(strstr(r.out, "dns: sip.example.org  198.51.100.7") != NULL);
}

static void test_sys_dns_query_gives_up(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "s7" "nowhere.example\r");
    for (unsigned i = 0; i < CONSOLE_ACTIONS_DNS_WAIT_POLLS; ++i)
        console_actions_poll(&r.con);
    CHECK(strstr(r.out, "dns: no answer for nowhere.example") != NULL);
}

static void test_sys_udp_tools_use_their_prompts(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "sb" "5000\r");
    CHECK_EQ_INT(PLATFORM_SOCKET_UDP_TEST_RECEIVE, r.udp_open_socket);
    CHECK_EQ_INT(5000, r.udp_open_port);
    CHECK(strstr(r.out, "udp: listening for multicast on port 5000") != NULL);
    type(&r, "a" "10.0.0.9\r" "7000\r" "2\r");
    CHECK_EQ_INT(2, r.udp_sends);
    CHECK(strstr(r.out, "udp: sending to 10.0.0.9:7000, 2 datagrams") != NULL);
}

static void test_sys_rtc_prints_the_clock_even_when_unset(void)
{
    struct rig r;

    rig_init(&r);
    r.clock = (struct rtc_time){ 2026, 12, 15, 8, 7, 20, 2, 349 };
    type(&r, "s5");
    CHECK(strstr(r.out, "2026-12-15 08:07:20\r\n") != NULL);
    memset(&r.clock, 0, sizeof r.clock);
    r.clock.year = 2000;
    r.clock.month = r.clock.day = 1;
    r.out_len = 0;
    type(&r, "5");
    CHECK(strstr(r.out, "2000-01-01 00:00:00") != NULL);
    r.hw.system.rtc_read = NULL;
    r.out_len = 0;
    type(&r, "5");
    CHECK(strstr(r.out, "not available") != NULL);
}

static void test_sys_sntp_requests_the_configured_server(void)
{
    struct rig r;

    rig_init(&r);
    memcpy(&r.app.settings.raw[settings_off_sntp_server], (uint8_t[]){ 192, 168, 7, 9 }, 4);
    type(&r, "s4");
    CHECK_EQ_INT(PLATFORM_SOCKET_SNTP, r.udp_open_socket);
    CHECK_EQ_INT(123, r.udp_open_port);
    CHECK_EQ_INT(0x23, r.last_sent_packet[0]);
    CHECK(memcmp(r.last_sent_ip, (uint8_t[]){ 192, 168, 7, 9 }, 4) == 0);
    CHECK(r.app.sntp.client.pending_s == SNTP_REPLY_WAIT_S);
}

static void test_sys_mark_makes_the_next_save_write_the_backup(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "s&");
    CHECK(strstr(r.out, "*\r\n") != NULL);
    CHECK(r.app.identity_changed);
    type(&r, "3Y");
    CHECK_EQ_INT(1, r.backup_saves);
    CHECK_EQ_INT(0, r.saves);
    CHECK(!r.app.identity_changed);
    type(&r, "3Y");
    CHECK_EQ_INT(1, r.saves);                     /* the flag is consumed by one save */
}

static void test_sys_setup_clear_needs_a_capital_y(void)
{
    struct rig r;

    rig_init(&r);
    r.app.settings.raw[0x100] = 0x12;
    type(&r, "s3y");
    CHECK(strstr(r.out, "clear all settings? (Y/N)") != NULL);
    CHECK_EQ_INT(0x12, r.app.settings.raw[0x100]);
    CHECK_EQ_INT(0, r.saves);
    type(&r, "3Y");
    CHECK_EQ_INT(0xff, r.app.settings.raw[0x100]);
    CHECK_EQ_INT(1, r.saves);
    r.save_ok = false;
    type(&r, "3Y");
    CHECK(strstr(r.out, "settings not saved") != NULL);
}

/* Key waits run the main-loop body (Ethernet, RTP, scheduler, USB/HID), so a
 * prompt over Telnet or the HID terminal gets its key. The nested console slot does not read the waiting prompt's key. */
static void test_prompt_waits_by_running_the_main_loop(void)
{
    struct rig r;
    struct console_io io;

    rig_init(&r);
    io = (struct console_io){ &r, io_read_late, io_write, NULL, NULL, NULL, io_main_poll, NULL };
    r.con.io = io;
    r.app.settings.raw[0x100] = 0x12;
    r.late_keys = "s3Y";
    for (unsigned i = 0; i < 400000u && r.late_keys[r.late_pos] != '\0'; ++i)
        console_actions_poll(&r.con);
    console_actions_poll(&r.con);
    CHECK(r.main_polls >= 5);      /* the Y/N wait ran the main loop */
    CHECK_EQ_INT(0xff, r.app.settings.raw[0x100]);
    CHECK_EQ_INT(1, r.saves);
}

static void test_sys_defaults_control_runs_the_typed_program_mode(void)
{
    struct rig r;

    rig_init(&r);
    r.app.keyer.cfg.enable = true;
    r.app.settings.raw[settings_off_device_type] = 1;    /* already a Control unit: no second confirmation */
    type(&r, "sc" "Y" "4\r");
    CHECK(strstr(r.out, "set control defaults? (Y/N)") != NULL);
    CHECK(strstr(r.out, "\r\n18 - Kenwood TS-590 twin\r\n") != NULL);
    CHECK(strstr(r.out, "t - ft-8x7 test preset\r\nmode: ") != NULL);
    CHECK_EQ_INT(1, r.defaults_calls);
    CHECK_EQ_INT(1, r.defaults_unit);
    CHECK_EQ_INT(4, r.defaults_mode);
    CHECK(r.app.keyer.cfg.enable);   /* the test preset is not selected: the keyer keeps its settings */
    CHECK(r.wdt_arms >= 2);
}

static void test_sys_defaults_decline_and_empty_answer(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "sd" "N");
    CHECK_EQ_INT(0, r.defaults_calls);
    type(&r, "d" "Y" "\r" "x\r" "21\r" "7\r");         /* empty, not a number, no such mode: asked again */
    CHECK(strstr(r.out, "set radio defaults? (Y/N)") != NULL);
    CHECK_EQ_INT(1, r.defaults_calls);
    CHECK_EQ_INT(7, r.defaults_mode);
    CHECK_EQ_INT(2, r.defaults_unit);
}

/* Two digits choose the modes from 10 up, OpenRRC mode 20 too. */
static void test_sys_defaults_two_digit_program_mode(void)
{
    struct rig r;

    rig_init(&r);
    r.app.settings.raw[settings_off_device_type] = 1;
    type(&r, "sc" "Y" "20\r");
    CHECK(strstr(r.out, "\r\n20 - Kenwood CAT controller\r\n") != NULL);
    CHECK_EQ_INT(1, r.defaults_calls);
    CHECK_EQ_INT(20, r.defaults_mode);
    type(&r, "c" "Y" "18\r");
    CHECK_EQ_INT(18, r.defaults_mode);
}

static void test_sys_defaults_ask_when_the_unit_type_differs(void)
{
    struct rig r;

    rig_init(&r);
    r.app.settings.raw[settings_off_device_type] = 0;    /* a Radio unit asked to become a Control */
    type(&r, "sc" "Y" "4\r" "N");
    CHECK(strstr(r.out, "is this unit a control? (Y/N)") != NULL);
    CHECK_EQ_INT(0, r.defaults_calls);
    type(&r, "c" "Y" "4\r" "Y");
    CHECK_EQ_INT(1, r.defaults_calls);
    r.app.settings.raw[settings_off_device_type] = 1;    /* a Control unit asked to become a Radio */
    r.out_len = 0;
    type(&r, "d" "Y" "4\r" "Y");
    CHECK(strstr(r.out, "is this unit a radio? (Y/N)") != NULL);
    CHECK_EQ_INT(2, r.defaults_calls);
    CHECK_EQ_INT(2, r.defaults_unit);
}

static void test_sys_defaults_test_preset_control(void)
{
    struct rig r;

    rig_init(&r);
    r.app.settings.raw[settings_off_device_type] = 0;    /* the preset skips the unit confirmation */
    r.app.settings.raw[settings_off_usb_serial] = 0x41;
    r.app.settings.raw[0x246] = 1;
    r.app.keyer.cfg.enable = true;
    type(&r, "sc" "Y" "t\r");
    CHECK(strstr(r.out, "test preset: program mode 3, com1 rts/cts on") != NULL);
    CHECK_EQ_INT(3, r.defaults_mode);
    CHECK(!r.app.keyer.cfg.enable);   /* the cleared enable byte is applied */
    CHECK_EQ_INT(0, r.app.settings.raw[0x246]);
    CHECK_EQ_INT(9, r.app.settings.raw[0x273]);
    CHECK_EQ_INT(1, r.app.settings.raw[0x280]);
    CHECK_EQ_INT(1, r.app.settings.raw[0x293]);
    CHECK_EQ_INT(4, r.app.settings.raw[0x01b]);
    CHECK_EQ_INT(0, r.app.settings.raw[settings_off_usb_serial]);
    CHECK_EQ_INT(1, r.app.com_function[0].rts_cts);
    CHECK_EQ_INT(1, r.saves);
}

static void test_sys_defaults_test_preset_radio_stereo(void)
{
    struct rig r;

    rig_init(&r);
    r.app.settings.raw[settings_off_device_type] = 1;
    r.app.keyer.cfg.enable = true;
    r.app.settings.raw[settings_off_product_id] = 4;       /* the id bit that turns stereo on */
    type(&r, "sd" "Y" "T\r");
    CHECK(strstr(r.out, "test preset: program mode 3, com1 rts/cts on") != NULL);
    CHECK(strstr(r.out, "stereo on") != NULL);
    CHECK(r.app.keyer.cfg.enable);
    CHECK_EQ_INT(2, r.defaults_unit);
    CHECK_EQ_INT(0, r.app.settings.raw[0x289]);
    CHECK_EQ_INT(1, r.app.settings.raw[0x291]);
    CHECK(r.app.mixer.sw.stereo);
    CHECK_EQ_INT(1, r.saves);

    r.app.settings.raw[settings_off_product_id] = 0;
    r.app.settings.raw[0x291] = 0;
    r.app.mixer.sw.stereo = true;
    r.out_len = 0;
    type(&r, "d" "Y" "t\r");
    CHECK(strstr(r.out, "stereo on") == NULL);
    CHECK(!r.app.mixer.sw.stereo);
}

static void test_sys_defaults_without_a_store_hook_change_nothing(void)
{
    struct rig r;

    rig_init(&r);
    r.hw.store.defaults_to_live = NULL;
    type(&r, "sd" "Y" "t\r");
    CHECK_EQ_INT(0, r.saves);
    CHECK_EQ_INT(0, r.app.settings.raw[0x293]);
}

static void test_sys_com1_rts_cts_toggles_and_applies(void)
{
    struct rig r;

    rig_init(&r);
    r.app.settings.raw[0x280] = 0;
    type(&r, "sr");
    CHECK(strstr(r.out, "com1 rts/cts  on\r\n") != NULL);
    CHECK_EQ_INT(1, r.app.com_function[0].rts_cts);
    type(&r, "r");
    CHECK(strstr(r.out, "com1 rts/cts  off\r\n") != NULL);
    CHECK_EQ_INT(0, r.app.com_function[0].rts_cts);
    r.app.settings.raw[0x280] = 2;
    type(&r, "r");
    CHECK_EQ_INT(0, r.app.settings.raw[0x280]);       /* any other value goes to 0 */
    CHECK_EQ_INT(0, r.saves);                         /* RAM only */
}

static void test_sys_profile_takes_one_key(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "sp" "3");
    CHECK(strstr(r.out, "profile: 0 default, 1-5 extension") != NULL);
    CHECK_EQ_INT(1, r.profile_calls);
    CHECK_EQ_INT(3, r.profile_selected);
    type(&r, "p" "0");
    CHECK_EQ_INT(0, r.profile_selected);
}

/* OpenRRC: the sys menu has no data abort test key */
static void test_sys_has_no_data_abort_key(void)
{
    const struct console_menu_def *d = console_menu_table(CONSOLE_MENU_SYS);

    for (size_t k = 0; k < d->item_count; ++k)
        CHECK(!('t' >= d->items[k].key_lo && 't' <= d->items[k].key_hi));
}

static void test_set_attached_overrides_and_attach_restores(void)
{
    struct rig r;

    rig_init(&r);
    r.app.settings.raw[0x21e] = 1; /* SETTING_UART0_MODE != 0 */
    console_actions_attach(&r.con);
    CHECK(!r.con.attached);
    console_actions_log(&r.con, "silent");
    CHECK_EQ_INT(0, (int)r.out_len);

    console_actions_set_attached(&r.con, true);
    CHECK(r.con.attached);
    console_actions_log(&r.con, "redirected");
    CHECK(strstr(r.out, "redirected") != NULL);

    console_actions_attach(&r.con);
    CHECK(!r.con.attached);
}

/* OpenRRC change: a COMx trace line prints only when the console takes it whole without waiting, so a busy console no
 * longer stalls the main loop. Dropped lines are counted and the count prints before the next line that fits. */
static void test_trace_lines_drop_when_the_console_is_busy(void)
{
    struct rig r;
    const char *line = "COM0-RX: FA00014142200;[14]\n";
    const size_t need = strlen(line) + 1u + 4u + CONSOLE_ACTIONS_TRACE_PROMPT_ROOM;   /* LF as CR LF, break and prompt */

    rig_init(&r);
    CHECK(console_actions_trace(&r.con, line, need));
    CHECK(strstr(r.out, "COM0-RX: FA00014142200;[14]\r\n") != NULL);

    r.out_len = 0;
    r.out[0] = '\0';
    CHECK(!console_actions_trace(&r.con, line, need - 1u));
    CHECK(!console_actions_trace(&r.con, line, 0));
    CHECK_EQ_INT(0, (int)r.out_len);
    CHECK_EQ_INT(2, r.con.dropped);
    CHECK(!console_actions_trace(&r.con, line, need));   /* the count line needs room of its own */
    CHECK_EQ_INT(3, r.con.dropped);
    CHECK(console_actions_trace(&r.con, "COM0-TX: FA00014095200;[14]\n", SIZE_MAX));
    const char *note = strstr(r.out, "(3 log lines dropped, console busy)\r\n");
    CHECK(note != NULL);
    CHECK(note != NULL && strstr(note, "COM0-TX: FA00014095200;[14]\r\n") != NULL);
    CHECK_EQ_INT(0, r.con.dropped);

    /* a trace raised while the console writes (Telnet's writer polls the network) is dropped, not nested */
    r.out_len = 0;
    r.out[0] = '\0';
    r.nested_trace = "COM0-RX: nested[6]\n";
    CHECK(console_actions_trace(&r.con, "COM0-TX: outer[5]\n", SIZE_MAX));
    CHECK(r.nested_trace == NULL);
    CHECK(!r.nested_printed);
    CHECK(strstr(r.out, "nested") == NULL);
    CHECK_EQ_INT(1, r.con.dropped);
    CHECK_EQ_INT(0, r.con.writing);

    /* a detached console prints nothing either way */
    settings_set_number(&r.app.settings, SETTING_UART0_MODE, 1);
    console_actions_attach(&r.con);
    r.out_len = 0;
    r.out[0] = '\0';
    (void)console_actions_trace(&r.con, line, SIZE_MAX);
    CHECK_EQ_INT(0, (int)r.out_len);
}

/* OpenRRC change: a log line of the running system waits for console room only while its wait budget lasts (a burst, then a
 * tenth of the uptime); then it is dropped and counted like a trace line. A flood of log lines (debug level 3 logs every
 * radio control datagram) held the main loop at the speed of a 38400 baud console until the watchdog reset the unit. */
static void test_log_lines_drop_when_the_console_is_flooded(void)
{
    struct rig r;
    const char *line = "[   89.448] radio  debug  sending a 13-byte message\n";

    rig_init(&r);
    r.app.uptime_ms = 3000;
    r.write_ms_per_100_bytes = 26;   /* 38400 baud with a full ring: a byte every 0.26 ms */

    /* boot: before the main loop runs every line waits, whatever it costs */
    for (unsigned i = 0; i < 100; ++i)
        CHECK(console_actions_log_line(&r.con, line, 0));
    CHECK_EQ_INT(0, r.con.dropped);
    CHECK_EQ_INT(CONSOLE_ACTIONS_LOG_WAIT_BURST_MS, r.con.wait_budget_ms);

    /* running: a line that fits costs no budget */
    console_actions_poll(&r.con);
    CHECK(r.con.running);
    r.write_ms_per_100_bytes = 0;
    CHECK(console_actions_log_line(&r.con, line, SIZE_MAX));
    CHECK_EQ_INT(CONSOLE_ACTIONS_LOG_WAIT_BURST_MS, r.con.wait_budget_ms);

    /* a flood on a full console: the burst is spent on waiting, then lines drop without waiting */
    r.write_ms_per_100_bytes = 26;
    const uint32_t flood_start = r.app.uptime_ms;
    unsigned printed = 0;
    while (printed < 1000u && console_actions_log_line(&r.con, line, 0))
        ++printed;
    CHECK(printed > 10 && printed < 1000u);
    /* the burst, plus the tenth it refills while it is spent, plus one line */
    CHECK(r.app.uptime_ms - flood_start < CONSOLE_ACTIONS_LOG_WAIT_BURST_MS * 5u / 4u);
    CHECK_EQ_INT(1, r.con.dropped);
    const uint32_t before_drops = r.app.uptime_ms;
    for (unsigned i = 0; i < 20; ++i)
        CHECK(!console_actions_log_line(&r.con, line, 0));
    CHECK_EQ_INT(21, r.con.dropped);
    CHECK_EQ_INT((int)before_drops, (int)r.app.uptime_ms);   /* a dropped line costs no time */

    /* the budget refills with a tenth of the uptime; the next line out carries the count */
    r.app.uptime_ms += 1000;
    r.out_len = 0;
    r.out[0] = '\0';
    CHECK(console_actions_log_line(&r.con, line, 0));
    const char *note = strstr(r.out, "(21 log lines dropped, console busy)\r\n");
    CHECK(note != NULL);
    CHECK(note != NULL && strstr(note, "sending a 13-byte message\r\n") != NULL);
    CHECK_EQ_INT(0, r.con.dropped);

    /* a long flood: one line per main-loop pass of 1 ms; waiting takes a tenth of the time at most */
    const uint32_t t0 = r.app.uptime_ms;
    uint32_t waited = 0;
    unsigned out = 0, lost = 0;
    while (r.app.uptime_ms - t0 < 20000u) {
        const uint32_t before = r.app.uptime_ms;
        if (console_actions_log_line(&r.con, line, 0))
            ++out;
        else
            ++lost;
        waited += r.app.uptime_ms - before;
        ++r.app.uptime_ms;
        r.out_len = 0;
    }
    CHECK(out > 50);
    CHECK(lost > out);
    CHECK(waited <= 20000u / CONSOLE_ACTIONS_LOG_WAIT_SHARE + 150u);   /* plus the budget left from above and one line */

    /* the watchdog view: the longest stretch without a short pass stays far below its 5 s */
    CHECK(CONSOLE_ACTIONS_LOG_WAIT_BURST_MS < 5000);

    /* a detached console prints nothing and counts nothing */
    settings_set_number(&r.app.settings, SETTING_UART0_MODE, 1);
    console_actions_attach(&r.con);
    r.con.dropped = 0;
    r.out_len = 0;
    r.out[0] = '\0';
    CHECK(!console_actions_log_line(&r.con, line, 0));
    CHECK_EQ_INT(0, (int)r.out_len);
    CHECK_EQ_INT(0, r.con.dropped);
}

static void test_flash_delete_profiles_and_radio_usb_actions(void)
{
    struct rig r;

    rig_init(&r);
    chip_reset();
    memset(&chip.mem[0x101000], 0x42, 0x100);
    memset(&chip.mem[0x160000], 0x42, 0x100);
    spi_flash_construct(&r.app.flash, &chip_hal);
    type(&r, "fp");
    CHECK(strstr(r.out, "profiles deleted") != NULL);
    CHECK_EQ_INT(0xff, chip.mem[0x101000]);
    CHECK_EQ_INT(0xff, chip.mem[0x160000]);

    r.out_len = 0;
    type(&r, "xr1");
    CHECK(strstr(r.out, "panel/radio  on\r\n") != NULL);
    CHECK_EQ_INT(1, r.gpio_writes);
    CHECK_EQ_INT(RC_PIN_RADIO_PTT, r.last_pin);
    CHECK(r.last_pin_level);
    r.out_len = 0;
    type(&r, "1");
    CHECK(strstr(r.out, "panel/radio  off\r\n") != NULL);
    CHECK(!r.last_pin_level);

    type(&r, "2");
    CHECK_EQ_INT(7, r.app.keyer.ascii_count);
    for (unsigned i = 0; i < 7; ++i)
        CHECK_EQ_INT("OPENRRC"[i], r.app.keyer.ascii[i].character);

    type(&r, "xu0");
    CHECK_EQ_INT(1, r.usb_register_calls);
}

/* Console text of codec 9, hwtest 7 and f, power 1. */
static uint32_t adc_dr(void *c, unsigned ch)
{
    (void)c;
    static const uint32_t raw[ADC_CHANNEL_COUNT] = { 1023, 1023, 0, 0, 0, 443 };
    return raw[ch] << 6;
}
static bool pin_read(void *c, enum radioctrl_pin p) { (void)c; return p == RC_PIN_POWER_P130; }
static bool pin_extra(void *c, enum radio_modes_pin p) { (void)c; (void)p; return false; }
static bool pin_port(void *c, uint8_t port, uint8_t bit) { (void)c; return (port == 1 && bit == 27) || (port == 0 && bit == 20); }
/* Revision <= 5 reports USB-vcc from P1.27: keep P0.20 high so the test catches the revision 8 pin. */
static bool pin_port_rev5(void *c, uint8_t port, uint8_t bit) { (void)c; return port == 0 && bit == 20; }
static uint8_t port2_byte1(void *c) { (void)c; return EXT_IO_FIO2PIN1_IN0 | EXT_IO_FIO2PIN1_IN1 | EXT_IO_FIO2PIN1_IN2; }

static void test_hwtest_power_codec_print_format(void)
{
    struct rig r;

    rig_init(&r);
    r.app.hw_rev = 8;
    r.hw.adc.dr_read = adc_dr;
    r.hw.gpio.read = pin_read;
    r.hw.gpio.read_extra = pin_extra;
    r.hw.gpio.read_port_pin = pin_port;
    r.hw.ext_io.read_port2_byte1 = port2_byte1;
    chip_reset();
    chip.id = 0xbf41;
    spi_flash_construct(&r.app.flash, &chip_hal);

    type(&r, "h7");
    CHECK(strstr(r.out, "7\r\nin 0      1\r\nin 1      1\r\nin 2      1\r\ncts 0     0\r\n"
                        "p3.25     0   panel on, radio on, ear\r\np1.27     1   icom mic rx\r\np1.30     1   sip on\r\n"
                        "usb vcc   1\r\nsupply    825 (adc 1023)\r\nhw rev    8 (adc 443)\r\ncw pot    1023\r\n"
                        "openrrc/hwtest> ") != NULL);
    r.out_len = 0;
    memset(r.out, 0, sizeof r.out);
    type(&r, "f");
    CHECK(strstr(r.out, "f\r\nflash ok [bf41]\r\nopenrrc/hwtest> ") != NULL);
    r.app.hw_rev = 5;
    r.hw.gpio.read_port_pin = pin_port_rev5;
    r.out_len = 0;
    memset(r.out, 0, sizeof r.out);
    type(&r, "7");
    CHECK(strstr(r.out, "p1.27     0   icom mic rx\r\np1.30     1   sip on\r\nusb vcc   0\r\n") != NULL);
    CHECK(strstr(r.out, "hw rev    5 (adc 443)\r\n") != NULL);
    r.app.hw_rev = 8;
    r.hw.gpio.read_port_pin = pin_port;
    chip.id = 0x0114;
    r.out_len = 0;
    memset(r.out, 0, sizeof r.out);
    type(&r, "f");
    CHECK(strstr(r.out, "flash error [0114]\r\n") != NULL);

    r.out_len = 0;
    memset(r.out, 0, sizeof r.out);
    type(&r, "qp1");
    CHECK(strstr(r.out, "1\r\nsupply    825 (adc 1023)\r\nhw ref    1.42 V (adc 443)\r\ncw speed  1023\r\nopenrrc/power> ") != NULL);

    r.out_len = 0;
    memset(r.out, 0, sizeof r.out);
    type(&r, "qc9");
    CHECK(strstr(r.out, "9\r\n\r\nR00[00]=") != NULL);
    CHECK(strstr(r.out, "  R03[03]=") != NULL && strstr(r.out, "R03[03]=") < strstr(r.out, "\r\nR04[04]="));
    CHECK(strstr(r.out, "R61[3d]=") != NULL);
    {
        const char *last = strstr(r.out, "R61[3d]=");
        const char *end = strstr(last, "\r\nopenrrc/codec> ");
        CHECK(end != NULL && end - last >= 2 && end[-1] == ' ' && end[-2] == ' ' && memchr(last, '\n', (size_t)(end - last)) == NULL);
    }
}

static void test_hwtest_output_mapping(void)
{
    struct rig r;
    static const struct {
        char key[2];
        enum radioctrl_pin pin;
        const char *label;
    } cases[] = {
        {"1", RC_PIN_OUT0, "out 1  on\r\n"},
        {"2", RC_PIN_OUT2, "out 2  on\r\n"},
        {"3", RC_PIN_OUT1, "out 3  on\r\n"},
    };

    rig_init(&r);
    r.hw.gpio.read = pin_read;
    type(&r, "h");
    const unsigned initial_writes = r.gpio_writes;
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        r.out_len = 0;
        r.out[0] = '\0';
        type(&r, cases[i].key);
        CHECK_EQ_INT(initial_writes + i + 1, r.gpio_writes);
        CHECK_EQ_INT(cases[i].pin, r.last_pin);
        CHECK(r.last_pin_level);
        CHECK(strstr(r.out, cases[i].label) != NULL);
    }
}

static void clear_out(struct rig *r)
{
    r->out_len = 0;
    r->out[0] = '\0';
}

/* OpenRRC option of program mode 20: radio menu 3, a-g, 9, 0, s drive the CAT filter and its groups; changes are live, s writes the
 * record. */
static void test_radio_ts590_pass_through_keys(void)
{
    struct rig r;
    struct openrrc_options stored;

    rig_init(&r);
    chip_reset();
    spi_flash_construct(&r.app.flash, &chip_hal);
    type(&r, "r3");
    CHECK(strstr(r.out, "CAT controller (mode 20): 00 (unchanged CAT)\r\n") != NULL);
    CHECK(strstr(r.out, "note: used only in program mode 20") != NULL);
    CHECK(strstr(r.out, "a: [ ] S-meter") != NULL);
    CHECK(strstr(r.out, "flash: no record") != NULL);
    clear_out(&r);
    type(&r, "a");
    CHECK_EQ_INT(MODES_D_TS590_PASS_SMETER, app_ts590_pass_get(&r.app));
    CHECK_EQ_INT(MODES_D_TS590_PASS_SMETER, r.app.radio.env.ts590_pass);   /* the radio module reads it on its next pass */
    CHECK(strstr(r.out, "a\r\npass s-meter  on\r\nopenrrc/radio> ") != NULL);
    clear_out(&r);
    type(&r, "?");                                        /* the page shows every group */
    CHECK(strstr(r.out, " a  s-meter      on \r\n") != NULL && strstr(r.out, " b  rf gain      off\r\n") != NULL);
    type(&r, "c");
    CHECK_EQ_INT(MODES_D_TS590_PASS_SMETER | MODES_D_TS590_PASS_STATUS, app_ts590_pass_get(&r.app));
    type(&r, "a");
    CHECK_EQ_INT(MODES_D_TS590_PASS_STATUS, app_ts590_pass_get(&r.app));
    type(&r, "g");                                        /* the filter: its own bit, kept by 9 and 0 */
    CHECK_EQ_INT(MODES_D_TS590_PASS_STATUS | MODES_D_CTRL_FILTER, app_ts590_pass_get(&r.app));
    type(&r, "0");
    CHECK_EQ_INT(MODES_D_CTRL_FILTER, app_ts590_pass_get(&r.app));
    type(&r, "g");
    CHECK_EQ_INT(0, app_ts590_pass_get(&r.app));
    type(&r, "9");
    CHECK_EQ_INT(MODES_D_TS590_PASS_ALL, app_ts590_pass_get(&r.app));
    clear_out(&r);
    type(&r, "s");
    CHECK(strstr(r.out, "pass-through saved") != NULL);
    CHECK(app_options_read_stored(&r.app, &stored));
    CHECK_EQ_INT(MODES_D_TS590_PASS_ALL, stored.ts590_pass);
    clear_out(&r);
    type(&r, "0");
    CHECK_EQ_INT(0, r.app.radio.env.ts590_pass);
    CHECK(strstr(r.out, "pass-through  00\r\n") != NULL);
    type(&r, "3");
    CHECK(strstr(r.out, "flash: 3F (differs, s saves)") != NULL);
    app_ts590_pass_set(&r.app, 0xff);                     /* unknown bits are masked */
    CHECK_EQ_INT(MODES_D_TS590_OPTION_MASK, app_ts590_pass_get(&r.app));
    spi_flash_set_read_only(&r.app.flash, true);          /* the read-only image */
    app_ts590_pass_set(&r.app, MODES_D_TS590_PASS_SMETER);
    clear_out(&r);
    type(&r, "s");
    CHECK(strstr(r.out, "NOT saved") != NULL);
    CHECK(app_options_read_stored(&r.app, &stored));
    CHECK_EQ_INT(MODES_D_TS590_PASS_ALL, stored.ts590_pass);   /* the old record is untouched */
}

/* OpenRRC option "audio stream": radio menu 4 toggles it live, s saves it next to the pass-through bits. */
static void test_radio_audio_stream_key(void)
{
    struct rig r;
    struct openrrc_options stored;

    rig_init(&r);
    chip_reset();
    spi_flash_construct(&r.app.flash, &chip_hal);
    CHECK(!app_audio_off_get(&r.app));
    type(&r, "r");
    clear_out(&r);
    type(&r, "?");
    CHECK(strstr(r.out, "  4  audio stream on ") != NULL);
    clear_out(&r);
    type(&r, "4");
    CHECK(app_audio_off_get(&r.app));
    CHECK(r.app.rtp_env.audio_off);
    CHECK(strstr(r.out, "audio stream  off  (s saves)") != NULL);
    clear_out(&r);
    type(&r, "?");
    CHECK(strstr(r.out, "  4  audio stream off") != NULL);
    type(&r, "s");
    CHECK(app_options_read_stored(&r.app, &stored));
    CHECK(stored.audio_off);
    type(&r, "4");
    CHECK(!app_audio_off_get(&r.app));
    CHECK(!r.app.rtp_env.audio_off);
}

/* OpenRRC option "leave radio on": radio menu 5 toggles it live, s saves it, and a control unit is told it has no effect. */
static void test_radio_leave_on_key(void)
{
    struct rig r;
    struct openrrc_options stored;

    rig_init(&r);
    chip_reset();
    spi_flash_construct(&r.app.flash, &chip_hal);
    r.app.radio.rc.cfg.control_panel = false;
    r.app.radio.rc.cfg.mode = 4;
    CHECK(!app_leave_radio_on_get(&r.app));
    type(&r, "r");
    clear_out(&r);
    type(&r, "?");
    CHECK(strstr(r.out, "  5  leave rig on off") != NULL);
    clear_out(&r);
    type(&r, "5");
    CHECK(app_leave_radio_on_get(&r.app));
    CHECK(r.app.radio.env.leave_radio_on);
    CHECK(strstr(r.out, "leave rig on  on  (s saves)") != NULL);
    CHECK(strstr(r.out, "no effect") == NULL);
    type(&r, "s");
    CHECK(app_options_read_stored(&r.app, &stored));
    CHECK(stored.leave_radio_on);
    r.app.radio.rc.cfg.control_panel = true;
    clear_out(&r);
    type(&r, "5");
    CHECK(!r.app.radio.env.leave_radio_on);
    CHECK(strstr(r.out, "no effect with this unit's role and program mode") != NULL);
    r.app.radio.rc.cfg.control_panel = false;
    r.app.radio.rc.cfg.mode = 6;
    CHECK(!app_leave_radio_on_offered(&r.app));
}

/* OpenRRC option: per-source local sidetone switches on radio menu keys k, p, w; s saves them. */
static void test_radio_sidetone_source_keys(void)
{
    struct rig r;
    struct openrrc_options stored;

    rig_init(&r);
    chip_reset();
    spi_flash_construct(&r.app.flash, &chip_hal);
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, app_sidetone_sources_get(&r.app));
    type(&r, "r");
    CHECK(strstr(r.out, "  k  key input    on ") != NULL);
    CHECK(strstr(r.out, "  p  paddle       on ") != NULL);
    CHECK(strstr(r.out, "  w  winkeyer     on ") != NULL);
    clear_out(&r);
    type(&r, "k");
    CHECK_EQ_INT(OPENRRC_SIDETONE_PADDLE | OPENRRC_SIDETONE_WINKEYER, app_sidetone_sources_get(&r.app));
    CHECK(strstr(r.out, "sidetone key input  off  (s saves)") != NULL);
    clear_out(&r);
    type(&r, "p");
    CHECK_EQ_INT(OPENRRC_SIDETONE_WINKEYER, app_sidetone_sources_get(&r.app));
    CHECK(strstr(r.out, "sidetone paddle  off  (s saves)") != NULL);
    clear_out(&r);
    type(&r, "w");
    CHECK_EQ_INT(0, app_sidetone_sources_get(&r.app));
    CHECK(strstr(r.out, "sidetone winkeyer  off  (s saves)") != NULL);
    clear_out(&r);
    type(&r, "?");
    CHECK(strstr(r.out, "  k  key input    off") != NULL);
    CHECK(strstr(r.out, "  p  paddle       off") != NULL);
    CHECK(strstr(r.out, "  w  winkeyer     off") != NULL);
    type(&r, "p");
    type(&r, "s");
    CHECK(app_options_read_stored(&r.app, &stored));
    CHECK_EQ_INT(OPENRRC_SIDETONE_PADDLE, stored.sidetone_sources);
}

static void test_audio_smooth_playout_option(void)
{
    struct rig r;
    struct openrrc_options stored;

    rig_init(&r);
    chip_reset();
    spi_flash_construct(&r.app.flash, &chip_hal);
    type(&r, "a");
    CHECK(strstr(r.out, "p  smooth RTP  on") != NULL);    /* the default */
    clear_out(&r);
    type(&r, "p");
    CHECK(strstr(r.out, "smooth RTP  off  (next call; s saves)") != NULL);
    CHECK(!rtp_smooth_playout(&r.app.rtp));
    type(&r, "s");
    CHECK(app_options_read_stored(&r.app, &stored));
    CHECK(!stored.smooth_playout);
    type(&r, "p");
    CHECK(r.app.options.smooth_playout);
    type(&r, "p");
    CHECK(!r.app.options.smooth_playout);
    type(&r, "n");
    CHECK(strstr(r.out, "loss concealment  on  (next call; s saves)") != NULL);
    CHECK(!r.app.rtp.conceal);
    type(&r, "s");
    CHECK(app_options_read_stored(&r.app, &stored));
    CHECK(stored.concealment);
    CHECK(!stored.smooth_playout);
    clear_out(&r);
    type(&r, "p");
    type(&r, "p");
    CHECK(strstr(r.out, "smooth RTP  off  (n or j keeps it on; s saves)") != NULL);
    type(&r, "n");                       /* concealment off again */
    clear_out(&r);
    type(&r, "j");
    CHECK(strstr(r.out, "adaptive delay  on  (next call; s saves)") != NULL);
    CHECK(r.app.rtp.adapt_next);
    CHECK(!r.app.rtp.adapt);
    clear_out(&r);
    type(&r, "?");
    CHECK(strstr(r.out, "j  adaptive delay  on") != NULL);
    type(&r, "s");
    CHECK(app_options_read_stored(&r.app, &stored));
    CHECK(stored.adaptive_delay);
    CHECK(!stored.concealment);

    /* Boot: the stored record reaches the RTP module. */
    rtp_set_smooth_playout(&r.app.rtp, true);
    rtp_set_concealment(&r.app.rtp, true);
    rtp_set_adaptive_delay(&r.app.rtp, false);
    CHECK(app_options_read_stored(&r.app, &r.app.options));
    app_rtp_options_apply(&r.app);
    CHECK(!r.app.rtp.smooth_next);
    CHECK(!r.app.rtp.conceal_next);
    CHECK(r.app.rtp.adapt_next);

    /* Web settings: the same options as bits, applied for the next call. */
    app_rx_playout_set(&r.app, APP_RX_SMOOTH | APP_RX_CONCEAL);
    CHECK_EQ_INT(APP_RX_SMOOTH | APP_RX_CONCEAL, app_rx_playout_get(&r.app));
    CHECK(r.app.options.smooth_playout && r.app.options.concealment && !r.app.options.adaptive_delay);
    CHECK(r.app.rtp.smooth_next && r.app.rtp.conceal_next && !r.app.rtp.adapt_next);
}

/* OpenRRC console layout: an action answers in one line and the prompt follows; the page marks the state; a log line
 * that arrives while the prompt is shown gets its own line and the prompt comes back. */
static void test_one_line_replies_states_and_log_lines(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "a");
    CHECK(strstr(r.out, "path -\r\n") != NULL && strstr(r.out, "\r\n  1  open") != NULL);   /* nothing chosen yet */
    clear_out(&r);
    type(&r, "1");
    CHECK_EQ_STR("1\r\naudio path  open\r\nopenrrc/audio> ", r.out);
    clear_out(&r);
    type(&r, "?");
    CHECK(strstr(r.out, "path open\r\n") != NULL && strstr(r.out, "\r\n  1  open                   5  1000 Hz remote") != NULL);
    clear_out(&r);
    console_actions_log(&r.con, "[    1.000] sip    info   registered");
    CHECK_EQ_STR("\r\n[    1.000] sip    info   registered\r\nopenrrc/audio> ", r.out);
    clear_out(&r);
    type(&r, "ql3");
    CHECK(strstr(r.out, "3\r\nled  normal\r\nopenrrc/led> ") != NULL);
    clear_out(&r);
    type(&r, "qd8");
    CHECK(strstr(r.out, "8\r\ndebug2  on\r\nopenrrc/debug> ") != NULL);
    clear_out(&r);
    type(&r, "\r");
    CHECK(strstr(r.out, "  8  debug2      on ") != NULL && strstr(r.out, "level 0\r\n") != NULL);
}

static bool rtp_test_open(void *c, uint16_t port, uint8_t tos) { (void)c; (void)port; (void)tos; return true; }
static void rtp_test_close(void *c) { (void)c; }
static void rtp_test_send(void *c, const uint8_t ip[4], uint16_t port, const uint8_t *d, size_t n)
{
    (void)c; (void)ip; (void)port; (void)d; (void)n;
}
static uint32_t rtp_test_now_ms(void *c) { return ((const struct rig *)c)->app.uptime_ms; }

static void test_audio_rtp_stats_and_reset(void)
{
    static const uint8_t peer[4] = { 10, 0, 0, 9 };
    struct rig r;
    struct rtp_hal rh = { &r, rtp_test_open, rtp_test_close, rtp_test_send, NULL, NULL, NULL, NULL, NULL, rtp_test_now_ms };
    uint8_t pkt[RTP_DATA_OFFSET + 8];

    rig_init(&r);
    r.app.rtp_env.call_active = true;
    rtp_init(&r.app.rtp, &rh, &r.app.rtp_env);
    CHECK(rtp_enable(&r.app.rtp, peer, 13001, peer, 13001));
    memset(pkt, 0, sizeof pkt);
    pkt[0] = 0x80;
    pkt[1] = 100;   /* A-law 8 kHz */
    pkt[11] = 1;
    pkt[14] = 160;  /* 20.0 ms */
    pkt[15] = 0;

    for (uint16_t s = 1; s <= 3; ++s) {
        const uint32_t ts = (uint32_t)s * 160u;
        pkt[2] = (uint8_t)(s >> 8);
        pkt[3] = (uint8_t)s;
        pkt[4] = (uint8_t)(ts >> 24);
        pkt[5] = (uint8_t)(ts >> 16);
        pkt[6] = (uint8_t)(ts >> 8);
        pkt[7] = (uint8_t)ts;
        r.app.uptime_ms = 1000u + (uint32_t)(s - 1u) * 20u;
        app_udp_rx(&r.app, PLATFORM_SOCKET_RTP, peer, 13001, pkt, sizeof pkt);
    }

    type(&r, "a");
    clear_out(&r);
    type(&r, "r");
    CHECK(strstr(r.out, "rx      packets 3  lost 0  late 0\r\n") != NULL);
    CHECK(strstr(r.out, "rx      reorder 0  dup 0  overflow 0\r\n") != NULL);
    CHECK(strstr(r.out, "rx      resync 0  long gap 0\r\n") != NULL);
    CHECK(strstr(r.out, "play    underrun 0  replayed 0\r\n") != NULL);
    CHECK(strstr(r.out, "eth rx  ring full 0  overrun 0  crc 0\r\n") != NULL);
    CHECK(strstr(r.out, "queue   now 3  min -  max 3  start ") != NULL);
    CHECK(strstr(r.out, "delay   0 ms  max 0 ms\r\n") != NULL);
    CHECK(strstr(r.out, "frame   160 @ 8 kHz (20.0 ms)\r\n") != NULL);

    r.app.eth.counters.rx_ring_full = 4;
    r.app.eth.counters.rx_overrun = 5;
    r.app.eth.counters.rx_crc = 6;
    clear_out(&r);
    type(&r, "r");
    CHECK(strstr(r.out, "eth rx  ring full 4  overrun 5  crc 6\r\n") != NULL);
    r.app.loop.pop_gap_max_ms = 14;
    r.app.loop.step_max_ms = 12;
    r.app.loop.step_max_where = 0x0302;
    clear_out(&r);
    type(&r, "r");
    CHECK(strstr(r.out, "loop    pop gap max 14 ms  step max 12 ms at 0302\r\n") != NULL);
    clear_out(&r);
    type(&r, "c");
    CHECK(strstr(r.out, "rtp stats reset\r\n") != NULL);
    CHECK_EQ_INT(0, r.app.loop.pop_gap_max_ms);
    CHECK_EQ_INT(0, r.app.loop.step_max_ms);
    CHECK_EQ_INT(0, (int)r.app.eth.counters.rx_ring_full);
    CHECK_EQ_INT(0, (int)r.app.eth.counters.rx_overrun);
    CHECK_EQ_INT(0, (int)r.app.eth.counters.rx_crc);
    clear_out(&r);
    type(&r, "R");   /* upper case shows them too */
    CHECK(strstr(r.out, "rx      packets 0  lost 0  late 0\r\n") != NULL);
    CHECK(strstr(r.out, "delay   -\r\n") != NULL);
    CHECK(strstr(r.out, "frame   -\r\n") != NULL);
}

/* Short frames: the packet time keeps its tenth of a millisecond. */
static void test_audio_rtp_stats_short_frames(void)
{
    struct rig r;

    rig_init(&r);
    type(&r, "a");
    r.app.rtp.stats.rx_frames = 80;
    r.app.rtp.stats.rx_rate_khz = 24;
    clear_out(&r);
    type(&r, "r");
    CHECK(strstr(r.out, "frame   80 @ 24 kHz (3.3 ms)\r\n") != NULL);
    r.app.rtp.stats.rx_frames = 40;
    r.app.rtp.stats.rx_rate_khz = 12;
    clear_out(&r);
    type(&r, "r");
    CHECK(strstr(r.out, "frame   40 @ 12 kHz (3.3 ms)\r\n") != NULL);
}

/* Every line fits 64 columns of plain ASCII with the widest values. */
static void test_audio_rtp_stats_width(void)
{
    struct rig r;
    struct rtp_stats *st;

    rig_init(&r);
    type(&r, "a");
    st = &r.app.rtp.stats;
    st->rx_packets = st->rx_lost = st->rx_reordered = st->rx_late = st->rx_dup = st->rx_overflow = UINT32_MAX;
    st->rx_resync = st->rx_long_gap = st->rx_underrun = st->rx_main_stall = UINT32_MAX;
    st->delay_cur_ms = st->delay_max_ms = UINT32_MAX;
    st->delay_valid = true;
    st->rx_frames = UINT16_MAX;
    st->rx_rate_khz = 8;
    st->queue_min = 254;
    st->queue_max = 255;
    r.app.rtp.queue_len = 255;
    r.app.eth.counters.rx_ring_full = r.app.eth.counters.rx_overrun = r.app.eth.counters.rx_crc = UINT32_MAX;
    r.app.loop.pop_gap_max_ms = r.app.loop.step_max_ms = r.app.loop.step_max_where = UINT16_MAX;
    r.app.rtp.smooth = r.app.rtp.adapt = true;
    r.app.rtp.target = 255;
    st->rx_gap_filled = st->rx_concealed = st->rx_adapt_drop = st->rx_adapt_repeat = UINT32_MAX;
    clear_out(&r);
    type(&r, "r");
    CHECK(strstr(r.out, "rx      packets 4294967295  lost 4294967295  late 4294967295\r\n") != NULL);
    CHECK(strstr(r.out, "adapt   target 255  dropped 4294967295  repeated 4294967295\r\n") != NULL);
    CHECK(strstr(r.out, "frame   65535 @ 8 kHz (8191.9 ms)\r\n") != NULL);
    size_t col = 0, lines = 0;
    for (const char *p = r.out; *p != '\0'; ++p) {
        CHECK((unsigned char)*p < 0x80u);
        if (*p == '\n') {
            CHECK(col <= 64u);
            col = 0;
            ++lines;
        } else if (*p != '\r') {
            ++col;
        }
    }
    CHECK(lines >= 8u);
    CHECK(strstr(r.out, "eth rx  ring full 4294967295  overrun 4294967295  crc 4294967295\r\n") != NULL);
    CHECK(strstr(r.out, "loop    pop gap max 65535 ms  step max 65535 ms at ffff\r\n") != NULL);
}

int main(void)
{
    RUN(test_radio_ts590_pass_through_keys);
    RUN(test_radio_audio_stream_key);
    RUN(test_radio_leave_on_key);
    RUN(test_radio_sidetone_source_keys);
    RUN(test_audio_smooth_playout_option);
    RUN(test_hwtest_output_mapping);
    RUN(test_banner_uses_crlf);
    RUN(test_trace_lines_drop_when_the_console_is_busy);
    RUN(test_log_lines_drop_when_the_console_is_flooded);
    RUN(test_flash_keys_print_format);
    RUN(test_tone_keys_drive_voices);
    RUN(test_codec_register_write_and_read);
    RUN(test_hwtest_power_codec_print_format);
    RUN(test_debug_level_steps_and_clamps);
    RUN(test_debug_menu_toggles_print_the_new_value);
    RUN(test_yaesu_rg_test_sends_both_units_and_ends_on_esc);
    RUN(test_led_patterns);
    RUN(test_audio_quality_key);
    RUN(test_one_line_replies_states_and_log_lines);
    RUN(test_detached_when_uart0_carries_com1);
    RUN(test_unavailable_action_says_so);
    RUN(test_sip_notices_drive_the_tone_player);
    RUN(test_sys_network_info_prints_the_report);
    RUN(test_sys_stun_test_queues_a_test_of_the_sip_port);
    RUN(test_sys_stun_callback_prints_the_result);
    RUN(test_sys_dns_query_waits_for_the_resolver_then_prints);
    RUN(test_sys_dns_query_gives_up);
    RUN(test_sys_udp_tools_use_their_prompts);
    RUN(test_sys_rtc_prints_the_clock_even_when_unset);
    RUN(test_sys_sntp_requests_the_configured_server);
    RUN(test_sys_mark_makes_the_next_save_write_the_backup);
    RUN(test_sys_setup_clear_needs_a_capital_y);
    RUN(test_prompt_waits_by_running_the_main_loop);
    RUN(test_sys_defaults_control_runs_the_typed_program_mode);
    RUN(test_sys_defaults_decline_and_empty_answer);
    RUN(test_sys_defaults_two_digit_program_mode);
    RUN(test_sys_defaults_ask_when_the_unit_type_differs);
    RUN(test_sys_defaults_test_preset_control);
    RUN(test_sys_defaults_test_preset_radio_stereo);
    RUN(test_sys_defaults_without_a_store_hook_change_nothing);
    RUN(test_sys_com1_rts_cts_toggles_and_applies);
    RUN(test_sys_profile_takes_one_key);
    RUN(test_sys_has_no_data_abort_key);
    RUN(test_set_attached_overrides_and_attach_restores);
    RUN(test_flash_delete_profiles_and_radio_usb_actions);
    RUN(test_audio_rtp_stats_and_reset);
    RUN(test_audio_rtp_stats_short_frames);
    RUN(test_audio_rtp_stats_width);
    return test_report("console_actions");
}
