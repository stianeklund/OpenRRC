/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RRC_ETHERNET_PHY_H
#define RRC_ETHERNET_PHY_H
/* Ethernet PHY / EMAC driver logic. All hardware access goes
 * through struct eth_hal; nothing here touches a register or RAM address directly. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hal/eth_hal.h"

enum eth_status {
    ETH_OK = 0,
    ETH_ERR_INVALID,  /* bad argument or impossible ring index */
    ETH_ERR_TIMEOUT,  /* MDIO busy never cleared, or PHY reset bit never self-cleared */
    ETH_ERR_NO_PHY,   /* MII ID registers matched none of the known PHYs */
    ETH_ERR_NO_CLOCK  /* ENET_REF_CLK did not come back after a PHY reset */
};

enum eth_phy_id {
    ETH_PHY_NONE = 0,
    ETH_PHY_DM9161A = 1,
    ETH_PHY_DM9161B = 2,
    ETH_PHY_KSZ8041NL = 3,
    ETH_PHY_KSZ8031RNL = 4,
    ETH_PHY_KSZ8081RNA = 5
};

/* Link mode requested by the caller. Values 1..4 force speed/duplex. Values above 5 (an erased settings byte) are accepted: the
 * PHY is reset and identified, nothing mode specific is written, and the link poll treats them as forced. */
enum eth_mode {
    ETH_MODE_AUTO = 0,
    ETH_MODE_10_HALF = 1,
    ETH_MODE_10_FULL = 2,
    ETH_MODE_100_HALF = 3,
    ETH_MODE_100_FULL = 4,
    ETH_MODE_AUTO_PREFER_10M = 5
};

/* Negotiated link. ETH_SPEED_MODE_QUIRK is only produced by a quirk
 * (DM9161 PHY with ETH_MODE_AUTO_PREFER_10M copies the raw mode value). */
enum eth_speed {
    ETH_SPEED_NONE = 0,
    ETH_SPEED_10_HALF = 1,
    ETH_SPEED_10_FULL = 2,
    ETH_SPEED_100_HALF = 3,
    ETH_SPEED_100_FULL = 4,
    ETH_SPEED_MODE_QUIRK = 5
};

enum eth_prefer_state {
    ETH_PREFER_IDLE = 0,
    ETH_PREFER_ARMED = 1,           /* waiting for the first link, then decide */
    ETH_PREFER_RENEGOTIATING = 2,   /* advertising 10M only, counting polls */
    ETH_PREFER_SETTLED = 0xff       /* finished or reverted to plain auto */
};

enum eth_event_kind {
    ETH_EVENT_PHY_IDENTIFIED,       /* debug only: phy */
    ETH_EVENT_PIN_WORKAROUND,       /* debug only: module id 0x39022000 pin fix applied */
    ETH_EVENT_LINK_UP,              /* debug only: speed, mdix */
    ETH_EVENT_LINK_LOST,            /* debug only */
    ETH_EVENT_PREFER_ALREADY_10M,   /* always */
    ETH_EVENT_PREFER_RENEGOTIATE,   /* always */
    ETH_EVENT_PREFER_SUCCESS,       /* always */
    ETH_EVENT_PREFER_REVERT,        /* always */
    ETH_EVENT_PHY_ID_RETRIED,       /* always; OpenRRC diagnostic: attempts */
    ETH_EVENT_DATAPATH_STOPPED,     /* always; a runtime PHY reconfigure failed, repaired by a later link poll */
    ETH_EVENT_RX_FATAL,             /* always; RX and TX datapaths reset after a fatal receive overrun */
    ETH_EVENT_TX_FATAL,             /* always; the same after a fatal transmit underrun */
    ETH_EVENT_TX_STUCK              /* always; the same after the transmitter stopped with a full ring */
};

struct eth_event {
    enum eth_event_kind kind;
    enum eth_phy_id phy;
    enum eth_speed speed;
    bool mdix;
    uint8_t attempts;         /* ETH_EVENT_PHY_ID_RETRIED: ID reads made */
};

/* Buffer RAM layout (EMAC SRAM). Descriptor = {packet address, control}; 4 entries each. */
enum {
    ETH_RING_SIZE = 4,
    ETH_BUFFER_SIZE = 0x600,
    ETH_RAM_BASE = 0x7fe00000,
    ETH_TX_BUFFERS = ETH_RAM_BASE,
    ETH_RX_BUFFERS = ETH_RAM_BASE + 0x1800,
    ETH_TX_DESCRIPTORS = ETH_RAM_BASE + 0x3f90,
    ETH_TX_STATUS_ARRAY = ETH_RAM_BASE + 0x3fb0,
    ETH_RX_DESCRIPTORS = ETH_RAM_BASE + 0x3fc0,
    ETH_RX_STATUS_ARRAY = ETH_RAM_BASE + 0x3fe0,
    ETH_RAM_END = ETH_RAM_BASE + 0x4000
};

/* Bounds of the busy-wait loops. */
enum {
    ETH_MDIO_POLL_LIMIT = 100000,
    ETH_RESET_POLL_LIMIT = 30000,   /* about 0.6 s; IEEE 802.3 allows a PHY 0.5 s to finish a reset */
    /* Wait for ENET_REF_CLK after a PHY reset: up to this many checks, this many delay loops apart. */
    ETH_CLOCK_WAIT_ATTEMPTS = 100,
    ETH_CLOCK_WAIT_LOOPS = 10000,
    ETH_PHY_SETTLE_LOOPS = 32,
    /* The MAC resets are held for about 90 us: many MAC clock periods, also at 10 Mbit/s. */
    ETH_MAC_RESET_LOOPS = 500,
    ETH_TX_STUCK_POLLS = 2,         /* link polls (1 s) with a full TX ring that takes no frame: the transmitter is stuck */
    ETH_REPAIR_POLLS = 5,           /* link polls between two attempts to repair a failed reconfigure */
    ETH_PREFER_RETRIES = 5,
    /* Deliberate deviation: one ID read after the MII reset is not enough. On a radio unit that read sometimes returns a
     * wrong ID (more often with USB connected), which left Ethernet off for the whole boot or switched to the DM9161
     * path. Retry up to 10 reads, about 1 ms apart. */
    ETH_PHY_ID_ATTEMPTS = 10,
    ETH_PHY_ID_RETRY_LOOPS = 10000
};

struct eth_counters {
    uint32_t tx_dropped;       /* TX ring full */
    uint32_t rx_no_descriptor; /* RX status bit 29 */
    uint32_t rx_overrun;       /* RX status bit 28 */
    uint32_t rx_crc;           /* RX status bit 23 */
    uint32_t rx_error;         /* any of bits 29,28,27,25,24,23 */
    /* OpenRRC diagnostic: polls that found the receive ring full (ETH_RING_SIZE - 1 frames waiting). The EMAC has no
     * descriptor for a frame that arrives then, so frames may have been lost while the main loop was away. */
    uint32_t rx_ring_full;
    uint32_t rx_fatal;         /* datapath resets, by cause (see eth_link_poll) */
    uint32_t tx_fatal;
    uint32_t tx_stuck;
};

struct eth_phy {
    const struct eth_hal *hal;
    uint8_t mac[6];
    enum eth_mode mode;
    uint8_t board_revision;   /* >= 7 enables the 100 Mbit LED */
    bool debug;               /* gates the "debug only" diagnostics; starts true and nothing clears it */
    enum eth_phy_id phy;
    bool link_up;
    enum eth_speed speed;
    bool mdix;
    enum eth_prefer_state prefer;
    uint8_t prefer_retries;
    struct eth_counters counters;
    /* Last MDIO transfer that timed out (OpenRRC diagnostic): 0 none, else ETH_MDIO_FAIL_READ or
     * ETH_MDIO_FAIL_WRITE ORed with the MII register. Kept until eth_phy_init. */
    uint16_t mdio_fail;
    uint8_t id_attempts;      /* ID reads the last eth_phy_configure needed (1 = first read was good) */
    uint8_t start_status;     /* enum eth_status of the last eth_start (diagnostic) */
    enum eth_mode phy_mode;   /* mode of the last eth_phy_configure; a repair sets it again */
    enum eth_status fault;    /* not ETH_OK: a runtime reconfigure failed like this; RX and TX are stopped until a repair */
    uint8_t repair_wait;      /* link polls left before the next repair attempt */
    bool tx_slot_taken;       /* the TX ring had room for a frame since the last link poll */
    uint8_t tx_stuck_polls;
    /* Ordered diagnostics for the owner (console text: eth_event_text); NULL drops them. Set after eth_phy_init. */
    void (*event)(void *ctx, const struct eth_event *event);
    void *event_ctx;
};

enum eth_status eth_phy_init(struct eth_phy *e, const struct eth_hal *hal, const uint8_t mac[6],
                             enum eth_mode mode, uint8_t board_revision);

void eth_phy_set_event_sink(struct eth_phy *e, void (*event)(void *ctx, const struct eth_event *event), void *ctx);

/* The console line for an event (no trailing newline): `eth: PHY is <name>`, the pin workaround, `eth: link down`,
 * `eth: link up, <speed>, <MDI|MDI-X>` and the four 10 Mbit/s preference messages. Always NUL-terminated when cap > 0. */
void eth_event_text(const struct eth_event *event, char *buf, size_t cap);

enum {
    ETH_MDIO_FAIL_READ = 0x100,
    ETH_MDIO_FAIL_WRITE = 0x200
};

enum eth_status eth_mdio_read(struct eth_phy *e, uint8_t reg, uint16_t *value);
enum eth_status eth_mdio_write(struct eth_phy *e, uint8_t reg, uint16_t value);
/* Reads MII registers 2 and 3; ETH_PHY_NONE if unrecognised. */
enum eth_status eth_phy_identify(struct eth_phy *e, enum eth_phy_id *id);
/* Resets the PHY and applies `mode`; stores the identified PHY. */
enum eth_status eth_phy_configure(struct eth_phy *e, enum eth_mode mode);
/* Powers/unpowers the PHY via MII control bit 11. */
enum eth_status eth_phy_power_down(struct eth_phy *e, bool power_down);

/* MAC bring-up: clocks, MAC reset, PHY configure, address, datapath reset, rings, enable. The caller has already pulsed the
 * PHY reset pin and seen ENET_REF_CLK running; the pin is not pulsed again (deviation: v2.95 pulses it a second time and
 * resets the MAC without looking at the clock). */
enum eth_status eth_start(struct eth_phy *e);

/* One poll of the link state machine, called every second. OpenRRC: it also resets both datapaths after an error the EMAC
 * does not leave by itself: a fatal receive overrun or transmit underrun (IntStatus; the manual requires the reset), or a
 * full TX ring that has taken no frame for ETH_TX_STUCK_POLLS polls. Frames still in the rings are lost. A receiver that is
 * dead without an overrun looks like a quiet network and is not detected. */
enum eth_status eth_link_poll(struct eth_phy *e);

/* Queues one contiguous Ethernet frame (no lwIP pad). A full ring is not an error:
 * the frame is dropped, counters.tx_dropped increments and *queued is false. */
enum eth_status eth_tx_frame(struct eth_phy *e, const uint8_t *frame, size_t length, bool *queued);

struct eth_tx_slot {
    uint32_t buffer;
    uint32_t next;
    size_t length;
    size_t written;
};

/* Streaming TX into an EMAC descriptor buffer without an intermediate frame copy. */
enum eth_status eth_tx_begin(struct eth_phy *e, size_t length, struct eth_tx_slot *slot, bool *ready);
enum eth_status eth_tx_write(struct eth_phy *e, struct eth_tx_slot *slot, const uint8_t *data, size_t len);
enum eth_status eth_tx_commit(struct eth_phy *e, const struct eth_tx_slot *slot);

enum eth_rx_outcome {
    ETH_RX_EMPTY,      /* nothing pending */
    ETH_RX_FRAME,      /* frame copied to the caller */
    ETH_RX_DROPPED,    /* descriptor consumed, rejected by the status rules */
    ETH_RX_NO_BUFFER   /* descriptor consumed, caller buffer too small */
};

enum eth_ethertype_class { ETH_ETHERTYPE_OTHER, ETH_ETHERTYPE_IPV4, ETH_ETHERTYPE_ARP };

struct eth_rx_frame {
    enum eth_rx_outcome outcome;
    size_t length;                       /* bytes copied, CRC excluded */
    enum eth_ethertype_class ethertype;  /* meaningful for ETH_RX_FRAME */
};

struct eth_rx_slot {
    uint32_t buffer;
    uint32_t next;
    size_t length;
};

/* Consumes at most one descriptor per call. */
enum eth_status eth_rx_poll(struct eth_phy *e, uint8_t *out, size_t capacity,
                            struct eth_rx_frame *frame);

/* Streaming RX from an EMAC descriptor buffer: on ETH_RX_FRAME, RX_CONSUME_INDEX stays until eth_rx_release().
 * On ETH_RX_DROPPED, the descriptor is consumed immediately. */
enum eth_status eth_rx_peek(struct eth_phy *e, struct eth_rx_slot *slot, struct eth_rx_frame *frame);
enum eth_status eth_rx_read(struct eth_phy *e, const struct eth_rx_slot *slot, size_t offset, uint8_t *dst, size_t len);
enum eth_status eth_rx_release(struct eth_phy *e, const struct eth_rx_slot *slot);

/* True while the 10 Mbit preference procedure is armed or running. The
 * network-ready test treats the wired link as not ready in this state. */
bool eth_prefer_pending(const struct eth_phy *e);

/* Snapshot of the EMAC, its ring indices and the PHY for the console, one line per call of `line` (with newline). Only for
 * a started interface. With ENET_REF_CLK stopped it reports that and reads no MAC register. Changes no state. */
void eth_diag_report(struct eth_phy *e, void (*line)(void *ctx, const char *text), void *ctx);

const char *eth_phy_name(enum eth_phy_id id);
const char *eth_speed_name(enum eth_speed speed);
const char *eth_mdix_name(bool mdix);

#endif
