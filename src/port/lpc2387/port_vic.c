/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_vic.h"

#include <stdint.h>

#include "port/lpc2387/lpc23xx_regs.h"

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
    reg_write(R_VIC_IntEnClr, 1u << irq);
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
        reg_write(R_VIC_IntEnClr, 1u << irq);
    } else if (reg_read(R_VIC_VectAddr0 + 4u * irq) != 0) {   /* never enable a source nobody installed */
        reg_write(R_VIC_IntEnable, 1u << irq);
    }
}

void port_vic_end_of_interrupt(void)
{
    reg_write(R_VIC_Address, 0);
}
