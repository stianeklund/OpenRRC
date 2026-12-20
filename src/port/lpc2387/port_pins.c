/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_pins.h"

#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_gpio.h"

/* Register values of pin stage 0. */
static const uint32_t PINSEL0_STAGE0 = 0xc0555550u;
static const uint32_t PINSEL3_STAGE0 = 0xc0003005u;
static const uint32_t PINMODE2_STAGE0 = 0xa02a0000u;
static const uint32_t PINSEL0_STAGE1_NEW_BOARD = 0xc055555au;   /* revision > 3: P0.0/P0.1 become TXD3/RXD3 (COM2) */

enum {
    SCS_FAST_GPIO = 0x1,
    PINSEL1_STAGE0 = 0x1425403c,
    PINSEL2_STAGE0 = 0x50150105,
    PINSEL4_STAGE0 = 0x05540000,
    FIO0DIR_STAGE0 = 0x18690400,
    FIO1DIR_STAGE0 = 0x06f80000,
    FIO2DIR_STAGE0 = 0x00000180,
    FIO3DIR_STAGE0 = 0x04000000,
    FIO4DIR_STAGE0 = 0x20000000,
    FIO1DIR_STAGE1 = 0x07f80000,
    FIO0DIR_STAGE1_OLD_BOARD = 0x18790403,   /* revision <= 3 */
    PINMODE3_STAGE1_REV6 = 0x00800000,       /* revision > 5 */
    REV_UART3_MIN = 4,
    REV_PINMODE3_MIN = 6
};

static void stage0(void)
{
    reg_or(R_SCB_SCS, SCS_FAST_GPIO);
    reg_write(R_PINCON_PINSEL0, PINSEL0_STAGE0);
    reg_write(R_PINCON_PINSEL1, PINSEL1_STAGE0);
    reg_write(R_PINCON_PINSEL2, PINSEL2_STAGE0);
    reg_write(R_PINCON_PINSEL3, PINSEL3_STAGE0);
    reg_write(R_PINCON_PINSEL4, PINSEL4_STAGE0);
    reg_write(R_PINCON_PINSEL7, 0);
    reg_write(R_PINCON_PINSEL10, 0);
    reg_write(R_PINCON_PINMODE0, 0);
    reg_write(R_PINCON_PINMODE1, 0);
    reg_write(R_PINCON_PINMODE2, PINMODE2_STAGE0);
    for (uint32_t addr = R_PINCON_PINMODE3; addr <= R_PINCON_PINMODE9; addr += 4u) {
        reg_write(addr, 0);
    }
    gpio_set(2, 8);   /* FIO2SET1 = 1 */
    reg_write(gpio_reg(0, R_FIO0DIR), FIO0DIR_STAGE0);
    reg_write(gpio_reg(1, R_FIO0DIR), FIO1DIR_STAGE0);
    reg_write(gpio_reg(2, R_FIO0DIR), FIO2DIR_STAGE0);
    reg_write(gpio_reg(3, R_FIO0DIR), FIO3DIR_STAGE0);
    reg_write(gpio_reg(4, R_FIO0DIR), FIO4DIR_STAGE0);
}

static void stage1(uint8_t hw_rev)
{
    reg_write(gpio_reg(1, R_FIO0DIR), FIO1DIR_STAGE1);
    if (hw_rev < REV_UART3_MIN) {
        if (hw_rev <= 1) {
            gpio_set(1, 21);
        } else {
            gpio_set(0, 20);
        }
        gpio_set(1, 26);
        gpio_set(0, 1);   /* SPI0 chip select 2 (flash) idles high: P0.1 on revision < 4 */
        gpio_set(0, 0);   /* select 1: P0.0 */
    } else {
        gpio_set(1, 20);  /* select 2: P1.20 */
        gpio_set(1, 26);  /* select 1: P1.26 */
    }
    gpio_set(1, 21);      /* select 4 */
    gpio_set(0, 22);
    gpio_set(2, 8);
    if (hw_rev < REV_UART3_MIN) {
        reg_write(gpio_reg(0, R_FIO0DIR), FIO0DIR_STAGE1_OLD_BOARD);
    } else {
        reg_write(R_PINCON_PINSEL0, PINSEL0_STAGE1_NEW_BOARD);
        if (hw_rev >= REV_PINMODE3_MIN) {
            reg_write(R_PINCON_PINMODE3, PINMODE3_STAGE1_REV6);
        }
    }
}

void port_pins_init(struct port_board *board, enum platform_pin_stage stage, uint8_t hw_rev)
{
    if (stage == PLATFORM_PINS_RESET_DEFAULTS) {
        stage0();
        return;
    }
    board->hw_rev = hw_rev;
    stage1(hw_rev);
}

void port_pins_board_output_init(const struct port_board *board)
{
    if (board->hw_rev > 1) {
        gpio_set(4, 29);
    } else {
        gpio_set(0, 28);
    }
}
