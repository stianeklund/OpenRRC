/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_iap.h"

#include <stddef.h>

#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_vic.h"

/* ROM entry 0x7ffffff1 (Thumb): the only ARM-to-Thumb transfer in the image.
 * Interrupts: every VIC source is masked around each call (port_vic_disable, so no IRQ raised during the clear is taken
 * without a vector). Whether the ROM also needs MEMMAP or CPSR handling is not known for ordinary sector programming. */
enum { IAP_ROM_ENTRY = 0x7ffffff1u };

/* The same buffer serves as command and result. */
static void iap_call(void *ctx, uint32_t frame[IAP_FRAME_WORDS])
{
    (void)ctx;
    const uint32_t enabled = port_vic_disable(0xffffffffu);
    register uint32_t *command_reg __asm__("r0") = frame;
    register uint32_t *result_reg __asm__("r1") = frame;
    register uint32_t entry_reg __asm__("r4") = IAP_ROM_ENTRY;
    __asm__ volatile("mov lr, pc\n\tbx r4"
                     : "+r"(command_reg), "+r"(result_reg), "+r"(entry_reg)
                     :
                     : "r2", "r3", "r12", "lr", "memory", "cc");
    reg_write(R_VIC_IntEnable, enabled);
}

void port_iap_fill(struct iap_hal *hal) { hal->call = iap_call; }
