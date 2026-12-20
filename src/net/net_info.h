/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RRC_NET_INFO_H
#define RRC_NET_INFO_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { NET_INFO_POWER_THRESHOLD = 625, NET_INFO_REBOOT_DELAY = 500, NET_INFO_REBOOT_REASON = 12 };
struct net_info_snapshot {
    uint8_t mac[6];
    uint8_t ip[4], netmask[4], gateway[4], fallback_dns[4], dhcp_dns[4];
    bool dhcp_dns_valid;
    const char *wifi_status;
};
bool net_info_power_allows_ethernet(unsigned int reading);
bool net_info_power_requires_reboot(bool ethernet_running, bool clock_failed, unsigned int reading);
bool net_info_ready(uint8_t flags, bool wifi_active, bool wired_preference_pending);
/* Returns false on invalid input or truncation. */
bool net_info_format(const struct net_info_snapshot *info, char *out, size_t capacity);
#endif
