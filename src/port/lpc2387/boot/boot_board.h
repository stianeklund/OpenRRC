/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Board glue of the bootloader's serial loader: UART0 at 38400 8N1 from the 4 MHz IRC,
 * TIMER3 as a millisecond counter, SPI0 with the flash chip select on P1.20 (legacy GPIO), and the save/restore of every register this
 * touches. Polling only: the bootloader runs with interrupts disabled. */
#ifndef RRC_PORT_LPC2387_BOOT_BOARD_H
#define RRC_PORT_LPC2387_BOOT_BOARD_H

#include <stdint.h>

#include "bootloader/app_install.h"
#include "bootloader/serial_loader.h"
#include "io/spi_flash.h"

/* Register values before boot_board_open, written back by boot_board_close. */
struct boot_saved {
    uint32_t pconp;
    uint32_t pclksel0;
    uint32_t pinsel0;
    uint32_t pinsel1;
    uint32_t iodir1;
    uint32_t u0lcr;
    uint32_t u0dll;
    uint32_t u0dlm;
    uint32_t u0ier;
    uint32_t u0fdr;
    uint32_t t3pr;
    uint32_t t3tcr;
    uint32_t s0spcr;
    uint32_t s0spccr;
};

/* Save, then power and configure UART0, TIMER3, SPI0 and the chip select. */
void boot_board_open(struct boot_saved *saved);

/* Wait until UART0 has sent everything, then restore every register boot_board_open changed (peripherals first, PCONP last). */
void boot_board_close(const struct boot_saved *saved);

void boot_board_io(struct serial_loader_io *io);
void boot_board_flash_hal(struct spi_flash_hal *hal);
void boot_board_install_hal(struct app_install_hal *hal, uint32_t ram_words[APP_INSTALL_BLOCK_SIZE / 4]);

#endif
