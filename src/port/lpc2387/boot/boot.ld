/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linker script of the replacement bootloader: internal flash 0x0000-0x2fff. */
ENTRY(boot_reset)

MEMORY
{
    BOOTFLASH (rx) : ORIGIN = 0x00000000, LENGTH = 0x3000
    RAM (rwx)      : ORIGIN = 0x40000000, LENGTH = 0x10000
}

__app_base = 0x3000;
/* Top 32 bytes of local RAM are used by the IAP ROM; the stack grows down from below them. */
__boot_stack_top = ORIGIN(RAM) + LENGTH(RAM) - 32;

SECTIONS
{
    .vectors 0x0 : { KEEP(*(.vectors)) } > BOOTFLASH
    .crp 0x1fc : { KEEP(*(.crp)) } > BOOTFLASH
    .text 0x200 : {
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > BOOTFLASH
    .data : { *(.data .data.*) } > RAM
    .bss : { *(.bss .bss.* COMMON) } > RAM
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.ARM.attributes) }
}

ASSERT(SIZEOF(.vectors) == 0x28, "vector table plus marker and version must be 0x28 bytes")
ASSERT(SIZEOF(.crp) == 4, "CRP word missing")
ASSERT(SIZEOF(.data) == 0 && SIZEOF(.bss) == 0, "the bootloader has no crt0: it must not use initialised or zeroed RAM")
