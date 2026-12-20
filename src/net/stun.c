/* SPDX-License-Identifier: GPL-3.0-or-later */
/* STUN binding client of the RRC-1258. */
#include "net/stun.h"

#include <stdarg.h>
#include <string.h>

#include "util/md5.h"
#include "util/fmt.h"

enum { LOG_LINE_MAX = 128 };

static uint16_t get_be16(const uint8_t *p)
{
    return (uint16_t)((unsigned)p[0] << 8 | p[1]);
}

static void put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

/* ---- names ---- */

const char *stun_nat_type_name(unsigned type, char scratch[STUN_NAT_NAME_MAX])
{
    switch (type) {
    case STUN_NAT_OPEN_INTERNET: return "Open internet";
    case STUN_NAT_FULL_CONE: return "Full cone NAT";
    case STUN_NAT_PORT_RESTRICTED: return "Port-restricted cone NAT";
    case STUN_NAT_RESTRICTED_CONE: return "Restricted cone NAT";
    case STUN_NAT_UDP_BLOCKED: return "UDP blocked";
    case STUN_NAT_SYMMETRIC_FIREWALL: return "Symmetric UDP firewall";
    case STUN_NAT_SYMMETRIC: return "Symmetric NAT";
    default:
        (void)fmt_snprintf(scratch, STUN_NAT_NAME_MAX, "Unknown NAT type %u", type);
        return scratch;
    }
}

/* ---- wire ---- */

size_t stun_build_binding_request(uint8_t *out, size_t cap, const uint8_t tid[STUN_TID_LEN],
                                  bool change_ip, bool change_port)
{
    if (cap < STUN_REQUEST_MAX) {
        return 0;
    }
    const bool change = change_ip || change_port;
    put_be16(out, STUN_BINDING_REQUEST);
    put_be16(out + 2, change ? 8 : 0);
    memcpy(out + 4, tid, STUN_TID_LEN);
    if (!change) {
        return STUN_HEADER_LEN;
    }
    const uint32_t flags = (change_ip ? STUN_CHANGE_IP : 0u) | (change_port ? STUN_CHANGE_PORT : 0u);
    put_be16(out + 20, STUN_ATTR_CHANGE_REQUEST);
    put_be16(out + 22, 4);
    put_be16(out + 24, (uint16_t)(flags >> 16));
    put_be16(out + 26, (uint16_t)flags);
    return STUN_REQUEST_MAX;
}

static void parse_addr(const uint8_t *v, size_t len, struct stun_addr *a)
{
    if (len < 8) {
        return;
    }
    a->present = true;
    a->family = v[1];
    a->port = get_be16(v + 2);
    memcpy(a->ip, v + 4, 4);
}

static void parse_text(const uint8_t *v, size_t len, char *dst)
{
    if (len != 0 && len <= 12 && len % 4 == 0) {
        memcpy(dst, v, len);
        dst[len] = '\0';
    }
}

static void parse_attribute(uint16_t type, const uint8_t *v, size_t len, struct stun_response *r)
{
    switch (type) {
    case STUN_ATTR_MAPPED_ADDRESS: parse_addr(v, len, &r->mapped); break;
    case STUN_ATTR_RESPONSE_ADDRESS: parse_addr(v, len, &r->response_addr); break;
    case STUN_ATTR_SOURCE_ADDRESS: parse_addr(v, len, &r->source_addr); break;
    case STUN_ATTR_CHANGED_ADDRESS: parse_addr(v, len, &r->changed_addr); break;
    case STUN_ATTR_REFLECTED_FROM: parse_addr(v, len, &r->reflected_from); break;
    case STUN_ATTR_CHANGE_REQUEST:
        if (len >= 4) {
            r->change_ip = (v[3] & STUN_CHANGE_IP) != 0;
            r->change_port = (v[3] & STUN_CHANGE_PORT) != 0;
        }
        break;
    case STUN_ATTR_USERNAME: parse_text(v, len, r->username); break;
    case STUN_ATTR_PASSWORD: parse_text(v, len, r->password); break;
    case STUN_ATTR_MESSAGE_INTEGRITY:
        if (len <= STUN_INTEGRITY_MAX) {
            memcpy(r->integrity, v, len);
            r->integrity_len = (uint8_t)len;
        }
        break;
    case STUN_ATTR_ERROR_CODE:
        if (len >= 4) {
            r->error_class = v[2];
            r->error_number = v[3];
            const size_t n = len - 4;
            if (n != 0 && n < STUN_ERROR_TEXT_MAX && n % 4 == 0) {
                memcpy(r->error_text, v + 4, n);
                r->error_text[n] = '\0';
            }
        }
        break;
    case STUN_ATTR_UNKNOWN_ATTRIBUTES: {
        size_t n = len / 2;
        if (n > STUN_UNKNOWN_ATTR_MAX) {
            n = STUN_UNKNOWN_ATTR_MAX;
        }
        for (size_t i = 0; i < n; ++i) {
            r->unknown_attr[i] = get_be16(v + 2 * i);
        }
        r->unknown_attr_count = (uint8_t)n;
        break;
    }
    default:
        break;
    }
}

enum stun_parse_result stun_parse_response(const uint8_t *data, size_t len,
                                           struct stun_response *out)
{
    memset(out, 0, sizeof *out);
    if (len < STUN_HEADER_LEN) {
        return STUN_PARSE_TOO_SHORT;
    }
    out->msg_type = get_be16(data);
    if (out->msg_type != STUN_BINDING_RESPONSE && out->msg_type != STUN_BINDING_ERROR) {
        return STUN_PARSE_BAD_TYPE;
    }
    const size_t body = get_be16(data + 2);
    if (body > len - STUN_HEADER_LEN) {
        return STUN_PARSE_MALFORMED;
    }
    memcpy(out->tid, data + 4, STUN_TID_LEN);

    size_t off = STUN_HEADER_LEN;
    const size_t end = STUN_HEADER_LEN + body;
    while (off < end) {
        if (end - off < 4) {
            return STUN_PARSE_MALFORMED;
        }
        const uint16_t type = get_be16(data + off);
        const size_t alen = get_be16(data + off + 2);
        off += 4;
        if (alen > end - off) {
            return STUN_PARSE_MALFORMED;
        }
        if ((type & 0x8000u) == 0) {   /* comprehension-optional attributes are skipped */
            parse_attribute(type, data + off, alen, out);
        }
        off += alen;
    }
    if (out->msg_type == STUN_BINDING_ERROR) {
        return STUN_PARSE_ERROR_RESPONSE;
    }
    return (out->mapped.present && out->mapped.family == 1) ? STUN_PARSE_OK : STUN_PARSE_NO_MAPPED;
}

void stun_tid_from_counter(uint32_t counter, uint8_t tid[STUN_TID_LEN])
{
    char text[16];
    struct md5_ctx md5;
    uint8_t digest[MD5_DIGEST_LEN];
    char hex[MD5_HEX_LEN + 1];

    const int n = fmt_snprintf(text, sizeof text, "%u", (unsigned)counter);
    md5_init(&md5);
    md5_update(&md5, text, (size_t)n);
    md5_final(&md5, digest);
    md5_to_hex(digest, hex);
    memcpy(tid, hex, STUN_TID_LEN);
}

/* ---- engine ---- */

static void stun_log(const struct stun_client *c, unsigned min_level, const char *fmt, ...)
{
    if (c->hal.log == NULL || c->debug_level < min_level) {
        return;
    }
    char line[LOG_LINE_MAX];
    va_list ap;
    va_start(ap, fmt);
    (void)fmt_vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    c->hal.log(c->hal.ctx, LOG_TAG_MIN(LOG_NET, min_level), line);
}

/* "<label>" then every byte as "%02x ", then `tail`. */
static void print_hex_dump(const struct stun_client *c, unsigned min_level, const char *label, const uint8_t *d, size_t n,
                           const char *tail)
{
    if (c->hal.print == NULL || c->debug_level < min_level) {
        return;
    }
    c->hal.print(c->hal.ctx, label);
    for (size_t i = 0; i < n; ++i) {
        char byte[4];
        (void)fmt_snprintf(byte, sizeof byte, "%02x ", (unsigned)d[i]);
        c->hal.print(c->hal.ctx, byte);
    }
    c->hal.print(c->hal.ctx, tail);
}

/* Console debug text: printed as it comes, shown when the console debug level is at least `min_level`. */
static void stun_print(const struct stun_client *c, unsigned min_level, const char *fmt, ...)
{
    if (c->hal.print == NULL || c->debug_level < min_level) {
        return;
    }
    char text[LOG_LINE_MAX];
    va_list ap;
    va_start(ap, fmt);
    (void)fmt_vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    c->hal.print(c->hal.ctx, text);
}

void stun_client_init(struct stun_client *c, const struct stun_hal *hal, uint8_t debug_level)
{
    memset(c, 0, sizeof *c);
    c->hal = *hal;
    c->debug_level = debug_level;
}

int stun_client_request(struct stun_client *c, const char *host, uint16_t local_port,
                        stun_done_fn done, void *user)
{
    if (strlen(host) > STUN_HOST_MAX) {
        return STUN_ERR_HOST_TOO_LONG;
    }
    for (int i = 0; i < STUN_MAX_REQUESTS; ++i) {
        struct stun_slot *s = &c->slots[i];
        if (s->test != STUN_TEST_NONE) {
            continue;
        }
        memset(s, 0, sizeof *s);
        s->test = STUN_TEST_BINDING;
        s->step = STUN_STEP_RESOLVE;
        s->timer = STUN_STEP_TIMEOUT_TICKS;
        memcpy(s->host, host, strlen(host));
        s->local_port = local_port;
        s->id = (uint8_t)(i + 1);
        s->done = done;
        s->user = user;
        return s->id;
    }
    return STUN_ERR_NO_SLOT;
}

static bool addr_valid(const struct stun_addr *a)
{
    return a->present && a->family == 1 && a->ip[0] != 0 && a->port != 0;
}

enum send_result { SEND_OK = 0, SEND_SOCKET_EXISTS = 1, SEND_OPEN_FAILED = 2, SEND_NO_SOCKET = 3 };

/* `reuse` repeats the previous transaction (resend); otherwise a fresh socket and id. */
static enum send_result send_request(struct stun_client *c, struct stun_slot *s, bool reuse)
{
    if (reuse) {
        if (!c->socket_open) {
            return SEND_NO_SOCKET;
        }
    } else {
        if (c->socket_open) {
            return SEND_SOCKET_EXISTS;
        }
        if (!c->hal.socket_open(c->hal.ctx, s->local_port)) {
            stun_print(c, 0, "stun: cannot open the UDP socket\n");
            return SEND_OPEN_FAILED;
        }
        c->socket_open = true;
        c->hal.random_tid(c->hal.ctx, s->tid);
    }

    const bool to_alt = s->test == STUN_TEST_MAPPING && s->alt_valid;
    const uint8_t *dst = to_alt ? s->alt_ip : s->server_ip;
    const uint16_t dst_port = to_alt ? s->alt_port : (uint16_t)STUN_PORT;

    uint8_t local[4] = {0, 0, 0, 0};
    (void)c->hal.local_address(c->hal.ctx, local);
    stun_print(c, 1, "stun: local socket %u.%u.%u.%u port %u\n", local[0], local[1], local[2], local[3], s->local_port);

    uint8_t pkt[STUN_REQUEST_MAX];
    const size_t len = stun_build_binding_request(pkt, sizeof pkt, s->tid, s->change_ip, s->change_port);
    stun_print(c, 1, "stun: binding request%s%s%s\n", s->change_ip ? ", change IP" : "",
             s->change_port ? ", change port" : "", reuse ? ", resent with the same socket and ID" : "");
    print_hex_dump(c, 3, "stun: request bytes: ", pkt, len, "\n\n");
    stun_print(c, 1, "stun: sending it to %u.%u.%u.%u port %u\n", dst[0], dst[1], dst[2], dst[3], dst_port);
    /* The send result is ignored; the resend timer covers a lost datagram. */
    (void)c->hal.send(c->hal.ctx, dst, dst_port, pkt, len);
    return SEND_OK;
}

static void close_socket(struct stun_client *c)
{
    if (c->socket_open) {
        c->hal.socket_close(c->hal.ctx);
        c->socket_open = false;
    }
}

static void finish(struct stun_slot *s, unsigned nat_type, bool with_address)
{
    if (s->done != NULL) {
        s->done(s->user, s->id, nat_type, with_address ? s->mapped_ip : NULL,
                with_address ? s->mapped_port : 0);
    }
    s->test = STUN_TEST_NONE;
}

/* Enter the next test: flags, 10 s budget, and resolve again only if the server is unknown. */
static void begin_test(struct stun_slot *s, enum stun_test test, bool change_ip, bool change_port)
{
    s->test = test;
    s->change_ip = change_ip;
    s->change_port = change_port;
    s->timer = STUN_STEP_TIMEOUT_TICKS;
    s->step = s->server_ip[0] != 0 ? STUN_STEP_SEND : STUN_STEP_RESOLVE;
}

static bool mapped_equals(const struct stun_slot *s, const uint8_t ip[4], uint16_t port)
{
    return memcmp(s->mapped_ip, ip, 4) == 0 && s->mapped_port == port;
}

/* Outer state machine: decide what a finished step means. */
static void advance_test(struct stun_client *c, struct stun_slot *s)
{
    const bool answered = s->step == STUN_STEP_ANSWER;
    const bool silent = s->step == STUN_STEP_NO_ANSWER;

    if (s->step == STUN_STEP_IDLE) {
        s->test = STUN_TEST_NONE;
        return;
    }
    if (!answered && !silent) {
        return;
    }
    switch (s->test) {
    case STUN_TEST_BINDING:
        if (silent) {
            stun_print(c, 1, "stun: no reply at all, UDP is blocked\n");
            finish(s, STUN_NAT_UDP_BLOCKED, false);
            return;
        }
        {
            uint8_t local[4] = {0, 0, 0, 0};
            (void)c->hal.local_address(c->hal.ctx, local);
            if (mapped_equals(s, local, s->local_port)) {
                stun_print(c, 1, "stun: no NAT, testing for a firewall\n");
                begin_test(s, STUN_TEST_FIREWALL, true, true);
            } else {
                stun_print(c, 1, "stun: behind a NAT, finding its type\n");
                memcpy(s->first_ip, s->mapped_ip, 4);
                s->first_port = s->mapped_port;
                begin_test(s, STUN_TEST_FULL_CONE, true, true);
            }
        }
        return;
    case STUN_TEST_FIREWALL:
        if (silent) {
            stun_print(c, 1, "stun: result: symmetric UDP firewall\n");
            finish(s, STUN_NAT_SYMMETRIC_FIREWALL, false);
        } else {
            stun_print(c, 1, "stun: result: open internet\n");
            finish(s, STUN_NAT_OPEN_INTERNET, true);
        }
        return;
    case STUN_TEST_FULL_CONE:
        if (answered) {
            stun_print(c, 1, "stun: result: full cone NAT\n");
            finish(s, STUN_NAT_FULL_CONE, true);
        } else {
            stun_print(c, 1, "stun: not a full cone NAT, testing further\n");
            begin_test(s, STUN_TEST_MAPPING, false, false);
        }
        return;
    case STUN_TEST_MAPPING:
        if (silent) {
            stun_print(c, 1, "stun: result: unknown NAT type\n");
            finish(s, STUN_NAT_UNKNOWN, true);
        } else if (mapped_equals(s, s->first_ip, s->first_port)) {
            begin_test(s, STUN_TEST_PORT, false, true);
        } else {
            finish(s, STUN_NAT_SYMMETRIC, true);   /* reported before the log line */
            stun_print(c, 1, "stun: result: symmetric NAT\n");
        }
        return;
    case STUN_TEST_PORT:
        if (silent) {
            stun_print(c, 1, "stun: result: port-restricted cone NAT\n");
            finish(s, STUN_NAT_PORT_RESTRICTED, true);
        } else {
            stun_print(c, 1, "stun: result: restricted cone NAT\n");
            finish(s, STUN_NAT_RESTRICTED_CONE, true);
        }
        return;
    case STUN_TEST_NONE:
        return;
    }
}

static void handle_send_timeout(struct stun_client *c, struct stun_slot *s)
{
    stun_print(c, 2, "stun: no reply in time\n");
    s->resend_interval = (uint8_t)(s->resend_interval << 1);
    if (s->resend_interval >= STUN_RESEND_GIVE_UP) {
        stun_print(c, 2, "stun: no reply after the last resend\n");
        s->step = STUN_STEP_NO_ANSWER;
        s->timer = STUN_NO_ANSWER_TICKS;
        close_socket(c);
        return;
    }
    stun_print(c, 2, "stun: sending again, next wait %d ms\n", s->resend_interval * STUN_TICK_MS);
    if (send_request(c, s, true) == SEND_OK) {
        s->resend_left = s->resend_interval;
        s->timer = (uint16_t)(s->resend_left << 1);
    }
}

/* Inner step machine: resolve, send, wait, time out. */
static void run_step(struct stun_client *c, struct stun_slot *s)
{
    if (s->timer != 0 && --s->timer == 0) {
        if (s->step >= STUN_STEP_WAIT) {
            close_socket(c);
        }
        s->step = STUN_STEP_IDLE;
        return;
    }
    switch (s->step) {
    case STUN_STEP_RESOLVE:
        c->hal.dns_request(c->hal.ctx, s->host);
        s->step = STUN_STEP_RESOLVING;
        break;
    case STUN_STEP_RESOLVING:
        if (c->hal.dns_idle(c->hal.ctx)) {
            if (c->hal.dns_lookup(c->hal.ctx, s->host, s->server_ip)) {
                s->step = STUN_STEP_SEND;
                s->timer = STUN_STEP_TIMEOUT_TICKS;
            } else {
                c->hal.dns_request(c->hal.ctx, s->host);
            }
        }
        break;
    case STUN_STEP_SEND:
        if (c->socket_open) {
            s->timer = STUN_STEP_TIMEOUT_TICKS;   /* another test owns the socket: wait */
        } else if (send_request(c, s, false) == SEND_OK) {
            s->step = STUN_STEP_WAIT;
            s->resend_left = 1;
            s->resend_interval = 1;
        }
        break;
    case STUN_STEP_WAIT:
        if (s->resend_left != 0 && --s->resend_left == 0) {
            handle_send_timeout(c, s);
        }
        break;
    case STUN_STEP_IDLE:
    case STUN_STEP_NO_ANSWER:
    case STUN_STEP_ANSWER:
        break;
    }
}

void stun_client_tick(struct stun_client *c)
{
    for (int i = 0; i < STUN_MAX_REQUESTS; ++i) {
        struct stun_slot *s = &c->slots[i];
        if (s->test == STUN_TEST_NONE) {
            continue;
        }
        advance_test(c, s);
        if (c->debug_level != 0 && s->test != s->shown_test) {
            stun_print(c, 1, "stun: test step %d -> %d\n", (int)s->shown_test, (int)s->test);
            s->shown_test = s->test;
        }
    }
    for (int i = 0; i < STUN_MAX_REQUESTS; ++i) {
        struct stun_slot *s = &c->slots[i];
        if (s->test != STUN_TEST_NONE && s->step != STUN_STEP_IDLE) {
            run_step(c, s);
        }
    }
}

/* One line per attribute, optional ones "skipped", unknown required ones named. */
static void print_attribute_trace(const struct stun_client *c, const uint8_t *data, size_t len)
{
    const size_t end = len < STUN_HEADER_LEN + (size_t)get_be16(data + 2) ? len : STUN_HEADER_LEN + (size_t)get_be16(data + 2);

    for (size_t off = STUN_HEADER_LEN; end - off >= 4 && off < end;) {
        const uint16_t type = get_be16(data + off);
        const size_t alen = get_be16(data + off + 2);

        stun_print(c, 1, "stun: attribute 0x%x, %u bytes\n", (unsigned)type, (unsigned)alen);
        if ((type & 0x8000u) != 0) {
            stun_print(c, 1, "stun: attribute 0x%x is optional, skipped\n", (unsigned)type);
        } else if (type < STUN_ATTR_MAPPED_ADDRESS || type > STUN_ATTR_REFLECTED_FROM) {
            stun_print(c, 0, "stun: unknown required attribute %d\n", (int)type);
        }
        off += 4 + alen;
    }
}

static void print_address_line(const struct stun_client *c, const char *name, const struct stun_addr *a)
{
    stun_print(c, 1, "stun: %s address: family %x, port %u, IP %u.%u.%u.%u\n", name, (unsigned)(a->present ? a->family : 0),
               (unsigned)a->port, a->ip[0], a->ip[1], a->ip[2], a->ip[3]);
}

/* The parsed response, framed by dashes, at debug level 1. */
static void print_response_dump(const struct stun_client *c, const struct stun_response *r)
{
    static const char rule[] = "------------------------------------------------------------------\n";

    stun_print(c, 1, rule);
    print_address_line(c, "mapped", &r->mapped);
    print_address_line(c, "response", &r->response_addr);
    print_address_line(c, "changed", &r->changed_addr);
    print_address_line(c, "source", &r->source_addr);
    stun_print(c, 1, "stun: user name: %s\n", r->username);
    stun_print(c, 1, "stun: password: %s\n", r->password);
    print_hex_dump(c, 1, "stun: message integrity: ", r->integrity, STUN_INTEGRITY_MAX, "\n");
    print_address_line(c, "reflected-from", &r->reflected_from);
    stun_print(c, 1, "stun: change IP flag: %d\n", r->change_ip ? 1 : 0);
    stun_print(c, 1, "stun: change port flag: %d\n", r->change_port ? 1 : 0);
    stun_print(c, 1, "stun: error class: %d\n", (int)r->error_class);
    stun_print(c, 1, "stun: error number: %d\n", (int)r->error_number);
    stun_print(c, 1, "stun: error text: %s\n", r->error_text);
    if (c->hal.print != NULL && c->debug_level >= 1) {
        c->hal.print(c->hal.ctx, "stun: unknown attributes: ");
        for (int i = 0; i < STUN_UNKNOWN_ATTR_MAX; ++i) {
            char word[8];
            (void)fmt_snprintf(word, sizeof word, "%02x ", (unsigned)r->unknown_attr[i]);
            c->hal.print(c->hal.ctx, word);
        }
        c->hal.print(c->hal.ctx, "\n");
    }
    stun_print(c, 1, rule);
}

void stun_client_receive(struct stun_client *c, const uint8_t *data, size_t len)
{
    struct stun_response r;
    const enum stun_parse_result res = stun_parse_response(data, len, &r);

    if (res == STUN_PARSE_TOO_SHORT) {
        stun_print(c, 0, "stun: reply too short (%u bytes)\n", (unsigned)len);
        return;
    }
    print_hex_dump(c, 3, "stun: received bytes: ", data, len, "\n");
    stun_print(c, 1, "stun: received message type %04x, length %u\n", get_be16(data), (unsigned)get_be16(data + 2));
    if (res == STUN_PARSE_BAD_TYPE) {
        stun_print(c, 0, "stun: unexpected message type %04x\n", (unsigned)get_be16(data));
        return;
    }
    print_attribute_trace(c, data, len);
    if (res == STUN_PARSE_ERROR_RESPONSE) {
        return;
    }
    print_response_dump(c, &r);
    if (res != STUN_PARSE_OK) {
        return;
    }
    for (int i = 0; i < STUN_MAX_REQUESTS; ++i) {
        struct stun_slot *s = &c->slots[i];
        if (s->test == STUN_TEST_NONE || s->step != STUN_STEP_WAIT ||
            memcmp(s->tid, r.tid, STUN_TID_LEN) != 0) {
            continue;
        }
        memcpy(s->mapped_ip, r.mapped.ip, 4);
        s->mapped_port = r.mapped.port;
        if (s->test == STUN_TEST_BINDING) {
            s->alt_valid = addr_valid(&r.changed_addr);
            if (s->alt_valid) {
                memcpy(s->alt_ip, r.changed_addr.ip, 4);
                s->alt_port = r.changed_addr.port;
            }
        }
        s->step = STUN_STEP_ANSWER;
        close_socket(c);
        return;
    }
}

/* ---- endpoints ---- */

static void endpoints_result(void *user, uint8_t id, unsigned nat_type, const uint8_t ip[4],
                             uint16_t port)
{
    struct stun_endpoints *e = user;
    const struct stun_client *c = e->client;
    char scratch[STUN_NAT_NAME_MAX];
    const char *name = stun_nat_type_name(nat_type, scratch);

    if ((int)id != e->sip_id && (int)id != e->audio_id && (int)id != e->cmd_id) {
        stun_log(c, 0, "stun: result for unknown request %d", id);
        return;
    }
    e->nat_type = (uint8_t)nat_type;
    if (nat_type >= STUN_NAT_UNUSABLE_FROM || ip == NULL) {
        stun_log(c, 0, "stun: UDP cannot pass this NAT (%s)", name);
        return;
    }
    if ((int)id == e->sip_id) {
        (void)fmt_snprintf(e->extern_ip, sizeof e->extern_ip, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
        stun_log(c, 0, "stun: SIP: NAT type %s, external address %s port %u, local port %u",
                 name, e->extern_ip, port, e->local_sip);
        e->sip_port = port;
        e->done |= STUN_DONE_SIP;
    } else if ((int)id == e->audio_id) {
        stun_log(c, 0, "stun: audio: external port %u, local port %u", port, e->local_audio);
        e->audio_port = port;
        e->done |= STUN_DONE_AUDIO;
    } else {
        stun_log(c, 0, "stun: UDP commands: external port %u, local port %u", port, e->local_cmd);
        e->cmd_port = port;
        e->done |= STUN_DONE_CMD;
    }
}

static int queue_test(struct stun_endpoints *e, const char *server, uint16_t local_port)
{
    const int id = stun_client_request(e->client, server, local_port, endpoints_result, e);
    if (id >= 0) {
        stun_log(e->client, 0, "stun: test for local port %u queued as request %d", local_port, id);
    } else {
        stun_log(e->client, 0, "stun: cannot queue a test for local port %u (error %d)", local_port, id);
    }
    return id;
}

void stun_endpoints_start(struct stun_endpoints *e, struct stun_client *c, const char *server,
                          uint16_t local_sip, uint16_t local_audio, uint16_t local_cmd)
{
    e->client = c;
    e->sip_id = e->audio_id = e->cmd_id = -1;
    e->local_sip = local_sip;
    e->local_audio = local_audio;
    e->local_cmd = local_cmd;
    if (server[0] == '\0') {
        e->done |= STUN_DONE_ALL;
        return;
    }
    e->sip_id = queue_test(e, server, local_sip);
    e->audio_id = queue_test(e, server, local_audio);
    e->cmd_id = queue_test(e, server, local_cmd);
}

bool stun_endpoints_done(const struct stun_endpoints *e)
{
    return e->done == STUN_DONE_ALL;
}
