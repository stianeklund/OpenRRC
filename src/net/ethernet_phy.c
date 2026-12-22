/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "net/ethernet_phy.h"
#include "util/fmt.h"

#include <string.h>

#define TRY(expr)                                   \
    do {                                            \
        enum eth_status try_status_ = (expr);       \
        if (try_status_ != ETH_OK) return try_status_; \
    } while (0)

/* MII registers */
enum {
    MII_CONTROL = 0,
    MII_STATUS = 1,
    MII_ID1 = 2,
    MII_ID2 = 3,
    MII_ADVERTISE = 4,
    MII_DM_MDIX = 0x14,
    MII_DM_SPEED = 0x11,
    MII_KSZ_CTRL1 = 0x1e,
    MII_KSZ_CTRL2 = 0x1f
};

enum {
    MII_CONTROL_RESET = 0x8000,
    MII_CONTROL_POWER_DOWN = 0x0800,
    MII_CONTROL_AUTONEG_RESTART = 0x1200,
    MII_CONTROL_100_FULL = 0x2100,
    MII_CONTROL_100_HALF = 0x2000,
    MII_CONTROL_10_FULL = 0x0100,
    MII_CONTROL_10_HALF = 0x0000,
    MII_ADVERTISE_ALL = 0x01e1,
    MII_ADVERTISE_10_ONLY = 0x0061,
    MII_STATUS_LINK = 0x0004,
    MII_STATUS_LINK_AND_AUTONEG = 0x0024
};

enum {
    MIND_BUSY = 1,
    MCMD_READ = 1,
    MCFG_CLOCK = 0x18,
    COMMAND_RX_ENABLE = 0x01,
    COMMAND_TX_ENABLE = 0x02,
    COMMAND_RESET_ALL = 0x38,
    COMMAND_RESET_DATAPATHS = 0x30, /* TxReset and RxReset; the host registers keep their values */
    COMMAND_FULL_DUPLEX = 0x400,
    COMMAND_RMII = 0x200,
    COMMAND_HALF_BITS = 0x240,
    COMMAND_FULL_BITS = 0x640,
    SUPP_SPEED_100 = 0x100,
    MAC2_HALF = 0x30,
    MAC2_FULL = 0x31,
    IPGT_HALF = 0x12,
    IPGT_FULL = 0x15,
    MAC1_RESET_ALL = 0xcf00,
    MAC1_RESET_DATAPATHS = 0x0f00,  /* Tx, MCS/Tx, Rx, MCS/Rx */
    MAC1_RX_ENABLE = 1,
    PCONP_EMAC = 0x40000000,
    MODULE_ID_PIN_WORKAROUND = 0x39022000,
    PINSEL2_WORKAROUND = 0x50151105,
    IPGR_VALUE = 0xc12,
    CLRT_VALUE = 0x370f,
    MAXF_VALUE = 0x600,
    RX_FILTER_VALUE = 0x22,
    INT_CLEAR_ALL = 0xffff,
    INT_RX_OVERRUN = 0x01,          /* both fatal; set in IntStatus also with the interrupt disabled */
    INT_TX_UNDERRUN = 0x10,
    RX_STATUS_ACCEPT_MASK = 0x7b800000,
    RX_STATUS_ACCEPT_VALUE = 0x40000000,
    RX_STATUS_NO_DESCRIPTOR = 0x20000000,
    RX_STATUS_OVERRUN = 0x10000000,
    RX_STATUS_CRC = 0x00800000,
    RX_STATUS_ERROR_BITS = 0x3b800000,
    RX_SIZE_MASK = 0x7ff,
    RX_CRC_BYTES = 4,
    RX_MIN_SIZE_FIELD = RX_CRC_BYTES,
    RX_MAX_SIZE_FIELD = ETH_BUFFER_SIZE - 1,
    ETHERTYPE_OFFSET = 12,
    ETHERTYPE_IPV4 = 0x0800,
    ETHERTYPE_ARP = 0x0806,
    LED_MIN_BOARD_REVISION = 7
};

static const uint32_t DESCRIPTOR_CONTROL_INIT = 0x800005ffu; /* interrupt flag, size 0x5ff */
static const uint32_t TX_CONTROL_FLAGS = 0xc0000000u;        /* interrupt + last fragment */

static uint32_t rd(const struct eth_phy *e, enum eth_reg r) { return e->hal->reg_read(e->hal->ctx, r); }
static void wr(const struct eth_phy *e, enum eth_reg r, uint32_t v) { e->hal->reg_write(e->hal->ctx, r, v); }
static void delay(const struct eth_phy *e, uint32_t loops) { e->hal->delay_loops(e->hal->ctx, loops); }

static void set_bits(const struct eth_phy *e, enum eth_reg r, uint32_t bits) { wr(e, r, rd(e, r) | bits); }
static void clear_bits(const struct eth_phy *e, enum eth_reg r, uint32_t bits) { wr(e, r, rd(e, r) & ~bits); }

static void emit(const struct eth_phy *e, enum eth_event_kind kind, bool debug_only)
{
    struct eth_event ev;
    if (e->event == NULL || (debug_only && !e->debug)) return;
    ev.kind = kind;
    ev.phy = e->phy;
    ev.speed = e->speed;
    ev.mdix = e->mdix;
    ev.attempts = e->id_attempts;
    e->event(e->event_ctx, &ev);
}

static enum eth_status mdio_wait(const struct eth_phy *e)
{
    for (uint32_t n = 0; n < ETH_MDIO_POLL_LIMIT; ++n) {
        if ((rd(e, ETH_REG_MIND) & MIND_BUSY) == 0) return ETH_OK;
    }
    return ETH_ERR_TIMEOUT;
}

enum eth_status eth_mdio_read(struct eth_phy *e, uint8_t reg, uint16_t *value)
{
    enum eth_status st;
    if (e == NULL || value == NULL || reg > 31) return ETH_ERR_INVALID;
    wr(e, ETH_REG_MCMD, MCMD_READ);
    wr(e, ETH_REG_MADR, reg);
    st = mdio_wait(e);
    wr(e, ETH_REG_MCMD, 0);
    if (st != ETH_OK) {
        e->mdio_fail = (uint16_t)(ETH_MDIO_FAIL_READ | reg);
        return st;
    }
    *value = (uint16_t)(rd(e, ETH_REG_MRDD) & 0xffffu);
    return ETH_OK;
}

enum eth_status eth_mdio_write(struct eth_phy *e, uint8_t reg, uint16_t value)
{
    if (e == NULL || reg > 31) return ETH_ERR_INVALID;
    wr(e, ETH_REG_MCMD, 0);
    wr(e, ETH_REG_MADR, reg);
    wr(e, ETH_REG_MWTD, value);
    const enum eth_status st = mdio_wait(e);
    if (st != ETH_OK) e->mdio_fail = (uint16_t)(ETH_MDIO_FAIL_WRITE | reg);
    return st;
}

static enum eth_status mdio_discard_read(struct eth_phy *e, uint8_t reg)
{
    uint16_t ignored;
    return eth_mdio_read(e, reg, &ignored);
}

enum eth_status eth_phy_identify(struct eth_phy *e, enum eth_phy_id *id)
{
    uint16_t id1, id2;
    unsigned int model;
    if (id == NULL) return ETH_ERR_INVALID;
    *id = ETH_PHY_NONE;
    TRY(eth_mdio_read(e, MII_ID1, &id1));
    if (id1 == 0x0181) {
        TRY(eth_mdio_read(e, MII_ID2, &id2));
        if (id2 == 0xb8a0) *id = ETH_PHY_DM9161A;
        else if (id2 == 0xb8b0) *id = ETH_PHY_DM9161B;
        return ETH_OK;
    }
    if (id1 != 0x0022) return ETH_OK;
    TRY(eth_mdio_read(e, MII_ID2, &id2));
    if ((id2 >> 10) != 5) return ETH_OK;
    model = (id2 >> 4) & 0x3fu;
    if (model == 0x15) *id = ETH_PHY_KSZ8031RNL;
    else if (model == 0x16) *id = ETH_PHY_KSZ8081RNA;
    else *id = ETH_PHY_KSZ8041NL;
    return ETH_OK;
}

/* MAC side of a negotiated or forced link. */
static void mac_apply_link(const struct eth_phy *e, bool full, bool fast)
{
    wr(e, ETH_REG_MAC2, full ? MAC2_FULL : MAC2_HALF);
    if (fast) set_bits(e, ETH_REG_SUPP, SUPP_SPEED_100);
    else clear_bits(e, ETH_REG_SUPP, SUPP_SPEED_100);
    if (!full)
        clear_bits(e, ETH_REG_COMMAND, COMMAND_FULL_DUPLEX);   /* deviation: v2.95 only ever sets it */
    set_bits(e, ETH_REG_COMMAND, full ? COMMAND_FULL_BITS : COMMAND_HALF_BITS);
    wr(e, ETH_REG_IPGT, full ? IPGT_FULL : IPGT_HALF);
}

static enum eth_speed speed_of(bool full, bool fast)
{
    if (fast) return full ? ETH_SPEED_100_FULL : ETH_SPEED_100_HALF;
    return full ? ETH_SPEED_10_FULL : ETH_SPEED_10_HALF;
}

static void set_link(struct eth_phy *e, bool full, bool fast)
{
    mac_apply_link(e, full, fast);
    e->speed = speed_of(full, fast);
}

static enum eth_status force_mode(struct eth_phy *e, bool full, bool fast, uint16_t control)
{
    mac_apply_link(e, full, fast);
    return eth_mdio_write(e, MII_CONTROL, control);
}

static enum eth_status restart_autoneg(struct eth_phy *e, uint16_t advertise)
{
    TRY(eth_mdio_write(e, MII_ADVERTISE, advertise));
    return eth_mdio_write(e, MII_CONTROL, MII_CONTROL_AUTONEG_RESTART);
}

/* Identify after the MII reset, retrying while the ID is not a known PHY (see ETH_PHY_ID_ATTEMPTS). */
static enum eth_status identify_settled(struct eth_phy *e, enum eth_phy_id *id)
{
    uint8_t n = 0;
    do {
        if (n > 0) delay(e, ETH_PHY_ID_RETRY_LOOPS);
        ++n;
        TRY(eth_phy_identify(e, id));
    } while (*id == ETH_PHY_NONE && n < ETH_PHY_ID_ATTEMPTS);
    e->id_attempts = n;
    return ETH_OK;
}

enum eth_status eth_phy_configure(struct eth_phy *e, enum eth_mode mode)
{
    enum eth_phy_id id;
    uint16_t control = 0;
    bool done = false;
    if (e == NULL) return ETH_ERR_INVALID;
    e->phy_mode = mode;

    wr(e, ETH_REG_MCFG, MCFG_CLOCK);
    set_bits(e, ETH_REG_COMMAND, COMMAND_RMII);
    delay(e, ETH_PHY_SETTLE_LOOPS);
    wr(e, ETH_REG_SUPP, SUPP_SPEED_100);
    TRY(eth_mdio_write(e, MII_CONTROL, MII_CONTROL_RESET));
    delay(e, ETH_PHY_SETTLE_LOOPS);
    for (uint32_t n = 0; n < ETH_RESET_POLL_LIMIT && !done; ++n) {
        TRY(eth_mdio_read(e, MII_CONTROL, &control));
        done = (control & MII_CONTROL_RESET) == 0;
    }
    if (!done) return ETH_ERR_TIMEOUT;

    TRY(identify_settled(e, &id));
    /* A failed reconfigure (10 Mbit preference, revert) keeps the PHY already known, so the KSZ path stays in use. */
    if (id != ETH_PHY_NONE) e->phy = id;
    if (e->id_attempts > 1) emit(e, ETH_EVENT_PHY_ID_RETRIED, false);
    if (e->debug) {
        /* Printing the PHY name identifies the PHY again, so registers 2 and 3 are read twice. */
        enum eth_phy_id named;
        TRY(eth_phy_identify(e, &named));
        if (e->event != NULL) {
            const struct eth_event ev = {ETH_EVENT_PHY_IDENTIFIED, named, e->speed, e->mdix, e->id_attempts};
            e->event(e->event_ctx, &ev);
        }
    }
    if (id == ETH_PHY_NONE) return ETH_ERR_NO_PHY;

    switch (mode) {
    case ETH_MODE_AUTO: return restart_autoneg(e, MII_ADVERTISE_ALL);
    case ETH_MODE_10_HALF: return force_mode(e, false, false, MII_CONTROL_10_HALF);
    case ETH_MODE_10_FULL: return force_mode(e, true, false, MII_CONTROL_10_FULL);
    case ETH_MODE_100_HALF: return force_mode(e, false, true, MII_CONTROL_100_HALF);
    case ETH_MODE_100_FULL: return force_mode(e, true, true, MII_CONTROL_100_FULL);
    case ETH_MODE_AUTO_PREFER_10M: return restart_autoneg(e, MII_ADVERTISE_10_ONLY);
    default: return ETH_OK;   /* mode byte > 5 (e.g. erased settings): reset and identify only */
    }
}

enum eth_status eth_phy_power_down(struct eth_phy *e, bool power_down)
{
    uint16_t control;
    TRY(eth_mdio_read(e, MII_CONTROL, &control));
    control = power_down ? (uint16_t)(control | MII_CONTROL_POWER_DOWN)
                         : (uint16_t)(control & (uint16_t)~MII_CONTROL_POWER_DOWN);
    return eth_mdio_write(e, MII_CONTROL, control);
}

enum eth_status eth_phy_init(struct eth_phy *e, const struct eth_hal *hal, const uint8_t mac[6],
                             enum eth_mode mode, uint8_t board_revision)
{
    if (e == NULL || hal == NULL || mac == NULL)
        return ETH_ERR_INVALID;
    if (hal->reg_read == NULL || hal->reg_write == NULL || hal->mem_read32 == NULL ||
        hal->mem_write32 == NULL || hal->mem_read == NULL || hal->mem_write == NULL ||
        hal->ref_clock_running == NULL || hal->speed_led == NULL || hal->delay_loops == NULL)
        return ETH_ERR_INVALID;
    memset(e, 0, sizeof *e);
    e->hal = hal;
    memcpy(e->mac, mac, sizeof e->mac);
    e->mode = mode;
    e->board_revision = board_revision;
    e->debug = true;
    e->phy = ETH_PHY_NONE;
    e->speed = ETH_SPEED_NONE;
    e->prefer = ETH_PREFER_IDLE;
    return ETH_OK;
}

static uint32_t tx_desc(uint32_t i) { return (uint32_t)ETH_TX_DESCRIPTORS + i * 8u; }
static uint32_t rx_desc(uint32_t i) { return (uint32_t)ETH_RX_DESCRIPTORS + i * 8u; }

static void init_rings(const struct eth_phy *e)
{
    const struct eth_hal *h = e->hal;
    for (uint32_t i = 0; i < ETH_RING_SIZE; ++i) {
        h->mem_write32(h->ctx, tx_desc(i), (uint32_t)ETH_TX_BUFFERS + i * ETH_BUFFER_SIZE);
        h->mem_write32(h->ctx, tx_desc(i) + 4, DESCRIPTOR_CONTROL_INIT);
        h->mem_write32(h->ctx, rx_desc(i), (uint32_t)ETH_RX_BUFFERS + i * ETH_BUFFER_SIZE);
        h->mem_write32(h->ctx, rx_desc(i) + 4, DESCRIPTOR_CONTROL_INIT);
        h->mem_write32(h->ctx, (uint32_t)ETH_TX_STATUS_ARRAY + i * 4u, 0);
        h->mem_write32(h->ctx, (uint32_t)ETH_RX_STATUS_ARRAY + i * 8u, 0);
        h->mem_write32(h->ctx, (uint32_t)ETH_RX_STATUS_ARRAY + i * 8u + 4u, 0);
    }
}

static enum eth_status wait_ref_clock(const struct eth_phy *e)
{
    for (unsigned n = 0; n < ETH_CLOCK_WAIT_ATTEMPTS; ++n) {
        if (e->hal->ref_clock_running(e->hal->ctx))
            return ETH_OK;
        delay(e, ETH_CLOCK_WAIT_LOOPS);
    }
    return ETH_ERR_NO_CLOCK;
}

/* Stops RX and TX, resets both datapaths, rebuilds the rings and enables again. A PHY reset can disturb ENET_REF_CLK, which
 * can leave the datapaths dead while MDIO and the link look fine. No RX or TX slot may be held by the caller. */
static void datapath_start(const struct eth_phy *e)
{
    clear_bits(e, ETH_REG_COMMAND, COMMAND_TX_ENABLE | COMMAND_RX_ENABLE);
    clear_bits(e, ETH_REG_MAC1, MAC1_RX_ENABLE);
    set_bits(e, ETH_REG_MAC1, MAC1_RESET_DATAPATHS);
    set_bits(e, ETH_REG_COMMAND, COMMAND_RESET_DATAPATHS);
    delay(e, ETH_MAC_RESET_LOOPS);
    clear_bits(e, ETH_REG_MAC1, MAC1_RESET_DATAPATHS);

    init_rings(e);
    wr(e, ETH_REG_TX_DESCRIPTOR, (uint32_t)ETH_TX_DESCRIPTORS);
    wr(e, ETH_REG_TX_STATUS, (uint32_t)ETH_TX_STATUS_ARRAY);
    wr(e, ETH_REG_TX_DESCRIPTOR_NUMBER, ETH_RING_SIZE - 1);
    wr(e, ETH_REG_TX_PRODUCE_INDEX, 0);
    wr(e, ETH_REG_RX_DESCRIPTOR, (uint32_t)ETH_RX_DESCRIPTORS);
    wr(e, ETH_REG_RX_STATUS, (uint32_t)ETH_RX_STATUS_ARRAY);
    wr(e, ETH_REG_RX_DESCRIPTOR_NUMBER, ETH_RING_SIZE - 1);
    wr(e, ETH_REG_RX_CONSUME_INDEX, 0);
    wr(e, ETH_REG_RX_FILTER_CTRL, RX_FILTER_VALUE);
    wr(e, ETH_REG_INT_CLEAR, INT_CLEAR_ALL);
    set_bits(e, ETH_REG_COMMAND, COMMAND_RX_ENABLE);
    set_bits(e, ETH_REG_MAC1, MAC1_RX_ENABLE);
    set_bits(e, ETH_REG_COMMAND, COMMAND_TX_ENABLE);
}

static enum eth_status start(struct eth_phy *e);

static bool is_ksz(const struct eth_phy *e)
{
    return e->phy == ETH_PHY_KSZ8041NL || e->phy == ETH_PHY_KSZ8031RNL || e->phy == ETH_PHY_KSZ8081RNA;
}

enum eth_status eth_start(struct eth_phy *e)
{
    if (e == NULL) return ETH_ERR_INVALID;
    const enum eth_status st = start(e);
    e->start_status = (uint8_t)st;
    return st;
}

static enum eth_status start(struct eth_phy *e)
{
    enum eth_mode first_mode;

    set_bits(e, ETH_REG_PCONP, PCONP_EMAC);
    if (rd(e, ETH_REG_MODULE_ID) == MODULE_ID_PIN_WORKAROUND) {
        emit(e, ETH_EVENT_PIN_WORKAROUND, true);
        wr(e, ETH_REG_PINSEL2, PINSEL2_WORKAROUND);
    }
    wr(e, ETH_REG_MAC1, MAC1_RESET_ALL);
    wr(e, ETH_REG_COMMAND, COMMAND_RESET_ALL);
    delay(e, ETH_MAC_RESET_LOOPS);
    wr(e, ETH_REG_MAC1, 0);
    clear_bits(e, ETH_REG_COMMAND, COMMAND_TX_ENABLE);
    clear_bits(e, ETH_REG_COMMAND, COMMAND_RX_ENABLE);
    clear_bits(e, ETH_REG_MAC1, MAC1_RX_ENABLE);
    wr(e, ETH_REG_MAC2, 0);
    wr(e, ETH_REG_IPGR, IPGR_VALUE);
    wr(e, ETH_REG_CLRT, CLRT_VALUE);
    wr(e, ETH_REG_MAXF, MAXF_VALUE);

    first_mode = e->mode;
    if (e->mode == ETH_MODE_AUTO_PREFER_10M) {
        e->prefer = ETH_PREFER_ARMED;
        first_mode = ETH_MODE_AUTO;
    }
    TRY(eth_phy_configure(e, first_mode));
    if (!is_ksz(e))
        e->prefer = ETH_PREFER_IDLE;
    TRY(wait_ref_clock(e));   /* eth_phy_configure soft-resets the PHY */

    wr(e, ETH_REG_SA0, (uint32_t)e->mac[4] | ((uint32_t)e->mac[5] << 8));
    wr(e, ETH_REG_SA1, (uint32_t)e->mac[2] | ((uint32_t)e->mac[3] << 8));
    wr(e, ETH_REG_SA2, (uint32_t)e->mac[0] | ((uint32_t)e->mac[1] << 8));

    datapath_start(e);
    return ETH_OK;
}

/* ---- transmit / receive ---- */

enum eth_status eth_tx_begin(struct eth_phy *e, size_t length, struct eth_tx_slot *slot, bool *ready)
{
    uint32_t produce, consume, next, desc;

    if (ready != NULL) *ready = false;
    if (e == NULL || slot == NULL || length == 0 || length > ETH_BUFFER_SIZE) return ETH_ERR_INVALID;
    produce = rd(e, ETH_REG_TX_PRODUCE_INDEX);
    consume = rd(e, ETH_REG_TX_CONSUME_INDEX);
    if (produce >= ETH_RING_SIZE || consume >= ETH_RING_SIZE) return ETH_ERR_INVALID;
    next = (produce + 1u) % ETH_RING_SIZE;
    if (consume == next) {
        ++e->counters.tx_dropped;
        return ETH_OK;
    }
    desc = tx_desc(produce);
    slot->buffer = e->hal->mem_read32(e->hal->ctx, desc);
    e->tx_slot_taken = true;
    slot->next = next;
    slot->length = length;
    slot->written = 0;
    e->hal->mem_write32(e->hal->ctx, desc + 4, ((uint32_t)length - 1u) | TX_CONTROL_FLAGS);
    if (ready != NULL) *ready = true;
    return ETH_OK;
}

enum eth_status eth_tx_write(struct eth_phy *e, struct eth_tx_slot *slot, const uint8_t *data, size_t len)
{
    if (e == NULL || slot == NULL || (data == NULL && len != 0)) return ETH_ERR_INVALID;
    if (len == 0) return ETH_OK;
    if (slot->written > slot->length || len > slot->length - slot->written) return ETH_ERR_INVALID;
    e->hal->mem_write(e->hal->ctx, slot->buffer + (uint32_t)slot->written, data, len);
    slot->written += len;
    return ETH_OK;
}

enum eth_status eth_tx_commit(struct eth_phy *e, const struct eth_tx_slot *slot)
{
    if (e == NULL || slot == NULL || slot->written != slot->length) return ETH_ERR_INVALID;
    wr(e, ETH_REG_TX_PRODUCE_INDEX, slot->next);
    return ETH_OK;
}

enum eth_status eth_tx_frame(struct eth_phy *e, const uint8_t *frame, size_t length, bool *queued)
{
    struct eth_tx_slot slot;
    enum eth_status st;
    bool ready = false;

    if (queued != NULL) *queued = false;
    if (frame == NULL) return ETH_ERR_INVALID;
    st = eth_tx_begin(e, length, &slot, &ready);
    if (st != ETH_OK || !ready) return st;
    st = eth_tx_write(e, &slot, frame, length);
    if (st != ETH_OK) return st;
    st = eth_tx_commit(e, &slot);
    if (st == ETH_OK && queued != NULL) *queued = true;
    return st;
}

static enum eth_ethertype_class classify_type(uint32_t buffer, const struct eth_hal *hal, size_t length)
{
    uint8_t etype[2];
    unsigned int type;

    if (length < ETHERTYPE_OFFSET + 2) return ETH_ETHERTYPE_OTHER;
    hal->mem_read(hal->ctx, buffer + ETHERTYPE_OFFSET, etype, sizeof etype);
    type = ((unsigned int)etype[0] << 8) | etype[1];
    if (type == ETHERTYPE_IPV4) return ETH_ETHERTYPE_IPV4;
    if (type == ETHERTYPE_ARP) return ETH_ETHERTYPE_ARP;
    return ETH_ETHERTYPE_OTHER;
}

static void count_rx_errors(struct eth_phy *e, uint32_t status)
{
    if (status & RX_STATUS_NO_DESCRIPTOR) ++e->counters.rx_no_descriptor;
    if (status & RX_STATUS_OVERRUN) ++e->counters.rx_overrun;
    if (status & RX_STATUS_CRC) ++e->counters.rx_crc;
    if (status & RX_STATUS_ERROR_BITS) ++e->counters.rx_error;
}

enum eth_status eth_rx_peek(struct eth_phy *e, struct eth_rx_slot *slot, struct eth_rx_frame *frame)
{
    uint32_t produce, consume, status, size_field;

    if (e == NULL || slot == NULL || frame == NULL) return ETH_ERR_INVALID;
    memset(slot, 0, sizeof *slot);
    frame->outcome = ETH_RX_EMPTY;
    frame->length = 0;
    frame->ethertype = ETH_ETHERTYPE_OTHER;
    produce = rd(e, ETH_REG_RX_PRODUCE_INDEX);
    consume = rd(e, ETH_REG_RX_CONSUME_INDEX);
    if (produce >= ETH_RING_SIZE || consume >= ETH_RING_SIZE) return ETH_ERR_INVALID;
    if (produce == consume) return ETH_OK;
    if ((produce + ETH_RING_SIZE - consume) % ETH_RING_SIZE == ETH_RING_SIZE - 1u) ++e->counters.rx_ring_full;

    status = e->hal->mem_read32(e->hal->ctx, (uint32_t)ETH_RX_STATUS_ARRAY + consume * 8u);
    size_field = status & RX_SIZE_MASK;
    count_rx_errors(e, status);
    slot->next = (consume + 1u) % ETH_RING_SIZE;
    if ((status & RX_STATUS_ACCEPT_MASK) == RX_STATUS_ACCEPT_VALUE && size_field >= RX_MIN_SIZE_FIELD &&
        size_field <= RX_MAX_SIZE_FIELD) {
        size_t length = size_field - (RX_CRC_BYTES - 1u);
        uint32_t buffer = e->hal->mem_read32(e->hal->ctx, rx_desc(consume));
        slot->buffer = buffer;
        slot->length = length;
        frame->outcome = ETH_RX_FRAME;
        frame->length = length;
        frame->ethertype = classify_type(buffer, e->hal, length);
        return ETH_OK;
    }
    frame->outcome = ETH_RX_DROPPED;
    wr(e, ETH_REG_RX_CONSUME_INDEX, slot->next);
    return ETH_OK;
}

enum eth_status eth_rx_read(struct eth_phy *e, const struct eth_rx_slot *slot, size_t offset, uint8_t *dst, size_t len)
{
    if (e == NULL || slot == NULL || (dst == NULL && len != 0)) return ETH_ERR_INVALID;
    if (offset > slot->length || len > slot->length - offset) return ETH_ERR_INVALID;
    if (len != 0)
        e->hal->mem_read(e->hal->ctx, slot->buffer + (uint32_t)offset, dst, len);
    return ETH_OK;
}

enum eth_status eth_rx_release(struct eth_phy *e, const struct eth_rx_slot *slot)
{
    if (e == NULL || slot == NULL) return ETH_ERR_INVALID;
    wr(e, ETH_REG_RX_CONSUME_INDEX, slot->next);
    return ETH_OK;
}

enum eth_status eth_rx_poll(struct eth_phy *e, uint8_t *out, size_t capacity, struct eth_rx_frame *frame)
{
    struct eth_rx_slot slot;
    enum eth_status st;

    if (e == NULL || frame == NULL || (out == NULL && capacity != 0)) return ETH_ERR_INVALID;
    st = eth_rx_peek(e, &slot, frame);
    if (st != ETH_OK || frame->outcome != ETH_RX_FRAME) return st;
    if (slot.length > capacity) {
        frame->outcome = ETH_RX_NO_BUFFER;
        frame->length = 0;
        frame->ethertype = ETH_ETHERTYPE_OTHER;
    } else {
        st = eth_rx_read(e, &slot, 0, out, slot.length);
        if (st != ETH_OK) {
            (void)eth_rx_release(e, &slot);
            return st;
        }
    }
    return eth_rx_release(e, &slot);
}

/* ---- link polling ---- */

static bool speed_is_10m(enum eth_speed s) { return s == ETH_SPEED_10_HALF || s == ETH_SPEED_10_FULL; }
static bool speed_is_100m(enum eth_speed s) { return s == ETH_SPEED_100_HALF || s == ETH_SPEED_100_FULL; }

/* The status register latches link-down, so it is read three times and the third value
 * is judged. */
static enum eth_status read_status(struct eth_phy *e, uint16_t *status)
{
    TRY(mdio_discard_read(e, MII_STATUS));
    TRY(mdio_discard_read(e, MII_STATUS));
    return eth_mdio_read(e, MII_STATUS, status);
}

/* Deviation from v2.95: the 10 Mbit preference works on the KSZ parts only. On a DM9161 v2.95
 * gets no network with it; here the mode means plain auto-negotiation there. */
static bool dm_autoneg(const struct eth_phy *e)
{
    return e->mode == ETH_MODE_AUTO || e->mode == ETH_MODE_AUTO_PREFER_10M;
}

static enum eth_status link_lost(struct eth_phy *e)
{
    e->link_up = false;
    e->speed = ETH_SPEED_NONE;
    e->mdix = false;
    if (is_ksz(e)) {
        if (e->mode == ETH_MODE_AUTO) {
            TRY(restart_autoneg(e, MII_ADVERTISE_ALL));
        } else if (e->mode == ETH_MODE_AUTO_PREFER_10M && e->prefer != ETH_PREFER_RENEGOTIATING) {
            TRY(restart_autoneg(e, MII_ADVERTISE_ALL));
            e->prefer = ETH_PREFER_ARMED;
        }
    } else if (dm_autoneg(e)) {
        TRY(eth_mdio_write(e, MII_CONTROL, MII_CONTROL_AUTONEG_RESTART));
    }
    emit(e, ETH_EVENT_LINK_LOST, true);
    return ETH_OK;
}

/* KSZ8041NL reports the operating mode in register 0x1f and the MDI-X state in bit 11 of
 * 0x1e; the other two KSZ parts use 0x1e bits 2:0 and bit 5. */
static enum eth_status ksz_read_mdix(struct eth_phy *e)
{
    uint16_t v;
    TRY(eth_mdio_read(e, MII_KSZ_CTRL1, &v));
    e->mdix = (v & (e->phy == ETH_PHY_KSZ8041NL ? 0x0800u : 0x0020u)) != 0;
    return ETH_OK;
}

static enum eth_status ksz_decode_link(struct eth_phy *e)
{
    uint16_t v;
    unsigned int op_mode;
    e->link_up = true;
    if (e->phy == ETH_PHY_KSZ8041NL) {
        TRY(eth_mdio_read(e, MII_KSZ_CTRL2, &v));
        op_mode = (v >> 2) & 7u;
    } else {
        TRY(eth_mdio_read(e, MII_KSZ_CTRL1, &v));
        op_mode = v & 7u;
    }
    TRY(ksz_read_mdix(e));
    switch (op_mode) {
    case 6: set_link(e, true, true); break;
    case 2: set_link(e, false, true); break;
    case 5: set_link(e, true, false); break;
    case 1: set_link(e, false, false); break;
    default:
        /* Deliberate deviation: an unresolved operation mode counts as no link yet, and the next poll (1 s) decodes
         * again. Keeping the link up with speed 0 would leave the MAC at a stale speed until the link drops, and a
         * 10 Mbit preference would never settle. Seen on a radio unit right after the 10 Mbit renegotiation. */
        e->link_up = false;
        break;
    }
    return ETH_OK;
}

/* eth_phy_configure with the MAC already running. The link counts as down from here: the PHY starts over, and the MAC is
 * set for the new speed when the link is decoded again. RX and TX stay stopped unless everything succeeds; eth_link_poll
 * then repeats the whole step every ETH_REPAIR_POLLS polls. */
static enum eth_status reconfigure_running(struct eth_phy *e, enum eth_mode mode)
{
    clear_bits(e, ETH_REG_COMMAND, COMMAND_TX_ENABLE | COMMAND_RX_ENABLE);
    clear_bits(e, ETH_REG_MAC1, MAC1_RX_ENABLE);
    e->link_up = false;
    e->speed = ETH_SPEED_NONE;
    e->mdix = false;
    const bool first_failure = e->fault == ETH_OK;
    e->fault = eth_phy_configure(e, mode);
    if (e->fault == ETH_OK)
        e->fault = wait_ref_clock(e);
    if (e->fault != ETH_OK) {
        e->repair_wait = ETH_REPAIR_POLLS;
        if (first_failure) emit(e, ETH_EVENT_DATAPATH_STOPPED, false);
        return e->fault;
    }
    datapath_start(e);
    return ETH_OK;
}

static enum eth_status prefer_countdown(struct eth_phy *e)
{
    --e->prefer_retries;
    if (e->prefer_retries == 0) {
        emit(e, ETH_EVENT_PREFER_REVERT, false);
        e->prefer = ETH_PREFER_SETTLED;   /* first: a failed reconfigure must not count below zero next poll */
        TRY(reconfigure_running(e, ETH_MODE_AUTO));
    }
    return ETH_OK;
}

static enum eth_status prefer_after_link(struct eth_phy *e)
{
    if (e->prefer == ETH_PREFER_ARMED) {
        if (speed_is_100m(e->speed)) {
            e->prefer = ETH_PREFER_RENEGOTIATING;   /* first: a repair goes on from this state */
            e->prefer_retries = ETH_PREFER_RETRIES;
            emit(e, ETH_EVENT_PREFER_RENEGOTIATE, false);
            return reconfigure_running(e, ETH_MODE_AUTO_PREFER_10M);
        }
        if (speed_is_10m(e->speed)) {
            e->prefer_retries = 0;
            e->prefer = ETH_PREFER_IDLE;
            emit(e, ETH_EVENT_PREFER_ALREADY_10M, false);
        }
    } else if (e->prefer == ETH_PREFER_RENEGOTIATING) {
        if (speed_is_10m(e->speed)) {
            e->prefer = ETH_PREFER_SETTLED;
            e->prefer_retries = 0;
            emit(e, ETH_EVENT_PREFER_SUCCESS, false);
            return ETH_OK;
        }
        e->link_up = false;
        return prefer_countdown(e);
    }
    return ETH_OK;
}

/* KSZ path ends here: 100 Mbit LED, then the link-up diagnostic. */
static void link_report(struct eth_phy *e)
{
    if (e->link_up && speed_is_100m(e->speed)) {
        if (e->board_revision >= LED_MIN_BOARD_REVISION) e->hal->speed_led(e->hal->ctx, true);
    } else if (e->board_revision >= LED_MIN_BOARD_REVISION) {
        e->hal->speed_led(e->hal->ctx, false);
    }
    if (e->link_up) emit(e, ETH_EVENT_LINK_UP, true);
}

static enum eth_status poll_ksz_down(struct eth_phy *e, uint16_t status)
{
    switch (e->mode) {
    case ETH_MODE_AUTO:
        if ((status & MII_STATUS_LINK_AND_AUTONEG) == MII_STATUS_LINK_AND_AUTONEG) TRY(ksz_decode_link(e));
        break;
    case ETH_MODE_AUTO_PREFER_10M:
        if (status & MII_STATUS_LINK) {
            TRY(ksz_decode_link(e));
            if (e->link_up) TRY(prefer_after_link(e)); /* unresolved mode: no retry spent, decode again next poll */
        } else if (e->prefer == ETH_PREFER_RENEGOTIATING) {
            TRY(prefer_countdown(e));
        }
        break;
    default:
        if (status & MII_STATUS_LINK) {
            e->link_up = true;
            e->speed = (enum eth_speed)e->mode;
            TRY(ksz_read_mdix(e));
        }
        break;
    }
    link_report(e);
    return ETH_OK;
}

static enum eth_status dm_read_mdix(struct eth_phy *e)
{
    uint16_t v;
    TRY(eth_mdio_read(e, MII_DM_MDIX, &v));
    e->mdix = (v & 0x80u) != 0;
    return ETH_OK;
}

static enum eth_status poll_dm_down(struct eth_phy *e, uint16_t status)
{
    if (dm_autoneg(e)) {
        if ((status & MII_STATUS_LINK_AND_AUTONEG) == MII_STATUS_LINK_AND_AUTONEG) {
            uint16_t v;
            e->link_up = true;
            TRY(dm_read_mdix(e));
            TRY(eth_mdio_read(e, MII_DM_SPEED, &v));
            if (v & 0x8000u) set_link(e, true, true);
            if (v & 0x4000u) set_link(e, false, true);
            if (v & 0x2000u) set_link(e, true, false);
            if (v & 0x1000u) set_link(e, false, false);
        }
    } else if (status & MII_STATUS_LINK) {
        e->link_up = true;
        e->speed = (enum eth_speed)e->mode;
        TRY(dm_read_mdix(e));
    }
    if (e->link_up) emit(e, ETH_EVENT_LINK_UP, true);
    return ETH_OK;
}

/* A full ring empties within milliseconds. An index outside the ring blocks transmission in the same way. */
static bool tx_ring_blocked(const struct eth_phy *e)
{
    const uint32_t produce = rd(e, ETH_REG_TX_PRODUCE_INDEX), consume = rd(e, ETH_REG_TX_CONSUME_INDEX);

    return produce >= ETH_RING_SIZE || consume >= ETH_RING_SIZE || (produce + 1u) % ETH_RING_SIZE == consume;
}

/* See eth_link_poll. Without ENET_REF_CLK the reset would not work: the next poll tries again. */
static void recover_datapaths(struct eth_phy *e)
{
    const uint32_t fatal = rd(e, ETH_REG_INT_STATUS) & (INT_RX_OVERRUN | INT_TX_UNDERRUN);

    if (!e->link_up || e->tx_slot_taken || !tx_ring_blocked(e))
        e->tx_stuck_polls = 0;
    else if (e->tx_stuck_polls < ETH_TX_STUCK_POLLS)
        ++e->tx_stuck_polls;
    e->tx_slot_taken = false;
    const bool stuck = e->tx_stuck_polls == ETH_TX_STUCK_POLLS;
    if ((fatal == 0 && !stuck) || !e->hal->ref_clock_running(e->hal->ctx))
        return;
    datapath_start(e);
    e->tx_stuck_polls = 0;
    if (fatal & INT_RX_OVERRUN) {
        ++e->counters.rx_fatal;
        emit(e, ETH_EVENT_RX_FATAL, false);
    }
    if (fatal & INT_TX_UNDERRUN) {
        ++e->counters.tx_fatal;
        emit(e, ETH_EVENT_TX_FATAL, false);
    }
    if (stuck) {
        ++e->counters.tx_stuck;
        emit(e, ETH_EVENT_TX_STUCK, false);
    }
}

enum eth_status eth_link_poll(struct eth_phy *e)
{
    uint16_t status;
    if (e == NULL) return ETH_ERR_INVALID;
    if (e->fault != ETH_OK) {
        if (--e->repair_wait != 0) return e->fault;
        return reconfigure_running(e, e->phy_mode);
    }
    recover_datapaths(e);
    TRY(read_status(e, &status));
    if (e->link_up) {
        if (status & MII_STATUS_LINK) return ETH_OK;
        return link_lost(e);
    }
    return is_ksz(e) ? poll_ksz_down(e, status) : poll_dm_down(e, status);
}

bool eth_prefer_pending(const struct eth_phy *e)
{
    return e->prefer == ETH_PREFER_ARMED || e->prefer == ETH_PREFER_RENEGOTIATING;
}

const char *eth_phy_name(enum eth_phy_id id)
{
    switch (id) {
    case ETH_PHY_DM9161A: return "DM9161A";
    case ETH_PHY_DM9161B: return "DM9161B";
    case ETH_PHY_KSZ8041NL: return "KSZ8041NL";
    case ETH_PHY_KSZ8031RNL: return "KSZ8031RNL";
    case ETH_PHY_KSZ8081RNA: return "KSZ8081RNA";
    case ETH_PHY_NONE: break;
    }
    return "error";
}

void eth_phy_set_event_sink(struct eth_phy *e, void (*event)(void *ctx, const struct eth_event *event), void *ctx)
{
    e->event = event;
    e->event_ctx = ctx;
}

void eth_diag_report(struct eth_phy *e, void (*line)(void *ctx, const char *text), void *ctx)
{
    char text[80];
    uint16_t bmcr = 0, bmsr = 0, ctrl = 0, ctrl2 = 0;

    (void)fmt_snprintf(text, sizeof text, "eth     %s  link %s %s  id reads %u\n", eth_phy_name(e->phy),
                       e->link_up ? "up" : "down", e->link_up ? eth_speed_name(e->speed) : "-", (unsigned)e->id_attempts);
    line(ctx, text);
    if (e->fault != ETH_OK) {
        (void)fmt_snprintf(text, sizeof text, "eth     rx/tx stopped, status %u, retrying\n", (unsigned)e->fault);
        line(ctx, text);
    }
    if (!e->hal->ref_clock_running(e->hal->ctx)) {
        line(ctx, "eth     ref clock stopped\n");
        return;
    }
    line(ctx, "eth     ref clock running\n");
    (void)fmt_snprintf(text, sizeof text, "mac     mac1 %04x  mac2 %04x  supp %04x\n", (unsigned)rd(e, ETH_REG_MAC1),
                       (unsigned)rd(e, ETH_REG_MAC2), (unsigned)rd(e, ETH_REG_SUPP));
    line(ctx, text);
    (void)fmt_snprintf(text, sizeof text, "mac     command %04x  status %x  intstatus %04x\n",
                       (unsigned)rd(e, ETH_REG_COMMAND), (unsigned)rd(e, ETH_REG_STATUS),
                       (unsigned)rd(e, ETH_REG_INT_STATUS));
    line(ctx, text);
    (void)fmt_snprintf(text, sizeof text, "mac     rsv %08x\n", (unsigned)rd(e, ETH_REG_RSV));
    line(ctx, text);
    (void)fmt_snprintf(text, sizeof text, "ring    rx produce %u consume %u  tx produce %u consume %u\n",
                       (unsigned)rd(e, ETH_REG_RX_PRODUCE_INDEX), (unsigned)rd(e, ETH_REG_RX_CONSUME_INDEX),
                       (unsigned)rd(e, ETH_REG_TX_PRODUCE_INDEX), (unsigned)rd(e, ETH_REG_TX_CONSUME_INDEX));
    line(ctx, text);
    if (eth_mdio_read(e, MII_CONTROL, &bmcr) == ETH_OK && eth_mdio_read(e, MII_STATUS, &bmsr) == ETH_OK &&
        eth_mdio_read(e, is_ksz(e) ? MII_KSZ_CTRL1 : MII_DM_SPEED, &ctrl) == ETH_OK &&
        (!is_ksz(e) || eth_mdio_read(e, MII_KSZ_CTRL2, &ctrl2) == ETH_OK))   /* the KSZ8041NL reports its mode here */
        (void)fmt_snprintf(text, sizeof text, is_ksz(e) ? "phy     reg00 %04x  reg01 %04x  reg1e %04x  reg1f %04x\n"
                                             : "phy     reg00 %04x  reg01 %04x  reg11 %04x\n",
                           (unsigned)bmcr, (unsigned)bmsr, (unsigned)ctrl, (unsigned)ctrl2);
    else
        (void)fmt_snprintf(text, sizeof text, "phy     no answer\n");
    line(ctx, text);
    (void)fmt_snprintf(text, sizeof text, "errors  rx full %u  overrun %u  crc %u  tx dropped %u\n",
                       (unsigned)e->counters.rx_ring_full, (unsigned)e->counters.rx_overrun,
                       (unsigned)e->counters.rx_crc, (unsigned)e->counters.tx_dropped);
    line(ctx, text);
    (void)fmt_snprintf(text, sizeof text, "resets  rx overrun %u  tx underrun %u  tx stuck %u\n",
                       (unsigned)e->counters.rx_fatal, (unsigned)e->counters.tx_fatal, (unsigned)e->counters.tx_stuck);
    line(ctx, text);
}

void eth_event_text(const struct eth_event *ev, char *buf, size_t cap)
{
    if (cap == 0)
        return;
    switch (ev->kind) {
    case ETH_EVENT_PHY_IDENTIFIED:
        if (ev->phy == ETH_PHY_NONE)
            (void)fmt_snprintf(buf, cap, "eth: PHY not identified");
        else
            (void)fmt_snprintf(buf, cap, "eth: PHY is %s", eth_phy_name(ev->phy));
        return;
    case ETH_EVENT_DATAPATH_STOPPED: (void)fmt_snprintf(buf, cap, "eth: PHY reconfigure failed, rx/tx stopped"); return;
    case ETH_EVENT_RX_FATAL: (void)fmt_snprintf(buf, cap, "eth: receive overrun, rx/tx reset"); return;
    case ETH_EVENT_TX_FATAL: (void)fmt_snprintf(buf, cap, "eth: transmit underrun, rx/tx reset"); return;
    case ETH_EVENT_TX_STUCK: (void)fmt_snprintf(buf, cap, "eth: transmitter stuck, rx/tx reset"); return;
    case ETH_EVENT_PIN_WORKAROUND: (void)fmt_snprintf(buf, cap, "eth: early chip revision, EMAC pin workaround on"); return;
    case ETH_EVENT_LINK_LOST: (void)fmt_snprintf(buf, cap, "eth: link down"); return;
    case ETH_EVENT_PHY_ID_RETRIED: (void)fmt_snprintf(buf, cap, "eth: PHY ID took %u reads", (unsigned)ev->attempts); return;
    case ETH_EVENT_LINK_UP:
        (void)fmt_snprintf(buf, cap, "eth: link up, %s, %s", eth_speed_name(ev->speed), ev->mdix ? "MDI-X" : "MDI");
        return;
    case ETH_EVENT_PREFER_RENEGOTIATE: (void)fmt_snprintf(buf, cap, "eth: 10 Mbit/s preferred, renegotiating"); return;
    case ETH_EVENT_PREFER_ALREADY_10M: (void)fmt_snprintf(buf, cap, "eth: 10 Mbit/s preferred, link is already 10 Mbit/s"); return;
    case ETH_EVENT_PREFER_SUCCESS: (void)fmt_snprintf(buf, cap, "eth: link changed to 10 Mbit/s"); return;
    case ETH_EVENT_PREFER_REVERT: (void)fmt_snprintf(buf, cap, "eth: cannot change to 10 Mbit/s, back to autonegotiation"); return;
    }
    buf[0] = '\0';
}

const char *eth_speed_name(enum eth_speed speed)
{
    switch (speed) {
    case ETH_SPEED_10_HALF: return "10HDX";
    case ETH_SPEED_10_FULL: return "10FDX";
    case ETH_SPEED_100_HALF: return "100HDX";
    case ETH_SPEED_100_FULL: return "100FDX";
    case ETH_SPEED_NONE: break;
    }
    return "?";
}

const char *eth_mdix_name(bool mdix) { return mdix ? "MDI-X" : "MDI"; }
