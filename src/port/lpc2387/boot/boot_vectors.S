/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Vector table, identity words, CRP word and reset entry of the replacement bootloader.
 * Word 0x14 is left 0 here; tools/mkboot.py writes the ROM checksum into it. */

#ifndef BOOT_VERSION
#define BOOT_VERSION 0x00000200        /* 2.0: byte 1 major, byte 0 minor */
#endif

    .arm
    .section .vectors, "ax"
    .global _boot_vectors
_boot_vectors:
    b       boot_reset                  @ 0x00 reset
    b       __app_base + 0x04           @ 0x04 undefined instruction -> application slot
    b       __app_base + 0x08           @ 0x08 SWI -> application slot
    b       __app_base + 0x0c           @ 0x0c prefetch abort
    b       __app_base + 0x10           @ 0x10 data abort
    .word   0                           @ 0x14 ROM checksum, patched by mkboot.py
    ldr     pc, [pc, #-0x120]           @ 0x18 IRQ: loads VICAddress (0xffffff00)
    b       __app_base + 0x1c           @ 0x1c FIQ -> application slot
    .word   0xaabbccdd                  @ 0x20 marker read by the application
    .word   BOOT_VERSION                @ 0x24 version read by the application

    .section .crp, "a"
    .word   0xffffffff                  @ 0x1fc: no code-read protection

    .text
    .global boot_reset
boot_reset:
    msr     cpsr_c, #0xd3               @ SVC mode, IRQ and FIQ masked
    ldr     sp, =__boot_stack_top
    bl      boot_main                   @ returns only when no application is present
boot_halt:
    b       boot_halt

    @ Handoff: ARM state, SVC mode, interrupts masked. The application sets every mode stack itself and consumes no register.
    .global boot_start_app
boot_start_app:
    ldr     pc, =__app_base
    .ltorg
