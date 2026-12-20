/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Vector table, application header and crt0 of the LPC2387 port.
 * Bootloader contract layout: vectors 0x3000..0x301f, application header words 0x3020..0x3037,
 * and handler literals 0x3038..0x304b.
 *
 * IRQ dispatch is the hardware one and nothing else: the slot at 0x3018 holds `ldr pc,[pc,#-0x120]` (the usual LPC2xxx IRQ vector), which reads the VIC
 * through VICAddress (0xffffff00) only when it executes at address 0x18. The application itself never reads VICAddress, never sets a
 * software vector and never writes MEMMAP except around IAP calls; every ISR (port_vic_install, all of them PORT_IRQ_HANDLER) is entered
 * through the VIC and ends with VICAddress = 0. Getting the vectors to address 0 is the bootloader's side of
 * the contract; the application keeps the fixed layout.
 */

#ifndef PORT_APP_BUILD
#define PORT_APP_BUILD 0x0000025f      /* 0x3030: compatibility build number for bootloader/uploader header checks */
#endif

    .arm
    .section .vectors, "ax"
    .global _vectors
_vectors:
    b       reset_handler               @ 0x3000
    ldr     pc, [pc, #0x2c]             @ 0x3004 -> literal 0x3038: undefined instruction
    ldr     pc, [pc, #0x2c]             @ 0x3008 -> literal 0x303c: software interrupt
    ldr     pc, [pc, #0x2c]             @ 0x300c -> literal 0x3040: prefetch abort
    ldr     pc, [pc, #0x2c]             @ 0x3010 -> literal 0x3044: data abort
    mov     r0, r0                      @ 0x3014 reserved (no ROM checksum in the application vectors)
    ldr     pc, [pc, #-0x120]           @ 0x3018 IRQ -> VICAddress
    ldr     pc, [pc, #0x24]             @ 0x301c -> literal 0x3048: FIQ

app_header:
    .word   0x12345678                  @ 0x3020 fixed header word of the bootloader contract
    b       data_abort_handler          @ 0x3024 branch to the data abort handler (fixed header word of the bootloader contract)
    b       .                           @ 0x3028 branch to itself (slot kept for the bootloader contract)
    .word   0xfedcba98                  @ 0x302c checked by the application uploader on hardware revision > 6
    .word   PORT_APP_BUILD              @ 0x3030 build number
    .word   0x00000000                  @ 0x3034 low 16 bits: minimum bootloader version, compared by the uploader

    .word   undefined_handler           @ 0x3038
    .word   swi_handler                 @ 0x303c
    .word   prefetch_abort_handler      @ 0x3040
    .word   data_abort_handler          @ 0x3044
    .word   fiq_handler                 @ 0x3048

/* Each exception handler
 * records its kind and LR in battery RAM (OpenRRC reset trace, R_BATTERY_TRACE_*: LR is the faulting instruction + 4,
 * or + 8 for a data abort) and spins until the watchdog resets the chip. r0/r1 of the aborted code are not needed.
 * With MEMMAP = 1 the bootloader's vectors at 0x0 decide what reaches these handlers: Bootloader V1.14 forwards only data
 * abort (0x3024) and FIQ (0x3028). V1.5 keeps these exceptions in its own loops, so no data-abort trace is written.
 * The loops end in a watchdog reset only if the watchdog is armed. The remaining vector and header slots match the bootloader contract. */
undefined_handler:                      @ each slot target stays a single branch (bootloader contract)
    b       undefined_record
swi_handler:
    b       swi_record
prefetch_abort_handler:
    b       prefetch_record
data_abort_handler:
    b       data_record
undefined_record:
    mov     r0, #1
    b       abort_record
swi_record:
    mov     r0, #2
    b       abort_record
prefetch_record:
    mov     r0, #3
    b       abort_record
data_record:
    mov     r0, #4
abort_record:
    ldr     r1, =0xe0084018
    str     r0, [r1]
    str     lr, [r1, #4]
10: b       10b
fiq_handler:
    b       fiq_handler

    .text
    .global reset_handler
reset_handler:
    ldr     r0, =__und_stack_top
    msr     CPSR_c, #0xdb               @ UND, IRQ and FIQ masked
    mov     sp, r0
    ldr     r0, =__abt_stack_top
    msr     CPSR_c, #0xd7               @ ABT
    mov     sp, r0
    ldr     r0, =__fiq_stack_top
    msr     CPSR_c, #0xd1               @ FIQ
    mov     sp, r0
    ldr     r0, =__irq_stack_top
    msr     CPSR_c, #0xd2               @ IRQ
    mov     sp, r0
    ldr     r0, =__svc_stack_top
    msr     CPSR_c, #0xd3               @ SVC
    mov     sp, r0
    ldr     r0, =__sys_stack_top
    msr     CPSR_c, #0x1f               @ SYS, interrupts unmasked (VIC sources are all off until installed)
    mov     sp, r0

    mov     r1, #0
    mov     r11, r1
    mov     r7, r1

    ldr     r1, =__bss_start            @ zero .bss
    ldr     r3, =__bss_end
    subs    r3, r3, r1
    beq     2f
    mov     r2, #0
1:  strb    r2, [r1], #1
    subs    r3, r3, #1
    bgt     1b

2:  ldr     r1, =__usbram_start         @ zero the used part of USB RAM (word aligned by the linker script)
    ldr     r3, =__usbram_end
    mov     r2, #0
    cmp     r1, r3
8:  strlo   r2, [r1], #4
    cmplo   r1, r3
    blo     8b

    ldr     r1, =__data_start           @ copy .data from its load address in flash
    ldr     r2, =__data_load
    ldr     r3, =__data_end
    subs    r3, r3, r1
    beq     4f
3:  ldrb    r4, [r2], #1
    strb    r4, [r1], #1
    subs    r3, r3, #1
    bgt     3b

4:  ldr     r1, =__bss_end              @ paint the unused RAM with 0xaa, so the sys menu can report the stack high-water mark
    add     r1, r1, #1
    ldr     r3, =__sys_stack_top
    subs    r3, r3, r1
    beq     6f
    mov     r2, #0xaa
5:  strb    r2, [r1], #1
    subs    r3, r3, #1
    bgt     5b

6:  ldr     r1, =__svc_stack_top        @ paint the IRQ stack as well (no interrupt has run yet): the sys menu reports its high-water mark
    ldr     r3, =__irq_stack_top
    mov     r2, #0xaa
9:  strb    r2, [r1], #1
    cmp     r1, r3
    blo     9b

    mov     r0, #0
    mov     r1, #0
    bl      port_main
7:  b       7b

    .ltorg
