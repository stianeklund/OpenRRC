/* SPDX-License-Identifier: GPL-3.0-or-later */
/* USB HID command channel of the LPC2387 port (Setup Manager protocol): the `hid_cmd` processor wired to the unit's settings
 * store, staging flash, network state and console, fed by the USB driver (port_usb.c).
 *
 * Context rules: the USB interrupt only stores the report and counts IN completions; everything else (command execution, replies, timeouts)
 * runs in the main loop through port_hid_poll and port_hid_tick_100ms, so `struct hid_cmd` is never touched from two contexts. */
#ifndef RRC_PORT_HID_H
#define RRC_PORT_HID_H

#include "app/app_main.h"

/* Binds the processor to `app` and attaches it to the USB driver. Call after port_staging_init, port_store_fill and port_usb_setup. */
void port_hid_setup(struct app *app);

/* APP_SERVICE_USB_POLL: runs the pending command and the IN-completion replies; re-arms the OUT endpoint afterwards. */
void port_hid_poll(void);

/* APP_SERVICE_USB_100MS, every 100 ms: command and terminal timeouts. */
void port_hid_tick_100ms(void);

#endif
