/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reset sequence of the replacement bootloader.
 * Phase 1: MEMMAP and the VIC. Phase 2: banner and "X" window on UART0, optional serial load into staging.
 * Phase 3: install a validated staged image on T1 ('Y' after XMODEM), T2 (battery RAM == 2), or T3 (invalid app).
 * Every register the loader touched is restored before the handoff, so the application starts from the same state as after phase 1.
 * Bootloader sectors 0-2 are never written. */
#include <stdint.h>

#include "boot_board.h"
#include "bootloader/app_install.h"
#include "bootloader/boot_app_check.h"
#include "bootloader/serial_loader.h"
#include "port/lpc2387/lpc23xx_regs.h"

enum {
    MEMMAP_USER_FLASH = 1,          /* user flash at 0..0x3f */
    BOOT_VERSION_ADDR = 0x24,       /* written by boot_vectors.S */
    BOOT_REASON_FIRMWARE_UPDATE = 2,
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
    bool app_valid = boot_app_check((const uint32_t *)(uintptr_t)BOOT_APP_BASE);

    struct boot_saved saved;
    boot_board_open(&saved);
    struct serial_loader_io io;
    boot_board_io(&io);
    struct spi_flash_hal flash_hal;
    struct spi_flash flash;
    boot_board_flash_hal(&flash_hal);
    spi_flash_construct(&flash, &flash_hal);
    uint32_t ram_words[APP_INSTALL_BLOCK_SIZE / 4];
    struct app_install_hal install_hal;
    boot_board_install_hal(&install_hal, ram_words);

    serial_loader_banner(&io, reg_read(BOOT_VERSION_ADDR), app_valid);

    const bool armed = reg_read(R_BATTERY_RAM) == BOOT_REASON_FIRMWARE_UPDATE;
    if ((armed || !app_valid) && loader_staging_present(&flash)) {
        serial_loader_install_start(&io, armed ? "armed update" : "recovery");
        const struct app_install_verdict iv = app_install_run(&install_hal, &flash);
        serial_loader_install_result(&io, &iv);
        app_valid = boot_app_check((const uint32_t *)(uintptr_t)BOOT_APP_BASE);
    }

    do {
        if (serial_loader_wait_for_key(&io, SERIAL_LOADER_WINDOW_MS)) {
            const struct serial_loader_result r = serial_loader_run(&io, &flash);
            if (r.verdict.result == LOADER_OK &&
                serial_loader_confirm_install(&io, SERIAL_LOADER_CONFIRM_MS)) {
                serial_loader_install_start(&io, "xmodem");
                const struct app_install_verdict iv = app_install_run(&install_hal, &flash);
                serial_loader_install_result(&io, &iv);
                app_valid = boot_app_check((const uint32_t *)(uintptr_t)BOOT_APP_BASE);
            }
        }
    } while (!app_valid);

    boot_board_close(&saved);
    boot_start_app();
}
