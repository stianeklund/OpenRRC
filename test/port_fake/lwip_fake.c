/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "lwip/fake.h"

struct fake_lwip fake_lwip;

struct fake_pbuf {
    struct pbuf pb;
    uint8_t *base;
    uint8_t *mem;
};

void fake_lwip_reset(void) { memset(&fake_lwip, 0, sizeof fake_lwip); }
void mem_init(void) { ++fake_lwip.inits; }
void *mem_malloc(mem_size_t size)
{
    void *block = size <= fake_lwip.mem_largest ? malloc(size) : NULL;
    if (block != NULL)
        ++fake_lwip.live_mem_blocks;
    return block;
}
void mem_free(void *mem)
{
    if (mem != NULL)
        --fake_lwip.live_mem_blocks;
    free(mem);
}
void memp_init(void) {}
void pbuf_init(void) {}
void etharp_init(void) {}
void netif_init(void) {}
void ip_init(void) {}
void udp_init(void) {}
void tcp_init(void) {}

struct pbuf *pbuf_alloc(enum pbuf_layer layer, u16_t length, enum pbuf_type type)
{
    enum { HEADROOM = 80 };
    struct pbuf *first = NULL, **link = &first;
    u16_t left = length;
    u16_t seg = type == PBUF_POOL ? FAKE_LWIP_SEGMENT : length;
    int offset = layer == PBUF_RAW ? 0 : (layer == PBUF_TRANSPORT ? 8 + 20 + 16 : (layer == PBUF_IP ? 20 + 16 : 16));

    (void)offset;
    do {
        struct fake_pbuf *f = calloc(1, sizeof *f);
        u16_t n = left < seg ? left : seg;

        f->mem = calloc(1, (size_t)n + HEADROOM);
        f->base = f->mem;
        f->pb.payload = f->mem + (layer == PBUF_RAW ? 0 : 0);
        f->pb.len = n;
        f->pb.tot_len = left;
        *link = &f->pb;
        link = &f->pb.next;
        left = (u16_t)(left - n);
        ++fake_lwip.live_pbufs;
    } while (left > 0);
    return first;
}

u8_t pbuf_free(struct pbuf *p)
{
    u8_t n = 0;

    while (p != NULL) {
        struct fake_pbuf *f = (struct fake_pbuf *)p;
        struct pbuf *next = p->next;

        free(f->mem);
        free(f);
        --fake_lwip.live_pbufs;
        ++n;
        p = next;
    }
    return n;
}

u8_t pbuf_header(struct pbuf *p, s16_t inc)
{
    p->payload = (uint8_t *)p->payload - inc;
    p->len = (u16_t)(p->len + inc);
    p->tot_len = (u16_t)(p->tot_len + inc);
    return 0;
}

struct netif *netif_add(struct netif *netif, struct ip_addr *ip, struct ip_addr *mask, struct ip_addr *gw, void *state,
                        err_t (*init)(struct netif *), err_t (*input)(struct pbuf *, struct netif *))
{
    if (fake_lwip.netif_add_fails)
        return NULL;
    netif->ip_addr = *ip;
    netif->netmask = *mask;
    netif->gw = *gw;
    netif->state = state;
    netif->input = input;
    if (init(netif) != ERR_OK)
        return NULL;
    fake_lwip.netif = netif;
    return netif;
}

void netif_set_default(struct netif *netif)
{
    (void)netif;
    ++fake_lwip.default_calls;
}

void netif_set_up(struct netif *netif)
{
    netif->flags |= NETIF_FLAG_UP;
    ++fake_lwip.up_calls;
}

struct udp_pcb *udp_new(void)
{
    struct udp_pcb *pcb = calloc(1, sizeof *pcb);

    ++fake_lwip.live_pcbs;
    return pcb;
}

err_t udp_bind(struct udp_pcb *pcb, struct ip_addr *ip, u16_t port)
{
    static u16_t ephemeral = 0x1000;

    pcb->local_ip = *ip;
    pcb->local_port = port != 0 ? port : ephemeral++;
    pcb->next = fake_lwip.head;                 /* lwIP 1.2 pushes at the head and does not reject duplicates */
    fake_lwip.head = pcb;
    return ERR_OK;
}

void udp_recv(struct udp_pcb *pcb, void (*recv)(void *, struct udp_pcb *, struct pbuf *, struct ip_addr *, u16_t), void *arg)
{
    pcb->recv = recv;
    pcb->recv_arg = arg;
}

void udp_remove(struct udp_pcb *pcb)
{
    for (struct udp_pcb **pp = &fake_lwip.head; *pp != NULL; pp = &(*pp)->next) {
        if (*pp == pcb) {
            *pp = pcb->next;
            break;
        }
    }
    free(pcb);
    --fake_lwip.live_pcbs;
}

err_t udp_sendto(struct udp_pcb *pcb, struct pbuf *p, struct ip_addr *dst, u16_t port)
{
    struct fake_lwip_sent *s;

    if (fake_lwip.sendto_error != 0)
        return (err_t)fake_lwip.sendto_error;
    if (fake_lwip.sent_count >= FAKE_LWIP_SENT_MAX || p->tot_len > FAKE_LWIP_DATA_MAX)
        return ERR_MEM;
    s = &fake_lwip.sent[fake_lwip.sent_count++];
    s->dst = dst->addr;
    s->dst_port = port;
    s->local_port = pcb->local_port;
    s->len = p->tot_len;
    memcpy(s->data, p->payload, p->tot_len);
    return ERR_OK;
}

int fake_lwip_udp_input(u32_t dst_ip, u16_t dst_port, u32_t src_ip, u16_t src_port, const uint8_t *data, size_t len)
{
    for (struct udp_pcb *pcb = fake_lwip.head; pcb != NULL; pcb = pcb->next) {
        if (pcb->local_port == dst_port && (pcb->local_ip.addr == 0 || pcb->local_ip.addr == dst_ip)) {
            struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)len, PBUF_POOL);
            struct ip_addr src = { src_ip };
            size_t done = 0;

            for (struct pbuf *q = p; q != NULL; q = q->next) {
                memcpy(q->payload, &data[done], q->len);
                done += q->len;
            }
            pcb->recv(pcb->recv_arg, pcb, p, &src, src_port);
            return 1;
        }
    }
    return 0;
}

err_t ip_input(struct pbuf *p, struct netif *inp)
{
    (void)inp;
    ++fake_lwip.ip_inputs;
    fake_lwip.ip_input_len = p->tot_len;
    memcpy(fake_lwip.ip_input_first, p->payload, 2);
    pbuf_free(p);
    return ERR_OK;
}

err_t dhcp_start(struct netif *netif)
{
    (void)netif;
    ++fake_lwip.dhcp_starts;
    return ERR_OK;
}

void dhcp_fine_tmr(void) { ++fake_lwip.dhcp_fine; }
void dhcp_coarse_tmr(void) { ++fake_lwip.dhcp_coarse; }
void tcp_tmr(void) { ++fake_lwip.tcp_tmrs; }
void etharp_tmr(void) { ++fake_lwip.arp_tmrs; }
err_t etharp_output(struct netif *netif, struct ip_addr *ip, struct pbuf *q)
{
    (void)netif;
    (void)q;
    (void)ip;
    return ERR_OK;
}
void etharp_ip_input(struct netif *netif, struct pbuf *p)
{
    (void)netif;
    (void)p;
    ++fake_lwip.ip_hooks;
}
void etharp_arp_input(struct netif *netif, struct eth_addr *ethaddr, struct pbuf *p)
{
    (void)netif;
    (void)ethaddr;
    ++fake_lwip.arp_inputs;
    pbuf_free(p);
}

/* ---- raw IP ---- */

struct raw_pcb *raw_new(u16_t proto)
{
    struct raw_pcb *pcb;

    if (fake_lwip.raw_new_fails)
        return NULL;
    pcb = calloc(1, sizeof *pcb);
    pcb->protocol = proto;
    pcb->next = fake_lwip.raw_head;
    fake_lwip.raw_head = pcb;
    ++fake_lwip.live_raw_pcbs;
    return pcb;
}

void raw_remove(struct raw_pcb *pcb)
{
    for (struct raw_pcb **pp = &fake_lwip.raw_head; *pp != NULL; pp = &(*pp)->next) {
        if (*pp == pcb) {
            *pp = pcb->next;
            break;
        }
    }
    free(pcb);
    --fake_lwip.live_raw_pcbs;
}

err_t raw_bind(struct raw_pcb *pcb, struct ip_addr *ipaddr)
{
    pcb->local_ip = *ipaddr;
    return ERR_OK;
}

void raw_recv(struct raw_pcb *pcb, u8_t (*recv)(void *, struct raw_pcb *, struct pbuf *, struct ip_addr *), void *recv_arg)
{
    pcb->recv = recv;
    pcb->recv_arg = recv_arg;
}

err_t raw_sendto(struct raw_pcb *pcb, struct pbuf *p, struct ip_addr *ipaddr)
{
    struct fake_lwip_sent *s;

    (void)pcb;
    if (fake_lwip.sendto_error != 0)
        return (err_t)fake_lwip.sendto_error;
    if (fake_lwip.raw_sent_count >= FAKE_LWIP_SENT_MAX || p->tot_len > FAKE_LWIP_DATA_MAX)
        return ERR_MEM;
    s = &fake_lwip.raw_sent[fake_lwip.raw_sent_count++];
    s->dst = ipaddr->addr;
    s->len = p->tot_len;
    memcpy(s->data, p->payload, p->tot_len);
    return ERR_OK;
}

int fake_lwip_raw_input(u16_t protocol, const uint8_t *datagram, size_t len)
{
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    size_t done = 0;
    struct ip_addr src;

    for (struct pbuf *q = p; q != NULL; q = q->next) {
        memcpy(q->payload, &datagram[done], q->len);
        done += q->len;
    }
    memcpy(&src.addr, &datagram[12], 4);
    for (struct raw_pcb *pcb = fake_lwip.raw_head; pcb != NULL; pcb = pcb->next) {
        if (pcb->protocol == protocol && pcb->recv != NULL && pcb->recv(pcb->recv_arg, pcb, p, &src) != 0)
            return 1;
    }
    pbuf_free(p);
    return 0;
}

/* ---- raw TCP ---- */

static void tcp_unlink(struct tcp_pcb *pcb)
{
    for (struct tcp_pcb **pp = &fake_lwip.tcp_head; *pp != NULL; pp = &(*pp)->next) {
        if (*pp == pcb) {
            *pp = pcb->next;
            break;
        }
    }
}

static void tcp_free(struct tcp_pcb *pcb)
{
    tcp_unlink(pcb);
    free(pcb);
    --fake_lwip.live_tcp_pcbs;
}

static struct tcp_pcb *tcp_create(void)
{
    struct tcp_pcb *pcb = calloc(1, sizeof *pcb);

    pcb->snd_buf = fake_lwip.tcp_snd_buf_initial != 0 ? fake_lwip.tcp_snd_buf_initial : 1024;
    pcb->prio = 64;
    pcb->next = fake_lwip.tcp_head;
    fake_lwip.tcp_head = pcb;
    ++fake_lwip.live_tcp_pcbs;
    return pcb;
}

struct tcp_pcb *tcp_new(void) { return fake_lwip.tcp_new_fails ? NULL : tcp_create(); }

err_t tcp_bind(struct tcp_pcb *pcb, struct ip_addr *ip, u16_t port)
{
    if (fake_lwip.tcp_bind_error != 0)
        return (err_t)fake_lwip.tcp_bind_error;
    pcb->local_ip = *ip;
    pcb->local_port = port;
    return ERR_OK;
}

struct tcp_pcb *tcp_listen(struct tcp_pcb *pcb)
{
    struct tcp_pcb *l;

    if (fake_lwip.tcp_listen_fails)
        return NULL;
    l = tcp_create();                  /* 1.2 allocates a smaller listen pcb and frees the old one; the identity change is modelled */
    l->local_ip = pcb->local_ip;
    l->local_port = pcb->local_port;
    l->listening = 1;
    l->callback_arg = pcb->callback_arg;
    tcp_free(pcb);
    return l;
}

void tcp_accept(struct tcp_pcb *pcb, err_t (*accept)(void *, struct tcp_pcb *, err_t)) { pcb->accept = accept; }
void tcp_arg(struct tcp_pcb *pcb, void *arg) { pcb->callback_arg = arg; }
void tcp_recv(struct tcp_pcb *pcb, err_t (*recv)(void *, struct tcp_pcb *, struct pbuf *, err_t)) { pcb->recv = recv; }
void tcp_sent(struct tcp_pcb *pcb, err_t (*sent)(void *, struct tcp_pcb *, u16_t)) { pcb->sent = sent; }
void tcp_err(struct tcp_pcb *pcb, void (*err)(void *, err_t)) { pcb->errf = err; }

void tcp_poll(struct tcp_pcb *pcb, err_t (*poll)(void *, struct tcp_pcb *), u8_t interval)
{
    pcb->poll = poll;
    pcb->poll_interval = interval;
}

void tcp_recved(struct tcp_pcb *pcb, u16_t len)
{
    (void)pcb;
    fake_lwip.tcp_recved_total += len;
}

err_t tcp_write(struct tcp_pcb *pcb, const void *data, u16_t len, u8_t copy)
{
    if (fake_lwip.tcp_write_error != 0)
        return (err_t)fake_lwip.tcp_write_error;
    if (len > pcb->snd_buf || fake_lwip.tcp_written + len > sizeof fake_lwip.tcp_write_data)
        return ERR_MEM;
    memcpy(&fake_lwip.tcp_write_data[fake_lwip.tcp_written], data, len);
    fake_lwip.tcp_written += len;
    fake_lwip.last_write_copy = copy;
    pcb->snd_buf = (u16_t)(pcb->snd_buf - len);
    return ERR_OK;
}

err_t tcp_output(struct tcp_pcb *pcb)
{
    (void)pcb;
    ++fake_lwip.tcp_outputs;
    return ERR_OK;
}

err_t tcp_close(struct tcp_pcb *pcb)
{
    ++fake_lwip.tcp_closes;
    if (fake_lwip.tcp_close_error != 0)
        return (err_t)fake_lwip.tcp_close_error;
    if (pcb->listening) {
        tcp_free(pcb);
        return ERR_OK;
    }
    pcb->closed = 1;                   /* the pcb lives on until the handshake ends (fake_lwip_tcp_free_closed) */
    return ERR_OK;
}

void tcp_abort(struct tcp_pcb *pcb)
{
    ++fake_lwip.tcp_aborts;
    if (pcb->errf != NULL)
        pcb->errf(pcb->callback_arg, ERR_ABRT);
    tcp_free(pcb);
}

void tcp_setprio(struct tcp_pcb *pcb, u8_t prio)
{
    pcb->prio = prio;
    fake_lwip.last_prio = prio;
}

err_t tcp_connect(struct tcp_pcb *pcb, struct ip_addr *ip, u16_t port, err_t (*connected)(void *, struct tcp_pcb *, err_t))
{
    if (fake_lwip.tcp_connect_error != 0)
        return (err_t)fake_lwip.tcp_connect_error;
    pcb->remote_ip = *ip;
    pcb->remote_port = port;
    pcb->connected = connected;
    return ERR_OK;
}

struct tcp_pcb *fake_lwip_tcp_incoming_connection(u16_t local_port, u32_t src_ip, u16_t src_port, err_t *accept_result)
{
    for (struct tcp_pcb *l = fake_lwip.tcp_head; l != NULL; l = l->next) {
        struct tcp_pcb *n;
        err_t r;

        if (!l->listening || l->local_port != local_port)
            continue;
        n = tcp_create();
        n->local_port = local_port;
        n->remote_ip.addr = src_ip;
        n->remote_port = src_port;
        n->callback_arg = l->callback_arg;      /* lwIP 1.2 copies the listener's arg into the new pcb */
        r = l->accept(l->callback_arg, n, ERR_OK);
        if (accept_result != NULL)
            *accept_result = r;
        if (r != ERR_OK) {
            ++fake_lwip.tcp_accept_refusals;
            if (r != ERR_ABRT) {                /* 1.2.0: the stack aborts the new pcb itself */
                ++fake_lwip.tcp_aborts;
                if (n->errf != NULL)
                    n->errf(n->callback_arg, ERR_ABRT);
                tcp_free(n);
            }
            return NULL;
        }
        return n;
    }
    return NULL;
}

err_t fake_lwip_tcp_data(struct tcp_pcb *pcb, const uint8_t *data, size_t len)
{
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    size_t done = 0;

    for (struct pbuf *q = p; q != NULL; q = q->next) {
        memcpy(q->payload, &data[done], q->len);
        done += q->len;
    }
    return pcb->recv(pcb->callback_arg, pcb, p, ERR_OK);
}

err_t fake_lwip_tcp_fin(struct tcp_pcb *pcb) { return pcb->recv(pcb->callback_arg, pcb, NULL, ERR_OK); }
err_t fake_lwip_tcp_acked(struct tcp_pcb *pcb, u16_t len) { return pcb->sent == NULL ? ERR_OK : pcb->sent(pcb->callback_arg, pcb, len); }
err_t fake_lwip_tcp_poll(struct tcp_pcb *pcb) { return pcb->poll == NULL ? ERR_OK : pcb->poll(pcb->callback_arg, pcb); }
err_t fake_lwip_tcp_established(struct tcp_pcb *pcb, err_t err) { return pcb->connected(pcb->callback_arg, pcb, err); }

void fake_lwip_tcp_reset(struct tcp_pcb *pcb, err_t err)
{
    if (pcb->errf != NULL)
        pcb->errf(pcb->callback_arg, err);
    tcp_free(pcb);
}

void fake_lwip_tcp_free_closed(struct tcp_pcb *pcb) { tcp_free(pcb); }
