/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Network glue: EMAC rx/tx ring to a fake stack. */
#include <stdint.h>
#include <string.h>

#include "net/net_glue.h"
#include "test.h"

enum { RAM_SIZE = 0x4000, INPUT_MAX = 8 };

struct fake {
    bool busy;
    uint32_t regs[ETH_REG_COUNT];
    uint8_t ram[RAM_SIZE];
    /* stack side */
    unsigned inits, configures, dhcp_starts, link_changes, ticks;
    bool last_link;
    bool netif_is_up;
    unsigned input_count;
    size_t input_len[INPUT_MAX];
    enum eth_ethertype_class input_kind[INPUT_MAX];
    uint8_t last_rx_byte[INPUT_MAX];
    unsigned delivered;
    enum platform_socket delivered_socket;
    bool ref_clock;
    bool dhcp_seen;
};

static uint32_t e_read(void *c, enum eth_reg r) { return ((struct fake *)c)->regs[r]; }
static void e_write(void *c, enum eth_reg r, uint32_t v) { ((struct fake *)c)->regs[r] = v; }
static uint32_t e_m32(void *c, uint32_t a)
{
    uint32_t v;

    memcpy(&v, &((struct fake *)c)->ram[a - ETH_RAM_BASE], 4);
    return v;
}
static void e_w32(void *c, uint32_t a, uint32_t v) { memcpy(&((struct fake *)c)->ram[a - ETH_RAM_BASE], &v, 4); }
static void e_mr(void *c, uint32_t a, uint8_t *d, size_t n) { memcpy(d, &((struct fake *)c)->ram[a - ETH_RAM_BASE], n); }
static void e_mw(void *c, uint32_t a, const uint8_t *s, size_t n) { memcpy(&((struct fake *)c)->ram[a - ETH_RAM_BASE], s, n); }
static bool e_clock(void *c) { (void)c; return true; }
static void e_led(void *c, bool a) { (void)c; (void)a; }
static void e_delay(void *c, uint32_t n) { (void)c; (void)n; }

static bool s_init(void *c, const struct platform_net_params *p) { (void)p; ((struct fake *)c)->inits++; return true; }
static void s_configure(void *c, const struct platform_net_params *p) { (void)p; ((struct fake *)c)->configures++; }
static void s_dhcp(void *c) { ((struct fake *)c)->dhcp_starts++; }
static void s_input(void *c, const uint8_t *f, size_t n, enum eth_ethertype_class k)
{
    struct fake *x = c;

    (void)f;
    if (x->input_count < INPUT_MAX) {
        x->input_len[x->input_count] = n;
        x->input_kind[x->input_count] = k;
    }
    ++x->input_count;
}
static void s_input_rx(void *c, size_t n, enum eth_ethertype_class k,
                       void (*read)(void *read_ctx, size_t offset, uint8_t *dst, size_t len),
                       void (*release)(void *read_ctx), void *read_ctx)
{
    struct fake *x = c;
    uint8_t b = 0;

    (void)release;     /* the glue releases a frame the stack left alone */
    if (n > 0)
        read(read_ctx, n - 1, &b, 1);
    if (x->input_count < INPUT_MAX) {
        x->input_len[x->input_count] = n;
        x->input_kind[x->input_count] = k;
        x->last_rx_byte[x->input_count] = b;
    }
    ++x->input_count;
}
static void s_link(void *c, bool up) { struct fake *x = c; x->link_changes++; x->last_link = up; }
static bool s_netif_up(void *c) { return ((struct fake *)c)->netif_is_up; }
static bool s_address(void *c, uint8_t ip[4]) { (void)c; ip[0] = 10; ip[1] = 0; ip[2] = 0; ip[3] = 7; return true; }
static bool s_busy(void *c) { return ((struct fake *)c)->busy; }
static void s_tick(void *c) { ((struct fake *)c)->ticks++; }
static bool s_udp_open(void *c, enum platform_socket s, uint16_t p, uint8_t t) { (void)c; (void)s; (void)p; (void)t; return true; }
static void s_udp_close(void *c, enum platform_socket s) { (void)c; (void)s; }
static bool s_udp_send(void *c, enum platform_socket s, const uint8_t *ip, uint16_t p, const uint8_t *d, size_t n)
{
    (void)c; (void)s; (void)ip; (void)p; (void)d; return n > 0;
}
static bool s_udp_bc(void *c, enum platform_socket s, const uint8_t *d, size_t n, uint16_t p) { (void)c; (void)s; (void)d; (void)n; (void)p; return true; }
static void s_dns_req(void *c, const char *h) { (void)c; (void)h; }
static bool s_dns_res(void *c, uint8_t *ip) { (void)c; (void)ip; return false; }

static void deliver(void *c, enum platform_socket s, const uint8_t *ip, uint16_t p, const uint8_t *d, size_t n)
{
    struct fake *x = c;

    (void)ip; (void)p; (void)d; (void)n;
    x->delivered++;
    x->delivered_socket = s;
}
static bool ref_clock(void *c) { return ((struct fake *)c)->ref_clock; }

static bool s_lease(void *c, struct platform_net_lease *out)
{
    (void)c;
    memcpy(out->netmask, (uint8_t[]){ 255, 255, 255, 0 }, 4);
    memcpy(out->gateway, (uint8_t[]){ 10, 0, 0, 1 }, 4);
    memcpy(out->dns, (uint8_t[]){ 10, 0, 0, 2 }, 4);
    out->dns_leased = true;
    return true;
}

struct rig {
    struct fake f;
    struct eth_hal hal;
    struct eth_phy eth;
    struct net_stack_ops ops;
    struct net_glue glue;
    struct platform_net_hal net;
    uint8_t rx_buf[NET_GLUE_FRAME_MAX];
    bool running;
};

static void rig_init(struct rig *r, bool with_stack)
{
    struct net_glue_env env;

    memset(r, 0, sizeof *r);
    r->hal = (struct eth_hal){ &r->f, e_read, e_write, e_m32, e_w32, e_mr, e_mw, e_clock, e_led, e_delay };
    r->eth.hal = &r->hal;
    r->eth.phy = ETH_PHY_KSZ8041NL;
    r->eth.link_up = true;
    r->running = true;
    for (unsigned i = 0; i < ETH_RING_SIZE; ++i) {
        e_w32(&r->f, ETH_TX_DESCRIPTORS + i * 8u, ETH_TX_BUFFERS + i * ETH_BUFFER_SIZE);
        e_w32(&r->f, ETH_RX_DESCRIPTORS + i * 8u, ETH_RX_BUFFERS + i * ETH_BUFFER_SIZE);
    }
    r->ops = (struct net_stack_ops){ &r->f, s_init, s_configure, s_dhcp, s_input, s_link, s_netif_up, s_address, s_tick, s_busy,
                                     s_udp_open, s_udp_close, s_udp_send, s_udp_bc, s_dns_req, s_dns_res,
                                     NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, s_lease, NULL, NULL, NULL };
    r->f.netif_is_up = true;
    env = (struct net_glue_env){ &r->eth, &r->running, deliver, ref_clock, &r->f, r->rx_buf, sizeof r->rx_buf };
    net_glue_init(&r->glue, &env, with_stack ? &r->ops : NULL);
    net_glue_fill(&r->glue, &r->net);
}

/* Place a frame into RX slot `slot` and advance the produce index. */
static void rx_put(struct rig *r, unsigned slot, size_t len, uint16_t ethertype)
{
    uint8_t frame[64] = { 0 };
    const uint32_t status = 0x40000000u | (uint32_t)(len + 3u);   /* last fragment, size field = length + CRC - 1 */

    frame[12] = (uint8_t)(ethertype >> 8);
    frame[13] = (uint8_t)ethertype;
    e_mw(&r->f, ETH_RX_BUFFERS + slot * ETH_BUFFER_SIZE, frame, sizeof frame);
    e_w32(&r->f, ETH_RX_STATUS_ARRAY + slot * 8u, status);
    r->f.regs[ETH_REG_RX_PRODUCE_INDEX] = (slot + 1u) % ETH_RING_SIZE;
}

static void test_no_stack_is_inert(void)
{
    struct rig r;
    uint8_t ip[4];

    rig_init(&r, false);
    CHECK(!r.net.link_up(r.net.ctx));
    CHECK(!r.net.udp_open(r.net.ctx, PLATFORM_SOCKET_SIP, 13000, 0));
    CHECK(!r.net.local_address(r.net.ctx, ip));
    r.net.poll(r.net.ctx);
    net_glue_tick_100ms(&r.glue);
    net_glue_tick_1s(&r.glue);
}

/* A poll or a tick from inside a TCP callback must leave the stack alone: lwIP is in the middle of a segment. */
static void test_busy_stack_is_left_alone(void)
{
    struct rig r;

    rig_init(&r, true);
    rx_put(&r, 0, 60, 0x0806);
    r.f.busy = true;
    r.net.poll(r.net.ctx);
    net_glue_tick_100ms(&r.glue);
    CHECK_EQ_INT(0, r.f.input_count);
    CHECK_EQ_INT(0, r.f.ticks);
    r.f.busy = false;
    r.net.poll(r.net.ctx);                 /* the frame waited in the ring */
    net_glue_tick_100ms(&r.glue);
    CHECK_EQ_INT(1, r.f.input_count);
    CHECK_EQ_INT(1, r.f.ticks);
}

static void test_rx_frames_reach_stack(void)
{
    struct rig r;

    rig_init(&r, true);
    rx_put(&r, 0, 60, 0x0806);
    r.net.poll(r.net.ctx);
    CHECK_EQ_INT(1, r.f.input_count);
    CHECK_EQ_INT(60, r.f.input_len[0]);
    CHECK_EQ_INT(ETH_ETHERTYPE_ARP, r.f.input_kind[0]);
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);
}

static void test_rx_burst_takes_several_descriptors(void)
{
    struct rig r;

    rig_init(&r, true);
    rx_put(&r, 0, 60, 0x0800);
    rx_put(&r, 1, 62, 0x0800);
    rx_put(&r, 2, 64 - 4, 0x86dd);
    r.net.poll(r.net.ctx);
    CHECK_EQ_INT(3, r.f.input_count);
    CHECK_EQ_INT(ETH_ETHERTYPE_IPV4, r.f.input_kind[1]);
    CHECK_EQ_INT(ETH_ETHERTYPE_OTHER, r.f.input_kind[2]);
}

static void test_rx_ignored_when_ethernet_not_running(void)
{
    struct rig r;

    rig_init(&r, true);
    r.running = false;
    rx_put(&r, 0, 60, 0x0800);
    r.net.poll(r.net.ctx);
    CHECK_EQ_INT(0, r.f.input_count);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);
}

static void test_link_up_needs_all_three(void)
{
    struct rig r;

    rig_init(&r, true);
    CHECK(r.net.link_up(r.net.ctx));
    r.f.netif_is_up = false;
    CHECK(!r.net.link_up(r.net.ctx));
    r.f.netif_is_up = true;
    r.eth.link_up = false;
    CHECK(!r.net.link_up(r.net.ctx));
    r.eth.link_up = true;
    r.eth.prefer = ETH_PREFER_ARMED;
    CHECK(!r.net.link_up(r.net.ctx));
}

static void test_tx_drops_with_success_when_link_down(void)
{
    struct rig r;
    uint8_t frame[60] = { 1, 2, 3 };

    rig_init(&r, true);
    r.eth.link_up = false;
    CHECK(net_glue_transmit(&r.glue, frame, sizeof frame));
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_TX_PRODUCE_INDEX]);
    r.eth.link_up = true;
    CHECK(net_glue_transmit(&r.glue, frame, sizeof frame));
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_TX_PRODUCE_INDEX]);
    CHECK_EQ_INT(0xc0000000u | 59u, e_m32(&r.f, ETH_TX_DESCRIPTORS + 4u));
}

static void test_dhcp_starts_after_link_up(void)
{
    struct rig r;
    struct platform_net_params p;

    rig_init(&r, true);
    memset(&p, 0, sizeof p);
    p.dhcp = true;
    r.net.stack_init(r.net.ctx, &p);
    r.net.netif_configure(r.net.ctx, &p);
    CHECK_EQ_INT(1, r.f.configures);
    r.eth.link_up = false;
    net_glue_tick_100ms(&r.glue);
    CHECK_EQ_INT(0, r.f.dhcp_starts);
    r.eth.link_up = true;
    net_glue_tick_100ms(&r.glue);
    net_glue_tick_100ms(&r.glue);
    CHECK_EQ_INT(1, r.f.dhcp_starts);
    CHECK_EQ_INT(3, r.f.ticks);   /* the stack timers run on every call */
}

static void test_static_address_never_starts_dhcp(void)
{
    struct rig r;
    struct platform_net_params p;

    rig_init(&r, true);
    memset(&p, 0, sizeof p);
    r.net.netif_configure(r.net.ctx, &p);
    net_glue_tick_100ms(&r.glue);
    CHECK_EQ_INT(0, r.f.dhcp_starts);
}

static void test_udp_rx_is_delivered(void)
{
    struct rig r;
    const uint8_t ip[4] = { 1, 2, 3, 4 };
    const uint8_t data[2] = { 0, 1 };

    rig_init(&r, true);
    net_glue_udp_rx(&r.glue, PLATFORM_SOCKET_RTP, ip, 5004, data, sizeof data);
    CHECK_EQ_INT(1, r.f.delivered);
    CHECK_EQ_INT(PLATFORM_SOCKET_RTP, r.f.delivered_socket);
}

static void test_ref_clock_callback(void)
{
    struct rig r;

    rig_init(&r, true);
    CHECK(!r.net.ref_clock_running(r.net.ctx));
    r.f.ref_clock = true;
    CHECK(r.net.ref_clock_running(r.net.ctx));
}

static void test_lease_is_forwarded_and_absent_without_a_stack(void)
{
    struct rig r;
    struct platform_net_lease lease;

    rig_init(&r, true);
    CHECK(r.net.lease(r.net.ctx, &lease));
    CHECK_EQ_INT(1, lease.gateway[3]);
    CHECK(lease.dns_leased);
    rig_init(&r, false);
    CHECK(!r.net.lease(r.net.ctx, &lease));
    rig_init(&r, true);
    r.ops.lease = NULL;
    CHECK(!r.net.lease(r.net.ctx, &lease));
}


static struct rig *g_nest_rig;
static bool g_nested;
/* A stack that polls the network from inside its input (a DNS wait, telnet back-pressure): the frame being processed was released
 * first, so the nested poll takes the next one and the outer poll does not rewind the consume index. */
static void s_input_rx_nesting(void *c, size_t n, enum eth_ethertype_class k,
                               void (*read)(void *read_ctx, size_t offset, uint8_t *dst, size_t len),
                               void (*release)(void *read_ctx), void *read_ctx)
{
    struct fake *x = c;
    uint8_t b = 0;

    (void)k;
    read(read_ctx, 0, &b, 1);
    release(read_ctx);
    if (x->input_count < INPUT_MAX)
        x->input_len[x->input_count] = n;
    ++x->input_count;
    if (!g_nested) {
        g_nested = true;
        g_nest_rig->net.poll(g_nest_rig->net.ctx);
    }
}

static void test_nested_poll_takes_each_frame_once(void)
{
    struct rig r;

    rig_init(&r, true);
    r.ops.input_rx = s_input_rx_nesting;
    r.glue.env.rx_buf = NULL;
    r.glue.env.rx_buf_cap = 0;
    g_nest_rig = &r;
    g_nested = false;
    rx_put(&r, 0, 60, 0x0800);
    rx_put(&r, 1, 60, 0x0800);
    r.net.poll(r.net.ctx);
    CHECK_EQ_INT(2, r.f.input_count);
    CHECK_EQ_INT(2, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);
}

static void test_streaming_tx_and_rx(void)
{
    struct rig r;
    struct eth_tx_slot slot;
    const uint8_t part1[20] = { 1, 2, 3 };
    const uint8_t part2[40] = { 4, 5, 6 };

    rig_init(&r, true);
    r.ops.input_rx = s_input_rx;
    r.glue.env.rx_buf = NULL;
    r.glue.env.rx_buf_cap = 0;

    rx_put(&r, 0, 60, 0x0800);
    r.f.ram[ETH_RX_BUFFERS - ETH_RAM_BASE + 59] = 0xa5;
    r.net.poll(r.net.ctx);
    CHECK_EQ_INT(1, r.f.input_count);
    CHECK_EQ_INT(60, r.f.input_len[0]);
    CHECK_EQ_INT(ETH_ETHERTYPE_IPV4, r.f.input_kind[0]);
    CHECK_EQ_INT(0xa5, r.f.last_rx_byte[0]);
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);

    r.eth.link_up = false;
    CHECK(!net_glue_tx_begin(&r.glue, sizeof part1 + sizeof part2, &slot));
    r.eth.link_up = true;
    CHECK(net_glue_tx_begin(&r.glue, sizeof part1 + sizeof part2, &slot));
    net_glue_tx_write(&r.glue, &slot, part1, sizeof part1);
    net_glue_tx_write(&r.glue, &slot, part2, sizeof part2);
    net_glue_tx_commit(&r.glue, &slot);
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_TX_PRODUCE_INDEX]);
    CHECK_EQ_INT(0, memcmp(part1, &r.f.ram[ETH_TX_BUFFERS - ETH_RAM_BASE], sizeof part1));
    CHECK_EQ_INT(0, memcmp(part2, &r.f.ram[ETH_TX_BUFFERS - ETH_RAM_BASE + sizeof part1], sizeof part2));
}

int main(void)
{
    RUN(test_no_stack_is_inert);
    RUN(test_rx_frames_reach_stack);
    RUN(test_busy_stack_is_left_alone);
    RUN(test_rx_burst_takes_several_descriptors);
    RUN(test_rx_ignored_when_ethernet_not_running);
    RUN(test_link_up_needs_all_three);
    RUN(test_tx_drops_with_success_when_link_down);
    RUN(test_dhcp_starts_after_link_up);
    RUN(test_nested_poll_takes_each_frame_once);
    RUN(test_static_address_never_starts_dhcp);
    RUN(test_udp_rx_is_delivered);
    RUN(test_ref_clock_callback);
    RUN(test_lease_is_forwarded_and_absent_without_a_stack);
    RUN(test_streaming_tx_and_rx);
    return test_report("net_glue");
}
