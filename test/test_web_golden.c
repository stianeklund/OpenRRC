/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Golden pages: the info, status, /exportHTML and Serial ports settings pages, built from worst-case snapshots (every text at the length the
 * web server's snapshot can hold, every character the escaper changes, bytes >= 0x80, the largest numbers), must equal the
 * bytes in test/golden/ exactly, both built whole and rebuilt through windows of several sizes (the way the server streams
 * them). The files lock the current output, so a change to the row helper or the escaper that alters a single byte fails here.
 *
 * Regenerate after a deliberate change to the page text: OPENRRC_UPDATE_GOLDEN=1 ./test_web_golden, then review the diff. */
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "web/settings_export.h"
#include "web/status_page.h"
#include "web/web_pages.h"
#include "test.h"

#ifndef OPENRRC_GOLDEN_DIR
#error "OPENRRC_GOLDEN_DIR must name the test/golden directory"
#endif

enum { PAGE_MAX = 131072 };

static char whole[PAGE_MAX];
static char piece[2048];
static char golden[PAGE_MAX];

typedef void (*page_fn)(struct html_sink *out, const void *ctx);

/* Every character the escaper changes, plus bytes >= 0x80 (the widest escapes, 6 bytes each) and plain text. */
static void fill(char *dst, size_t cap)
{
    static const char pattern[] = "<>&\"'\xe9\xff" "a";
    for (size_t i = 0; i + 1 < cap; ++i) {
        dst[i] = pattern[i % (sizeof pattern - 1)];
    }
    dst[cap - 1] = '\0';
}

static void fill_settings(struct settings *s)
{
    for (int i = 0; i < (int)SETTING_COUNT; ++i) {
        const enum settings_id id = (enum settings_id)i;
        const struct settings_field *f = settings_field(id);
        char text[256];
        static const uint8_t ones[4] = {255, 255, 255, 255};
        switch (f->kind) {
        case SETTING_KIND_STRING:
        case SETTING_KIND_PASSWORD:
            fill(text, (size_t)f->size + 1);
            CHECK(settings_set_string(s, id, text));
            break;
        case SETTING_KIND_IPV4:
            settings_set_ipv4(s, id, ones);
            break;
        case SETTING_KIND_ACTION:
            break;
        default:
            settings_set_number(s, id, UINT32_MAX);
            break;
        }
    }
}

static struct web_snapshot *worst_snapshot(bool panel)
{
    struct web_snapshot *snap = calloc(1, sizeof *snap);
    struct settings_default_params p = {.unit = panel ? SETTINGS_UNIT_PANEL : SETTINGS_UNIT_RADIO, .program_mode = 1, .hw_rev = 7};
    settings_set_defaults(&snap->settings, &p);
    fill_settings(&snap->settings);
    snap->is_panel = panel;
    snap->hw_rev = 7;

    struct system_info_data *in = &snap->info;
    in->hw_revision = 8;
    in->sw_major = 2;
    in->sw_minor = 95;
    in->bootloader_magic_ok = true;
    in->bootloader_word = UINT32_MAX;
    in->rom_used = in->ram_used = UINT32_MAX;
    in->eth_ram_used = in->usb_ram_used = in->battery_ram_used = UINT32_MAX;
    in->reset_source = in->wdt_mode = in->last_wd_reset_code = UINT32_MAX;
    in->uptime_seconds = in->product_id = in->serial = UINT32_MAX;
    memset(in->mac, 0xff, sizeof in->mac);
    memset(in->ip, 255, 4);
    memset(in->netmask, 255, 4);
    memset(in->gateway, 255, 4);
    memset(in->dns, 255, 4);
    in->link_up = true;
    in->web_port = UINT16_MAX;
    /* The snapshot keeps these strings by reference; the lengths are the ones the port can print. */
    static char compiler[32], build[48], openrrc[24], wifi[40];
    fill(compiler, sizeof compiler);
    fill(build, sizeof build);
    fill(openrrc, sizeof openrrc);
    fill(wifi, sizeof wifi);
    in->compiler = compiler;
    in->build_stamp = build;
    in->openrrc_build = openrrc;
    in->wifi_network = wifi;

    struct status_page_input *st = &snap->status;
    st->is_panel = panel;
    st->program_mode = 1;
    st->pin_p5 = true;
    st->radio_on = true;
    st->sip_state = STATUS_SIP_CONNECTED;
    st->sip_error = UINT8_MAX;
    st->rtp_counter = 30;            /* "Stalled(n)" */
    st->udp_cmd_counter = UINT8_MAX;
    st->sip_command_timeout = INT_MIN;
    st->jitter_buffer_size = INT_MIN;
    st->jitter_delay = INT_MIN;
    st->dual_rx = UINT8_MAX;
    st->audio_packet_size = UINT8_MAX;
    st->audio_quality = 100;         /* a coding name */
    st->nat_known = true;
    st->sip_out_port = st->sip_in_port = st->audio_out_port = st->audio_in_port = INT_MIN;
    st->cmd_out_port = st->cmd_in_port = INT_MIN;
    st->external_sip_port = st->external_audio_port = st->external_cmd_port = INT_MIN;
    memset(st->other_party_ip, 255, 4);
    for (int i = 0; i < 3; ++i) {
        st->input_high[i] = (i % 2) == 0;
        st->output_high[i] = (i % 2) != 0;
    }
    st->ddns_code = UINT_MAX;
    st->ping_state = STATUS_PING_OK;
    st->ping_ms = UINT_MAX;
    st->ptt_on = true;
    st->antenna_connected = true;
    memset(st->antenna_ip, 255, 4);
    st->antenna_port = UINT_MAX;
    st->common_network = true;
    /* widest call rows: the count at its limit, the longest ages and an end cause outside the enum */
        st->calls = (struct call_history){.up_s = 0, .down_s = 0, .calls = UINT16_MAX, .last_end = UINT8_MAX, .phase = CALL_PHASE_UP};
    fill(snap->status_dns, sizeof snap->status_dns);
    fill(snap->status_profile, sizeof snap->status_profile);
    fill(snap->status_external_ip, sizeof snap->status_external_ip);
    fill(snap->status_nat, sizeof snap->status_nat);
    fill(snap->status_quality, sizeof snap->status_quality);
    /* a peer agent the MAC row decodes, padded with escapable text */
    fill(snap->status_agent, sizeof snap->status_agent);
    memcpy(snap->status_agent, "RRC1258-a1b2c3d4e5f6", 20);
    snap->status_agent[8] = '9';     /* the first digit must be 0..9 */

    web_snapshot_link_strings(snap);
    return snap;
}

/* ---- golden files ---------------------------------------------------------------------------------- */

static void check_golden(const char *name, const char *bytes, size_t len)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", OPENRRC_GOLDEN_DIR, name);
    if (getenv("OPENRRC_UPDATE_GOLDEN") != NULL) {
        FILE *f = fopen(path, "wb");
        CHECK(f != NULL);
        if (f != NULL) {
            CHECK(fwrite(bytes, 1, len, f) == len);
            fclose(f);
            fprintf(stderr, "wrote %s (%zu bytes)\n", path, len);
        }
        return;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        ++test_failures;
        fprintf(stderr, "%s: missing (run with OPENRRC_UPDATE_GOLDEN=1 to create it)\n", path);
        return;
    }
    const size_t got = fread(golden, 1, sizeof golden, f);
    fclose(f);
    if (got == len && memcmp(golden, bytes, len) == 0) {
        return;
    }
    size_t at = 0;
    while (at < len && at < got && golden[at] == bytes[at]) {
        ++at;
    }
    ++test_failures;
    char actual[600];
    snprintf(actual, sizeof actual, "%s.actual", name);
    FILE *a = fopen(actual, "wb");
    if (a != NULL) {
        fwrite(bytes, 1, len, a);
        fclose(a);
    }
    fprintf(stderr, "%s: differs from the golden file at byte %zu (golden %zu bytes, built %zu bytes); built page saved as %s\n",
            name, at, got, len, actual);
}

/* Builds the page whole, measures it through an empty window, rebuilds it through windows of several sizes and
 * compares every piece, then compares the page with its golden file. */
static void check_page(const char *name, page_fn build, const void *ctx)
{
    struct html_sink full;
    html_sink_init(&full, whole, sizeof whole);
    build(&full, ctx);
    CHECK(!full.overflow);
    const size_t total = html_sink_finish(&full);
    CHECK(total > 0 && total < sizeof whole - 1);
    CHECK_EQ_INT(total, strlen(whole));        /* the pages hold no NUL byte */

    struct html_sink measure;
    html_sink_init_window(&measure, NULL, 0, 0);
    build(&measure, ctx);
    CHECK_EQ_INT(total, html_sink_finish(&measure));

    static const size_t sizes[] = {1, 37, 511, 512, 1460};
    for (size_t k = 0; k < sizeof sizes / sizeof sizes[0]; ++k) {
        const size_t size = sizes[k];
        if (size == 1 && total > 16384) {
            continue;                            /* one pass per byte: too slow for the long report */
        }
        size_t offset = 0;
        while (offset < total) {
            struct html_sink win;
            html_sink_init_window(&win, piece, size, offset);
            build(&win, ctx);
            CHECK_EQ_INT(total, html_sink_finish(&win));
            const size_t want = total - offset < size ? total - offset : size;
            CHECK_EQ_INT(want, win.len);
            if (win.len != want || memcmp(piece, whole + offset, win.len) != 0) {
                ++test_failures;
                fprintf(stderr, "%s: window of %zu at %zu differs from the whole page\n", name, size, offset);
                break;
            }
            offset += win.len;
        }
    }

    check_golden(name, whole, total);
}

/* ---- pages ----------------------------------------------------------------------------------------- */

static void build_info(struct html_sink *out, const void *ctx)
{
    web_page_info(out, ctx);
}

static void build_status(struct html_sink *out, const void *ctx)
{
    web_page_status(out, ctx);
}

static void build_settings_p2(struct html_sink *out, const void *ctx)
{
    (void)web_page_settings(out, ctx, NULL, "P2");   /* Serial ports, with the baud rate table (html_sink_row) */
}

/* The same writers web_server.c hands to the report (write_export_info, write_export_status). */
static void export_info(const void *ctx, struct html_sink *out)
{
    web_page_info_table(out, &((const struct web_snapshot *)ctx)->info);
}

static void export_status(const void *ctx, struct html_sink *out)
{
    status_page_write(out, &((const struct web_snapshot *)ctx)->status);
}

/* A caption with every escapable character around the key, so the label side of each row is escaped too. */
static const char *escaped_label(void *ctx, enum settings_id id)
{
    static char text[64];
    (void)ctx;
    snprintf(text, sizeof text, "\xe9<%s>&\"'\xff", settings_field(id)->key);
    return text;
}

struct export_case {
    const struct web_snapshot *snap;
    bool labels;
    bool include_passwords;
};

static void build_export(struct html_sink *out, const void *ctx)
{
    const struct export_case *c = ctx;
    const struct settings_export_html env = {
        .settings = &c->snap->settings,
        .write_info = export_info,
        .write_status = export_status,
        .write_ctx = c->snap,
        .label = c->labels ? escaped_label : NULL,
        .include_passwords = c->include_passwords,
    };
    settings_export_html_write(out, &env);
}

static void test_info_page(void)
{
    struct web_snapshot *snap = worst_snapshot(false);
    check_page("info_worst.htm", build_info, snap);
    snap->info.openrrc_build = "";              /* no build ID: the stock rows */
    check_page("info_no_build_id.htm", build_info, snap);
    free(snap);
}

static void test_status_page(void)
{
    struct web_snapshot *radio = worst_snapshot(false);
    struct web_snapshot *panel = worst_snapshot(true);
    check_page("status_radio_worst.htm", build_status, radio);
    check_page("status_panel_worst.htm", build_status, panel);
    free(radio);
    free(panel);
}

static void test_export_html(void)
{
    struct web_snapshot *radio = worst_snapshot(false);
    struct web_snapshot *panel = worst_snapshot(true);
    const struct export_case masked = {radio, true, false};
    const struct export_case clear = {panel, false, true};
    check_page("export_radio_labels_masked.html", build_export, &masked);
    check_page("export_panel_keys_passwords.html", build_export, &clear);
    free(radio);
    free(panel);
}

static void test_settings_page(void)
{
    struct web_snapshot *snap = worst_snapshot(false);
    check_page("settings_serial_p2.htm", build_settings_p2, snap);
    free(snap);
}

/* The row helper has no fixed-size row buffer: it escapes straight into the sink, so a text far beyond 512 bytes
 * (unreachable from any page today) is written whole, also through windows. */
static void build_long_row(struct html_sink *out, const void *ctx)
{
    html_sink_row(out, ctx, ctx);
}

static void test_long_row_is_not_cut(void)
{
    static char text[301];
    memset(text, 0xff, sizeof text - 1);         /* 300 x "&#255;" = 1800 bytes per cell */
    struct html_sink s;
    html_sink_init(&s, whole, sizeof whole);
    build_long_row(&s, text);
    CHECK(!s.overflow);
    CHECK_EQ_INT(8 + 1800 + 9 + 1800 + 11, html_sink_finish(&s));
    CHECK(strncmp(whole, "<tr><td>&#255;", 14) == 0);
    CHECK(strncmp(whole + 8 + 1800, "</td><td>&#255;", 15) == 0);
    CHECK(strcmp(whole + s.len - 17, "&#255;</td></tr>\n") == 0);
    struct html_sink win;
    html_sink_init_window(&win, piece, 100, 1700);
    build_long_row(&win, text);
    CHECK_EQ_INT(s.len, html_sink_finish(&win));
    CHECK(memcmp(piece, whole + 1700, 100) == 0);
}

int main(void)
{
    RUN(test_long_row_is_not_cut);
    RUN(test_info_page);
    RUN(test_status_page);
    RUN(test_export_html);
    RUN(test_settings_page);
    return test_report("web_golden");
}
