/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "net_info.h"
#include "util/fmt.h"

bool net_info_power_allows_ethernet(unsigned int reading)
{
    return reading >= NET_INFO_POWER_THRESHOLD;
}

bool net_info_power_requires_reboot(bool running, bool clock_failed, unsigned int reading)
{
    return !running && !clock_failed && net_info_power_allows_ethernet(reading);
}

bool net_info_ready(uint8_t flags, bool wifi, bool preference_pending)
{
    return (wifi || !preference_pending) && (flags & 0x11U) == 0x11U;
}

bool net_info_format(const struct net_info_snapshot *i, char *out, size_t capacity)
{
    const uint8_t *dns;
    int n;
    if (!i || !out || capacity == 0 || !i->wifi_status) return false;
    dns = i->dhcp_dns_valid ? i->dhcp_dns : i->fallback_dns;
    n = fmt_snprintf(out, capacity,
        "-------------------------\nmac     : %02x:%02x:%02x:%02x:%02x:%02x\n"
        "ip      : %u.%u.%u.%u\nnetmask : %u.%u.%u.%u\n"
        "gateway : %u.%u.%u.%u\ndns     : %u.%u.%u.%u\nwifi    : %s\n-------------------------\n",
        (unsigned)i->mac[0], (unsigned)i->mac[1], (unsigned)i->mac[2],
        (unsigned)i->mac[3], (unsigned)i->mac[4], (unsigned)i->mac[5],
        (unsigned)i->ip[0], (unsigned)i->ip[1], (unsigned)i->ip[2], (unsigned)i->ip[3],
        (unsigned)i->netmask[0], (unsigned)i->netmask[1], (unsigned)i->netmask[2], (unsigned)i->netmask[3],
        (unsigned)i->gateway[0], (unsigned)i->gateway[1], (unsigned)i->gateway[2], (unsigned)i->gateway[3],
        (unsigned)dns[0], (unsigned)dns[1], (unsigned)dns[2], (unsigned)dns[3], i->wifi_status);
    return n >= 0 && (size_t)n < capacity;
}
