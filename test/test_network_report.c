/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Network state text of the link-up report and the console sys menu key 8 (src/app/network_report.c). */
#include <stdlib.h>
#include <string.h>

#include "app/network_report.h"
#include "test.h"

struct rig {
    struct app app;
    struct platform_hal hal;
    bool has_address;
    bool has_lease;
    bool dns_leased;
};

static bool fk_address(void *ctx, uint8_t ip[4])
{
    const struct rig *r = ctx;

    memcpy(ip, (uint8_t[]){ 10, 1, 0, 50 }, 4);
    return r->has_address;
}

static bool fk_lease(void *ctx, struct platform_net_lease *out)
{
    const struct rig *r = ctx;

    memcpy(out->netmask, (uint8_t[]){ 255, 255, 0, 0 }, 4);
    memcpy(out->gateway, (uint8_t[]){ 10, 1, 0, 1 }, 4);
    memcpy(out->dns, (uint8_t[]){ 10, 1, 0, 2 }, 4);
    out->dns_leased = r->dns_leased;
    return r->has_lease;
}

static struct rig *make_rig(void)
{
    struct rig *r = calloc(1, sizeof *r);

    memcpy(&r->app.settings.raw[settings_off_mac], (uint8_t[]){ 0x00, 0x1a, 0xb0, 0x01, 0x02, 0x03 }, 6);
    memcpy(r->app.net_params.ip, (uint8_t[]){ 192, 168, 1, 50 }, 4);
    memcpy(r->app.net_params.netmask, (uint8_t[]){ 255, 255, 255, 0 }, 4);
    memcpy(r->app.net_params.gateway, (uint8_t[]){ 192, 168, 1, 1 }, 4);
    memcpy(r->app.net_params.dns, (uint8_t[]){ 192, 168, 1, 2 }, 4);
    r->hal.net.ctx = r;
    r->hal.net.local_address = fk_address;
    r->hal.net.lease = fk_lease;
    r->app.hw = &r->hal;
    return r;
}

static void test_configured_values_without_a_stack_answer(void)
{
    struct rig *r = make_rig();
    char text[256];

    r->hal.net.lease = NULL;
    CHECK(network_report_format(&r->app, text, sizeof text));
    CHECK(strstr(text, "mac     : 00:1a:b0:01:02:03\n") != NULL);
    CHECK(strstr(text, "ip      : 192.168.1.50\n") != NULL);
    CHECK(strstr(text, "netmask : 255.255.255.0\n") != NULL);
    CHECK(strstr(text, "gateway : 192.168.1.1\n") != NULL);
    CHECK(strstr(text, "dns     : 192.168.1.2\n") != NULL);
    CHECK(strstr(text, "wifi    : no module found\n") != NULL);
    free(r);
}

static void test_lease_replaces_mask_gateway_and_leased_dns(void)
{
    struct rig *r = make_rig();
    char text[256];

    r->has_address = true;
    r->has_lease = true;
    CHECK(network_report_format(&r->app, text, sizeof text));
    CHECK(strstr(text, "ip      : 10.1.0.50\n") != NULL);
    CHECK(strstr(text, "netmask : 255.255.0.0\n") != NULL);
    CHECK(strstr(text, "gateway : 10.1.0.1\n") != NULL);
    CHECK(strstr(text, "dns     : 192.168.1.2\n") != NULL);   /* the lease did not carry a DNS server: the fallback counts */
    r->dns_leased = true;
    CHECK(network_report_format(&r->app, text, sizeof text));
    CHECK(strstr(text, "dns     : 10.1.0.2\n") != NULL);
    free(r);
}

static void test_too_small_buffer_is_reported(void)
{
    struct rig *r = make_rig();
    char text[40];

    CHECK(!network_report_format(&r->app, text, sizeof text));
    free(r);
}

int main(void)
{
    RUN(test_configured_values_without_a_stack_answer);
    RUN(test_lease_replaces_mask_gateway_and_leased_dns);
    RUN(test_too_small_buffer_is_reported);
    return test_report("network_report");
}
