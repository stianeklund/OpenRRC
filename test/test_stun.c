/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for stun.c: wire format, response parser, NAT classification state machine
 * (against a scripted NAT model), resend timing and the endpoint glue. */
#include <stdio.h>

#include "util/md5.h"
#include "fw_stun_vectors.h"
#include "net/stun.h"
#include "test.h"

static const uint8_t k_tid[STUN_TID_LEN] = {'0', '1', '2', '3', '4', '5', '6', '7',
                                            '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};

/* ---- wire ---- */

static void test_constants_and_names(void)
{
    char scratch[STUN_NAT_NAME_MAX];

    CHECK_EQ_INT(FW_STUN_PORT, STUN_PORT);
    /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR("Open internet", stun_nat_type_name(STUN_NAT_OPEN_INTERNET, scratch));
    CHECK_EQ_STR("Full cone NAT", stun_nat_type_name(STUN_NAT_FULL_CONE, scratch));
    CHECK_EQ_STR("Port-restricted cone NAT", stun_nat_type_name(STUN_NAT_PORT_RESTRICTED, scratch));
    CHECK_EQ_STR("Restricted cone NAT", stun_nat_type_name(STUN_NAT_RESTRICTED_CONE, scratch));
    CHECK_EQ_STR("UDP blocked", stun_nat_type_name(STUN_NAT_UDP_BLOCKED, scratch));
    CHECK_EQ_STR("Symmetric UDP firewall", stun_nat_type_name(STUN_NAT_SYMMETRIC_FIREWALL, scratch));
    CHECK_EQ_STR("Symmetric NAT", stun_nat_type_name(STUN_NAT_SYMMETRIC, scratch));
    for (unsigned t = 4; t < 100; t += 19) {
        char oracle[64];
        (void)sprintf(oracle, "Unknown NAT type %u", t);
        CHECK_EQ_STR(oracle, stun_nat_type_name(t, scratch));
    }
    CHECK_EQ_STR("Unknown NAT type 103", stun_nat_type_name(STUN_NAT_UNKNOWN, scratch));
    /* regression: a 10-digit value was cut to 9 digits by a 24 byte scratch */
    CHECK_EQ_STR("Unknown NAT type 1179818683", stun_nat_type_name(1179818683u, scratch));
    CHECK_EQ_STR("Unknown NAT type 4294967295", stun_nat_type_name(0xFFFFFFFFu, scratch));
}

static void test_build_request(void)
{
    uint8_t buf[STUN_REQUEST_MAX];

    CHECK_EQ_INT(20, stun_build_binding_request(buf, sizeof buf, k_tid, false, false));
    CHECK(memcmp(buf, "\x00\x01\x00\x00", 4) == 0);
    CHECK(memcmp(buf + 4, k_tid, STUN_TID_LEN) == 0);

    CHECK_EQ_INT(28, stun_build_binding_request(buf, sizeof buf, k_tid, true, true));
    CHECK(memcmp(buf, "\x00\x01\x00\x08", 4) == 0);
    CHECK(memcmp(buf + 20, "\x00\x03\x00\x04\x00\x00\x00\x06", 8) == 0);   /* test II: change IP and change port */

    stun_build_binding_request(buf, sizeof buf, k_tid, false, true);
    CHECK_EQ_INT(0x02, buf[27]);   /* RFC 3489: B = change port */
    stun_build_binding_request(buf, sizeof buf, k_tid, true, false);
    CHECK_EQ_INT(0x04, buf[27]);

    CHECK_EQ_INT(0, stun_build_binding_request(buf, STUN_REQUEST_MAX - 1, k_tid, false, false));
}

static void test_tid_matches_reference_recipe(void)
{
    uint8_t tid[STUN_TID_LEN];
    static const uint32_t counters[] = {0, 1, 1234, 99999, 4000000000u};

    stun_tid_from_counter(0, tid);
    CHECK(memcmp(tid, "cfcd208495d565ef", 16) == 0);   /* md5("0") */
    for (size_t i = 0; i < sizeof counters / sizeof counters[0]; ++i) {
        char text[16];
        char hex[40];
        struct md5_ctx m;
        uint8_t digest[MD5_DIGEST_LEN];

        (void)sprintf(text, FW_STUN_TID_DECIMAL_FMT, (unsigned)counters[i]);
        md5_init(&m);
        md5_update(&m, text, strlen(text));
        md5_final(&m, digest);
        for (int b = 0; b < 16; ++b) {
            (void)sprintf(hex + 2 * b, FW_STUN_TID_HEX_FMT, (unsigned)digest[b]);
        }
        stun_tid_from_counter(counters[i], tid);
        CHECK(memcmp(tid, hex, STUN_TID_LEN) == 0);
    }
}

/* Message builder for responses. */
struct msg {
    uint8_t b[600];
    size_t len;
};

static void msg_begin(struct msg *m, uint16_t type, const uint8_t tid[STUN_TID_LEN])
{
    memset(m, 0, sizeof *m);
    m->b[0] = (uint8_t)(type >> 8);
    m->b[1] = (uint8_t)type;
    memcpy(m->b + 4, tid, STUN_TID_LEN);
    m->len = STUN_HEADER_LEN;
}

static void msg_attr(struct msg *m, uint16_t type, const void *v, size_t n)
{
    m->b[m->len] = (uint8_t)(type >> 8);
    m->b[m->len + 1] = (uint8_t)type;
    m->b[m->len + 2] = (uint8_t)(n >> 8);
    m->b[m->len + 3] = (uint8_t)n;
    memcpy(m->b + m->len + 4, v, n);
    m->len += 4 + n;
    m->b[2] = (uint8_t)((m->len - STUN_HEADER_LEN) >> 8);
    m->b[3] = (uint8_t)(m->len - STUN_HEADER_LEN);
}

static void msg_addr(struct msg *m, uint16_t type, const uint8_t ip[4], uint16_t port)
{
    const uint8_t v[8] = {0, 1, (uint8_t)(port >> 8), (uint8_t)port, ip[0], ip[1], ip[2], ip[3]};
    msg_attr(m, type, v, sizeof v);
}

static void test_parse_full_response(void)
{
    static const uint8_t mapped[4] = {203, 0, 113, 5}, changed[4] = {198, 51, 100, 2};
    static const uint8_t src[4] = {198, 51, 100, 1};
    struct msg m;
    struct stun_response r;

    msg_begin(&m, STUN_BINDING_RESPONSE, k_tid);
    msg_addr(&m, STUN_ATTR_MAPPED_ADDRESS, mapped, 40000);
    msg_addr(&m, STUN_ATTR_SOURCE_ADDRESS, src, 3478);
    msg_addr(&m, STUN_ATTR_CHANGED_ADDRESS, changed, 3479);
    msg_attr(&m, STUN_ATTR_USERNAME, "abcdefgh", 8);
    msg_attr(&m, STUN_ATTR_PASSWORD, "wxyz", 4);
    msg_attr(&m, STUN_ATTR_MESSAGE_INTEGRITY, "01234567890123456789", 20);
    msg_attr(&m, STUN_ATTR_CHANGE_REQUEST, "\x00\x00\x00\x06", 4);
    msg_attr(&m, 0x8022, "software", 8);   /* optional: skipped */
    msg_attr(&m, 0x0099, "xx", 2);         /* unknown mandatory: ignored */

    CHECK_EQ_INT(STUN_PARSE_OK, stun_parse_response(m.b, m.len, &r));
    CHECK_EQ_INT(STUN_BINDING_RESPONSE, r.msg_type);
    CHECK(memcmp(r.tid, k_tid, STUN_TID_LEN) == 0);
    CHECK(r.mapped.present);
    CHECK_EQ_INT(40000, r.mapped.port);
    CHECK(memcmp(r.mapped.ip, mapped, 4) == 0);
    CHECK(r.changed_addr.present && r.changed_addr.port == 3479);
    CHECK(r.source_addr.present && r.source_addr.ip[3] == 1);
    CHECK(!r.response_addr.present && !r.reflected_from.present);
    CHECK_EQ_STR("abcdefgh", r.username);
    CHECK_EQ_STR("wxyz", r.password);
    CHECK_EQ_INT(20, r.integrity_len);
    CHECK(r.change_ip && r.change_port);
}

static void test_parse_attribute_limits(void)
{
    static const uint8_t mapped[4] = {1, 2, 3, 4};
    struct msg m;
    struct stun_response r;
    uint8_t many[64];

    msg_begin(&m, STUN_BINDING_RESPONSE, k_tid);
    msg_addr(&m, STUN_ATTR_MAPPED_ADDRESS, mapped, 1);
    msg_attr(&m, STUN_ATTR_USERNAME, "abcdefghijklmnop", 16);    /* longer than 12: ignored */
    msg_attr(&m, STUN_ATTR_PASSWORD, "abc", 3);                  /* not a multiple of 4: ignored */
    msg_attr(&m, STUN_ATTR_MESSAGE_INTEGRITY, "012345678901234567890", 21);
    msg_attr(&m, STUN_ATTR_ERROR_CODE, "\x00\x00\x04\x01" "Unau", 8);
    for (size_t i = 0; i < sizeof many; ++i) {
        many[i] = (uint8_t)(i & 1 ? i : 0);
    }
    msg_attr(&m, STUN_ATTR_UNKNOWN_ATTRIBUTES, many, sizeof many);   /* firmware overruns its buffer here */
    CHECK_EQ_INT(STUN_PARSE_OK, stun_parse_response(m.b, m.len, &r));
    CHECK_EQ_STR("", r.username);
    CHECK_EQ_STR("", r.password);
    CHECK_EQ_INT(0, r.integrity_len);
    CHECK_EQ_INT(4, r.error_class);
    CHECK_EQ_INT(1, r.error_number);
    CHECK_EQ_STR("Unau", r.error_text);
    CHECK_EQ_INT(STUN_UNKNOWN_ATTR_MAX, r.unknown_attr_count);
    CHECK_EQ_INT(0x0001, r.unknown_attr[0]);
}

static void test_parse_rejects(void)
{
    static const uint8_t mapped[4] = {1, 2, 3, 4};
    struct msg m;
    struct stun_response r;

    CHECK_EQ_INT(STUN_PARSE_TOO_SHORT, stun_parse_response(k_tid, 19, &r));

    msg_begin(&m, 0x0102, k_tid);
    CHECK_EQ_INT(STUN_PARSE_BAD_TYPE, stun_parse_response(m.b, m.len, &r));

    msg_begin(&m, STUN_BINDING_RESPONSE, k_tid);
    msg_addr(&m, STUN_ATTR_MAPPED_ADDRESS, mapped, 1);
    CHECK_EQ_INT(STUN_PARSE_MALFORMED, stun_parse_response(m.b, m.len - 1, &r));   /* header length too big */
    m.b[3] = (uint8_t)(m.b[3] + 1);                                                 /* length one byte over */
    CHECK_EQ_INT(STUN_PARSE_MALFORMED, stun_parse_response(m.b, m.len, &r));

    msg_begin(&m, STUN_BINDING_RESPONSE, k_tid);
    msg_addr(&m, STUN_ATTR_MAPPED_ADDRESS, mapped, 1);
    m.b[23] = 12;                                                                   /* attribute longer than message */
    CHECK_EQ_INT(STUN_PARSE_MALFORMED, stun_parse_response(m.b, m.len, &r));

    msg_begin(&m, STUN_BINDING_RESPONSE, k_tid);
    CHECK_EQ_INT(STUN_PARSE_NO_MAPPED, stun_parse_response(m.b, m.len, &r));

    msg_begin(&m, STUN_BINDING_RESPONSE, k_tid);   /* IPv6 family */
    msg_attr(&m, STUN_ATTR_MAPPED_ADDRESS, "\x00\x02\x00\x01\x01\x02\x03\x04", 8);
    CHECK_EQ_INT(STUN_PARSE_NO_MAPPED, stun_parse_response(m.b, m.len, &r));

    msg_begin(&m, STUN_BINDING_RESPONSE, k_tid);   /* mapped attribute shorter than 8 bytes */
    msg_attr(&m, STUN_ATTR_MAPPED_ADDRESS, "\x00\x01\x00\x01\x01\x02", 6);
    CHECK_EQ_INT(STUN_PARSE_NO_MAPPED, stun_parse_response(m.b, m.len, &r));

    msg_begin(&m, STUN_BINDING_ERROR, k_tid);
    msg_attr(&m, STUN_ATTR_ERROR_CODE, "\x00\x00\x04\x20", 4);
    CHECK_EQ_INT(STUN_PARSE_ERROR_RESPONSE, stun_parse_response(m.b, m.len, &r));
    CHECK_EQ_INT(4, r.error_class);
    CHECK_EQ_INT(32, r.error_number);
}

/* ---- engine with a scripted NAT ---- */

struct nat_model {
    bool answers_plain;        /* plain request to the server */
    bool answers_both;         /* change IP + port */
    bool answers_port;         /* change port only */
    bool answers_alt;          /* plain request to the CHANGED-ADDRESS */
    uint8_t mapped_ip[4];
    uint16_t mapped_port;
    uint16_t alt_mapped_port;  /* mapping seen by the alternate address (symmetric NAT) */
};

struct sent_rec {
    uint8_t dst[4];
    uint16_t port;
    bool change_ip, change_port;
};

struct fake {
    struct nat_model nat;
    struct stun_client *client;
    uint8_t local_ip[4];
    bool dns_busy_forever;
    bool dns_known;
    bool open_fails;
    int opens, closes, dns_requests;
    bool socket_open;
    int max_open_at_once;
    struct sent_rec sent[24];
    int sent_count;
    uint8_t next_tid;
    uint8_t last_tid[STUN_TID_LEN];
    struct msg pending;
    bool have_pending;
    char log[16][128];
    char printed[4096];
    int log_count;
    /* completion records */
    int done_count;
    uint8_t done_id[8];
    unsigned done_type[8];
    bool done_has_ip[8];
    uint8_t done_ip[8][4];
    uint16_t done_port[8];
};

static const uint8_t k_server[4] = {198, 51, 100, 1};
static const uint8_t k_alt[4] = {198, 51, 100, 2};

static bool f_local(void *ctx, uint8_t ip[4])
{
    memcpy(ip, ((struct fake *)ctx)->local_ip, 4);
    return true;
}

static bool f_open(void *ctx, uint16_t port)
{
    struct fake *f = ctx;
    (void)port;
    if (f->open_fails) {
        return false;
    }
    ++f->opens;
    f->socket_open = true;
    f->max_open_at_once = f->max_open_at_once > 1 ? f->max_open_at_once : 1;
    return true;
}

static void f_close(void *ctx)
{
    struct fake *f = ctx;
    f->socket_open = false;
    ++f->closes;
}

static bool f_send(void *ctx, const uint8_t ip[4], uint16_t port, const uint8_t *data, size_t len)
{
    struct fake *f = ctx;
    struct sent_rec *s = &f->sent[f->sent_count < 24 ? f->sent_count : 23];
    const bool plain = len == STUN_HEADER_LEN;
    uint8_t flags = len == STUN_REQUEST_MAX ? data[27] : 0;
    bool answer;
    struct msg m;

    memcpy(s->dst, ip, 4);
    s->port = port;
    s->change_ip = (flags & STUN_CHANGE_IP) != 0;
    s->change_port = (flags & STUN_CHANGE_PORT) != 0;
    ++f->sent_count;
    memcpy(f->last_tid, data + 4, STUN_TID_LEN);

    if (plain && memcmp(ip, k_server, 4) == 0) {
        answer = f->nat.answers_plain;
    } else if (plain) {
        answer = f->nat.answers_alt;
    } else if (flags == (STUN_CHANGE_IP | STUN_CHANGE_PORT)) {
        answer = f->nat.answers_both;
    } else if (flags == STUN_CHANGE_PORT) {
        answer = f->nat.answers_port;
    } else {
        answer = false;
    }
    if (answer) {
        const uint16_t mport = (plain && memcmp(ip, k_server, 4) != 0) ? f->nat.alt_mapped_port
                                                                        : f->nat.mapped_port;
        msg_begin(&m, STUN_BINDING_RESPONSE, data + 4);
        msg_addr(&m, STUN_ATTR_MAPPED_ADDRESS, f->nat.mapped_ip, mport);
        msg_addr(&m, STUN_ATTR_CHANGED_ADDRESS, k_alt, 3479);
        f->pending = m;
        f->have_pending = true;
    }
    return true;
}

static void f_dns_request(void *ctx, const char *host)
{
    (void)host;
    ++((struct fake *)ctx)->dns_requests;
}

static bool f_dns_idle(void *ctx)
{
    return !((struct fake *)ctx)->dns_busy_forever;
}

static bool f_dns_lookup(void *ctx, const char *host, uint8_t ip[4])
{
    (void)host;
    if (!((struct fake *)ctx)->dns_known) {
        return false;
    }
    memcpy(ip, k_server, 4);
    return true;
}

static void f_random_tid(void *ctx, uint8_t tid[STUN_TID_LEN])
{
    struct fake *f = ctx;
    memset(tid, 0, STUN_TID_LEN);
    tid[0] = 'T';
    tid[1] = ++f->next_tid;
}

static void f_log(void *ctx, uint8_t tag, const char *line)
{
    (void)tag;
    struct fake *f = ctx;
    if (f->log_count < 16) {
        snprintf(f->log[f->log_count], sizeof f->log[0], "%s", line);
    }
    ++f->log_count;
}

/* Console text as it is printed: kept in one buffer. */
static void f_print(void *ctx, const char *text)
{
    struct fake *f = ctx;
    const size_t used = strlen(f->printed);

    if (used + strlen(text) < sizeof f->printed) {
        strcpy(f->printed + used, text);
    }
}

static void f_done(void *user, uint8_t id, unsigned type, const uint8_t ip[4], uint16_t port)
{
    struct fake *f = user;
    const int i = f->done_count < 8 ? f->done_count : 7;
    f->done_id[i] = id;
    f->done_type[i] = type;
    f->done_has_ip[i] = ip != NULL;
    if (ip != NULL) {
        memcpy(f->done_ip[i], ip, 4);
    }
    f->done_port[i] = port;
    ++f->done_count;
}

static void fake_setup(struct fake *f, struct stun_client *c, uint8_t debug)
{
    struct stun_hal hal = {f, f_local, f_open, f_close, f_send, f_dns_request, f_dns_idle,
                           f_dns_lookup, f_random_tid, f_log, f_print};
    memset(f, 0, sizeof *f);
    f->local_ip[0] = 192; f->local_ip[1] = 168; f->local_ip[2] = 1; f->local_ip[3] = 10;
    f->dns_known = true;
    f->nat.mapped_ip[0] = 203; f->nat.mapped_ip[1] = 0; f->nat.mapped_ip[2] = 113; f->nat.mapped_ip[3] = 5;
    f->nat.mapped_port = 40000;
    f->nat.alt_mapped_port = 40000;
    f->client = c;
    stun_client_init(c, &hal, debug);
}

/* One 100 ms tick, then deliver the datagram the NAT answered with (if any). */
static void tick(struct fake *f)
{
    stun_client_tick(f->client);
    if (f->have_pending) {
        f->have_pending = false;
        stun_client_receive(f->client, f->pending.b, f->pending.len);
    }
}

static int run(struct fake *f, int max_ticks)
{
    int n = 0;
    while (n < max_ticks && f->done_count == 0) {
        tick(f);
        ++n;
    }
    return n;
}

static int start_one(struct fake *f, struct stun_client *c)
{
    return stun_client_request(c, "stun.example.org", 13000, f_done, f);
}

static void test_no_nat_open_internet(void)
{
    struct fake f;
    struct stun_client c;

    fake_setup(&f, &c, 0);
    memcpy(f.nat.mapped_ip, f.local_ip, 4);
    f.nat.mapped_port = 13000;
    f.nat.answers_plain = f.nat.answers_both = true;
    CHECK_EQ_INT(1, start_one(&f, &c));
    run(&f, 30);
    CHECK_EQ_INT(1, f.done_count);
    CHECK_EQ_INT(STUN_NAT_OPEN_INTERNET, f.done_type[0]);
    CHECK(f.done_has_ip[0]);
    CHECK_EQ_INT(13000, f.done_port[0]);
    CHECK_EQ_INT(2, f.sent_count);
    CHECK(!f.sent[0].change_ip && !f.sent[0].change_port);
    CHECK(f.sent[1].change_ip && f.sent[1].change_port);
    CHECK(memcmp(f.sent[1].dst, k_server, 4) == 0);
    CHECK_EQ_INT(3478, f.sent[1].port);
    CHECK_EQ_INT(f.opens, f.closes);           /* each test uses its own socket */
    CHECK_EQ_INT(1, f.dns_requests);
    CHECK(c.slots[0].test == STUN_TEST_NONE);  /* slot is free again */
}

static void test_symmetric_firewall(void)
{
    struct fake f;
    struct stun_client c;

    fake_setup(&f, &c, 0);
    memcpy(f.nat.mapped_ip, f.local_ip, 4);
    f.nat.mapped_port = 13000;
    f.nat.answers_plain = true;                 /* test II is dropped */
    (void)start_one(&f, &c);
    run(&f, 300);
    CHECK_EQ_INT(1, f.done_count);
    CHECK_EQ_INT(STUN_NAT_SYMMETRIC_FIREWALL, f.done_type[0]);
    CHECK(!f.done_has_ip[0]);
    CHECK_EQ_INT(0, f.done_port[0]);
}

static void test_full_cone(void)
{
    struct fake f;
    struct stun_client c;

    fake_setup(&f, &c, 0);
    f.nat.answers_plain = f.nat.answers_both = true;
    (void)start_one(&f, &c);
    run(&f, 30);
    CHECK_EQ_INT(STUN_NAT_FULL_CONE, f.done_type[0]);
    CHECK(f.done_has_ip[0]);
    CHECK_EQ_INT(40000, f.done_port[0]);
    CHECK(memcmp(f.done_ip[0], f.nat.mapped_ip, 4) == 0);
}

static void test_restricted_variants(void)
{
    struct fake f;
    struct stun_client c;

    /* Port restricted: test II and test III unanswered, mapping stable. */
    fake_setup(&f, &c, 0);
    f.nat.answers_plain = f.nat.answers_alt = true;
    (void)start_one(&f, &c);
    run(&f, 600);
    CHECK_EQ_INT(STUN_NAT_PORT_RESTRICTED, f.done_type[0]);
    CHECK_EQ_INT(40000, f.done_port[0]);
    /* The mapping test goes to the server's CHANGED-ADDRESS, test III back to the server. */
    bool saw_alt = false;
    for (int i = 0; i < f.sent_count; ++i) {
        if (memcmp(f.sent[i].dst, k_alt, 4) == 0) {
            saw_alt = true;
            CHECK_EQ_INT(3479, f.sent[i].port);
            CHECK(!f.sent[i].change_ip && !f.sent[i].change_port);
        }
    }
    CHECK(saw_alt);
    const struct sent_rec *last = &f.sent[f.sent_count - 1];
    CHECK(!last->change_ip && last->change_port);          /* test III: change port only */
    CHECK(memcmp(last->dst, k_server, 4) == 0);

    /* Restricted cone: test III answered. */
    fake_setup(&f, &c, 0);
    f.nat.answers_plain = f.nat.answers_alt = f.nat.answers_port = true;
    (void)start_one(&f, &c);
    run(&f, 600);
    CHECK_EQ_INT(STUN_NAT_RESTRICTED_CONE, f.done_type[0]);
}

static void test_symmetric_nat_and_unknown(void)
{
    struct fake f;
    struct stun_client c;

    fake_setup(&f, &c, 0);
    f.nat.answers_plain = f.nat.answers_alt = true;
    f.nat.alt_mapped_port = 40001;                          /* mapping depends on the destination */
    (void)start_one(&f, &c);
    run(&f, 600);
    CHECK_EQ_INT(STUN_NAT_SYMMETRIC, f.done_type[0]);
    CHECK_EQ_INT(40001, f.done_port[0]);

    fake_setup(&f, &c, 0);
    f.nat.answers_plain = true;                             /* the second plain test never answers */
    (void)start_one(&f, &c);
    run(&f, 600);
    CHECK_EQ_INT(STUN_NAT_UNKNOWN, f.done_type[0]);
}

static void test_udp_blocked_and_resend_schedule(void)
{
    struct fake f;
    struct stun_client c;
    int sends_at[16] = {0};
    int n_sends = 0, seen = 0, tickno = 0;

    fake_setup(&f, &c, 0);
    (void)start_one(&f, &c);
    while (f.done_count == 0 && tickno < 400) {
        tick(&f);
        ++tickno;
        while (seen < f.sent_count && n_sends < 16) {
            sends_at[n_sends++] = tickno;
            ++seen;
        }
    }
    CHECK_EQ_INT(1, f.done_count);
    CHECK_EQ_INT(STUN_NAT_UDP_BLOCKED, f.done_type[0]);
    CHECK(!f.done_has_ip[0]);
    /* First send on tick 3 (resolve, lookup, send), then the interval doubles: +1 +2 +4 +8 +16 +32 +64. */
    CHECK_EQ_INT(7, n_sends);
    static const int gaps[6] = {1, 2, 4, 8, 16, 32};
    CHECK_EQ_INT(3, sends_at[0]);
    for (int i = 0; i < 6; ++i) {
        CHECK_EQ_INT(gaps[i], sends_at[i + 1] - sends_at[i]);
    }
    CHECK_EQ_INT(sends_at[6] + 65, tickno);   /* 64 ticks of silence, callback on the next tick */
    CHECK(!f.socket_open);
    /* All resends repeat the same transaction id. */
    CHECK(memcmp(f.last_tid, "T\x01", 2) == 0);
}

static void test_ignored_responses(void)
{
    struct fake f;
    struct stun_client c;
    struct msg m;

    fake_setup(&f, &c, 0);
    f.nat.answers_plain = false;
    (void)start_one(&f, &c);
    for (int i = 0; i < 3; ++i) {
        tick(&f);                                   /* resolve, lookup, send */
    }
    CHECK_EQ_INT(1, f.sent_count);

    /* Wrong transaction id. */
    msg_begin(&m, STUN_BINDING_RESPONSE, k_tid);
    msg_addr(&m, STUN_ATTR_MAPPED_ADDRESS, f.nat.mapped_ip, 40000);
    stun_client_receive(&c, m.b, m.len);
    CHECK_EQ_INT(STUN_STEP_WAIT, c.slots[0].step);

    /* Right id but an error response, garbage, or no mapped address. */
    msg_begin(&m, STUN_BINDING_ERROR, f.last_tid);
    stun_client_receive(&c, m.b, m.len);
    CHECK_EQ_INT(STUN_STEP_WAIT, c.slots[0].step);
    stun_client_receive(&c, f.last_tid, 10);
    msg_begin(&m, STUN_BINDING_RESPONSE, f.last_tid);
    stun_client_receive(&c, m.b, m.len);
    CHECK_EQ_INT(STUN_STEP_WAIT, c.slots[0].step);
    CHECK(f.socket_open);

    /* The right one is accepted. */
    msg_begin(&m, STUN_BINDING_RESPONSE, f.last_tid);
    msg_addr(&m, STUN_ATTR_MAPPED_ADDRESS, f.nat.mapped_ip, 40000);
    stun_client_receive(&c, m.b, m.len);
    CHECK_EQ_INT(STUN_STEP_ANSWER, c.slots[0].step);
    CHECK(!f.socket_open);
    /* A duplicate no longer matches. */
    stun_client_receive(&c, m.b, m.len);
    CHECK_EQ_INT(1, f.closes);
}

static void test_slots_and_limits(void)
{
    struct fake f;
    struct stun_client c;
    char host[40];

    fake_setup(&f, &c, 0);
    memset(host, 'a', 33);
    host[33] = '\0';
    CHECK_EQ_INT(STUN_ERR_HOST_TOO_LONG, stun_client_request(&c, host, 1, f_done, &f));
    host[32] = '\0';
    CHECK_EQ_INT(1, stun_client_request(&c, host, 1, f_done, &f));   /* 32 characters fit */
    for (int i = 2; i <= 5; ++i) {
        CHECK_EQ_INT(i, stun_client_request(&c, "h", 1, f_done, &f));
    }
    CHECK_EQ_INT(STUN_ERR_NO_SLOT, stun_client_request(&c, "h", 1, f_done, &f));
}

static void test_single_socket_shared_by_requests(void)
{
    struct fake f;
    struct stun_client c;

    fake_setup(&f, &c, 0);
    f.nat.answers_plain = f.nat.answers_both = true;
    for (int i = 0; i < 3; ++i) {
        CHECK(stun_client_request(&c, "h", (uint16_t)(13000 + i), f_done, &f) > 0);
    }
    for (int t = 0; t < 60 && f.done_count < 3; ++t) {
        tick(&f);
        CHECK(f.opens - f.closes <= 1);        /* never two sockets */
    }
    CHECK_EQ_INT(3, f.done_count);
    CHECK_EQ_INT(STUN_NAT_FULL_CONE, f.done_type[0]);
    CHECK_EQ_INT(f.opens, f.closes);
}

static void test_dns_and_open_failures(void)
{
    struct fake f;
    struct stun_client c;

    /* Resolver never gets idle: the request is dropped after 10 s without a callback. */
    fake_setup(&f, &c, 0);
    f.dns_busy_forever = true;
    (void)start_one(&f, &c);
    for (int t = 0; t < 120; ++t) {
        tick(&f);
    }
    CHECK_EQ_INT(0, f.done_count);
    CHECK(c.slots[0].test == STUN_TEST_NONE);
    CHECK_EQ_INT(0, f.sent_count);

    /* Lookup fails: the query is repeated every tick, then dropped silently. */
    fake_setup(&f, &c, 0);
    f.dns_known = false;
    (void)start_one(&f, &c);
    for (int t = 0; t < 120; ++t) {
        tick(&f);
    }
    CHECK(f.dns_requests > 50);
    CHECK_EQ_INT(0, f.done_count);

    /* Socket cannot be created: retried every tick until the 10 s budget ends. */
    fake_setup(&f, &c, 0);
    f.open_fails = true;
    (void)start_one(&f, &c);
    for (int t = 0; t < 120; ++t) {
        tick(&f);
    }
    CHECK_EQ_INT(0, f.done_count);
    CHECK_EQ_INT(0, f.sent_count);
}

static void test_debug_logging_levels(void)
{
    struct fake f;
    struct stun_client c;

    fake_setup(&f, &c, 0);
    f.nat.answers_plain = f.nat.answers_both = true;
    (void)start_one(&f, &c);
    run(&f, 30);
    CHECK_EQ_STR("", f.printed);              /* silent at debug level 0 */

    fake_setup(&f, &c, 1);
    f.nat.answers_plain = f.nat.answers_both = true;
    (void)start_one(&f, &c);
    run(&f, 30);
    CHECK(strstr(f.printed, "stun: local socket 192.168.1.10 port 13000\nstun: binding request\n") != NULL);
    CHECK(strstr(f.printed, "stun: test step 0 -> 1\n") != NULL);
    CHECK(strstr(f.printed, "stun: received message type 0101, length ") != NULL);
    CHECK(strstr(f.printed, "stun: mapped address: family 1, port ") != NULL);
    CHECK(strstr(f.printed, "stun: request bytes: ") == NULL);   /* the hex dumps need level 3 */

    fake_setup(&f, &c, 3);
    f.nat.answers_plain = f.nat.answers_both = true;
    (void)start_one(&f, &c);
    run(&f, 30);
    CHECK(strstr(f.printed, "stun: request bytes: 00 01 00 00 ") != NULL);
    CHECK(strstr(f.printed, "stun: received bytes: 01 01 ") != NULL);
}

/* ---- endpoints ---- */

struct ep_fake {
    struct fake f;
    struct stun_client c;
    struct stun_endpoints e;
};

static void test_endpoints_publish_ports(void)
{
    static struct ep_fake x;
    char scratch[STUN_NAT_NAME_MAX];

    fake_setup(&x.f, &x.c, 0);
    x.f.nat.answers_plain = x.f.nat.answers_both = true;
    memset(&x.e, 0, sizeof x.e);
    x.e.sip_port = 13000;
    x.e.audio_port = 13001;
    x.e.cmd_port = 13002;
    stun_endpoints_start(&x.e, &x.c, "stun.example.org", 13000, 13001, 13002);
    CHECK_EQ_INT(1, x.e.sip_id);
    CHECK_EQ_INT(2, x.e.audio_id);
    CHECK_EQ_INT(3, x.e.cmd_id);
    CHECK(!stun_endpoints_done(&x.e));
    for (int t = 0; t < 80 && !stun_endpoints_done(&x.e); ++t) {
        stun_client_tick(&x.c);
        if (x.f.have_pending) {
            x.f.have_pending = false;
            stun_client_receive(&x.c, x.f.pending.b, x.f.pending.len);
        }
    }
    CHECK(stun_endpoints_done(&x.e));
    CHECK_EQ_INT(STUN_NAT_FULL_CONE, x.e.nat_type);
    CHECK_EQ_STR("203.0.113.5", x.e.extern_ip);
    CHECK_EQ_INT(40000, x.e.sip_port);
    CHECK_EQ_INT(40000, x.e.audio_port);
    CHECK_EQ_INT(40000, x.e.cmd_port);
    CHECK_EQ_STR("Full cone NAT", stun_nat_type_name(x.e.nat_type, scratch));
}

static void test_endpoints_disabled_and_blocked(void)
{
    static struct ep_fake x;

    /* Empty server: nothing is sent, everything counts as done, ports stay as configured. */
    fake_setup(&x.f, &x.c, 0);
    memset(&x.e, 0, sizeof x.e);
    x.e.sip_port = 13000;
    stun_endpoints_start(&x.e, &x.c, "", 13000, 13001, 13002);
    CHECK(stun_endpoints_done(&x.e));
    CHECK_EQ_INT(-1, x.e.sip_id);
    CHECK_EQ_INT(13000, x.e.sip_port);
    stun_client_tick(&x.c);
    CHECK_EQ_INT(0, x.f.sent_count);

    /* UDP blocked: ports are left alone and the done bits are never set. */
    fake_setup(&x.f, &x.c, 0);
    memset(&x.e, 0, sizeof x.e);
    x.e.sip_port = 13000;
    x.e.extern_ip[0] = '\0';
    stun_endpoints_start(&x.e, &x.c, "stun.example.org", 13000, 13001, 13002);
    for (int t = 0; t < 500; ++t) {
        stun_client_tick(&x.c);
    }
    CHECK_EQ_INT(STUN_NAT_UDP_BLOCKED, x.e.nat_type);
    CHECK_EQ_INT(0, x.e.done);
    CHECK(!stun_endpoints_done(&x.e));
    CHECK_EQ_INT(13000, x.e.sip_port);
    CHECK_EQ_STR("", x.e.extern_ip);
}

static void test_endpoints_request_failure(void)
{
    static struct ep_fake x;
    char host[40];

    fake_setup(&x.f, &x.c, 0);
    memset(&x.e, 0, sizeof x.e);
    memset(host, 'a', 39);
    host[39] = '\0';
    stun_endpoints_start(&x.e, &x.c, host, 1, 2, 3);
    CHECK_EQ_INT(STUN_ERR_HOST_TOO_LONG, x.e.sip_id);
    CHECK_EQ_INT(STUN_ERR_HOST_TOO_LONG, x.e.cmd_id);
    CHECK(!stun_endpoints_done(&x.e));
}

int main(void)
{
    RUN(test_constants_and_names);
    RUN(test_build_request);
    RUN(test_tid_matches_reference_recipe);
    RUN(test_parse_full_response);
    RUN(test_parse_attribute_limits);
    RUN(test_parse_rejects);
    RUN(test_no_nat_open_internet);
    RUN(test_symmetric_firewall);
    RUN(test_full_cone);
    RUN(test_restricted_variants);
    RUN(test_symmetric_nat_and_unknown);
    RUN(test_udp_blocked_and_resend_schedule);
    RUN(test_ignored_responses);
    RUN(test_slots_and_limits);
    RUN(test_single_socket_shared_by_requests);
    RUN(test_dns_and_open_failures);
    RUN(test_debug_logging_levels);
    RUN(test_endpoints_publish_ports);
    RUN(test_endpoints_disabled_and_blocked);
    RUN(test_endpoints_request_failure);
    return test_report("stun");
}
