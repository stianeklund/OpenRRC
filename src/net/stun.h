/* SPDX-License-Identifier: GPL-3.0-or-later */
/* STUN binding client of the RRC-1258 (RFC 3489 style NAT discovery).
 *
 * Three layers, all free of globals and I/O:
 *   1. wire:      stun_build_binding_request / stun_parse_response
 *   2. engine:    struct stun_client, up to 5 concurrent NAT tests, driven by a 100 ms tick
 *   3. endpoints: struct stun_endpoints, the application glue that runs one test per local
 *                 port (SIP, audio, command) and publishes the external address and ports
 * Sockets, DNS and randomness are reached through struct stun_hal. */
#ifndef RRC_STUN_H
#define RRC_STUN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum {
    STUN_PORT = 3478,              /* destination port of every request (fixed) */
    STUN_HEADER_LEN = 20,
    STUN_TID_LEN = 16,
    STUN_MAX_REQUESTS = 5,         /* firmware: 5 slots of 0x58 bytes */
    STUN_HOST_MAX = 32,            /* longest server name (33 characters or more are rejected) */
    STUN_REQUEST_MAX = STUN_HEADER_LEN + 8,
    STUN_TICK_MS = 100,            /* stun_client_tick() period */
    STUN_STEP_TIMEOUT_TICKS = 100, /* a step that makes no progress for 10 s is dropped silently */
    STUN_NO_ANSWER_TICKS = 30,
    STUN_RESEND_GIVE_UP = 95,      /* resend interval (ticks) at which the test is declared unanswered */
    STUN_NAT_NAME_MAX = 32,         /* "Unknown NAT type " + 10 digits + NUL */
    STUN_UNKNOWN_ATTR_MAX = 16,
    STUN_INTEGRITY_MAX = 20,
    STUN_ERROR_TEXT_MAX = 32
};

enum stun_msg_type {
    STUN_BINDING_REQUEST = 0x0001,
    STUN_BINDING_RESPONSE = 0x0101,
    STUN_BINDING_ERROR = 0x0111
};

enum stun_attr_type {
    STUN_ATTR_MAPPED_ADDRESS = 1,
    STUN_ATTR_RESPONSE_ADDRESS = 2,
    STUN_ATTR_CHANGE_REQUEST = 3,
    STUN_ATTR_SOURCE_ADDRESS = 4,
    STUN_ATTR_CHANGED_ADDRESS = 5,
    STUN_ATTR_USERNAME = 6,
    STUN_ATTR_PASSWORD = 7,
    STUN_ATTR_MESSAGE_INTEGRITY = 8,
    STUN_ATTR_ERROR_CODE = 9,
    STUN_ATTR_UNKNOWN_ATTRIBUTES = 10,
    STUN_ATTR_REFLECTED_FROM = 11
};

/* CHANGE-REQUEST flag bits as sent (RFC 3489 section 11.2.4). Deviation from v2.95, which swaps the two. */
enum { STUN_CHANGE_IP = 0x4, STUN_CHANGE_PORT = 0x2 };

/* Result codes of the NAT test (passed to the completion callback). */
enum stun_nat_type {
    STUN_NAT_OPEN_INTERNET = 0,
    STUN_NAT_FULL_CONE = 1,
    STUN_NAT_PORT_RESTRICTED = 2,
    STUN_NAT_RESTRICTED_CONE = 3,
    STUN_NAT_UDP_BLOCKED = 100,
    STUN_NAT_SYMMETRIC_FIREWALL = 101,
    STUN_NAT_SYMMETRIC = 102,
    STUN_NAT_UNKNOWN = 103,          /* only produced when the second plain test gets no answer */
    STUN_NAT_UNUSABLE_FROM = 100     /* firmware: results >= 100 mean "UDP not possible" */
};

/* "Open internet", "Full cone NAT", ... or "Unknown NAT type N" formatted into `scratch`. */
const char *stun_nat_type_name(unsigned type, char scratch[STUN_NAT_NAME_MAX]);

/* ---- 1. wire ---- */

struct stun_addr {
    bool present;
    uint8_t family;      /* 1 = IPv4 */
    uint16_t port;       /* host order */
    uint8_t ip[4];
};

struct stun_response {
    uint16_t msg_type;
    uint8_t tid[STUN_TID_LEN];
    struct stun_addr mapped, response_addr, changed_addr, source_addr, reflected_from;
    char username[17];   /* empty when absent */
    char password[17];
    uint8_t integrity[STUN_INTEGRITY_MAX];
    uint8_t integrity_len;
    bool change_ip, change_port;
    uint8_t error_class, error_number;
    char error_text[STUN_ERROR_TEXT_MAX];
    uint16_t unknown_attr[STUN_UNKNOWN_ATTR_MAX];
    uint8_t unknown_attr_count;
};

enum stun_parse_result {
    STUN_PARSE_OK = 0,        /* Binding Response with a usable MAPPED-ADDRESS */
    STUN_PARSE_ERROR_RESPONSE,/* Binding Error Response (0x0111): fields filled, nothing else done */
    STUN_PARSE_TOO_SHORT,     /* shorter than the 20 byte header */
    STUN_PARSE_BAD_TYPE,      /* not a binding response */
    STUN_PARSE_MALFORMED,     /* length field or an attribute runs past the datagram */
    STUN_PARSE_NO_MAPPED      /* well-formed response without an IPv4 MAPPED-ADDRESS */
};

/* Builds a Binding Request: header + optional CHANGE-REQUEST. Returns the length (20 or 28),
 * or 0 if `cap` < STUN_REQUEST_MAX. */
size_t stun_build_binding_request(uint8_t *out, size_t cap, const uint8_t tid[STUN_TID_LEN],
                                  bool change_ip, bool change_port);

enum stun_parse_result stun_parse_response(const uint8_t *data, size_t len,
                                           struct stun_response *out);

/* Transaction id from a counter: the first 16 characters of the lowercase hex MD5 of the
 * decimal 1 ms counter. Predictable; kept for tests and for ports that have no better source. */
void stun_tid_from_counter(uint32_t counter, uint8_t tid[STUN_TID_LEN]);

/* ---- 2. engine ---- */

struct stun_hal {
    void *ctx;
    /* The unit's own IPv4 address; false when the interface is down. */
    bool (*local_address)(void *ctx, uint8_t ip[4]);
    /* Open THE STUN socket bound to local ip : local_port. Only one exists at a time (the
     * engine never opens a second one). false = out of memory. */
    bool (*socket_open)(void *ctx, uint16_t local_port);
    void (*socket_close)(void *ctx);
    /* Datagram out of the STUN socket. false = out of buffers (the engine then retries). */
    bool (*send)(void *ctx, const uint8_t ip[4], uint16_t port, const uint8_t *data, size_t len);
    void (*dns_request)(void *ctx, const char *host);       /* start resolving (no-op for dotted quads) */
    bool (*dns_idle)(void *ctx);                            /* no lookup pending */
    bool (*dns_lookup)(void *ctx, const char *host, uint8_t ip[4]); /* result of a finished lookup */
    void (*random_tid)(void *ctx, uint8_t tid[STUN_TID_LEN]);       /* required, unpredictable */
    log_fn log;               /* may be NULL */
    /* The same console, for debug text that is printed as it comes (fragments carry their own line end). May be NULL. */
    void (*print)(void *ctx, const char *text);
};

/* Completion: `ip` is NULL (and port 0) for STUN_NAT_UDP_BLOCKED and STUN_NAT_SYMMETRIC_FIREWALL.
 * The address is the mapped (external) address and port of the tested local port. */
typedef void (*stun_done_fn)(void *user, uint8_t id, unsigned nat_type, const uint8_t ip[4],
                             uint16_t port);

enum { STUN_ERR_HOST_TOO_LONG = -1, STUN_ERR_NO_SLOT = -2 };

enum stun_test {           /* firmware "outer state" */
    STUN_TEST_NONE = 0,    /* slot free */
    STUN_TEST_BINDING,     /* test I: plain request, compares mapped and local address */
    STUN_TEST_FIREWALL,    /* test II without NAT: change IP+port, answer = open internet */
    STUN_TEST_FULL_CONE,   /* test II behind NAT: change IP+port, answer = full cone */
    STUN_TEST_MAPPING,     /* test I again (to the CHANGED-ADDRESS): same mapping? */
    STUN_TEST_PORT         /* test III: change port only */
};

enum stun_step {           /* firmware "inner state" */
    STUN_STEP_IDLE = 0,    /* timed out: the slot is freed on the next tick, no callback */
    STUN_STEP_RESOLVE = 1,
    STUN_STEP_RESOLVING = 2,
    STUN_STEP_SEND = 3,
    STUN_STEP_NO_ANSWER = 4,
    STUN_STEP_ANSWER = 5,
    STUN_STEP_WAIT = 100
};

struct stun_slot {
    enum stun_test test;
    enum stun_step step;
    char host[STUN_HOST_MAX + 1];
    uint8_t server_ip[4];
    uint8_t alt_ip[4];               /* CHANGED-ADDRESS of the server for the mapping test */
    uint16_t alt_port;
    bool alt_valid;
    uint16_t local_port;
    uint8_t id;                      /* 1..STUN_MAX_REQUESTS */
    uint8_t mapped_ip[4];            /* latest mapped address */
    uint16_t mapped_port;
    uint8_t first_ip[4];             /* mapped address of test I, kept for the mapping test */
    uint16_t first_port;
    bool change_ip, change_port;     /* flags of the request being sent */
    uint16_t timer;                  /* ticks until the step is dropped */
    uint8_t resend_left;             /* ticks until the next resend */
    uint8_t resend_interval;         /* doubles on every resend */
    uint8_t tid[STUN_TID_LEN];
    stun_done_fn done;
    void *user;
    enum stun_test shown_test;       /* last "outerstate" printed for this slot */
};

struct stun_client {
    struct stun_hal hal;
    uint8_t debug_level;             /* firmware console debug level: log at >= 1 / >= 2 */
    bool socket_open;                /* the single STUN socket exists */
    struct stun_slot slots[STUN_MAX_REQUESTS];
};

void stun_client_init(struct stun_client *c, const struct stun_hal *hal, uint8_t debug_level);

/* Queue a NAT test of `local_port` against `host` (name or dotted quad, <= 32 chars).
 * Returns the request id (1..5) or STUN_ERR_*. */
int stun_client_request(struct stun_client *c, const char *host, uint16_t local_port,
                        stun_done_fn done, void *user);

/* One 100 ms step of every request. */
void stun_client_tick(struct stun_client *c);

/* A datagram arrived on the STUN socket. Ignored unless a request is waiting and the
 * transaction id matches. */
void stun_client_receive(struct stun_client *c, const uint8_t *data, size_t len);

/* ---- 3. endpoints ---- */

enum { STUN_DONE_SIP = 1, STUN_DONE_AUDIO = 2, STUN_DONE_CMD = 4, STUN_DONE_ALL = 7 };

struct stun_endpoints {
    struct stun_client *client;
    int sip_id, audio_id, cmd_id;     /* request ids, -1 = none */
    uint16_t local_sip, local_audio, local_cmd;  /* the local ports under test (settings) */
    uint8_t nat_type;                 /* last result */
    char extern_ip[STUN_HOST_MAX + 1];/* "Extern IP/Host" setting, set from the SIP test */
    uint16_t sip_port;                /* advertised ports; the owner presets them */
    uint16_t audio_port;
    uint16_t cmd_port;
    uint8_t done;                     /* STUN_DONE_* bits, 7 = finished or disabled */
};

/* Start the three tests (SIP, audio, command) from the local ports. An empty `server`
 * disables STUN: done becomes STUN_DONE_ALL and nothing is sent. */
void stun_endpoints_start(struct stun_endpoints *e, struct stun_client *c, const char *server,
                          uint16_t local_sip, uint16_t local_audio, uint16_t local_cmd);

bool stun_endpoints_done(const struct stun_endpoints *e);

#endif
