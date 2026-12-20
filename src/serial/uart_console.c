/* SPDX-License-Identifier: GPL-3.0-or-later */
/* UART0 debug console glue. */
#include "serial/uart_console.h"

void uart_console_isr(struct uart_port *uart0, uint8_t iir)
{
    uart_port_isr(uart0, iir);
}

void uart_console_set_blocking(struct uart_port *uart0, bool blocking)
{
    uart0->console_blocking = blocking;
}

enum uart_open_result uart_console_open_boot(struct uart_port *uart0, struct uart_open_plan *plan)
{
    return uart_port_open(uart0, UART_CONSOLE_BAUD, UART_CONSOLE_DATA_BITS, UART_CONSOLE_STOP_BITS,
                          UART_CONSOLE_PARITY, plan);
}
