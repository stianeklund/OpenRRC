/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "wifi.h"
#include <string.h>

static bool terminated(const char *s, size_t cap)
{
    return memchr(s, 0, cap) != NULL;
}

bool wifi_select_network(const struct wifi_scan_entry *entries, size_t count,
                         const struct wifi_config slots[WIFI_SLOTS], struct wifi_match *match)
{
    if ((!entries && count) || !slots || !match || count > WIFI_SCAN_MAX) return false;
    for (size_t i = 0; i < count; ++i) {
        if (!terminated(entries[i].ssid, WIFI_SSID_CAP)) continue;
        for (size_t j = 0; j < WIFI_SLOTS; ++j) {
            if (slots[j].ssid[0] && terminated(slots[j].ssid, WIFI_SSID_CAP) &&
                strcmp(entries[i].ssid, slots[j].ssid) == 0) {
                match->scan_index = i;
                match->slot_index = j;
                return true;
            }
        }
    }
    return false;
}

enum wifi_action wifi_periodic_step(struct wifi_periodic *timer, unsigned int state)
{
    if (!timer) return WIFI_ACTION_NONE;
    if (++timer->calls < WIFI_PERIOD_CALLS) return WIFI_ACTION_NONE;
    timer->calls = 0;
    if (state == 1) return WIFI_ACTION_JOIN;
    if (state == 2) return WIFI_ACTION_CHECK_LINK;
    return WIFI_ACTION_NONE;
}
