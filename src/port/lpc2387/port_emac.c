/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_emac.h"

#include <stddef.h>

#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_eth_clock.h"
#include "port/lpc2387/port_gpio.h"

/* Pins: 100 Mbit indicator P0.27 (low = lit). */
enum { SPEED_LED_PIN = 27, EMAC_SRAM_BYTES = 0x4000, WORD_MASK = 3u };

static const uint32_t reg_addr[ETH_REG_COUNT] = {
    [ETH_REG_PCONP] = R_SCB_PCONP,
    [ETH_REG_PINSEL2] = R_PINCON_PINSEL2,
    [ETH_REG_MODULE_ID] = R_MAC_Module_ID,
    [ETH_REG_MAC1] = R_MAC_MAC1,
    [ETH_REG_MAC2] = R_MAC_MAC2,
    [ETH_REG_IPGT] = R_MAC_IPGT,
    [ETH_REG_IPGR] = R_MAC_IPGR,
    [ETH_REG_CLRT] = R_MAC_CLRT,
    [ETH_REG_MAXF] = R_MAC_MAXF,
    [ETH_REG_SUPP] = R_MAC_SUPP,
    [ETH_REG_MCFG] = R_MAC_MCFG,
    [ETH_REG_MCMD] = R_MAC_MCMD,
    [ETH_REG_MADR] = R_MAC_MADR,
    [ETH_REG_MWTD] = R_MAC_MWTD,
    [ETH_REG_MRDD] = R_MAC_MRDD,
    [ETH_REG_MIND] = R_MAC_MIND,
    [ETH_REG_SA0] = R_MAC_SA0,
    [ETH_REG_SA1] = R_MAC_SA1,
    [ETH_REG_SA2] = R_MAC_SA2,
    [ETH_REG_COMMAND] = R_MAC_Command,
    [ETH_REG_TX_DESCRIPTOR] = R_MAC_TxDescriptor,
    [ETH_REG_TX_STATUS] = R_MAC_TxStatus,
    [ETH_REG_TX_DESCRIPTOR_NUMBER] = R_MAC_TxDescriptorNumber,
    [ETH_REG_TX_PRODUCE_INDEX] = R_MAC_TxProduceIndex,
    [ETH_REG_TX_CONSUME_INDEX] = R_MAC_TxConsumeIndex,
    [ETH_REG_RX_DESCRIPTOR] = R_MAC_RxDescriptor,
    [ETH_REG_RX_STATUS] = R_MAC_RxStatus,
    [ETH_REG_RX_DESCRIPTOR_NUMBER] = R_MAC_RxDescriptorNumber,
    [ETH_REG_RX_PRODUCE_INDEX] = R_MAC_RxProduceIndex,
    [ETH_REG_RX_CONSUME_INDEX] = R_MAC_RxConsumeIndex,
    [ETH_REG_RX_FILTER_CTRL] = R_MAC_RxFilterCtrl,
    [ETH_REG_INT_CLEAR] = R_MAC_IntClear,
    [ETH_REG_STATUS] = R_MAC_Status,
    [ETH_REG_INT_STATUS] = R_MAC_IntStatus,
    [ETH_REG_RSV] = R_MAC_RSV,
};

static bool in_sram(uint32_t addr, size_t len)
{
    return addr >= ETH_RAM_BASE && len <= EMAC_SRAM_BYTES && addr - ETH_RAM_BASE <= EMAC_SRAM_BYTES - len;
}

static uint32_t emac_reg_read(void *ctx, enum eth_reg reg)
{
    (void)ctx;
    return (unsigned)reg < ETH_REG_COUNT ? reg_read(reg_addr[reg]) : 0u;
}

static void emac_reg_write(void *ctx, enum eth_reg reg, uint32_t value)
{
    (void)ctx;
    if ((unsigned)reg < ETH_REG_COUNT) {
        reg_write(reg_addr[reg], value);
    }
}

static uint32_t emac_mem_read32(void *ctx, uint32_t addr)
{
    (void)ctx;
    return in_sram(addr, 4) && (addr & WORD_MASK) == 0 ? reg_read(addr) : 0u;
}

static void emac_mem_write32(void *ctx, uint32_t addr, uint32_t value)
{
    (void)ctx;
    if (in_sram(addr, 4) && (addr & WORD_MASK) == 0) {
        reg_write(addr, value);
    }
}

static void emac_mem_read(void *ctx, uint32_t addr, uint8_t *dst, size_t len)
{
    (void)ctx;
    if (!in_sram(addr, len)) {
        return;
    }
    for (size_t i = 0; i < len; ++i) {
        dst[i] = reg_read8(addr + (uint32_t)i);
    }
}

static void emac_mem_write(void *ctx, uint32_t addr, const uint8_t *src, size_t len)
{
    (void)ctx;
    if (!in_sram(addr, len)) {
        return;
    }
    for (size_t i = 0; i < len; ++i) {
        reg_write8(addr + (uint32_t)i, src[i]);
    }
}

static bool emac_ref_clock_running(void *ctx)
{
    (void)ctx;
    return port_eth_ref_clock_toggles();
}

static void emac_speed_led(void *ctx, bool on)
{
    (void)ctx;
    gpio_write(0, SPEED_LED_PIN, !on);
}

/* The delays are empty counting loops; their duration per iteration was not measured. */
static void emac_delay_loops(void *ctx, uint32_t loops)
{
    (void)ctx;
    for (volatile uint32_t i = 0; i < loops; ++i) {
    }
}

void port_emac_fill(struct eth_hal *hal)
{
    hal->reg_read = emac_reg_read;
    hal->reg_write = emac_reg_write;
    hal->mem_read32 = emac_mem_read32;
    hal->mem_write32 = emac_mem_write32;
    hal->mem_read = emac_mem_read;
    hal->mem_write = emac_mem_write;
    hal->ref_clock_running = emac_ref_clock_running;
    hal->speed_led = emac_speed_led;
    hal->delay_loops = emac_delay_loops;
}
