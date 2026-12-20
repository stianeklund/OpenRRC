/* SPDX-License-Identifier: GPL-3.0-or-later */
/* UART0/2/3 register access (struct uart_hal) and line programming (platform_serial_hal.program). */
#ifndef RRC_PORT_UART_H
#define RRC_PORT_UART_H

#include "hal/platform_hal.h"
#include "serial/uart_com.h"

struct port_uart {
    uint32_t base;
    int usb_cdc_port;   /* enum usb_cdc_port_id of the USB mapping, -1 when the UART has none */
};

void port_uart_fill(struct uart_hal hal[UART_ID_COUNT], struct port_uart ctx[UART_ID_COUNT]);

/* program(), com0_txd_function and the COM3 ring protection; the other members stay NULL. */
void port_serial_fill(struct platform_serial_hal *hal);

#endif
