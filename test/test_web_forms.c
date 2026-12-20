/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web/web_forms.h"
#include "fw_webmisc_vectors.h"
#include "test.h"

static struct settings g_settings;

static struct web_form_env make_env(enum http_auth_level auth)
{
    struct web_form_env e = {0};
    e.settings = &g_settings;
    e.is_panel = false;
    e.hw_rev = 4;
    e.auth = auth;
    e.enforce_visibility = false;
    return e;
}

static enum settings_id id_of(const char *key)
{
    enum settings_id id = SETTING_COUNT;
    CHECK(settings_find(key, SETTING_AUDIENCE_RADIO, &id));
    return id;
}

static void test_decode_pair(void)
{
    char n[32], v[64];
    CHECK_EQ_INT(WEB_FORM_OK, web_form_decode_pair("unitID=My+Radio%21", 18, n, sizeof n, v, sizeof v));
    CHECK_EQ_STR("unitID", n);
    CHECK_EQ_STR("My Radio!", v);
    /* a further literal '=' moves the value start; %3D does not */
    CHECK_EQ_INT(WEB_FORM_OK, web_form_decode_pair("k=a=b", 5, n, sizeof n, v, sizeof v));
    CHECK_EQ_STR("k", n);
    CHECK_EQ_STR("b", v);
    CHECK_EQ_INT(WEB_FORM_OK, web_form_decode_pair("k=a%3Db", 7, n, sizeof n, v, sizeof v));
    CHECK_EQ_STR("a=b", v);
    CHECK_EQ_INT(WEB_FORM_OK, web_form_decode_pair("k=", 2, n, sizeof n, v, sizeof v));
    CHECK_EQ_STR("", v);
    CHECK_EQ_INT(WEB_FORM_ERR_NO_VALUE, web_form_decode_pair("novalue", 7, n, sizeof n, v, sizeof v));
    CHECK_EQ_INT(WEB_FORM_ERR_EMPTY, web_form_decode_pair("", 0, n, sizeof n, v, sizeof v));
    CHECK_EQ_INT(WEB_FORM_ERR_EMPTY, web_form_decode_pair("&a=b", 4, n, sizeof n, v, sizeof v));
    CHECK_EQ_INT(WEB_FORM_ERR_ESCAPE, web_form_decode_pair("k=%4", 4, n, sizeof n, v, sizeof v));
    CHECK_EQ_INT(WEB_FORM_ERR_ESCAPE, web_form_decode_pair("k=%zz", 5, n, sizeof n, v, sizeof v));
    CHECK_EQ_INT(WEB_FORM_ERR_ESCAPE, web_form_decode_pair("k=%00", 5, n, sizeof n, v, sizeof v));
    CHECK_EQ_INT(WEB_FORM_ERR_TOO_LONG, web_form_decode_pair("k=0123456789", 12, n, sizeof n, v, 5));
}

static void test_apply_kinds(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    struct web_form_env e = make_env(HTTP_AUTH_PRIMARY);
    enum settings_status st = SETTINGS_OK;

    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "unitID", "Hello", &st));
    CHECK_EQ_STR("Hello", settings_get_string(&g_settings, id_of("unitID")));
    CHECK_EQ_INT(WEB_FORM_UNCHANGED, web_form_apply_field(&e, "unitID", "Hello", &st));

    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "IP", "192.168.1.20", &st));
    uint8_t ip[4];
    settings_get_ipv4(&g_settings, id_of("IP"), ip);
    CHECK_EQ_INT(192, ip[0]);
    CHECK_EQ_INT(20, ip[3]);
    CHECK_EQ_INT(WEB_FORM_REJECTED, web_form_apply_field(&e, "IP", "300.1.1.1", &st));
    CHECK_EQ_INT(SETTINGS_ERR_FORMAT, st);
    settings_get_ipv4(&g_settings, id_of("IP"), ip);
    CHECK_EQ_INT(192, ip[0]); /* untouched on error */
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "IP", "", &st)); /* empty means 0.0.0.0 */
    settings_get_ipv4(&g_settings, id_of("IP"), ip);
    CHECK_EQ_INT(0, ip[0]);

    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "HTTPPort", "8080", &st));
    CHECK_EQ_INT(8080, settings_get_number(&g_settings, id_of("HTTPPort")));
    CHECK_EQ_INT(WEB_FORM_REJECTED, web_form_apply_field(&e, "HTTPPort", "70000", &st));
    CHECK_EQ_INT(SETTINGS_ERR_RANGE, st);
    CHECK_EQ_INT(WEB_FORM_REJECTED, web_form_apply_field(&e, "HTTPPort", "abc", &st));
    CHECK_EQ_INT(8080, settings_get_number(&g_settings, id_of("HTTPPort")));

    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "uart0Terminator", "0D", &st));
    CHECK_EQ_INT(0x0d, settings_get_number(&g_settings, id_of("uart0Terminator")));
    CHECK_EQ_INT(WEB_FORM_REJECTED, web_form_apply_field(&e, "uart0Terminator", "XY", &st));

    CHECK_EQ_INT(WEB_FORM_REJECTED, web_form_apply_field(&e, "unitID", "0123456789012345678901234567890123456789", &st));
    CHECK_EQ_INT(SETTINGS_ERR_LENGTH, st);

    CHECK_EQ_INT(WEB_FORM_UNKNOWN_KEY, web_form_apply_field(&e, "nosuchkey", "1", &st));
    CHECK_EQ_INT(WEB_FORM_UNKNOWN_KEY, web_form_apply_field(&e, "refurlen", "/x", &st));

    /* A rejected value leaves the whole image as it was (the field is set in place, after validation). */
    static struct settings before;
    before = g_settings;
    CHECK_EQ_INT(WEB_FORM_REJECTED, web_form_apply_field(&e, "unitID", "0123456789012345678901234567890123456789", &st));
    CHECK_EQ_INT(WEB_FORM_REJECTED, web_form_apply_field(&e, "IP", "1.2.3", &st));
    CHECK_EQ_INT(WEB_FORM_REJECTED, web_form_apply_field(&e, "HTTPPort", "70000", &st));
    CHECK_EQ_INT(WEB_FORM_REJECTED, web_form_apply_field(&e, "uart0Terminator", "XY", &st));
    CHECK(memcmp(before.raw, g_settings.raw, sizeof before.raw) == 0);
    /* Unchanged is decided on the field's bytes: a longer string over a shorter one with the same start is a change. */
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "unitID", "Hel", &st));
    CHECK_EQ_INT(WEB_FORM_UNCHANGED, web_form_apply_field(&e, "unitID", "Hel", &st));
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "unitID", "Hello", &st));
}

/* Saving page 4 must preserve all 32 characters already stored by the serial editor. */
static void test_ddns_account_lengths(void)
{
    static const char value[] = "0123456789abcdefghijklmnopqrstuv";
    static const char too_long[] = "0123456789abcdefghijklmnopqrstuvw";
    static const struct { const char *key; enum settings_id id; } fields[] = {
        {"hostNameOwn", SETTING_HOST_NAME_OWN}, {"username", SETTING_USERNAME}, {"passwd", SETTING_PASSWD},
    };
    struct web_form_env e = make_env(HTTP_AUTH_PRIMARY);
    enum settings_status st = SETTINGS_OK;
    memset(&g_settings, 0, sizeof g_settings);
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; ++i) {
        CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, fields[i].key, value, &st));
        CHECK_EQ_STR(value, settings_get_string(&g_settings, fields[i].id));
        CHECK_EQ_INT(WEB_FORM_UNCHANGED, web_form_apply_field(&e, fields[i].key, value, &st));
        CHECK_EQ_INT(WEB_FORM_REJECTED, web_form_apply_field(&e, fields[i].key, too_long, &st));
        CHECK_EQ_INT(SETTINGS_ERR_LENGTH, st);
        CHECK_EQ_STR(value, settings_get_string(&g_settings, fields[i].id));
    }
}

/* OpenRRC addition: the DDNS server names from settings page 4. */
static void test_ddns_server_fields(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    struct web_form_env e = make_env(HTTP_AUTH_PRIMARY);
    enum settings_status st = SETTINGS_OK;
    char name[SETTINGS_DDNS_NAME_MAX + 1];

    /* provider 0: choosing it fills in the dyndns.org servers, typed names are ignored */
    CHECK_EQ_INT(WEB_FORM_UNCHANGED, web_form_apply_field(&e, "hostSelect", "0", &st));
    settings_get_ddns_name(&g_settings, SETTINGS_DDNS_SERVER, name);
    CHECK_EQ_STR("members.dyndns.org", name);
    CHECK_EQ_INT(WEB_FORM_IGNORED, web_form_apply_field(&e, "ddnsServer", "update.example.net", &st));
    settings_get_ddns_name(&g_settings, SETTINGS_DDNS_SERVER, name);
    CHECK_EQ_STR("members.dyndns.org", name);

    /* Custom: the names are stored, checked, and kept when the provider stays Custom */
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "hostSelect", "1", &st));
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "ddnsServer", "update.example.net", &st));
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "ddnsCheck", "ip.example.net", &st));
    CHECK_EQ_INT(WEB_FORM_UNCHANGED, web_form_apply_field(&e, "ddnsCheck", "ip.example.net", &st));
    CHECK_EQ_INT(WEB_FORM_REJECTED, web_form_apply_field(&e, "ddnsCheck", "bad name", &st));
    CHECK_EQ_INT(SETTINGS_ERR_FORMAT, st);
    CHECK_EQ_INT(WEB_FORM_UNCHANGED, web_form_apply_field(&e, "hostSelect", "1", &st));
    settings_get_ddns_name(&g_settings, SETTINGS_DDNS_SERVER, name);
    CHECK_EQ_STR("update.example.net", name);
    settings_get_ddns_name(&g_settings, SETTINGS_DDNS_CHECK, name);
    CHECK_EQ_STR("ip.example.net", name);

    /* a control unit has no DDNS */
    e.is_panel = true;
    CHECK_EQ_INT(WEB_FORM_UNKNOWN_KEY, web_form_apply_field(&e, "ddnsServer", "x.example", &st));
}

static void test_port_placeholder_ignored(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    struct web_form_env e = make_env(HTTP_AUTH_PRIMARY);
    settings_set_number(&g_settings, id_of("SIPPort"), 13000);
    CHECK_EQ_INT(WEB_FORM_IGNORED, web_form_apply_field(&e, "SIPPort", "12999", NULL));
    CHECK_EQ_INT(WEB_FORM_IGNORED, web_form_apply_field(&e, "CMDPort", "12999", NULL));
    CHECK_EQ_INT(WEB_FORM_IGNORED, web_form_apply_field(&e, "AudioPort", "12999", NULL));
    CHECK_EQ_INT(13000, settings_get_number(&g_settings, id_of("SIPPort")));
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "HTTPPort", "12999", NULL)); /* only the three ports */
}

static void test_action_toggles(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    struct web_form_env e = make_env(HTTP_AUTH_PRIMARY);
    const enum settings_id out0 = id_of("out0OnOff");
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "out0OnOff", "anything", NULL));
    CHECK_EQ_INT(1, settings_get_number(&g_settings, out0));
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "out0OnOff", "", NULL));
    CHECK_EQ_INT(0, settings_get_number(&g_settings, out0));
    settings_set_number(&g_settings, out0, 5); /* firmware: values >= 2 go to 0 */
    web_form_apply_field(&e, "out0OnOff", "1", NULL);
    CHECK_EQ_INT(0, settings_get_number(&g_settings, out0));
}

static void test_account_fields_follow_login_level(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    struct web_form_env e = make_env(HTTP_AUTH_OPEN);
    /* no accounts configured: anyone may set them */
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "webusr1", "admin", NULL));
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "webpwd1", "secret", NULL));
    /* now both are set: a lower login cannot change them, a primary login can */
    e.auth = HTTP_AUTH_SECONDARY;
    CHECK_EQ_INT(WEB_FORM_DENIED, web_form_apply_field(&e, "webpwd1", "pwned", NULL));
    CHECK_EQ_INT(WEB_FORM_DENIED, web_form_apply_field(&e, "webusr1", "root", NULL));
    CHECK_EQ_STR("secret", settings_get_string(&g_settings, id_of("webpwd1")));
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "webusr2", "guest", NULL));
    e.auth = HTTP_AUTH_PRIMARY;
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "webpwd1", "newsecret", NULL));
    /* a configured user with an empty password keeps the page editable (firmware rule) */
    web_form_apply_field(&e, "webpwd1", "", NULL);
    e.auth = HTTP_AUTH_NONE;
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "webpwd1", "x", NULL));
}

static void test_visibility_gate(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    struct web_form_env e = make_env(HTTP_AUTH_PRIMARY);
    e.enforce_visibility = true;
    e.is_panel = false;
    CHECK_EQ_INT(WEB_FORM_UNKNOWN_KEY, web_form_apply_field(&e, "sipContact", "host", NULL)); /* panel-only */
    e.is_panel = true;
    CHECK_EQ_INT(WEB_FORM_CHANGED, web_form_apply_field(&e, "sipContact", "host", NULL));
}

static int post_feed(struct web_settings_post *p, const struct web_form_env *env, const char *body)
{
    int state = web_settings_post_line(p, WEB_POST_START, "");
    state = web_settings_post_line(p, state, "Content-Type: application/x-www-form-urlencoded");
    char cl[40];
    snprintf(cl, sizeof cl, "Content-Length: %u", (unsigned)strlen(body));
    state = web_settings_post_line(p, state, cl);
    state = web_settings_post_line(p, state, "");
    for (const char *c = body; *c; ++c)
        state = web_settings_post_byte(p, env, (uint8_t)*c);
    return state;
}

static void test_settings_post_flow(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    struct web_form_env e = make_env(HTTP_AUTH_PRIMARY);
    struct web_settings_post p;
    web_settings_post_init(&p);
    int state = post_feed(&p, &e,
                          "unitID=Shack&IP=10.0.0.5&SIPPort=12999&bogus=1&Netmask=bad&noequals&refurlen=%2Fsettings.htm%3Fp1&BXYZ1=Submit");
    CHECK_EQ_INT(WEB_POST_START, state);
    CHECK(p.finished);
    CHECK_EQ_INT(2, p.summary.changed);
    CHECK_EQ_INT(1, p.summary.ignored);
    CHECK_EQ_INT(2, p.summary.unknown); /* bogus and the submit button */
    CHECK_EQ_INT(1, p.summary.rejected);
    CHECK_EQ_INT(1, p.summary.malformed);
    CHECK(p.dirty);
    CHECK_EQ_STR("/settings.htm?p1", web_settings_post_redirect(&p));
    CHECK_EQ_STR("Shack", settings_get_string(&g_settings, id_of("unitID")));
}

static char g_log[512];

static void capture_log(void *ctx, uint8_t tag, const char *line)
{
    (void)tag;
    (void)ctx;
    size_t n = strlen(g_log);
    snprintf(g_log + n, sizeof g_log - n, "%s", line);
}

/* A lookup miss and the end of the body are logged; a field the page hides for this unit (Deviation A)
 * is not a lookup miss and stays silent. OpenRRC wording, not v2.95. */
static void test_settings_post_logs_like_firmware(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    g_log[0] = '\0';
    struct web_form_env e = make_env(HTTP_AUTH_PRIMARY);
    e.log = capture_log;
    e.enforce_visibility = true;
    struct web_settings_post p;
    web_settings_post_init(&p);
    post_feed(&p, &e, "unitID=Shack&sipContact=host&bogus=1&refurlen=%2Fx&BXYZ1=Submit");
    CHECK_EQ_STR("web: unknown form field 'bogus'\nweb: unknown form field 'BXYZ1'\nweb: settings form received\n", g_log);
}

static void test_post_without_urlencoded_header_stays_in_headers(void)
{
    struct web_settings_post p;
    web_settings_post_init(&p);
    int state = web_settings_post_line(&p, WEB_POST_START, "");
    state = web_settings_post_line(&p, state, "Content-Length: 10");
    CHECK_EQ_INT(WEB_POST_HEADERS, state);
    state = web_settings_post_line(&p, state, "Content-Type: text/plain");
    CHECK_EQ_INT(WEB_POST_HEADERS, state);
}

static void test_redirect_is_sanitised(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    struct web_form_env e = make_env(HTTP_AUTH_PRIMARY);
    struct web_settings_post p;
    web_settings_post_init(&p);
    post_feed(&p, &e, "refurlen=http%3A%2F%2Fevil.example%2F");
    CHECK_EQ_STR("", web_settings_post_redirect(&p));
    web_settings_post_init(&p);
    post_feed(&p, &e, "refurlen=%2F%2Fevil.example");
    CHECK_EQ_STR("", web_settings_post_redirect(&p));
    web_settings_post_init(&p);
    char big[200] = "refurlen=%2F";
    memset(big + 12, 'a', 150);
    big[162] = '\0';
    post_feed(&p, &e, big);
    CHECK_EQ_INT(WEB_FORM_REFURL_MAX - 1, (int)strlen(web_settings_post_redirect(&p)));
}

static void test_oversized_field_is_malformed(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    struct web_form_env e = make_env(HTTP_AUTH_PRIMARY);
    static char body[WEB_FORM_FIELD_MAX + 300];
    strcpy(body, "unitID=");
    memset(body + 7, 'a', sizeof(body) - 8);
    body[sizeof(body) - 1] = '\0';
    struct web_settings_post p;
    web_settings_post_init(&p);
    post_feed(&p, &e, body);
    CHECK_EQ_INT(1, p.summary.malformed);
    CHECK_EQ_STR("", settings_get_string(&g_settings, id_of("unitID")));
}

static void test_builders(void)
{
    char out[512];
    const size_t n = web_form_build_redirect(out, sizeof out, "/x.htm");
    CHECK(n > 0);
    CHECK(strstr(out, "content=\"0; url=/x.htm\"") != NULL);
    CHECK(strncmp(out, "HTTP/1.0 200 OK\nContent-Type: text/html\nExpires: -1\n", 50) == 0);
    CHECK_EQ_INT(0, (int)web_form_build_redirect(out, 20, "/x.htm"));
    CHECK(web_form_build_apply_prompt(out, sizeof out) > 0);
    CHECK(strstr(out, "action=\"apply.htm\"") != NULL);
}

struct fake_profiles {
    unsigned switches;
    uint8_t last_switch;
    char names[5][32];
    bool switch_ok;
};
static bool fp_switch(void *ctx, uint8_t profile)
{
    struct fake_profiles *f = ctx;
    f->switches++;
    f->last_switch = profile;
    return f->switch_ok;
}
static void fp_name(void *ctx, uint8_t index, const char *name)
{
    struct fake_profiles *f = ctx;
    snprintf(f->names[index], sizeof f->names[index], "%s", name);
}

static void test_profiles_post(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    struct fake_profiles f = {0};
    f.switch_ok = true;
    struct web_profile_ops ops = {&f, fp_switch, fp_name};
    struct web_profiles_result r = {0};
    web_profiles_apply_field(&ops, &g_settings, "name0", "Contest", &r);
    web_profiles_apply_field(&ops, &g_settings, "name4", "Last", &r);
    web_profiles_apply_field(&ops, &g_settings, "name5", "Too many", &r);
    web_profiles_apply_field(&ops, &g_settings, "name1", "01234567890123456789012345", &r); /* 26 chars */
    web_profiles_apply_field(&ops, &g_settings, "name2", "0123456789012345678901234", &r);  /* 25 chars */
    CHECK_EQ_STR("Contest", f.names[0]);
    CHECK_EQ_STR("Last", f.names[4]);
    CHECK_EQ_STR("", f.names[1]);
    CHECK_EQ_STR("0123456789012345678901234", f.names[2]);
    CHECK_EQ_INT(3, r.names_set);
    CHECK_EQ_INT(2, r.rejected);
    web_profiles_apply_field(&ops, &g_settings, "useCWpot", "1", &r);
    CHECK(r.use_cw_pot);
    CHECK_EQ_INT(1, g_settings.raw[settings_off_common_flag2]);
    web_profiles_apply_field(&ops, &g_settings, "newProfile", "3", &r);
    CHECK(r.profile_changed);
    CHECK_EQ_INT(3, f.last_switch);
    web_profiles_apply_field(&ops, &g_settings, "newProfile", "9", &r);
    CHECK_EQ_INT(1, f.switches);
    CHECK_EQ_INT(3, r.rejected);
}

/* The handler reads its numbers with the C library's atoi: white space and a sign are accepted. */
static void test_profiles_numbers_read_like_atoi(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    struct fake_profiles f = {0};
    f.switch_ok = true;
    struct web_profile_ops ops = {&f, fp_switch, fp_name};
    struct web_profiles_result r = {0};
    web_profiles_apply_field(&ops, &g_settings, "name 2", "a", &r);
    web_profiles_apply_field(&ops, &g_settings, "name+1", "b", &r);
    web_profiles_apply_field(&ops, &g_settings, "name-0", "c", &r);
    web_profiles_apply_field(&ops, &g_settings, "name-1", "d", &r);    /* 255: out of range */
    web_profiles_apply_field(&ops, &g_settings, "name260", "e", &r);   /* 260 & 0xff = 4 */
    CHECK_EQ_STR("c", f.names[0]);
    CHECK_EQ_STR("b", f.names[1]);
    CHECK_EQ_STR("a", f.names[2]);
    CHECK_EQ_STR("e", f.names[4]);
    CHECK_EQ_INT(4, r.names_set);
    CHECK_EQ_INT(1, r.rejected);
    web_profiles_apply_field(&ops, &g_settings, "newProfile", " +2", &r);
    CHECK_EQ_INT(2, f.last_switch);
    web_profiles_apply_field(&ops, &g_settings, "newProfile", "259", &r);   /* 259 & 0xff = 3 */
    CHECK_EQ_INT(3, f.last_switch);
    web_profiles_apply_field(&ops, &g_settings, "useCWpot", "-1", &r);
    CHECK_EQ_INT(0xff, g_settings.raw[settings_off_common_flag2]);
    web_profiles_apply_field(&ops, &g_settings, "useCWpot", "\t7x", &r);
    CHECK_EQ_INT(7, g_settings.raw[settings_off_common_flag2]);
}

static void test_profile_switch_result_of_the_last_field_counts(void)
{
    memset(&g_settings, 0, sizeof g_settings);
    struct fake_profiles f = {0};
    struct web_profile_ops ops = {&f, fp_switch, fp_name};
    struct web_profiles_result r = {0};
    f.switch_ok = true;
    web_profiles_apply_field(&ops, &g_settings, "newProfile", "2", &r);
    CHECK(r.profile_changed);
    f.switch_ok = false;
    web_profiles_apply_field(&ops, &g_settings, "newProfile", "1", &r);
    CHECK(!r.profile_changed);
    CHECK_EQ_INT(1, r.rejected);
}

static void test_strings_match_reference(void)
{
    CHECK_EQ_STR(FW_WEB_FIELD_REFURL, "refurlen");
    CHECK_EQ_STR(FW_WEB_FIELD_NEW_PROFILE, "newProfile");
    CHECK_EQ_STR(FW_WEB_FIELD_USE_CW_POT, "useCWpot");
    CHECK_EQ_STR(FW_WEB_QUERY_RADIO, "type=radio");
    CHECK_EQ_STR(FW_WEB_QUERY_CONTROL, "type=control");
    CHECK_EQ_STR(FW_WEB_CT_URLENCODED, "application/x-www-form-urlencoded");
    CHECK_EQ_STR(FW_WEB_HDR_CONTENT_LENGTH, "Content-Length:");
}

int main(void)
{
    RUN(test_strings_match_reference);
    RUN(test_decode_pair);
    RUN(test_apply_kinds);
    RUN(test_port_placeholder_ignored);
    RUN(test_ddns_account_lengths);
    RUN(test_ddns_server_fields);
    RUN(test_action_toggles);
    RUN(test_account_fields_follow_login_level);
    RUN(test_visibility_gate);
    RUN(test_settings_post_flow);
    RUN(test_settings_post_logs_like_firmware);
    RUN(test_post_without_urlencoded_header_stays_in_headers);
    RUN(test_redirect_is_sanitised);
    RUN(test_oversized_field_is_malformed);
    RUN(test_builders);
    RUN(test_profiles_post);
    RUN(test_profiles_numbers_read_like_atoi);
    RUN(test_profile_switch_result_of_the_last_field_counts);
    return test_report("web_forms");
}
