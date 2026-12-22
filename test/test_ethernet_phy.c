/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "net/ethernet_phy.h"
#include "test.h"

/* Fake EMAC + PHY. MDIO is modelled at the register level: MCMD/MADR/MWTD/MRDD/MIND. */
enum { LOG_MAX = 64, RAM_SIZE = 0x4000 };

struct mdio_write { uint8_t reg; uint16_t value; };

struct fake {
    uint32_t regs[ETH_REG_COUNT];
    uint16_t phy[32];
    uint8_t ram[RAM_SIZE];
    bool busy_forever;
    bool reset_sticks;
    uint32_t mdio_read_count;
    uint8_t mdio_read_log[256];
    struct mdio_write writes[LOG_MAX];
    size_t write_count;
    bool led;
    int led_changes;
    bool clock_stopped;
    unsigned clock_checks;
    unsigned datapath_resets;   /* Command writes with TxReset and RxReset */
    uint32_t mac1_resets;       /* every MAC1 reset bit ever written */
    uint32_t delays;
    struct eth_event events[16];
    size_t event_count;
    int bad_mem;
    int id_garbage_reads;     /* next reads of MII register 2 return 0xffff */
};

static uint32_t f_read(void *c, enum eth_reg r)
{
    struct fake *f = c;
    if (r == ETH_REG_MIND) return f->busy_forever ? 1u : 0u;
    if (r == ETH_REG_MRDD) {
        if (f->mdio_read_count < sizeof f->mdio_read_log)
            f->mdio_read_log[f->mdio_read_count] = (uint8_t)f->regs[ETH_REG_MADR];
        ++f->mdio_read_count;
        if ((f->regs[ETH_REG_MADR] & 31u) == 2u && f->id_garbage_reads > 0) {
            --f->id_garbage_reads;
            return 0xffffu;
        }
        return f->phy[f->regs[ETH_REG_MADR] & 31u];
    }
    return f->regs[r];
}

static void f_write(void *c, enum eth_reg r, uint32_t v)
{
    struct fake *f = c;
    if (r == ETH_REG_MWTD) {
        uint8_t reg = (uint8_t)(f->regs[ETH_REG_MADR] & 31u);
        if (f->write_count < LOG_MAX) {
            f->writes[f->write_count].reg = reg;
            f->writes[f->write_count].value = (uint16_t)v;
            ++f->write_count;
        }
        if (reg == 0 && (v & 0x8000u) != 0 && !f->reset_sticks) v &= ~0x8000u;
        f->phy[reg] = (uint16_t)v;
        return;
    }
    if (r == ETH_REG_COMMAND) {
        if ((v & 0x38u) == 0x30u)   /* not the full reset, which also has RegReset */
            ++f->datapath_resets;
        v &= ~0x38u;   /* the reset bits clear themselves */
    }
    if (r == ETH_REG_INT_CLEAR)
        f->regs[ETH_REG_INT_STATUS] &= ~v;
    if (r == ETH_REG_MAC1)
        f->mac1_resets |= v & 0xcf00u;
    f->regs[r] = v;
}

static bool in_ram(struct fake *f, uint32_t addr, size_t len)
{
    if (addr < ETH_RAM_BASE || addr - ETH_RAM_BASE + len > RAM_SIZE) { ++f->bad_mem; return false; }
    return true;
}
static uint32_t f_m32(void *c, uint32_t a)
{
    struct fake *f = c; uint32_t v = 0;
    if (in_ram(f, a, 4)) memcpy(&v, &f->ram[a - ETH_RAM_BASE], 4);
    return v;
}
static void f_w32(void *c, uint32_t a, uint32_t v)
{
    struct fake *f = c;
    if (in_ram(f, a, 4)) memcpy(&f->ram[a - ETH_RAM_BASE], &v, 4);
}
static void f_mr(void *c, uint32_t a, uint8_t *d, size_t n)
{
    struct fake *f = c;
    if (in_ram(f, a, n)) memcpy(d, &f->ram[a - ETH_RAM_BASE], n);
}
static void f_mw(void *c, uint32_t a, const uint8_t *s, size_t n)
{
    struct fake *f = c;
    if (in_ram(f, a, n)) memcpy(&f->ram[a - ETH_RAM_BASE], s, n);
}
static bool f_clock(void *c)
{
    struct fake *f = c;
    ++f->clock_checks;
    return !f->clock_stopped;
}
static void f_led(void *c, bool on)
{
    struct fake *f = c;
    if (f->led != on) ++f->led_changes;
    f->led = on;
}
static void f_delay(void *c, uint32_t loops) { ((struct fake *)c)->delays += loops; }
static void f_event(void *c, const struct eth_event *ev)
{
    struct fake *f = c;
    if (f->event_count < 16) f->events[f->event_count++] = *ev;
}

static const struct eth_hal hal = {
    NULL, f_read, f_write, f_m32, f_w32, f_mr, f_mw, f_clock, f_led, f_delay};

static const uint8_t mac[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};

static struct eth_hal hal_for(struct fake *f)
{
    struct eth_hal h = hal;
    h.ctx = f;
    return h;
}

/* Fixture: fake, hal and driver wired together. */
struct rig { struct fake f; struct eth_hal h; struct eth_phy e; };

static void rig_init(struct rig *r, enum eth_mode mode, uint8_t rev, uint16_t id1, uint16_t id2)
{
    memset(r, 0, sizeof *r);
    r->f.phy[2] = id1;
    r->f.phy[3] = id2;
    r->h = hal_for(&r->f);
    CHECK_EQ_INT(ETH_OK, eth_phy_init(&r->e, &r->h, mac, mode, rev));
    eth_phy_set_event_sink(&r->e, f_event, &r->f);
}

static void rig_init_phy(struct rig *r, enum eth_phy_id phy, enum eth_mode mode, uint8_t rev)
{
    static const uint16_t id1[] = {0, 0x0181, 0x0181, 0x0022, 0x0022, 0x0022};
    static const uint16_t id2[] = {0, 0xb8a0, 0xb8b0, 0x1510, 0x1550, 0x1560};
    rig_init(r, mode, rev, id1[phy], id2[phy]);
    r->e.debug = true;
}

static void clear_log(struct rig *r)
{
    r->f.write_count = 0;
    r->f.event_count = 0;
    r->f.mdio_read_count = 0;
}

/* ---- identification ---- */

static void identification(void)
{
    struct rig r;
    enum eth_phy_id id = ETH_PHY_KSZ8081RNA;
    static const struct { uint16_t id1, id2; enum eth_phy_id want; } cases[] = {
        {0x0181, 0xb8a0, ETH_PHY_DM9161A},   {0x0181, 0xb8b0, ETH_PHY_DM9161B},
        {0x0181, 0xb8c0, ETH_PHY_NONE},      {0x0022, 0x1510, ETH_PHY_KSZ8041NL},
        {0x0022, 0x1550, ETH_PHY_KSZ8031RNL},{0x0022, 0x1560, ETH_PHY_KSZ8081RNA},
        {0x0022, 0x1570, ETH_PHY_KSZ8041NL}, {0x0022, 0x1400, ETH_PHY_KSZ8041NL},
        {0x0022, 0x2550, ETH_PHY_NONE},      {0x0023, 0x1550, ETH_PHY_NONE},
        {0xffff, 0xffff, ETH_PHY_NONE},      {0x0000, 0x0000, ETH_PHY_NONE}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        rig_init(&r, ETH_MODE_AUTO, 0, cases[i].id1, cases[i].id2);
        id = ETH_PHY_KSZ8081RNA;
        CHECK_EQ_INT(ETH_OK, eth_phy_identify(&r.e, &id));
        CHECK_EQ_INT(cases[i].want, id);
    }
    /* Only register 2 is read when the first ID does not match anything. */
    rig_init(&r, ETH_MODE_AUTO, 0, 0x0023, 0x1550);
    (void)eth_phy_identify(&r.e, &id);
    CHECK_EQ_INT(1, r.f.mdio_read_count);
    CHECK_EQ_INT(ETH_ERR_INVALID, eth_phy_identify(&r.e, NULL));

    CHECK_EQ_STR("DM9161A", eth_phy_name(ETH_PHY_DM9161A));
    CHECK_EQ_STR("DM9161B", eth_phy_name(ETH_PHY_DM9161B));
    CHECK_EQ_STR("KSZ8041NL", eth_phy_name(ETH_PHY_KSZ8041NL));
    CHECK_EQ_STR("KSZ8031RNL", eth_phy_name(ETH_PHY_KSZ8031RNL));
    CHECK_EQ_STR("KSZ8081RNA", eth_phy_name(ETH_PHY_KSZ8081RNA));
    CHECK_EQ_STR("error", eth_phy_name(ETH_PHY_NONE));
    CHECK_EQ_STR("10HDX", eth_speed_name(ETH_SPEED_10_HALF));
    CHECK_EQ_STR("100FDX", eth_speed_name(ETH_SPEED_100_FULL));
    CHECK_EQ_STR("?", eth_speed_name((enum eth_speed)5));
    CHECK_EQ_STR("MDI", eth_mdix_name(false));
    CHECK_EQ_STR("MDI-X", eth_mdix_name(true));
}

/* ---- MDIO and timeouts ---- */

static void mdio_timeouts(void)
{
    struct rig r;
    uint16_t v = 0;
    rig_init_phy(&r, ETH_PHY_DM9161A, ETH_MODE_AUTO, 0);
    CHECK_EQ_INT(ETH_ERR_INVALID, eth_mdio_read(&r.e, 32, &v));
    CHECK_EQ_INT(ETH_ERR_INVALID, eth_mdio_write(&r.e, 32, 0));
    CHECK_EQ_INT(ETH_OK, eth_mdio_read(&r.e, 2, &v));
    CHECK_EQ_INT(0x0181, v);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_MCMD]);

    CHECK_EQ_INT(0, r.e.mdio_fail);

    r.f.busy_forever = true;
    CHECK_EQ_INT(ETH_ERR_TIMEOUT, eth_mdio_read(&r.e, 2, &v));
    CHECK_EQ_INT(ETH_MDIO_FAIL_READ | 2, r.e.mdio_fail);
    CHECK_EQ_INT(ETH_ERR_TIMEOUT, eth_mdio_write(&r.e, 4, 0));
    CHECK_EQ_INT(ETH_MDIO_FAIL_WRITE | 4, r.e.mdio_fail);
    CHECK_EQ_INT(ETH_ERR_TIMEOUT, eth_link_poll(&r.e));
    CHECK_EQ_INT(ETH_ERR_TIMEOUT, eth_start(&r.e));

    /* PHY reset bit that never self-clears. */
    rig_init_phy(&r, ETH_PHY_DM9161A, ETH_MODE_AUTO, 0);
    r.f.reset_sticks = true;
    CHECK_EQ_INT(ETH_ERR_TIMEOUT, eth_phy_configure(&r.e, ETH_MODE_AUTO));
    CHECK(r.f.mdio_read_count >= ETH_RESET_POLL_LIMIT);

    /* Unknown PHY is reported as an error and nothing after reset is written. */
    rig_init(&r, ETH_MODE_AUTO, 0, 0x1234, 0x5678);
    CHECK_EQ_INT(ETH_ERR_NO_PHY, eth_phy_configure(&r.e, ETH_MODE_AUTO));
    CHECK_EQ_INT(1, r.f.write_count);
    CHECK_EQ_INT(ETH_PHY_NONE, r.e.phy);
    CHECK_EQ_INT(ETH_ERR_NO_PHY, eth_start(&r.e));
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_SA0]);
}

/* ---- configure ---- */

static void check_writes(const struct rig *r, const struct mdio_write *want, size_t n)
{
    CHECK_EQ_INT(n, r->f.write_count);
    for (size_t i = 0; i < n && i < r->f.write_count; ++i) {
        CHECK_EQ_INT(want[i].reg, r->f.writes[i].reg);
        CHECK_EQ_INT(want[i].value, r->f.writes[i].value);
    }
}

static void configure_modes(void)
{
    struct rig r;
    static const struct { enum eth_mode mode; uint16_t mac2; uint32_t supp_after; uint32_t cmd; uint16_t ipgt; uint16_t ctl; } forced[] = {
        {ETH_MODE_10_HALF, 0x30, 0x000, 0x200 | 0x240, 0x12, 0x0000},
        {ETH_MODE_10_FULL, 0x31, 0x000, 0x200 | 0x640, 0x15, 0x0100},
        {ETH_MODE_100_HALF, 0x30, 0x100, 0x200 | 0x240, 0x12, 0x2000},
        {ETH_MODE_100_FULL, 0x31, 0x100, 0x200 | 0x640, 0x15, 0x2100}};

    rig_init_phy(&r, ETH_PHY_DM9161A, ETH_MODE_AUTO, 0);
    CHECK_EQ_INT(ETH_OK, eth_phy_configure(&r.e, ETH_MODE_AUTO));
    {
        const struct mdio_write w[] = {{0, 0x8000}, {4, 0x01e1}, {0, 0x1200}};
        check_writes(&r, w, 3);
    }
    CHECK_EQ_INT(0x18, r.f.regs[ETH_REG_MCFG]);
    CHECK_EQ_INT(0x200, r.f.regs[ETH_REG_COMMAND]);
    CHECK_EQ_INT(0x100, r.f.regs[ETH_REG_SUPP]);
    CHECK_EQ_INT(ETH_PHY_DM9161A, r.e.phy);
    CHECK_EQ_INT(1, r.f.event_count);
    CHECK_EQ_INT(ETH_EVENT_PHY_IDENTIFIED, r.f.events[0].kind);

    for (size_t i = 0; i < sizeof forced / sizeof forced[0]; ++i) {
        const struct mdio_write w[] = {{0, 0x8000}, {0, forced[i].ctl}};
        rig_init_phy(&r, ETH_PHY_KSZ8081RNA, forced[i].mode, 0);
        CHECK_EQ_INT(ETH_OK, eth_phy_configure(&r.e, forced[i].mode));
        check_writes(&r, w, 2);
        CHECK_EQ_INT(forced[i].mac2, r.f.regs[ETH_REG_MAC2]);
        CHECK_EQ_INT(forced[i].supp_after, r.f.regs[ETH_REG_SUPP]);
        CHECK_EQ_INT(forced[i].cmd, r.f.regs[ETH_REG_COMMAND]);
        CHECK_EQ_INT(forced[i].ipgt, r.f.regs[ETH_REG_IPGT]);
    }

    rig_init_phy(&r, ETH_PHY_KSZ8031RNL, ETH_MODE_AUTO_PREFER_10M, 0);
    CHECK_EQ_INT(ETH_OK, eth_phy_configure(&r.e, ETH_MODE_AUTO_PREFER_10M));
    {
        const struct mdio_write w[] = {{0, 0x8000}, {4, 0x0061}, {0, 0x1200}};
        check_writes(&r, w, 3);
    }
    /* A mode byte above 5 (e.g. 0xff from erased settings): the PHY is reset and identified, nothing
     * mode specific is written and success is reported (the former deviation D2 rejected it, which left the network down; withdrawn). */
    rig_init_phy(&r, ETH_PHY_KSZ8031RNL, ETH_MODE_AUTO, 0);
    r.f.regs[ETH_REG_MAC2] = 0x77;
    CHECK_EQ_INT(ETH_OK, eth_phy_configure(&r.e, (enum eth_mode)0xff));
    {
        const struct mdio_write w[] = {{0, 0x8000}};
        check_writes(&r, w, 1);
    }
    CHECK_EQ_INT(0x77, r.f.regs[ETH_REG_MAC2]);

    /* Full -> half clears the Command full-duplex bit. */
    rig_init_phy(&r, ETH_PHY_DM9161A, ETH_MODE_AUTO, 0);
    (void)eth_phy_configure(&r.e, ETH_MODE_100_FULL);
    (void)eth_phy_configure(&r.e, ETH_MODE_10_HALF);
    CHECK_EQ_INT(0x30, r.f.regs[ETH_REG_MAC2]);
    CHECK_EQ_INT(0x200 | 0x240, r.f.regs[ETH_REG_COMMAND]);
    CHECK_EQ_INT(0x000, r.f.regs[ETH_REG_SUPP]); /* cleared by the half-speed path */

    /* Power-down toggles only MII control bit 11. */
    rig_init_phy(&r, ETH_PHY_DM9161A, ETH_MODE_AUTO, 0);
    r.f.phy[0] = 0x1234;
    CHECK_EQ_INT(ETH_OK, eth_phy_power_down(&r.e, true));
    CHECK_EQ_INT(0x1234 | 0x0800, r.f.phy[0]);
    CHECK_EQ_INT(ETH_OK, eth_phy_power_down(&r.e, false));
    CHECK_EQ_INT(0x1234 & ~0x0800, r.f.phy[0]);
}

/* ---- start ---- */

static void start_sequence(void)
{
    struct rig r;
    uint32_t base;
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO, 0);
    r.f.regs[ETH_REG_PCONP] = 0x00000001;
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));
    CHECK_EQ_INT(0x40000001, r.f.regs[ETH_REG_PCONP]);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_PINSEL2]); /* no workaround */
    CHECK(r.f.clock_checks >= 1);          /* after the PHY soft reset */
    CHECK_EQ_INT(1, r.f.datapath_resets);
    CHECK_EQ_INT(0xcf00, r.f.mac1_resets);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_MAC1] & ~1u);
    CHECK_EQ_INT(0xc12, r.f.regs[ETH_REG_IPGR]);
    CHECK_EQ_INT(0x370f, r.f.regs[ETH_REG_CLRT]);
    CHECK_EQ_INT(0x600, r.f.regs[ETH_REG_MAXF]);
    CHECK_EQ_INT(0x5544, r.f.regs[ETH_REG_SA0]); /* mac[4] | mac[5] << 8: pairs in reverse order */
    CHECK_EQ_INT(0x3322, r.f.regs[ETH_REG_SA1]);
    CHECK_EQ_INT(0x1100, r.f.regs[ETH_REG_SA2]);
    CHECK_EQ_INT(ETH_TX_DESCRIPTORS, r.f.regs[ETH_REG_TX_DESCRIPTOR]);
    CHECK_EQ_INT(ETH_TX_STATUS_ARRAY, r.f.regs[ETH_REG_TX_STATUS]);
    CHECK_EQ_INT(3, r.f.regs[ETH_REG_TX_DESCRIPTOR_NUMBER]);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_TX_PRODUCE_INDEX]);
    CHECK_EQ_INT(ETH_RX_DESCRIPTORS, r.f.regs[ETH_REG_RX_DESCRIPTOR]);
    CHECK_EQ_INT(ETH_RX_STATUS_ARRAY, r.f.regs[ETH_REG_RX_STATUS]);
    CHECK_EQ_INT(3, r.f.regs[ETH_REG_RX_DESCRIPTOR_NUMBER]);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);
    CHECK_EQ_INT(0x22, r.f.regs[ETH_REG_RX_FILTER_CTRL]);
    CHECK_EQ_INT(0xffff, r.f.regs[ETH_REG_INT_CLEAR]);
    CHECK_EQ_INT(0x200 | 1 | 2, r.f.regs[ETH_REG_COMMAND]);
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_MAC1]);
    CHECK_EQ_INT(ETH_PREFER_IDLE, r.e.prefer);
    CHECK_EQ_INT(0, r.f.bad_mem);
    for (uint32_t i = 0; i < 4; ++i) {
        base = (uint32_t)(ETH_TX_DESCRIPTORS - ETH_RAM_BASE) + i * 8u;
        CHECK_EQ_INT(ETH_TX_BUFFERS + i * 0x600u, f_m32(&r.f, ETH_RAM_BASE + base));
        CHECK_EQ_INT(0x800005ff, f_m32(&r.f, ETH_RAM_BASE + base + 4));
        base = (uint32_t)(ETH_RX_DESCRIPTORS - ETH_RAM_BASE) + i * 8u;
        CHECK_EQ_INT(ETH_RX_BUFFERS + i * 0x600u, f_m32(&r.f, ETH_RAM_BASE + base));
        CHECK_EQ_INT(0x800005ff, f_m32(&r.f, ETH_RAM_BASE + base + 4));
    }
    CHECK_EQ_INT(0x7fe00000u, ETH_TX_BUFFERS);
    CHECK_EQ_INT(0x7fe01800u, ETH_RX_BUFFERS);
    CHECK_EQ_INT(0x7fe03f90u, ETH_TX_DESCRIPTORS);
    CHECK_EQ_INT(0x7fe03fb0u, ETH_TX_STATUS_ARRAY);
    CHECK_EQ_INT(0x7fe03fc0u, ETH_RX_DESCRIPTORS);
    CHECK_EQ_INT(0x7fe03fe0u, ETH_RX_STATUS_ARRAY);

    /* Module-id workaround. The 10 Mbit preference is not armed on a DM PHY. */
    rig_init_phy(&r, ETH_PHY_DM9161B, ETH_MODE_AUTO_PREFER_10M, 0);
    r.f.regs[ETH_REG_MODULE_ID] = 0x39022000;
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));
    CHECK_EQ_INT(0x50151105, r.f.regs[ETH_REG_PINSEL2]);
    CHECK_EQ_INT(ETH_EVENT_PIN_WORKAROUND, r.f.events[0].kind);
    CHECK_EQ_INT(ETH_PREFER_IDLE, r.e.prefer);
    CHECK(!eth_prefer_pending(&r.e));
    /* Start-up negotiates plain auto, not the 10M-only advertisement. */
    CHECK_EQ_INT(0x01e1, r.f.writes[1].value);
    CHECK_EQ_INT(ETH_MODE_AUTO_PREFER_10M, r.e.mode);

    CHECK_EQ_INT(ETH_OK, eth_phy_init(&r.e, &r.h, mac, (enum eth_mode)0xff, 0));
    CHECK_EQ_INT(0xff, (int)r.e.mode);
    CHECK_EQ_INT(ETH_ERR_INVALID, eth_phy_init(&r.e, NULL, mac, ETH_MODE_AUTO, 0));
}

/* ---- TX ring ---- */

static void tx_ring(void)
{
    struct rig r;
    uint8_t frame[100];
    bool queued = true;
    uint32_t desc;
    for (size_t i = 0; i < sizeof frame; ++i) frame[i] = (uint8_t)i;
    rig_init_phy(&r, ETH_PHY_DM9161A, ETH_MODE_AUTO, 0);
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));

    CHECK_EQ_INT(ETH_OK, eth_tx_frame(&r.e, frame, sizeof frame, &queued));
    CHECK(queued);
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_TX_PRODUCE_INDEX]);
    desc = ETH_TX_DESCRIPTORS;
    CHECK_EQ_INT(99u | 0xc0000000u, f_m32(&r.f, desc + 4));
    CHECK_EQ_INT(0, memcmp(frame, &r.f.ram[ETH_TX_BUFFERS - ETH_RAM_BASE], sizeof frame));

    /* Consumer index 0, producer 1, then 2, 3: the third queue would reach the consumer. */
    CHECK_EQ_INT(ETH_OK, eth_tx_frame(&r.e, frame, 60, &queued)); CHECK(queued);
    CHECK_EQ_INT(ETH_OK, eth_tx_frame(&r.e, frame, 60, &queued)); CHECK(queued);
    CHECK_EQ_INT(3, r.f.regs[ETH_REG_TX_PRODUCE_INDEX]);
    CHECK_EQ_INT(ETH_OK, eth_tx_frame(&r.e, frame, 60, &queued));
    CHECK(!queued);
    CHECK_EQ_INT(1, r.e.counters.tx_dropped);
    CHECK_EQ_INT(3, r.f.regs[ETH_REG_TX_PRODUCE_INDEX]);
    CHECK_EQ_INT(ETH_OK, eth_tx_frame(&r.e, frame, 60, &queued));
    CHECK_EQ_INT(2, r.e.counters.tx_dropped);

    /* Hardware consumes two: producer wraps 3 -> 0. */
    r.f.regs[ETH_REG_TX_CONSUME_INDEX] = 2;
    CHECK_EQ_INT(ETH_OK, eth_tx_frame(&r.e, frame, 60, &queued));
    CHECK(queued);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_TX_PRODUCE_INDEX]);
    CHECK_EQ_INT(59u | 0xc0000000u, f_m32(&r.f, ETH_TX_DESCRIPTORS + 3 * 8 + 4));
    CHECK_EQ_INT(0, memcmp(frame, &r.f.ram[ETH_TX_BUFFERS - ETH_RAM_BASE + 3 * 0x600], 60));

    /* Maximum size fits; larger or empty is rejected without touching the ring. */
    r.f.regs[ETH_REG_TX_CONSUME_INDEX] = 3;
    {
        uint8_t big[ETH_BUFFER_SIZE + 1] = {0};
        CHECK_EQ_INT(ETH_OK, eth_tx_frame(&r.e, big, ETH_BUFFER_SIZE, &queued));
        CHECK(queued);
        CHECK_EQ_INT(ETH_ERR_INVALID, eth_tx_frame(&r.e, big, sizeof big, &queued));
        CHECK(!queued);
        CHECK_EQ_INT(ETH_ERR_INVALID, eth_tx_frame(&r.e, big, 0, &queued));
    }
    r.f.regs[ETH_REG_TX_CONSUME_INDEX] = 7;
    CHECK_EQ_INT(ETH_ERR_INVALID, eth_tx_frame(&r.e, frame, 60, &queued));
    CHECK_EQ_INT(0, r.f.bad_mem);
}

/* ---- RX ring ---- */

static void rx_put(struct rig *r, uint32_t slot, uint32_t status, const uint8_t *data, size_t len)
{
    f_w32(&r->f, ETH_RX_STATUS_ARRAY + slot * 8u, status);
    if (data != NULL) f_mw(&r->f, ETH_RX_BUFFERS + slot * 0x600u, data, len);
}

static void rx_ring(void)
{
    struct rig r;
    uint8_t in[200], out[0x600];
    struct eth_rx_frame fr;
    const uint32_t ok = 0x40000000u;
    for (size_t i = 0; i < sizeof in; ++i) in[i] = (uint8_t)(i + 1);
    rig_init_phy(&r, ETH_PHY_DM9161A, ETH_MODE_AUTO, 0);
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));

    /* Empty ring. */
    CHECK_EQ_INT(ETH_OK, eth_rx_poll(&r.e, out, sizeof out, &fr));
    CHECK_EQ_INT(ETH_RX_EMPTY, fr.outcome);

    /* IPv4 frame: status size field is frame length + CRC - 1. */
    in[12] = 0x08; in[13] = 0x00;
    rx_put(&r, 0, ok | (64u + 4u - 1u), in, 64);
    r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = 1;
    CHECK_EQ_INT(ETH_OK, eth_rx_poll(&r.e, out, sizeof out, &fr));
    CHECK_EQ_INT(ETH_RX_FRAME, fr.outcome);
    CHECK_EQ_INT(64, fr.length);
    CHECK_EQ_INT(ETH_ETHERTYPE_IPV4, fr.ethertype);
    CHECK_EQ_INT(0, memcmp(in, out, 64));
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);
    CHECK_EQ_INT(ETH_RX_EMPTY, (eth_rx_poll(&r.e, out, sizeof out, &fr), fr.outcome));

    /* ARP, then another ethertype. */
    in[12] = 0x08; in[13] = 0x06;
    rx_put(&r, 1, ok | 63u, in, 60);
    in[12] = 0x86; in[13] = 0xdd;
    rx_put(&r, 2, ok | 63u, in, 60);
    r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = 3;
    (void)eth_rx_poll(&r.e, out, sizeof out, &fr);
    CHECK_EQ_INT(ETH_ETHERTYPE_ARP, fr.ethertype);
    (void)eth_rx_poll(&r.e, out, sizeof out, &fr);
    CHECK_EQ_INT(ETH_ETHERTYPE_OTHER, fr.ethertype);
    CHECK_EQ_INT(ETH_RX_FRAME, fr.outcome);
    CHECK_EQ_INT(3, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);

    /* Slot 3 then wrap to 0. Status bits 31 (Error) and 26 (RangeError) are outside the
     * accept mask, so such a frame is still delivered and nothing is counted. */
    rx_put(&r, 3, ok | 0x80000000u | 0x04000000u | 63u, in, 60);
    r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = 0;
    CHECK_EQ_INT(ETH_OK, eth_rx_poll(&r.e, out, sizeof out, &fr));
    CHECK_EQ_INT(ETH_RX_FRAME, fr.outcome);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_RX_CONSUME_INDEX]); /* wrapped */
    CHECK_EQ_INT(0, r.e.counters.rx_error);

    /* Without the last-fragment flag the descriptor is rejected silently. */
    rx_put(&r, 0, 63u, in, 60);
    r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = 1;
    CHECK_EQ_INT(ETH_OK, eth_rx_poll(&r.e, out, sizeof out, &fr));
    CHECK_EQ_INT(ETH_RX_DROPPED, fr.outcome);
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);
    CHECK_EQ_INT(0, r.e.counters.rx_error);

    /* Reject and count each error bit; consumption still advances. */
    static const struct { uint32_t bit; int which; } errs[] = {
        {0x20000000u, 0}, {0x10000000u, 1}, {0x00800000u, 2}, {0x08000000u, 3},
        {0x02000000u, 3}, {0x01000000u, 3}};
    for (size_t i = 0; i < sizeof errs / sizeof errs[0]; ++i) {
        uint32_t before[4] = {r.e.counters.rx_no_descriptor, r.e.counters.rx_overrun,
                              r.e.counters.rx_crc, r.e.counters.rx_error};
        uint32_t slot = r.f.regs[ETH_REG_RX_CONSUME_INDEX];
        rx_put(&r, slot, ok | errs[i].bit | 63u, in, 60);
        r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = (slot + 1u) % 4u;
        CHECK_EQ_INT(ETH_OK, eth_rx_poll(&r.e, out, sizeof out, &fr));
        CHECK_EQ_INT(ETH_RX_DROPPED, fr.outcome);
        CHECK_EQ_INT((slot + 1u) % 4u, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);
        CHECK_EQ_INT(before[3] + 1u, r.e.counters.rx_error);
        if (errs[i].which < 3) {
            uint32_t after[3] = {r.e.counters.rx_no_descriptor, r.e.counters.rx_overrun, r.e.counters.rx_crc};
            CHECK_EQ_INT(before[errs[i].which] + 1u, after[errs[i].which]);
        }
    }
    CHECK_EQ_INT(1, r.e.counters.rx_no_descriptor);
    CHECK_EQ_INT(1, r.e.counters.rx_overrun);
    CHECK_EQ_INT(1, r.e.counters.rx_crc);
    CHECK_EQ_INT(6, r.e.counters.rx_error);
    CHECK_EQ_INT(0, r.e.counters.rx_ring_full);   /* one frame waiting at a time so far */

    /* A full ring (3 of 4 descriptors waiting) is counted once per poll that finds it full. */
    {
        const uint32_t c0 = r.f.regs[ETH_REG_RX_CONSUME_INDEX];
        for (uint32_t k = 0; k < 3u; ++k)
            rx_put(&r, (c0 + k) % 4u, ok | 63u, in, 60);
        r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = (c0 + 3u) % 4u;
        CHECK_EQ_INT(ETH_OK, eth_rx_poll(&r.e, out, sizeof out, &fr));
        CHECK_EQ_INT(1, r.e.counters.rx_ring_full);
        CHECK_EQ_INT(ETH_OK, eth_rx_poll(&r.e, out, sizeof out, &fr));   /* 2 waiting: not full */
        CHECK_EQ_INT(ETH_OK, eth_rx_poll(&r.e, out, sizeof out, &fr));
        CHECK_EQ_INT(ETH_RX_FRAME, fr.outcome);
        CHECK_EQ_INT(1, r.e.counters.rx_ring_full);
        CHECK_EQ_INT((c0 + 3u) % 4u, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);
    }

    /* Size-field rules: 3 rejected, 4 is a one-byte frame, 0x5ff is the largest. */
    r.f.regs[ETH_REG_RX_CONSUME_INDEX] = 0;
    r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = 1;
    rx_put(&r, 0, ok | 3u, in, 8);
    (void)eth_rx_poll(&r.e, out, sizeof out, &fr);
    CHECK_EQ_INT(ETH_RX_DROPPED, fr.outcome);
    r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = 2;
    rx_put(&r, 1, ok | 4u, in, 8);
    (void)eth_rx_poll(&r.e, out, sizeof out, &fr);
    CHECK_EQ_INT(ETH_RX_FRAME, fr.outcome);
    CHECK_EQ_INT(1, fr.length);
    r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = 3;
    rx_put(&r, 2, ok | 0x5ffu, NULL, 0);
    (void)eth_rx_poll(&r.e, out, sizeof out, &fr);
    CHECK_EQ_INT(ETH_RX_FRAME, fr.outcome);
    CHECK_EQ_INT(0x5ff - 3, fr.length);
    r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = 0;
    rx_put(&r, 3, ok | 0x600u, NULL, 0);
    (void)eth_rx_poll(&r.e, out, sizeof out, &fr);
    CHECK_EQ_INT(ETH_RX_DROPPED, fr.outcome);

    /* Caller buffer too small: descriptor consumed, reported separately. */
    r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = 1;
    rx_put(&r, 0, ok | 63u, in, 60);
    CHECK_EQ_INT(ETH_OK, eth_rx_poll(&r.e, out, 10, &fr));
    CHECK_EQ_INT(ETH_RX_NO_BUFFER, fr.outcome);
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);

    r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = 9;
    CHECK_EQ_INT(ETH_ERR_INVALID, eth_rx_poll(&r.e, out, sizeof out, &fr));
    CHECK_EQ_INT(0, r.f.bad_mem);
}

/* ---- link polling ---- */

static void link_dm_auto(void)
{
    struct rig r;
    rig_init_phy(&r, ETH_PHY_DM9161A, ETH_MODE_AUTO, 0);
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));
    clear_log(&r);

    /* No link: three status reads, nothing else. */
    r.f.phy[1] = 0x0000;
    CHECK_EQ_INT(ETH_OK, eth_link_poll(&r.e));
    CHECK(!r.e.link_up);
    CHECK_EQ_INT(3, r.f.mdio_read_count);

    /* Link bit without autoneg-complete is not enough in auto mode. */
    r.f.phy[1] = 0x0004;
    (void)eth_link_poll(&r.e);
    CHECK(!r.e.link_up);

    r.f.phy[1] = 0x0024;
    r.f.phy[0x14] = 0x0080;
    r.f.phy[0x11] = 0x8000;
    clear_log(&r);
    (void)eth_link_poll(&r.e);
    CHECK(r.e.link_up);
    CHECK_EQ_INT(ETH_SPEED_100_FULL, r.e.speed);
    CHECK(r.e.mdix);
    CHECK_EQ_INT(0x31, r.f.regs[ETH_REG_MAC2]);
    CHECK_EQ_INT(0x15, r.f.regs[ETH_REG_IPGT]);
    CHECK_EQ_INT(0x100, r.f.regs[ETH_REG_SUPP]);
    CHECK_EQ_INT(1, r.f.event_count);
    CHECK_EQ_INT(ETH_EVENT_LINK_UP, r.f.events[0].kind);
    CHECK_EQ_INT(ETH_SPEED_100_FULL, r.f.events[0].speed);

    /* Link stays up while the third status read shows the link bit. */
    clear_log(&r);
    r.f.phy[1] = 0x0004;
    (void)eth_link_poll(&r.e);
    CHECK(r.e.link_up);
    CHECK_EQ_INT(0, r.f.event_count);

    /* Loss: auto restart on a DM PHY writes only control, state cleared. */
    r.f.phy[1] = 0x0000;
    (void)eth_link_poll(&r.e);
    CHECK(!r.e.link_up);
    CHECK_EQ_INT(ETH_SPEED_NONE, r.e.speed);
    CHECK(!r.e.mdix);
    {
        const struct mdio_write w[] = {{0, 0x1200}};
        check_writes(&r, w, 1);
    }
    CHECK_EQ_INT(ETH_EVENT_LINK_LOST, r.f.events[0].kind);

    /* Speed register decode: lower bits win when several are set (sequential ifs). */
    static const struct { uint16_t reg11; enum eth_speed want; uint16_t mac2; } sp[] = {
        {0x4000, ETH_SPEED_100_HALF, 0x30}, {0x2000, ETH_SPEED_10_FULL, 0x31},
        {0x1000, ETH_SPEED_10_HALF, 0x30}, {0x8000 | 0x1000, ETH_SPEED_10_HALF, 0x30}};
    for (size_t i = 0; i < sizeof sp / sizeof sp[0]; ++i) {
        r.e.link_up = false;
        r.f.phy[1] = 0x0024;
        r.f.phy[0x11] = sp[i].reg11;
        (void)eth_link_poll(&r.e);
        CHECK_EQ_INT(sp[i].want, r.e.speed);
        CHECK_EQ_INT(sp[i].mac2, r.f.regs[ETH_REG_MAC2]);
    }
}

static void link_dm_forced(void)
{
    struct rig r;
    rig_init_phy(&r, ETH_PHY_DM9161B, ETH_MODE_10_FULL, 0);
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));
    clear_log(&r);
    r.f.phy[1] = 0x0004;
    r.f.phy[0x14] = 0;
    (void)eth_link_poll(&r.e);
    CHECK(r.e.link_up);
    CHECK_EQ_INT(ETH_SPEED_10_FULL, r.e.speed);
    CHECK(!r.e.mdix);
    /* Loss in forced mode does not touch the PHY. */
    clear_log(&r);
    r.f.phy[1] = 0;
    (void)eth_link_poll(&r.e);
    CHECK(!r.e.link_up);
    CHECK_EQ_INT(0, r.f.write_count);

    /* Prefer-10M on a DM PHY is plain auto-negotiation, and the network is not held back (deviation from v2.95). */
    rig_init_phy(&r, ETH_PHY_DM9161A, ETH_MODE_AUTO_PREFER_10M, 7);
    (void)eth_start(&r.e);
    r.f.phy[1] = 0x0004;              /* link, negotiation not finished: not up yet */
    (void)eth_link_poll(&r.e);
    CHECK(!r.e.link_up);
    r.f.phy[1] = 0x0024;
    r.f.phy[0x11] = 0x8000;
    (void)eth_link_poll(&r.e);
    CHECK(r.e.link_up);
    CHECK_EQ_INT(ETH_SPEED_100_FULL, r.e.speed);
    CHECK(!eth_prefer_pending(&r.e));
    clear_log(&r);
    r.f.phy[1] = 0;                   /* loss: negotiate again */
    (void)eth_link_poll(&r.e);
    {
        const struct mdio_write w[] = {{0, 0x1200}};
        check_writes(&r, w, 1);
    }
    CHECK_EQ_INT(0, r.f.led_changes);
}

static void ksz_up(struct rig *r, uint16_t reg1e, uint16_t reg1f)
{
    r->f.phy[1] = 0x0024;
    r->f.phy[0x1e] = reg1e;
    r->f.phy[0x1f] = reg1f;
}

static void link_ksz_auto(void)
{
    struct rig r;
    /* KSZ8081RNA: op mode in 0x1e[2:0], MDI-X in 0x1e bit 5, LED on 100 Mbit with board rev 7. */
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO, 7);
    (void)eth_start(&r.e);
    clear_log(&r);
    ksz_up(&r, 0x0026, 0);
    (void)eth_link_poll(&r.e);
    CHECK(r.e.link_up);
    CHECK_EQ_INT(ETH_SPEED_100_FULL, r.e.speed);
    CHECK(r.e.mdix);
    CHECK(r.f.led);
    CHECK_EQ_INT(0x31, r.f.regs[ETH_REG_MAC2]);
    CHECK_EQ_INT(2, r.f.mdio_read_count - 3); /* 0x1e twice */

    /* Loss: restart with full advertisement, LED left as is until the next poll. */
    clear_log(&r);
    r.f.phy[1] = 0;
    (void)eth_link_poll(&r.e);
    CHECK(!r.e.link_up);
    {
        const struct mdio_write w[] = {{4, 0x01e1}, {0, 0x1200}};
        check_writes(&r, w, 2);
    }
    CHECK(r.f.led);
    (void)eth_link_poll(&r.e);
    CHECK(!r.f.led);

    /* All four op modes, plus an unresolved one (deliberate deviation): no link yet, MAC untouched. */
    static const struct { uint16_t op; enum eth_speed want; uint16_t mac2; uint32_t supp; } m[] = {
        {1, ETH_SPEED_10_HALF, 0x30, 0}, {2, ETH_SPEED_100_HALF, 0x30, 0x100},
        {5, ETH_SPEED_10_FULL, 0x31, 0}, {6, ETH_SPEED_100_FULL, 0x31, 0x100},
        {0, ETH_SPEED_NONE, 0, 0x100}, {3, ETH_SPEED_NONE, 0, 0x100}};
    for (size_t i = 0; i < sizeof m / sizeof m[0]; ++i) {
        rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO, 0);
        (void)eth_start(&r.e);
        ksz_up(&r, m[i].op, 0);
        (void)eth_link_poll(&r.e);
        CHECK_EQ_INT(m[i].want, r.e.speed);
        CHECK_EQ_INT(m[i].mac2, r.f.regs[ETH_REG_MAC2]);
        CHECK_EQ_INT(m[i].supp, r.f.regs[ETH_REG_SUPP]);
        CHECK_EQ_INT(m[i].want != ETH_SPEED_NONE, r.e.link_up);
    }

    /* Unresolved first, resolved on the next poll: the link comes up then, with the MAC set. */
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO, 0);
    (void)eth_start(&r.e);
    clear_log(&r);
    ksz_up(&r, 0x0000, 0);
    (void)eth_link_poll(&r.e);
    CHECK(!r.e.link_up);
    CHECK_EQ_INT(0, r.f.event_count);
    ksz_up(&r, 0x0005, 0);
    (void)eth_link_poll(&r.e);
    CHECK(r.e.link_up);
    CHECK_EQ_INT(ETH_SPEED_10_FULL, r.e.speed);
    CHECK_EQ_INT(0x31, r.f.regs[ETH_REG_MAC2]);

    /* KSZ8041NL: op mode in 0x1f[4:2], MDI-X in 0x1e bit 11. */
    rig_init_phy(&r, ETH_PHY_KSZ8041NL, ETH_MODE_AUTO, 6);
    (void)eth_start(&r.e);
    ksz_up(&r, 0x0800, 6 << 2);
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(ETH_SPEED_100_FULL, r.e.speed);
    CHECK(r.e.mdix);
    CHECK(!r.f.led); /* board revision below 7: no LED access */
    CHECK_EQ_INT(0, r.f.led_changes);

    /* KSZ8031RNL has the same layout as KSZ8081RNA; link bit without autoneg is ignored. */
    rig_init_phy(&r, ETH_PHY_KSZ8031RNL, ETH_MODE_AUTO, 0);
    (void)eth_start(&r.e);
    ksz_up(&r, 0x0001, 0);
    r.f.phy[1] = 0x0004;
    (void)eth_link_poll(&r.e);
    CHECK(!r.e.link_up);
}

static void link_ksz_forced(void)
{
    struct rig r;
    rig_init_phy(&r, ETH_PHY_KSZ8041NL, ETH_MODE_100_HALF, 7);
    (void)eth_start(&r.e);
    clear_log(&r);
    r.f.phy[1] = 0x0004;
    r.f.phy[0x1e] = 0x0800;
    (void)eth_link_poll(&r.e);
    CHECK(r.e.link_up);
    CHECK_EQ_INT(ETH_SPEED_100_HALF, r.e.speed);
    CHECK(r.e.mdix);
    CHECK(r.f.led);
    clear_log(&r);
    r.f.phy[1] = 0;
    (void)eth_link_poll(&r.e);
    CHECK(!r.e.link_up);
    CHECK_EQ_INT(0, r.f.write_count); /* no restart in forced mode */

    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_10_HALF, 7);
    (void)eth_start(&r.e);
    r.f.phy[1] = 0x0004;
    r.f.phy[0x1e] = 0x0020;
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(ETH_SPEED_10_HALF, r.e.speed);
    CHECK(r.e.mdix);
    CHECK(!r.f.led);
}

/* The 10 Mbit preference procedure on a KSZ PHY. */
static void prefer_10m(void)
{
    struct rig r;
    int n;

    /* Link comes up at 100 Mbit: renegotiate with 10M-only advertisement. */
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO_PREFER_10M, 7);
    (void)eth_start(&r.e);
    CHECK(eth_prefer_pending(&r.e));
    clear_log(&r);
    ksz_up(&r, 0x0006, 0);
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(ETH_PREFER_RENEGOTIATING, r.e.prefer);
    CHECK_EQ_INT(5, r.e.prefer_retries);
    CHECK(eth_prefer_pending(&r.e));
    CHECK(!r.e.link_up); /* the PHY starts over: down until the new link is decoded */
    CHECK_EQ_INT(ETH_SPEED_NONE, r.e.speed);
    {
        const struct mdio_write w[] = {{0, 0x8000}, {4, 0x0061}, {0, 0x1200}};
        check_writes(&r, w, 3);
    }
    CHECK_EQ_INT(ETH_EVENT_PREFER_RENEGOTIATE, r.f.events[0].kind);

    /* No link while renegotiating: no autoneg restart, link flag stays down. */
    clear_log(&r);
    r.f.phy[1] = 0x0000;
    (void)eth_link_poll(&r.e);
    CHECK(!r.e.link_up);
    CHECK_EQ_INT(0, r.f.write_count);
    CHECK_EQ_INT(ETH_PREFER_RENEGOTIATING, r.e.prefer);

    /* Down polls count the retries; the fifth poll after the renegotiation reverts to plain auto. */
    for (n = 0; n < 3; ++n) (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(1, r.e.prefer_retries);
    clear_log(&r);
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(ETH_PREFER_SETTLED, r.e.prefer);
    CHECK(!eth_prefer_pending(&r.e));
    CHECK_EQ_INT(ETH_EVENT_PREFER_REVERT, r.f.events[0].kind);
    {
        const struct mdio_write w[] = {{0, 0x8000}, {4, 0x01e1}, {0, 0x1200}};
        check_writes(&r, w, 3);
    }

    /* Success: link returns at 10 Mbit during renegotiation. */
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO_PREFER_10M, 0);
    (void)eth_start(&r.e);
    ksz_up(&r, 0x0006, 0);
    (void)eth_link_poll(&r.e);
    ksz_up(&r, 0x0005, 0);
    clear_log(&r);
    (void)eth_link_poll(&r.e);   /* back within one poll: decoded again, MAC at 10 Mbit */
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_SUPP]);
    CHECK_EQ_INT(ETH_PREFER_SETTLED, r.e.prefer);
    CHECK_EQ_INT(0, r.e.prefer_retries);
    CHECK_EQ_INT(ETH_SPEED_10_FULL, r.e.speed);
    CHECK(r.e.link_up);
    CHECK_EQ_INT(ETH_EVENT_PREFER_SUCCESS, r.f.events[0].kind);

    /* Unresolved mode while armed or renegotiating: no link, no retry spent, no reconfigure; the next poll decides. */
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO_PREFER_10M, 0);
    (void)eth_start(&r.e);
    clear_log(&r);
    ksz_up(&r, 0x0000, 0);
    (void)eth_link_poll(&r.e);
    CHECK(!r.e.link_up);
    CHECK_EQ_INT(ETH_PREFER_ARMED, r.e.prefer);
    CHECK_EQ_INT(0, r.f.write_count);
    ksz_up(&r, 0x0006, 0);
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(ETH_PREFER_RENEGOTIATING, r.e.prefer);
    CHECK_EQ_INT(5, r.e.prefer_retries);
    r.f.phy[1] = 0x0000;
    (void)eth_link_poll(&r.e);                     /* drop while renegotiating */
    CHECK_EQ_INT(4, r.e.prefer_retries);
    ksz_up(&r, 0x0000, 0);
    (void)eth_link_poll(&r.e);                     /* back, but the mode is not resolved yet */
    CHECK(!r.e.link_up);
    CHECK_EQ_INT(4, r.e.prefer_retries);
    CHECK_EQ_INT(ETH_PREFER_RENEGOTIATING, r.e.prefer);
    ksz_up(&r, 0x0005, 0);
    clear_log(&r);
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(ETH_PREFER_SETTLED, r.e.prefer);
    CHECK_EQ_INT(ETH_SPEED_10_FULL, r.e.speed);
    CHECK(r.e.link_up);
    CHECK(!eth_prefer_pending(&r.e));

    /* Already 10 Mbit on first link: idle, no renegotiation. */
    rig_init_phy(&r, ETH_PHY_KSZ8031RNL, ETH_MODE_AUTO_PREFER_10M, 0);
    (void)eth_start(&r.e);
    ksz_up(&r, 0x0001, 0);
    clear_log(&r);
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(ETH_PREFER_IDLE, r.e.prefer);
    CHECK(!eth_prefer_pending(&r.e));
    CHECK_EQ_INT(ETH_SPEED_10_HALF, r.e.speed);
    CHECK_EQ_INT(ETH_EVENT_PREFER_ALREADY_10M, r.f.events[0].kind);
    CHECK_EQ_INT(0, r.f.write_count);

    /* Settled/idle + link loss re-arms the procedure with a full advertisement. */
    clear_log(&r);
    r.f.phy[1] = 0;
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(ETH_PREFER_ARMED, r.e.prefer);
    {
        const struct mdio_write w[] = {{4, 0x01e1}, {0, 0x1200}};
        check_writes(&r, w, 2);
    }

    /* Prefer events fire without the debug flag, link events do not. */
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO_PREFER_10M, 0);
    r.e.debug = false;
    (void)eth_start(&r.e);
    ksz_up(&r, 0x0001, 0);
    clear_log(&r);
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(1, r.f.event_count);
    CHECK_EQ_INT(ETH_EVENT_PREFER_ALREADY_10M, r.f.events[0].kind);
}

/* The Ethernet debug flag starts at 1 and is never written, so the "debug only" diagnostics are always on. With it, the
 * PHY reset prints the PHY name, which identifies the PHY a second time (id registers 2 and 3 are read again). */
static void debug_flag_starts_on_and_name_reidentifies(void)
{
    struct rig r;
    rig_init(&r, ETH_MODE_AUTO, 0, 0x0022, 0x1560);
    CHECK(r.e.debug);
    clear_log(&r);
    CHECK_EQ_INT(ETH_OK, eth_phy_configure(&r.e, ETH_MODE_AUTO));
    unsigned id_reads = 0;
    for (uint32_t i = 0; i < r.f.mdio_read_count; ++i)
        id_reads += r.f.mdio_read_log[i] == 2 || r.f.mdio_read_log[i] == 3;
    CHECK_EQ_INT(4, id_reads);
    CHECK_EQ_INT(1, r.f.event_count);
    CHECK_EQ_INT(ETH_EVENT_PHY_IDENTIFIED, r.f.events[0].kind);
    CHECK_EQ_INT(ETH_PHY_KSZ8081RNA, r.f.events[0].phy);

    rig_init(&r, ETH_MODE_AUTO, 0, 0x0022, 0x1560);
    r.e.debug = false;
    clear_log(&r);
    CHECK_EQ_INT(ETH_OK, eth_phy_configure(&r.e, ETH_MODE_AUTO));
    id_reads = 0;
    for (uint32_t i = 0; i < r.f.mdio_read_count; ++i)
        id_reads += r.f.mdio_read_log[i] == 2 || r.f.mdio_read_log[i] == 3;
    CHECK_EQ_INT(2, id_reads);
    CHECK_EQ_INT(0, r.f.event_count);
}

/* Console text of each event (without the trailing newline). OpenRRC wording, not v2.95. */
static void event_texts(void)
{
    char buf[80];
    struct eth_event ev = {ETH_EVENT_PHY_IDENTIFIED, ETH_PHY_KSZ8081RNA, ETH_SPEED_NONE, false, 0};
    eth_event_text(&ev, buf, sizeof buf);
    CHECK_EQ_STR("eth: PHY is KSZ8081RNA", buf);
    ev.phy = ETH_PHY_NONE;
    eth_event_text(&ev, buf, sizeof buf);
    CHECK_EQ_STR("eth: PHY not identified", buf);
    ev.kind = ETH_EVENT_PIN_WORKAROUND;
    eth_event_text(&ev, buf, sizeof buf);
    CHECK_EQ_STR("eth: early chip revision, EMAC pin workaround on", buf);
    ev.kind = ETH_EVENT_LINK_LOST;
    eth_event_text(&ev, buf, sizeof buf);
    CHECK_EQ_STR("eth: link down", buf);
    ev.kind = ETH_EVENT_PHY_ID_RETRIED;
    ev.attempts = 4;
    eth_event_text(&ev, buf, sizeof buf);
    CHECK_EQ_STR("eth: PHY ID took 4 reads", buf);
    ev.kind = ETH_EVENT_LINK_UP;
    ev.speed = ETH_SPEED_100_FULL;
    ev.mdix = true;
    eth_event_text(&ev, buf, sizeof buf);
    char expect[80];
    (void)snprintf(expect, sizeof expect, "eth: link up, %s, MDI-X", eth_speed_name(ETH_SPEED_100_FULL));
    CHECK_EQ_STR(expect, buf);
    ev.mdix = false;
    eth_event_text(&ev, buf, sizeof buf);
    (void)snprintf(expect, sizeof expect, "eth: link up, %s, MDI", eth_speed_name(ETH_SPEED_100_FULL));
    CHECK_EQ_STR(expect, buf);
    ev.kind = ETH_EVENT_PREFER_RENEGOTIATE;
    eth_event_text(&ev, buf, sizeof buf);
    CHECK_EQ_STR("eth: 10 Mbit/s preferred, renegotiating", buf);
    ev.kind = ETH_EVENT_PREFER_ALREADY_10M;
    eth_event_text(&ev, buf, sizeof buf);
    CHECK_EQ_STR("eth: 10 Mbit/s preferred, link is already 10 Mbit/s", buf);
    ev.kind = ETH_EVENT_PREFER_SUCCESS;
    eth_event_text(&ev, buf, sizeof buf);
    CHECK_EQ_STR("eth: link changed to 10 Mbit/s", buf);
    ev.kind = ETH_EVENT_PREFER_REVERT;
    eth_event_text(&ev, buf, sizeof buf);
    CHECK_EQ_STR("eth: cannot change to 10 Mbit/s, back to autonegotiation", buf);
}

static void tx_rx_streaming(void)
{
    struct rig r;
    struct eth_tx_slot tx;
    struct eth_rx_slot rx;
    struct eth_rx_frame fr;
    uint8_t frame[100], part[40];
    bool ready = false;

    for (size_t i = 0; i < sizeof frame; ++i) frame[i] = (uint8_t)(i ^ 0x55u);
    frame[12] = 0x08;
    frame[13] = 0x00;
    rig_init_phy(&r, ETH_PHY_DM9161A, ETH_MODE_AUTO, 0);
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));

    /* Multi-chunk TX: produce index advances only on commit. */
    CHECK_EQ_INT(ETH_OK, eth_tx_begin(&r.e, sizeof frame, &tx, &ready));
    CHECK(ready);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_TX_PRODUCE_INDEX]);
    CHECK_EQ_INT(ETH_OK, eth_tx_write(&r.e, &tx, frame, 40));
    CHECK_EQ_INT(ETH_ERR_INVALID, eth_tx_commit(&r.e, &tx));
    CHECK_EQ_INT(ETH_OK, eth_tx_write(&r.e, &tx, frame + 40, sizeof frame - 40));
    CHECK_EQ_INT(ETH_ERR_INVALID, eth_tx_write(&r.e, &tx, frame, 1));
    CHECK_EQ_INT(ETH_OK, eth_tx_commit(&r.e, &tx));
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_TX_PRODUCE_INDEX]);
    CHECK_EQ_INT(0, memcmp(frame, &r.f.ram[ETH_TX_BUFFERS - ETH_RAM_BASE], sizeof frame));

    /* Streaming RX: consume index stays until eth_rx_release. */
    rx_put(&r, 0, 0x40000000u | (sizeof frame + 4u - 1u), frame, sizeof frame);
    r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = 1;
    CHECK_EQ_INT(ETH_OK, eth_rx_peek(&r.e, &rx, &fr));
    CHECK_EQ_INT(ETH_RX_FRAME, fr.outcome);
    CHECK_EQ_INT(sizeof frame, fr.length);
    CHECK_EQ_INT(ETH_ETHERTYPE_IPV4, fr.ethertype);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);
    CHECK_EQ_INT(ETH_OK, eth_rx_read(&r.e, &rx, 14, part, sizeof part));
    CHECK_EQ_INT(0, memcmp(frame + 14, part, sizeof part));
    CHECK_EQ_INT(ETH_ERR_INVALID, eth_rx_read(&r.e, &rx, 70, part, sizeof part));
    CHECK_EQ_INT(ETH_OK, eth_rx_release(&r.e, &rx));
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);
    CHECK_EQ_INT(0, r.f.bad_mem);
}

/* Deliberate deviation: wrong ID reads right after the MII reset are retried; a failed reconfigure keeps the known PHY. */
static void identify_retries(void)
{
    struct rig r;
    bool seen = false;

    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO_PREFER_10M, 0);
    r.f.id_garbage_reads = 3;
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));
    CHECK_EQ_INT(ETH_PHY_KSZ8081RNA, r.e.phy);
    CHECK_EQ_INT(4, r.e.id_attempts);
    for (size_t i = 0; i < r.f.event_count; ++i)
        if (r.f.events[i].kind == ETH_EVENT_PHY_ID_RETRIED) seen = true;
    CHECK(seen);
    CHECK(r.f.delays >= 3u * ETH_PHY_ID_RETRY_LOOPS);

    /* A good first read: one attempt, no retry event. */
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO, 0);
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));
    CHECK_EQ_INT(1, r.e.id_attempts);
    for (size_t i = 0; i < r.f.event_count; ++i) CHECK(r.f.events[i].kind != ETH_EVENT_PHY_ID_RETRIED);

    /* Never settles: no PHY after ETH_PHY_ID_ATTEMPTS reads. */
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO, 0);
    r.f.id_garbage_reads = 1000;
    CHECK_EQ_INT(ETH_ERR_NO_PHY, eth_start(&r.e));
    CHECK_EQ_INT(ETH_PHY_ID_ATTEMPTS, r.e.id_attempts);
    CHECK_EQ_INT(ETH_PHY_NONE, r.e.phy);

    /* Started fine, then a reconfigure that never identifies: the known KSZ PHY is kept. */
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO_PREFER_10M, 0);
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));
    r.f.id_garbage_reads = 1000;
    CHECK_EQ_INT(ETH_ERR_NO_PHY, eth_phy_configure(&r.e, ETH_MODE_AUTO_PREFER_10M));
    CHECK_EQ_INT(ETH_PHY_KSZ8081RNA, r.e.phy);
}

/* ---- reference clock and diagnostics ---- */

struct text { char s[1024]; size_t n; };

static void collect(void *ctx, const char *line)
{
    struct text *t = ctx;
    const size_t len = strlen(line);
    if (t->n + len < sizeof t->s) {
        memcpy(t->s + t->n, line, len + 1);
        t->n += len;
    }
}

static void start_without_ref_clock(void)
{
    struct rig r;
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO, 0);
    r.f.clock_stopped = true;
    CHECK_EQ_INT(ETH_ERR_NO_CLOCK, eth_start(&r.e));
    CHECK_EQ_INT(ETH_ERR_NO_CLOCK, r.e.start_status);
    CHECK_EQ_INT(ETH_CLOCK_WAIT_ATTEMPTS, r.f.clock_checks);
    CHECK_EQ_INT(0, r.f.datapath_resets);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_MAC1] & 1u);   /* receive never enabled */
}

static void diag_report(void)
{
    struct rig r;
    struct text t = {0};

    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO, 0);
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));
    r.f.regs[ETH_REG_INT_STATUS] = 0x11;
    r.f.regs[ETH_REG_RX_PRODUCE_INDEX] = 3;
    const uint32_t command = r.f.regs[ETH_REG_COMMAND];
    eth_diag_report(&r.e, collect, &t);
    CHECK(strstr(t.s, "eth     KSZ8081RNA  link down -") != NULL);
    CHECK(strstr(t.s, "ref clock running") != NULL);
    CHECK(strstr(t.s, "intstatus 0011") != NULL);
    CHECK(strstr(t.s, "rx produce 3 consume 0") != NULL);
    CHECK(strstr(t.s, "phy     reg00 ") != NULL);
    CHECK(strstr(t.s, "resets  rx overrun 0  tx underrun 0  tx stuck 0\n") != NULL);
    CHECK_EQ_INT(command, r.f.regs[ETH_REG_COMMAND]);

    r.f.clock_stopped = true;
    t.n = 0;
    eth_diag_report(&r.e, collect, &t);
    CHECK(strstr(t.s, "ref clock stopped") != NULL);
    CHECK(strstr(t.s, "mac ") == NULL);
}

static void prefer_resets_the_datapaths(void)
{
    struct rig r;
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO_PREFER_10M, 0);
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));
    CHECK_EQ_INT(1, r.f.datapath_resets);
    r.f.phy[1] = 0x0024;    /* link and autonegotiation complete */
    r.f.phy[0x1e] = 6;      /* 100 Mbit full duplex: renegotiate for 10 */
    r.f.regs[ETH_REG_RX_CONSUME_INDEX] = 2;
    CHECK_EQ_INT(ETH_OK, eth_link_poll(&r.e));
    CHECK_EQ_INT(ETH_PREFER_RENEGOTIATING, r.e.prefer);
    CHECK_EQ_INT(2, r.f.datapath_resets);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_MAC1]);
}

static size_t count_events(const struct fake *f, enum eth_event_kind kind)
{
    size_t n = 0;
    for (size_t i = 0; i < f->event_count; ++i)
        n += f->events[i].kind == kind;
    return n;
}

/* A failed reconfigure leaves RX and TX stopped and says so once; every ETH_REPAIR_POLLS polls the whole step runs again,
 * the PHY part included. */
static void failed_reconfigure_is_repaired(void)
{
    struct rig r;
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO_PREFER_10M, 0);
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));
    ksz_up(&r, 0x0006, 0);
    r.f.clock_stopped = true;
    clear_log(&r);
    CHECK_EQ_INT(ETH_ERR_NO_CLOCK, eth_link_poll(&r.e));
    CHECK_EQ_INT(ETH_ERR_NO_CLOCK, r.e.fault);
    CHECK(!r.e.link_up);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_COMMAND] & 3u);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_MAC1] & 1u);
    CHECK_EQ_INT(1, count_events(&r.f, ETH_EVENT_DATAPATH_STOPPED));

    /* Waiting polls touch nothing; the attempt fails again without another line. */
    r.f.write_count = 0;
    for (int n = 1; n < ETH_REPAIR_POLLS; ++n)
        CHECK_EQ_INT(ETH_ERR_NO_CLOCK, eth_link_poll(&r.e));
    CHECK_EQ_INT(0, r.f.write_count);
    CHECK_EQ_INT(ETH_ERR_NO_CLOCK, eth_link_poll(&r.e));
    CHECK(r.f.write_count != 0);
    CHECK_EQ_INT(1, count_events(&r.f, ETH_EVENT_DATAPATH_STOPPED));
    CHECK_EQ_INT(1, r.f.datapath_resets);
    CHECK_EQ_INT(ETH_PREFER_RETRIES, r.e.prefer_retries);   /* no retry spent while stopped */

    r.f.clock_stopped = false;
    for (int n = 1; n < ETH_REPAIR_POLLS; ++n)
        (void)eth_link_poll(&r.e);
    clear_log(&r);
    CHECK_EQ_INT(ETH_OK, eth_link_poll(&r.e));
    {
        const struct mdio_write w[] = {{0, 0x8000}, {4, 0x0061}, {0, 0x1200}};
        check_writes(&r, w, 3);
    }
    CHECK_EQ_INT(ETH_OK, r.e.fault);
    CHECK_EQ_INT(ETH_PREFER_RENEGOTIATING, r.e.prefer);
    CHECK_EQ_INT(2, r.f.datapath_resets);
    CHECK_EQ_INT(3, r.f.regs[ETH_REG_COMMAND] & 3u);
    CHECK_EQ_INT(1, r.f.regs[ETH_REG_MAC1] & 1u);
}

/* The PHY setup itself fails while going back to plain autonegotiation: the repair sets the full advertisement. */
static void failed_phy_setup_is_repeated(void)
{
    struct rig r;
    struct text t = {0};
    rig_init_phy(&r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO_PREFER_10M, 0);
    CHECK_EQ_INT(ETH_OK, eth_start(&r.e));
    ksz_up(&r, 0x0006, 0);
    CHECK_EQ_INT(ETH_OK, eth_link_poll(&r.e));
    r.f.phy[1] = 0;
    for (int n = 1; n < ETH_PREFER_RETRIES; ++n)
        (void)eth_link_poll(&r.e);
    const uint16_t id1 = r.f.phy[2];
    r.f.phy[2] = 0xffff;
    CHECK_EQ_INT(ETH_ERR_NO_PHY, eth_link_poll(&r.e));
    CHECK_EQ_INT(ETH_PREFER_SETTLED, r.e.prefer);
    CHECK_EQ_INT(ETH_ERR_NO_PHY, r.e.fault);
    eth_diag_report(&r.e, collect, &t);
    CHECK(strstr(t.s, "rx/tx stopped, status 3") != NULL);

    r.f.phy[2] = id1;
    for (int n = 1; n < ETH_REPAIR_POLLS; ++n)
        (void)eth_link_poll(&r.e);
    clear_log(&r);
    CHECK_EQ_INT(ETH_OK, eth_link_poll(&r.e));
    {
        const struct mdio_write w[] = {{0, 0x8000}, {4, 0x01e1}, {0, 0x1200}};
        check_writes(&r, w, 3);
    }
    CHECK_EQ_INT(ETH_OK, r.e.fault);
}

static void rig_linked(struct rig *r)
{
    rig_init_phy(r, ETH_PHY_KSZ8081RNA, ETH_MODE_AUTO, 0);
    CHECK_EQ_INT(ETH_OK, eth_start(&r->e));
    ksz_up(r, 0x0006, 0);
    CHECK_EQ_INT(ETH_OK, eth_link_poll(&r->e));
    CHECK(r->e.link_up);
    clear_log(r);
}

/* Fatal errors in IntStatus: one reset of both datapaths each time, counted and logged. The other bits do nothing. */
static void fatal_errors_reset_the_datapaths(void)
{
    struct rig r;
    char text[64];

    rig_linked(&r);
    r.f.regs[ETH_REG_INT_STATUS] = 0xffffu & ~0x11u;
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(1, r.f.datapath_resets);

    r.f.regs[ETH_REG_INT_STATUS] = 0x01;
    r.f.regs[ETH_REG_RX_CONSUME_INDEX] = 2;
    CHECK_EQ_INT(ETH_OK, eth_link_poll(&r.e));
    CHECK_EQ_INT(2, r.f.datapath_resets);
    CHECK_EQ_INT(0, r.f.regs[ETH_REG_RX_CONSUME_INDEX]);
    CHECK_EQ_INT(1, r.e.counters.rx_fatal);
    CHECK_EQ_INT(ETH_EVENT_RX_FATAL, r.f.events[0].kind);
    eth_event_text(&r.f.events[0], text, sizeof text);
    CHECK_EQ_STR("eth: receive overrun, rx/tx reset", text);
    CHECK(r.e.link_up);                                   /* the link itself is not touched */
    CHECK_EQ_INT(0x31, r.f.regs[ETH_REG_MAC2]);
    CHECK_EQ_INT(0x640 | 3, r.f.regs[ETH_REG_COMMAND]);
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(2, r.f.datapath_resets);

    /* Without the clock the reset waits; the error is still there on the next poll. */
    r.f.regs[ETH_REG_INT_STATUS] = 0x10;
    r.f.clock_stopped = true;
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(2, r.f.datapath_resets);
    CHECK_EQ_INT(0, r.e.counters.tx_fatal);
    r.f.clock_stopped = false;
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(3, r.f.datapath_resets);
    CHECK_EQ_INT(1, r.e.counters.tx_fatal);
    CHECK_EQ_INT(ETH_EVENT_TX_FATAL, r.f.events[1].kind);
}

static bool send_one(struct rig *r)
{
    static const uint8_t frame[60];
    bool queued = false;
    CHECK_EQ_INT(ETH_OK, eth_tx_frame(&r->e, frame, sizeof frame, &queued));
    return queued;
}

static void stuck_transmitter_is_reset(void)
{
    struct rig r;

    /* The fake never moves TxConsumeIndex: three frames fill the ring. */
    rig_linked(&r);
    for (int n = 0; n < 3; ++n)
        CHECK(send_one(&r));
    CHECK(!send_one(&r));
    (void)eth_link_poll(&r.e);                            /* frames were taken in this second */
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(1, r.f.datapath_resets);
    (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(2, r.f.datapath_resets);
    CHECK_EQ_INT(1, r.e.counters.tx_stuck);
    CHECK_EQ_INT(ETH_EVENT_TX_STUCK, r.f.events[0].kind);
    CHECK(send_one(&r));

    /* Some chip revisions report the first frame after a reset as pending until the second one is sent: not stuck. */
    for (int n = 0; n < 10; ++n)
        (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(2, r.f.datapath_resets);

    /* Busy, but moving: the ring is full at every poll and still takes frames in between. */
    for (int n = 0; n < 10; ++n) {
        r.f.regs[ETH_REG_TX_CONSUME_INDEX] = r.f.regs[ETH_REG_TX_PRODUCE_INDEX];
        while (send_one(&r)) {
        }
        (void)eth_link_poll(&r.e);
    }
    CHECK_EQ_INT(2, r.f.datapath_resets);

    /* No verdict while the link is down. */
    r.f.phy[1] = 0;
    for (int n = 0; n < 10; ++n)
        (void)eth_link_poll(&r.e);
    CHECK_EQ_INT(2, r.f.datapath_resets);
}

int main(void)
{
    RUN(debug_flag_starts_on_and_name_reidentifies);
    RUN(event_texts);
    RUN(identification);
    RUN(mdio_timeouts);
    RUN(configure_modes);
    RUN(start_sequence);
    RUN(tx_ring);
    RUN(rx_ring);
    RUN(tx_rx_streaming);
    RUN(link_dm_auto);
    RUN(link_dm_forced);
    RUN(link_ksz_auto);
    RUN(link_ksz_forced);
    RUN(prefer_10m);
    RUN(identify_retries);
    RUN(start_without_ref_clock);
    RUN(diag_report);
    RUN(prefer_resets_the_datapaths);
    RUN(failed_reconfigure_is_repaired);
    RUN(failed_phy_setup_is_repeated);
    RUN(fatal_errors_reset_the_datapaths);
    RUN(stuck_transmitter_is_reset);
    return test_report("ethernet_phy");
}
