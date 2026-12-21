/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Debug console on UART0: input from the UART0 receive ring, output into its transmit ring. */
#ifndef RRC_PORT_CONSOLE_H
#define RRC_PORT_CONSOLE_H

#include "app/app_main.h"
#include "hal/platform_hal.h"

/* Creates the console instance for `app` and binds it to the audio platform's codec registers.
 * Sets system.console_attach and system.log; the console service runs through port_console_poll(). */
void port_console_fill(struct platform_system_hal *hal, struct app *app);

/* APP_SERVICE_CONSOLE: one key every 10 ms. */
void port_console_poll(void);

/* APP_SERVICE_SIP_AUDIO_NOTICE: the SIP notice as a tone. */
void port_console_sip_audio_notice(void);

/* Text for the serial console even while a Telnet session owns the console: Telnet's own diagnostics go here, so they never
 * loop back into the session they describe. */
void port_console_print_serial(const char *text);

/* Bytes port_console_print_serial takes now without waiting (SIZE_MAX while UART0 does not carry the console: the text is
 * dropped there anyway). A producer that prints often checks it and keeps or drops its text instead of waiting. */
size_t port_console_serial_room(void);

/* Moves the console's key input and text output to another channel (the Telnet session, the USB HID terminal); all NULL
 * restores the UART. `room` (may be NULL: no limit) tells how many bytes `write` takes without waiting: trace lines that
 * do not fit are dropped, as on the UART. */
void port_console_redirect(int (*read_key)(void *ctx), void (*write)(void *ctx, const uint8_t *data, size_t len),
                           size_t (*room)(void *ctx), void *ctx);

/* Port text to the console UART (LF as CR LF), waiting for room (rare lines: the USB power-down notice); dropped while the
 * console is detached. The system log sink (platform_hal log) is budgeted instead, see console_actions_log_line. */
void port_console_log(const char *text);

#endif
