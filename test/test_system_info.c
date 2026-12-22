/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "system/system_info.h"
#include "fw_webmisc_vectors.h"
#include "test.h"

static struct system_info_data sample(void)
{
    struct system_info_data d = {0};
    d.hw_revision = 5;
    d.sw_major = 2;
    d.sw_minor = 95;
    d.bootloader_magic_ok = true;
    d.bootloader_word = 0x0205;
    d.compiler = "4.6.2";
    d.build_stamp = "May  4 2019 08:32:26";
    d.rom_used = 487376;
    d.ram_used = 44304;
    d.eth_ram_used = 3000;
    d.usb_ram_used = 16376;
    d.battery_ram_used = 4;
    d.reset_source = 0x1;
    d.wdt_mode = 0x0;
    d.last_wd_reset_code = 14;
    d.uptime_seconds = 3 * 86400u + 5 * 3600u + 7 * 60u + 9u;
    d.product_id = 7;
    d.serial = 12345;
    const uint8_t mac[6] = {0x00, 0x1b, 0x2c, 0x3d, 0x4e, 0x5f};
    memcpy(d.mac, mac, 6);
    const uint8_t ip[4] = {192, 168, 1, 50}, nm[4] = {255, 255, 255, 0}, gw[4] = {192, 168, 1, 1}, dns[4] = {8, 8, 8, 8};
    memcpy(d.ip, ip, 4);
    memcpy(d.netmask, nm, 4);
    memcpy(d.gateway, gw, 4);
    memcpy(d.dns, dns, 4);
    d.link_up = true;
    d.wifi_network = "none";
    d.web_port = 80;
    return d;
}

static void test_uptime_format(void)
{
    char out[SYSTEM_INFO_UPTIME_MAX];
    system_info_format_uptime(3 * 86400u + 5 * 3600u + 7 * 60u + 9u, out, sizeof out);
    CHECK_EQ_STR("3 days, 5 hours", out);   /* OpenRRC wording, not v2.95 */
    system_info_format_uptime(0, out, sizeof out);
    CHECK_EQ_STR("less than a minute", out);
    system_info_format_uptime(119, out, sizeof out);
    CHECK_EQ_STR("1 minute", out);
    system_info_format_uptime(3600 + 7 * 60, out, sizeof out);
    CHECK_EQ_STR("1 hour, 7 minutes", out);
    system_info_format_uptime(86399, out, sizeof out);
    CHECK_EQ_STR("23 hours, 59 minutes", out);
    system_info_format_uptime(86400, out, sizeof out);
    CHECK_EQ_STR("1 day, 0 hours", out);
    system_info_format_uptime(0xffffffffu, out, sizeof out); /* 49710 days, 6:28:15 */
    CHECK_EQ_STR("49710 days, 6 hours", out);
}

static void test_bootloader_version(void)
{
    struct system_info_data d = sample();
    uint8_t maj = 0, min = 0;
    char out[16];
    CHECK_EQ_INT(2, system_info_bootloader_version(&d, &maj, &min));
    CHECK_EQ_INT(2, maj);
    CHECK_EQ_INT(5, min);
    system_info_format_bootloader(&d, out, sizeof out);
    char expected[16];
    snprintf(expected, sizeof expected, FW_WEB_FMT_VERSION_NUM, 2u, 5u);
    CHECK_EQ_STR(expected, out);
    d.bootloader_magic_ok = false;
    CHECK_EQ_INT(1, system_info_bootloader_version(&d, &maj, &min));
    CHECK_EQ_INT(1, maj);
    CHECK_EQ_INT(7, min);
    system_info_format_bootloader(&d, out, sizeof out);
    CHECK_EQ_STR(FW_WEB_BOOTLOADER_LEGACY, out);
}

/* Every line of a report under 64 columns, plain ASCII. */
static void check_console_lines(const char *text)
{
    for (const char *line = text; *line != '\0';) {
        const char *end = strchr(line, '\n');
        CHECK(end != NULL && end - line <= 64);
        if (end == NULL)
            return;
        for (const char *c = line; c < end; ++c)
            CHECK(*c >= 0x20 && *c < 0x7f);
        line = end + 1;
    }
}

/* OpenRRC's own report layout (console `v`, boot banner): every line under 64 columns, plain ASCII. */
static void test_console_report_layout(void)
{
    struct system_info_data d = sample();
    static const char want[] =
        "product      RRC-1258 MkII, hw revision 5\n"
        "firmware     OpenRRC 2.95\n"
        "built        May  4 2019 08:32:26, gcc 4.6.2\n"
        "bootloader   2.5\n"
        "flash        19.9 KB free of 495.8 KB\n"
        "main ram     20.7 KB free of 64.0 KB (stacks included)\n"
        "eth ram      984 bytes free of 3.8 KB\n"
        "usb ram      8 bytes free of 16.0 KB\n"
        "battery ram  1.9 KB free of 2.0 KB\n"
        "reset        source 1, watchdog mode 0\n"
        "uptime       3d 05:07:09\n";
    char got[512];

    CHECK_EQ_INT((int)strlen(want), (int)system_info_console_report(&d, got, sizeof got));
    CHECK_EQ_STR(want, got);

    check_console_lines(got);

    d.mini_variant = true;
    d.hw_revision = 3;
    d.bootloader_magic_ok = false;
    d.uptime_seconds = 0xffffffffu;
    system_info_console_report(&d, got, sizeof got);
    CHECK(strstr(got, "product      RRC-1258 K3/0 Mini, hw revision 3\n") != NULL);
    CHECK(strstr(got, "bootloader   <= 1.7\n") != NULL);
    CHECK(strstr(got, "uptime       49710d 06:28:15\n") != NULL);
    CHECK_EQ_INT(0, (int)system_info_console_report(&d, got, 40)); /* truncation is reported */
}

/* OpenRRC's sys `0` layout, with realistic sample numbers for an idle unit. */
static void test_memory_map_layout(void)
{
    const struct system_memory_map m = {
        .rom_end = 0x773d0, .ram_start = 0x40000000, .ram_end = 0x4000ad10, .free_start = 0x4000ad10,
        .sys_stack_low = 0x4000ebd8, .sys_stack_top = 0x4000f8f0,
        .irq_stack_low = 0x4000fde8, .irq_stack_top = 0x4000fef4,
        .heap_max_block = 18401,
    };
    static const char want[] =
        "region       start     end         bytes\n"
        "rom          00000000  000773d0   488400\n"
        "ram data     40000000  4000ad10    44304\n"
        "sys stack    4000ebd8  4000f8f0     3352\n"
        "irq stack    4000fde8  4000fef4      268\n"
        "headroom     sys stack 16072, irq stack 1272\n"
        "heap         18401 largest free block\n";
    char got[320];

    CHECK_EQ_INT((int)strlen(want), (int)system_info_memory_map(&m, got, sizeof got));
    CHECK_EQ_STR(want, got);
    check_console_lines(got);
    CHECK_EQ_INT(0, (int)system_info_memory_map(&m, got, 40)); /* truncation is reported */

    struct system_memory_map heap_used = m;
    heap_used.free_start = 0x4000ad10 + 72; /* a heap break above .bss is not free */
    system_info_memory_map(&heap_used, got, sizeof got);
    CHECK(strstr(got, "headroom     sys stack 16000, ") != NULL);
}

static void test_info_rows(void)
{
    const struct system_info_data d = sample();
    struct system_info_row rows[SYSTEM_INFO_ROW_MAX];
    const size_t n = system_info_rows(&d, rows, SYSTEM_INFO_ROW_MAX);
    static const char *const names[] = {
        /* OpenRRC wording, not v2.95 (which shows Company: Microbit first and short row names) */
        "Firmware", "Product", "PID", "Version", "Hardware revision", "Firmware version", "Bootloader", "Compiler",
        "Build timestamp", "Program flash", "Main RAM", "Ethernet RAM", "USB RAM", "Battery RAM", "Reset source", "Last watchdog reset",
        "Uptime", "", "Serial number", "MAC address", "IP address", "Netmask", "Gateway", "DNS", "Wi-Fi network",
        "HTTP port"};
    CHECK_EQ_INT(sizeof names / sizeof names[0], n);
    for (size_t i = 0; i < n && i < sizeof names / sizeof names[0]; ++i)
        CHECK_EQ_STR(names[i], rows[i].name);
    CHECK_EQ_STR("7", rows[2].value);
    CHECK_EQ_STR("4", rows[3].value);
    CHECK_EQ_STR("2.95", rows[5].value);
    CHECK_EQ_STR("2.5", rows[6].value);
    CHECK_EQ_STR("19.9 KB free of 495.8 KB", rows[9].value);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR("20.7 KB free of 64.0 KB", rows[10].value);
    CHECK_EQ_STR("984 bytes free of 3.8 KB", rows[11].value);
    CHECK_EQ_STR("8 bytes free of 16.0 KB", rows[12].value);
    CHECK_EQ_STR("1 [0]", rows[14].value); /* deviation: v2.95 ends this value in a newline, which lands inside the table cell */
    CHECK_EQ_STR("00:1b:2c:3d:4e:5f", rows[19].value);
    CHECK_EQ_STR("192.168.1.50", rows[20].value);
    CHECK_EQ_STR("8.8.8.8", rows[23].value);
    CHECK_EQ_STR("80", rows[25].value);
    CHECK_EQ_INT(3, (int)system_info_rows(&d, rows, 3)); /* never writes past `max` */
}

/* OpenRRC deviation: the build ID follows "Build" in the report and on the Info page; without one both stay stock. */
static void test_openrrc_build_id(void)
{
    struct system_info_data d = sample();
    struct system_info_row rows[SYSTEM_INFO_ROW_MAX];
    char stock[512], got[512];

    CHECK(system_info_console_report(&d, stock, sizeof stock) > 0);
    d.openrrc_build = "";
    system_info_console_report(&d, got, sizeof got);
    CHECK_EQ_STR(stock, got);
    CHECK(strstr(got, "firmware     OpenRRC 2.95\n") != NULL);
    CHECK_EQ_INT(26, (int)system_info_rows(&d, rows, SYSTEM_INFO_ROW_MAX));

    d.openrrc_build = "32bef95-dirty";
    CHECK_EQ_INT((int)strlen(stock) + 16, (int)system_info_console_report(&d, got, sizeof got));
    CHECK(strstr(got, "firmware     OpenRRC 2.95 (32bef95-dirty)\n") != NULL);

    const size_t n = system_info_rows(&d, rows, SYSTEM_INFO_ROW_MAX);
    CHECK_EQ_INT(27, (int)n);
    CHECK_EQ_STR("Build timestamp", rows[8].name);
    CHECK_EQ_STR("OpenRRC build", rows[9].name);
    CHECK_EQ_STR("32bef95-dirty", rows[9].value);

    /* One row at a time, as the web pages stream them: an absent or unknown row leaves `row` unchanged. */
    struct system_info_row row = {"untouched", "untouched"};
    CHECK(system_info_row(&d, SYSTEM_INFO_OPENRRC, &row));
    CHECK_EQ_STR("OpenRRC build", row.name);
    CHECK_EQ_STR("32bef95-dirty", row.value);
    CHECK(system_info_row(&d, SYSTEM_INFO_IP, &row));
    CHECK_EQ_STR("192.168.1.50", row.value);
    d.openrrc_build = NULL;
    CHECK(!system_info_row(&d, SYSTEM_INFO_OPENRRC, &row));
    CHECK(!system_info_row(&d, SYSTEM_INFO_FIELD_COUNT, &row));
    CHECK_EQ_STR("192.168.1.50", row.value);
    CHECK_EQ_STR("Program flash", rows[10].name);
    CHECK_EQ_STR("2.95", rows[5].value);
}

struct wdt_fake {
    unsigned feeds, starts, quiesces;
    uint32_t last_ticks, battery;
    bool start_ok;
    int order[8];
    int steps;
};
static void w_feed(void *c) { ((struct wdt_fake *)c)->feeds++; }
static bool w_start(void *c, uint32_t t)
{
    struct wdt_fake *f = c;
    f->starts++;
    f->last_ticks = t;
    f->order[f->steps++] = 3;
    return f->start_ok;
}
static void w_ack(void *c) { (void)c; }
static void w_bw(void *c, uint32_t v)
{
    struct wdt_fake *f = c;
    f->battery = v;
    f->order[f->steps++] = 1;
}
static uint32_t w_br(void *c) { return ((struct wdt_fake *)c)->battery; }
static void w_usb(void *c)
{
    struct wdt_fake *f = c;
    f->quiesces++;
    f->order[f->steps++] = 2;
}

static void test_reset_sequence(void)
{
    struct wdt_fake f = {0};
    f.start_ok = true;
    const struct system_wdt_hal hal = {&f, w_feed, w_start, w_ack, w_bw, w_br, w_usb};
    CHECK(system_reset_after(&hal, 10, 9));
    CHECK_EQ_INT(10000, f.last_ticks);
    CHECK_EQ_INT(9, system_last_reset_reason(&hal));
    CHECK_EQ_INT(1, f.order[0]); /* reason first, then USB, then the watchdog */
    CHECK_EQ_INT(2, f.order[1]);
    CHECK_EQ_INT(3, f.order[2]);
    f.start_ok = false;
    CHECK(!system_reset_after(&hal, 100, 18));
    CHECK_EQ_INT(100000, f.last_ticks);
}

/* Measurement builds: the lwIP high-water lines after the memory map (an OpenRRC addition, never in the normal images). */
static void test_net_memory_lines(void)
{
    struct system_net_memory m = {
        .heap = {.max = 18400, .size = 18432, .used = 1234, .err = 2},
        .pool = {.max = 25, .size = 25, .used = 3, .err = 1},
        .memp = {{4, 8, 1, 0}, {0, 1, 0, 0}, {6, 10, 5, 0}, {5, 5, 2, 3}, {4, 4, 4, 0}, {12, 12, 0, 1}},
        .tcp_aborts = 7,
    };
    static const char want[] =
        "lwip heap    max 18400 of 18432, used 1234, err 2\n"
        "lwip pool    max 25 of 25, used 3, err 1\n"
        "lwip memp    pbuf 4/8 raw 0/1 udp 6/10\n"
        "             tcp 5/5 listen 4/4 seg 12/12\n"
        "             err 4\n"
        "lwip tcp     7 open connections aborted\n";
    char got[256];

    CHECK_EQ_INT((int)strlen(want), (int)system_info_net_memory(&m, got, sizeof got));
    CHECK_EQ_STR(want, got);
    CHECK_EQ_INT(0, (int)system_info_net_memory(&m, got, 60));   /* truncation is reported */
    /* Worst case with the memory map still fits the console report buffer (console_actions TEXT_MAX * 4 = 640). */
    struct system_net_memory big;
    uint32_t *w = (uint32_t *)&big;
    for (size_t i = 0; i < sizeof big / sizeof *w; ++i)
        w[i] = 65535;                    /* lwIP 1.2 counters are u16 */
    big.tcp_aborts = UINT32_MAX;
    const struct system_memory_map map = {
        .rom_end = 0xffffffff, .ram_start = 0, .ram_end = 0xffffffff, .free_start = 0,
        .sys_stack_low = 0xffffffff, .sys_stack_top = 0, .irq_stack_low = 0xffffffff, .irq_stack_top = 0,
        .heap_max_block = 0x7fffffff,
    };
    static char both[640];
    const size_t map_len = system_info_memory_map(&map, both, sizeof both);
    CHECK(map_len > 0);
    CHECK(system_info_net_memory(&big, both + map_len, sizeof both - map_len) > 0);
    check_console_lines(both);   /* the 16-bit worst case fits 64 columns too */
}

int main(void)
{
    RUN(test_uptime_format);
    RUN(test_bootloader_version);
    RUN(test_console_report_layout);
    RUN(test_memory_map_layout);
    RUN(test_net_memory_lines);
    RUN(test_info_rows);
    RUN(test_openrrc_build_id);
    RUN(test_reset_sequence);
    return test_report("system_info");
}
