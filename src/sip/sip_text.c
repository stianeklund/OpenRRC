/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "sip_text.h"

#include <stdlib.h>
#include <string.h>

#include "util/fw_atoi.h"
#include "util/fmt.h"

static size_t span_len(const char *start, const char *end, size_t cap)
{
    size_t len = (size_t)(end - start);
    return len < cap ? len : cap;
}

static bool is_delim(char c, const char *delims)
{
    return c == '\0' || strchr(delims, c) != NULL;
}

size_t sip_split(const char *start, const char *end, const char *delims,
                 struct sip_span *tokens, size_t max_tokens)
{
    size_t count = 0;
    bool keep_empty = false;
    const char *token = start;
    for (const char *p = start; p <= end && count < max_tokens; ++p) {
        bool at_end = p == end;
        if (!at_end && !is_delim(*p, delims)) {
            continue;
        }
        while (token < p && *token == ' ') {
            ++token;
        }
        bool non_empty = token < p;
        if (non_empty || keep_empty) {
            tokens[count].start = token;
            tokens[count].end = p;
            ++count;
        }
        keep_empty = !at_end && !non_empty && !keep_empty && *p == '"';
        token = p + 1;
    }
    return count;
}

void sip_span_copy(char *dst, size_t max_len, const char *src, size_t len)
{
    size_t n = 0;
    while (n < len && n < max_len && src[n] != '\0') {
        dst[n] = src[n];
        ++n;
    }
    dst[n] = '\0';
}

void sip_span_append(char *dst, size_t max_len, const char *src, size_t len)
{
    size_t used = strlen(dst);
    if (used < max_len) {
        sip_span_copy(dst + used, max_len - used, src, len);
    }
}

static const char *skip_spaces(const char *p, const char *end)
{
    while (p < end && *p == ' ') {
        ++p;
    }
    return p;
}

static void resolve_host(struct sip_uri *uri, const struct sip_resolver *resolver)
{
    uint8_t ip[4];
    if (resolver == NULL || resolver->resolve == NULL || uri->host[0] == '\0' ||
        (uri->host[0] >= '0' && uri->host[0] <= '9')) {
        return;
    }
    if (resolver->resolve(resolver->ctx, uri->host, ip)) {
        fmt_snprintf(uri->host, sizeof uri->host, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    }
}

/* Value of a "branch=" / "tag=" parameter runs to a space, ';' or the end. */
static const char *param_end(const char *p, const char *end)
{
    const char *q = p + 1;
    while (q < end && *q != ' ' && *q != ';') {
        ++q;
    }
    return q < end ? q : end;
}

void sip_scan_host_port(struct sip_uri *uri, const char *start, const char *end,
                        const struct sip_resolver *resolver)
{
    memset(uri->host, 0, sizeof uri->host);
    uri->port = 0;
    if (start == NULL) {
        return;
    }
    if (end == NULL) {
        end = start + strlen(start);
    }
    const char *p = skip_spaces(start, end);
    const char *host_end = p;
    while (host_end < end && *host_end != ':' && *host_end != '>' && *host_end != ';') {
        ++host_end;
    }
    sip_span_copy(uri->host, SIP_HOST_MAX, p, span_len(p, host_end, SIP_HOST_MAX));
    resolve_host(uri, resolver);
    if (host_end < end && *host_end == ':') {
        uri->port = (uint16_t)fw_atoi(host_end + 1);
    }

    const char *semi = host_end;
    while (semi < end && *semi != ';') {
        ++semi;
    }
    if (semi >= end) {
        return;
    }
    /* Every position after the first ';' is a candidate, not only those right
     * after a ';' (kept for interoperability). The last match wins. */
    for (const char *q = semi + 1; q < end;) {
        if (strncmp(q, "branch=", 7) == 0 || strncmp(q, "tag=", 4) == 0) {
            const char *value_end = param_end(q, end);
            sip_span_copy(uri->param, SIP_PARAM_MAX, q, span_len(q, value_end, SIP_PARAM_MAX));
            q = value_end + 1;
        } else {
            ++q;
        }
    }
}

void sip_scan_user_host(struct sip_uri *uri, const char *start, const char *end,
                        const struct sip_resolver *resolver)
{
    memset(uri, 0, sizeof *uri);
    if (start == NULL) {
        return;
    }
    if (end == NULL) {
        end = start + strlen(start);
    }
    const char *p = skip_spaces(start, end);
    for (const char *q = p; q < end; ++q) {
        if (*q == ':') {
            break;  /* a port before any '@': there is no user part */
        }
        if (*q == '@') {
            sip_span_copy(uri->user, SIP_USER_MAX, p, span_len(p, q, SIP_USER_MAX));
            sip_scan_host_port(uri, q + 1, end, resolver);
            return;
        }
    }
    sip_scan_host_port(uri, p, end, resolver);
}

static void scan_sip_uri(struct sip_name_addr *na, const char *p, const char *end,
                         const struct sip_resolver *resolver)
{
    if (strncmp(p, "sip:", 4) == 0) {
        sip_scan_user_host(&na->uri, p + 4, end, resolver);
    }
}

void sip_scan_name_addr(struct sip_name_addr *na, const char *line_start, const char *line_end,
                        const struct sip_resolver *resolver)
{
    memset(na, 0, sizeof *na);
    if (line_start == NULL) {
        return;
    }
    if (line_end == NULL) {
        line_end = line_start + strlen(line_start);
    }
    const char *colon = memchr(line_start, ':', (size_t)(line_end - line_start));
    if (colon == NULL) {
        return;
    }
    const char *p = skip_spaces(colon + 1, line_end);
    if (p >= line_end) {
        return;
    }
    if (*p == '<') {
        scan_sip_uri(na, p + 1, line_end, resolver);
        return;
    }
    if (strncmp(p, "sip:", 4) == 0) {
        scan_sip_uri(na, p, line_end, resolver);
        return;
    }
    /* Display name: up to a space or '<', quotes kept verbatim. */
    const char *display_end = p;
    while (display_end < line_end && *display_end != ' ' && *display_end != '<') {
        ++display_end;
    }
    sip_span_copy(na->display, SIP_DISPLAY_MAX, p, span_len(p, display_end, SIP_DISPLAY_MAX));
    const char *open = memchr(display_end, '<', (size_t)(line_end - display_end));
    if (open != NULL) {
        scan_sip_uri(na, open + 1, line_end, resolver);
    }
}
