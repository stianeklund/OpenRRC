/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-test replacement for src/port/lpc2387/lpc23xx_regs.h: the real header (addresses and names) with the volatile accessors routed to a fake
 * chip that the test defines. Found first through the include path of the port tests only. */
#ifndef RRC_TEST_FAKE_LPC23XX_REGS_H
#define RRC_TEST_FAKE_LPC23XX_REGS_H

#include <stdint.h>

#define reg_read real_reg_read
#define reg_write real_reg_write
#define reg_or real_reg_or
#define reg_clear real_reg_clear
#define reg_read8 real_reg_read8
#define reg_write8 real_reg_write8
#include "../../../../src/port/lpc2387/lpc23xx_regs.h"
#undef reg_read
#undef reg_write
#undef reg_or
#undef reg_clear
#undef reg_read8
#undef reg_write8

uint32_t reg_read(uint32_t addr);
void reg_write(uint32_t addr, uint32_t value);
static inline void reg_or(uint32_t addr, uint32_t bits) { reg_write(addr, reg_read(addr) | bits); }
static inline void reg_clear(uint32_t addr, uint32_t bits) { reg_write(addr, reg_read(addr) & ~bits); }
static inline uint8_t reg_read8(uint32_t addr) { return (uint8_t)reg_read(addr); }
static inline void reg_write8(uint32_t addr, uint8_t value) { reg_write(addr, value); }

#endif
