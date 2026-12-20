/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linker script of the LPC2387 port. Addresses follow the memory map the unit's bootloader expects. */
ENTRY(reset_handler)

MEMORY
{
    /* Image link base 0x3000. 0x78f84 bytes (up to 0x7bf83) is the largest image the bootloader is known to accept. */
    FLASH (rx)  : ORIGIN = 0x00003000, LENGTH = 0x78f84
    RAM   (rwx) : ORIGIN = 0x40000000, LENGTH = 0x10000
    USBRAM (rw) : ORIGIN = 0x7fd00000, LENGTH = 0x4000
    ETHRAM (rw) : ORIGIN = 0x7fe00000, LENGTH = 0x4000
}

/* Mode stacks at the top of RAM, downwards: UND 4 B, ABT 256 B, FIQ 4 B, IRQ 1536 B, SVC 4 B, then the SYS (main) stack. */
__und_stack_top = ORIGIN(RAM) + LENGTH(RAM) - 4;      /* 0x4000fffc */
__abt_stack_top = __und_stack_top - 4;                /* 0x4000fff8 */
__fiq_stack_top = __abt_stack_top - 0x100;            /* 0x4000fef8 */
__irq_stack_top = __fiq_stack_top - 4;                /* 0x4000fef4 */
__svc_stack_top = __irq_stack_top - 0x600;            /* 0x4000f8f4 */
__sys_stack_top = __svc_stack_top - 4;                /* 0x4000f8f0 */
/* The heap (newlib _sbrk) grows up to this limit; the rest below __sys_stack_top is the main stack (8 KiB). */
__heap_limit = __sys_stack_top - 0x2000;
/* RAM the link must leave free between .bss and the main stack. Nothing calls malloc (formatting uses util/fmt); this is margin. */
__heap_min = 1024;

SECTIONS
{
    .text : {
        KEEP(*(.vectors))
        *(.text .text.*)
        . = ALIGN(4);
    } > FLASH

    .rodata : {
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH

    __data_load = LOADADDR(.data);

    .data : AT(ADDR(.rodata) + SIZEOF(.rodata)) {
        __data_start = .;
        *(.data .data.*)
        . = ALIGN(4);
        __data_end = .;
    } > RAM
    __rom_end = __data_load + SIZEOF(.data);    /* end of the image in flash, for the sys menu memory map */

    /* USB RAM (16 KiB, 0x7fd00000): the port uses no USB DMA, so it is general RAM
     * for CPU-only objects: the web server, the TCP slots and the lwIP pbuf pool.
     * Startup zeroes it like .bss. That it is accessible without the USB clock is an inference, not proven on a unit. */
    .usbram (NOLOAD) : {
        . = ALIGN(4);
        __usbram_start = .;
        *(.usbram .usbram.*)
        *(.bss.pbuf_pool_memory)
        . = ALIGN(4);
        __usbram_end = .;
    } > USBRAM
    ASSERT(__usbram_end <= ORIGIN(USBRAM) + LENGTH(USBRAM), "USB RAM budget exceeded")

    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > RAM

    __heap_start = __bss_end;
    ASSERT(__heap_start + __heap_min <= __heap_limit, "main RAM budget exceeded: less than __heap_min left for the heap")

    /* EMAC descriptors and buffers: the TX buffers end at 0x1800, the RX buffers at 0x3000, the descriptor and
     * status arrays start at 0x3f90. The words between (3984 bytes) are free and hold the web server's snapshot and DynDNS (port_tcp_services.c). */
    .ethram (NOLOAD) : {
        . = . + 0x3000;
        __ethram_free_start = .;
        *(.ethram_free)
        __ethram_free_end = .;
        . = ORIGIN(ETHRAM) + 0x4000;
    } > ETHRAM
    ASSERT(__ethram_free_end <= ORIGIN(ETHRAM) + 0x3f90, "ETHRAM free area overlaps the EMAC descriptors")

    /DISCARD/ : {
        *(.ARM.exidx* .ARM.extab* .eh_frame* .comment .note*)
    }
}
