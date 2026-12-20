/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RRC_WIFI_H
#define RRC_WIFI_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hal/wifi_types.h"

struct wifi_match { size_t scan_index, slot_index; };
/* Scans first in scan-result order, then in settings-slot order. */
bool wifi_select_network(const struct wifi_scan_entry *entries, size_t count,
                         const struct wifi_config slots[WIFI_SLOTS], struct wifi_match *match);
/* Caller supplies state and performs the returned action in its module HAL. */
enum wifi_action { WIFI_ACTION_NONE, WIFI_ACTION_JOIN, WIFI_ACTION_CHECK_LINK };
struct wifi_periodic { uint8_t calls; };
enum wifi_action wifi_periodic_step(struct wifi_periodic *timer, unsigned int module_state);
#endif
