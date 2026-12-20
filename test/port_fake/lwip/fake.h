/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-test stand-in for the public lwIP 1.2.x raw API used by src/port/lpc2387/port_lwip.c. The declarations follow the upstream
 * API shapes; the behaviour (pcb list with head-first matching, pbuf chains of 400 bytes, netif_add calling init) is implemented in
 * lwip_fake.c. Every lwip header the adapter includes resolves to this file. */
#ifndef RRC_TEST_FAKE_LWIP_H
#define RRC_TEST_FAKE_LWIP_H

#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8_t;
typedef int8_t s8_t;
typedef uint16_t u16_t;
typedef int16_t s16_t;
typedef uint32_t u32_t;
typedef s8_t err_t;

#define ERR_OK 0
#define ERR_MEM (-1)
#define ERR_BUF (-2)
#define ERR_ABRT (-8)
#define ERR_USE (-10)
#define ERR_VAL (-6)

struct ip_addr {
    u32_t addr;
};
struct eth_addr {
    u8_t addr[6];
};

enum pbuf_layer { PBUF_TRANSPORT, PBUF_IP, PBUF_LINK, PBUF_RAW };
enum pbuf_type { PBUF_RAM, PBUF_ROM, PBUF_REF, PBUF_POOL };

struct pbuf {
    struct pbuf *next;
    void *payload;
    u16_t tot_len;
    u16_t len;
    u16_t flags;
    u16_t ref;
};

struct pbuf *pbuf_alloc(enum pbuf_layer layer, u16_t length, enum pbuf_type type);
u8_t pbuf_free(struct pbuf *p);
u8_t pbuf_header(struct pbuf *p, s16_t header_size);

#define NETIF_FLAG_UP 0x01U
#define NETIF_FLAG_BROADCAST 0x02U
#define NETIF_FLAG_ETHARP 0x20U

struct dhcp {
    u32_t dns_count;
    struct ip_addr offered_dns_addr[2];
};

struct netif {
    struct netif *next;
    struct ip_addr ip_addr;
    struct ip_addr netmask;
    struct ip_addr gw;
    err_t (*input)(struct pbuf *p, struct netif *inp);
    err_t (*output)(struct netif *netif, struct pbuf *p, struct ip_addr *ipaddr);
    err_t (*linkoutput)(struct netif *netif, struct pbuf *p);
    void *state;
    u8_t hwaddr_len;
    u8_t hwaddr[6];
    u16_t mtu;
    u8_t flags;
    char name[2];
    u8_t num;
    struct dhcp *dhcp;
};

struct netif *netif_add(struct netif *netif, struct ip_addr *ipaddr, struct ip_addr *netmask, struct ip_addr *gw, void *state,
                        err_t (*init)(struct netif *netif), err_t (*input)(struct pbuf *p, struct netif *netif));
void netif_set_default(struct netif *netif);
void netif_set_up(struct netif *netif);

struct udp_pcb {
    struct udp_pcb *next;
    struct ip_addr local_ip;
    struct ip_addr remote_ip;
    u8_t tos;
    u16_t local_port;
    u16_t remote_port;
    void (*recv)(void *arg, struct udp_pcb *pcb, struct pbuf *p, struct ip_addr *addr, u16_t port);
    void *recv_arg;
};

struct udp_pcb *udp_new(void);
void udp_remove(struct udp_pcb *pcb);
err_t udp_bind(struct udp_pcb *pcb, struct ip_addr *ipaddr, u16_t port);
void udp_recv(struct udp_pcb *pcb, void (*recv)(void *arg, struct udp_pcb *upcb, struct pbuf *p, struct ip_addr *addr, u16_t port),
              void *recv_arg);
err_t udp_sendto(struct udp_pcb *pcb, struct pbuf *p, struct ip_addr *dst_ip, u16_t dst_port);

/* ---- raw IP (lwIP 1.2.x shapes) ---- */

#define IP_PROTO_ICMP 1

struct raw_pcb {
    struct raw_pcb *next;
    struct ip_addr local_ip;
    u16_t protocol;
    u8_t (*recv)(void *arg, struct raw_pcb *pcb, struct pbuf *p, struct ip_addr *addr);
    void *recv_arg;
};

struct raw_pcb *raw_new(u16_t proto);
void raw_remove(struct raw_pcb *pcb);
err_t raw_bind(struct raw_pcb *pcb, struct ip_addr *ipaddr);
void raw_recv(struct raw_pcb *pcb, u8_t (*recv)(void *arg, struct raw_pcb *pcb, struct pbuf *p, struct ip_addr *addr), void *recv_arg);
err_t raw_sendto(struct raw_pcb *pcb, struct pbuf *p, struct ip_addr *ipaddr);

/* ---- raw TCP (lwIP 1.2.x shapes) ---- */

struct tcp_pcb {
    struct tcp_pcb *next;
    struct ip_addr local_ip;
    struct ip_addr remote_ip;
    u16_t local_port;
    u16_t remote_port;
    u16_t snd_buf;
    u8_t prio;
    u8_t listening;
    u8_t closed;                              /* tcp_close called: lwIP keeps the pcb while the FIN handshake runs */
    void *callback_arg;
    err_t (*accept)(void *arg, struct tcp_pcb *newpcb, err_t err);
    err_t (*connected)(void *arg, struct tcp_pcb *pcb, err_t err);
    err_t (*recv)(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err);
    err_t (*sent)(void *arg, struct tcp_pcb *pcb, u16_t len);
    err_t (*poll)(void *arg, struct tcp_pcb *pcb);
    void (*errf)(void *arg, err_t err);
    u8_t poll_interval;
};

#define tcp_sndbuf(pcb) ((pcb)->snd_buf)

struct tcp_pcb *tcp_new(void);
err_t tcp_bind(struct tcp_pcb *pcb, struct ip_addr *ipaddr, u16_t port);
struct tcp_pcb *tcp_listen(struct tcp_pcb *pcb);
void tcp_accept(struct tcp_pcb *pcb, err_t (*accept)(void *arg, struct tcp_pcb *newpcb, err_t err));
void tcp_arg(struct tcp_pcb *pcb, void *arg);
void tcp_recv(struct tcp_pcb *pcb, err_t (*recv)(void *arg, struct tcp_pcb *tpcb, struct pbuf *p, err_t err));
void tcp_sent(struct tcp_pcb *pcb, err_t (*sent)(void *arg, struct tcp_pcb *tpcb, u16_t len));
void tcp_err(struct tcp_pcb *pcb, void (*err)(void *arg, err_t err));
void tcp_poll(struct tcp_pcb *pcb, err_t (*poll)(void *arg, struct tcp_pcb *tpcb), u8_t interval);
void tcp_recved(struct tcp_pcb *pcb, u16_t len);
err_t tcp_write(struct tcp_pcb *pcb, const void *data, u16_t len, u8_t copy);
err_t tcp_output(struct tcp_pcb *pcb);
err_t tcp_close(struct tcp_pcb *pcb);
void tcp_abort(struct tcp_pcb *pcb);
void tcp_setprio(struct tcp_pcb *pcb, u8_t prio);
err_t tcp_connect(struct tcp_pcb *pcb, struct ip_addr *ipaddr, u16_t port,
                  err_t (*connected)(void *arg, struct tcp_pcb *tpcb, err_t err));

void mem_init(void);
typedef u16_t mem_size_t;
void *mem_malloc(mem_size_t size);
void mem_free(void *mem);
void memp_init(void);
void pbuf_init(void);
void etharp_init(void);
void netif_init(void);
void ip_init(void);
void udp_init(void);
void tcp_init(void);
err_t ip_input(struct pbuf *p, struct netif *inp);
err_t dhcp_start(struct netif *netif);
void dhcp_fine_tmr(void);
void dhcp_coarse_tmr(void);
void tcp_tmr(void);
void etharp_tmr(void);
err_t etharp_output(struct netif *netif, struct ip_addr *ipaddr, struct pbuf *q);
void etharp_ip_input(struct netif *netif, struct pbuf *p);
void etharp_arp_input(struct netif *netif, struct eth_addr *ethaddr, struct pbuf *p);

/* ---- test side (lwip_fake.c) ---- */

enum { FAKE_LWIP_SENT_MAX = 8, FAKE_LWIP_DATA_MAX = 1600, FAKE_LWIP_SEGMENT = 400 };

struct fake_lwip_sent {
    u32_t dst;
    u16_t dst_port;
    u16_t local_port;
    size_t len;
    uint8_t data[FAKE_LWIP_DATA_MAX];
};

struct fake_lwip {
    unsigned inits, dhcp_starts, dhcp_fine, dhcp_coarse, tcp_tmrs, arp_tmrs;
    unsigned ip_inputs, ip_input_len, arp_inputs, ip_hooks;
    uint8_t ip_input_first[2];
    int live_pbufs;
    int live_mem_blocks;
    u16_t mem_largest;                      /* mem_malloc fails above this size (0: always fails) */
    int live_pcbs;
    int up_calls;
    int default_calls;
    int sendto_error;                       /* nonzero: udp_sendto and raw_sendto fail with this */
    int raw_new_fails;
    int live_raw_pcbs;
    struct raw_pcb *raw_head;               /* newest first */
    unsigned raw_sent_count;
    struct fake_lwip_sent raw_sent[FAKE_LWIP_SENT_MAX];   /* raw_sendto: dst, len and IP payload (dst_port, local_port unused) */
    int netif_add_fails;
    /* TCP */
    int live_tcp_pcbs;
    int tcp_new_fails, tcp_bind_error, tcp_listen_fails, tcp_write_error, tcp_close_error, tcp_connect_error;
    unsigned tcp_outputs, tcp_aborts, tcp_closes;
    unsigned tcp_recved_total;              /* sum of tcp_recved lengths */
    unsigned tcp_accept_refusals;           /* accept callbacks that failed (the fake then aborts the new pcb like lwIP 1.2) */
    size_t tcp_written;                     /* bytes accepted by tcp_write */
    uint8_t tcp_write_data[FAKE_LWIP_DATA_MAX];
    u8_t last_write_copy;
    u8_t last_prio;
    u16_t tcp_snd_buf_initial;              /* snd_buf of new pcbs; 0 = 1024 */
    struct tcp_pcb *tcp_head;
    struct udp_pcb *head;                   /* newest pcb first, like lwIP 1.2 */
    struct netif *netif;
    unsigned sent_count;
    struct fake_lwip_sent sent[FAKE_LWIP_SENT_MAX];
};

extern struct fake_lwip fake_lwip;
void fake_lwip_reset(void);
/* Simulates udp_input: the first pcb of the list that matches the destination gets the datagram. false: no pcb matched. */
int fake_lwip_udp_input(u32_t dst_ip, u16_t dst_port, u32_t src_ip, u16_t src_port, const uint8_t *data, size_t len);

/* Simulates raw_input of lwIP 1.2: `datagram` is the whole IPv4 packet (header first, source at bytes 12..15), the first raw pcb of the
 * protocol whose callback returns non-zero eats it. Returns 1 when eaten (the callback freed the pbuf), 0 when the packet is left. */
int fake_lwip_raw_input(u16_t protocol, const uint8_t *datagram, size_t len);

/* Simulated incoming TCP segments, handshake and teardown. */
struct tcp_pcb *fake_lwip_tcp_incoming_connection(u16_t local_port, u32_t src_ip, u16_t src_port, err_t *accept_result);
err_t fake_lwip_tcp_data(struct tcp_pcb *pcb, const uint8_t *data, size_t len);     /* one pbuf chain of FAKE_LWIP_SEGMENT-sized links */
err_t fake_lwip_tcp_fin(struct tcp_pcb *pcb);                                        /* recv callback with a NULL pbuf */
err_t fake_lwip_tcp_acked(struct tcp_pcb *pcb, u16_t len);
err_t fake_lwip_tcp_poll(struct tcp_pcb *pcb);
err_t fake_lwip_tcp_established(struct tcp_pcb *pcb, err_t err);                     /* connect completed */
void fake_lwip_tcp_reset(struct tcp_pcb *pcb, err_t err);                            /* peer reset: err callback, pcb freed */
void fake_lwip_tcp_free_closed(struct tcp_pcb *pcb);                                 /* FIN handshake done: lwIP frees the pcb */

#endif
