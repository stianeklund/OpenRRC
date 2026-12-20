/* SPDX-License-Identifier: GPL-3.0-or-later */
/* DNS status check. */
#include "net/dns_status.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test.h"

static bool h_server(void *c, uint8_t ip[4])
{
    (void)c;
    ip[0] = 10;
    ip[1] = 0;
    ip[2] = 0;
    ip[3] = 1;
    return true;
}
static bool h_open(void *c)
{
    (void)c;
    return true;
}
static void h_close(void *c)
{
    (void)c;
}
static uint8_t last_sent[DNS_QUERY_MAX];
static void h_send(void *c, const uint8_t ip[4], uint16_t port, const uint8_t *d, size_t n)
{
    (void)c;
    (void)ip;
    (void)port;
    memcpy(last_sent, d, n);
}

static const struct dns_hal HAL = {h_server, h_open, h_close, h_send, NULL, NULL, NULL};

static void test_name_selection(void)
{
    CHECK_EQ_STR("example.com", dns_status_name(NULL));
    CHECK_EQ_STR("example.com", dns_status_name(""));
    CHECK_EQ_STR("example.com", dns_status_name("10.0.0.5"));
    CHECK_EQ_STR("radio.example.org", dns_status_name("radio.example.org"));
}

static void test_cycle(void)
{
    struct dns_client dns;
    struct dns_status st;
    dns_client_init(&dns, &HAL, NULL);
    dns_status_init(&st);
    char text[80];

    dns_status_text(&st, true, "radio.example.org", text, sizeof text);
    CHECK_EQ_STR("Not checked yet", text);

    dns_status_poll(&st, &dns, true, "radio.example.org"); /* submit */
    CHECK(!dns_client_idle(&dns));
    CHECK(st.collect_next);
    dns_status_poll(&st, &dns, true, "radio.example.org"); /* collect while queued */
    CHECK_EQ_INT(DNS_STATUS_QUERYING, st.code);
    CHECK(!st.collect_next); /* drops back to submit */
    dns_status_text(&st, true, "radio.example.org", text, sizeof text);
    CHECK_EQ_STR("Lookup in progress", text);

    dns_client_tick(&dns);
    uint8_t r[64];
    size_t n = 0;
    static const uint8_t head[] = {0, 0, 0x81, 0x80, 0, 1, 0, 1, 0, 0, 0, 0};
    memcpy(r, head, sizeof head);
    n = sizeof head;
    static const char name[] = "radio.example.org";
    const char *p = name;
    while (*p) {
        const char *dot = strchr(p, '.');
        size_t l = dot ? (size_t)(dot - p) : strlen(p);
        r[n++] = (uint8_t)l;
        memcpy(&r[n], p, l);
        n += l;
        p += l;
        if (*p == '.')
            ++p;
    }
    static const uint8_t tail[] = {0, 0, 1, 0, 1, 0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 198, 51, 100, 7};
    memcpy(&r[n], tail, sizeof tail);
    n += sizeof tail;
    const uint8_t srv[4] = {10, 0, 0, 1};
    dns_client_on_datagram(&dns, srv, 53, r, n);

    dns_status_poll(&st, &dns, true, "radio.example.org"); /* submit again: restarts the lookup */
    CHECK(!dns_client_idle(&dns));
    dns_client_tick(&dns);
    r[1] = 0;
    dns_client_on_datagram(&dns, srv, 53, r, n);
    dns_status_poll(&st, &dns, true, "radio.example.org"); /* collect */
    CHECK_EQ_INT(DNS_STATUS_OK, st.code);
    dns_status_text(&st, true, "radio.example.org", text, sizeof text);
    CHECK_EQ_STR("OK: radio.example.org is 198.51.100.7", text);
}

static void test_failure_and_no_server(void)
{
    struct dns_client dns;
    struct dns_status st;
    dns_client_init(&dns, &HAL, NULL);
    dns_status_init(&st);
    char text[80];
    st.code = DNS_STATUS_FAILED;
    dns_status_text(&st, true, "", text, sizeof text);
    CHECK_EQ_STR("Cannot resolve example.com", text);
    size_t full = dns_status_text(&st, true, "", text, 10);
    CHECK_EQ_INT(strlen("Cannot resolve example.com"), full);
    CHECK_EQ_INT(9, strlen(text));

    dns_status_poll(&st, &dns, false, "x.example");
    CHECK_EQ_INT(DNS_STATUS_NO_SERVER, st.code);
    CHECK(!st.collect_next);
    CHECK(dns_client_idle(&dns));
    st.code = DNS_STATUS_OK;
    dns_status_text(&st, false, "x.example", text, sizeof text);
    CHECK_EQ_STR("No DNS server set", text);
}

int main(void)
{
    /* OpenRRC wording, not v2.95: each status text is pinned below. */
    RUN(test_name_selection);
    RUN(test_cycle);
    RUN(test_failure_and_no_server);
    return test_report("dns_status");
}
