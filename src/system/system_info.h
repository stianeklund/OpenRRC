/* SPDX-License-Identifier: GPL-3.0-or-later */
/* System information report, uptime text and the watchdog/reset helpers of the RRC-1258.
 *
 * The caller gathers the numbers (hardware revision, memory sizes, network state, reset source) into
 * `struct system_info_data`; this module only formats them. Reset and watchdog access goes through
 * `struct system_wdt_hal`; nothing here touches hardware or globals. */
#ifndef RRC_APP_SYSTEM_INFO_H
#define RRC_APP_SYSTEM_INFO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hal/system_info_data.h"

enum {
    SYSTEM_INFO_UPTIME_MAX = 48,
    SYSTEM_INFO_ROW_VALUE_MAX = 64,
    SYSTEM_INFO_ROW_MAX = 32,
    SYSTEM_INFO_BOOT_MAGIC_OK = 1,
    /* Memory the image can use, in bytes. */
    SYSTEM_INFO_FLASH_SIZE = 0x7bf84,   /* largest image the linker script accepts */
    SYSTEM_INFO_RAM_SIZE = 64 * 1024,
    SYSTEM_INFO_ETH_RAM_SIZE = 0xf90,   /* what the Ethernet buffers and descriptors leave */
    SYSTEM_INFO_USB_RAM_SIZE = 16 * 1024,
    SYSTEM_INFO_BATTERY_RAM_SIZE = 2 * 1024,
    SYSTEM_WDT_TICKS_PER_MS = 1000   /* WDTC = delay * 1000: the 1 MHz watchdog clock (assumed) */
};

struct system_info_row {
    const char *name;   /* static text */
    char value[SYSTEM_INFO_ROW_VALUE_MAX];
};

/* The Info page rows, in page order. SYSTEM_INFO_BLANK is the spacer row (empty name and value). */
enum system_info_field {
    SYSTEM_INFO_FIRMWARE, SYSTEM_INFO_PRODUCT, SYSTEM_INFO_PID, SYSTEM_INFO_VERSION, SYSTEM_INFO_HW, SYSTEM_INFO_SOFTWARE,
    SYSTEM_INFO_BOOTLOADER, SYSTEM_INFO_COMPILER, SYSTEM_INFO_BUILD, SYSTEM_INFO_OPENRRC, SYSTEM_INFO_FLASH, SYSTEM_INFO_RAM,
    SYSTEM_INFO_ETH_RAM, SYSTEM_INFO_USB_RAM, SYSTEM_INFO_BATTERY_RAM, SYSTEM_INFO_RESET_SOURCE, SYSTEM_INFO_LAST_WD_RESET,
    SYSTEM_INFO_UPTIME, SYSTEM_INFO_BLANK, SYSTEM_INFO_SERIAL, SYSTEM_INFO_MAC, SYSTEM_INFO_IP, SYSTEM_INFO_NETMASK,
    SYSTEM_INFO_GATEWAY, SYSTEM_INFO_DNS, SYSTEM_INFO_WIFI, SYSTEM_INFO_WEB_PORT,
    SYSTEM_INFO_FIELD_COUNT
};

/* For the web pages, the two largest units: "3 days, 5 hours", "1 hour, 7 minutes" (the console report has "3d 05:07:09").
 * Returns the length. */
size_t system_info_format_uptime(uint32_t seconds, char *out, size_t cap);

/* Bootloader version: returns the number of parts known (1 when the bootloader has no
 * marker, then 1.7 is reported; 2 when the version word is valid). */
unsigned system_info_bootloader_version(const struct system_info_data *d, uint8_t *major, uint8_t *minor);
/* "<= 1.7" without marker, otherwise "major.minor". */
size_t system_info_format_bootloader(const struct system_info_data *d, char *out, size_t cap);

/* The multi-line system report of console key `v` and the boot banner, in OpenRRC's own layout. Returns the length, 0 on
 * truncation. */
size_t system_info_console_report(const struct system_info_data *d, char *out, size_t cap);

/* Numbers of the sys menu key 0 memory map. The two "low" addresses
 * are the lowest stack bytes written since boot: the caller finds them by scanning the 0xaa paint upward. */
struct system_memory_map {
    uint32_t rom_end;         /* end of the image in flash; the printed range starts at 0 */
    uint32_t ram_start;       /* start of .data */
    uint32_t ram_end;         /* end of .data + .bss */
    uint32_t free_start;      /* bottom of the free area: ram_end, or the heap break when a heap sits above .bss */
    uint32_t sys_stack_low;
    uint32_t sys_stack_top;
    uint32_t irq_stack_low;
    uint32_t irq_stack_top;
    uint32_t heap_max_block;  /* largest lwIP mem_malloc block, probed in steps of 50 bytes */
};

/* Sys menu key 0, in OpenRRC's own layout: a region table (rom, ram data, both stacks), the stack headroom and the largest
 * heap block. Returns the length, 0 on truncation. */
size_t system_info_memory_map(const struct system_memory_map *m, char *out, size_t cap);

/* Measurement builds only (build.sh LWIP_MEMSTATS=1): the lwIP high-water marks since boot, printed after the sys menu key 0 map.
 * Not in v2.95; the normal images never print it. */
struct system_net_memory_use {
    uint32_t max;    /* highest value since boot */
    uint32_t size;   /* configured size */
    uint32_t used;   /* now */
    uint32_t err;    /* allocations that failed */
};
enum { SYSTEM_NET_MEMP_COUNT = 6 };
struct system_net_memory {
    struct system_net_memory_use heap;   /* bytes; max is the highest heap offset reached (lwIP 1.2 mem.max), what MEM_SIZE must cover */
    struct system_net_memory_use pool;   /* PBUF_POOL buffers */
    struct system_net_memory_use memp[SYSTEM_NET_MEMP_COUNT];   /* pbuf, raw, udp, tcp, listen, seg (lwIP memp_t order) */
    /* Open TCP connections lwIP aborted (pool full or retransmit timeout). A full tcp pool alone also counts memp errors when lwIP reuses
     * a TIME-WAIT pcb, which loses nothing; this number counts the connections that were really lost. */
    uint32_t tcp_aborts;
};

/* Heap, pool, the memp pools as max/size (two lines) with their errors summed, and the TCP aborts, each line under 64
 * columns. Returns the length, 0 on truncation. Defined in system_info_net.c, its own object, so an image that never calls it links none of it. */
size_t system_info_net_memory(const struct system_net_memory *m, char *out, size_t cap);

/* One Info page row, formatted on its own so a page can stream the rows with a single row on the stack. Returns false for
 * an absent row (SYSTEM_INFO_OPENRRC without a build ID, or an unknown field); `row` is then unchanged. */
bool system_info_row(const struct system_info_data *d, enum system_info_field field, struct system_info_row *row);

/* The rows of the Info page, in page order; a row with empty name and value is the blank
 * spacer. Returns the row count (never more than `max`). */
size_t system_info_rows(const struct system_info_data *d, struct system_info_row *rows, size_t max);

/* Hardware revision byte to the "Version" number v2.95 shows (revision - 1). */
unsigned system_info_version_number(uint8_t hw_revision);

/* ---- watchdog and software reset -------------------------------------------------------------- */

struct system_wdt_hal {
    void *ctx;
    /* Disables every VIC source, writes the 0xAA/0x55 feed sequence and re-enables them. */
    void (*feed)(void *ctx);
    /* Installs the WDT interrupt and programs PCLKSEL0 |= 3, WDCLKSEL = 0, WDTC, WDMOD = 3 (reset on
     * timeout), then feeds. Returns false when the IRQ could not be installed. */
    bool (*start)(void *ctx, uint32_t timeout_ticks);
    /* Clears the WDT interrupt flag (WDMOD bit 2) and the VIC address (the WDT interrupt handler). */
    void (*ack_interrupt)(void *ctx);
    /* Battery RAM word at 0xe0084000. */
    void (*battery_write)(void *ctx, uint32_t value);
    uint32_t (*battery_read)(void *ctx);
    /* Detaches USB, waits a short time and logs; called before the watchdog starts. */
    void (*usb_quiesce)(void *ctx);
};

/* The timeout is given in milliseconds. */
bool system_wdt_start(const struct system_wdt_hal *hal, uint32_t timeout_ms);
/* Remembers `reason`, quiesces USB, arms the watchdog; the caller then waits for the reset.
 * Returns false when the watchdog could not be armed (v2.95 would spin forever). */
bool system_reset_after(const struct system_wdt_hal *hal, uint32_t delay_ms, uint32_t reason);
uint32_t system_last_reset_reason(const struct system_wdt_hal *hal);

#endif
