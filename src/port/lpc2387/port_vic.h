/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Vectored interrupt controller: initialisation and handler installation. */
#ifndef RRC_PORT_VIC_H
#define RRC_PORT_VIC_H

#include <stdbool.h>
#include <stdint.h>

/* Every handler installed in the VIC is entered through the hardware vector (VICAddress read by the IRQ vector slot),
 * so it must save the registers it uses, return with "subs pc, lr, #4" and write VICAddress itself. The attribute does the first two;
 * a host test that compiles a handler defines the macro empty. */
#ifndef PORT_IRQ_HANDLER
#define PORT_IRQ_HANDLER __attribute__((interrupt("IRQ")))
#endif

enum { PORT_VIC_SOURCES = 32, PORT_VIC_PRIORITY_DEFAULT = 15 };

/* IRQ source numbers (the VIC channel assignments of UM10211). */
enum port_irq {
    PORT_IRQ_WDT = 0,
    PORT_IRQ_TIMER0 = 4,
    PORT_IRQ_UART0 = 6,
    PORT_IRQ_UART1 = 7,
    PORT_IRQ_EINT0 = 14,
    PORT_IRQ_EINT1 = 15,
    PORT_IRQ_EINT2 = 16,
    PORT_IRQ_EINT3 = 17,
    PORT_IRQ_USB = 22,
    PORT_IRQ_TIMER2 = 26,
    PORT_IRQ_UART2 = 28,
    PORT_IRQ_UART3 = 29,
    PORT_IRQ_I2S = 31
};

/* All sources disabled, every vector address 0, every priority 15. The LPC23xx VIC has no default vector register (the LPC21xx
 * VICDefVectAddr does not exist here), so an IRQ with no active source jumps to 0. */
void port_vic_init(void);

/* Disable the source, set its vector address and priority, enable it. False (nothing written) for irq >= 32. */
bool port_vic_install(unsigned irq, void (*isr)(void), unsigned priority);

/* Disabling goes through port_vic_disable. Enabling is ignored while no handler was installed for the source. */
void port_vic_enable(unsigned irq, bool enable);

/* Disable the sources set in `sources` (bit n = source n) and return the ones that were enabled. No VIC write if none were
 * enabled. Safe to call with CPU IRQs enabled or from an IRQ handler. */
uint32_t port_vic_disable(uint32_t sources);

/* Write VICAddress = 0: the last action of every interrupt handler. */
void port_vic_end_of_interrupt(void);

#endif
