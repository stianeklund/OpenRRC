/* SPDX-License-Identifier: GPL-3.0-or-later */
/* platform_system_hal on the LPC2387: clocks, watchdog, reset, RTC, TIMER2 tick, boot straps. */
#ifndef RRC_PORT_SYSTEM_H
#define RRC_PORT_SYSTEM_H

#include "hal/platform_hal.h"
#include "port/lpc2387/port_board.h"

/* Fills every member this port implements; the rest stay NULL. */
void port_system_fill(struct platform_system_hal *hal, struct port_board *board);

/* Arm the watchdog on the internal RC oscillator; `timeout_ms` is the reset delay. */
void port_watchdog_start(uint32_t timeout_ms);
void port_watchdog_feed(void);

/* True while the CPU runs an interrupt handler (CPSR mode IRQ or FIQ). Code that would wait for the main loop or for another
 * interrupt checks it: in a handler nothing else runs (no IRQ nesting), so such a wait never ends. */
bool port_in_interrupt(void);

/* Mask IRQ and FIQ in the CPU (CPSR I and F) and return the previous CPSR. The restore writes that value back, so a caller that
 * runs in IRQ mode stays masked. For short register sequences that no interrupt may enter. */
uint32_t port_cpu_irq_fiq_mask(void);
void port_cpu_irq_fiq_restore(uint32_t cpsr);

/* Live values for the system report and the Info page: RSID (boot clears it, so it reads 0 until a new reset cause is
 * latched), WDMOD, and the battery-RAM word that holds the reason of the last software reset. */
struct port_reset_registers {
    uint32_t rsid;
    uint32_t wdmod;
    uint32_t last_reset_reason;
};
void port_system_reset_registers(struct port_reset_registers *out);

#endif
