/* SPDX-License-Identifier: GPL-3.0-or-later */
/* DNS A-record resolver with a four-entry cache.
 *
 * Portable core: the UDP socket, the server address, random bytes and the log are HAL callbacks.
 * The platform calls dns_client_tick() every 100 ms and dns_client_on_datagram() for each packet that
 * arrives on the socket opened through the HAL. */
#ifndef RRC_NET_DNS_CLIENT_H
#define RRC_NET_DNS_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum {
    DNS_SLOT_COUNT = 4,
    DNS_NAME_MAX = 32,           /* characters, firmware limit (slot field is 33 bytes) */
    DNS_LABEL_MAX = 63,
    DNS_PORT = 53,
    DNS_HEADER_LEN = 12,
    DNS_QUERY_MAX = DNS_HEADER_LEN + DNS_NAME_MAX + 2 + 4,
    DNS_RETRY_LIMIT = 5,         /* transmissions per lookup */
    DNS_FIRST_TIMEOUT_TICKS = 5, /* 100 ms ticks; doubles after each retry */
    DNS_RESOLVE_BUFFER = 64      /* worst case decoded question name incl. NUL, see dns_parse_response */
};

enum dns_slot_state {
    DNS_SLOT_IDLE = 0, /* free, or the last lookup failed */
    DNS_SLOT_QUEUED = 1,
    DNS_SLOT_WAITING = 2,
    DNS_SLOT_RESOLVED = 3
};

enum dns_request_result {
    DNS_REQUEST_QUEUED,
    DNS_REQUEST_LITERAL,   /* digit-first valid dotted quad: no query needed, dns_client_lookup parses it */
    DNS_REQUEST_BAD_NAME,  /* empty, too long, bad label, or digit-first but not a literal */
    DNS_REQUEST_NO_SERVER,
    DNS_REQUEST_BUSY       /* all slots queued or waiting */
};

enum dns_parse_result {
    DNS_PARSE_OK,        /* matching response with an A record */
    DNS_PARSE_NO_ANSWER, /* well formed response; rcode != 0 or no A record in it */
    DNS_PARSE_MALFORMED  /* short, not a response, wrong counts, or reads outside the packet */
};

struct dns_response {
    uint16_t id;
    uint8_t rcode;
    char qname[DNS_RESOLVE_BUFFER]; /* dotted question name, lower-cased text as sent by the server */
    uint8_t ip[4];                  /* valid for DNS_PARSE_OK */
};

struct dns_hal {
    /* Server address; false when none is configured (first octet 0). */
    bool (*server)(void *ctx, uint8_t ip[4]);
    /* Create the UDP socket (any local address, ephemeral port) and route its packets to
     * dns_client_on_datagram. Return false on failure. */
    bool (*open)(void *ctx);
    void (*close)(void *ctx);
    /* Send one datagram to ip:port on the open socket; the result is not needed. */
    void (*send)(void *ctx, const uint8_t ip[4], uint16_t port, const uint8_t *data, size_t len);
    /* Optional: one random byte for the query id; NULL gives 0. */
    uint8_t (*random_byte)(void *ctx);
    /* Optional: link up and ready, used by dns_client_resolve. NULL means up. */
    bool (*link_up)(void *ctx);
    /* Optional debug text (one line, no trailing newline). */
    log_fn log;
};

struct dns_slot {
    uint8_t state;
    uint8_t ticks;
    uint8_t retries;
    uint8_t stamp;
    uint8_t salt;  /* high byte of the id of the last transmission */
    uint8_t rcode;
    char name[DNS_NAME_MAX + 1];
    uint8_t ip[4];
};

struct dns_client {
    struct dns_hal hal;
    void *ctx;
    struct dns_slot slot[DNS_SLOT_COUNT];
    uint8_t seq;
    bool socket_open;
    bool verbose; /* per-query send and reply lines */
};

void dns_client_init(struct dns_client *c, const struct dns_hal *hal, void *ctx);

enum dns_request_result dns_client_request(struct dns_client *c, const char *name);

/* No slot is queued or waiting. */
bool dns_client_idle(const struct dns_client *c);

/* Address of a literal or of a resolved cache entry. */
bool dns_client_lookup(const struct dns_client *c, const char *name, uint8_t ip[4]);

/* Call every 100 ms. */
void dns_client_tick(struct dns_client *c);

/* One datagram received on the DNS socket. */
void dns_client_on_datagram(struct dns_client *c, const uint8_t src_ip[4], uint16_t src_port, const uint8_t *data,
                            size_t len);

/* Link check, request, then `pump` (one main-loop iteration, which must lead to
 * dns_client_tick and dns_client_on_datagram) until idle. At most `max_pumps` calls; false on failure. */
bool dns_client_resolve(struct dns_client *c, const char *name, void (*pump)(void *ctx), void *pump_ctx,
                        unsigned max_pumps, uint8_t ip[4]);

/* Pure helpers, exported for tests. */

/* 1..DNS_NAME_MAX characters, no empty label, labels <= 63, characters 0x21..0x7e. */
bool dns_name_valid(const char *name);

/* Query with id and recursion desired for an A/IN question; returns the length or 0 if the name is
 * invalid or `cap` is too small. */
size_t dns_build_query(uint8_t *out, size_t cap, uint16_t id, const char *name);

/* Bounds-checked response parser. */
enum dns_parse_result dns_parse_response(const uint8_t *data, size_t len, struct dns_response *out);

#endif
