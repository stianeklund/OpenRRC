/* SPDX-License-Identifier: GPL-3.0-or-later */
/* lwIP adapter (src/port/lpc2387/port_lwip.c) against the fake raw API in test/port_fake/lwip. */
#include <stdint.h>
#include <string.h>

#include "port/lpc2387/port_lwip.h"
#include "lwip/fake.h"
#include "test.h"

#define IP(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24) /* wire order in a LE word */

struct env_log {
    unsigned frames;
    size_t frame_len;
    uint8_t frame[FAKE_LWIP_DATA_MAX];
    unsigned delivered;
    enum platform_socket socket;
    uint8_t src[4];
    uint16_t src_port;
    size_t len;
    uint8_t data[FAKE_LWIP_DATA_MAX];
};

static struct env_log g_log;

static bool env_tx_begin(void *ctx, size_t len)
{
    (void)ctx;
    (void)len;
    g_log.frame_len = 0;
    return true;
}

static void env_tx_write(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    memcpy(&g_log.frame[g_log.frame_len], data, len);
    g_log.frame_len += len;
}

static void env_tx_commit(void *ctx)
{
    (void)ctx;
    ++g_log.frames;
}

static void env_deliver(void *ctx, enum platform_socket s, const uint8_t src[4], uint16_t src_port, const uint8_t *d, size_t len)
{
    (void)ctx;
    ++g_log.delivered;
    g_log.socket = s;
    memcpy(g_log.src, src, 4);
    g_log.src_port = src_port;
    g_log.len = len;
    memcpy(g_log.data, d, len);
}

static const struct net_stack_ops *start(bool dhcp)
{
    const struct port_lwip_env env = { NULL, env_tx_begin, env_tx_write, env_tx_commit, env_deliver, NULL };
    const struct net_stack_ops *ops;
    struct platform_net_params p = { .mac = { 2, 0, 0, 0, 0, 1 }, .ip = { 192, 168, 1, 50 }, .netmask = { 255, 255, 255, 0 },
                                     .gateway = { 192, 168, 1, 1 }, .dns = { 192, 168, 1, 1 }, .dhcp = dhcp };

    fake_lwip_reset();
    memset(&g_log, 0, sizeof g_log);
    ops = port_lwip_ops(&env);
    CHECK(ops->init(ops->ctx, &p));
    ops->configure(ops->ctx, &p);
    return ops;
}

static void test_static_address(void)
{
    const struct net_stack_ops *ops = start(false);
    uint8_t ip[4];

    CHECK(ops->netif_up(ops->ctx));
    CHECK(ops->address(ops->ctx, ip));
    CHECK(memcmp(ip, (uint8_t[]){ 192, 168, 1, 50 }, 4) == 0);
    CHECK_EQ_INT(1, fake_lwip.default_calls);
    CHECK(memcmp(fake_lwip.netif->hwaddr, (uint8_t[]){ 2, 0, 0, 0, 0, 1 }, 6) == 0);
    CHECK_EQ_INT(6, fake_lwip.netif->hwaddr_len);
}

static void test_dhcp_has_no_address_until_leased(void)
{
    const struct net_stack_ops *ops = start(true);
    uint8_t ip[4];

    /* The DHCP branch adds the netif without setting it up (only the static branch does); lwIP's
     * dhcp_bind brings it up with the lease. Until then the unit is not "up" for the link-start logic. */
    CHECK(!ops->netif_up(ops->ctx));
    CHECK(!ops->address(ops->ctx, ip));
    ops->start_dhcp(ops->ctx);
    CHECK_EQ_INT(1, fake_lwip.dhcp_starts);
    CHECK(!ops->netif_up(ops->ctx));
    fake_lwip.netif->ip_addr.addr = IP(10, 0, 0, 7);
    netif_set_up(fake_lwip.netif);      /* what dhcp_bind does */
    CHECK(ops->netif_up(ops->ctx));
    CHECK(ops->address(ops->ctx, ip));
    CHECK_EQ_INT(7, ip[3]);
}

static void test_netif_add_failure(void)
{
    const struct port_lwip_env env = { NULL, env_tx_begin, env_tx_write, env_tx_commit, env_deliver, NULL };
    const struct net_stack_ops *ops;
    struct platform_net_params p = { .dhcp = true };
    uint8_t ip[4];

    fake_lwip_reset();
    fake_lwip.netif_add_fails = 1;
    ops = port_lwip_ops(&env);
    CHECK(ops->init(ops->ctx, &p));
    ops->configure(ops->ctx, &p);
    ops->start_dhcp(ops->ctx);
    CHECK(!ops->netif_up(ops->ctx));
    CHECK(!ops->address(ops->ctx, ip));
    CHECK_EQ_INT(0, fake_lwip.dhcp_starts);
    CHECK(!ops->udp_open(ops->ctx, PLATFORM_SOCKET_STUN, 5060, 0));
}

static void test_timer_cadence(void)
{
    const struct net_stack_ops *ops = start(false);

    for (int i = 0; i < 600; ++i)
        ops->tick_100ms(ops->ctx);
    CHECK_EQ_INT(120, fake_lwip.dhcp_fine);    /* 500 ms */
    CHECK_EQ_INT(300, fake_lwip.tcp_tmrs);     /* 200 ms */
    CHECK_EQ_INT(12, fake_lwip.arp_tmrs);      /* 5 s */
    CHECK_EQ_INT(1, fake_lwip.dhcp_coarse);    /* 60 s */
}

static void test_input_frames(void)
{
    const struct net_stack_ops *ops = start(false);
    uint8_t frame[1514];

    for (size_t i = 0; i < sizeof frame; ++i)
        frame[i] = (uint8_t)i;
    ops->input(ops->ctx, frame, sizeof frame, ETH_ETHERTYPE_IPV4);
    CHECK_EQ_INT(1, fake_lwip.ip_inputs);
    CHECK_EQ_INT(1, fake_lwip.ip_hooks);
    CHECK_EQ_INT(sizeof frame - 14, fake_lwip.ip_input_len);   /* Ethernet header stripped, chain of 4 pbufs */
    CHECK_EQ_INT(14, fake_lwip.ip_input_first[0]);
    ops->input(ops->ctx, frame, 60, ETH_ETHERTYPE_ARP);
    CHECK_EQ_INT(1, fake_lwip.arp_inputs);
    ops->input(ops->ctx, frame, 60, ETH_ETHERTYPE_OTHER);
    ops->input(ops->ctx, frame, 8, ETH_ETHERTYPE_IPV4);        /* shorter than an Ethernet header: ignored */
    CHECK_EQ_INT(1, fake_lwip.ip_inputs);
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);
}

static void test_link_output_flattens_chain(void)
{
    const struct net_stack_ops *ops = start(false);
    struct pbuf *p = pbuf_alloc(PBUF_RAW, 900, PBUF_POOL);

    for (struct pbuf *q = p; q != NULL; q = q->next)
        memset(q->payload, q == p ? 0xa1 : 0xb2, q->len);
    CHECK(fake_lwip.netif->linkoutput(fake_lwip.netif, p) == ERR_OK);
    CHECK_EQ_INT(1, g_log.frames);
    CHECK_EQ_INT(900, g_log.frame_len);
    CHECK_EQ_INT(0xa1, g_log.frame[0]);
    CHECK_EQ_INT(0xb2, g_log.frame[899]);
    CHECK_EQ_INT(3, pbuf_free(p));
    (void)ops;
}

static void test_udp_send_receive(void)
{
    const struct net_stack_ops *ops = start(false);
    const uint8_t hello[] = "INVITE";
    const uint8_t peer[4] = { 10, 1, 2, 3 };

    CHECK(ops->udp_open(ops->ctx, PLATFORM_SOCKET_SIP, 13000, 0xb8));
    CHECK_EQ_INT(0xb8, fake_lwip.head->tos);
    CHECK(ops->udp_send(ops->ctx, PLATFORM_SOCKET_SIP, peer, 5060, hello, sizeof hello));
    CHECK_EQ_INT(1, fake_lwip.sent_count);
    CHECK_EQ_INT(13000, fake_lwip.sent[0].local_port);
    CHECK_EQ_INT(5060, fake_lwip.sent[0].dst_port);
    CHECK(fake_lwip.sent[0].dst == IP(10, 1, 2, 3));
    CHECK(memcmp(fake_lwip.sent[0].data, hello, sizeof hello) == 0);
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);

    CHECK(fake_lwip_udp_input(IP(192, 168, 1, 50), 13000, IP(10, 1, 2, 3), 5060, hello, sizeof hello));
    CHECK_EQ_INT(1, g_log.delivered);
    CHECK_EQ_INT(PLATFORM_SOCKET_SIP, g_log.socket);
    CHECK(memcmp(g_log.src, peer, 4) == 0);
    CHECK_EQ_INT(5060, g_log.src_port);
    CHECK_EQ_INT(sizeof hello, g_log.len);
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);          /* the callback frees the pbuf itself */

    /* A datagram bigger than the copy buffer is dropped and freed. */
    {
        static uint8_t big[1600];
        CHECK(fake_lwip_udp_input(IP(192, 168, 1, 50), 13000, IP(10, 1, 2, 3), 5060, big, sizeof big));
        CHECK_EQ_INT(1, g_log.delivered);
        CHECK_EQ_INT(0, fake_lwip.live_pbufs);
    }

    /* Reopening replaces the pcb, closing removes it; sending on a closed socket fails. */
    CHECK(ops->udp_open(ops->ctx, PLATFORM_SOCKET_SIP, 13000, 0));
    CHECK_EQ_INT(1, fake_lwip.live_pcbs);
    ops->udp_close(ops->ctx, PLATFORM_SOCKET_SIP);
    CHECK_EQ_INT(0, fake_lwip.live_pcbs);
    CHECK(!ops->udp_send(ops->ctx, PLATFORM_SOCKET_SIP, peer, 5060, hello, sizeof hello));
    CHECK(!ops->udp_open(ops->ctx, PLATFORM_SOCKET_COUNT, 1, 0));
}

static void test_send_error_is_reported(void)
{
    const struct net_stack_ops *ops = start(false);
    const uint8_t peer[4] = { 10, 1, 2, 3 };

    CHECK(ops->udp_open(ops->ctx, PLATFORM_SOCKET_RTP, 13001, 0));
    fake_lwip.sendto_error = ERR_MEM;
    CHECK(!ops->udp_send(ops->ctx, PLATFORM_SOCKET_RTP, peer, 1, peer, 4));
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);
}

static void test_broadcast(void)
{
    const struct net_stack_ops *ops = start(false);
    const uint8_t d[] = { 1, 2 };

    CHECK(!ops->udp_broadcast(ops->ctx, PLATFORM_SOCKET_DISCOVERY, d, sizeof d, 12999));   /* not open */
    CHECK(ops->udp_open(ops->ctx, PLATFORM_SOCKET_DISCOVERY, 12999, 0));
    CHECK(ops->udp_broadcast(ops->ctx, PLATFORM_SOCKET_DISCOVERY, d, sizeof d, 12999));
    CHECK(fake_lwip.sent[0].dst == 0xffffffffu);
    CHECK_EQ_INT(12999, fake_lwip.sent[0].dst_port);
}

/* The STUN socket binds the unit's own address and wins over the SIP/RTP/CMD pcb on the same port. */
static void test_stun_wins_on_same_port(void)
{
    const struct net_stack_ops *ops = start(true);
    const uint8_t srv[4] = { 1, 2, 3, 4 };
    const uint8_t reply[] = { 0x01, 0x01, 0, 0 };
    uint8_t ip[4];

    ops->start_dhcp(ops->ctx);
    CHECK(ops->udp_open(ops->ctx, PLATFORM_SOCKET_SIP, 13000, 0));
    CHECK(!ops->udp_open(ops->ctx, PLATFORM_SOCKET_STUN, 13000, 0));      /* no address yet: STUN cannot bind */
    fake_lwip.netif->ip_addr.addr = IP(192, 168, 1, 50);
    CHECK(ops->address(ops->ctx, ip));
    CHECK(ops->udp_open(ops->ctx, PLATFORM_SOCKET_STUN, 13000, 0));
    CHECK(fake_lwip.head->local_ip.addr == IP(192, 168, 1, 50));          /* own address, not ANY */

    CHECK(ops->udp_send(ops->ctx, PLATFORM_SOCKET_STUN, srv, 3478, reply, sizeof reply));
    CHECK_EQ_INT(3478, fake_lwip.sent[0].dst_port);
    CHECK_EQ_INT(13000, fake_lwip.sent[0].local_port);

    CHECK(fake_lwip_udp_input(IP(192, 168, 1, 50), 13000, IP(1, 2, 3, 4), 3478, reply, sizeof reply));
    CHECK_EQ_INT(1, g_log.delivered);
    CHECK_EQ_INT(PLATFORM_SOCKET_STUN, g_log.socket);

    /* Closing the STUN socket gives the port back to the SIP socket. */
    ops->udp_close(ops->ctx, PLATFORM_SOCKET_STUN);
    CHECK(fake_lwip_udp_input(IP(192, 168, 1, 50), 13000, IP(1, 2, 3, 4), 5060, reply, sizeof reply));
    CHECK_EQ_INT(2, g_log.delivered);
    CHECK_EQ_INT(PLATFORM_SOCKET_SIP, g_log.socket);
}

/* Even when a stack matches the wildcard pcb first (STUN opened before SIP, SIP at the list head), the server's reply is routed to STUN. */
static void test_stun_reply_not_stolen_by_wildcard_pcb(void)
{
    const struct net_stack_ops *ops = start(false);
    const uint8_t reply[] = { 0x01, 0x01, 0, 0 };

    CHECK(ops->udp_open(ops->ctx, PLATFORM_SOCKET_STUN, 13000, 0));
    CHECK(ops->udp_open(ops->ctx, PLATFORM_SOCKET_SIP, 13000, 0));
    CHECK(fake_lwip_udp_input(IP(192, 168, 1, 50), 13000, IP(1, 2, 3, 4), 3478, reply, sizeof reply));
    CHECK_EQ_INT(PLATFORM_SOCKET_STUN, g_log.socket);
    CHECK(fake_lwip_udp_input(IP(192, 168, 1, 50), 13000, IP(1, 2, 3, 4), 5060, reply, sizeof reply));
    CHECK_EQ_INT(PLATFORM_SOCKET_SIP, g_log.socket);
}

static void test_dns_server_from_dhcp(void)
{
    const struct port_lwip_env env = { NULL, env_tx_begin, env_tx_write, env_tx_commit, env_deliver, NULL };
    struct dhcp lease = { .dns_count = 1, .offered_dns_addr = { { 0 } } };
    struct platform_net_params p = { .mac = { 2, 0, 0, 0, 0, 1 }, .dhcp = true };
    const struct net_stack_ops *ops;

    fake_lwip_reset();
    memset(&g_log, 0, sizeof g_log);
    ops = port_lwip_ops(&env);
    CHECK(ops->init(ops->ctx, &p));
    ops->configure(ops->ctx, &p);
    lease.offered_dns_addr[0].addr = IP(10, 0, 0, 2);
    fake_lwip.netif->dhcp = &lease;
    fake_lwip.netif->ip_addr.addr = IP(10, 0, 0, 9);
    ops->dns_request(ops->ctx, "sip.example.org");
    ops->tick_100ms(ops->ctx);
    port_lwip_dns_tick();   /* the resolver has its own 100 ms slot */
    CHECK_EQ_INT(1, fake_lwip.sent_count);
    CHECK(fake_lwip.sent[0].dst == IP(10, 0, 0, 2));
}

static void test_dhcp_dns_overrides_static_dns_and_dns_lookup(void)
{
    const struct port_lwip_env env = { NULL, env_tx_begin, env_tx_write, env_tx_commit, env_deliver, NULL };
    struct dhcp lease = { .dns_count = 1, .offered_dns_addr = { { 0 } } };
    struct platform_net_params p = {
        .mac = { 2, 0, 0, 0, 0, 1 },
        .dhcp = true,
        .dns = { 8, 8, 8, 8 },
    };
    const struct net_stack_ops *ops;
    uint8_t out[4] = { 0 };
    const uint8_t reply_a[] = { 93, 184, 216, 34 };
    uint8_t dns_resp[64];
    size_t n = 0;

    fake_lwip_reset();
    memset(&g_log, 0, sizeof g_log);
    ops = port_lwip_ops(&env);
    CHECK(ops->init(ops->ctx, &p));
    ops->configure(ops->ctx, &p);
    lease.offered_dns_addr[0].addr = IP(10, 0, 0, 2);
    fake_lwip.netif->dhcp = &lease;
    fake_lwip.netif->ip_addr.addr = IP(10, 0, 0, 9);

    CHECK(ops->dns_idle(ops->ctx));
    ops->dns_request(ops->ctx, "sip.example.org");
    CHECK(!ops->dns_idle(ops->ctx));
    ops->tick_100ms(ops->ctx);
    port_lwip_dns_tick();
    CHECK_EQ_INT(1, fake_lwip.sent_count);
    CHECK(fake_lwip.sent[0].dst == IP(10, 0, 0, 2));

    /* Feed an A-record DNS reply matching the outgoing query id. */
    memset(dns_resp, 0, sizeof dns_resp);
    dns_resp[0] = fake_lwip.sent[0].data[0];
    dns_resp[1] = fake_lwip.sent[0].data[1];
    dns_resp[2] = 0x81;
    dns_resp[3] = 0x80;
    dns_resp[5] = 1; /* qdcount = 1 */
    dns_resp[7] = 1; /* ancount = 1 */
    n = 12;
    /* Copy QNAME + QTYPE + QCLASS from the transmitted query */
    while (n < fake_lwip.sent[0].len && n < sizeof dns_resp - 16) {
        dns_resp[n] = fake_lwip.sent[0].data[n];
        n++;
    }
    dns_resp[n++] = 0xc0;
    dns_resp[n++] = 0x0c;
    dns_resp[n++] = 0x00;
    dns_resp[n++] = 0x01; /* TYPE A */
    dns_resp[n++] = 0x00;
    dns_resp[n++] = 0x01; /* CLASS IN */
    dns_resp[n++] = 0x00;
    dns_resp[n++] = 0x00;
    dns_resp[n++] = 0x00;
    dns_resp[n++] = 0x3c; /* TTL 60 */
    dns_resp[n++] = 0x00;
    dns_resp[n++] = 0x04; /* RDLENGTH 4 */
    memcpy(&dns_resp[n], reply_a, 4);
    n += 4;
    CHECK(fake_lwip_udp_input(IP(10, 0, 0, 9), fake_lwip.sent[0].local_port, IP(10, 0, 0, 2), 53, dns_resp, n));

    CHECK(ops->dns_idle(ops->ctx));
    CHECK(ops->dns_lookup(ops->ctx, "sip.example.org", out));
    CHECK(memcmp(out, reply_a, 4) == 0);
    CHECK(!ops->dns_lookup(ops->ctx, "other.example.org", out));
}

static void test_lease_reports_what_the_interface_uses(void)
{
    const struct port_lwip_env env = { NULL, env_tx_begin, env_tx_write, env_tx_commit, env_deliver, NULL };
    struct dhcp lease = { .dns_count = 1, .offered_dns_addr = { { 0 } } };
    struct platform_net_params p = { .mac = { 2, 0, 0, 0, 0, 1 }, .dhcp = true };
    const struct net_stack_ops *ops;
    struct platform_net_lease out;

    fake_lwip_reset();
    memset(&g_log, 0, sizeof g_log);
    ops = port_lwip_ops(&env);
    CHECK(!ops->lease(ops->ctx, &out));            /* no interface yet */
    CHECK(ops->init(ops->ctx, &p));
    ops->configure(ops->ctx, &p);
    lease.offered_dns_addr[0].addr = IP(10, 0, 0, 2);
    fake_lwip.netif->dhcp = &lease;
    fake_lwip.netif->netmask.addr = IP(255, 255, 0, 0);
    fake_lwip.netif->gw.addr = IP(10, 0, 0, 1);
    CHECK(ops->lease(ops->ctx, &out));
    CHECK(memcmp(out.netmask, (uint8_t[]){ 255, 255, 0, 0 }, 4) == 0);
    CHECK(memcmp(out.gateway, (uint8_t[]){ 10, 0, 0, 1 }, 4) == 0);
    CHECK(memcmp(out.dns, (uint8_t[]){ 10, 0, 0, 2 }, 4) == 0);
    CHECK(out.dns_leased);
}

static void test_lease_static_dns_is_not_leased(void)
{
    const struct net_stack_ops *ops = start(false);
    struct platform_net_lease out;

    CHECK(ops->lease(ops->ctx, &out));
    CHECK(memcmp(out.netmask, (uint8_t[]){ 255, 255, 255, 0 }, 4) == 0);
    CHECK(memcmp(out.dns, (uint8_t[]){ 192, 168, 1, 1 }, 4) == 0);
    CHECK(!out.dns_leased);
}

static void test_dns_lookup(void)
{
    const struct net_stack_ops *ops = start(false);
    uint8_t ip[4] = { 0 };
    uint8_t resp[FAKE_LWIP_DATA_MAX];
    size_t n;

    ops->dns_request(ops->ctx, "1.2.3.4");
    CHECK(ops->dns_result(ops->ctx, ip));
    CHECK_EQ_INT(4, ip[3]);
    CHECK_EQ_INT(0, fake_lwip.sent_count);

    ops->dns_request(ops->ctx, "sip.example.org");
    CHECK(!ops->dns_result(ops->ctx, ip));
    ops->tick_100ms(ops->ctx);
    port_lwip_dns_tick();
    CHECK_EQ_INT(1, fake_lwip.sent_count);
    CHECK_EQ_INT(53, fake_lwip.sent[0].dst_port);
    CHECK(fake_lwip.sent[0].dst == IP(192, 168, 1, 1));

    /* Answer: the query echoed with the response flag and one A record. */
    n = fake_lwip.sent[0].len;
    memcpy(resp, fake_lwip.sent[0].data, n);
    resp[2] = 0x81;
    resp[3] = 0x80;
    resp[6] = 0;
    resp[7] = 1;
    {
        const uint8_t rr[] = { 0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 9, 8, 7, 6 };

        memcpy(&resp[n], rr, sizeof rr);
        n += sizeof rr;
    }
    CHECK(fake_lwip_udp_input(IP(192, 168, 1, 50), fake_lwip.sent[0].local_port, IP(192, 168, 1, 1), 53, resp, n));
    CHECK_EQ_INT(0, g_log.delivered);               /* resolver traffic never reaches the application */
    CHECK(ops->dns_result(ops->ctx, ip));
    CHECK(memcmp(ip, (uint8_t[]){ 9, 8, 7, 6 }, 4) == 0);
    port_lwip_dns_tick();                           /* idle: the resolver closes its pcb */
    CHECK_EQ_INT(0, fake_lwip.live_pcbs);
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);
}

/* An IPv4 datagram with an ICMP message of `icmp_len` bytes; source 10.1.2.3. */
static size_t icmp_datagram(uint8_t *out, uint8_t type, uint16_t id, uint16_t seq, size_t icmp_len)
{
    memset(out, 0, 20 + icmp_len);
    out[0] = 0x45;
    out[9] = 1;
    out[12] = 10; out[13] = 1; out[14] = 2; out[15] = 3;
    out[20] = type;
    out[24] = (uint8_t)(id >> 8); out[25] = (uint8_t)id;
    out[26] = (uint8_t)(seq >> 8); out[27] = (uint8_t)seq;
    return 20 + icmp_len;
}

static void test_ping_endpoint_sends_and_receives_raw_icmp(void)
{
    const struct net_stack_ops *ops = start(false);
    const uint8_t target[4] = { 192, 168, 1, 1 };
    const uint8_t echo[40] = { 8, 0, 0, 0, 0xaf, 0xaf, 0, 1 };
    uint8_t datagram[20 + 40];
    const size_t n = icmp_datagram(datagram, 0, 0xafaf, 1, 40);

    CHECK(!ops->udp_send(ops->ctx, PLATFORM_SOCKET_PING, target, 0, echo, sizeof echo));   /* not open */
    CHECK(ops->udp_open(ops->ctx, PLATFORM_SOCKET_PING, 0, 0));
    CHECK_EQ_INT(1, fake_lwip.live_raw_pcbs);
    CHECK_EQ_INT(0, fake_lwip.live_pcbs);                    /* a raw pcb, not a UDP one */
    CHECK(ops->udp_send(ops->ctx, PLATFORM_SOCKET_PING, target, 0, echo, sizeof echo));
    CHECK_EQ_INT(1, fake_lwip.raw_sent_count);
    CHECK(fake_lwip.raw_sent[0].dst == IP(192, 168, 1, 1));
    CHECK_EQ_INT(40, fake_lwip.raw_sent[0].len);
    CHECK(memcmp(fake_lwip.raw_sent[0].data, echo, sizeof echo) == 0);
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);

    /* The whole datagram reaches the application with the source address and port 0; lwIP keeps it (not eaten). */
    CHECK_EQ_INT(0, fake_lwip_raw_input(1, datagram, n));
    CHECK_EQ_INT(1, g_log.delivered);
    CHECK_EQ_INT(PLATFORM_SOCKET_PING, g_log.socket);
    CHECK(memcmp(g_log.src, (uint8_t[]){ 10, 1, 2, 3 }, 4) == 0);
    CHECK_EQ_INT(0, g_log.src_port);
    CHECK_EQ_INT(n, g_log.len);
    CHECK(memcmp(g_log.data, datagram, n) == 0);
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);

    /* Other protocols never reach the callback. */
    CHECK_EQ_INT(0, fake_lwip_raw_input(17, datagram, n));
    CHECK_EQ_INT(1, g_log.delivered);

    fake_lwip.sendto_error = ERR_MEM;
    CHECK(!ops->udp_send(ops->ctx, PLATFORM_SOCKET_PING, target, 0, echo, sizeof echo));
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);

    ops->udp_close(ops->ctx, PLATFORM_SOCKET_PING);
    CHECK_EQ_INT(0, fake_lwip.live_raw_pcbs);
    CHECK_EQ_INT(0, fake_lwip_raw_input(1, datagram, n));
    CHECK_EQ_INT(1, g_log.delivered);
}

/* The probe runs in steps of 50 from 1: with an 18440-byte block free it stops after 18401. */
static void test_heap_max_block_probes_in_steps_of_50(void)
{
    fake_lwip_reset();
    fake_lwip.mem_largest = 18440;
    CHECK_EQ_INT(18401, (int)port_lwip_heap_max_block());
    CHECK_EQ_INT(0, fake_lwip.live_mem_blocks);
    fake_lwip.mem_largest = 0;
    CHECK_EQ_INT(1, (int)port_lwip_heap_max_block()); /* nothing fits: 1 */
}

static void test_ping_endpoint_creation_failure_and_reopen(void)
{
    const struct net_stack_ops *ops = start(false);

    fake_lwip.raw_new_fails = 1;
    CHECK(!ops->udp_open(ops->ctx, PLATFORM_SOCKET_PING, 0, 0));
    fake_lwip.raw_new_fails = 0;
    CHECK(ops->udp_open(ops->ctx, PLATFORM_SOCKET_PING, 0, 0));
    CHECK(ops->udp_open(ops->ctx, PLATFORM_SOCKET_PING, 0, 0));      /* reopening replaces the endpoint */
    CHECK_EQ_INT(1, fake_lwip.live_raw_pcbs);
}

static void test_oversized_icmp_datagram_is_cut_not_dropped(void)
{
    const struct net_stack_ops *ops = start(false);
    static uint8_t datagram[1600];
    const size_t n = icmp_datagram(datagram, 0, 0xafaf, 1, sizeof datagram - 20);

    CHECK(ops->udp_open(ops->ctx, PLATFORM_SOCKET_PING, 0, 0));
    CHECK_EQ_INT(0, fake_lwip_raw_input(1, datagram, n));
    CHECK_EQ_INT(1, g_log.delivered);
    CHECK_EQ_INT(1472, g_log.len);
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);
}

struct mem_reader {
    const uint8_t *buf;
};

static void read_mem_cb(void *ctx, size_t offset, uint8_t *dst, size_t n)
{
    const struct mem_reader *r = ctx;

    memcpy(dst, &r->buf[offset], n);
}

static unsigned g_releases;
static unsigned g_ip_inputs_at_release;
static void release_cb(void *ctx)
{
    (void)ctx;
    ++g_releases;
    g_ip_inputs_at_release = fake_lwip.ip_inputs;
}

static void test_input_rx_streaming(void)
{
    const struct net_stack_ops *ops = start(false);
    uint8_t frame[900];
    struct mem_reader r = { frame };

    for (size_t i = 0; i < sizeof frame; ++i)
        frame[i] = (uint8_t)(i ^ 0x33u);
    CHECK(ops->input_rx != NULL);
    g_releases = 0;
    g_ip_inputs_at_release = 99;
    ops->input_rx(ops->ctx, sizeof frame, ETH_ETHERTYPE_IPV4, read_mem_cb, release_cb, &r);
    CHECK_EQ_INT(1, fake_lwip.ip_inputs);
    CHECK_EQ_INT(1, g_releases);
    CHECK_EQ_INT(0, g_ip_inputs_at_release);     /* released before ip_input */
    CHECK_EQ_INT(sizeof frame - 14, fake_lwip.ip_input_len);
    CHECK_EQ_INT(frame[14], fake_lwip.ip_input_first[0]);
    CHECK_EQ_INT(0, fake_lwip.live_pbufs);
}

int main(void)
{
    RUN(test_static_address);
    RUN(test_dhcp_has_no_address_until_leased);
    RUN(test_netif_add_failure);
    RUN(test_timer_cadence);
    RUN(test_input_frames);
    RUN(test_input_rx_streaming);
    RUN(test_link_output_flattens_chain);
    RUN(test_udp_send_receive);
    RUN(test_send_error_is_reported);
    RUN(test_broadcast);
    RUN(test_stun_wins_on_same_port);
    RUN(test_stun_reply_not_stolen_by_wildcard_pcb);
    RUN(test_dns_lookup);
    RUN(test_dns_server_from_dhcp);
    RUN(test_dhcp_dns_overrides_static_dns_and_dns_lookup);
    RUN(test_lease_reports_what_the_interface_uses);
    RUN(test_lease_static_dns_is_not_leased);
    RUN(test_ping_endpoint_sends_and_receives_raw_icmp);
    RUN(test_ping_endpoint_creation_failure_and_reopen);
    RUN(test_heap_max_block_probes_in_steps_of_50);
    RUN(test_oversized_icmp_datagram_is_cut_not_dropped);
    return test_report("port_lwip");
}
