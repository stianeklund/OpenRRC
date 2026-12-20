/* SPDX-License-Identifier: GPL-3.0-or-later */
/* DNS resolver. */
#include "net/dns_client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test.h"

/* Fake network. */
static struct {
    uint8_t server[4];
    bool has_server;
    bool open_ok;
    bool socket;
    unsigned opens, closes, sends;
    uint8_t last[DNS_QUERY_MAX];
    size_t last_len;
    uint8_t last_ip[4];
    uint16_t last_port;
    uint8_t salt;
    bool up;
    char log[2048];
} net;

static bool h_server(void *c, uint8_t ip[4])
{
    (void)c;
    memcpy(ip, net.server, 4);
    return net.has_server;
}
static bool h_open(void *c)
{
    (void)c;
    if (!net.open_ok)
        return false;
    net.socket = true;
    ++net.opens;
    return true;
}
static void h_close(void *c)
{
    (void)c;
    net.socket = false;
    ++net.closes;
}
static void h_send(void *c, const uint8_t ip[4], uint16_t port, const uint8_t *d, size_t n)
{
    (void)c;
    CHECK(net.socket);
    CHECK(n <= sizeof net.last);
    memcpy(net.last, d, n);
    net.last_len = n;
    memcpy(net.last_ip, ip, 4);
    net.last_port = port;
    ++net.sends;
}
static uint8_t h_random(void *c)
{
    (void)c;
    return net.salt;
}
static bool h_link(void *c)
{
    (void)c;
    return net.up;
}
static void h_log(void *c, uint8_t tag, const char *line)
{
    (void)tag;
    (void)c;
    strncat(net.log, line, sizeof net.log - strlen(net.log) - 2);
    strcat(net.log, "\n");
}

static const struct dns_hal HAL = {h_server, h_open, h_close, h_send, h_random, h_link, h_log};

static struct dns_client dns;

static void reset(void)
{
    memset(&net, 0, sizeof net);
    net.has_server = true;
    net.open_ok = true;
    net.up = true;
    net.server[0] = 192;
    net.server[1] = 168;
    net.server[2] = 1;
    net.server[3] = 1;
    net.salt = 0x5a;
    dns_client_init(&dns, &HAL, NULL);
}

/* Independent response builder. rdata A record with compressed owner name. */
static size_t build_response(uint8_t *out, uint16_t id, const char *qname, unsigned rcode, const uint8_t *ip, bool cname_first)
{
    size_t n = 0;
    out[n++] = (uint8_t)(id >> 8);
    out[n++] = (uint8_t)id;
    out[n++] = 0x81;
    out[n++] = (uint8_t)(0x80 | rcode);
    out[n++] = 0;
    out[n++] = 1;
    out[n++] = 0;
    out[n++] = (uint8_t)((ip != NULL ? 1 : 0) + (cname_first ? 1 : 0));
    out[n++] = 0;
    out[n++] = 0;
    out[n++] = 0;
    out[n++] = 0;
    const char *p = qname;
    while (*p) {
        const char *dot = strchr(p, '.');
        size_t l = dot ? (size_t)(dot - p) : strlen(p);
        out[n++] = (uint8_t)l;
        memcpy(&out[n], p, l);
        n += l;
        p += l;
        if (*p == '.')
            ++p;
    }
    out[n++] = 0;
    out[n++] = 0;
    out[n++] = 1;
    out[n++] = 0;
    out[n++] = 1;
    if (cname_first) {
        static const uint8_t cname[] = {0xc0, 0x0c, 0, 5, 0, 1, 0, 0, 1, 0, 0, 3, 1, 'x', 0};
        memcpy(&out[n], cname, sizeof cname);
        n += sizeof cname;
    }
    if (ip != NULL) {
        static const uint8_t head[] = {0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 1, 0, 0, 4};
        memcpy(&out[n], head, sizeof head);
        n += sizeof head;
        memcpy(&out[n], ip, 4);
        n += 4;
    }
    return n;
}

static uint16_t sent_id(void)
{
    return (uint16_t)((net.last[0] << 8) | net.last[1]);
}

static void feed(const uint8_t *d, size_t n)
{
    dns_client_on_datagram(&dns, net.server, 53, d, n);
}

static void test_query_bytes(void)
{
    uint8_t q[DNS_QUERY_MAX];
    size_t n = dns_build_query(q, sizeof q, 0x0102, "a.example.com");
    static const uint8_t expect[] = {0x01, 0x02, 0x01, 0x00, 0x00, 0x01, 0, 0, 0, 0, 0, 0, 1, 'a', 7, 'e', 'x', 'a', 'm', 'p',
                                     'l', 'e', 3, 'c', 'o', 'm', 0, 0, 1, 0, 1};
    CHECK_EQ_INT(sizeof expect, n);
    CHECK(n == sizeof expect && memcmp(q, expect, n) == 0);
    CHECK_EQ_INT(0, dns_build_query(q, 20, 1, "a.example.com"));
    CHECK_EQ_INT(0, dns_build_query(q, sizeof q, 1, "a..b"));
    CHECK_EQ_INT(0, dns_build_query(q, sizeof q, 1, "a."));
    CHECK_EQ_INT(0, dns_build_query(q, sizeof q, 1, ""));
    char longname[40];
    memset(longname, 'a', 33);
    longname[33] = 0;
    CHECK_EQ_INT(0, dns_build_query(q, sizeof q, 1, longname));
    longname[32] = 0;
    CHECK_EQ_INT(12 + 1 + 32 + 1 + 4, dns_build_query(q, sizeof q, 1, longname));
}

static void test_names(void)
{
    CHECK(dns_name_valid("a"));
    CHECK(dns_name_valid("host-1_x.example.com"));
    CHECK(!dns_name_valid(""));
    CHECK(!dns_name_valid(".a"));
    CHECK(!dns_name_valid("a b"));
    CHECK(!dns_name_valid("a\x7f"));
    CHECK(!dns_name_valid("a.b."));
}

static void test_resolve_flow(void)
{
    reset();
    uint8_t ip[4];
    CHECK_EQ_INT(DNS_REQUEST_QUEUED, dns_client_request(&dns, "sip.example.net"));
    CHECK(!dns_client_idle(&dns));
    CHECK(!dns_client_lookup(&dns, "sip.example.net", ip));
    CHECK_EQ_INT(0, net.sends);
    dns_client_tick(&dns);
    CHECK_EQ_INT(1, net.sends);
    CHECK_EQ_INT(1, net.opens);
    CHECK_EQ_INT(53, net.last_port);
    CHECK(memcmp(net.last_ip, net.server, 4) == 0);
    CHECK_EQ_INT(0x5a00, sent_id());
    uint8_t expect[DNS_QUERY_MAX];
    size_t n = dns_build_query(expect, sizeof expect, 0x5a00, "sip.example.net");
    CHECK(n == net.last_len && memcmp(expect, net.last, n) == 0);

    const uint8_t answer[4] = {203, 0, 113, 9};
    uint8_t r[128];
    n = build_response(r, 0x5a00, "SIP.example.net", 0, answer, true); /* case-insensitive, CNAME skipped */
    feed(r, n);
    CHECK(dns_client_idle(&dns));
    CHECK(dns_client_lookup(&dns, "sip.example.net", ip) && memcmp(ip, answer, 4) == 0);
    CHECK(!dns_client_lookup(&dns, "other.example.net", ip));
    CHECK(net.socket);
    dns_client_tick(&dns);
    CHECK(!net.socket);
    CHECK_EQ_INT(1, net.closes);
    dns_client_tick(&dns);
    CHECK_EQ_INT(1, net.closes);
    CHECK_EQ_INT(1, net.sends);
}

static void test_retry_schedule(void)
{
    reset();
    CHECK_EQ_INT(DNS_REQUEST_QUEUED, dns_client_request(&dns, "x.example"));
    const unsigned send_ticks[] = {1, 6, 16, 36, 76};
    unsigned expected = 0;
    for (unsigned t = 1; t <= 156; ++t) {
        dns_client_tick(&dns);
        if (expected < 5 && t == send_ticks[expected])
            ++expected;
        CHECK_EQ_INT(expected, net.sends);
        if (t < 156)
            CHECK(!dns_client_idle(&dns));
    }
    CHECK_EQ_INT(5, net.sends);
    CHECK(dns_client_idle(&dns));
    CHECK(strstr(net.log, "dns: no reply for slot 0") != NULL);
    CHECK(net.socket);
    dns_client_tick(&dns);
    CHECK(!net.socket);
    uint8_t ip[4];
    CHECK(!dns_client_lookup(&dns, "x.example", ip));
}

static void test_response_filtering(void)
{
    reset();
    dns_client_request(&dns, "host.example");
    dns_client_tick(&dns);
    const uint8_t answer[4] = {1, 2, 3, 4};
    uint8_t r[128];
    uint16_t id = sent_id();
    size_t n = build_response(r, id, "host.example", 0, answer, false);
    uint8_t ip[4];

    const uint8_t other[4] = {192, 168, 1, 2};
    dns_client_on_datagram(&dns, other, 53, r, n);
    dns_client_on_datagram(&dns, net.server, 5353, r, n);
    CHECK(!dns_client_idle(&dns));

    uint8_t bad[128];
    memcpy(bad, r, n);
    bad[0] ^= 1; /* wrong salt */
    feed(bad, n);
    memcpy(bad, r, n);
    bad[1] = 1; /* other slot: not waiting */
    feed(bad, n);
    memcpy(bad, r, n);
    bad[1] = 0xff;
    feed(bad, n);
    memcpy(bad, r, n);
    bad[2] &= 0x7f; /* a query, not a response */
    feed(bad, n);
    memcpy(bad, r, n);
    bad[5] = 2; /* QDCOUNT 2 */
    feed(bad, n);
    memcpy(bad, r, n);
    bad[13] = 'x'; /* other question name */
    feed(bad, n);
    for (size_t cut = 0; cut < n; ++cut)
        feed(r, cut); /* every truncation */
    CHECK(!dns_client_idle(&dns));
    CHECK(!dns_client_lookup(&dns, "host.example", ip));

    feed(r, n);
    CHECK(dns_client_idle(&dns));
    CHECK(dns_client_lookup(&dns, "host.example", ip) && memcmp(ip, answer, 4) == 0);
    feed(r, n); /* a late duplicate does nothing */
    CHECK(dns_client_lookup(&dns, "host.example", ip));
}

static void test_error_and_empty_answers(void)
{
    reset();
    dns_client_request(&dns, "nx.example");
    dns_client_tick(&dns);
    uint8_t r[128];
    size_t n = build_response(r, sent_id(), "nx.example", 3, NULL, false);
    feed(r, n);
    CHECK(dns_client_idle(&dns));
    uint8_t ip[4];
    CHECK(!dns_client_lookup(&dns, "nx.example", ip));
    CHECK_EQ_INT(3, dns.slot[0].rcode);

    dns_client_request(&dns, "empty.example"); /* NOERROR without an A record */
    dns_client_tick(&dns);
    n = build_response(r, sent_id() + 0u, "empty.example", 0, NULL, false);
    r[1] = 0; /* slot 0 again? the request reused a free slot */
    unsigned slot = 0;
    for (unsigned i = 0; i < DNS_SLOT_COUNT; ++i)
        if (strcmp(dns.slot[i].name, "empty.example") == 0)
            slot = i;
    r[1] = (uint8_t)slot;
    feed(r, n);
    CHECK(dns_client_idle(&dns));
    CHECK(!dns_client_lookup(&dns, "empty.example", ip));
}

static void test_answer_count_is_16_bit(void)
{
    reset();
    dns_client_request(&dns, "host.example");
    dns_client_tick(&dns);
    uint8_t r[128];
    size_t n = build_response(r, sent_id(), "host.example", 0, NULL, false);
    r[6] = 1; /* ANCOUNT 256 with no records: both bytes of the count matter */
    feed(r, n);
    CHECK(!dns_client_idle(&dns));
    const uint8_t ip[4] = {1, 1, 1, 1};
    n = build_response(r, sent_id(), "host.example", 0, ip, false);
    r[6] = 1; /* first A record is taken, later records are never read */
    feed(r, n);
    CHECK(dns_client_idle(&dns));
}

static void test_cache_slots(void)
{
    reset();
    static const char *const names[] = {"a.x", "b.x", "c.x", "d.x"};
    for (unsigned i = 0; i < 4; ++i)
        CHECK_EQ_INT(DNS_REQUEST_QUEUED, dns_client_request(&dns, names[i]));
    CHECK_EQ_INT(DNS_REQUEST_BUSY, dns_client_request(&dns, "e.x"));
    CHECK_EQ_INT(DNS_REQUEST_QUEUED, dns_client_request(&dns, "b.x")); /* same name: reuse */
    dns_client_tick(&dns);
    CHECK_EQ_INT(4, net.sends);
    /* resolve a, b, c, d */
    for (unsigned i = 0; i < 4; ++i) {
        uint8_t r[128];
        const uint8_t ip[4] = {10, 0, 0, (uint8_t)(i + 1)};
        uint8_t q = (uint8_t)i;
        size_t n = build_response(r, (uint16_t)(0x5a00 | q), names[i], 0, ip, false);
        feed(r, n);
    }
    CHECK(dns_client_idle(&dns));
    CHECK_EQ_INT(DNS_REQUEST_QUEUED, dns_client_request(&dns, "e.x")); /* evicts the oldest: a.x */
    uint8_t ip[4];
    CHECK(!dns_client_lookup(&dns, "a.x", ip));
    CHECK(dns_client_lookup(&dns, "c.x", ip) && ip[3] == 3);
    CHECK(!dns_client_lookup(&dns, "e.x", ip)); /* queued hides the cache */
}

static void test_literals_and_errors(void)
{
    reset();
    uint8_t ip[4];
    CHECK_EQ_INT(DNS_REQUEST_LITERAL, dns_client_request(&dns, "10.1.2.3"));
    CHECK(dns_client_lookup(&dns, "10.1.2.3", ip) && ip[1] == 1 && ip[2] == 2);
    CHECK_EQ_INT(DNS_REQUEST_BAD_NAME, dns_client_request(&dns, "3com.example"));
    CHECK(!dns_client_lookup(&dns, "3com.example", ip));
    CHECK_EQ_INT(DNS_REQUEST_BAD_NAME, dns_client_request(&dns, ""));
    CHECK(dns_client_idle(&dns));
    CHECK(strstr(net.log, "too long") == NULL);      /* only the length error is logged */
    CHECK_EQ_INT(DNS_REQUEST_BAD_NAME, dns_client_request(&dns, "a..example"));
    CHECK(strstr(net.log, "too long") == NULL);
    CHECK_EQ_INT(DNS_REQUEST_QUEUED, dns_client_request(&dns, "abcdefghijklmnopqrstuvwxyz.12345"));   /* 32: allowed */
    CHECK_EQ_INT(DNS_REQUEST_BAD_NAME, dns_client_request(&dns, "abcdefghijklmnopqrstuvwxyz.123456")); /* 33 */
    CHECK(strstr(net.log, "dns: name too long, not looked up\n") != NULL);
    net.has_server = false;
    CHECK_EQ_INT(DNS_REQUEST_NO_SERVER, dns_client_request(&dns, "a.example"));
    net.has_server = true;
    net.server[0] = 0;
    CHECK_EQ_INT(DNS_REQUEST_NO_SERVER, dns_client_request(&dns, "a.example"));
}

static void test_no_server_fails_pending(void)
{
    reset();
    dns_client_request(&dns, "a.example");
    dns_client_tick(&dns);
    CHECK(net.socket);
    net.has_server = false;
    dns_client_tick(&dns);
    CHECK(dns_client_idle(&dns));
    CHECK(!net.socket);
}

static void test_open_failure_retries(void)
{
    reset();
    net.open_ok = false;
    dns_client_request(&dns, "a.example");
    dns_client_tick(&dns);
    CHECK_EQ_INT(0, net.sends);
    CHECK(strstr(net.log, "dns: cannot open the UDP socket") != NULL);
    CHECK(!dns_client_idle(&dns));
    net.open_ok = true;
    for (int i = 0; i < 5; ++i)
        dns_client_tick(&dns);
    CHECK_EQ_INT(1, net.sends); /* the countdown re-sends */
}

static unsigned pumps;
static void pump(void *c)
{
    (void)c;
    ++pumps;
    dns_client_tick(&dns);
    if (net.sends > 0 && net.last_len > 0 && dns.slot[0].state == DNS_SLOT_WAITING) {
        uint8_t r[128];
        const uint8_t ip[4] = {9, 9, 9, 9};
        size_t n = build_response(r, sent_id(), "blocking.example", 0, ip, false);
        feed(r, n);
    }
}

static void test_blocking_resolve(void)
{
    reset();
    uint8_t ip[4];
    CHECK(dns_client_resolve(&dns, "blocking.example", pump, NULL, 100, ip));
    CHECK(ip[0] == 9);
    CHECK(dns_client_resolve(&dns, "1.2.3.4", pump, NULL, 100, ip) && ip[3] == 4);
    net.up = false;
    CHECK(!dns_client_resolve(&dns, "blocking.example", pump, NULL, 100, ip));
    net.up = true;
    reset();
    pumps = 0;
    net.has_server = true;
    CHECK(!dns_client_resolve(&dns, "silent.example", NULL, NULL, 100, ip));
}

static void nopump(void *c)
{
    (void)c;
    ++pumps;
    dns_client_tick(&dns);
}

static void test_blocking_timeout(void)
{
    reset();
    pumps = 0;
    uint8_t ip[4];
    CHECK(!dns_client_resolve(&dns, "silent.example", nopump, NULL, 1000, ip));
    CHECK_EQ_INT(156, pumps);
    reset();
    CHECK(!dns_client_resolve(&dns, "silent.example", nopump, NULL, 10, ip)); /* bounded */
}

static void test_fuzz_no_overrun(void)
{
    reset();
    dns_client_request(&dns, "fuzz.example");
    dns_client_tick(&dns);
    uint32_t seed = 12345;
    for (unsigned round = 0; round < 3000; ++round) {
        size_t len = 12 + (seed >> 16) % 80;
        uint8_t *buf = malloc(len); /* exact size so a sanitizer sees an overrun */
        if (buf == NULL)
            return;
        for (size_t i = 0; i < len; ++i) {
            seed = seed * 1664525u + 1013904223u;
            buf[i] = (uint8_t)(seed >> 24);
        }
        buf[2] |= 0x80;
        buf[4] = 0;
        buf[5] = 1;
        if (round % 3 == 0) {
            buf[0] = 0x5a;
            buf[1] = 0;
        }
        struct dns_response r;
        (void)dns_parse_response(buf, len, &r);
        feed(buf, len);
        free(buf);
        dns.slot[0].state = DNS_SLOT_WAITING;
    }
    CHECK(1);
}

int main(void)
{
    RUN(test_query_bytes);
    RUN(test_names);
    RUN(test_resolve_flow);
    RUN(test_retry_schedule);
    RUN(test_response_filtering);
    RUN(test_error_and_empty_answers);
    RUN(test_answer_count_is_16_bit);
    RUN(test_cache_slots);
    RUN(test_literals_and_errors);
    RUN(test_no_server_fails_pending);
    RUN(test_open_failure_retries);
    RUN(test_blocking_resolve);
    RUN(test_blocking_timeout);
    RUN(test_fuzz_no_overrun);
    return test_report("dns_client");
}
