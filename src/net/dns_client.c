/* SPDX-License-Identifier: GPL-3.0-or-later */
/* DNS resolver. */
#include "net/dns_client.h"
#include "util/fmt.h"
#include "util/ipv4.h"

#include <string.h>

static bool is_digit(char ch)
{
    return ch >= '0' && ch <= '9';
}

static char lower(char ch)
{
    return (ch >= 'A' && ch <= 'Z') ? (char)(ch - 'A' + 'a') : ch;
}

static bool names_equal_nocase(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        if (lower(*a) != lower(*b))
            return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static void log_line(const struct dns_client *c, const char *line)
{
    if (c->hal.log != NULL)
        c->hal.log(c->ctx, LOG_TAG(LOG_NET, LOG_DEBUG), line);
}

static void log_tx(const struct dns_client *c, const uint8_t server[4], const struct dns_slot *s, unsigned index)
{
    if (!c->verbose || c->hal.log == NULL)
        return;
    char line[96];
    (void)fmt_snprintf(line, sizeof line, "dns: asking %u.%u.%u.%u:%u for %s (slot %u)", server[0], server[1], server[2],
                   server[3], (unsigned)DNS_PORT, s->name, index);
    log_line(c, line);
}

static bool server_address(const struct dns_client *c, uint8_t ip[4])
{
    return c->hal.server != NULL && c->hal.server(c->ctx, ip) && ip[0] != 0;
}

bool dns_name_valid(const char *name)
{
    size_t len = strlen(name);
    if (len == 0 || len > DNS_NAME_MAX)
        return false;
    size_t label = 0;
    for (size_t i = 0; i < len; ++i) {
        unsigned char ch = (unsigned char)name[i];
        if (ch <= 0x20 || ch >= 0x7f)
            return false;
        if (ch == '.') {
            if (label == 0)
                return false;
            label = 0;
        } else if (++label > DNS_LABEL_MAX) {
            return false;
        }
    }
    return label != 0;
}

size_t dns_build_query(uint8_t *out, size_t cap, uint16_t id, const char *name)
{
    if (!dns_name_valid(name))
        return 0;
    size_t need = DNS_HEADER_LEN + strlen(name) + 2 + 4;
    if (cap < need)
        return 0;
    memset(out, 0, DNS_HEADER_LEN);
    out[0] = (uint8_t)(id >> 8);
    out[1] = (uint8_t)id;
    out[2] = 0x01; /* RD */
    out[5] = 1;    /* QDCOUNT */
    size_t pos = DNS_HEADER_LEN;
    const char *p = name;
    while (*p != '\0') {
        const char *dot = strchr(p, '.');
        size_t n = dot != NULL ? (size_t)(dot - p) : strlen(p);
        out[pos++] = (uint8_t)n;
        memcpy(&out[pos], p, n);
        pos += n;
        p += n;
        if (*p == '.')
            ++p;
    }
    out[pos++] = 0;
    out[pos++] = 0; /* QTYPE A */
    out[pos++] = 1;
    out[pos++] = 0; /* QCLASS IN */
    out[pos++] = 1;
    return pos;
}

/* Skip an answer-section name (labels or a compression pointer). Returns false if it leaves the packet. */
static bool skip_name(const uint8_t *data, size_t len, size_t *pos)
{
    for (;;) {
        if (*pos >= len)
            return false;
        uint8_t b = data[*pos];
        if ((b & 0xc0) == 0xc0) {
            *pos += 2;
            return *pos <= len;
        }
        if ((b & 0xc0) != 0)
            return false;
        *pos += 1u + b;
        if (*pos > len)
            return false;
        if (b == 0)
            return true;
    }
}

enum dns_parse_result dns_parse_response(const uint8_t *data, size_t len, struct dns_response *out)
{
    if (len < DNS_HEADER_LEN || (data[2] & 0x80) == 0 || be16(&data[4]) != 1)
        return DNS_PARSE_MALFORMED;
    out->id = be16(data);
    out->rcode = data[3] & 0x0f;
    size_t answers = be16(&data[6]);

    size_t pos = DNS_HEADER_LEN;
    size_t n = 0;
    for (;;) {
        if (pos >= len)
            return DNS_PARSE_MALFORMED;
        uint8_t l = data[pos++];
        if (l == 0)
            break;
        if ((l & 0xc0) != 0 || pos + l > len || n + l + 1u >= sizeof out->qname)
            return DNS_PARSE_MALFORMED;
        if (n != 0)
            out->qname[n++] = '.';
        memcpy(&out->qname[n], &data[pos], l);
        n += l;
        pos += l;
    }
    out->qname[n] = '\0';
    if (pos + 4 > len)
        return DNS_PARSE_MALFORMED;
    pos += 4;

    if (out->rcode != 0)
        return DNS_PARSE_NO_ANSWER;
    for (size_t i = 0; i < answers; ++i) {
        if (!skip_name(data, len, &pos) || pos + 10 > len)
            return DNS_PARSE_MALFORMED;
        uint16_t type = be16(&data[pos]);
        uint16_t klass = be16(&data[pos + 2]);
        size_t rdlen = be16(&data[pos + 8]);
        pos += 10;
        if (pos + rdlen > len)
            return DNS_PARSE_MALFORMED;
        if (type == 1 && klass == 1 && rdlen == 4) {
            memcpy(out->ip, &data[pos], 4);
            return DNS_PARSE_OK;
        }
        pos += rdlen;
    }
    return DNS_PARSE_NO_ANSWER;
}

void dns_client_init(struct dns_client *c, const struct dns_hal *hal, void *ctx)
{
    memset(c, 0, sizeof *c);
    c->hal = *hal;
    c->ctx = ctx;
}

enum dns_request_result dns_client_request(struct dns_client *c, const char *name)
{
    if (is_digit(name[0])) {
        uint8_t literal[4];
        return ipv4_parse(name, literal) ? DNS_REQUEST_LITERAL : DNS_REQUEST_BAD_NAME;
    }
    /* The length is the only name check that logs, and it logs this text for it alone. The stricter checks of
     * dns_name_valid refuse silently, e.g. the empty registrar name of every boot (sip_own_host is cleared by main). */
    if (strlen(name) > DNS_NAME_MAX) {
        log_line(c, "dns: name too long, not looked up");
        return DNS_REQUEST_BAD_NAME;
    }
    if (!dns_name_valid(name))
        return DNS_REQUEST_BAD_NAME;
    uint8_t server[4];
    if (!server_address(c, server)) {
        log_line(c, "dns: no DNS server address");
        return DNS_REQUEST_NO_SERVER;
    }

    struct dns_slot *pick = NULL;
    int best_age = -1;
    for (unsigned i = 0; i < DNS_SLOT_COUNT; ++i) {
        struct dns_slot *s = &c->slot[i];
        if (strcmp(s->name, name) == 0) {
            pick = s;
            break;
        }
        if (s->state == DNS_SLOT_QUEUED || s->state == DNS_SLOT_WAITING)
            continue;
        int age = (uint8_t)(c->seq - s->stamp);
        if (age > best_age) {
            best_age = age;
            pick = s;
        }
    }
    if (pick == NULL)
        return DNS_REQUEST_BUSY;
    strcpy(pick->name, name);
    c->seq = (uint8_t)(c->seq + 1);
    pick->stamp = c->seq;
    pick->state = DNS_SLOT_QUEUED;
    return DNS_REQUEST_QUEUED;
}

bool dns_client_idle(const struct dns_client *c)
{
    for (unsigned i = 0; i < DNS_SLOT_COUNT; ++i) {
        if (c->slot[i].state == DNS_SLOT_QUEUED || c->slot[i].state == DNS_SLOT_WAITING)
            return false;
    }
    return true;
}

bool dns_client_lookup(const struct dns_client *c, const char *name, uint8_t ip[4])
{
    if (is_digit(name[0]))
        return ipv4_parse(name, ip);
    for (unsigned i = 0; i < DNS_SLOT_COUNT; ++i) {
        const struct dns_slot *s = &c->slot[i];
        if (s->state == DNS_SLOT_RESOLVED && strcmp(s->name, name) == 0) {
            memcpy(ip, s->ip, 4);
            return true;
        }
    }
    return false;
}

static void close_socket(struct dns_client *c)
{
    if (c->socket_open) {
        c->hal.close(c->ctx);
        c->socket_open = false;
    }
}

/* Transmit the query of slot `index`. Returns false if the socket could not be opened. */
static bool transmit(struct dns_client *c, unsigned index, const uint8_t server[4])
{
    if (!c->socket_open) {
        if (!c->hal.open(c->ctx)) {
            log_line(c, "dns: cannot open the UDP socket");
            return false;
        }
        c->socket_open = true;
    }
    struct dns_slot *s = &c->slot[index];
    s->salt = c->hal.random_byte != NULL ? c->hal.random_byte(c->ctx) : 0;
    uint8_t packet[DNS_QUERY_MAX];
    size_t n = dns_build_query(packet, sizeof packet, (uint16_t)(((unsigned)s->salt << 8) | index), s->name);
    if (n == 0)
        return true; /* cannot happen: names are validated on entry */
    log_tx(c, server, s, index);
    c->hal.send(c->ctx, server, DNS_PORT, packet, n);
    return true;
}

void dns_client_tick(struct dns_client *c)
{
    uint8_t server[4];
    if (!server_address(c, server)) {
        for (unsigned i = 0; i < DNS_SLOT_COUNT; ++i) {
            struct dns_slot *s = &c->slot[i];
            if (s->state == DNS_SLOT_QUEUED || s->state == DNS_SLOT_WAITING)
                s->state = DNS_SLOT_IDLE;
        }
        close_socket(c);
        return;
    }
    bool all_idle = true;
    for (unsigned i = 0; i < DNS_SLOT_COUNT; ++i) {
        struct dns_slot *s = &c->slot[i];
        if (s->state == DNS_SLOT_QUEUED) {
            s->state = DNS_SLOT_WAITING;
            s->ticks = DNS_FIRST_TIMEOUT_TICKS;
            s->retries = 0;
        } else if (s->state == DNS_SLOT_WAITING) {
            all_idle = false;
            if (--s->ticks != 0)
                continue;
            s->retries = (uint8_t)(s->retries + 1);
            if (s->retries == DNS_RETRY_LIMIT) {
                s->state = DNS_SLOT_IDLE;
                if (c->hal.log != NULL) {
                    char line[48];
                    (void)fmt_snprintf(line, sizeof line, "dns: no reply for slot %u", i);
                    c->hal.log(c->ctx, LOG_TAG(LOG_NET, LOG_WARN), line);
                }
                continue;
            }
            s->ticks = (uint8_t)(DNS_FIRST_TIMEOUT_TICKS << s->retries);
        } else {
            continue;
        }
        all_idle = false;
        if (!transmit(c, i, server))
            return;
    }
    if (all_idle)
        close_socket(c);
}

void dns_client_on_datagram(struct dns_client *c, const uint8_t src_ip[4], uint16_t src_port, const uint8_t *data,
                            size_t len)
{
    uint8_t server[4];
    if (!server_address(c, server) || memcmp(server, src_ip, 4) != 0 || src_port != DNS_PORT)
        return;
    struct dns_response r;
    enum dns_parse_result result = dns_parse_response(data, len, &r);
    if (result == DNS_PARSE_MALFORMED)
        return;
    unsigned index = r.id & 0xffu;
    if (index >= DNS_SLOT_COUNT)
        return;
    struct dns_slot *s = &c->slot[index];
    if (s->state != DNS_SLOT_WAITING || (r.id >> 8) != s->salt || !names_equal_nocase(r.qname, s->name))
        return;
    s->rcode = r.rcode;
    if (result == DNS_PARSE_OK) {
        s->state = DNS_SLOT_RESOLVED;
        memcpy(s->ip, r.ip, 4);
        if (c->verbose && c->hal.log != NULL) {
            char line[96];
            (void)fmt_snprintf(line, sizeof line, "dns: %u.%u.%u.%u:%u answered %u.%u.%u.%u (slot %u)", src_ip[0],
                           src_ip[1], src_ip[2], src_ip[3], (unsigned)src_port, r.ip[0], r.ip[1], r.ip[2], r.ip[3], index);
            c->hal.log(c->ctx, LOG_TAG(LOG_NET, LOG_DEBUG), line);
        }
    } else {
        s->state = DNS_SLOT_IDLE;
        if (c->verbose && c->hal.log != NULL) {
            char line[96];
            (void)fmt_snprintf(line, sizeof line, "dns: %u.%u.%u.%u:%u answered with error %u (slot %u)", src_ip[0], src_ip[1],
                           src_ip[2], src_ip[3], (unsigned)src_port, (unsigned)r.rcode, index);
            c->hal.log(c->ctx, LOG_TAG(LOG_NET, LOG_DEBUG), line);
        }
    }
}

bool dns_client_resolve(struct dns_client *c, const char *name, void (*pump)(void *ctx), void *pump_ctx,
                        unsigned max_pumps, uint8_t ip[4])
{
    if (c->hal.link_up != NULL && !c->hal.link_up(c->ctx))
        return false;
    enum dns_request_result r = dns_client_request(c, name);
    if (r == DNS_REQUEST_LITERAL)
        return dns_client_lookup(c, name, ip);
    if (r != DNS_REQUEST_QUEUED || pump == NULL)
        return false;
    for (unsigned i = 0; i < max_pumps && !dns_client_idle(c); ++i)
        pump(pump_ctx);
    return dns_client_idle(c) && dns_client_lookup(c, name, ip);
}
