/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reset sequence of the replacement bootloader.
 * Phase 1: MEMMAP and the VIC. Phase 2: banner and "X" window on UART0, optional serial load into staging; every register the loader
 * touched is restored before the handoff, so the application starts from the same state as after phase 1. Internal flash is never written. */
#include <stdint.h>

#include "boot_board.h"
#include "bootloader/boot_app_check.h"
#include "bootloader/serial_loader.h"
#include "port/lpc2387/lpc23xx_regs.h"

enum {
    MEMMAP_USER_FLASH = 1,     /* user flash at 0..0x3f */
    BOOT_VERSION_ADDR = 0x24,  /* written by boot_vectors.S */
};

void boot_main(void);
void boot_start_app(void) __attribute__((noreturn));

static void vic_quiesce(void)
{
    reg_write(R_VIC_IntEnClr, 0xffffffffu);
    reg_write(R_VIC_IntSelect, 0);
    reg_write(R_VIC_Address, 0);
}

void boot_main(void)
{
    reg_write(R_SCB_MEMMAP, MEMMAP_USER_FLASH);
    vic_quiesce();
    const bool app_valid = boot_app_check((const uint32_t *)(uintptr_t)BOOT_APP_BASE);

    struct boot_saved saved;
    boot_board_open(&saved);
    struct serial_loader_io io;
    boot_board_io(&io);
    serial_loader_banner(&io, reg_read(BOOT_VERSION_ADDR), app_valid);
    do {
        if (serial_loader_wait_for_key(&io, SERIAL_LOADER_WINDOW_MS)) {
            struct spi_flash_hal hal;
            struct spi_flash flash;
            boot_board_flash_hal(&hal);
            spi_flash_construct(&flash, &hal);
            (void)serial_loader_run(&io, &flash);
        }
    } while (!app_valid);   /* without an application the loader is offered again (phase 3 adds installing) */

    boot_board_close(&saved);
    boot_start_app();
}
