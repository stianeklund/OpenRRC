/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_wifi.h"

#include <string.h>

#include "net/wifi_driver.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_gpio.h"
#include "port/lpc2387/port_spi0.h"
#include "port/lpc2387/port_vic.h"

/* SPI0, chip select P1.21 active low (select 4), reset line asserted low on P2.7 up to board revision 6 and on
 * P1.19 from 7, USB interrupt (VIC 22) masked during each frame. */
enum {
    CS_PORT = 1,
    CS_BIT = 21,
    RESET_PORT_OLD_BOARD = 2,
    RESET_BIT_OLD_BOARD = 7,
    RESET_PORT = 1,
    RESET_BIT = 19,
    REV_OLD_BOARD_MAX = 6,
    CHUNK = 16,
    /* A tick counter that stops moving would hang every timeout loop of the bring-up; after this many reads without a change the
     * clock is advanced by 1 ms per read instead. v2.95 has no such guard. */
    STALL_READS = 100000
};

struct port_wifi {
    struct port_board board;
    uint32_t (*now_ms)(void);
    void (*log)(const char *text);
    bool usb_masked;
    uint32_t last_tick;
    uint32_t same_reads;
    uint32_t skew_ms;
};

static void spi_transfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len)
{
    struct port_wifi *w = ctx;
    uint8_t buf[CHUNK];

    while (len > 0) {
        const size_t n = len < CHUNK ? len : CHUNK;
        if (tx != NULL) {
            memcpy(buf, tx, n);
            tx += n;
        } else {
            memset(buf, 0, n);
        }
        port_spi0_transfer(&w->board, PORT_SPI0_SELECT_NONE, buf, n);
        if (rx != NULL) {
            memcpy(rx, buf, n);
            rx += n;
        }
        len -= n;
    }
}

static void chip_select(void *ctx, bool asserted)
{
    (void)ctx;
    gpio_write(CS_PORT, CS_BIT, !asserted);
}

static void reset_line(void *ctx, bool asserted)
{
    const struct port_wifi *w = ctx;
    if (w->board.hw_rev <= REV_OLD_BOARD_MAX) {
        gpio_write(RESET_PORT_OLD_BOARD, RESET_BIT_OLD_BOARD, !asserted);
    } else {
        gpio_write(RESET_PORT, RESET_BIT, !asserted);
    }
}

static void bus_lock(void *ctx, bool locked)
{
    struct port_wifi *w = ctx;
    const uint32_t usb = 1u << PORT_IRQ_USB;

    if (locked) {
        w->usb_masked = (reg_read(R_VIC_IntEnable) & usb) != 0;
        if (w->usb_masked) {
            reg_write(R_VIC_IntEnClr, usb);
        }
    } else if (w->usb_masked) {
        w->usb_masked = false;
        reg_write(R_VIC_IntEnable, usb);
    }
}

static uint32_t now_ms(void *ctx)
{
    struct port_wifi *w = ctx;
    const uint32_t tick = w->now_ms();

    if (tick != w->last_tick) {
        w->last_tick = tick;
        w->same_reads = 0;
    } else if (++w->same_reads >= STALL_READS) {
        ++w->skew_ms;
    }
    return tick + w->skew_ms;
}

static void delay_ms(void *ctx, uint32_t ms)
{
    const uint32_t t0 = now_ms(ctx);
    while (now_ms(ctx) - t0 < ms) {
    }
}

static void yield(void *ctx) { (void)ctx; }

static void rx_frame(void *ctx, const uint8_t *frame, size_t len)
{
    (void)ctx;
    (void)frame;
    (void)len;
}

static void log_line(void *ctx, uint8_t tag, const char *text)
{
    const struct port_wifi *w = ctx;
    (void)tag;
    if (w->log != NULL) {
        w->log(text);
    }
}

bool port_wifi_start(uint8_t hw_rev, uint32_t (*now)(void), void (*log)(const char *text))
{
    struct port_wifi w;
    struct wifi_driver drv;   /* about 1.6 KB on the stack */

    memset(&w, 0, sizeof w);
    w.board.hw_rev = hw_rev;
    w.now_ms = now;
    w.log = log;
    w.last_tick = now();
    const struct wifi_hal hal = {&w, spi_transfer, chip_select, reset_line, bus_lock, delay_ms, now_ms, yield, rx_frame, log_line};
    wifi_driver_setup(&drv, &hal, NULL, hw_rev <= REV_OLD_BOARD_MAX);
    return wifi_driver_start(&drv);
}
