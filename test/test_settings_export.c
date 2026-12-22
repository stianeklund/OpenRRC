/* SPDX-License-Identifier: GPL-3.0-or-later */
/* /exportBin and /exportHTML. */
#include "web/settings_export.h"

#include <stdio.h>
#include <string.h>

#include "settings/settings_file.h"
#include "fw_webfile_vectors.h"
#include "test.h"

static void test_bin_head_matches_reference(void)
{
    char head[600];
    size_t n = settings_export_bin_head(head, sizeof head, NULL);
    /* compatibility format of the download head: both LFs that end it are sent as CR LF */
    char want[600];
    snprintf(want, sizeof want, "%sContent-Length: %lu\r\n\r\n", FW_WF_BIN_HEAD, (unsigned long)0x501);
    CHECK_EQ_STR(want, head);
    CHECK_EQ_INT(strlen(want), n);
    CHECK_EQ_STR("Content-Length: %lu\n\n", FW_WF_BIN_CONTENT_LENGTH);
    CHECK_EQ_INT(0, settings_export_bin_head(head, 50, NULL));
}

static void test_html_head(void)
{
    char head[600];
    size_t n = settings_export_html_head(head, sizeof head, NULL, 70000);
    char want[600];
    snprintf(want, sizeof want, "%sContent-Length: 70000\r\n\r\n", FW_WF_HTML_HEAD);
    CHECK_EQ_STR(want, head);
    CHECK_EQ_INT(strlen(want), n);
    CHECK_EQ_STR("Content-Length: %u\n\n", FW_WF_HTML_CONTENT_LENGTH);
}

struct label_ctx {
    int calls;
};

static const char *vendor_label(void *ctx, enum settings_id id)
{
    struct label_ctx *c = ctx;
    c->calls++;
    for (size_t i = 0; i < FW_WF_EXPORT_ROW_COUNT; ++i) {
        if (strcmp(fw_wf_export_rows[i].key, settings_field(id)->key) == 0) {
            return fw_wf_export_rows[i].label;
        }
    }
    return NULL;
}

static struct settings g_settings;

static void test_rows_follow_firmware_table(void)
{
    struct settings_default_params p = {.unit = SETTINGS_UNIT_PANEL, .program_mode = 1, .hw_rev = 7};
    settings_set_defaults(&g_settings, &p);
    struct label_ctx lc = {0};
    static char body[16384];
    struct settings_export_html env = {.settings = &g_settings,
                                       .info_html = "<INFO>",
                                       .status_html = "<STATUS>",
                                       .label = vendor_label,
                                       .label_ctx = &lc};
    size_t n = settings_export_html_body(body, sizeof body, &env);
    CHECK(n > 0);
    CHECK_EQ_INT(strlen(body), n);
    CHECK(strncmp(body, "<INFO><h3>Settings</h3><table>", 30) == 0);

    /* every row, in table order, with its label */
    const char *p_ = body + 30;
    for (size_t i = 0; i < FW_WF_EXPORT_ROW_COUNT; ++i) {
        const char *open = strstr(p_, "<tr><td>");
        CHECK(open == p_);
        if (open != p_) {
            return;
        }
        char want[240];
        char esc[200];
        size_t k = 0;
        for (const char *c = fw_wf_export_rows[i].label; *c != '\0'; ++c) {
            if (*c == '"' || *c == '&' || *c == '\'' || *c == '<' || *c == '>') {
                k += (size_t)snprintf(esc + k, sizeof esc - k, "&#%u;", (unsigned)*c);
            } else {
                esc[k++] = *c;
            }
        }
        esc[k] = '\0';
        snprintf(want, sizeof want, "<tr><td>%s</td><td>", esc);
        CHECK(strncmp(p_, want, strlen(want)) == 0);
        const char *end = strstr(p_, "</td></tr>\n");
        CHECK(end != NULL);
        p_ = end + 11;
    }
    CHECK(strncmp(p_, "</table><STATUS>", 16) == 0);
    CHECK_EQ_INT(FW_WF_EXPORT_ROW_COUNT, lc.calls); /* the on/off buttons are never asked for */
    CHECK_EQ_INT(SETTING_COUNT - 3, FW_WF_EXPORT_ROW_COUNT);
}

static void test_values_and_escaping(void)
{
    struct settings_default_params p = {.unit = SETTINGS_UNIT_RADIO, .program_mode = 1, .hw_rev = 7};
    settings_set_defaults(&g_settings, &p);
    settings_set_string(&g_settings, SETTING_UNIT_ID, "A<b>&'\"");
    settings_set_string(&g_settings, SETTING_WEBPWD1, "secret");
    settings_set_string(&g_settings, SETTING_WEBPWD2, "");
    uint8_t ip[4] = {10, 1, 2, 3};
    settings_set_ipv4(&g_settings, SETTING_IP, ip);
    uint8_t zero[4] = {0, 0, 0, 0};
    settings_set_ipv4(&g_settings, SETTING_GATEWAY, zero);
    static char body[16384];
    struct settings_export_html env = {.settings = &g_settings, .info_html = "", .status_html = ""};
    CHECK(settings_export_html_body(body, sizeof body, &env) > 0);
    CHECK(strstr(body, "<tr><td>unitID</td><td>A&#60;b&#62;&#38;&#39;&#34;</td></tr>\n") != NULL);
    CHECK(strstr(body, "<tr><td>IP</td><td>10.1.2.3</td></tr>\n") != NULL);
    CHECK(strstr(body, "<tr><td>Gateway</td><td></td></tr>\n") != NULL);   /* 0.0.0.0 is an empty cell */
    CHECK(strstr(body, "<tr><td>webpwd1</td><td>********</td></tr>\n") != NULL);
    CHECK(strstr(body, "<tr><td>webpwd2</td><td></td></tr>\n") != NULL);
    CHECK(strstr(body, "secret") == NULL);
    env.include_passwords = true;
    CHECK(settings_export_html_body(body, sizeof body, &env) > 0);
    CHECK(strstr(body, "<tr><td>webpwd1</td><td>secret</td></tr>\n") != NULL);
    /* action rows never appear */
    CHECK(strstr(body, "out0OnOff") == NULL);
    /* too small: nothing is returned */
    CHECK_EQ_INT(0, settings_export_html_body(body, 100, &env));
}

static void test_fixed_texts(void)
{
    CHECK_EQ_STR("<h3>Settings</h3><table>", FW_WF_HTML_SETTINGS_OPEN);
    CHECK_EQ_STR("</table>", FW_WF_TABLE_CLOSE);
    CHECK_EQ_STR("<tr><td>", FW_WF_ROW_OPEN);
    CHECK_EQ_STR("</td><td>", FW_WF_ROW_MID);
    CHECK_EQ_STR("</td></tr>\n", FW_WF_ROW_CLOSE);
}

int main(void)
{
    RUN(test_bin_head_matches_reference);
    RUN(test_html_head);
    RUN(test_rows_follow_firmware_table);
    RUN(test_values_and_escaping);
    RUN(test_fixed_texts);
    return test_report("settings_export");
}
