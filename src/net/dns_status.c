/* SPDX-License-Identifier: GPL-3.0-or-later */
/* DNS status check. */
#include "net/dns_status.h"
#include "util/fmt.h"

#include <string.h>

/* A neutral name that always exists (deviation from v2.95). */
static const char FALLBACK_NAME[] = "example.com";

void dns_status_init(struct dns_status *s)
{
    memset(s, 0, sizeof *s);
}

const char *dns_status_name(const char *contact)
{
    if (contact == NULL || contact[0] == '\0' || (contact[0] >= '0' && contact[0] <= '9'))
        return FALLBACK_NAME;
    return contact;
}

void dns_status_poll(struct dns_status *s, struct dns_client *dns, bool server_configured, const char *contact)
{
    if (!server_configured) {
        s->code = DNS_STATUS_NO_SERVER;
        return;
    }
    const char *name = dns_status_name(contact);
    if (!s->collect_next) {
        (void)dns_client_request(dns, name);
    } else if (!dns_client_idle(dns)) {
        s->code = DNS_STATUS_QUERYING;
    } else if (dns_client_lookup(dns, name, s->ip)) {
        s->code = DNS_STATUS_OK;
    } else {
        s->code = DNS_STATUS_FAILED;
    }
    s->collect_next = !s->collect_next;
}

size_t dns_status_text(struct dns_status *s, bool server_configured, const char *contact, char *out, size_t cap)
{
    if (!server_configured)
        s->code = DNS_STATUS_NO_SERVER;
    const char *name = dns_status_name(contact);
    int n = 0;
    switch (s->code) {
    case DNS_STATUS_OK:
        n = fmt_snprintf(out, cap, "OK: %s is %u.%u.%u.%u", name, s->ip[0], s->ip[1], s->ip[2], s->ip[3]);
        break;
    case DNS_STATUS_FAILED:
        n = fmt_snprintf(out, cap, "Cannot resolve %s", name);
        break;
    case DNS_STATUS_QUERYING:
        n = fmt_snprintf(out, cap, "Lookup in progress");
        break;
    case DNS_STATUS_NO_SERVER:
        n = fmt_snprintf(out, cap, "No DNS server set");
        break;
    case DNS_STATUS_UNKNOWN:
    default:
        n = fmt_snprintf(out, cap, "Not checked yet");
        break;
    }
    return n < 0 ? 0 : (size_t)n;
}
