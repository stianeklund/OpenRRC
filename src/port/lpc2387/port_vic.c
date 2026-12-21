/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_vic.h"

#include <stdint.h>

#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_system.h"

/* Init runs before any source is installed, so this clear can race no interrupt. */
void port_vic_init(void)
{
    reg_write(R_VIC_IntEnClr, 0xffffffffu);
    reg_write(R_VIC_Address, 0);
    reg_write(R_VIC_IntSelect, 0);
    for (unsigned n = 0; n < PORT_VIC_SOURCES; ++n) {
        reg_write(R_VIC_VectAddr0 + 4u * n, 0);
        reg_write(R_VIC_VectPriority0 + 4u * n, PORT_VIC_PRIORITY_DEFAULT);
    }
}

bool port_vic_install(unsigned irq, void (*isr)(void), unsigned priority)
{
    if (irq >= PORT_VIC_SOURCES) {
        return false;
    }
    (void)port_vic_disable(1u << irq);   /* a re-open (UART0, TIMER0) can find the source still enabled */
    reg_write(R_VIC_VectAddr0 + 4u * irq, (uint32_t)(uintptr_t)isr);
    reg_write(R_VIC_VectPriority0 + 4u * irq, priority);
    reg_write(R_VIC_IntEnable, 1u << irq);
    return true;
}

void port_vic_enable(unsigned irq, bool enable)
{
    if (irq >= PORT_VIC_SOURCES) {
        return;
    }
    if (!enable) {
        (void)port_vic_disable(1u << irq);
    } else if (reg_read(R_VIC_VectAddr0 + 4u * irq) != 0) {   /* never enable a source nobody installed */
        reg_write(R_VIC_IntEnable, 1u << irq);
    }
}

/* A source can raise nIRQ just before its VICIntEnClr write, and the write takes effect on nIRQ only after the AHB write
 * completes. With the CPU's IRQ enabled the core can then take that IRQ after the source is already off: the IRQ vector reads
 * VICAddress with no active source, gets 0 (this VIC has no default vector) and jumps to address 0. So the CPU's IRQ is masked
 * around the write, and a VIC read after the write keeps it masked until the write has completed. FIQ is masked as well by the
 * shared helper; nothing uses it (VICIntSelect stays 0). The caller's CPSR comes back unchanged: callers in IRQ mode (the USB
 * interrupt) stay masked. Enabling needs none of this: a source that comes on simply raises its IRQ with a valid vector. */
uint32_t port_vic_disable(uint32_t sources)
{
    const uint32_t cpsr = port_cpu_irq_fiq_mask();
    const uint32_t was = reg_read(R_VIC_IntEnable) & sources;
    if (was != 0) {
        reg_write(R_VIC_IntEnClr, was);
        (void)reg_read(R_VIC_IntEnable);
    }
    port_cpu_irq_fiq_restore(cpsr);
    return was;
}

void port_vic_end_of_interrupt(void)
{
    reg_write(R_VIC_Address, 0);
}
