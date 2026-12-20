/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Firmware upload staging of the LPC2387 port: the serial flash window at 0x180000,
 * the validator inputs from the board, and the 1 s countdown that ends in the reset the bootloader acts on. Nothing here writes
 * internal flash: that is the bootloader's job. */
#ifndef RRC_PORT_STAGING_H
#define RRC_PORT_STAGING_H

#include "app/app_main.h"
#include "web/http_server.h"
#include "usb/hid_cmd.h"

/* Binds the staging to `app` (its serial flash, hardware revision and platform). Call once before the fills. */
void port_staging_init(struct app *app);

/* HTTP /flash: staging callbacks and the validator environment. Call after app_boot() (the hardware revision is read there). */
void port_staging_fill_http(struct http_hal *hal);

/* USB HID opcodes 1 and 4: staging callbacks and the validator of struct hid_cmd_hal (used by port_hid.c). */
void port_staging_fill_hid(struct hid_cmd_hal *hal);

/* Internal flash words 0x20 (bootloader marker) and 0x24 (version), read only; shared with the HID version reply. */
void port_staging_bootloader_words(uint32_t *magic, uint32_t *version);

/* APP_SERVICE_FLASH_UPDATE, 1 s slot 8: counts the armed update down and resets with reason 2. */
void port_staging_tick_1s(void);

#endif
