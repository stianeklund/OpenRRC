/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Page generators. */
#include "web/web_pages.h"
#include "web/web_layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "web/web_ui_gen.h"
#include "test.h"

static char page[32768];

static struct web_snapshot *make_snapshot(bool panel)
{
    struct web_snapshot *snap = calloc(1, sizeof *snap);
    struct settings_default_params p = {.unit = panel ? SETTINGS_UNIT_PANEL : SETTINGS_UNIT_RADIO, .program_mode = 1, .hw_rev = 7};
    settings_set_defaults(&snap->settings, &p);
    snap->is_panel = panel;
    snap->hw_rev = 7;
    web_snapshot_link_strings(snap);
    return snap;
}

#ifndef OPENRRC_SOURCE_DIR
#error "OPENRRC_SOURCE_DIR must name the source tree"
#endif

/* A file of the source tree as text; returns its length, 0 when it cannot be read or does not fit. */
static size_t read_source(const char *rel, char *buf, size_t cap)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", OPENRRC_SOURCE_DIR, rel);
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return 0;
    }
    size_t n = fread(buf, 1, cap - 1u, f);
    const bool whole = feof(f) != 0 || fgetc(f) == EOF;
    fclose(f);
    buf[n] = '\0';
    return whole ? n : 0;
}

static struct html_sink begin(void)
{
    struct html_sink s;
    html_sink_init(&s, page, sizeof page);
    return s;
}

static void test_frameset_title_is_escaped_and_mkii(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    settings_set_string(&snap->settings, SETTING_UNIT_ID, "<Lab>");
    struct html_sink s = begin();
    web_page_frameset(&s, snap);
    CHECK(!s.overflow);
    CHECK(strstr(page, "HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n\r\n") == page);
    CHECK(strstr(page, "<title>RRC-1258 MkII: Radio [&#60;Lab&#62;]</title>") != NULL);
    CHECK(strstr(page, "name=\"banner\"") && strstr(page, "src=\"left.htm\"") && strstr(page, "src=\"info.htm\""));
    CHECK(strstr(page, "<frameset cols=\"220,*,0\">") != NULL);   /* deviation: not fixed at 420; help starts closed */
    CHECK(strstr(page, "<frameset rows=\"60,*\" frameborder=\"0\" border=\"0\" framespacing=\"0\">") != NULL);
    snap->hw_rev = 3;
    snap->is_panel = true;
    s = begin();
    web_page_frameset(&s, snap);
    CHECK(strstr(page, "<title>RRC-1258: Control [") != NULL);
    free(snap);
}

/* Every HTML page starts with the v2.95 answer header, byte for byte. */
static void test_pages_start_with_the_html_header(void)
{
    char head[640];
    struct html_sink s = begin();
    web_page_empty(&s);
    size_t n = http_build_html_header(head, sizeof head, false, NULL);
    CHECK(n < sizeof head);
    CHECK(strncmp(page, head, n) == 0);
    CHECK_EQ_STR("<body>\r\n</body>\r\n</html>\r\n", page + n);

    struct web_snapshot *snap = make_snapshot(false);
    settings_set_string(&snap->settings, SETTING_UNIT_ID, "<Lab>");
    s = begin();
    web_page_frameset(&s, snap);
    n = http_build_html_header(head, sizeof head, false, "RRC-1258 MkII: Radio [&#60;Lab&#62;]");
    CHECK(strncmp(page, head, n) == 0);
    CHECK(strncmp(page + n, "<frameset", 9) == 0);

    s = begin();
    web_page_menu(&s, snap);
    n = http_build_html_header(head, sizeof head, true, NULL);
    CHECK(strncmp(page, head, n) == 0);
    CHECK(strncmp(page + n, "<body>\r\n", 8) == 0);
    free(snap);
}

static void test_menu_lists_every_page_without_login_button(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    static const char *const expect[] = {"'info.htm'", "'status.htm'", "'wifiscan.htm'", "'profiles'",
                                         "'settings.htm?P0'", "'settings.htm?P1'", "'settings.htm?P2'",
                                         "'settings.htm?P3'", "'settings.htm?P4'", "'settings.htm?P5'",
                                         "'settings.htm?P6'", "'settings.htm?P7'", "'settings.htm?P8'",
                                         "'importBin'", "data-p=\"update.htm boot.htm\"", "'restart.htm'"};
    static const char *const sections[] = {">Overview<", ">Configuration<", ">Diagnostics<", ">Maintenance<"};
    snap->info.openrrc_build = "abc1234";
    struct html_sink s = begin();
    web_page_menu(&s, snap);
    CHECK(!s.overflow);
    CHECK(strstr(page, "href=\"contents.css?v=10\"") != NULL);
    CHECK(strstr(page, "function change_frames(main_page, help_page)") != NULL);   /* inline, not in the cached utils.js */
    CHECK(strstr(page, "p.indexOf(' ' + main_page + ' ') >= 0 ? 'on' : ''") != NULL);
    CHECK(strstr(page, "var showHelp = help_page !== 'empty.htm';\nif (showHelp) parent.help.location = help_page;") != NULL);
    CHECK(strstr(page, "fs[1].cols = !showHelp ? '220,*,0' : parent.innerWidth > 1240 ? '220,720,*' : '220,*,320';") != NULL);
    for (size_t i = 0; i < sizeof expect / sizeof expect[0]; ++i) {
        if (strstr(page, expect[i]) == NULL) {
            fprintf(stderr, "menu misses %s\n", expect[i]);
            ++test_failures;
        }
    }
    const char *last = page;
    for (size_t i = 0; i < sizeof sections / sizeof sections[0]; ++i) {   /* the four sections, in order */
        const char *at = strstr(last, sections[i]);
        CHECK(at != NULL);
        last = at != NULL ? at : last;
    }
    CHECK(strstr(page, "<nav aria-label=\"Device navigation\"><div class=\"sec\">Overview</div>") != NULL);
    CHECK(strstr(page, "addEventListener('DOMContentLoaded', function () { mark_page('info.htm'); });") != NULL);
    CHECK(strstr(page, "a[i].setAttribute('aria-current', 'page');") != NULL);
    CHECK(strstr(page, "</nav><div class=\"foot\">OpenRRC<span>abc1234</span></div>") != NULL);
    CHECK(strstr(page, " settings<") == NULL);          /* no repeated "settings" in the captions */
    CHECK(strstr(page, "'exportHTML'") == NULL && strstr(page, "settingsHelp.htm") == NULL);   /* on Backup & firmware */
    CHECK(strstr(page, "device-role.htm") == NULL);     /* the role is on the Radio page, not a page of its own */
    CHECK(strstr(page, "Firmware</a>") == NULL && strstr(page, "Backup &amp; restore</a>") == NULL);   /* one entry for both */
    CHECK(strstr(page, "<img") == NULL);                 /* the logo is in the banner */
    CHECK(strstr(page, "Log in / Status") == NULL && strstr(page, "$loginBtn") == NULL);
    free(snap);
}

static void test_static_assets(void)
{
    struct html_sink s = begin();
    web_page_robots(&s);
    CHECK_EQ_STR("HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\nUser-agent: *\r\nDisallow:\r\n", page);
    /* The browser assets go out as stored: a gzip member behind a head with Content-Encoding: gzip. That each member unpacks to
     * exactly its source file is the web_assets_gen ctest; the source text is checked below. */
    static const char head_fmt[] = "HTTP/1.1 200 OK\r\nContent-Type: text/%s\r\nContent-Encoding: gzip\r\n"
                                   "Cache-Control: max-age=86400, public\r\n\r\n";
    static const uint8_t gz_head[10] = {0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xff};
    const struct { void (*fn)(struct html_sink *); const uint8_t *gz; size_t len; size_t size; const char *type; } assets[] = {
        {web_page_main_css, WEB_MAIN_CSS_GZ, sizeof WEB_MAIN_CSS_GZ, WEB_MAIN_CSS_SIZE, "css"},
        {web_page_contents_css, WEB_CONTENTS_CSS_GZ, sizeof WEB_CONTENTS_CSS_GZ, WEB_CONTENTS_CSS_SIZE, "css"},
        {web_page_utils_js, WEB_UTILS_JS_GZ, sizeof WEB_UTILS_JS_GZ, WEB_UTILS_JS_SIZE, "javascript"},
    };
    for (size_t i = 0; i < sizeof assets / sizeof assets[0]; ++i) {
        s = begin();
        assets[i].fn(&s);
        const size_t n = html_sink_finish(&s);
        char head[128];
        const size_t h = (size_t)snprintf(head, sizeof head, head_fmt, assets[i].type);
        CHECK(!s.overflow && n == h + assets[i].len);
        CHECK(memcmp(page, head, h) == 0);
        CHECK(memcmp(page + h, assets[i].gz, assets[i].len) == 0);
        CHECK(memcmp(page + h, gz_head, sizeof gz_head) == 0);
        const uint8_t *t = (const uint8_t *)page + n - 4u;   /* ISIZE: the unpacked length */
        CHECK_EQ_INT((int)assets[i].size, (int)((uint32_t)t[0] | (uint32_t)t[1] << 8 | (uint32_t)t[2] << 16 | (uint32_t)t[3] << 24));
        CHECK(assets[i].len < assets[i].size * 6u / 10u);   /* the point of storing them packed */
    }
    CHECK(sizeof WEB_MAIN_CSS_GZ + sizeof WEB_CONTENTS_CSS_GZ <= 2700u);   /* flash budget of both sheets */

    char css[8192];
    CHECK(read_source("src/web/ui/main.css", css, sizeof css) == WEB_MAIN_CSS_SIZE);
    CHECK(strstr(css, "@media (prefers-color-scheme: dark)") != NULL);
    CHECK(strstr(css, "tr:first-child:has(b) td") != NULL);   /* header row of the data tables, not of the forms */
    CHECK(strstr(css, ".ok{color:") != NULL && strstr(css, ".bad{color:") != NULL);
    /* Graphite and paper surfaces of the identity sheet (Orbital Link). */
    CHECK(strstr(css, "--bg:#f6f5f2") != NULL && strstr(css, "--bg:#18191b") != NULL);
    CHECK(strstr(css, "--card:#25292e") != NULL && strstr(css, "--bd:#353b43") != NULL);
    CHECK(strstr(css, "--mark:#bc552d") != NULL);          /* the accent marks; the logo's #C65322 is not a UI colour */
    CHECK(strstr(css, "--btn:#b84e1b") != NULL);           /* primary buttons */
    CHECK(strstr(css, "c65322") == NULL);
    CHECK(strstr(css, ".b2{") != NULL && strstr(css, ".b3{") != NULL);   /* secondary and destructive buttons */
    /* docs/web_design.md: a submitting <button> is primary like input[type=submit]; type=button stays neutral; OFF is neutral */
    CHECK(strstr(css, "input[type=submit],button:not([type=button]),.btn{background:var(--btn)") != NULL);
    CHECK(strstr(css, "input.bad{color:var(--ink);border-color:var(--bd)}") != NULL);
    CHECK(strstr(css, "height:32px") != NULL && strstr(css, "--on-btn:#f7f8f8") != NULL && strstr(css, "--on-btn:#fff") == NULL);
    CHECK(strstr(css, ".warn") == NULL);   /* no warning-coloured buttons */
    CHECK(strstr(css, "input.ok") != NULL && strstr(css, ".bn{") != NULL && strstr(css, ".bad") != NULL);
    CHECK(strstr(css, ".acc summary") != NULL && strstr(css, ".m{font:12px var(--mono)}") != NULL);
    CHECK(strstr(css, "border-radius:7px") != NULL);
    CHECK(strstr(css, "@font-face") == NULL && strstr(css, "url(") == NULL);   /* nothing else to fetch */
    CHECK(strstr(css, "gradient") == NULL && strstr(css, "box-shadow:0") == NULL);   /* flat surfaces */
    CHECK(read_source("src/web/ui/contents.css", css, sizeof css) == WEB_CONTENTS_CSS_SIZE);
    CHECK(strstr(css, "a.on{background:var(--act);border-color:var(--mark)") != NULL);   /* the chosen entry */
    CHECK(strstr(css, "border-left:2px solid transparent") != NULL && strstr(css, "border-radius") == NULL);   /* square 2 px bar, as in the identity sheet */
    CHECK(strstr(css, ".sec{") != NULL && strstr(css, ".foot{") != NULL);
    CHECK(strstr(css, "html{background:var(--side)") != NULL);
    char js[4096];
    CHECK(read_source("src/web/ui/utils.js", js, sizeof js) == WEB_UTILS_JS_SIZE);
    CHECK(strstr(js, "function swapPwdMode(") != NULL);
    CHECK(strstr(js, "function ipfnc(init, sel)") != NULL);
    CHECK(strstr(js, "window.addEventListener('load',") != NULL);   /* not window.onload: settings P0 sets body onload */
    CHECK(strstr(js, "querySelectorAll('.overview.status tr')") != NULL);
    CHECK(strstr(js, "function nav(a, help)") != NULL);   /* the Network tabs */
}

/* The words of the utils.js rule that gives a status value the class `cls`: the alternatives of "/^(a|b|c)/" in front of
 * ".test(c.textContent)) { c.className = '<cls>'". */
static bool colour_rule(const char *js, const char *cls, char *words, size_t cap)
{
    char tail[96];
    snprintf(tail, sizeof tail, ")/.test(c.textContent)) { c.className = '%s'", cls);
    const char *end = strstr(js, tail);
    if (end == NULL) {
        return false;
    }
    const char *start = end;
    while (start > js && strncmp(start, "/^(", 3) != 0) {
        --start;
    }
    if (strncmp(start, "/^(", 3) != 0 || (size_t)(end - start - 3) >= cap) {
        return false;
    }
    memcpy(words, start + 3, (size_t)(end - start - 3));
    words[end - start - 3] = '\0';
    return true;
}

static bool starts_with_word(const char *text, const char *words)
{
    for (const char *w = words; *w != '\0';) {
        size_t n = strcspn(w, "|");
        if (n > 0 && strncmp(text, w, n) == 0) {
            return true;
        }
        w += n + (w[n] == '|');
    }
    return false;
}

/* The class utils.js gives the value cell of the status row `caption` on the page in `page`: "ok", "bad", "" (none) or NULL when
 * the row is missing. */
static const char *status_colour(const char *ok, const char *bad, const char *caption)
{
    char key[96], value[96];
    snprintf(key, sizeof key, "<tr><td>%s</td><td", caption);
    const char *p = strstr(page, key);
    if (p == NULL) {
        return NULL;
    }
    p = strchr(p + strlen(key), '>') + 1;
    size_t n = strcspn(p, "<");
    if (n >= sizeof value) {
        n = sizeof value - 1;
    }
    memcpy(value, p, n);
    value[n] = '\0';
    return starts_with_word(value, ok) ? "ok" : starts_with_word(value, bad) ? "bad" : "";
}

/* The status colours of utils.js match by the start of the value texts on the System status page; these are the texts
 * status_page.c writes there, so a change of either must keep this test passing. */
static void test_status_texts_match_the_colour_rules(void)
{
    char js[4096], ok[128], bad[128];
    CHECK(read_source("src/web/ui/utils.js", js, sizeof js) > 0);
    CHECK(colour_rule(js, "ok", ok, sizeof ok));
    CHECK(colour_rule(js, "bad", bad, sizeof bad));
    struct web_snapshot *snap = make_snapshot(false);
    struct status_page_input *in = &snap->status;
    in->sip_state = STATUS_SIP_CONNECTED;
    in->rtp_counter = 200;
    in->udp_cmd_counter = 5;
    in->ping_state = STATUS_PING_OK;
    in->ddns_code = 1;
    in->calls = (struct call_history){.calls = 2, .last_end = SIP_END_REMOTE, .phase = CALL_PHASE_DOWN};
    struct html_sink s = begin();
    web_page_status(&s, snap);
    CHECK(strstr(page, "<main class=\"overview status\">") != NULL);   /* the rows the script colours */
    CHECK_EQ_STR("ok", status_colour(ok, bad, "SIP session"));
    CHECK_EQ_STR("", status_colour(ok, bad, "Last link error"));
    CHECK(strstr(page, "</a></td><td>OK</td>") != NULL);   /* Dynamic DNS */
    CHECK_EQ_STR("", status_colour(ok, bad, "Last call ended"));   /* a normal hang-up is not a failure */
    CHECK_EQ_STR("", status_colour(ok, bad, "Disconnected for"));
    in->rtp_counter = 3;
    in->udp_cmd_counter = 0;
    in->sip_error = 1;
    in->ping_state = STATUS_PING_ERROR;
    in->ddns_code = 4;
    in->calls.last_end = SIP_END_AUDIO_TIMEOUT;
    s = begin();
    web_page_status(&s, snap);
    CHECK_EQ_STR("bad", status_colour(ok, bad, "Last call ended"));
    CHECK_EQ_STR("bad", status_colour(ok, bad, "Last link error"));
    CHECK_EQ_STR("bad", status_colour(ok, bad, "Watchdog ping"));
    CHECK(strstr(page, "</a></td><td>Error (code 4)</td>") != NULL && starts_with_word("Error (code 4)", bad));
    in->rtp_counter = 0;
    in->sip_error = 2;
    s = begin();
    web_page_status(&s, snap);
    CHECK_EQ_STR("bad", status_colour(ok, bad, "Last link error"));
    in->sip_state = STATUS_SIP_ERROR;
    s = begin();
    web_page_status(&s, snap);
    CHECK_EQ_STR("bad", status_colour(ok, bad, "SIP session"));
    in->sip_state = STATUS_SIP_CONNECT_REQUEST;
    in->ddns_code = 0;
    in->ping_state = STATUS_PING_UNKNOWN;
    s = begin();
    web_page_status(&s, snap);
    CHECK_EQ_STR("", status_colour(ok, bad, "SIP session"));   /* Connecting: neutral, not "Connected" */
    CHECK(!starts_with_word("Unknown", ok) && !starts_with_word("Unknown", bad));
    in->sip_state = STATUS_SIP_IDLE;
    s = begin();
    web_page_status(&s, snap);
    CHECK_EQ_STR("", status_colour(ok, bad, "SIP session"));
    free(snap);
}

static void test_wifiscan_escapes_and_caps(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    snap->wifi_present = true;
    snap->wifi_count = 40;   /* more than the table can hold */
    static struct web_wifi_network nets[WEB_WIFI_MAX];
    for (size_t i = 0; i < WEB_WIFI_MAX; ++i) {
        snprintf(nets[i].ssid, sizeof nets[i].ssid, "net<%zu>", i);
        snprintf(nets[i].security, sizeof nets[i].security, "WPA2");
        snprintf(nets[i].rssi, sizeof nets[i].rssi, "-%zu dBm", 40 + i);
        nets[i].channel = (uint8_t)(1 + i % 13);
    }
    snap->wifi = nets;
    struct html_sink s = begin();
    web_page_wifiscan(&s, snap);
    CHECK(!s.overflow);
    CHECK(strstr(page, "<td>net&#60;0&#62;</td>") != NULL);
    CHECK(strstr(page, "net&#60;31&#62;") != NULL);
    CHECK(strstr(page, "net&#60;32") == NULL);
    snap->wifi_present = false;
    s = begin();
    web_page_wifiscan(&s, snap);
    CHECK(strstr(page, "No Wi-Fi module found.") != NULL);
    free(snap);
}

/* A page rebuilt through windows of any size, piece by piece, equals the page built whole (the web server streams this way). */
static void expect_windows_equal_whole(const struct web_snapshot *snap, const char *query)
{
    static char whole[32768];
    static char piece[1024];
    struct html_sink full;
    html_sink_init(&full, whole, sizeof whole);
    CHECK(web_page_settings(&full, snap, NULL, query));
    const size_t total = html_sink_finish(&full);
    CHECK(total > 0);
    static const size_t sizes[] = {1, 37, 1024};
    for (size_t k = 0; k < sizeof sizes / sizeof sizes[0]; ++k) {
        size_t offset = 0;
        while (offset < total) {
            struct html_sink win;
            html_sink_init_window(&win, piece, sizes[k], offset);
            CHECK(web_page_settings(&win, snap, NULL, query));
            CHECK_EQ_INT(total, html_sink_finish(&win));
            CHECK_EQ_INT(total - offset < sizes[k] ? total - offset : sizes[k], win.len);
            CHECK(memcmp(piece, whole + offset, win.len) == 0);
            offset += win.len;
        }
    }
}

static void test_windowed_sink_reproduces_pages_piecewise(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    for (char digit = '0'; digit < '0' + WEB_PAGE_COUNT; ++digit) {
        char query[3] = {'P', digit, '\0'};
        expect_windows_equal_whole(snap, query);
    }
    struct html_sink measure;
    html_sink_init_window(&measure, NULL, 0, 0);
    web_page_status(&measure, snap);
    CHECK(html_sink_finish(&measure) > 0);
    free(snap);
}

static void test_settings_page_rows_follow_table(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    snap->info.ip[0] = 10; snap->info.ip[3] = 5;
    struct html_sink s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P0"));
    CHECK(!s.overflow);
    CHECK(strstr(page, "<form id=\"setfrm\" method=\"POST\" action=\"/settings\">") != NULL);
    CHECK(strstr(page, "name=\"IP\"") != NULL);
    CHECK(strstr(page, "name=\"unitID\"") == NULL);       /* Radio page */
    CHECK(strstr(page, "name=\"CMDPort\"") != NULL);      /* Ports and protocol section of the Network page */
    CHECK(strstr(page, "name=\"SIPPort\"") != NULL);      /* Ports and protocol, with the other ports */
    CHECK(strstr(page, "name=\"refurlen\" type=\"hidden\" value=\"/settings.htm?P0\"") != NULL);
    CHECK(strstr(page, "id=\"dhcpIP\" type=\"hidden\" value=\"10.0.0.5\"") != NULL);
    CHECK(strstr(page, "<p><input type=\"submit\" value=\"Submit\"></p></form>") != NULL);   /* no name: not posted */
    CHECK(strstr(page, "BXYZ1") == NULL);
    CHECK(strstr(page, "<body onload=\"ipfnc(1,") != NULL);
    CHECK(strstr(page, "Apply changes") == NULL);
    snap->settings_dirty = true;
    s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P0"));
    CHECK(strstr(page, "<input type=\"submit\" value=\"Apply changes\"></form>") != NULL);   /* primary button, drawn by main.css */
    CHECK(strstr(page, "<p><input type=\"submit\" value=\"Submit\" class=\"b2\"></p></form>") != NULL);   /* then Submit is secondary */
    CHECK(strstr(page, "style=") == NULL);
    free(snap);
}

/* OpenRRC addition: the Dynamic DNS page has rows for the update server and the IP check server (radio unit only). */
static void test_ddns_page_has_server_rows(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    CHECK_EQ_INT(SETTINGS_OK, settings_set_ddns_name(&snap->settings, SETTINGS_DDNS_SERVER, "update.example.net"));
    CHECK_EQ_INT(SETTINGS_OK, settings_set_ddns_name(&snap->settings, SETTINGS_DDNS_CHECK, "ip.example.net"));
    CHECK(settings_set_string(&snap->settings, SETTING_HOST_NAME_OWN, "0123456789abcdefghijklmnopqrstuv"));
    struct html_sink s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P4"));
    CHECK(!s.overflow);
    CHECK(strstr(page, "name=\"hostNameOwn\" id=\"hostNameOwn\" size=\"34\" maxlength=\"32\" "
                       "value=\"0123456789abcdefghijklmnopqrstuv\"") != NULL);
    CHECK(strstr(page, "<td>DDNS update server</td><td><input type=\"text\" name=\"ddnsServer\" id=\"ddnsServer\" size=\"34\" "
                       "maxlength=\"32\" value=\"update.example.net\">") != NULL);
    CHECK(strstr(page, "name=\"ddnsCheck\"") != NULL && strstr(page, "value=\"ip.example.net\"") != NULL);
    CHECK(strstr(page, "id=\"ddnsPreset\"") != NULL);
    CHECK(strstr(page, "ddns.remoterig.com|chkip.remoterig.com") != NULL);
    CHECK(strstr(page, "dynupdate.no-ip.com|checkip.dyndns.org") != NULL);
    CHECK(strstr(page, "api.dynu.com|checkip.dynu.com") != NULL);
    CHECK(strstr(page, "getElementById('hostSelect').value='1'") != NULL);
    s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P0"));
    CHECK(strstr(page, "ddnsServer") == NULL);            /* the Dynamic DNS page only */
    snap->is_panel = true;
    s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P4"));
    CHECK(strstr(page, "ddnsServer") == NULL);            /* the control unit runs no DDNS */
    free(snap);
}

static void test_ddns_names_are_validated(void)
{
    struct settings st;
    char name[SETTINGS_DDNS_NAME_MAX + 1];

    memset(&st, 0xaa, sizeof st);
    CHECK_EQ_INT(SETTINGS_OK, settings_set_ddns_name(&st, SETTINGS_DDNS_CHECK, "checkip.example.org"));
    settings_get_ddns_name(&st, SETTINGS_DDNS_CHECK, name);
    CHECK_EQ_STR("checkip.example.org", name);
    CHECK_EQ_INT(0, st.raw[settings_off_ddns_check + SETTINGS_DDNS_NAME_MAX]);   /* the rest of the field is cleared */
    CHECK_EQ_INT(SETTINGS_ERR_FORMAT, settings_set_ddns_name(&st, SETTINGS_DDNS_CHECK, "has space.example"));
    CHECK_EQ_INT(SETTINGS_ERR_FORMAT, settings_set_ddns_name(&st, SETTINGS_DDNS_CHECK, "tab\there"));
    CHECK_EQ_INT(SETTINGS_ERR_LENGTH, settings_set_ddns_name(&st, SETTINGS_DDNS_CHECK, "a23456789012345678901234567890123"));
    settings_get_ddns_name(&st, SETTINGS_DDNS_CHECK, name);
    CHECK_EQ_STR("checkip.example.org", name);            /* untouched by the rejected values */
    CHECK_EQ_INT(SETTINGS_OK, settings_set_ddns_name(&st, SETTINGS_DDNS_SERVER, ""));
    settings_get_ddns_name(&st, SETTINGS_DDNS_SERVER, name);
    CHECK_EQ_STR("", name);
}

/* The IO page's ON/OFF rows are buttons coloured by class (main.css input.ok and input.bad), not by inline colours. */
static void test_settings_action_buttons_use_classes(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    struct html_sink s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P6"));
    CHECK(strstr(page, "name=\"out0OnOff\" value=\"OFF\" class=\"bad\"") != NULL);
    settings_set_number(&snap->settings, SETTING_OUT0_ON_OFF, 1);
    s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P6"));
    CHECK(strstr(page, "name=\"out0OnOff\" value=\"ON\" class=\"ok\"") != NULL);
    CHECK(strstr(page, "style=") == NULL);
    free(snap);
}

/* The banner body has class "bn" (the header bar of main.css); the apply prompt marks its button "warn". */
static void test_banner_and_apply_prompt_markup(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    settings_set_string(&snap->settings, SETTING_UNIT_ID, "<Lab>");
    struct html_sink s = begin();
    web_page_banner(&s, snap);
    CHECK(!s.overflow);
    CHECK(strstr(page, "<body class=\"bn\">\r\n<a href=\"https://github.com/stianeklund/OpenRRC\"") != NULL);
    CHECK(strstr(page, "src=\"openrrc.svg?v=2\" alt=\"OpenRRC\" width=\"110\" height=\"26\"") != NULL);
    CHECK(strstr(page, "<span><b>RRC-1258 MkII</b> / Radio &#183; &#60;Lab&#62;</span>\r\n</body>\r\n</html>\r\n") != NULL);
    CHECK(strstr(page, "microbit.se") == NULL);
    s = begin();
    web_page_apply_prompt(&s);
    CHECK(strstr(page, "<input type=\"submit\" value=\"Apply changes\"></form>") != NULL);
    free(snap);
}

static void test_settings_page_hides_other_unit_and_rejects_bad_query(void)
{
    struct web_snapshot *radio = make_snapshot(false);
    struct web_snapshot *panel = make_snapshot(true);
    struct html_sink s = begin();
    CHECK(web_page_settings(&s, radio, NULL, "P6"));
    CHECK(strstr(page, "name=\"out0OnOff\"") != NULL);     /* radio only button */
    s = begin();
    CHECK(web_page_settings(&s, panel, NULL, "P6"));
    CHECK(strstr(page, "name=\"out0OnOff\"") == NULL);
    s = begin();
    CHECK(!web_page_settings(&s, radio, NULL, "P"));
    CHECK(!web_page_settings(&s, radio, NULL, "Px"));
    CHECK(!web_page_settings(&s, radio, NULL, NULL));
    free(radio);
    free(panel);
}

static void test_settings_value_is_escaped(void)
{
    /* A value must not be able to close the attribute it is written into. */
    struct web_snapshot *snap = make_snapshot(false);
    settings_set_string(&snap->settings, SETTING_UNIT_ID, "\"><script>");
    struct html_sink s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P1"));
    CHECK(strstr(page, "<script>") == NULL);
    CHECK(strstr(page, "&#34;&#62;&#60;script&#62;") != NULL);
    free(snap);
}

static void test_settings_account_fields_follow_login_rule(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    settings_set_string(&snap->settings, SETTING_WEBUSR1, "admin");
    settings_set_string(&snap->settings, SETTING_WEBPWD1, "pw");
    snap->auth = HTTP_AUTH_SECONDARY;
    struct html_sink s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P7"));
    CHECK(strstr(page, "name=\"webusr1\"") == NULL);       /* a guest does not see the primary account */
    snap->auth = HTTP_AUTH_PRIMARY;
    s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P7"));
    CHECK(strstr(page, "name=\"webusr1\"") != NULL);
    CHECK(strstr(page, "type=\"password\" name=\"webpwd1\" id=\"Qwebpwd1\"") != NULL);
    CHECK(strstr(page, "swapPwdMode('Qwebpwd1',this)") != NULL);
    free(snap);
}

static bool text_options(void *ctx, enum settings_id id, size_t index, char *value, size_t vcap, char *cap, size_t ccap)
{
    (void)ctx;
    if (id != SETTING_DHCP || index > 1) {
        return false;
    }
    snprintf(value, vcap, "%zu", index);
    snprintf(cap, ccap, index ? "Yes" : "No");
    return true;
}

static void test_option_callback_makes_a_select(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    struct web_text text = {NULL, NULL, text_options};
    struct html_sink s = begin();
    CHECK(web_page_settings(&s, snap, &text, "P0"));
    CHECK(strstr(page, "<select name=\"Dhcp\" id=\"Dhcp\" onchange=\"ipfnc(0,this.value);\">") != NULL);
    CHECK(strstr(page, "<option value=\"1\" selected>Yes</option>") != NULL || strstr(page, "<option value=\"0\" selected>No</option>") != NULL);
    free(snap);
}

static void test_profiles_page(void)
{
    struct web_snapshot *snap = make_snapshot(true);
    snap->profile_exists_any = true;
    snap->profile_selected = 2;
    snap->profiles[1].exists = true;
    snprintf(snap->profiles[1].name, sizeof snap->profiles[1].name, "Field<day>");
    struct html_sink s = begin();
    web_page_profiles(&s, snap, "profileChanged");
    CHECK(!s.overflow);
    CHECK(strstr(page, "action=\"/profilesPOST\"") != NULL);
    CHECK(strstr(page, "<option value=\"0\">Default</option>") != NULL);
    CHECK(strstr(page, "<option value=\"2\" selected>Field&#60;day&#62;</option>") != NULL);
    CHECK(strstr(page, "<option value=\"1\">Profile 1</option>") != NULL);
    CHECK(strstr(page, "name=\"name1\"") != NULL);
    CHECK(strstr(page, "name=\"name0\"") == NULL);          /* profile 1 does not exist */
    CHECK(strstr(page, "name=\"useCWpot\"") != NULL);
    CHECK(strstr(page, "<a href=\"restart.htm\">Restart now</a>") != NULL);
    snap->is_panel = false;
    s = begin();
    web_page_profiles(&s, snap, NULL);
    CHECK(strstr(page, "useCWpot") == NULL);
    CHECK(strstr(page, "restart.htm") == NULL);
    free(snap);
}

static void test_help_pages(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    struct html_sink s = begin();
    web_page_help_settings(&s, snap, "P2");
    CHECK(strstr(page, "IC-R2500") != NULL);
    snap->mini_variant = true;
    s = begin();
    web_page_help_settings(&s, snap, "P2");
    CHECK(strstr(page, "IC-R2500") == NULL);
    s = begin();
    web_page_help_settings(&s, snap, "P4");
    CHECK(strstr(page, "'Custom'") != NULL && strstr(page, "remoterig") == NULL);
    CHECK(strstr(page, "enter only your host name, user name and password") != NULL);
    CHECK(strstr(page, "A server preset fills in both servers") != NULL);
    CHECK(strstr(page, "cross the network unencrypted") != NULL);
    snap->is_panel = true;
    s = begin();
    web_page_help_settings(&s, snap, "P4");
    CHECK(strstr(page, "self-generated") == NULL);
    s = begin();
    web_page_help_profile(&s, snap);                       /* no profile exists */
    CHECK(strstr(page, "CW pot") == NULL);
    snap->profile_exists_any = true;
    s = begin();
    web_page_help_profile(&s, snap);
    CHECK(strstr(page, "CW pot") != NULL);
    free(snap);
}

/* The menu opens the help frame only for a page whose help has text: settings_help_has_text() must agree with
 * web_page_help_settings(), and the profiles entry with web_page_help_profile(). */
static void test_menu_opens_help_only_for_pages_with_text(void)
{
    /* The menu entries open the help frame only for a page whose help has text:
     * settings_help_has_text() must agree with web_page_help_settings(), and the Profiles entry with web_page_help_profile(). */
    struct web_snapshot *snap = make_snapshot(false);
    for (unsigned variant = 0; variant < 8; ++variant) {
        snap->is_panel = (variant & 1) != 0;
        snap->mini_variant = (variant & 2) != 0;
        snap->profile_exists_any = (variant & 4) != 0;
        char *nav = calloc(1, sizeof page * 2);
        CHECK(nav != NULL);
        struct html_sink s = begin();
        web_page_menu(&s, snap);
        CHECK(!s.overflow);
        memcpy(nav, page, strlen(page));
        s = begin();
        web_page_help_settings(&s, snap, "Px");             /* heading only */
        size_t empty_len = strlen(page);
        for (unsigned n = 0; n < WEB_PAGE_COUNT; ++n) {
            char query[4], link[32];
            snprintf(query, sizeof query, "P%u", n);
            snprintf(link, sizeof link, "helpsettings.htm?P%u'", n);
            s = begin();
            web_page_help_settings(&s, snap, query);
            bool has_text = strlen(page) > empty_len;
            if (has_text != (strstr(nav, link) != NULL)) {
                fprintf(stderr, "variant %u page %u: help text %d, link %d\n", variant, n, has_text, !has_text);
                ++test_failures;
            }
        }
        s = begin();
        web_page_help_profile(&s, snap);
        CHECK((strstr(page, "CW pot") != NULL) == (strstr(nav, "'profilehlp.htm'") != NULL));
        free(nav);
    }
    free(snap);
}

/* No page has tabs or collapsed groups: every section is a heading and a table in the page's one form. */
static void test_sections_share_the_form(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    for (unsigned page_no = 0; page_no < WEB_PAGE_COUNT; ++page_no) {
        char query[4];
        snprintf(query, sizeof query, "P%u", page_no);
        struct html_sink s = begin();
        CHECK(web_page_settings(&s, snap, NULL, query));
        CHECK(strstr(page, "class=\"tabs\"") == NULL);
        CHECK(strstr(page, "<H3>") != NULL);
    }
    struct html_sink s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P3"));
    CHECK(strstr(page, "<details") == NULL);
    const char *head = strstr(page, "<h2>Codec levels</h2><table");
    const char *gain = strstr(page, "name=\"inppga\"");
    const char *end = strstr(page, "</form>\r\n");
    CHECK(head != NULL && gain != NULL && end != NULL && head < gain && gain < end);   /* inside the settings form */
    CHECK(strstr(page, "<h2>Quality</h2>") != NULL && strstr(page, "name=\"audioQ\"") != NULL);
    free(snap);
}

static void test_upload_forms(void)
{
    struct html_sink s = begin();
    web_page_maintenance(&s);
    CHECK(!s.overflow);
    CHECK(strstr(page, "<h1>Backup &amp; firmware</h1>") != NULL);
    const char *app = strstr(page, "<form method=\"POST\" action=\"/flash\" enctype=\"multipart/form-data\"><input type=\"file\" name=\"FIRMWARE\">");
    const char *boot = strstr(page, "<form method=\"POST\" action=\"/flash\" enctype=\"multipart/form-data\"><input type=\"file\" name=\"BOOTWARE\">");
    CHECK(app != NULL && boot != NULL && app < boot);
    CHECK(strstr(page, "value=\"Upgrade bootloader\" class=\"b3\"") != NULL);   /* destructive: red outline */
    CHECK(strstr(page, "action=\"/importSettings\" enctype=\"multipart/form-data\"><input type=\"file\" name=\"SETTINGS\">") != NULL);
    CHECK(strstr(page, "href=\"exportBin\"") != NULL && strstr(page, "href=\"exportHTML\"") != NULL);
    CHECK(strstr(page, "current profile only") != NULL);
}

static void test_restart_prompt_asks_first(void)
{
    struct html_sink s = begin();
    web_page_restart_prompt(&s);
    CHECK(!s.overflow);
    CHECK(strstr(page, "<h1>Restart device</h1>") != NULL);
    CHECK(strstr(page, "<a class=\"btn b3\" href=\"restart.htm?now\">Restart now</a>") != NULL);   /* destructive button */
    CHECK(strstr(page, "<a class=\"btn b2\" href=\"info.htm\">Cancel</a>") != NULL);
}

/* The device role form is part of the Radio settings page, after the settings form. */
static void test_role_form_is_on_the_radio_page(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    snap->device_role_writable = true;
    struct html_sink s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P1"));
    CHECK(!s.overflow);
    const char *form = strstr(page, "id=\"role-form\"");
    const char *settings_end = strstr(page, "</form>\r\n");
    CHECK(form != NULL && settings_end != NULL && settings_end < form);
    CHECK(strstr(page, "<h2>Device role</h2>") != NULL);
    s = begin();
    CHECK(web_page_settings(&s, snap, NULL, "P0"));
    CHECK(strstr(page, "role-form") == NULL);            /* only on the Radio page */
    free(snap);
}

static void test_dyndns_page_is_escaped_and_preformatted(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    snprintf(snap->message, sizeof snap->message, "reply <b>\r\n");
    struct html_sink s = begin();
    web_page_dyndns(&s, snap);
    CHECK(strstr(page, "<pre>\r\nreply &#60;b&#62;") != NULL);
    CHECK(strstr(page, "Expires: -1") != NULL);
    free(snap);
}

static void test_info_page_rows(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    snap->info.sw_major = 2;
    snap->info.sw_minor = 95;
    snap->info.ip[0] = 192;
    snap->info.ip[3] = 42;
    snap->info.serial = 12345;
    snap->info.hw_revision = 8;
    settings_set_string(&snap->settings, SETTING_UNIT_ID, "Server");
    web_snapshot_link_strings(snap);
    snap->info.openrrc_build = "a82b2a9";
    struct html_sink s = begin();
    web_page_info(&s, snap);
    CHECK(!s.overflow);
    CHECK(strstr(page, "<title>Device information</title>") != NULL);
    CHECK(strstr(page, "<h1>Device information</h1>") != NULL);
    CHECK(strstr(page, "<h2>RRC-1258 MkII</h2>") != NULL);
    CHECK(strstr(page, "<div class=\"sub\">Radio unit &middot; Server &middot; Running OpenRRC</div>") != NULL);
    CHECK(strstr(page, "<div class=\"k\">Serial number</div><div class=\"m\">12345</div>") != NULL);
    CHECK(strstr(page, "<td>OpenRRC build</td><td class=\"m\">a82b2a9</td>") != NULL);
    const char *hw = strstr(page, "<h2>Hardware &amp; firmware</h2>");
    const char *net = strstr(page, "<h2>Network</h2>");
    const char *diag = strstr(page, "<h2 class=\"lbl\">System diagnostics</h2>");
    CHECK(hw && net && diag && hw < net && net < diag);
    CHECK(hw && strstr(hw, "<td>Firmware version</td><td class=\"m\">2.95</td>") < net);
    CHECK(hw && strstr(hw, "<td>Board version</td>") != NULL && strstr(hw, "<td>Board version</td>") < net);
    CHECK(net && strstr(net, "<td>IP address</td><td class=\"m\">192.0.0.42</td>") < diag);
    CHECK(diag && strstr(diag, "<details open><summary>Build information</summary>"));
    CHECK(diag && strstr(diag, "<details open><summary>Memory &amp; resources</summary>"));
    CHECK(diag && strstr(diag, "<details open><summary>Runtime &amp; resets</summary>"));
    CHECK(strstr(page, "<td>Firmware</td>") == NULL);   /* the header says "Running OpenRRC" */
    CHECK(strstr(page, "<td>Version</td>") == NULL);
    CHECK(strstr(page, "Wi-Fi network") == NULL);        /* empty: omitted */
    CHECK(strstr(page, "&nbsp;") == NULL);
    free(snap);
}

static void test_status_overview(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    snap->status.sip_state = STATUS_SIP_CONNECTED;
    snap->status.rtp_counter = 60;
    snap->status.udp_cmd_counter = 44;
    snap->status.other_party_ip[0] = 10;
    snap->status.other_party_ip[3] = 100;
    snap->status.ping_state = STATUS_PING_OK;
    snap->status.ping_ms = 24;
    snap->status.sip_in_port = 13000;
    snap->status.sip_out_port = 14000;
    snap->status.external_sip_port = 15000;
    snap->info.uptime_seconds = 3 * 86400u + 4 * 3600u + 12 * 60u;
    snap->status.calls = (struct call_history){.up_s = snap->info.uptime_seconds - 754u, .down_s = 1000u, .calls = 3,
                                               .last_end = SIP_END_AUDIO_TIMEOUT, .phase = CALL_PHASE_UP};
    struct html_sink s = begin();
    web_page_status(&s, snap);
    CHECK(!s.overflow);
    CHECK(strstr(page, "<h1>System status</h1>") != NULL);
    CHECK(strstr(page, "<title>System status</title>") != NULL);
    CHECK(strstr(page, "<section><div class=\"k\">Radio connection</div><b class=\"dot ok\">Connected</b><span>10.0.0.100</span></section>") != NULL);
    CHECK(strstr(page, "<section><div class=\"k\">Audio link</div><b class=\"dot ok\">Excellent</b><span>RTP &#183; 60</span></section>") != NULL);
    CHECK(strstr(page, "<section><div class=\"k\">Control link</div><b class=\"dot ok\">Operational</b><span>UDP &#183; 44</span></section>") != NULL);
    CHECK(strstr(page, "<h2 class=\"lbl\">Connection &amp; calls</h2><div class=\"panels\"><section><h2>Connection</h2>") != NULL);
    CHECK(strstr(page, "<td>Connected for</td><td>12m 34s</td>") != NULL);
    CHECK(strstr(page, "<td>Watchdog ping</td><td>24 ms</td>") != NULL);
    const char *calls = strstr(page, "<section><h2>Call history</h2>");
    CHECK(calls && strstr(calls, "<td>Calls since restart</td><td>3</td>"));
    CHECK(calls && strstr(calls, "<td>Last call ended</td><td>Error: audio timeout, 3d 03h ago</td>"));
    CHECK(calls && strstr(calls, "<td>Last link error</td>"));
    /* each value once: the summary card has the peer and the counters, Device info the uptime; snapshots that do not
     * update (PTT, radio activity) and settings (dual receive) are not on this page */
    CHECK(strstr(page, "Peer address") == NULL && strstr(page, "Uptime") == NULL);
    CHECK(strstr(page, ">PTT<") == NULL && strstr(page, "<td>Radio</td>") == NULL && strstr(page, "Dual receive") == NULL);
    CHECK(strstr(page, "Audio stream (RTP)") == NULL && strstr(page, "Command channel (UDP)") == NULL);
    CHECK(strstr(page, "value=\"Disconnect\" class=\"b2\"") != NULL);   /* neutral, not the primary orange */
    const char *diag = strstr(page, "<h2 class=\"lbl\">Diagnostics</h2><div class=\"acc pair\"><div class=\"col\">"
                                    "<details open><summary>Signalling &amp; audio</summary>");
    CHECK(diag != NULL);
    /* two stacked columns, so a short box leaves no gap: Signalling and Network left, ports and Physical I/O right */
    CHECK(diag && strstr(diag, "</table></details>\n<details open><summary>Network</summary>") != NULL);
    CHECK(diag && strstr(diag, "</table></details></div>\n<div class=\"col\"><details open><summary>Network ports</summary>") != NULL);
    CHECK(diag && strstr(diag, "</table></details>\n<details open><summary>Physical I/O</summary>") != NULL);
    CHECK(diag && strstr(diag, "</table></details></div></div>\n") != NULL);
    CHECK(diag && strstr(diag, "<td>SIP session</td><td>Connected</td>"));
    CHECK(diag && strstr(diag, "Last link error") == NULL);   /* in Call history, not twice */
    CHECK(diag && strstr(diag, "<details open><summary>Network ports</summary><table class=\"ports\">"));
    CHECK(diag && strstr(diag, "<th scope=\"col\">Local</th><th scope=\"col\">Peer</th><th scope=\"col\">External</th>"));
    CHECK(diag && strstr(diag, "<tr><td>SIP</td><td class=\"m\">13000</td>"
                               "<td class=\"m\">14000</td><td class=\"m\">15000</td></tr>"));
    CHECK(strstr(page, "External incoming ports") == NULL);
    CHECK(diag && strstr(diag, "<details open><summary>Network</summary>"));
    CHECK(diag && strstr(diag, "<details open><summary>Physical I/O</summary>"));
    CHECK(strstr(page, "SIP Out port") == NULL);   /* the ports table replaces the legacy port rows */
    snap->status.rtp_counter = 3;
    s = begin();
    web_page_status(&s, snap);
    CHECK(strstr(page, "<b class=\"dot bad\">Stalled</b><span>RTP &#183; 3</span>") != NULL);
    snap->status.is_panel = true;
    snap->status.sip_state = STATUS_SIP_IDLE;
    s = begin();
    web_page_status(&s, snap);
    CHECK(strstr(page, "<b class=\"dot \">Disconnected</b><span>No peer</span>") != NULL);
    CHECK(strstr(page, "Watchdog ping") == NULL);
    free(snap);
}

/* The call rows before the first call, after one, during a later one, and with the count at its limit. */
static void test_status_call_history(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    snap->info.uptime_seconds = 45;
    struct html_sink s = begin();
    web_page_status(&s, snap);
    CHECK(strstr(page, "<td>Disconnected for</td><td>45s</td>") != NULL);   /* since the restart */
    CHECK(strstr(page, "<td>Calls since restart</td><td>0</td>") != NULL);
    CHECK(strstr(page, "<td>Last call ended</td><td>None</td>") != NULL);

    snap->info.uptime_seconds = 7300;
    snap->status.calls = (struct call_history){.up_s = 100, .down_s = 3700, .calls = 1, .last_end = SIP_END_REMOTE,
                                               .phase = CALL_PHASE_DOWN};
    s = begin();
    web_page_status(&s, snap);
    CHECK(strstr(page, "<td>Disconnected for</td><td>1h 00m</td>") != NULL);
    CHECK(strstr(page, "<td>Last call ended</td><td>Hung up by the peer, 1h 00m ago</td>") != NULL);

    snap->status.calls.phase = CALL_PHASE_UP;   /* the first call is still up: nothing has ended */
    snap->status.calls.up_s = 7240;
    snap->status.calls.last_end = SIP_END_UNKNOWN;
    s = begin();
    web_page_status(&s, snap);
    CHECK(strstr(page, "<td>Connected for</td><td>1m 00s</td>") != NULL);
    CHECK(strstr(page, "<td>Last call ended</td><td>None</td>") != NULL);

    snap->status.calls.calls = UINT16_MAX;
    snap->status.calls.last_end = SIP_END_LOCAL;
    snap->status.calls.down_s = 7299;
    s = begin();
    web_page_status(&s, snap);
    CHECK(strstr(page, "<td>Calls since restart</td><td>65535 or more</td>") != NULL);
    CHECK(strstr(page, "<td>Last call ended</td><td>Hung up here, 1s ago</td>") != NULL);
    CHECK(strstr(page, "style=") == NULL);
    free(snap);
}

static void test_overflow_is_reported(void)
{
    struct web_snapshot *snap = make_snapshot(false);
    char small[200];
    struct html_sink s;
    html_sink_init(&s, small, sizeof small);
    web_page_menu(&s, snap);
    CHECK(html_sink_finish(&s) == 0);
    free(snap);
}

int main(void)
{
    RUN(test_frameset_title_is_escaped_and_mkii);
    RUN(test_pages_start_with_the_html_header);
    RUN(test_windowed_sink_reproduces_pages_piecewise);
    RUN(test_menu_lists_every_page_without_login_button);
    RUN(test_static_assets);
    RUN(test_status_texts_match_the_colour_rules);
    RUN(test_wifiscan_escapes_and_caps);
    RUN(test_settings_page_rows_follow_table);
    RUN(test_ddns_page_has_server_rows);
    RUN(test_ddns_names_are_validated);
    RUN(test_settings_action_buttons_use_classes);
    RUN(test_banner_and_apply_prompt_markup);
    RUN(test_settings_page_hides_other_unit_and_rejects_bad_query);
    RUN(test_settings_value_is_escaped);
    RUN(test_settings_account_fields_follow_login_rule);
    RUN(test_option_callback_makes_a_select);
    RUN(test_profiles_page);
    RUN(test_help_pages);
    RUN(test_menu_opens_help_only_for_pages_with_text);
    RUN(test_sections_share_the_form);
    RUN(test_upload_forms);
    RUN(test_restart_prompt_asks_first);
    RUN(test_role_form_is_on_the_radio_page);
    RUN(test_dyndns_page_is_escaped_and_preformatted);
    RUN(test_info_page_rows);
    RUN(test_status_overview);
    RUN(test_status_call_history);
    RUN(test_overflow_is_reported);
    return test_report("web_pages");
}
