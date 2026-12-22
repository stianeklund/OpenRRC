/* SPDX-License-Identifier: GPL-3.0-or-later */
/* DynDNS / HTTP "what's my IP" and update client. Drives a single `tcp_client` connection,
 * serially, for two legs: checking the external IP, then (if it changed) telling the DynDNS provider. */
#ifndef RRC_NET_DYNDNS_H
#define RRC_NET_DYNDNS_H

#include <stdbool.h>
#include <stdint.h>

#include "tcp_client.h"

enum {
    DYNDNS_REQUEST_MAX = 0x1fe,   /* 510 bytes; requests over this are rejected */
    DYNDNS_HOST_MAX = 33,         /* 32 chars + NUL */
    DYNDNS_CRED_MAX = 65,         /* base64("user:pass"), 64 chars + NUL */
    DYNDNS_MIN_CHECK_TICKS = 600, /* floor: 10 minutes at the 1 s tick */
    DYNDNS_FIRST_CHECK_TICKS = 90, /* the prescaler's start value: the first check comes 90 ticks after boot */
    DYNDNS_RETRY_TICKS = 10,      /* prescaler after a failure */
    DYNDNS_MAX_INTERVAL_MIN = 0xa8bf,
};

/* Client states. The numbering is fixed and has a gap at 9. */
enum dyndns_state {
    DYNDNS_IDLE = 0,
    DYNDNS_LOOKUP_OWN = 1,
    DYNDNS_LOOKUP_CHECK = 2,
    DYNDNS_CHECK_CONNECT = 3,
    DYNDNS_CHECK_CONNECTING = 4,
    DYNDNS_CHECK_WAIT_SENT = 5,
    DYNDNS_CHECK_WAIT_ANSWER = 6,
    DYNDNS_CHECK_CLOSE = 7,
    DYNDNS_CHECK_ABORT = 8,
    DYNDNS_LOOKUP_PROVIDER = 10,
    DYNDNS_UPDATE_CONNECT = 11,
    DYNDNS_UPDATE_CONNECTING = 12,
    DYNDNS_UPDATE_WAIT_ANSWER = 13,
    DYNDNS_UPDATE_WAIT_SENT = 14,
    DYNDNS_UPDATE_CLOSE = 15,
    DYNDNS_UPDATE_ABORT = 16
};

enum dyndns_error {
    DYNDNS_ERR_NONE = 0,
    DYNDNS_ERR_NO_UPDATE_NEEDED = 1,   /* also what a successful update leaves: the status page shows it as OK */
    DYNDNS_ERR_CONFIG_REJECTED = 2,
    DYNDNS_ERR_BUILD_REQUEST_FAILED = 3,
    DYNDNS_ERR_OWN_DNS_TIMEOUT = 4,
    DYNDNS_ERR_CHECK_DNS_TIMEOUT = 5,
    DYNDNS_ERR_NO_PCB = 6,
    DYNDNS_ERR_CONNECT_FAILED = 7,
    DYNDNS_ERR_WRITE_FAILED = 8,
    DYNDNS_ERR_CONNECT_TIMEOUT = 9,
    DYNDNS_ERR_SEND_TIMEOUT = 10,
    DYNDNS_ERR_UPDATE_DNS_FAILED = 11,
    DYNDNS_ERR_ANSWER_TIMEOUT = 12,
    DYNDNS_ERR_PROVIDER_DNS_TIMEOUT = 0xd,
    DYNDNS_ERR_PROVIDER_NO_PCB = 0xe,
    DYNDNS_ERR_PROVIDER_CONNECT_FAILED = 0xf,
    DYNDNS_ERR_PROVIDER_WRITE_FAILED = 0x10,
    DYNDNS_ERR_PROVIDER_CONNECT_TIMEOUT = 0x11,
    DYNDNS_ERR_PROVIDER_SEND_TIMEOUT = 0x12,
    DYNDNS_ERR_PROVIDER_PARSE_FAILED = 0x13,
    DYNDNS_ERR_PROVIDER_RECV_TIMEOUT = 0x14,
    DYNDNS_ERR_CLOSE_FAILED = 0x15,
    DYNDNS_ERR_ABORTED = 0x16
};

/* The provider's answer to a refused update, by meaning. */
enum dyndns_refusal { DYNDNS_REFUSED_OTHER = 0, DYNDNS_REFUSED_LOGIN, DYNDNS_REFUSED_HOST, DYNDNS_REFUSED_BLOCKED };

struct dyndns_config {
    /* The unit's own registered DynDNS hostname. Resolved first (state LOOKUP_OWN) to learn what
     * IP it currently publishes, and reused verbatim as the `hostname=` query parameter of the update GET. */
    char hostname[DYNDNS_HOST_MAX];
    /* The external-IP-checking service. Resolved next (state LOOKUP_CHECK) to get a connect target, and sent as
     * the Host header of the plain "GET /" check request. */
    char ip_check_host[DYNDNS_HOST_MAX];
    /* The DynDNS provider itself. Resolved and connected to only for the update leg, and sent as the Host
     * header of the update GET. */
    char dyndns_update_host[DYNDNS_HOST_MAX];
    char username[DYNDNS_HOST_MAX];
    char password[DYNDNS_HOST_MAX];
    uint16_t check_interval_minutes;
    bool manual_host; /* settings "DDNS Host name" == manual: tolerate an own-IP DNS timeout */
};

struct dyndns_hal {
    void *ctx;
    void (*dns_submit)(void *ctx, const char *hostname);
    bool (*dns_idle)(void *ctx);                                         /* the resolver can answer */
    bool (*dns_lookup)(void *ctx, const char *hostname, uint8_t ip[4]);
    bool (*control_panel)(void *ctx);                                    /* settings CtrlPanel: a control panel never runs this */
    /* The settings as they stand: read every tick for the interval, whole when the loader runs. */
    void (*settings)(void *ctx, struct dyndns_config *out);
    uint8_t (*debug_level)(void *ctx);
    void (*print)(void *ctx, const char *text);                          /* console debug text, printed as it comes */
    void (*on_external_ip)(void *ctx, const char *ip_text);              /* stores the "Extern IP/Host" setting, may be NULL */
};

struct dyndns {
    struct dyndns_hal hal;
    struct tcp_client tcp;
    struct dyndns_config cfg;
    bool loaded;           /* the loader accepted the settings */
    uint8_t refusal;       /* enum dyndns_refusal: why the provider refused the last update */
    uint8_t prev_error;    /* last_error of the check before the running one, for dyndns_status_text */
    uint32_t prescaler;    /* ticks until the next check */
    uint32_t reload;       /* what the prescaler is reloaded with */
    int32_t timer;         /* ticks left for the current wait; stops at -1 */
    char credentials_b64[DYNDNS_CRED_MAX];
    uint8_t own_ip[4], dyndns_check_ip[4], provider_ip[4];
    uint32_t external_ip;  /* network byte order, from the last own-IP-check answer */
    char external_ip_text[16];
    enum dyndns_state state;
    enum dyndns_error last_error;
    uint8_t connect_retries;
    char request[DYNDNS_REQUEST_MAX + 1];
    size_t request_len;
    void (*done_callback)(void *ctx);
    void *done_ctx;
};

void dyndns_init(struct dyndns *d, const struct dyndns_hal *hal, const struct tcp_client_hal *tcp_hal);

void dyndns_register_done_callback(struct dyndns *d, void (*cb)(void *ctx), void *ctx);
enum dyndns_error dyndns_last_error(const struct dyndns *d);

/* Formats the `/latestDynDNSMsg` status text ("Own IP/DDNS IP/CHK IP" when `manual_host`,
 * then "Last reply:" and the verbatim last raw HTTP reply). Returns the formatted length. */
size_t dyndns_describe_status(const struct dyndns *d, char *buf, size_t cap);

/* The state in one plain sentence for the Dynamic DNS page: starts with "OK" or "Error" when a result is known. While a new
 * check runs it still gives the result of the one before. Host names in it come from the settings: escape for HTML. */
void dyndns_status_text(const struct dyndns *d, char *buf, size_t cap);

/* One tick of the state machine, once per second. */
void dyndns_tick(struct dyndns *d);

/* Request builders. The lines end in CR LF. Returns
 * false (and a zero length) if the request would exceed DYNDNS_REQUEST_MAX. */
bool dyndns_build_check_request(const char *host, char *out, size_t cap, size_t *out_len);
bool dyndns_build_update_request(const char *hostname, const char *host, const char *creds_b64,
                                  char *out, size_t cap, size_t *out_len);

/* Response parsers. */
bool dyndns_parse_check_answer(const char *reply, uint32_t *ip_out /* network byte order */);
bool dyndns_parse_update_answer(const char *reply);

#endif
