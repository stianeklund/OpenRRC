/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/network_report.h"

#include <string.h>

#include "net/net_info.h"

/* The port has no Wi-Fi module: the status text for that state on a unit without one. */
static const char WIFI_ABSENT[] = "no module found";

bool network_report_format(const struct app *a, char *out, size_t cap)
{
    const struct platform_net_hal *net = &a->hw->net;
    struct platform_net_lease lease;
    struct net_info_snapshot snap;

    memset(&snap, 0, sizeof snap);
    memcpy(snap.mac, settings_mac(&a->settings), sizeof snap.mac);
    if (!net->local_address(net->ctx, snap.ip))
        memcpy(snap.ip, a->net_params.ip, sizeof snap.ip);
    memcpy(snap.netmask, a->net_params.netmask, sizeof snap.netmask);
    memcpy(snap.gateway, a->net_params.gateway, sizeof snap.gateway);
    memcpy(snap.fallback_dns, a->net_params.dns, sizeof snap.fallback_dns);
    if (net->lease != NULL && net->lease(net->ctx, &lease)) {
        memcpy(snap.netmask, lease.netmask, sizeof snap.netmask);
        memcpy(snap.gateway, lease.gateway, sizeof snap.gateway);
        memcpy(snap.dhcp_dns, lease.dns, sizeof snap.dhcp_dns);
        snap.dhcp_dns_valid = lease.dns_leased;
    }
    snap.wifi_status = WIFI_ABSENT;
    return net_info_format(&snap, out, cap);
}
