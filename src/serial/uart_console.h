/* SPDX-License-Identifier: GPL-3.0-or-later */
/* UART0 debug console glue.
 * The ring and open logic is the shared COM engine in uart_com.h; this unit only holds what is specific
 * to the console role of UART0. */
#ifndef RRC_UART_CONSOLE_H
#define RRC_UART_CONSOLE_H

#include <stdbool.h>
#include <stdint.h>

#include "serial/uart_com.h"

enum {
    UART_CONSOLE_BAUD = 38400,   /* boot open: 38400, 8 data bits, 1 stop bit, no parity */
    UART_CONSOLE_DATA_BITS = 8,
    UART_CONSOLE_STOP_BITS = 1,
    UART_CONSOLE_PARITY = 0,
};

/* The receive/transmit interrupt body for UART0. `iir` is the raw IIR value. */
void uart_console_isr(struct uart_port *uart0, uint8_t iir);

/* Console writes wait for ring space (true) or drop on a full ring (false). */
void uart_console_set_blocking(struct uart_port *uart0, bool blocking);

/* The open call made early in boot, before the settings are applied. */
enum uart_open_result uart_console_open_boot(struct uart_port *uart0, struct uart_open_plan *plan);

#endif
