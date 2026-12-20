/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "net/net_info.h"
#include "test.h"

static void predicates(void)
{
    CHECK(!net_info_power_allows_ethernet(624));
    CHECK(net_info_power_allows_ethernet(625));
    CHECK(net_info_power_requires_reboot(false, false, 625));
    CHECK(!net_info_power_requires_reboot(false, true, 625));
    CHECK(!net_info_power_requires_reboot(true, false, 625));
    CHECK(!net_info_ready(0x10, true, false));
    CHECK(!net_info_ready(0x11, false, true));
    CHECK(net_info_ready(0x11, true, true));
    CHECK(net_info_ready(0x11, false, false));
}
static void formatting(void)
{
    struct net_info_snapshot i = { .mac = {0,1,2,3,4,255}, .ip = {1,2,3,4},
        .netmask = {255,255,255,0}, .gateway = {1,2,3,1},
        .fallback_dns = {8,8,8,8}, .dhcp_dns = {9,9,9,9}, .wifi_status = "not connected" };
    char out[512];
    CHECK(net_info_format(&i, out, sizeof out));
    CHECK_EQ_STR("-------------------------\nmac     : 00:01:02:03:04:ff\n"
                 "ip      : 1.2.3.4\nnetmask : 255.255.255.0\n"
                 "gateway : 1.2.3.1\ndns     : 8.8.8.8\nwifi    : not connected\n"
                 "-------------------------\n", out);
    i.dhcp_dns_valid = true;
    CHECK(net_info_format(&i, out, sizeof out));
    CHECK(strstr(out, "dns     : 9.9.9.9\n") != NULL);
    CHECK(!net_info_format(&i, out, 5));
    CHECK(!net_info_format(NULL, out, sizeof out));
}
int main(void) { RUN(predicates); RUN(formatting); return test_report("net_info"); }
