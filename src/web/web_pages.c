/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web/web_pages.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util/fw_atoi.h"
#include "web/web_ui_gen.h"
#include "web/web_forms.h"
#include "web/web_layout.h"
#include "radio/modes_d.h"
#include "util/fmt.h"

#define NO_CACHE true

void web_snapshot_link_strings(struct web_snapshot *snap)
{
    struct status_page_input *st = &snap->status;
    st->dns_status = snap->status_dns;
    st->profile_name = snap->status_profile;
    st->external_ip = snap->status_external_ip;
    st->nat_type_name = snap->status_nat;
    st->audio_quality_name = snap->status_quality;
    st->peer_agent = snap->status_agent;
}

/* ---- document frame -------------------------------------------------------------------------------- */

struct frame {
    bool no_cache;
    bool body_tag;
    bool pre;
    const char *title;   /* NULL: none */
};

/* The header goes straight into the sink (http_build_html_header in pieces), so a page needs no header buffer on the stack. */
static void frame_open(struct html_sink *out, const struct frame *f)
{
    html_sink_put(out, http_html_head_start(f->no_cache));
    if (f->title != NULL) {
        html_sink_put(out, "<title>");
        html_sink_put(out, f->title);
        html_sink_put(out, "</title>");
    }
    html_sink_put(out, http_html_head_end());
    if (f->body_tag) {
        html_sink_put(out, "<body>\r\n");
    }
    if (f->pre) {
        html_sink_put(out, "<pre>\r\n");
    }
}

static void frame_close(struct html_sink *out, const struct frame *f)
{
    if (f->pre) {
        html_sink_put(out, "</pre>\r\n");
    }
    if (f->body_tag) {
        html_sink_put(out, "</body>\r\n");
    }
    html_sink_put(out, "</html>\r\n");
}

static const struct frame PLAIN = {false, true, false, NULL};
static const struct frame FRESH = {NO_CACHE, true, false, NULL};

/* ---- navigation ------------------------------------------------------------------------------------ */

void web_page_unit_title(struct html_sink *out, const struct web_snapshot *snap)
{
    html_sink_printf(out, "RRC-1258%s: %s [", snap->hw_rev >= 4 ? " MkII" : "", snap->is_panel ? "Control" : "Radio");
    html_sink_put_escaped(out, settings_get_string(&snap->settings, SETTING_UNIT_ID));
    html_sink_put(out, "]");
}

#define LANDING_PAGE "info.htm"

void web_page_frameset(struct html_sink *out, const struct web_snapshot *snap)
{
    char title[160];
    struct html_sink t;
    html_sink_init(&t, title, sizeof title);
    web_page_unit_title(&t, snap);
    if (t.overflow) {
        out->overflow = true;
        return;
    }
    struct frame f = {false, false, false, title};
    frame_open(out, &f);
    /* Deviation from v2.95, which has a narrow main frame beside a help frame, so that long setting rows wrap. Here
     * there is no help frame: the help text is on the pages themselves, and the main frame takes the free width, so it never changes width between pages. The frames have no 3D borders: the style sheets draw thin rules
     * instead, and the menu is wide enough for its longest entry on one line. */
    html_sink_put(out, "<frameset rows=\"60,*\" frameborder=\"0\" border=\"0\" framespacing=\"0\">"
                       "<frame name=\"banner\" scrolling=\"no\" noresize target=\"contents\" src=\"banner.htm\">"
                       "<frameset cols=\"220,*\">"
                       "<frame name=\"contents\" target=\"main\" src=\"left.htm\">"
                       "<frame name=\"main\" src=\"" LANDING_PAGE "\">"
                       "</frameset>"
                       "<noframes><body><p>This page uses frames, but your browser does not support them.</p></body></noframes>"
                       "</frameset>");
    frame_close(out, &f);
}

/* `also`: further main pages that belong to this entry (sub-pages), so the entry stays marked on them. */
static void menu_entry(struct html_sink *out, const char *caption, const char *main_page, const char *also)
{
    html_sink_printf(out, "<a href=\"javascript:change_frames('%s')\"", main_page);
    if (also != NULL) {
        html_sink_printf(out, " data-p=\"%s\"", also);
    }
    html_sink_printf(out, ">%s</a>\n", caption);
}

static void menu_settings(struct html_sink *out, const char *caption, unsigned page)
{
    char main_page[20];
    (void)fmt_snprintf(main_page, sizeof main_page, "settings.htm?P%u", page);
    menu_entry(out, caption, main_page, NULL);
}

void web_page_menu(struct html_sink *out, const struct web_snapshot *snap)
{
    /* Deliberate deviation: OpenRRC's own navigation, grouped in four sections in setup order (the station, then the network,
     * then maintenance); the logo sits in the banner. change_frames() loads the page and marks the chosen entry (class "on", or
     * an entry whose data-p lists the page). It stays inline here, not in the cached utils.js, so a stale cached utils.js
     * cannot break navigation after an upgrade. */
    static const char HEAD[] =
        "<link rel=\"stylesheet\" type=\"text/css\" href=\"contents.css?v=10\">\n"
        "<script>\n"
        "function change_frames(main_page)\n"
        "{\n"
        "parent.main.location = main_page;\n"
        "mark_page(main_page);\n"
        "}\n"
        "function mark_page(main_page) {\n"
        "var a = document.links;\n"
        "for (var i = 0; i < a.length; ++i) {\n"
        "var p = ' ' + (a[i].getAttribute('data-p') || '') + ' ';\n"
        "a[i].className = a[i].getAttribute('href').indexOf('\\'' + main_page + '\\'') > 0 || p.indexOf(' ' + main_page + ' ') >= 0 ? 'on' : '';\n"
        "if (a[i].className) a[i].setAttribute('aria-current', 'page');\n"
        "else a[i].removeAttribute('aria-current');\n"
        "}\n"
        "}\n"
        "addEventListener('DOMContentLoaded', function () { mark_page('" LANDING_PAGE "'); });\n"
        "</script>\n";
    frame_open(out, &FRESH);
    html_sink_put(out, HEAD);
    html_sink_put(out, "<nav aria-label=\"Device navigation\"><div class=\"sec\">Overview</div>\n");
    menu_entry(out, "Device info", "info.htm", NULL);
    menu_entry(out, "System status", "status.htm", NULL);
    html_sink_put(out, "<div class=\"sec\">Station</div>\n");
    menu_entry(out, "Profiles", "profiles", NULL);
    menu_settings(out, "Radio", WEB_PAGE_RADIO);
    menu_settings(out, "Audio", WEB_PAGE_AUDIO);
    menu_settings(out, "Serial ports", WEB_PAGE_SERIAL);
    if (settings_get_number(&snap->settings, SETTING_MODE) == MODES_D_CTRL)
        menu_entry(out, "CAT controller", "twin-cat.htm", NULL);
    menu_settings(out, "Keyer", WEB_PAGE_KEYER);
    menu_settings(out, "Physical I/O", WEB_PAGE_IO);
    html_sink_put(out, "<div class=\"sec\">Network</div>\n");
    menu_settings(out, "Network", WEB_PAGE_NETWORK);
    menu_settings(out, "Wi-Fi", WEB_PAGE_WIFI);   /* the Wi-Fi page links the scan */
    if (!snap->is_panel)
        menu_settings(out, "Dynamic DNS", WEB_PAGE_DDNS);
    html_sink_put(out, "<div class=\"sec\">Maintenance</div>\n");
    menu_entry(out, "Backup &amp; firmware", "importBin", "update.htm boot.htm");
    menu_settings(out, "Web logins", WEB_PAGE_LOGINS);
    menu_entry(out, "Device role", "device-role.htm", NULL);
    menu_entry(out, "Restart device", "restart.htm", NULL);
    const char *build = snap->info.openrrc_build;
    html_sink_put(out, "</nav><div class=\"foot\">OpenRRC");
    if (build != NULL && build[0] != '\0') {
        html_sink_put(out, "<span>");
        html_sink_put_escaped(out, build);
        html_sink_put(out, "</span>");
    }
    html_sink_put(out, "</div>\n");
    frame_close(out, &FRESH);
}

/* The banner body has class "bn": main.css draws it as the header bar of the frame set. The logo links to this project
 * (deviation from v2.95). */
void web_page_banner(struct html_sink *out, const struct web_snapshot *snap)
{
    static const struct frame f = {false, false, false, NULL};
    frame_open(out, &f);
    html_sink_printf(out, "<body class=\"bn\">\r\n<a href=\"https://github.com/stianeklund/OpenRRC\" target=\"_blank\" "
                          "rel=\"noopener noreferrer\"><img src=\"openrrc.svg?v=2\" alt=\"OpenRRC\" width=\"110\" height=\"26\"></a>"
                          "<span><b>RRC-1258%s</b> / %s", snap->hw_rev >= 4 ? " MkII" : "", snap->is_panel ? "Control" : "Radio");
    const char *unit = settings_get_string(&snap->settings, SETTING_UNIT_ID);
    if (unit != NULL && unit[0] != '\0') {
        html_sink_put(out, " &#183; ");
        html_sink_put_escaped(out, unit);
    }
    /* The settings pages edit the active profile, so the banner names it once profiles are in use. It is the profile marked
     * in the profile table: after a switch on the Profiles page, the one the unit starts with next. */
    if (snap->profile_exists_any) {
        const unsigned sel = snap->profile_selected;
        html_sink_put(out, " &#183; Profile: ");
        if (sel == 0) {
            html_sink_put(out, "Default");
        } else if (sel <= WEB_PROFILE_COUNT && snap->profiles[sel - 1].exists && snap->profiles[sel - 1].name[0] != '\0') {
            html_sink_put_escaped(out, snap->profiles[sel - 1].name);
        } else {
            html_sink_printf(out, "%u", sel);
        }
    }
    html_sink_put(out, "</span>\r\n</body>\r\n");
    frame_close(out, &f);
}

void web_page_empty(struct html_sink *out)
{
    frame_open(out, &PLAIN);
    frame_close(out, &PLAIN);
}

/* ---- static assets --------------------------------------------------------------------------------- */

void web_page_robots(struct html_sink *out)
{
    html_sink_put(out, "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\nUser-agent: *\r\nDisallow:\r\n");
}

/* Deviation: the cached style sheets (src/web/ui/main.css and contents.css) draw the Orbital Link interface, light and dark after
 * the browser: warm neutral and graphite surfaces, the system sans-serif for text and a monospace face for values. The page markup
 * is unchanged; only the banner (class "bn") and the coloured buttons (classes "ok", "bad" and "warn") are marked. Colour roles:
 * Industrial Orange #C65322 belongs to the logo; Burnt Orange #D45B20 (--mark) marks the chosen menu entry and the focus ring,
 * never text; buttons and links use a shade (--act, --link) that keeps 4.5:1 with their text and ground. No font files are sent.
 * Both sheets are stored gzip-compressed (web_ui_gen.h, from tools/gen_web_assets.py) and sent as is with Content-Encoding: gzip,
 * like the logo: every browser accepts gzip, and no plain copy is kept. The menu page loads main.css too, for its colour tokens. */
static void put_gzip(struct html_sink *out, const char *subtype, const uint8_t *gz, size_t len)
{
    html_sink_put(out, "HTTP/1.1 200 OK\r\nContent-Type: text/");
    html_sink_put(out, subtype);
    html_sink_put(out, "\r\nContent-Encoding: gzip\r\nCache-Control: max-age=86400, public\r\n\r\n");
    html_sink_put_bytes(out, gz, len);
}

void web_page_main_css(struct html_sink *out)
{
    put_gzip(out, "css", WEB_MAIN_CSS_GZ, sizeof WEB_MAIN_CSS_GZ);
}

void web_page_contents_css(struct html_sink *out)
{
    put_gzip(out, "css", WEB_CONTENTS_CSS_GZ, sizeof WEB_CONTENTS_CSS_GZ);
}

/* Cache the packed script like the style sheets. It is served as stored, without a plain fallback. */
void web_page_utils_js(struct html_sink *out)
{
    put_gzip(out, "javascript", WEB_UTILS_JS_GZ, sizeof WEB_UTILS_JS_GZ);
}

/* ---- data pages ------------------------------------------------------------------------------------ */

/* The rows are formatted one at a time (system_info_row): a page keeps one row on the stack, not the whole table. */
void web_page_info_table(struct html_sink *out, const struct system_info_data *info)
{
    struct system_info_row row;
    html_sink_put(out, "<H3>Device information</H3>\n<table>\n<tr><td><b>Name</b></td><td><b>Value</b></td></tr>\n");
    for (unsigned f = 0; f < SYSTEM_INFO_FIELD_COUNT; ++f) {
        if (!system_info_row(info, (enum system_info_field)f, &row)) {
            continue;
        }
        if (row.name[0] == '\0' && row.value[0] == '\0') {
            html_sink_put(out, "<tr><td>&nbsp;</td><td>&nbsp;</td></tr>\n");
        } else {
            html_sink_row(out, row.name, row.value);
        }
    }
    html_sink_put(out, "</table>\n");
}

enum info_group { INFO_HW, INFO_NET, INFO_BUILD, INFO_MEM, INFO_RUN };

/* Browser layout of the shared report rows (system_info_row): where each row goes, its caption, and whether its value is a
 * technical identifier shown in monospace. "Firmware" (always OpenRRC) is left out: the page header says it. "Version" is the
 * board version derived from the hardware revision, so it is shown with the hardware. */
struct info_field {
    uint8_t field;   /* enum system_info_field */
    uint8_t group;
    bool mono;
    const char *caption;
};

static const struct info_field INFO_FIELDS[] = {
    {SYSTEM_INFO_PRODUCT, INFO_HW, true, "Product"},
    {SYSTEM_INFO_HW, INFO_HW, true, "Hardware revision"},
    {SYSTEM_INFO_VERSION, INFO_HW, true, "Board version"},
    {SYSTEM_INFO_BOOTLOADER, INFO_HW, true, "Bootloader"},
    {SYSTEM_INFO_SOFTWARE, INFO_HW, true, "Firmware version"},
    {SYSTEM_INFO_OPENRRC, INFO_HW, true, "OpenRRC build"},
    {SYSTEM_INFO_UPTIME, INFO_HW, false, "Running for"},
    {SYSTEM_INFO_IP, INFO_NET, true, "IP address"},
    {SYSTEM_INFO_NETMASK, INFO_NET, true, "Netmask"},
    {SYSTEM_INFO_GATEWAY, INFO_NET, true, "Gateway"},
    {SYSTEM_INFO_DNS, INFO_NET, true, "DNS"},
    {SYSTEM_INFO_MAC, INFO_NET, true, "MAC address"},
    {SYSTEM_INFO_WIFI, INFO_NET, false, "Wi-Fi network"},
    {SYSTEM_INFO_WEB_PORT, INFO_NET, true, "HTTP port"},
    {SYSTEM_INFO_PID, INFO_BUILD, true, "PID"},
    {SYSTEM_INFO_BUILD, INFO_BUILD, true, "Build timestamp"},
    {SYSTEM_INFO_COMPILER, INFO_BUILD, true, "Compiler"},
    {SYSTEM_INFO_FLASH, INFO_MEM, false, "Program flash"},
    {SYSTEM_INFO_RAM, INFO_MEM, false, "Main RAM"},   /* the free part also holds the stacks */
    {SYSTEM_INFO_ETH_RAM, INFO_MEM, false, "Ethernet RAM"},
    {SYSTEM_INFO_USB_RAM, INFO_MEM, false, "USB RAM"},
    {SYSTEM_INFO_BATTERY_RAM, INFO_MEM, false, "Battery RAM"},
    {SYSTEM_INFO_RESET_SOURCE, INFO_RUN, true, "Reset source"},
    {SYSTEM_INFO_LAST_WD_RESET, INFO_RUN, true, "Last watchdog reset"},
};

static void info_group_rows(struct html_sink *out, const struct system_info_data *d, enum info_group group)
{
    struct system_info_row row;
    for (size_t i = 0; i < sizeof INFO_FIELDS / sizeof INFO_FIELDS[0]; ++i) {
        const struct info_field *f = &INFO_FIELDS[i];
        if (f->group != group) {
            continue;
        }
        if (!system_info_row(d, (enum system_info_field)f->field, &row) || row.value[0] == '\0') {
            continue;
        }
        if (f->mono) {
            html_sink_row_mono(out, f->caption, row.value);
        } else {
            html_sink_row(out, f->caption, row.value);
        }
    }
}

static void info_card(struct html_sink *out, const struct system_info_data *d, const char *caption, enum info_group group)
{
    /* class "mem": a narrow label column, so that "1023 bytes free of 495.8 KB" stays on one line */
    html_sink_printf(out, "<section><h2>%s</h2><table%s>\n", caption, group == INFO_MEM ? " class=\"mem\"" : "");
    info_group_rows(out, d, group);
    html_sink_put(out, "</table></section>\n");
}

void web_page_info(struct html_sink *out, const struct web_snapshot *snap)
{
    const struct system_info_data *d = &snap->info;
    char serial[11];   /* uint32_t in decimal */
    const char *unit = settings_get_string(&snap->settings, SETTING_UNIT_ID);
    static const struct frame f = {NO_CACHE, true, false, "Device information"};
    frame_open(out, &f);
    html_sink_printf(out, "<main class=\"overview\"><h1>Device information</h1>"
                          "<p class=\"desc\">Hardware, firmware and network identification.</p>\n"
                          "<section class=\"id\"><div><h2>RRC-1258%s</h2>"
                          "<div class=\"sub\">%s unit",
                     snap->hw_rev >= 4 ? " MkII" : "", snap->is_panel ? "Control" : "Radio");
    if (unit != NULL && unit[0] != '\0') {
        html_sink_put(out, " &middot; ");
        html_sink_put_escaped(out, unit);
    }
    html_sink_put(out, " &middot; Running OpenRRC</div></div>"
                       "<div class=\"serial\"><div class=\"k\">Serial number</div><div class=\"m\">");
    (void)fmt_snprintf(serial, sizeof serial, "%lu", (unsigned long)d->serial);
    html_sink_put(out, serial);
    html_sink_put(out, "</div></div></section>\n<h2 class=\"lbl\">Device &amp; network</h2>"
                       "<div class=\"panels\"><section><h2>Hardware &amp; firmware</h2><table>\n");
    info_group_rows(out, d, INFO_HW);
    html_sink_put(out, "</table></section><section><h2>Network</h2><table>\n");
    info_group_rows(out, d, INFO_NET);
    html_sink_put(out, "</table></section></div>\n<h2 class=\"lbl\">Technical details</h2><div class=\"acc triple\">");
    info_card(out, d, "Build information", INFO_BUILD);
    info_card(out, d, "Memory &amp; resources", INFO_MEM);
    info_card(out, d, "Resets", INFO_RUN);
    html_sink_put(out, "</div></main>\n");
    frame_close(out, &f);
}

/* The script-only POSTs of the OpenRRC pages: browsers send the X-OpenRRC-Action header only from a same-origin script
 * (web_server.c post_dispatch). */
static const char ACTION_JS[] =
    "const act = (path, action, body) => fetch(path, {method: 'POST', mode: 'same-origin',\n"
    "  headers: {'X-OpenRRC-Action': action, 'Content-Type': 'application/x-www-form-urlencoded'}, body});\n";

/* Device role page (Maintenance; /device-role.htm). The role applies to every profile and restarts the unit, so it is a page
 * of its own like Restart device, with the destructive button style, not a row of the per-profile Radio page. */
void web_page_device_role(struct html_sink *out, const struct web_snapshot *snap)
{
    static const struct frame f = {NO_CACHE, true, false, "Device role"};
    frame_open(out, &f);
    html_sink_printf(out, "<main class=\"overview\"><h1>Device role</h1>"
                          "<p class=\"desc\">Radio unit (at the transceiver) or control unit (at the operator). The role "
                          "applies to all profiles. Changing it saves at once, disconnects active sessions and restarts the unit.</p>\n"
                          "<p>Current role: <b>%s</b></p>\n", snap->is_panel ? "Control" : "Radio");
    if (!snap->device_role_writable) {
        html_sink_put(out, "<p>Changing the role requires a primary web administrator account and writable settings.</p>\n");
    } else {
        html_sink_printf(out, "<form id=\"role-form\"><label for=\"role\">Device role</label> "
                              "<select id=\"role\"><option value=\"radio\"%s>Radio (transceiver site)</option>"
                              "<option value=\"control\"%s>Control (operator site)</option></select> "
                              "<button id=\"role-save\" class=\"b3\" type=\"submit\" disabled>Save and restart</button></form>\n",
                         snap->is_panel ? "" : " selected", snap->is_panel ? " selected" : "");
        html_sink_put(out, "<p id=\"role-result\" role=\"status\"></p><noscript>JavaScript is required to change the role.</noscript>\n"
                           "<script>\n");
        html_sink_put(out, ACTION_JS);
        html_sink_put(out, "const role = document.getElementById('role');\n"
                           "const save = document.getElementById('role-save');\n"
                           "const result = document.getElementById('role-result');\n"
                           "const current = role.value;\n"
                           "role.onchange = () => { save.disabled = role.value === current; };\n"
                           "document.getElementById('role-form').onsubmit = async (event) => {\n"
                           "  event.preventDefault();\n"
                           "  save.disabled = role.disabled = true;\n"
                           "  try {\n"
                           "    const reply = await act('/device-role', 'device-role', 'type=' + role.value);\n"
                           "    if (reply.ok) { result.textContent = 'Role saved. Reconnect after the device restarts.'; return; }\n"
                           "    result.textContent = 'Role not changed. Check your login and whether settings can be saved.';\n"
                           "  } catch (_) { result.textContent = 'Connection lost. Reconnect and check the current role.'; }\n"
                           "  role.disabled = false;\n"
                           "  role.onchange();\n"
                           "};\n"
                           "</script>\n");
    }
    html_sink_put(out, "</main>\n");
    frame_close(out, &f);
}

/* OpenRRC option page of program mode 20 (not in v2.95): one checkbox per bit of enum modes_d_ts590_pass, bit i is 1 << i. The value
 * applies at once and goes to the OpenRRC options record, not to the v2.95 settings image. Mode 18 does not read it. */
enum { TWIN_CAT_BOTH = 0, TWIN_CAT_RADIO = 1, TWIN_CAT_CONTROL = 2 };

static const struct {
    const char *name;
    const char *what;
    uint8_t role;   /* which unit reads this bit: the other role shows it greyed out */
} TWIN_CAT_GROUPS[] = {
    {"S-meter (SM)", "Pass SM readings and queries unchanged instead of converting them into RF gain (RG) to drive a twin radio's meter.", TWIN_CAT_BOTH},
    {"RF gain (RG)", "Pass RG replies from the radio. Radio unit only.", TWIN_CAT_RADIO},
    {"Radio status &amp; power (IF, PS)", "Pass IF status replies without RIT conversion, forward the radio's PS power state, and pass bare PS; queries.", TWIN_CAT_BOTH},
    {"Read-only info (ID, BY, FV, MR, XI, VS3, VS4)", "Pass model, busy, firmware, memory, TX state and voice-guide replies, plus read queries from the controller.", TWIN_CAT_BOTH},
    {"Short read queries (RA;, RM;, PA;)", "Keep short attenuator (RA;), meter (RM;) and preamp (PA;) queries unchanged instead of rewriting them as set commands. Control unit only.", TWIN_CAT_CONTROL},
    {"Command errors (?;)", "Forward ?; error replies from the radio to the controller instead of dropping them.", TWIN_CAT_BOTH},
};
_Static_assert(sizeof TWIN_CAT_GROUPS / sizeof TWIN_CAT_GROUPS[0] == 6 && MODES_D_CTRL_FILTER == 1u << 6, "one row per bit");

void web_page_twin_cat(struct html_sink *out, const struct web_snapshot *snap)
{
    static const struct frame f = {NO_CACHE, true, false, "CAT controller"};
    const bool filter_on = (snap->ts590_pass & MODES_D_CTRL_FILTER) != 0;
    frame_open(out, &f);
    html_sink_put(out, "<main class=\"overview\"><h1>CAT controller</h1>"
                       "<p class=\"desc\">Options for program mode 20 (Kenwood CAT controller). By default, CAT commands and replies "
                       "pass unchanged between the controller and the radio while the units manage power and the link.</p>\n");
    if (settings_get_number(&snap->settings, SETTING_MODE) != MODES_D_CTRL)
        html_sink_put(out, "<p class=\"sub\">This unit is currently in another program mode; these options take effect only in program mode 20.</p>\n");
    if (snap->ts590_pass == WEB_TS590_PASS_NONE) {
        html_sink_put(out, "<p>Not available on this unit.</p></main>\n");
        frame_close(out, &f);
        return;
    }
    /* The filter box comes first: the script enables the exception boxes only while it is checked. */
    html_sink_put(out, "<form id=\"tc\"><div class=\"acc pair\">\n<section><h2>CAT filter</h2><p>");
    html_sink_printf(out, "<label><input type=\"checkbox\" value=\"%u\"%s> <b>Use TS-590 twin CAT filter</b></label><br>",
                     (unsigned)MODES_D_CTRL_FILTER, filter_on ? " checked" : "");
    html_sink_put(out, "<span class=\"sub\">Off (recommended for most CAT controllers, e.g. ARCI): all CAT traffic passes unchanged "
                       "(the radio unit still blocks PS0;/PS1; power-set commands from the controller).<br>"
                       "On: runs CAT through the mode 18 TS-590 twin translator, which drops or rewrites replies meant for a second TS-590. "
                       "Match this setting on both units.</span></p></section>\n"
                       "<section><h2>Filter exceptions (pass through unchanged)</h2>\n");
    html_sink_printf(out, "<p id=\"tc-n\" class=\"sub\">%s</p>\n",
                     filter_on ? "Checked items bypass the twin filter. Match shared items on both units."
                               : "Filter is off: all CAT traffic already passes unchanged.");
    for (unsigned i = 0; i < sizeof TWIN_CAT_GROUPS / sizeof TWIN_CAT_GROUPS[0]; ++i) {
        const bool wrong_role = (TWIN_CAT_GROUPS[i].role == TWIN_CAT_CONTROL && !snap->is_panel) ||
                                (TWIN_CAT_GROUPS[i].role == TWIN_CAT_RADIO && snap->is_panel);
        /* data-off keeps the box disabled whatever the filter box says; its stored value still goes back with Save. */
        html_sink_printf(out, "<p><label><input type=\"checkbox\" value=\"%u\"%s%s> <b>%s</b></label><br><span class=\"sub\">%s</span></p>\n",
                         1u << i, (snap->ts590_pass >> i) & 1u ? " checked" : "",
                         wrong_role ? " data-off disabled" : "", TWIN_CAT_GROUPS[i].name,
                         TWIN_CAT_GROUPS[i].what);
    }
    html_sink_put(out, "</section></div>\n"
                       "<p><button>Save</button> <span id=\"tc-r\" role=\"status\"></span></p></form></main>\n<script>\n");
    html_sink_put(out, ACTION_JS);
    html_sink_put(out, "const f = document.getElementById('tc');\n"
                       "const box = f.querySelectorAll('input');\n"
                       "const note = document.getElementById('tc-n');\n"
                       "const sync = () => {\n"
                       "  box.forEach((b) => { if (b !== box[0]) b.disabled = !box[0].checked || b.hasAttribute('data-off'); });\n"
                       "  note.textContent = box[0].checked ? 'Checked items bypass the twin filter. Match shared items on both units.'\n"
                       "    : 'Filter is off: all CAT traffic already passes unchanged.';\n"
                       "};\n"
                       "box[0].onchange = sync;\n"
                       "sync();\n"
                       "f.onsubmit = async (e) => {\n"
                       "  e.preventDefault();\n"
                       "  let v = 0;\n"
                       "  box.forEach((b) => { if (b.checked) v |= b.value; });\n"
                       "  const r = document.getElementById('tc-r');\n"
                       "  const say = (text, bad) => { r.textContent = text; r.className = bad ? 'bad' : ''; };\n"
                       "  try {\n"
                       "    const s = (await act('/twin-cat', 'twin-cat', 'pass=' + (v < 16 ? '0' : '') + v.toString(16).toUpperCase())).status;\n"
                       "    if (s === 200) say('Saved.');\n"
                       "    else if (s === 202) say('Applied, but not saved: it is lost at the next restart.');\n"
                       "    else say('Error: not applied. Log in again and retry.', true);\n"
                       "  } catch (_) { say('Error: connection lost.', true); }\n"
                       "};\n</script>\n");
    frame_close(out, &f);
}

void web_page_status(struct html_sink *out, const struct web_snapshot *snap)
{
    static const struct frame f = {NO_CACHE, true, false, "System status"};
    frame_open(out, &f);
    html_sink_put(out, "<main class=\"overview status\"><h1>System status</h1>"
                       "<p class=\"desc\">The link to the other unit, its calls and diagnostics.</p>\n");
    status_page_write_overview(out, &snap->status, snap->info.uptime_seconds);
    html_sink_put(out, "</main>\n");
    frame_close(out, &f);
}

void web_page_wifiscan(struct html_sink *out, const struct web_snapshot *snap)
{
    frame_open(out, &FRESH);
    if (!snap->wifi_present) {
        html_sink_put(out, "<H3>Wi-Fi scan</H3><br>No Wi-Fi module found.");
    } else {
        html_sink_put(out, "<H3>Wi-Fi scan</H3>\n<table>\n<tr><td><b>Name (SSID)</b></td><td><b>Security</b></td>"
                           "<td><b>Signal (RSSI)</b></td><td><b>Channel</b></td></tr>\n");
        size_t count = snap->wifi_count < WEB_WIFI_MAX ? snap->wifi_count : WEB_WIFI_MAX;
        for (size_t i = 0; i < count; ++i) {
            const struct web_wifi_network *w = &snap->wifi[i];
            html_sink_put(out, "<tr><td>");
            html_sink_put_escaped(out, w->ssid);
            html_sink_put(out, "</td><td>");
            html_sink_put_escaped(out, w->security);
            html_sink_put(out, "</td><td>");
            html_sink_put_escaped(out, w->rssi);
            html_sink_printf(out, "</td><td>%u</td></tr>\n", (unsigned)w->channel);
        }
        html_sink_put(out, "</table><br>\n");
    }
    html_sink_put(out, "<p><a href=\"settings.htm?P8\">Back to Wi-Fi settings</a></p>");
    frame_close(out, &FRESH);
}

void web_page_dyndns(struct html_sink *out, const struct web_snapshot *snap)
{
    struct frame f = {NO_CACHE, true, true, NULL};
    frame_open(out, &f);
    html_sink_put_escaped(out, snap->message);
    frame_close(out, &f);
}

/* ---- help and forms ------------------------------------------------------------------------------- */

void web_page_help_export(struct html_sink *out)
{
    frame_open(out, &PLAIN);
    html_sink_put(out, "<b>Only the current profile is exported or imported.</b>");
    frame_close(out, &PLAIN);
}

/* One upload form, `first` (fixed markup) before its file field; the action and field names are those of v2.95 (/flash FIRMWARE|BOOTWARE, /importSettings SETTINGS). */
static void upload_form(struct html_sink *out, const char *action, const char *field, const char *button, const char *cls,
                        const char *first)
{
    html_sink_printf(out, "<form method=\"POST\" action=\"%s\" enctype=\"multipart/form-data\">%s"
                          "<input type=\"file\" name=\"%s\"><p><input type=\"submit\" value=\"%s\"%s%s%s></p></form>",
                     action, first, field, button, cls[0] != '\0' ? " class=\"" : "", cls, cls[0] != '\0' ? "\"" : "");
}

/* Deviation: one Backup & firmware page (settings export and import, application and bootloader upgrade) instead of separate
 * pages; /importBin, /update.htm and /boot.htm all show it. */
void web_page_maintenance(struct html_sink *out)
{
    frame_open(out, &PLAIN);
    html_sink_put(out, "<main class=\"overview\"><h1>Backup &amp; firmware</h1>"
                       "<h2 class=\"lbl\">Backup &amp; restore</h2>"
                       "<p class=\"desc\">The settings in a backup are those of the current profile only. The OpenRRC options "
                       "and saved DDNS setups are shared by all profiles.</p>\n"
                       "<div class=\"panels stack\"><section><h2>Export</h2>"
                       "<p class=\"sub\">The full backup holds the settings, the OpenRRC options and the saved DDNS setups. Only "
                       "OpenRRC can import it. The v2.95 file holds the settings alone and also works with the vendor firmware. Both "
                       "contain your passwords. The HTML report is for reading.</p>"
                       "<p><a class=\"btn\" href=\"exportFull\">Download full backup</a> "
                       "<a class=\"btn b2\" href=\"exportBin\">Download v2.95 settings file</a> "
                       "<a class=\"btn b2\" href=\"exportHTML\">Download HTML report</a></p></section>"
                       "<section><h2>Import</h2><p class=\"sub\">Load either file. Restart the unit after the import to use the "
                       "settings.</p>");
    upload_form(out, "/importSettings", "SETTINGS", "Import", "",
                /* before the file: the upload parser stops at the end of the file */
                "<p><label><input type=\"checkbox\" name=\"OPENRRC\" value=\"1\" checked> Also restore the OpenRRC options and saved "
                "DDNS setups (replaces those of the unit, for all profiles)</label></p>");
    html_sink_put(out, "</section></div>\n"
                       "<h2 class=\"lbl\">Firmware</h2>"
                       "<p class=\"desc\">Upgrade from a firmware file. The unit restarts after the upgrade.</p>\n"
                       "<div class=\"panels stack\"><section><h2>Application</h2>"
                       "<p class=\"sub\">OpenRRC or stock RRC firmware image.</p>");
    upload_form(out, "/flash", "FIRMWARE", "Upgrade application", "", "");
    html_sink_put(out, "</section><section><h2>Bootloader</h2>"
                       "<p class=\"sub\">No new bootloader is available yet. An interrupted upgrade can leave the unit "
                       "unable to start.</p>");
    upload_form(out, "/flash", "BOOTWARE", "Upgrade bootloader", "b3", "");
    html_sink_put(out, "</section></div></main>\n");
    frame_close(out, &PLAIN);
}

/* Restart device asks first: /restart.htm shows this page, and only /restart.htm?now restarts the unit. */
void web_page_restart_prompt(struct html_sink *out)
{
    frame_open(out, &PLAIN);
    html_sink_put(out, "<main class=\"overview\"><h1>Restart device</h1>"
                       "<p class=\"desc\">Restart the unit? Calls and web sessions end, and the unit is unreachable for a "
                       "few seconds. Settings that are not applied are lost.</p>\n"
                       "<p><a class=\"btn b3\" href=\"restart.htm?now\">Restart now</a> "
                       "<a class=\"btn b2\" href=\"info.htm\">Cancel</a></p></main>\n");
    frame_close(out, &PLAIN);
}

void web_page_message(struct html_sink *out, const char *text)
{
    frame_open(out, &FRESH);
    html_sink_put(out, text);
    frame_close(out, &FRESH);
}

void web_page_redirect(struct html_sink *out, const char *url)
{
    html_sink_printf(out, "HTTP/1.0 200 OK\nContent-Type: text/html\nExpires: -1\n"
                          "Cache-Control: no-cache, must-revalidate\nPragma: no-cache\n\n"
                          "<html>\n<head>\n<meta HTTP-EQUIV=\"REFRESH\" content=\"0; url=%s\">\n</head>\n<body>\n</body>\n</html>\n",
                     url);
}

void web_page_apply_prompt(struct html_sink *out)
{
    frame_open(out, &FRESH);
    html_sink_put(out, "<form method=\"GET\" action=\"apply.htm\"><input type=\"submit\" value=\"Apply changes\"></form>");
    frame_close(out, &FRESH);
}

void web_page_error(struct html_sink *out, unsigned code, const char *reason)
{
    html_sink_printf(out, "HTTP/1.0 %u %s\r\nContent-Type: text/plain\r\n\r\n%s\r\n", code, reason, reason);
}

/* ---- profiles ------------------------------------------------------------------------------------- */

static void put_select_begin(struct html_sink *out, const char *name)
{
    html_sink_printf(out, "<select name=\"%s\" id=\"%s\">", name, name);
}

static void put_option(struct html_sink *out, const char *value, const char *caption, bool selected)
{
    html_sink_put(out, "<option value=\"");
    html_sink_put_escaped(out, value);
    html_sink_put(out, selected ? "\" selected>" : "\">");
    html_sink_put_escaped(out, caption);
    html_sink_put(out, "</option>");
}

static void form_row(struct html_sink *out, const char *caption)
{
    html_sink_put(out, "<tr><td>");
    html_sink_put(out, caption);
    html_sink_put(out, "</td><td>");
}

void web_page_profiles(struct html_sink *out, const struct web_snapshot *snap, const char *query)
{
    frame_open(out, &FRESH);
    html_sink_put(out, "<H3>Profiles</H3>\n<form name=\"profiles\" method=\"post\" action=\"/profilesPOST\"><table>");

    form_row(out, "Active profile:");
    put_select_begin(out, "newProfile");
    put_option(out, "0", "Default", snap->profile_selected == 0);
    for (unsigned i = 0; i < WEB_PROFILE_COUNT; ++i) {
        char value[8], caption[WEB_PROFILE_NAME_MAX + 8];
        (void)fmt_snprintf(value, sizeof value, "%u", i + 1);
        if (snap->profiles[i].exists) {
            (void)fmt_snprintf(caption, sizeof caption, "%s", snap->profiles[i].name);
        } else {
            (void)fmt_snprintf(caption, sizeof caption, "Profile %u", i + 1);
        }
        put_option(out, value, caption, snap->profile_selected == i + 1);
    }
    html_sink_put(out, "</select></td></tr>");

    for (unsigned i = 0; i < WEB_PROFILE_COUNT; ++i) {
        if (!snap->profiles[i].exists) {
            continue;
        }
        char caption[32];
        (void)fmt_snprintf(caption, sizeof caption, "Profile %u name:", i + 1);
        form_row(out, caption);
        html_sink_printf(out, "<input type=\"text\" name=\"name%u\" size=\"27\" maxlength=\"25\" value=\"", i);
        html_sink_put_escaped(out, snap->profiles[i].name);
        html_sink_put(out, "\"></td></tr>");
    }
    if (snap->is_panel && snap->profile_exists_any) {
        form_row(out, "Change profile with the CW pot:");
        put_select_begin(out, "useCWpot");
        bool yes = settings_get_use_cw_pot(&snap->settings) != 0;
        put_option(out, "0", "No", !yes);
        put_option(out, "1", "Yes", yes);
        html_sink_put(out, "</select></td></tr>");
    }
    html_sink_put(out, "</table><p><input type=\"submit\" name=\"S1\" value=\"Submit\"></p></form>");   /* below the table, as on the settings pages */
    html_sink_put(out, "<p class=\"sub\">The settings pages edit the active profile. To keep the same network settings in every "
                       "profile, set Use common network settings on the Network page.</p>");
    if (snap->is_panel && snap->profile_exists_any) {
        /* Was the help frame of this page (profilehlp.htm). */
        html_sink_put(out,
            "<details><summary>Change profile with the CW pot</summary>"
            "<p>With this set to Yes, the CW pot selects the profile when the unit starts.</p>"
            "<p>After a start, the three front LEDs flash a pattern that shows the current profile. To change it, turn the "
            "CW pot either way within 7 seconds, while the LEDs flash; the LEDs then show the profile you turn to. Stop at "
            "the profile you want: 7 seconds later the unit restarts and flashes the new pattern to confirm.</p>"
            "<p>LED patterns, left to right (X = lit):</p>"
            "<table><tr><th>Profile</th><th>Power (green)</th><th>Aux/Mic (red)</th><th>Aux/Mic (yellow)</th></tr>"
            "<tr><td>Default</td><td></td><td></td><td>X</td></tr>"
            "<tr><td>1</td><td></td><td>X</td><td></td></tr>"
            "<tr><td>2</td><td></td><td>X</td><td>X</td></tr>"
            "<tr><td>3</td><td>X</td><td></td><td>X</td></tr>"
            "<tr><td>4</td><td>X</td><td>X</td><td></td></tr>"
            "<tr><td>5</td><td>X</td><td>X</td><td>X</td></tr></table>"
            "<p><b>If the CW pot also sets your CW speed, set the speed again after the restart.</b></p></details>");
    }
    if (query != NULL && strcmp(query, "profileChanged") == 0) {
        html_sink_put(out, "<p><b>Check the settings, then restart the unit to switch to the new profile. "
                           "<a href=\"restart.htm\">Restart now</a></b></p>");
    }
    frame_close(out, &FRESH);
}

/* ---- settings.htm --------------------------------------------------------------------------------- */

static bool is_account_field(enum settings_id id)
{
    return id == SETTING_WEBUSR1 || id == SETTING_WEBPWD1 || id == SETTING_WEBUSR2 || id == SETTING_WEBPWD2;
}

static void put_dhcp_hidden(struct html_sink *out, const char *id, const uint8_t ip[4])
{
    html_sink_printf(out, "<input id=\"%s\" type=\"hidden\" value=\"%u.%u.%u.%u\">\n", id, ip[0], ip[1], ip[2], ip[3]);
}

/* OpenRRC addition: the DDNS service list also names providers. The settings format knows only 0 (members.dyndns.org) and 1
 * (Custom): a named provider is Custom with its two servers in data-p. The script fills in and hides the server rows; without a
 * script they stay in view and are typed in. */
static void put_ddns_provider(struct html_sink *out, const struct web_snapshot *snap)
{
    static const struct { const char *name, *server, *check; } P[] = {
        {"RemoteRig", "ddns.remoterig.com", "chkip.remoterig.com"},
        {"No-IP", "dynupdate.no-ip.com", "checkip.dyndns.org"},
        {"Dynu", "api.dynu.com", "checkip.dynu.com"},
        {"DuckDNS", "www.duckdns.org", "checkip.dyndns.org"},
    };
    const bool named = settings_get_number(&snap->settings, SETTING_HOST_SELECT) != 0;
    bool found = false;
    char server[SETTINGS_DDNS_NAME_MAX + 1], check[SETTINGS_DDNS_NAME_MAX + 1];

    settings_get_ddns_name(&snap->settings, SETTINGS_DDNS_SERVER, server);
    settings_get_ddns_name(&snap->settings, SETTINGS_DDNS_CHECK, check);
    html_sink_put(out, "<select name=\"hostSelect\" id=\"hostSelect\" autocomplete=\"off\"><option value=\"0\">members.dyndns.org</option>");
    for (size_t i = 0; i < sizeof P / sizeof P[0]; ++i) {
        const bool sel = named && strcmp(server, P[i].server) == 0 && strcmp(check, P[i].check) == 0;
        found = found || sel;
        html_sink_printf(out, "<option value=\"1\" data-p=\"%s|%s\"%s>%s</option>", P[i].server, P[i].check, sel ? " selected" : "",
                         P[i].name);
    }
    html_sink_printf(out, "<option value=\"1\"%s>Custom</option></select>", named && !found ? " selected" : "");
}

/* Runs after the last DDNS field. DuckDNS takes any user name; "nouser" is what its own instructions use. */
static void put_ddns_provider_script(struct html_sink *out)
{
    html_sink_put(out, "<script>{\n"
                       "const $ = (i) => document.getElementById(i), l = $('hostSelect'), f = [$('ddnsServer'), $('ddnsCheck')], u = $('username');\n"
                       "const show = () => { for (const e of f) e.closest('tr').hidden = l.selectedIndex < l.length - 1; };\n"
                       "l.onchange = () => {\n"
                       "  const p = l.selectedOptions[0].dataset.p, duck = /duckdns/.test(p);\n"
                       "  if (p) p.split('|').forEach((v, i) => { f[i].value = v; });\n"
                       "  if (duck) u.value = 'nouser'; else if (u.value === 'nouser') u.value = '';\n"
                       "  show();\n"
                       "};\n"
                       "show();\n}</script>\n");
}

static void put_control(struct html_sink *out, const struct web_snapshot *snap, const struct web_text *text,
                        enum settings_id id, bool disabled)
{
    const struct settings_field *f = settings_field(id);
    const char *off = disabled ? " disabled" : "";
    char value[128];
    (void)settings_format(&snap->settings, id, value, sizeof value);

    if (f->kind == SETTING_KIND_ACTION) {
        bool on = settings_get_number(&snap->settings, id) != 0;
        html_sink_printf(out, "<input type=\"submit\" name=\"%s\" value=\"%s\" class=\"%s\"%s>", f->key,
                         on ? "ON" : "OFF", on ? "ok" : "bad", off);
        return;
    }
    if (id == SETTING_HOST_SELECT && !snap->is_panel) {
        put_ddns_provider(out, snap);
        return;
    }
    if (text != NULL && text->option != NULL) {
        char ov[32], oc[64];
        if (text->option(text->ctx, id, 0, ov, sizeof ov, oc, sizeof oc)) {
            const char *onchg = id == SETTING_DHCP ? " onchange=\"ipfnc(0,this.value);\"" : "";
            html_sink_printf(out, "<select name=\"%s\" id=\"%s\"%s%s>", f->key, f->key, off, onchg);
            for (size_t i = 0; text->option(text->ctx, id, i, ov, sizeof ov, oc, sizeof oc); ++i) {
                put_option(out, ov, oc, strcmp(ov, value) == 0);
            }
            html_sink_put(out, "</select>");
            return;
        }
    }
    bool password = f->kind == SETTING_KIND_PASSWORD;
    /* The DDNS password also takes a DuckDNS token with its hyphens (settings_set_checked stores it without them). */
    const unsigned max = id == SETTING_PASSWD ? 36u : (unsigned)f->size;
    html_sink_printf(out, "<input type=\"%s\" name=\"%s\" id=\"%s%s\" size=\"%u\" maxlength=\"%u\" value=\"",
                     password ? "password" : "text", f->key, password ? "Q" : "", f->key, (unsigned)f->size + 2u, max);
    html_sink_put_escaped(out, value);   /* v2.95 wrote the value unescaped */
    html_sink_printf(out, "\"%s>", off);
    if (password) {
        html_sink_printf(out, " <button type=\"button\" onclick=\"swapPwdMode('Q%s',this);\">Show</button>", f->key);
    }
}

/* OpenRRC addition: the DDNS update server and IP check server on the Dynamic DNS page (v2.95: serial console only). */
static unsigned ddns_name_rows(struct html_sink *out, const struct web_snapshot *snap)
{
    static const struct { enum settings_ddns_name which; const char *name; const char *label; } ROWS[] = {
        {SETTINGS_DDNS_SERVER, WEB_FORM_DDNS_SERVER, "DDNS update server"},
        {SETTINGS_DDNS_CHECK, WEB_FORM_DDNS_CHECK, "IP check server"},
    };
    char value[SETTINGS_DDNS_NAME_MAX + 1];

    for (size_t i = 0; i < sizeof ROWS / sizeof ROWS[0]; ++i) {
        settings_get_ddns_name(&snap->settings, ROWS[i].which, value);
        html_sink_printf(out, "<tr><td>%s</td><td><input type=\"text\" name=\"%s\" id=\"%s\" size=\"%u\" maxlength=\"%u\" value=\"",
                         ROWS[i].label, ROWS[i].name, ROWS[i].name, (unsigned)SETTINGS_DDNS_NAME_MAX + 2u,
                         (unsigned)SETTINGS_DDNS_NAME_MAX);
        html_sink_put_escaped(out, value);
        html_sink_put(out, "\"></td></tr>");
    }
    return (unsigned)(sizeof ROWS / sizeof ROWS[0]);
}

/* Help under a control: one line in view, the rest behind "More". Both are fixed markup of this file. */
static void put_help(struct html_sink *out, const char *line, const char *more)
{
    html_sink_put(out, "<p class=\"sub\">");
    html_sink_put(out, line);
    html_sink_put(out, "</p><details class=\"sub\"><summary>More</summary><p>");
    html_sink_put(out, more);
    html_sink_put(out, "</p></details>\n");
}

/* OpenRRC addition: the saved DDNS accounts (settings/ddns_slots.h) as one drop-down. Script-only POSTs like the options below. A
 * choice changes the live settings, so the page is loaded again and offers Apply changes. */
static void put_ddns_slots(struct html_sink *out, const struct web_snapshot *snap)
{
    const char *host = settings_get_string(&snap->settings, SETTING_HOST_NAME_OWN);
    const bool stored = snap->ddns_slot_current >= 0;

    html_sink_put(out, "<h2>DDNS setup</h2>\n<table border=\"0\"><tr><td>Setup in use</td><td><select id=\"ds\" autocomplete=\"off\">");
    if (!stored) {   /* the live account is new or was changed */
        html_sink_put(out, "<option value=\"\">");
        html_sink_put_escaped(out, host[0] != '\0' ? host : "New setup");
        html_sink_put(out, "</option>");
    }
    for (int i = 0; i < DDNS_SLOTS_COUNT; ++i) {
        if (snap->ddns_slots[i][0] == '\0')
            continue;
        html_sink_printf(out, "<option value=\"u%d\"%s>", i, i == snap->ddns_slot_current ? " selected" : "");
        html_sink_put_escaped(out, snap->ddns_slots[i]);
        html_sink_put(out, !stored && strcmp(host, snap->ddns_slots[i]) == 0 ? " (saved copy)</option>" : "</option>");
    }
    if (host[0] != '\0')
        html_sink_put(out, "<option value=\"n0\">Add new setup...</option>");
    html_sink_put(out, "</select>");
    if (host[0] != '\0')
        html_sink_put(out, " <button type=\"button\" class=\"b3\" id=\"dd\">Delete</button>");
    html_sink_put(out, "</td></tr>");
    if (snap->message[0] != '\0') {   /* the setup the unit runs now; a change that waits for Apply changes is not in it */
        const char *cls = strncmp(snap->message, "OK", 2) == 0 ? "ok" : strncmp(snap->message, "Error", 5) == 0 ? "bad" : "";
        html_sink_printf(out, "<tr><td>Status</td><td class=\"%s\">", cls);
        html_sink_put_escaped(out, snap->message);
        html_sink_put(out, "</td></tr>");
    }
    html_sink_put(out, "</table><span id=\"ds-r\" role=\"status\"></span>");
    _Static_assert(DDNS_SLOTS_COUNT == 3, "the help text names the number of setups");
    put_help(out, "Switch between saved setups here, then press Apply changes.",
             "Choosing a setup loads it into the fields below, and the setup you leave is saved on the unit. To try another "
             "provider, choose Add new setup: changing the fields of a setup replaces it. The unit holds up to 3 setups, shared by all "
             "profiles and part of the full backup. The control unit must call the host name in use. "
             "<a href=\"latestDynDNSMsg\">Last DDNS reply</a>");
    html_sink_put(out, "<script>{\n");
    html_sink_put(out, ACTION_JS);
    html_sink_printf(out, "const l = document.getElementById('ds'), d = document.getElementById('dd'), r = document.getElementById('ds-r');\n"
                          "const was = l.value;\n"
                          "const go = async (a) => {\n"
                          "  let s = 0;\n"
                          "  try { s = (await act('/ddns-slot', 'ddns-slot', 'slot=' + a)).status; } catch (_) {}\n"
                          "  if (s === 200) return location.reload();\n"
                          "  l.value = was; r.className = 'bad';\n"
                          "  r.textContent = s === 409 ? 'Error: the unit holds %d DDNS setups. Delete one first.' : 'Error: not changed. Log in again and retry.';\n"
                          "};\n", DDNS_SLOTS_COUNT);
    html_sink_put(out, "l.onchange = () => { if (l.value) go(l.value); };\n"
                       "if (d) d.onclick = () => { if (confirm('Delete the DDNS setup ' + l.selectedOptions[0].text + '?')) go('d0'); };\n"
                       "}</script>\n");
}

/* OpenRRC option (not in v2.95) on the Audio page: a form of its own, because the settings form above writes the v2.95 settings
 * image. One ON/OFF button like the receive playout options below it (not a primary button: the page keeps one, Submit or
 * Apply changes). A click applies at once and goes to the OpenRRC options record ("audio=1" turns the stream off). */
static void put_audio_stream(struct html_sink *out, const struct web_snapshot *snap)
{
    const bool on = snap->audio_off == 0;
    html_sink_printf(out, "<h2>Audio stream</h2>\n<form id=\"as\"><table border=\"0\"><tr><td>Audio stream</td><td>"
                          "<input type=\"submit\" id=\"as-v\" value=\"%s\" class=\"%s\"></td></tr></table>"
                          "<span id=\"as-r\" role=\"status\"></span>", on ? "ON" : "OFF", on ? "ok" : "bad");
    put_help(out, "Turn it off on both units for digital modes that do not use this audio.",
             "Off: this unit sends one silent packet a second and plays no audio. "
             "Calls, PTT and serial data go on. A click applies at once and is kept.");
    html_sink_put(out, "</form>\n<script>{\n");
    html_sink_put(out, ACTION_JS);
    html_sink_put(out, "const b = document.getElementById('as-v'), r = document.getElementById('as-r');\n"
                       "const say = (text, bad) => { r.textContent = text; r.className = bad ? 'bad' : ''; };\n"
                       "document.getElementById('as').onsubmit = async (e) => {\n"
                       "  e.preventDefault();\n"
                       "  const off = b.value === 'ON';\n"
                       "  try {\n"
                       "    const s = (await act('/audio-stream', 'audio-stream', 'audio=' + (off ? 1 : 0))).status;\n"
                       "    if (s !== 200 && s !== 202) return say('Error: not applied. Log in again and retry.', true);\n"
                       "    b.value = off ? 'OFF' : 'ON'; b.className = off ? 'bad' : 'ok';\n"
                       "    say(s === 200 ? 'Saved.' : 'Applied, but not saved: it is lost at the next restart.');\n"
                       "  } catch (_) { say('Error: connection lost.', true); }\n"
                       "};\n}</script>\n");
}

/* OpenRRC option (deviation from v2.95) on the Radio page of a radio unit: the end of a call does not switch the radio off. A form
 * of its own like the audio stream option ("leave=1" leaves the radio on). */
static void put_leave_radio_on(struct html_sink *out, const struct web_snapshot *snap)
{
    const bool on = snap->leave_radio_on == WEB_LEAVE_RADIO_ON_ON;
    html_sink_printf(out, "<h2>Radio power</h2>\n<form id=\"lr\"><table border=\"0\"><tr><td>Leave radio on after a call</td><td>"
                          "<input type=\"submit\" id=\"lr-v\" value=\"%s\" class=\"%s\"></td></tr></table>"
                          "<span id=\"lr-r\" role=\"status\"></span>", on ? "ON" : "OFF", on ? "ok" : "bad");
    put_help(out, "On: this unit does not switch the radio off when the call ends or the link is lost. PTT is still released.",
             "The unit sends no power-off command, does not press the power key and keeps the radio's power line on. "
             "The radio can still go off if it is powered through OUT0, OUT1 or OUT2 (for example an output "
             "set to Connect), if your software sends a power-off command, or if this unit restarts. A radio held on by its "
             "power line may not switch off at its front panel: turn this option off first. "
             "A click applies at once and is kept after a restart.");
    html_sink_put(out, "</form>\n<script>{\n");
    html_sink_put(out, ACTION_JS);
    html_sink_put(out, "const b = document.getElementById('lr-v'), r = document.getElementById('lr-r');\n"
                       "const say = (text, bad) => { r.textContent = text; r.className = bad ? 'bad' : ''; };\n"
                       "document.getElementById('lr').onsubmit = async (e) => {\n"
                       "  e.preventDefault();\n"
                       "  const on = b.value !== 'ON';\n"
                       "  try {\n"
                       "    const s = (await act('/radio-power', 'radio-power', 'leave=' + (on ? 1 : 0))).status;\n"
                       "    if (s !== 200 && s !== 202) return say('Error: not applied. Log in again and retry.', true);\n"
                       "    b.value = on ? 'ON' : 'OFF'; b.className = on ? 'ok' : 'bad';\n"
                       "    say(s === 200 ? 'Saved.' : 'Applied, but not saved: it is lost at the next restart.');\n"
                       "  } catch (_) { say('Error: connection lost.', true); }\n"
                       "};\n}</script>\n");
}

/* OpenRRC receive playout options (not in v2.95), at the top of the Audio page after the audio stream option, above the settings
 * form. One ON/OFF button each, like the I/O page outputs: a click saves all three to
 * the OpenRRC options record (POST /rx-playout, "rx=" and three digits). They take effect on the next call. The script sits
 * in a block of its own, so its `act` does not clash with the one of the audio stream form. */
static void put_rx_playout(struct html_sink *out, const struct web_snapshot *snap)
{
    static const struct {
        uint8_t bit;
        const char *label;
    } ROWS[] = {{WEB_RX_SMOOTH, "Smooth playout"}, {WEB_RX_CONCEAL, "Loss concealment"}, {WEB_RX_ADAPT, "Adaptive delay"}};

    html_sink_put(out, "<h2>Receive playout</h2>\n<form id=\"rx\"><table border=\"0\">");
    for (size_t i = 0; i < sizeof ROWS / sizeof ROWS[0]; ++i) {
        const bool on = (snap->rx_playout & ROWS[i].bit) != 0;
        html_sink_printf(out, "<tr><td>%s</td><td><input type=\"submit\" data-rx=\"%u\" value=\"%s\" class=\"%s\"></td></tr>",
                         ROWS[i].label, (unsigned)ROWS[i].bit, on ? "ON" : "OFF", on ? "ok" : "bad");
    }
    html_sink_put(out, "</table><span id=\"rx-r\" role=\"status\"></span>");
    put_help(out, "For a poor link. A click saves; it applies from the next call.",
             "Smooth playout keeps the timing when a packet is lost. Loss concealment fills gaps with quiet noise. "
             "Adaptive delay starts at the receive jitter delay and follows the link. Both include smooth playout.");
    html_sink_put(out, "</form>\n<script>{\n");
    html_sink_put(out, ACTION_JS);
    html_sink_put(out, "const f = document.getElementById('rx'), r = document.getElementById('rx-r');\n"
                       "const bs = [...f.querySelectorAll('input[data-rx]')];\n"
                       "const say = (text, bad) => { r.textContent = text; r.className = bad ? 'bad' : ''; };\n"
                       "f.onsubmit = async (e) => {\n"
                       "  e.preventDefault();\n"
                       "  if (!e.submitter) return;\n"
                       "  const v = bs.reduce((a, b) => b.value === 'ON' ? a | +b.dataset.rx : a, 0) ^ +e.submitter.dataset.rx;\n"
                       "  try {\n"
                       "    const s = (await act('/rx-playout', 'rx-playout', 'rx=' + [1, 2, 4].map((k) => v & k ? 1 : 0).join(''))).status;\n"
                       "    if (s !== 200 && s !== 202) return say('Error: not applied. Log in again and retry.', true);\n"
                       "    for (const b of bs) { const on = (v & +b.dataset.rx) !== 0; b.value = on ? 'ON' : 'OFF'; b.className = on ? 'ok' : 'bad'; }\n"
                       "    say(s === 200 ? 'Saved. Applies from the next call.' : 'Applied, but not saved: it is lost at the next restart.');\n"
                       "  } catch (_) { say('Error: connection lost.', true); }\n"
                       "};\n}</script>\n");
}

/* True if the field is on the page for this unit: the unit's audience and hardware, and the login rule for the web accounts. */
static bool field_shown(const struct web_snapshot *snap, enum settings_id id)
{
    return settings_visible(id, snap->is_panel, snap->hw_rev) &&
           (!is_account_field(id) || web_form_account_field_writable(&snap->settings, id, snap->auth));
}

static size_t section_rows(const struct web_snapshot *snap, const struct web_section *sec)
{
    size_t n = 0;
    for (size_t k = 0; k < sec->count; ++k) {
        n += field_shown(snap, sec->ids[k]) ? 1u : 0u;
    }
    return n + (sec->ddns_servers && !snap->is_panel ? 2u : 0u);
}

/* True if a text field of the section that the page shows holds a value: a folded section is then drawn open. */
static bool section_has_text(const struct web_snapshot *snap, const struct web_section *sec)
{
    for (size_t k = 0; k < sec->count; ++k) {
        const enum settings_id id = sec->ids[k];
        const unsigned kind = settings_field(id)->kind;
        if ((kind == SETTING_KIND_STRING || kind == SETTING_KIND_PASSWORD) && field_shown(snap, id)) {
            const char *v = settings_get_string(&snap->settings, id);
            if (v != NULL && v[0] != '\0') {
                return true;
            }
        }
    }
    return false;
}

/* The short help under a section (it was the help frame of v2.95 and earlier OpenRRC builds). Plain text in the page, so the
 * page keeps its width and the help sits next to its controls. */
static void put_note(struct html_sink *out, const struct web_snapshot *snap, enum web_note note)
{
    switch (note) {
    case WEB_NOTE_PING:
        html_sink_put(out, "<p class=\"sub\">If the ping watchdog restarts the unit on failure, set the startup delay to more "
                           "than 300 seconds.</p>");
        break;
    case WEB_NOTE_BAUD:
        if (!snap->mini_variant) {
            html_sink_put(out, "<details><summary>Typical baud rates</summary><table>\n"
                               "<tr><td><b>Baud rate</b></td><td><b>Radio</b></td></tr>\n");
            html_sink_row(out, "9600", "IC-R2500");
            html_sink_row(out, "19200", "IC-706, FT-8800/8900");
            html_sink_row(out, "38400", "IC-7100, IC-2820, DX-SR8");
            html_sink_row(out, "48000", "FTM-350");
            html_sink_row(out, "57600", "TS480, TS2000, TM-D710");
            html_sink_row(out, "64000", "FT-100, FT-857");
            html_sink_put(out, "</table></details>\n");
        }
        break;
    case WEB_NOTE_DDNS_SERVICE:
        /* lock_peer_host (app_sip.c): with the check interval at Off, the radio unit takes its host name from the SIP requests
         * of the control unit. */
        put_help(out, "Choose your provider, and a check interval other than Off to start the updates.",
                 "With Off, the unit takes its host name from the address the control unit calls. With Custom, enter your "
                 "provider's update server (DynDNS2 update requests) and an IP check server that answers like checkip.dyndns.org "
                 "(\"Current IP Address: ...\"). The other choices fill in both servers; without JavaScript, use Custom.");
        break;
    case WEB_NOTE_DDNS_ACCOUNT:
        put_help(out, "Updates use plain HTTP: the user name and password cross the network unencrypted.",
                 "For DuckDNS, enter the full host name (name.duckdns.org), the user name nouser and your token as the password.");
        put_ddns_provider_script(out);
        break;
    case WEB_NOTE_OUTPUTS:
        if (!snap->is_panel) {
            html_sink_put(out, "<p class=\"sub\">An ON/OFF button works only when the output's mode is On/Off. Press Apply "
                               "changes to keep its state after a restart.</p>");
        }
        break;
    case WEB_NOTE_WIFI:
        html_sink_put(out, "<p class=\"sub\"><a href=\"wifiscan.htm\">Scan for nearby networks</a>. With IP interface set to "
                           "Auto on the Network page, the unit uses Wi-Fi when Ethernet has no link.</p>");
        break;
    default:
        break;
    }
}

/* One section: a heading and a table of rows, all in the page's one form, then its note. A folded section is a <details>
 * element, closed while its text fields are empty; its fields are still sent with the form. Returns the rows written. */
static unsigned put_section(struct html_sink *out, const struct web_snapshot *snap, const struct web_text *text,
                            const struct web_section *sec)
{
    if (section_rows(snap, sec) == 0) {
        return 0;
    }
    if (sec->fold) {
        html_sink_put(out, section_has_text(snap, sec) ? "<details open><summary>" : "<details><summary>");
        html_sink_put_escaped(out, sec->title);
        html_sink_put(out, "</summary>");
    } else {
        html_sink_put(out, "<h2>");
        html_sink_put_escaped(out, sec->title);
        html_sink_put(out, "</h2>");
    }
    html_sink_put(out, "<table border=\"0\">");
    unsigned rows = 0;
    for (size_t k = 0; k < sec->count; ++k) {
        const enum settings_id id = sec->ids[k];
        if (!field_shown(snap, id)) {
            continue;
        }
        const struct settings_field *f = settings_field(id);
        const bool disabled = snap->mini_variant && f->variant_gated;
        const char *label = text != NULL && text->label != NULL ? text->label(text->ctx, id) : NULL;
        html_sink_put(out, "<tr><td>");
        html_sink_put_escaped(out, label != NULL ? label : f->key);
        html_sink_put(out, "</td><td>");
        put_control(out, snap, text, id, disabled);
        html_sink_put(out, "</td></tr>");
        ++rows;
    }
    if (sec->ddns_servers && !snap->is_panel) {
        rows += ddns_name_rows(out, snap);
    }
    /* Deviation from v2.95: per-source local sidetone checkboxes (OpenRRC options) sit inside the Sidetone table with no
     * name= attribute so the main Submit button does not send them to /settings. Changes post to /sidetone-sources. */
    const bool sidetone_opts = sec->page == WEB_PAGE_KEYER && sec->count > 0 && sec->ids[0] == SETTING_SIDE_TONE_HZ &&
                               snap->is_panel && snap->sidetone_sources != WEB_SIDETONE_SOURCES_NONE;
    if (sidetone_opts) {
        static const struct {
            uint8_t bit;
            const char *label;
        } ST[] = {
            {WEB_ST_KEY_INPUT, "Key input (straight key, external keyer, USB DTR)"},
            {WEB_ST_PADDLE, "Paddle"},
            {WEB_ST_WINKEYER, "WinKeyer"},
        };
        html_sink_put(out, "<tr><td>Local sidetone for</td><td>");
        for (size_t i = 0; i < sizeof ST / sizeof ST[0]; ++i) {
            html_sink_printf(out, "<label><input type=\"checkbox\" data-st=\"%u\"%s> %s</label>%s",
                             (unsigned)ST[i].bit, (snap->sidetone_sources & ST[i].bit) != 0 ? " checked" : "",
                             ST[i].label, i + 1 < sizeof ST / sizeof ST[0] ? "<br>" : " <span id=\"st-r\" role=\"status\"></span>");
        }
        html_sink_put(out, "</td></tr>");
    }
    html_sink_put(out, "</table>");
    if (sidetone_opts) {
        html_sink_put(out, "<p class=\"sub\">Changes to the local sidetone sources apply at once and are saved on their own. "
                           "Set Sidetone Hz to 0 to turn off all local sidetone.</p>");
    }
    put_note(out, snap, (enum web_note)sec->note);
    if (sec->fold) {
        html_sink_put(out, "</details>");
    }
    return rows;
}

bool web_page_settings(struct html_sink *out, const struct web_snapshot *snap, const struct web_text *text,
                       const char *query)
{
    if (query == NULL || strlen(query) < 2 || !isdigit((unsigned char)query[1])) {
        return false;
    }
    unsigned page = (unsigned)fw_atoi(query + 1) & 0xffu;
    const struct frame f_ip = {NO_CACHE, false, false, NULL};
    const struct frame *f_ptr = page == WEB_PAGE_NETWORK ? &f_ip : &FRESH;

    frame_open(out, f_ptr);
    if (page == WEB_PAGE_NETWORK) {
        html_sink_printf(out, "<body onload=\"ipfnc(1,%u);\">\r\n",
                         (unsigned)settings_get_number(&snap->settings, SETTING_DHCP));
    }
    html_sink_put(out, "<H3>");
    html_sink_put_escaped(out, web_layout_page_title(page));
    html_sink_put(out, "</H3>\n");
    /* Pending changes are named at the top too: on a long page the Apply changes button at the bottom is out of sight. */
    if (snap->settings_dirty) {
        html_sink_put(out, "<p class=\"sub\">Changes are waiting. <a href=\"apply.htm\">Apply changes</a> saves them and "
                           "restarts the unit.</p>\n");
    }
    /* The OpenRRC audio options have forms of their own (they go to the OpenRRC options record and apply at once, without
     * Submit or Apply changes). They come first, so the settings form ends the page with its Submit button. */
    if (page == WEB_PAGE_RADIO && snap->leave_radio_on != WEB_LEAVE_RADIO_ON_NONE)
        put_leave_radio_on(out, snap);
    if (page == WEB_PAGE_DDNS && !snap->is_panel && snap->ddns_slot_current != WEB_DDNS_SLOTS_NOT_OFFERED)
        put_ddns_slots(out, snap);
    if (page == WEB_PAGE_AUDIO && snap->audio_off != WEB_AUDIO_OFF_NONE)
        put_audio_stream(out, snap);
    if (page == WEB_PAGE_AUDIO && snap->rx_playout != WEB_RX_PLAYOUT_NONE)
        put_rx_playout(out, snap);
    html_sink_put(out, "<form id=\"setfrm\" method=\"POST\" action=\"/settings\">");

    unsigned rows = 0;
    for (size_t i = 0; i < web_layout_section_count(); ++i) {
        const struct web_section *sec = web_layout_section(i);
        if (sec->page == page) {
            rows += put_section(out, snap, text, sec);
        }
    }
    html_sink_put(out, "<input name=\"refurlen\" type=\"hidden\" value=\"/settings.htm?");
    html_sink_put_escaped(out, query);
    html_sink_put(out, "\">\n");
    html_sink_printf(out, "<input id=\"dhcpON\" type=\"hidden\" value=\"%u\">\n",
                     (unsigned)settings_get_number(&snap->settings, SETTING_DHCP));
    put_dhcp_hidden(out, "dhcpIP", snap->info.ip);
    put_dhcp_hidden(out, "dhcpNM", snap->info.netmask);
    put_dhcp_hidden(out, "dhcpGW", snap->info.gateway);
    put_dhcp_hidden(out, "dhcpDNS", snap->info.dns);
    if (rows > 0) {
        /* Deviation: v2.95 names this button "BXYZ1". Browsers send a named submit button as a field, and the
         * POST parser does not know it, so every save logged it as an unknown form field. Without a name it is not sent. */
        /* One primary button at a time: with changes waiting for Apply changes, Submit is the secondary button. */
        html_sink_printf(out, "<p><input type=\"submit\" value=\"Submit\"%s></p></form>\r\n",
                         snap->settings_dirty ? " class=\"b2\"" : "");
    } else {
        html_sink_put(out, "</form>\r\n<p>This page has no settings for this unit.</p><br>");
    }
    if (snap->settings_dirty) {
        html_sink_put(out, "<form method=\"GET\" action=\"apply.htm\"><input type=\"submit\" value=\"Apply changes\"></form>");
    }
    if (page == WEB_PAGE_KEYER && snap->is_panel && snap->sidetone_sources != WEB_SIDETONE_SOURCES_NONE) {
        html_sink_put(out, "<script>{\n");
        html_sink_put(out, ACTION_JS);
        html_sink_put(out, "const bs = [...document.querySelectorAll('input[data-st]')], r = document.getElementById('st-r');\n"
                           "const say = (text, bad) => { r.textContent = text; r.className = bad ? 'bad' : ''; };\n"
                           "const save = async () => {\n"
                           "  const v = bs.reduce((a, b) => b.checked ? a | +b.dataset.st : a, 0);\n"
                           "  try {\n"
                           "    const s = (await act('/sidetone-sources', 'sidetone-sources', 'st=' + [1, 2, 4].map((k) => v & k ? 1 : 0).join(''))).status;\n"
                           "    if (s === 200) say('Saved.');\n"
                           "    else if (s === 202) say('Applied, but not saved: it is lost at the next restart.');\n"
                           "    else say('Error: not applied. Log in again and retry.', true);\n"
                           "  } catch (_) { say('Error: connection lost.', true); }\n"
                           "};\n"
                           "for (const b of bs) b.onchange = save;\n"
                           "}</script>\n");
    }
    if (page == WEB_PAGE_NETWORK) {
        html_sink_put(out, "</body>\r\n");
    }
    frame_close(out, f_ptr);
    return true;
}
