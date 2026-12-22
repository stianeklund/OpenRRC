/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RRC_ETH_HAL_H
#define RRC_ETH_HAL_H
/* Hardware interface of the Ethernet MAC and PHY: the registers, EMAC SRAM and pins that net/ethernet_phy.h works
 * through. The platform HAL embeds this struct; the driver logic lives in net/ethernet_phy.h. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* EMAC and SoC registers the logic needs. The HAL maps each to a 32-bit register. */
enum eth_reg {
    ETH_REG_PCONP,
    ETH_REG_PINSEL2,
    ETH_REG_MODULE_ID,
    ETH_REG_MAC1,
    ETH_REG_MAC2,
    ETH_REG_IPGT,
    ETH_REG_IPGR,
    ETH_REG_CLRT,
    ETH_REG_MAXF,
    ETH_REG_SUPP,
    ETH_REG_MCFG,
    ETH_REG_MCMD,
    ETH_REG_MADR,
    ETH_REG_MWTD,
    ETH_REG_MRDD,
    ETH_REG_MIND,
    ETH_REG_SA0,
    ETH_REG_SA1,
    ETH_REG_SA2,
    ETH_REG_COMMAND,
    ETH_REG_TX_DESCRIPTOR,
    ETH_REG_TX_STATUS,
    ETH_REG_TX_DESCRIPTOR_NUMBER,
    ETH_REG_TX_PRODUCE_INDEX,
    ETH_REG_TX_CONSUME_INDEX,
    ETH_REG_RX_DESCRIPTOR,
    ETH_REG_RX_STATUS,
    ETH_REG_RX_DESCRIPTOR_NUMBER,
    ETH_REG_RX_PRODUCE_INDEX,
    ETH_REG_RX_CONSUME_INDEX,
    ETH_REG_RX_FILTER_CTRL,
    ETH_REG_INT_CLEAR,
    ETH_REG_INT_STATUS,
    ETH_REG_STATUS,         /* diagnostics only, as is the next one */
    ETH_REG_RSV,
    ETH_REG_COUNT
};

struct eth_hal {
    void *ctx;
    uint32_t (*reg_read)(void *ctx, enum eth_reg reg);
    void (*reg_write)(void *ctx, enum eth_reg reg, uint32_t value);
    /* Little-endian access to EMAC SRAM at the ETH_* absolute addresses of net/ethernet_phy.h. */
    uint32_t (*mem_read32)(void *ctx, uint32_t addr);
    void (*mem_write32)(void *ctx, uint32_t addr, uint32_t value);
    void (*mem_read)(void *ctx, uint32_t addr, uint8_t *dst, size_t len);
    void (*mem_write)(void *ctx, uint32_t addr, const uint8_t *src, size_t len);
    /* True when ENET_REF_CLK is seen to toggle. Drives no pin. */
    bool (*ref_clock_running)(void *ctx);
    /* 100 Mbit indicator (active-low pin): on == pin driven low. */
    void (*speed_led)(void *ctx, bool on);
    /* Busy-wait of roughly `loops` firmware loop iterations (a few CPU cycles each). */
    void (*delay_loops)(void *ctx, uint32_t loops);
};

#endif
