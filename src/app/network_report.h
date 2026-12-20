/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Text of the network state printed on every link-up and shown again by console sys menu key 8: MAC, address, mask, gateway, DNS server and Wi-Fi state. */
#ifndef RRC_APP_NETWORK_REPORT_H
#define RRC_APP_NETWORK_REPORT_H

#include <stdbool.h>
#include <stddef.h>

#include "app/app_main.h"

enum { NETWORK_REPORT_MAX = 256 };   /* the text is about 190 bytes */

/* The values the interface uses: its address and the DHCP lease when the stack reports them, else the configured ones. The DNS server that
 * counts is the leased one only when the DHCP offer carried it (net_info_snapshot.dhcp_dns_valid). Returns false when `cap` is too small. */
bool network_report_format(const struct app *a, char *out, size_t cap);

#endif
