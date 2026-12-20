/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Wiring of the firmware staging area (system/staging_flash.h) to the two upload paths: the HTTP POST /flash handler
 * (web/http_server.h) and the USB HID command channel (usb/hid_cmd.h). It sits at the wiring level because it needs both
 * sides; the staging module itself depends on neither. */
#ifndef RRC_APP_STAGING_ADAPTERS_H
#define RRC_APP_STAGING_ADAPTERS_H

#include "web/http_server.h"
#include "system/staging_flash.h"
#include "usb/hid_cmd.h"

/* Fill the staging members of the two upload paths; the staging state must outlive them. */
void fw_staging_fill_http(struct fw_staging *st, struct http_hal *hal);
void fw_staging_fill_hid(struct fw_staging *st, struct hid_cmd_hal *hal);

#endif
