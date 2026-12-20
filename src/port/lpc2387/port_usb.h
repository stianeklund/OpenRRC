/* SPDX-License-Identifier: GPL-3.0-or-later */
/* USB device controller of the LPC2387: SIE command layer, endpoint FIFOs, interrupt glue, and the
 * usb_device + usb_cdc instances: the glue the board HAL has to provide. */
#ifndef RRC_PORT_USB_H
#define RRC_PORT_USB_H

#include <stdbool.h>

#include "usb/usb_cdc.h"

/* Binds the CDC ports to the application's UARTs and COM3 FIFO and prepares the class layer. No hardware access. */
struct app;
void port_usb_setup(struct app *app);

/* USB clock, interrupt, boot endpoints, address 0, connect. False when the clock or the vector failed. */
bool port_usb_start(void);

/* Disconnect from the bus and power the controller down. */
void port_usb_shutdown(void);

/* PTT and CW state reported by the USB serial ports; the radio side reads it through usb_ptt_get / usb_cw_get. */
struct usb_ptt;
struct usb_ptt *port_usb_ptt(void);
/* PTT getters of the radio side, backed by the USB serial-line state above. */
struct platform_radio_hal;
void port_usb_radio_fill(struct platform_radio_hal *hal);

/* Serial layer asks for the transmit ring to be sent. */
void port_usb_kick(enum usb_cdc_port_id port);

/* Mask the USB interrupt around data it shares with the main loop (COM3 FIFO, CDC rings). Nests; the outermost unlock restores
 * the state the outermost lock found. */
void port_usb_irq_lock(void);
void port_usb_irq_unlock(void);

/* HID command channel (port_hid.c). `out_report` runs in the USB interrupt with each complete 64-byte OUT report, `in_complete` when the host has
 * collected an IN report. After an attached report the OUT endpoint keeps answering NAK until port_usb_hid_release() (it is re-armed only
 * after the processor ran). Without port_usb_attach_hid the endpoint is re-armed at once. */
void port_usb_attach_hid(void *ctx, void (*out_report)(void *ctx, const uint8_t report[USB_HID_REPORT_LEN]), void (*in_complete)(void *ctx));

/* One 64-byte report on interrupt IN 0x81 (main loop context; masks the USB interrupt around the FIFO write). False when the write failed. */
bool port_usb_hid_send(const uint8_t report[USB_HID_REPORT_LEN]);

/* Re-arms the HID OUT endpoint after the pending report was consumed (main loop context). */
void port_usb_hid_release(void);

/* 1 ms and 100 ms scheduler hooks. */
void port_usb_tick_1ms(void);
bool port_usb_tick_100ms(void);

#endif
