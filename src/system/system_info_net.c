/* SPDX-License-Identifier: GPL-3.0-or-later */
/* lwIP high-water report of the measurement builds (build.sh LWIP_MEMSTATS=1). A file of its own: the normal images never call it, so
 * --gc-sections drops the function and its format strings with it. */
#include "system/system_info.h"
#include "util/fmt.h"

size_t system_info_net_memory(const struct system_net_memory *m, char *out, size_t cap)
{
    const struct system_net_memory_use *p = m->memp;
    unsigned long memp_err = 0;
    for (size_t i = 0; i < SYSTEM_NET_MEMP_COUNT; ++i)
        memp_err += p[i].err;
    const int n = fmt_snprintf(out, cap,
                           "lwip heap    max %lu of %lu, used %lu, err %lu\n"
                           "lwip pool    max %lu of %lu, used %lu, err %lu\n"
                           "lwip memp    pbuf %lu/%lu raw %lu/%lu udp %lu/%lu\n"
                           "             tcp %lu/%lu listen %lu/%lu seg %lu/%lu\n"
                           "             err %lu\n"
                           "lwip tcp     %lu open connections aborted\n",
                           (unsigned long)m->heap.max, (unsigned long)m->heap.size, (unsigned long)m->heap.used,
                           (unsigned long)m->heap.err, (unsigned long)m->pool.max, (unsigned long)m->pool.size,
                           (unsigned long)m->pool.used, (unsigned long)m->pool.err, (unsigned long)p[0].max,
                           (unsigned long)p[0].size, (unsigned long)p[1].max, (unsigned long)p[1].size, (unsigned long)p[2].max,
                           (unsigned long)p[2].size, (unsigned long)p[3].max, (unsigned long)p[3].size, (unsigned long)p[4].max,
                           (unsigned long)p[4].size, (unsigned long)p[5].max, (unsigned long)p[5].size, memp_err,
                           (unsigned long)m->tcp_aborts);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}
