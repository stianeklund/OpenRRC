/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Fast GPIO helpers (FIOnDIR/PIN/SET/CLR, port n at +0x20 * n). */
#ifndef RRC_PORT_GPIO_H
#define RRC_PORT_GPIO_H

#include <stdbool.h>
#include <stdint.h>

#include "port/lpc2387/lpc23xx_regs.h"

enum { PORT_GPIO_PORTS = 5, PORT_GPIO_PORT_STRIDE = 0x20 };

static inline uint32_t gpio_reg(unsigned port, uint32_t port0_reg)
{
    return port0_reg + PORT_GPIO_PORT_STRIDE * port;
}

static inline void gpio_set(unsigned port, unsigned bit) { reg_write(gpio_reg(port, R_FIO0SET), 1u << bit); }
static inline void gpio_clear(unsigned port, unsigned bit) { reg_write(gpio_reg(port, R_FIO0CLR), 1u << bit); }
static inline bool gpio_read(unsigned port, unsigned bit) { return ((reg_read(gpio_reg(port, R_FIO0PIN)) >> bit) & 1u) != 0; }
static inline void gpio_write(unsigned port, unsigned bit, bool level)
{
    if (level) {
        gpio_set(port, bit);
    } else {
        gpio_clear(port, bit);
    }
}

#endif
