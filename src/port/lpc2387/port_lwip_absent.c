/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Stand-in for port_lwip.c in images built without the lwIP sources (LWIP_DIR unset in build.sh): every socket call answers "not available". */
#include "port/lpc2387/port_lwip.h"

const struct net_stack_ops *port_lwip_ops(const struct port_lwip_env *env)
{
    (void)env;
    return NULL;
}

void port_lwip_dns_tick(void) {}

uint32_t port_lwip_heap_max_block(void) { return 0; }

void port_lwip_set_debug_level(uint8_t level) { (void)level; }

void port_lwip_dns_status_poll(bool server_configured, const char *contact)
{
    (void)server_configured;
    (void)contact;
}

size_t port_lwip_dns_status_text(bool server_configured, const char *contact, char *out, size_t cap)
{
    (void)server_configured;
    (void)contact;
    if (cap != 0)
        out[0] = '\0';
    return 0;
}
