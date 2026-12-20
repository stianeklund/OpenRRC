/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Application wiring of the STUN service: the NAT test runs against a fake network interface and is answered
 * like a server on the open internet (mapped address = local address). */
#include <string.h>

#include "app/app_stun.h"
#include "test.h"

enum { SERVER_PORT = STUN_PORT, MAX_SENT = 16 };

struct fake_net {
    uint8_t local_ip[4];
    unsigned open_port;
    bool socket_is_open;
    unsigned opens, closes;
    struct { uint8_t ip[4]; uint16_t port; uint8_t data[STUN_REQUEST_MAX]; size_t len; unsigned bound_port; } sent[MAX_SENT];
    unsigned sent_count;
    unsigned dns_requests;
    bool dns_known;
};

static bool n_addr(void *c, uint8_t ip[4]) { memcpy(ip, ((struct fake_net *)c)->local_ip, 4); return true; }
static bool n_open(void *c, enum platform_socket s, uint16_t port, uint8_t tos)
{
    struct fake_net *f = c;

    (void)tos;
    CHECK_EQ_INT(PLATFORM_SOCKET_STUN, s);
    f->socket_is_open = true;
    f->open_port = port;
    ++f->opens;
    return true;
}
static void n_close(void *c, enum platform_socket s)
{
    struct fake_net *f = c;

    CHECK_EQ_INT(PLATFORM_SOCKET_STUN, s);
    f->socket_is_open = false;
    ++f->closes;
}
static bool n_send(void *c, enum platform_socket s, const uint8_t ip[4], uint16_t port, const uint8_t *d, size_t n)
{
    struct fake_net *f = c;

    CHECK_EQ_INT(PLATFORM_SOCKET_STUN, s);
    CHECK(f->socket_is_open);
    if (f->sent_count < MAX_SENT && n <= STUN_REQUEST_MAX) {
        memcpy(f->sent[f->sent_count].ip, ip, 4);
        f->sent[f->sent_count].port = port;
        memcpy(f->sent[f->sent_count].data, d, n);
        f->sent[f->sent_count].len = n;
        f->sent[f->sent_count].bound_port = f->open_port;
        ++f->sent_count;
    }
    return true;
}
static void n_dnsreq(void *c, const char *h) { (void)h; ++((struct fake_net *)c)->dns_requests; }
static bool n_dnsres(void *c, uint8_t ip[4])
{
    const struct fake_net *f = c;

    if (!f->dns_known)
        return false;
    ip[0] = 192; ip[1] = 0; ip[2] = 2; ip[3] = 9;
    return true;
}

static void build(struct platform_net_hal *h, struct fake_net *f)
{
    memset(h, 0, sizeof *h);
    h->ctx = f;
    h->local_address = n_addr;
    h->udp_open = n_open;
    h->udp_close = n_close;
    h->udp_send = n_send;
    h->dns_request = n_dnsreq;
    h->dns_result = n_dnsres;
}

/* Answer the request in `req` as an open-internet server: MAPPED-ADDRESS = the local address and the bound port. */
static void answer(struct app_stun *s, const struct fake_net *f, unsigned index)
{
    uint8_t r[STUN_HEADER_LEN + 12];
    const uint16_t port = (uint16_t)f->sent[index].bound_port;

    memset(r, 0, sizeof r);
    r[0] = 0x01; r[1] = 0x01; r[3] = 12;
    memcpy(&r[4], &f->sent[index].data[4], STUN_TID_LEN);
    r[20] = 0; r[21] = 1; r[23] = 8;
    r[25] = 1;
    r[26] = (uint8_t)(port >> 8); r[27] = (uint8_t)port;
    memcpy(&r[28], f->local_ip, 4);
    app_stun_receive(s, r, sizeof r);
}

static void run_open_internet(struct app_stun *s, struct fake_net *f, unsigned ticks)
{
    unsigned answered = 0;

    for (unsigned t = 0; t < ticks && !app_stun_complete(s); ++t) {
        app_stun_tick(s);
        while (answered < f->sent_count)
            answer(s, f, answered++);
    }
}

static uint32_t counter;

static void new_net(struct platform_net_hal *net, struct fake_net *f)
{
    memset(f, 0, sizeof *f);
    f->local_ip[0] = 10;
    f->local_ip[3] = 7;
    build(net, f);
}

static void empty_server_completes_at_once(void)
{
    struct fake_net f;
    struct platform_net_hal net;
    struct app_stun s;

    new_net(&net, &f);
    app_stun_init(&s, &net, &(struct platform_system_hal){0}, &counter, 0);
    CHECK(!app_stun_complete(&s));
    app_stun_start(&s, "", 13000, 13001, 13002);
    CHECK(app_stun_complete(&s));
    app_stun_tick(&s);
    CHECK_EQ_INT(0, f.sent_count);
    CHECK_EQ_INT(0, f.opens);
}

static void three_ports_are_tested_in_order(void)
{
    struct fake_net f;
    struct platform_net_hal net;
    struct app_stun s;

    new_net(&net, &f);
    app_stun_init(&s, &net, &(struct platform_system_hal){0}, &counter, 0);
    app_stun_start(&s, "192.0.2.9", 13000, 13001, 13002);
    CHECK(!app_stun_complete(&s));
    run_open_internet(&s, &f, 2000);
    CHECK(app_stun_complete(&s));
    CHECK_EQ_INT(0, s.endpoints.nat_type);
    CHECK_EQ_INT(13000, s.endpoints.sip_port);
    CHECK_EQ_INT(13001, s.endpoints.audio_port);
    CHECK_EQ_INT(13002, s.endpoints.cmd_port);
    CHECK(strcmp(s.endpoints.extern_ip, "10.0.0.7") == 0);
    {
        const struct app_stun_result r = app_stun_result(&s);

        CHECK_EQ_INT(0, r.nat_type);
        CHECK_EQ_INT(13000, r.sip_port);
        CHECK_EQ_INT(13001, r.audio_port);
        CHECK_EQ_INT(13002, r.cmd_port);
    }
    CHECK(f.sent_count >= 6);
    CHECK_EQ_INT(13000, f.sent[0].bound_port);
    CHECK_EQ_INT(SERVER_PORT, f.sent[0].port);
    CHECK(!f.socket_is_open);
    CHECK_EQ_INT(f.opens, f.closes);
}

static void unreachable_server_never_completes(void)
{
    struct fake_net f;
    struct platform_net_hal net;
    struct app_stun s;

    new_net(&net, &f);
    app_stun_init(&s, &net, &(struct platform_system_hal){0}, &counter, 0);
    app_stun_start(&s, "192.0.2.9", 13000, 13001, 13002);
    for (unsigned t = 0; t < 5000; ++t)
        app_stun_tick(&s);
    CHECK(!app_stun_complete(&s));
    CHECK(!f.socket_is_open);
}

static void host_name_waits_for_the_resolver(void)
{
    struct fake_net f;
    struct platform_net_hal net;
    struct app_stun s;

    new_net(&net, &f);
    app_stun_init(&s, &net, &(struct platform_system_hal){0}, &counter, 0);
    app_stun_start(&s, "stun.example.net", 13000, 13001, 13002);
    for (unsigned t = 0; t < 10; ++t)
        app_stun_tick(&s);
    CHECK(f.dns_requests > 0);
    CHECK_EQ_INT(0, f.sent_count);
    f.dns_known = true;
    run_open_internet(&s, &f, 2000);
    CHECK(app_stun_complete(&s));
}

int main(void)
{
    RUN(empty_server_completes_at_once);
    RUN(three_ports_are_tested_in_order);
    RUN(unreachable_server_never_completes);
    RUN(host_name_waits_for_the_resolver);
    return test_report("app_stun");
}
