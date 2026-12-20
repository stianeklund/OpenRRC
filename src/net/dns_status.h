/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Periodic DNS self-check of the SIP contact name and its status text.
 * Call dns_status_poll() once a minute and on every link-up edge. */
#ifndef RRC_NET_DNS_STATUS_H
#define RRC_NET_DNS_STATUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "net/dns_client.h"

enum {
    DNS_STATUS_FALLBACK_LEN = 11 /* strlen("example.com") */
};

enum dns_status_code {
    DNS_STATUS_UNKNOWN = 0,
    DNS_STATUS_OK = 1,
    DNS_STATUS_FAILED = 2,
    DNS_STATUS_QUERYING = 3,
    DNS_STATUS_NO_SERVER = 4
};

struct dns_status {
    bool collect_next;        /* phase: false = submit, true = collect */
    enum dns_status_code code;
    uint8_t ip[4];            /* valid when code == DNS_STATUS_OK */
};

void dns_status_init(struct dns_status *s);

/* Name that is checked: `contact` (setting sipContact) unless it is empty or starts with a digit, then
 * the built-in "example.com" (IANA reserved, always resolvable). */
const char *dns_status_name(const char *contact);

/* Poll without a buffer. `server_configured` is true when the dnsserver setting is non-empty. */
void dns_status_poll(struct dns_status *s, struct dns_client *dns, bool server_configured, const char *contact);

/* Poll with a buffer: status line, truncated to `cap`. Sets the code to NO_SERVER first
 * when no server is configured. Returns the untruncated length. */
size_t dns_status_text(struct dns_status *s, bool server_configured, const char *contact, char *out, size_t cap);

#endif
