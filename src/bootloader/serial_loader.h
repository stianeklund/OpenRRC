/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Console flow of the bootloader's serial loader: banner, "X" window, one XMODEM transfer
 * into staging, result line. Portable: all I/O goes through `struct serial_loader_io`, so the flow is host-tested; the board glue in
 * src/port/lpc2387/boot provides UART0, a millisecond clock and the SPI flash. */
#ifndef RRC_BOOTLOADER_SERIAL_LOADER_H
#define RRC_BOOTLOADER_SERIAL_LOADER_H

#include <stdbool.h>
#include <stdint.h>

#include "bootloader/app_install.h"
#include "bootloader/loader_staging.h"
#include "bootloader/xmodem_rx.h"
#include "io/spi_flash.h"

enum {
    SERIAL_LOADER_WINDOW_MS = 3000,
    SERIAL_LOADER_KEY = 'X',
    SERIAL_LOADER_CONFIRM_MS = 10000,
    SERIAL_LOADER_CONFIRM_KEY = 'Y',
};

struct serial_loader_io {
    void *ctx;
    void (*put)(void *ctx, uint8_t byte);   /* blocks until the byte is queued */
    int (*get)(void *ctx);                  /* next received byte, or -1 when none is waiting */
    uint32_t (*now_ms)(void *ctx);          /* free-running, may wrap */
};

struct serial_loader_result {
    struct loader_verdict verdict;
    enum xm_rx_status transfer;   /* XM_RX_RUNNING when the transfer never started (flash refused) */
};

/* `version` = word at internal flash 0x24 (byte 1 major, byte 0 minor). `app_valid` adds a line when no application is present. */
void serial_loader_banner(const struct serial_loader_io *io, uint32_t version, bool app_valid);

/* Prompt, then wait up to `window_ms` for SERIAL_LOADER_KEY; every other byte is ignored. */
bool serial_loader_wait_for_key(const struct serial_loader_io *io, uint32_t window_ms);

/* Erase staging, receive one file, validate, print the result line. Never writes internal flash. `flash` must be constructed. */
struct serial_loader_result serial_loader_run(const struct serial_loader_io *io, struct spi_flash *flash);

/* Prompt, then wait up to `window_ms` for SERIAL_LOADER_CONFIRM_KEY; every other byte is ignored. */
bool serial_loader_confirm_install(const struct serial_loader_io *io, uint32_t window_ms);

/* Announce the start and result of an internal-flash install. */
void serial_loader_install_start(const struct serial_loader_io *io, const char *reason);
void serial_loader_install_result(const struct serial_loader_io *io, const struct app_install_verdict *v);

#endif
