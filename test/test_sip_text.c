/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/sip/sip_text.h"
#include "test.h"

static void span_str(const struct sip_span *s, char *out, size_t size)
{
    sip_span_copy(out, size - 1, s->start, (size_t)(s->end - s->start));
}

static void split_header_line(void)
{
    const char *line = "Via: SIP/2.0/UDP  10.0.0.1:13000;branch=z9hG4bK-1\n";
    struct sip_span t[10];
    char buf[64];
    size_t n = sip_split(line, strchr(line, '\n'), " ,\t\r\n", t, 10);
    CHECK_EQ_INT(3, n);
    span_str(&t[0], buf, sizeof buf);
    CHECK_EQ_STR("Via:", buf);
    span_str(&t[2], buf, sizeof buf);
    CHECK_EQ_STR("10.0.0.1:13000;branch=z9hG4bK-1", buf);
}

static void split_respects_max_tokens(void)
{
    const char *line = "a b c d e";
    struct sip_span t[2];
    CHECK_EQ_INT(2, sip_split(line, line + strlen(line), " ", t, 2));
}

static void split_quoted_values(void)
{
    struct sip_span t[2];
    char buf[64];
    const char *quoted = "realm=\"abc\"";
    CHECK_EQ_INT(2, sip_split(quoted, quoted + strlen(quoted), "=\"", t, 2));
    span_str(&t[0], buf, sizeof buf);
    CHECK_EQ_STR("realm", buf);
    span_str(&t[1], buf, sizeof buf);
    CHECK_EQ_STR("abc", buf);

    const char *empty = "nonce=\"\"";
    CHECK_EQ_INT(2, sip_split(empty, empty + strlen(empty), "=\"", t, 2));
    CHECK(t[1].start == t[1].end);

    const char *bare = "algorithm=MD5";
    CHECK_EQ_INT(2, sip_split(bare, bare + strlen(bare), "=\"", t, 2));
    span_str(&t[1], buf, sizeof buf);
    CHECK_EQ_STR("MD5", buf);
}

static void host_port_with_branch(void)
{
    struct sip_uri u = {0};
    const char *v = "10.0.0.1:13000;rport;branch=z9hG4bK-0000002a ";
    sip_scan_host_port(&u, v, v + strlen(v), NULL);
    CHECK_EQ_STR("10.0.0.1", u.host);
    CHECK_EQ_INT(13000, u.port);
    CHECK_EQ_STR("branch=z9hG4bK-0000002a", u.param);
}

static void host_port_finds_tag_anywhere_after_semicolon(void)
{
    struct sip_uri u = {0};
    const char *v = "host;xtag=7;foo";
    sip_scan_host_port(&u, v, v + strlen(v), NULL);
    CHECK_EQ_STR("host", u.host);
    CHECK_EQ_INT(0, u.port);
    CHECK_EQ_STR("tag=7", u.param);
}

static void host_is_capped(void)
{
    struct sip_uri u = {0};
    const char *v = "a-very-long-host-name-that-exceeds-32-characters.example";
    sip_scan_host_port(&u, v, NULL, NULL);
    CHECK_EQ_INT(SIP_HOST_MAX, strlen(u.host));
}

static bool fake_dns(void *ctx, const char *name, uint8_t ip[4])
{
    (void)ctx;
    if (strcmp(name, "radio.example") != 0) {
        return false;
    }
    ip[0] = 192, ip[1] = 0, ip[2] = 2, ip[3] = 7;
    return true;
}

static void host_names_are_resolved(void)
{
    struct sip_resolver r = {fake_dns, NULL};
    struct sip_uri u = {0};
    sip_scan_host_port(&u, "radio.example:5060", NULL, &r);
    CHECK_EQ_STR("192.0.2.7", u.host);
    CHECK_EQ_INT(5060, u.port);
    sip_scan_host_port(&u, "other.example", NULL, &r);
    CHECK_EQ_STR("other.example", u.host);
    sip_scan_host_port(&u, "10.1.2.3", NULL, &r);
    CHECK_EQ_STR("10.1.2.3", u.host);
}

static void user_host_variants(void)
{
    struct sip_uri u;
    sip_scan_user_host(&u, "1258@10.0.0.2:13000>", NULL, NULL);
    CHECK_EQ_STR("1258", u.user);
    CHECK_EQ_STR("10.0.0.2", u.host);
    CHECK_EQ_INT(13000, u.port);

    sip_scan_user_host(&u, "10.0.0.2:13000", NULL, NULL);
    CHECK_EQ_STR("", u.user);
    CHECK_EQ_STR("10.0.0.2", u.host);

    sip_scan_user_host(&u, "@10.0.0.2>", NULL, NULL);
    CHECK_EQ_STR("", u.user);
    CHECK_EQ_STR("10.0.0.2", u.host);
}

static void name_addr_with_display_and_tag(void)
{
    struct sip_name_addr na;
    const char *line = "From: \"1258\"<sip:ctrl@10.0.0.1>;tag=0000002a\n";
    sip_scan_name_addr(&na, line, strchr(line, '\n'), NULL);
    CHECK_EQ_STR("\"1258\"", na.display);
    CHECK_EQ_STR("ctrl", na.uri.user);
    CHECK_EQ_STR("10.0.0.1", na.uri.host);
    CHECK_EQ_STR("tag=0000002a", na.uri.param);

    const char *spaced = "To: \"Remote Rig\" <sip:radio@10.0.0.2>\n";
    sip_scan_name_addr(&na, spaced, strchr(spaced, '\n'), NULL);
    CHECK_EQ_STR("\"Remote", na.display);   /* display stops at a space */
    CHECK_EQ_STR("radio", na.uri.user);
}

static void name_addr_bare_and_bracketed(void)
{
    struct sip_name_addr na;
    const char *bare = "Contact: sip:10.0.0.3:13000\n";
    sip_scan_name_addr(&na, bare, strchr(bare, '\n'), NULL);
    CHECK_EQ_STR("", na.display);
    CHECK_EQ_STR("10.0.0.3", na.uri.host);
    CHECK_EQ_INT(13000, na.uri.port);

    const char *br = "Contact:   <sip:u@h>\n";
    sip_scan_name_addr(&na, br, strchr(br, '\n'), NULL);
    CHECK_EQ_STR("u", na.uri.user);
    CHECK_EQ_STR("h", na.uri.host);

    const char *other = "To: <tel:123>\n";
    sip_scan_name_addr(&na, other, strchr(other, '\n'), NULL);
    CHECK_EQ_STR("", na.uri.host);
}

int main(void)
{
    RUN(split_header_line);
    RUN(split_respects_max_tokens);
    RUN(split_quoted_values);
    RUN(host_port_with_branch);
    RUN(host_port_finds_tag_anywhere_after_semicolon);
    RUN(host_is_capped);
    RUN(host_names_are_resolved);
    RUN(user_host_variants);
    RUN(name_addr_with_display_and_tag);
    RUN(name_addr_bare_and_bracketed);
    return test_report("sip_text");
}
