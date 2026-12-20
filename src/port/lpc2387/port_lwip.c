/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_lwip.h"
#include "port/lpc2387/port_lwip_tcp.h"

#include <string.h>

#include "lwip/dhcp.h"
#include "lwip/mem.h"
#include "lwip/memp.h"
#include "lwip/ip.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/raw.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "net/dns_client.h"
#include "net/dns_status.h"
#include "net/net_glue.h"
#include "netif/etharp.h"
#ifdef PORT_LWIP_MEMSTATS
#include "system/system_info.h"
#include "lwip/stats.h"
#endif

/* Periods in 100 ms ticks. */
enum {
    DHCP_FINE_TICKS = 5,
    TCP_TICKS = 2,
    ARP_TICKS = 50,
    DHCP_COARSE_TICKS = 600,
    ETH_HEADER_LEN = 14,
    RX_ALIGN_PAD = 2,                    /* hidden bytes in front of a received frame: the IP header then starts 4-byte aligned */
    DNS_SLOT = PLATFORM_SOCKET_COUNT,    /* the resolver's pcb follows the application's sockets */
    SLOT_COUNT = PLATFORM_SOCKET_COUNT + 1,
    STUN_SERVER_PORT = 3478,
    RX_MAX = 1472                        /* largest datagram any consumer takes (SIP, APP_SIP_RX_MAX); bigger ones are dropped */
};

struct slot {
    struct udp_pcb *pcb;
    unsigned index;
};

struct adapter {
    struct port_lwip_env env;
    struct slot slot[SLOT_COUNT];
    struct raw_pcb *icmp;                /* PLATFORM_SOCKET_PING: raw protocol 1 endpoint */
    struct netif netif;
    bool netif_added;
    bool link_up;
    uint8_t mac[6];
    uint8_t dns_server[4];
    unsigned ticks_fine, ticks_tcp, ticks_arp, ticks_coarse;
    struct dns_client dns;
    struct dns_status dns_status;       /* the minute self-check of the SIP contact name */
    char dns_host[DNS_NAME_MAX + 1];
    uint32_t rng;
    uint8_t rx[RX_MAX];
    struct net_stack_ops ops;
};

/* lwIP keeps its state in file-level variables, so there is exactly one adapter as well (in main RAM .bss; frames stream
 * directly to/from EMAC SRAM without an intermediate tx buffer). */
static struct adapter g_adapter;

static struct adapter *self(void *ctx) { return ctx; }

static struct ip_addr to_lwip(const uint8_t ip[4])
{
    struct ip_addr a;

    memcpy(&a.addr, ip, 4);          /* bytes in wire order == lwIP's network-order word, on any host endianness */
    return a;
}

static void from_lwip(const struct ip_addr *a, uint8_t ip[4]) { memcpy(ip, &a->addr, 4); }

/* ---- link layer ---- */

static err_t link_output(struct netif *netif, struct pbuf *p)
{
    struct adapter *a = netif->state;

    if (p->tot_len > NET_GLUE_FRAME_MAX)
        return ERR_BUF;
    if (!a->env.tx_begin(a->env.ctx, p->tot_len))
        return ERR_OK;
    for (const struct pbuf *q = p; q != NULL; q = q->next)
        a->env.tx_write(a->env.ctx, q->payload, q->len);
    a->env.tx_commit(a->env.ctx);
    return ERR_OK;
}

/* lwIP 1.2 declares netif->output as (netif, pbuf, ip) but etharp_output as (netif, ip, pbuf); the upstream ethernetif example wraps it the same way. */
static err_t netif_output_cb(struct netif *netif, struct pbuf *p, struct ip_addr *ipaddr)
{
    return etharp_output(netif, ipaddr, p);
}

static err_t netif_init_cb(struct netif *netif)
{
    const struct adapter *a = netif->state;

    netif->name[0] = 'e';
    netif->name[1] = 'n';
    netif->hwaddr_len = 6;
    memcpy(netif->hwaddr, a->mac, 6);
    netif->mtu = 1500;
    netif->flags = NETIF_FLAG_BROADCAST;
    netif->output = netif_output_cb;
    netif->linkoutput = link_output;
    return ERR_OK;
}

/* ---- net_stack_ops: interface ---- */

static bool op_init(void *ctx, const struct platform_net_params *p)
{
    struct adapter *a = self(ctx);

    mem_init();                                   /* lwIP 1.2 has no lwip_init(): the modules start one by one */
    memp_init();
    pbuf_init();
    etharp_init();
    netif_init();
    ip_init();
    udp_init();
    tcp_init();
    memcpy(a->mac, p->mac, 6);
    memcpy(a->dns_server, p->dns, 4);
    a->rng = 0x9e3779b9u ^ ((uint32_t)p->mac[2] << 24 | (uint32_t)p->mac[3] << 16 | (uint32_t)p->mac[4] << 8 | p->mac[5]);
    return true;
}

/* The netif exists from here on; with DHCP it starts with the all-zero triple and gets its address from start_dhcp.
 * Only the static configuration sets the netif up here: with DHCP lwIP's dhcp_bind does it
 * when the lease arrives (DHCP replies are accepted on a netif that is not up, ip_input), so "up" means "has an address". */
static void op_configure(void *ctx, const struct platform_net_params *p)
{
    struct adapter *a = self(ctx);
    static const uint8_t zero[4];
    struct ip_addr ip = to_lwip(p->dhcp ? zero : p->ip);
    struct ip_addr mask = to_lwip(p->dhcp ? zero : p->netmask);
    struct ip_addr gw = to_lwip(p->dhcp ? zero : p->gateway);

    memcpy(a->dns_server, p->dns, 4);
    if (netif_add(&a->netif, &ip, &mask, &gw, a, netif_init_cb, ip_input) == NULL) {
        a->netif_added = false;
        return;
    }
    a->netif_added = true;
    netif_set_default(&a->netif);
    if (!p->dhcp)
        netif_set_up(&a->netif);
}

static void op_start_dhcp(void *ctx)
{
    struct adapter *a = self(ctx);

    if (a->netif_added)
        (void)dhcp_start(&a->netif);
}

/* Frames are copied into a pbuf chain whose first RX_ALIGN_PAD bytes are hidden, so the IP header lands 4-byte aligned (ARM7 has no
 * unaligned loads). For transmit the same effect comes from PBUF_LINK_HLEN = 16 in lwipopts.h. */
static void op_input_rx(void *ctx, size_t len, enum eth_ethertype_class kind,
                        void (*read)(void *read_ctx, size_t offset, uint8_t *dst, size_t n),
                        void (*release)(void *read_ctx), void *read_ctx)
{
    struct adapter *a = self(ctx);
    struct pbuf *p;
    size_t done = 0;

    if (!a->netif_added || len < ETH_HEADER_LEN || len > NET_GLUE_FRAME_MAX)
        return;
    p = pbuf_alloc(PBUF_RAW, (u16_t)(len + RX_ALIGN_PAD), PBUF_POOL);
    if (p == NULL)
        return;                                   /* pool empty: the frame is lost */
    (void)pbuf_header(p, (s16_t)-RX_ALIGN_PAD);
    for (struct pbuf *q = p; q != NULL; q = q->next) {
        read(read_ctx, done, q->payload, q->len);
        done += q->len;
    }
    release(read_ctx);      /* the slot is free before the stack sees the frame */
    switch (kind) {
    case ETH_ETHERTYPE_ARP:
        etharp_arp_input(&a->netif, (struct eth_addr *)a->netif.hwaddr, p);    /* consumes p */
        break;
    case ETH_ETHERTYPE_IPV4:
        etharp_ip_input(&a->netif, p);
        (void)pbuf_header(p, (s16_t)-ETH_HEADER_LEN);
        (void)ip_input(p, &a->netif);                                          /* consumes p */
        break;
    case ETH_ETHERTYPE_OTHER:
        (void)pbuf_free(p);
        break;
    }
}

static void buf_read_cb(void *ctx, size_t offset, uint8_t *dst, size_t n)
{
    const uint8_t *frame = ctx;

    memcpy(dst, &frame[offset], n);
}

static void buf_release_cb(void *ctx) { (void)ctx; }

static void op_input(void *ctx, const uint8_t *frame, size_t len, enum eth_ethertype_class kind)
{
    op_input_rx(ctx, len, kind, buf_read_cb, buf_release_cb, (void *)(uintptr_t)frame);
}

/* lwIP 1.2 has no link flag: the glue already drops frames while the link is down (net_glue_transmit). */
static void op_link_changed(void *ctx, bool up) { self(ctx)->link_up = up; }

static bool op_netif_up(void *ctx)
{
    const struct adapter *a = self(ctx);

    return a->netif_added && (a->netif.flags & NETIF_FLAG_UP) != 0;
}

static bool op_address(void *ctx, uint8_t ip[4])
{
    const struct adapter *a = self(ctx);

    if (!a->netif_added || a->netif.ip_addr.addr == 0)
        return false;
    from_lwip(&a->netif.ip_addr, ip);
    return true;
}

static bool dns_server(void *ctx, uint8_t ip[4]);

static bool op_lease(void *ctx, struct platform_net_lease *out)
{
    const struct adapter *a = self(ctx);
    uint8_t configured_dns[4];

    if (!a->netif_added)
        return false;
    from_lwip(&a->netif.netmask, out->netmask);
    from_lwip(&a->netif.gw, out->gateway);
    (void)dns_server(ctx, out->dns);
    memcpy(configured_dns, a->dns_server, sizeof configured_dns);
    out->dns_leased = memcmp(out->dns, configured_dns, sizeof configured_dns) != 0;
    return true;
}

static void op_tick_100ms(void *ctx)
{
    struct adapter *a = self(ctx);

    if (a->netif_added) {
        if (++a->ticks_fine >= DHCP_FINE_TICKS) {
            a->ticks_fine = 0;
            dhcp_fine_tmr();
        }
        if (++a->ticks_tcp >= TCP_TICKS) {
            a->ticks_tcp = 0;
            tcp_tmr();
        }
        if (++a->ticks_arp >= ARP_TICKS) {
            a->ticks_arp = 0;
            etharp_tmr();
        }
        if (++a->ticks_coarse >= DHCP_COARSE_TICKS) {
            a->ticks_coarse = 0;
            dhcp_coarse_tmr();
        }
    }
}

/* ---- UDP ---- */

static bool stun_claims(const struct adapter *a, const struct udp_pcb *pcb, u16_t src_port)
{
    const struct udp_pcb *stun = a->slot[PLATFORM_SOCKET_STUN].pcb;

    return stun != NULL && src_port == STUN_SERVER_PORT && pcb->local_port == stun->local_port;
}

/* Runs inside the main loop (ethernet input). Copies the datagram, frees the pbuf, then hands it on. A reply from the STUN
 * server (source port 3478) to the port under test goes to the STUN socket whichever pcb lwIP matched, so the result does not
 * depend on the order of the pcb list. */
static void udp_received(void *arg, struct udp_pcb *pcb, struct pbuf *p, struct ip_addr *addr, u16_t port)
{
    const struct slot *s = arg;
    struct adapter *a = &g_adapter;
    uint8_t ip[4];
    size_t n = p->tot_len;
    size_t done = 0;
    unsigned index = s->index;

    from_lwip(addr, ip);
    if (n <= sizeof a->rx) {
        for (const struct pbuf *q = p; q != NULL; q = q->next) {
            memcpy(&a->rx[done], q->payload, q->len);
            done += q->len;
        }
    }
    (void)pbuf_free(p);
    if (n > sizeof a->rx)
        return;
    if (index != PLATFORM_SOCKET_STUN && stun_claims(a, pcb, port))
        index = PLATFORM_SOCKET_STUN;
    if (index == DNS_SLOT)
        dns_client_on_datagram(&a->dns, ip, port, a->rx, n);
    else
        a->env.deliver(a->env.ctx, (enum platform_socket)index, ip, port, a->rx, n);
}

/* ---- raw ICMP (PLATFORM_SOCKET_PING) ---- */

/* The packet is only copied (the whole IPv4 datagram, cut at RX_MAX) and never eaten, so lwIP
 * goes on with its own ICMP handling, including the answers to pings sent to the unit. */
static u8_t icmp_received(void *arg, struct raw_pcb *pcb, struct pbuf *p, struct ip_addr *addr)
{
    struct adapter *a = arg;
    size_t n = p->tot_len < sizeof a->rx ? p->tot_len : sizeof a->rx;
    size_t done = 0;
    uint8_t ip[4];

    (void)pcb;
    for (const struct pbuf *q = p; q != NULL && done < n; q = q->next) {
        const size_t take = q->len < n - done ? q->len : n - done;

        memcpy(&a->rx[done], q->payload, take);
        done += take;
    }
    from_lwip(addr, ip);
    a->env.deliver(a->env.ctx, PLATFORM_SOCKET_PING, ip, 0, a->rx, n);
    return 0;
}

static void icmp_close(struct adapter *a)
{
    if (a->icmp != NULL) {
        raw_remove(a->icmp);
        a->icmp = NULL;
    }
}

static bool icmp_open(struct adapter *a)
{
    icmp_close(a);
    a->icmp = raw_new(IP_PROTO_ICMP);
    if (a->icmp == NULL)
        return false;
    raw_recv(a->icmp, icmp_received, a);
    return true;
}

static bool icmp_send(struct adapter *a, const struct ip_addr *dst, const uint8_t *data, size_t len)
{
    struct pbuf *p;
    err_t err;

    if (a->icmp == NULL || len > 0xffffu - 64u)
        return false;
    p = pbuf_alloc(PBUF_IP, (u16_t)len, PBUF_RAM);
    if (p == NULL)
        return false;
    memcpy(p->payload, data, len);
    err = raw_sendto(a->icmp, p, (struct ip_addr *)(uintptr_t)dst);
    (void)pbuf_free(p);
    return err == ERR_OK;
}

static void slot_close(struct adapter *a, unsigned index)
{
    struct slot *s = &a->slot[index];

    if (s->pcb != NULL) {
        udp_remove(s->pcb);
        s->pcb = NULL;
    }
}

static bool slot_open(struct adapter *a, unsigned index, const struct ip_addr *local, uint16_t port, uint8_t tos)
{
    struct slot *s = &a->slot[index];
    struct udp_pcb *pcb;

    slot_close(a, index);
    pcb = udp_new();
    if (pcb == NULL)
        return false;
    if (udp_bind(pcb, (struct ip_addr *)(uintptr_t)local, port) != ERR_OK) {
        udp_remove(pcb);
        return false;
    }
    pcb->tos = tos;
    s->index = index;
    s->pcb = pcb;
    udp_recv(pcb, udp_received, s);
    return true;
}

static bool slot_send(struct adapter *a, unsigned index, const struct ip_addr *dst, uint16_t port, const uint8_t *data, size_t len)
{
    struct pbuf *p;
    err_t err;

    if (a->slot[index].pcb == NULL || len > 0xffffu - 64u)
        return false;
    p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)len, PBUF_RAM);
    if (p == NULL)
        return false;
    memcpy(p->payload, data, len);
    err = udp_sendto(a->slot[index].pcb, p, (struct ip_addr *)(uintptr_t)dst, port);
    (void)pbuf_free(p);
    return err == ERR_OK;
}

static bool op_udp_open(void *ctx, enum platform_socket s, uint16_t port, uint8_t tos)
{
    struct adapter *a = self(ctx);
    struct ip_addr local = { 0 };

    if ((unsigned)s >= PLATFORM_SOCKET_COUNT)
        return false;
    if (s == PLATFORM_SOCKET_PING)
        return icmp_open(a);
    if (s == PLATFORM_SOCKET_STUN) {
        uint8_t own[4];

        if (!op_address(a, own))
            return false;                         /* STUN needs the unit's own address */
        local = to_lwip(own);
    }
    return slot_open(a, (unsigned)s, &local, port, tos);
}

static void op_udp_close(void *ctx, enum platform_socket s)
{
    if (s == PLATFORM_SOCKET_PING)
        icmp_close(self(ctx));
    else if ((unsigned)s < PLATFORM_SOCKET_COUNT)
        slot_close(self(ctx), (unsigned)s);
}

static bool op_udp_send(void *ctx, enum platform_socket s, const uint8_t ip[4], uint16_t port, const uint8_t *data, size_t len)
{
    const struct ip_addr dst = to_lwip(ip);

    if (s == PLATFORM_SOCKET_PING)
        return icmp_send(self(ctx), &dst, data, len);
    return (unsigned)s < PLATFORM_SOCKET_COUNT && slot_send(self(ctx), (unsigned)s, &dst, port, data, len);
}

static bool op_udp_broadcast(void *ctx, enum platform_socket s, const uint8_t *data, size_t len, uint16_t port)
{
    static const uint8_t all_ones[4] = { 255, 255, 255, 255 };

    return op_udp_send(ctx, s, all_ones, port, data, len);
}

/* ---- DNS: the application's own resolver (core dns_client) over one more pcb ---- */

static bool dns_server(void *ctx, uint8_t ip[4])
{
    const struct adapter *a = self(ctx);

    /* A DHCP-offered DNS server wins whenever present; otherwise the configured server. */
    if (a->netif_added && a->netif.dhcp != NULL && a->netif.dhcp->dns_count > 0)
        from_lwip(&a->netif.dhcp->offered_dns_addr[0], ip);
    else
        memcpy(ip, a->dns_server, 4);
    return true;                                  /* dns_client rejects an all-zero first octet itself */
}

static bool dns_open(void *ctx)
{
    static const struct ip_addr any = { 0 };

    return slot_open(self(ctx), DNS_SLOT, &any, 0, 0);
}

static void dns_close(void *ctx) { slot_close(self(ctx), DNS_SLOT); }

static void dns_send(void *ctx, const uint8_t ip[4], uint16_t port, const uint8_t *data, size_t len)
{
    const struct ip_addr dst = to_lwip(ip);

    (void)slot_send(self(ctx), DNS_SLOT, &dst, port, data, len);
}

/* Query ids only have to differ between lookups here; the port has no entropy source yet. */
static uint8_t dns_random(void *ctx)
{
    struct adapter *a = self(ctx);

    a->rng ^= a->rng << 13;
    a->rng ^= a->rng >> 17;
    a->rng ^= a->rng << 5;
    return (uint8_t)(a->rng >> 8);
}

static void op_dns_request(void *ctx, const char *host)
{
    struct adapter *a = self(ctx);

    strncpy(a->dns_host, host, DNS_NAME_MAX);
    a->dns_host[DNS_NAME_MAX] = '\0';
    (void)dns_client_request(&a->dns, host);
}

static bool op_dns_result(void *ctx, uint8_t ip[4])
{
    const struct adapter *a = self(ctx);

    return dns_client_lookup(&a->dns, a->dns_host, ip);
}

static bool op_dns_idle(void *ctx)
{
    const struct adapter *a = self(ctx);

    return dns_client_idle(&a->dns);
}

static bool op_dns_lookup(void *ctx, const char *host, uint8_t ip[4])
{
    const struct adapter *a = self(ctx);

    return dns_client_lookup(&a->dns, host, ip);
}

static void dns_log(void *ctx, uint8_t tag, const char *line)
{
    const struct adapter *a = self(ctx);

    if (a->env.log != NULL)
        a->env.log(a->env.ctx, tag, line);
}

void port_lwip_dns_tick(void) { dns_client_tick(&g_adapter.dns); }

void port_lwip_set_debug_level(uint8_t level) { g_adapter.dns.verbose = level != 0; }

void port_lwip_dns_status_poll(bool server_configured, const char *contact)
{
    struct adapter *a = &g_adapter;

    dns_status_poll(&a->dns_status, &a->dns, server_configured, contact);
}

size_t port_lwip_dns_status_text(bool server_configured, const char *contact, char *out, size_t cap)
{
    struct adapter *a = &g_adapter;

    return dns_status_text(&a->dns_status, server_configured, contact, out, cap);
}

uint32_t port_lwip_heap_max_block(void)
{
    enum { PROBE_STEP = 50, PROBE_MAX = 0xffff }; /* mem_malloc takes a u16 size */
    uint32_t best = 1;
#ifdef PORT_LWIP_MEMSTATS
    /* The probe fills the heap and ends with a failed allocation: keep it out of the high-water marks. */
    const mem_size_t max = lwip_stats.mem.max, err = lwip_stats.mem.err;
#endif

    for (uint32_t size = 1; size <= PROBE_MAX; size += PROBE_STEP) {
        void *const block = mem_malloc((mem_size_t)size);
        if (block == NULL)
            break;
        mem_free(block);
        best = size;
    }
#ifdef PORT_LWIP_MEMSTATS
    lwip_stats.mem.max = max;
    lwip_stats.mem.err = err;
#endif
    return best;
}

#ifdef PORT_LWIP_MEMSTATS
static void net_memory_use(struct system_net_memory_use *u, uint32_t max, uint32_t size, uint32_t used, uint32_t err)
{
    u->max = max;
    u->size = size;
    u->used = used;
    u->err = err;
}

size_t port_lwip_net_memory_report(char *out, size_t cap)
{
    struct system_net_memory net;
    struct system_net_memory *const m = &net;
    static const memp_t pools[SYSTEM_NET_MEMP_COUNT] = {MEMP_PBUF, MEMP_RAW_PCB, MEMP_UDP_PCB, MEMP_TCP_PCB, MEMP_TCP_PCB_LISTEN,
                                                        MEMP_TCP_SEG};
    const struct stats_mem *h = &lwip_stats.mem;
    const struct stats_pbuf *p = &lwip_stats.pbuf;

    net_memory_use(&m->heap, h->max, MEM_SIZE, h->used, h->err);
    net_memory_use(&m->pool, p->max, PBUF_POOL_SIZE, p->used, p->err);
    for (size_t i = 0; i < SYSTEM_NET_MEMP_COUNT; ++i) {
        const struct stats_mem *s = &lwip_stats.memp[pools[i]];
        net_memory_use(&m->memp[i], s->max, s->avail, s->used, s->err);
    }
    m->tcp_aborts = port_lwip_tcp_aborts();
    return system_info_net_memory(m, out, cap);
}
#endif

const struct net_stack_ops *port_lwip_ops(const struct port_lwip_env *env)
{
    struct adapter *a = &g_adapter;
    const struct dns_hal dns_hal = {
        .server = dns_server,
        .open = dns_open,
        .close = dns_close,
        .send = dns_send,
        .random_byte = dns_random,
        .log = dns_log,
    };

    memset(a, 0, sizeof *a);
    a->env = *env;
    dns_client_init(&a->dns, &dns_hal, a);
    dns_status_init(&a->dns_status);
    a->ops = (struct net_stack_ops){
        .ctx = a,
        .init = op_init,
        .configure = op_configure,
        .start_dhcp = op_start_dhcp,
        .input = op_input,
        .link_changed = op_link_changed,
        .netif_up = op_netif_up,
        .address = op_address,
        .tick_100ms = op_tick_100ms,
        .udp_open = op_udp_open,
        .udp_close = op_udp_close,
        .udp_send = op_udp_send,
        .udp_broadcast = op_udp_broadcast,
        .dns_request = op_dns_request,
        .dns_result = op_dns_result,
        .lease = op_lease,
        .dns_idle = op_dns_idle,
        .dns_lookup = op_dns_lookup,
        .input_rx = op_input_rx,
    };
    port_lwip_tcp_fill(&a->ops);
    return &a->ops;
}
