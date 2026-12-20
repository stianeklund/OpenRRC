/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Wi-Fi module bring-up at boot on the LPC2387 wiring. The optional module is a Redpine Signals RS9110-N-11-24-02
 * (optional Wi-Fi module). Wired units have none. */
#ifndef RRC_PORT_WIFI_H
#define RRC_PORT_WIFI_H

#include <stdbool.h>
#include <stdint.h>

/* Reset pulse, resident probe on board revision <= 6 ("wifi: module already running" / "wifi: module not running, loading
 * its firmware"), then ping. No module code image is shipped, so a module that needs a host-loaded image is left unloaded. `now_ms` is the 1 ms tick counter; `log` prints a console line. True when a module is ready. */
bool port_wifi_start(uint8_t hw_rev, uint32_t (*now_ms)(void), void (*log)(const char *text));

#endif
