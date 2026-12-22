/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "dyndns.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "util/firmware_version.h"
#include "util/fmt.h"
#include "util/ipv4.h"
#include "util/text_find.h"

static const char B64_ALPHABET[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* Local base64 encoder: separate implementation from
 * src/util/base64_names.c's decoder, used only for this module's Basic-auth header. */
static size_t dyndns_base64_encode(const uint8_t *src, size_t len, char *out, size_t cap)
{
    size_t o = 0;
    size_t i = 0;
    for (; i + 3 <= len; i += 3) {
        if (o + 4 >= cap) return (size_t)-1;
        out[o++] = B64_ALPHABET[src[i] >> 2];
        out[o++] = B64_ALPHABET[((src[i] & 3) << 4) | (src[i + 1] >> 4)];
        out[o++] = B64_ALPHABET[((src[i + 1] & 0xf) << 2) | (src[i + 2] >> 6)];
        out[o++] = B64_ALPHABET[src[i + 2] & 0x3f];
    }
    size_t rem = len - i;
    if (rem) {
        if (o + 4 >= cap) return (size_t)-1;
        uint8_t b[3] = {0, 0, 0};
        for (size_t k = 0; k < rem; ++k) b[k] = src[i + k];
        out[o++] = B64_ALPHABET[b[0] >> 2];
        out[o++] = B64_ALPHABET[((b[0] & 3) << 4) | (b[1] >> 4)];
        out[o++] = (rem != 1) ? B64_ALPHABET[(b[1] & 0xf) << 2 | (b[2] >> 6)] : '=';
        out[o++] = '=';
    }
    if (o >= cap) return (size_t)-1;
    out[o] = '\0';
    return o;
}

/* OpenRRC deviation: the client names itself ("company - device - version", as the dyndns.org update API asks), instead of
 * the vendor product string v2.95 sends. */
#define USER_AGENT_FMT "User-Agent: OpenRRC - RRC-1258 - %u.%u"

bool dyndns_build_check_request(const char *host, char *out, size_t cap, size_t *out_len)
{
    /* The lines go out as CR LF. */
    int n = fmt_snprintf(out, cap, "GET / HTTP/1.0\r\nHost: %s\r\n" USER_AGENT_FMT "\r\n\r\n", host,
                         (unsigned)FIRMWARE_VERSION_MAJOR, (unsigned)FIRMWARE_VERSION_MINOR);
    if (n < 0 || (size_t)n > DYNDNS_REQUEST_MAX || (size_t)n >= cap) {
        if (out_len) *out_len = 0;
        return false;
    }
    if (out_len) *out_len = (size_t)n;
    return true;
}

bool dyndns_build_update_request(const char *hostname, const char *host, const char *creds_b64,
                                  char *out, size_t cap, size_t *out_len)
{
    int n = fmt_snprintf(out, cap, "GET /nic/update?hostname=%s HTTP/1.0\r\nHost: %s\r\nAuthorization: Basic %s \r\n" USER_AGENT_FMT "\r\n\r\n",
                      hostname, host, creds_b64, (unsigned)FIRMWARE_VERSION_MAJOR, (unsigned)FIRMWARE_VERSION_MINOR);
    if (n < 0 || (size_t)n > DYNDNS_REQUEST_MAX || (size_t)n >= cap) {
        if (out_len) *out_len = 0;
        return false;
    }
    if (out_len) *out_len = (size_t)n;
    return true;
}

static uint32_t word_of(const uint8_t ip[4])
{
    return (uint32_t)ip[0] | (uint32_t)ip[1] << 8 | (uint32_t)ip[2] << 16 | (uint32_t)ip[3] << 24;
}

/* ---- console text ----
 * Debug levels: 0 errors and results, 1 setup, 2 steps, 3 detail (requests and replies). OpenRRC deviation: the wording is
 * OpenRRC's own, and no level prints the account name, the password or the Authorization header (v2.95 prints them at 3). */

static void ip_text(char out[16], const uint8_t ip[4])
{
    (void)fmt_snprintf(out, 16, "%u.%u.%u.%u", (unsigned)ip[0], (unsigned)ip[1], (unsigned)ip[2], (unsigned)ip[3]);
}

static void dprint(const struct dyndns *d, unsigned min_level, const char *fmt, ...)
{
    char text[DYNDNS_REQUEST_MAX + 40];
    va_list ap;

    if (d->hal.print == NULL || (d->hal.debug_level != NULL ? d->hal.debug_level(d->hal.ctx) : 0u) < min_level)
        return;
    va_start(ap, fmt);
    (void)fmt_vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    d->hal.print(d->hal.ctx, text);
}

/* ---- response parsers ---- */

static bool check_http_head(const struct dyndns *d, char *reply, char **body)
{
    char *p;

    p = text_find(reply, "HTTP/");
    if (p == NULL) {
        dprint(d, 3, "dyndns: reply has no HTTP status line\n");
        return false;
    }
    p = text_find(p, "\r\n\r\n");
    if (p == NULL) {
        dprint(d, 3, "dyndns: reply has no body\n");
        return false;
    }
    *body = p + 4;
    return true;
}

/* The address after "Current IP Address:"; the reply is cut at "</body>" on the way. */
static bool parse_check_answer(struct dyndns *d, char *reply)
{
    char *body;
    char *marker;
    char *end;
    uint8_t ip[4];

    if (!check_http_head(d, reply, &body)) return false;
    marker = text_find(body, "Current IP Address:");
    if (marker == NULL) {
        dprint(d, 3, "dyndns: reply has no \"Current IP Address\"\n");
        return false;
    }
    end = text_find(marker, "</body>");
    if (end != NULL) *end = '\0';
    /* Like v2.95, any separator between the four numbers is accepted and nothing after the fourth is checked. OpenRRC
     * deliberately differs on odd values: a number above 255 is refused, where v2.95 took 32768..65535 and multiples of
     * 65536 and kept the low byte. */
    if (!ipv4_parse_loose(marker + 20, ip)) {
        dprint(d, 3, "dyndns: no address after \"Current IP Address\"\n");
        return false;
    }
    d->external_ip = word_of(ip);
    return true;
}

static bool parse_update_answer(const struct dyndns *d, char *reply)
{
    char *body;

    if (!check_http_head(d, reply, &body)) return false;
    /* OpenRRC deviation: DynDNS2's "nochg" is successful as well as "good". */
    while (*body == ' ' || *body == '\r' || *body == '\n') ++body;
    if (strncmp(body, "nochg", 5) == 0 && (body[5] == '\0' || body[5] <= ' ')) return true;
    if (text_find(body, "good") == NULL) {
        /* the provider's answer code (badauth, nohost, ...): its first word */
        char code[16];
        size_t n = 0;

        while (*body == ' ' || *body == '\r' || *body == '\n') ++body;
        while (n + 1 < sizeof code && body[n] > ' ') {
            code[n] = body[n];
            ++n;
        }
        code[n] = '\0';
        dprint(d, 0, "dyndns: update refused: %s\n", n != 0 ? code : "(empty reply)");
        return false;
    }
    return true;
}

bool dyndns_parse_check_answer(const char *reply, uint32_t *ip_out)
{
    struct dyndns quiet;
    char copy[TCP_CLIENT_RECV_MAX + 1];

    memset(&quiet, 0, sizeof quiet);
    fmt_snprintf(copy, sizeof copy, "%s", reply);
    if (!parse_check_answer(&quiet, copy)) return false;
    if (ip_out) *ip_out = quiet.external_ip;
    return true;
}

bool dyndns_parse_update_answer(const char *reply)
{
    struct dyndns quiet;
    char copy[TCP_CLIENT_RECV_MAX + 1];

    memset(&quiet, 0, sizeof quiet);
    fmt_snprintf(copy, sizeof copy, "%s", reply);
    return parse_update_answer(&quiet, copy);
}

void dyndns_init(struct dyndns *d, const struct dyndns_hal *hal, const struct tcp_client_hal *tcp_hal)
{
    memset(d, 0, sizeof(*d));
    d->hal = *hal;
    tcp_client_init(&d->tcp, tcp_hal);
    d->prescaler = DYNDNS_FIRST_CHECK_TICKS;
    d->reload = DYNDNS_MIN_CHECK_TICKS;
    d->timer = -1;
    d->state = DYNDNS_IDLE;
}

static bool len_ok(const char *s) { size_t n = strlen(s); return n >= 4 && n <= 32; }

/* "user:password" for the Basic credentials. A DuckDNS token (a UUID, 36 characters) is stored without its hyphens, because the
 * password field of the settings image holds 32: they are put back here. */
static void put_userpass(char *out, size_t cap, const struct dyndns_config *cfg)
{
    const char *p = cfg->password;

    if (text_find(cfg->dyndns_update_host, "duckdns.org") != NULL && strlen(p) == 32 && strspn(p, "0123456789abcdefABCDEF") == 32)
        (void)fmt_snprintf(out, cap, "%s:%.8s-%.4s-%.4s-%.4s-%s", cfg->username, p, p + 8, p + 12, p + 16, p + 20);
    else
        (void)fmt_snprintf(out, cap, "%s:%s", cfg->username, p);
}

/* Validates the settings and prepares the check interval and the Basic credentials. */
static bool load_config(struct dyndns *d, const struct dyndns_config *now)
{
    char userpass[DYNDNS_HOST_MAX * 2 + 4];   /* 4: the hyphens of a DuckDNS token */
    struct dyndns_config *cfg = &d->cfg;

    *cfg = *now;
    if (!len_ok(cfg->dyndns_update_host)) {
        dprint(d, 1, "dyndns: not started: the update host needs 4 to 32 characters (has %u)\n",
               (unsigned)strlen(cfg->dyndns_update_host));
        return false;
    }
    if (!len_ok(cfg->ip_check_host)) {
        dprint(d, 1, "dyndns: not started: the check host needs 4 to 32 characters (has %u)\n",
               (unsigned)strlen(cfg->ip_check_host));
        return false;
    }
    if (!len_ok(cfg->hostname)) {
        dprint(d, 1, "dyndns: not started: the host name needs 4 to 32 characters (has %u)\n", (unsigned)strlen(cfg->hostname));
        return false;
    }
    if (cfg->check_interval_minutes < 1 || cfg->check_interval_minutes > DYNDNS_MAX_INTERVAL_MIN) {
        dprint(d, 1, "dyndns: not started: check interval %u min is outside 1 to %u\n", (unsigned)cfg->check_interval_minutes,
               (unsigned)DYNDNS_MAX_INTERVAL_MIN);
        return false;
    }
    {
        const uint32_t ticks = (uint32_t)cfg->check_interval_minutes * 60u;

        d->reload = ticks - 1u <= 0x256u ? DYNDNS_MIN_CHECK_TICKS : ticks;
    }
    put_userpass(userpass, sizeof userpass, cfg);
    if (dyndns_base64_encode((const uint8_t *)userpass, strlen(userpass), d->credentials_b64, 0x40) == (size_t)-1) {
        dprint(d, 1, "dyndns: not started: user name and password are too long\n");
        return false;
    }
    dprint(d, 1, "dyndns: started for %s, check every %u min\n", cfg->hostname, (unsigned)cfg->check_interval_minutes);
    return true;
}

void dyndns_register_done_callback(struct dyndns *d, void (*cb)(void *ctx), void *ctx)
{
    d->done_callback = cb;
    d->done_ctx = ctx;
}

enum dyndns_error dyndns_last_error(const struct dyndns *d) { return d->last_error; }

size_t dyndns_describe_status(const struct dyndns *d, char *buf, size_t cap)
{
    size_t n = 0;
    buf[0] = '\0';
    if (d->cfg.manual_host) {
        n += (size_t)fmt_snprintf(buf + n, n < cap ? cap - n : 0, "Own IP: %u.%u.%u.%u\r\n",
                               d->own_ip[0], d->own_ip[1], d->own_ip[2], d->own_ip[3]);
        n += (size_t)fmt_snprintf(buf + n, n < cap ? cap - n : 0, "DDNS IP: %u.%u.%u.%u\r\n",
                               d->dyndns_check_ip[0], d->dyndns_check_ip[1], d->dyndns_check_ip[2], d->dyndns_check_ip[3]);
        n += (size_t)fmt_snprintf(buf + n, n < cap ? cap - n : 0, "CHK IP: %u.%u.%u.%u\r\n",
                               d->provider_ip[0], d->provider_ip[1], d->provider_ip[2], d->provider_ip[3]);
    }
    n += (size_t)fmt_snprintf(buf + n, n < cap ? cap - n : 0, "\nLast reply:\n\n%s", tcp_client_reply(&d->tcp));
    return n;
}


void dyndns_status_text(const struct dyndns *d, char *buf, size_t cap)
{
    const enum dyndns_error err = d->last_error != DYNDNS_ERR_NONE ? d->last_error : (enum dyndns_error)d->prev_error;
    const char *host = d->cfg.hostname, *check = d->cfg.ip_check_host, *update = d->cfg.dyndns_update_host;
    const char *why;

    if (!d->loaded) {
        struct dyndns_config now;

        d->hal.settings(d->hal.ctx, &now);
        if (now.check_interval_minutes == 0)
            (void)fmt_snprintf(buf, cap, "Off");
        else if (err == DYNDNS_ERR_NONE)
            (void)fmt_snprintf(buf, cap, "Not checked yet. The first check comes in %u seconds.", (unsigned)d->prescaler);
        else
            (void)fmt_snprintf(buf, cap, "Error: not started. Fill in the servers and the host name.");
        return;
    }
    switch (err) {
    case DYNDNS_ERR_NONE:
        (void)fmt_snprintf(buf, cap, "Checking now");
        break;
    case DYNDNS_ERR_NO_UPDATE_NEEDED:
        (void)fmt_snprintf(buf, cap, "OK: %s is at %s. Next check in %u min.", host, d->external_ip_text,
                           (unsigned)(d->prescaler / 60u + 1u));
        break;
    case DYNDNS_ERR_PROVIDER_PARSE_FAILED:
        why = d->refusal == DYNDNS_REFUSED_LOGIN     ? "the user name or password"
              : d->refusal == DYNDNS_REFUSED_HOST    ? "the host name"
              : d->refusal == DYNDNS_REFUSED_BLOCKED ? "the update: the host name is blocked for abuse"
                                                     : "the update";
        (void)fmt_snprintf(buf, cap, "Error: %s refused %s. Next try in %u min.", update, why,
                           (unsigned)(d->prescaler / 60u + 1u));
        break;
    case DYNDNS_ERR_OWN_DNS_TIMEOUT:
    case DYNDNS_ERR_CHECK_DNS_TIMEOUT:
    case DYNDNS_ERR_PROVIDER_DNS_TIMEOUT:
        (void)fmt_snprintf(buf, cap, "Error: no DNS entry found for %s.",
                           err == DYNDNS_ERR_OWN_DNS_TIMEOUT ? host : err == DYNDNS_ERR_CHECK_DNS_TIMEOUT ? check : update);
        break;
    case DYNDNS_ERR_CONNECT_FAILED:
    case DYNDNS_ERR_WRITE_FAILED:
    case DYNDNS_ERR_CONNECT_TIMEOUT:
    case DYNDNS_ERR_SEND_TIMEOUT:
    case DYNDNS_ERR_ANSWER_TIMEOUT:
        (void)fmt_snprintf(buf, cap, "Error: no usable answer from %s.", check);
        break;
    case DYNDNS_ERR_PROVIDER_CONNECT_FAILED:
    case DYNDNS_ERR_PROVIDER_WRITE_FAILED:
    case DYNDNS_ERR_PROVIDER_CONNECT_TIMEOUT:
    case DYNDNS_ERR_PROVIDER_SEND_TIMEOUT:
    case DYNDNS_ERR_PROVIDER_RECV_TIMEOUT:
        (void)fmt_snprintf(buf, cap, "Error: no answer from %s.", update);
        break;
    default:
        (void)fmt_snprintf(buf, cap, "Error: the last check failed (code %u).", (unsigned)err);
        break;
    }
}

static void goto_state(struct dyndns *d, enum dyndns_state st, int32_t timeout_ticks)
{
    d->state = st;
    d->timer = timeout_ticks;
}

/* An error other than a refused update: the module waits `DYNDNS_RETRY_TICKS` before it starts over. */
static void fail(struct dyndns *d, enum dyndns_state next, enum dyndns_error err)
{
    d->state = next;
    d->last_error = err;
    d->prescaler = DYNDNS_RETRY_TICKS;
}

/* Resolver step shared by the three lookup states: the address, or a resubmit while time is left, or neither. */
enum lookup { LOOKUP_IDLE, LOOKUP_FOUND, LOOKUP_RETRY, LOOKUP_TIMEOUT };

static enum lookup resolve(struct dyndns *d, const char *host, uint8_t ip[4])
{
    if (!d->hal.dns_idle(d->hal.ctx)) return LOOKUP_IDLE;
    if (d->hal.dns_lookup(d->hal.ctx, host, ip)) return LOOKUP_FOUND;
    if (d->timer != 0) {
        d->hal.dns_submit(d->hal.ctx, host);
        return LOOKUP_RETRY;
    }
    return LOOKUP_TIMEOUT;
}

static void start_check(struct dyndns *d)
{
    dprint(d, 0, "dyndns: checking the external address\n");
    if (d->last_error != DYNDNS_ERR_NONE)
        d->prev_error = (uint8_t)d->last_error;
    d->last_error = DYNDNS_ERR_NONE;
    if (!dyndns_build_check_request(d->cfg.ip_check_host, d->request, sizeof d->request, &d->request_len)) {
        dprint(d, 0, "dyndns: cannot build the check request\n");
        d->state = DYNDNS_IDLE;
        d->last_error = DYNDNS_ERR_BUILD_REQUEST_FAILED;
        d->prescaler = DYNDNS_RETRY_TICKS;
        return;
    }
    tcp_client_expect_sent(&d->tcp, d->request_len);
    dprint(d, 3, "dyndns: check request:\n%s", d->request);   /* no credentials in this one */
    dprint(d, 2, "dyndns: looking up %s\n", d->cfg.hostname);
    d->hal.dns_submit(d->hal.ctx, d->cfg.hostname);
    goto_state(d, DYNDNS_LOOKUP_OWN, 30);
}

static void tick_idle(struct dyndns *d, const struct dyndns_config *now)
{
    if (d->prescaler != 0) {
        --d->prescaler;
        return;
    }
    d->prescaler = d->reload;
    if (!d->loaded) {
        if (!load_config(d, now)) {
            d->last_error = DYNDNS_ERR_CONFIG_REJECTED;
            d->prescaler = DYNDNS_RETRY_TICKS;
            return;
        }
        d->loaded = true;
        d->prescaler = d->reload;
    }
    dprint(d, 3, "dyndns: next check in %u s\n", (unsigned)d->prescaler);
    start_check(d);
}

/* The connect legs share their shape; `check` selects the first (external IP) leg. */
static void tick_connect(struct dyndns *d, bool check)
{
    const uint8_t *ip = check ? d->dyndns_check_ip : d->provider_ip;
    const char *host = check ? d->cfg.ip_check_host : d->cfg.dyndns_update_host;
    char addr[16];

    if (!tcp_client_open(&d->tcp)) {
        dprint(d, check ? 0 : 3, "dyndns: no free TCP connection\n");
        fail(d, DYNDNS_IDLE, check ? DYNDNS_ERR_NO_PCB : DYNDNS_ERR_PROVIDER_NO_PCB);
        return;
    }
    ip_text(addr, ip);
    if (check) dprint(d, 2, "dyndns: connecting to %s (%s:80)\n", host, addr);
    if (tcp_client_connect_open(&d->tcp, ip, 80) != 0) {
        if (check) {
            dprint(d, 0, "dyndns: cannot connect to %s\n", host);
            fail(d, DYNDNS_IDLE, DYNDNS_ERR_CONNECT_FAILED);
        } else {
            dprint(d, 0, "dyndns: cannot connect to %s, attempt %u of 2\n", host, d->connect_retries - 1u != 0 ? 1u : 2u);
            --d->connect_retries;
            if (d->connect_retries == 0) fail(d, DYNDNS_IDLE, DYNDNS_ERR_PROVIDER_CONNECT_FAILED);
        }
        return;
    }
    if (!check) d->connect_retries = 0;
    goto_state(d, check ? DYNDNS_CHECK_CONNECTING : DYNDNS_UPDATE_CONNECTING, 30);
}

static void tick_connecting(struct dyndns *d, bool check)
{
    const char *host = check ? d->cfg.ip_check_host : d->cfg.dyndns_update_host;

    if (tcp_client_connected(&d->tcp)) {
        if (tcp_client_write(&d->tcp, (const uint8_t *)d->request, d->request_len) != 0) {
            dprint(d, 0, "dyndns: cannot send the request to %s\n", host);
            fail(d, DYNDNS_UPDATE_CLOSE, check ? DYNDNS_ERR_WRITE_FAILED : DYNDNS_ERR_PROVIDER_WRITE_FAILED);
        } else {
            goto_state(d, check ? DYNDNS_CHECK_WAIT_SENT : DYNDNS_UPDATE_WAIT_SENT, check ? 60 : 30);
        }
    } else if (d->timer == 0) {
        dprint(d, 0, "dyndns: connecting to %s timed out\n", host);
        fail(d, DYNDNS_UPDATE_CLOSE, check ? DYNDNS_ERR_CONNECT_TIMEOUT : DYNDNS_ERR_PROVIDER_CONNECT_TIMEOUT);
    }
}

static void tick_wait_sent(struct dyndns *d, bool check)
{
    if (tcp_client_take_send_complete(&d->tcp)) {
        goto_state(d, check ? DYNDNS_CHECK_WAIT_ANSWER : DYNDNS_UPDATE_WAIT_ANSWER, 30);
    } else if (d->timer == 0) {
        dprint(d, 0, "dyndns: sending to %s timed out\n", check ? d->cfg.ip_check_host : d->cfg.dyndns_update_host);
        fail(d, DYNDNS_UPDATE_CLOSE, check ? DYNDNS_ERR_SEND_TIMEOUT : DYNDNS_ERR_PROVIDER_SEND_TIMEOUT);
    }
}

static void tick_check_answer(struct dyndns *d)
{
    if (tcp_client_recv_complete(&d->tcp)) {
        char *reply = d->tcp.recv_buf;
        char own[16];

        dprint(d, 3, "dyndns: reply from %s:\n%s\n", d->cfg.ip_check_host, reply);
        if (!parse_check_answer(d, reply)) return;
        (void)fmt_snprintf(d->external_ip_text, sizeof d->external_ip_text, "%u.%u.%u.%u", (unsigned)(d->external_ip & 0xffu),
                       (unsigned)(d->external_ip >> 8 & 0xffu), (unsigned)(d->external_ip >> 16 & 0xffu), (unsigned)(d->external_ip >> 24));
        ip_text(own, d->own_ip);
        dprint(d, 2, "dyndns: external address %s, registered %s\n", d->external_ip_text, own);
        if (d->hal.on_external_ip != NULL)
            d->hal.on_external_ip(d->hal.ctx, d->external_ip_text);
        if (d->external_ip != word_of(d->own_ip)) {
            dprint(d, 0, "dyndns: address changed, updating %s\n", d->cfg.hostname);
            if (dyndns_build_update_request(d->cfg.hostname, d->cfg.dyndns_update_host, d->credentials_b64, d->request,
                                            sizeof d->request, &d->request_len)) {
                tcp_client_expect_sent(&d->tcp, d->request_len);
                dprint(d, 3, "dyndns: update request ready (credentials not shown)\n");
                d->hal.dns_submit(d->hal.ctx, d->cfg.dyndns_update_host);
                goto_state(d, DYNDNS_CHECK_CLOSE, 30);
            } else {
                dprint(d, 0, "dyndns: cannot build the update request\n");
                fail(d, DYNDNS_UPDATE_CLOSE, DYNDNS_ERR_UPDATE_DNS_FAILED);
            }
        } else {
            dprint(d, 0, "dyndns: address unchanged, no update needed\n");
            d->state = DYNDNS_UPDATE_CLOSE;
            d->last_error = DYNDNS_ERR_NO_UPDATE_NEEDED;
        }
    } else if (d->timer == 0) {
        dprint(d, 0, "dyndns: no reply from %s\n", d->cfg.ip_check_host);
        fail(d, DYNDNS_UPDATE_CLOSE, DYNDNS_ERR_ANSWER_TIMEOUT);
    }
}

/* The status line, the headers and the first word of the body may come in separate segments. */
static bool answer_has_body(char *reply)
{
    const char *p = text_find(reply, "\r\n\r\n");

    return p != NULL && p[4 + strspn(p + 4, " \r\n")] != '\0';
}

/* From the first word of the body (DynDNS2 answer codes; DuckDNS answers "bad"), or HTTP status 401. */
static enum dyndns_refusal refusal_of(char *reply)
{
    static const struct { char code[9]; uint8_t meaning; } CODES[] = {
        {"badauth", DYNDNS_REFUSED_LOGIN}, {"bad", DYNDNS_REFUSED_LOGIN}, {"nohost", DYNDNS_REFUSED_HOST},
        {"notfqdn", DYNDNS_REFUSED_HOST}, {"abuse", DYNDNS_REFUSED_BLOCKED},
    };
    const char *head = text_find(reply, "HTTP/");
    const char *body = text_find(reply, "\r\n\r\n");

    if (head != NULL && strncmp(head + 8, " 401", 4) == 0)   /* after "HTTP/1.x" */
        return DYNDNS_REFUSED_LOGIN;
    if (body == NULL)
        return DYNDNS_REFUSED_OTHER;
    body += strspn(body, " \r\n");
    for (size_t i = 0; i < sizeof CODES / sizeof CODES[0]; ++i) {
        const size_t n = strlen(CODES[i].code);
        if (strncmp(body, CODES[i].code, n) == 0 && body[n] <= ' ')
            return (enum dyndns_refusal)CODES[i].meaning;
    }
    return DYNDNS_REFUSED_OTHER;
}

static void tick_provider_answer(struct dyndns *d)
{
    if (tcp_client_recv_complete(&d->tcp) && answer_has_body(d->tcp.recv_buf)) {
        dprint(d, 3, "dyndns: reply from %s:\n%s\n", d->cfg.dyndns_update_host, d->tcp.recv_buf);
        if (parse_update_answer(d, d->tcp.recv_buf)) {
            dprint(d, 0, "dyndns: updated %s to %s\n", d->cfg.hostname, d->external_ip_text);
            if (d->done_callback != NULL) d->done_callback(d->done_ctx);
            d->last_error = DYNDNS_ERR_NO_UPDATE_NEEDED;
        } else {
            d->last_error = DYNDNS_ERR_PROVIDER_PARSE_FAILED;
            d->refusal = (uint8_t)refusal_of(d->tcp.recv_buf);
            /* OpenRRC deviation: the next try comes after the check interval (tick_idle set it). v2.95 tries again after
             * DYNDNS_RETRY_TICKS, and a provider can block a host name for repeated refused updates. */
        }
        d->state = DYNDNS_UPDATE_CLOSE;
    } else if (d->timer == 0) {
        d->last_error = DYNDNS_ERR_PROVIDER_RECV_TIMEOUT;
        dprint(d, 0, "dyndns: no reply from %s\n", d->cfg.dyndns_update_host);
        d->prescaler = DYNDNS_RETRY_TICKS;
        d->state = DYNDNS_UPDATE_CLOSE;
    }
}

/* Closing the connection: `check` is the first leg, which goes on to the provider afterwards. */
static void tick_close(struct dyndns *d, bool check)
{
    const enum dyndns_state done = check ? DYNDNS_LOOKUP_PROVIDER : DYNDNS_IDLE;

    if (!tcp_client_connected(&d->tcp)) {
        d->state = done;
    } else if (tcp_client_close(&d->tcp) != 0) {
        if (d->timer == 0) fail(d, check ? DYNDNS_CHECK_ABORT : DYNDNS_UPDATE_ABORT, DYNDNS_ERR_CLOSE_FAILED);
    } else {
        dprint(d, 2, "dyndns: connection closed\n");
        if (check) {
            goto_state(d, done, 30);
        } else {
            d->state = done;
        }
    }
}

static void tick_abort(struct dyndns *d, bool check)
{
    dprint(d, 3, "dyndns: connection aborted\n");
    tcp_client_abort(&d->tcp);
    d->state = check ? DYNDNS_LOOKUP_PROVIDER : DYNDNS_IDLE;
    d->last_error = DYNDNS_ERR_ABORTED;
}

static void tick_provider_lookup(struct dyndns *d)
{
    char addr[16];

    switch (resolve(d, d->cfg.dyndns_update_host, d->provider_ip)) {
    case LOOKUP_FOUND:
        ip_text(addr, d->provider_ip);
        dprint(d, 1, "dyndns: connecting to %s (%s:80)\n", d->cfg.dyndns_update_host, addr);
        d->state = DYNDNS_UPDATE_CONNECT;
        d->connect_retries = 1;
        break;
    case LOOKUP_TIMEOUT:
        dprint(d, 0, "dyndns: DNS lookup of %s timed out\n", d->cfg.dyndns_update_host);
        fail(d, DYNDNS_IDLE, DYNDNS_ERR_PROVIDER_DNS_TIMEOUT);
        break;
    default:
        break;
    }
}

static void tick_own_lookup(struct dyndns *d)
{
    char addr[16];

    switch (resolve(d, d->cfg.hostname, d->own_ip)) {
    case LOOKUP_FOUND:
        ip_text(addr, d->own_ip);
        dprint(d, 1, "dyndns: %s is registered as %s\n", d->cfg.hostname, addr);
        d->hal.dns_submit(d->hal.ctx, d->cfg.ip_check_host);
        goto_state(d, DYNDNS_LOOKUP_CHECK, 30);
        break;
    case LOOKUP_TIMEOUT:
        dprint(d, 0, "dyndns: DNS lookup of %s timed out\n", d->cfg.hostname);
        if (!d->cfg.manual_host) {
            fail(d, DYNDNS_IDLE, DYNDNS_ERR_OWN_DNS_TIMEOUT);
        } else {
            memset(d->own_ip, 0, sizeof d->own_ip);
            d->hal.dns_submit(d->hal.ctx, d->cfg.ip_check_host);
            goto_state(d, DYNDNS_LOOKUP_CHECK, 60);
        }
        break;
    default:
        break;
    }
}

static void tick_check_lookup(struct dyndns *d)
{
    switch (resolve(d, d->cfg.ip_check_host, d->dyndns_check_ip)) {
    case LOOKUP_FOUND:
        d->state = DYNDNS_CHECK_CONNECT;
        break;
    case LOOKUP_TIMEOUT:
        dprint(d, 0, "dyndns: DNS lookup of %s timed out\n", d->cfg.ip_check_host);
        fail(d, DYNDNS_IDLE, DYNDNS_ERR_CHECK_DNS_TIMEOUT);
        break;
    default:
        break;
    }
}

void dyndns_tick(struct dyndns *d)
{
    struct dyndns_config now;

    if (d->hal.control_panel(d->hal.ctx)) return;
    d->hal.settings(d->hal.ctx, &now);
    if (now.check_interval_minutes == 0) return;
    d->cfg.manual_host = now.manual_host;
    if (d->timer >= 0) d->timer--;

    switch (d->state) {
    case DYNDNS_IDLE: tick_idle(d, &now); break;
    case DYNDNS_LOOKUP_OWN: tick_own_lookup(d); break;
    case DYNDNS_LOOKUP_CHECK: tick_check_lookup(d); break;
    case DYNDNS_CHECK_CONNECT: tick_connect(d, true); break;
    case DYNDNS_CHECK_CONNECTING: tick_connecting(d, true); break;
    case DYNDNS_CHECK_WAIT_SENT: tick_wait_sent(d, true); break;
    case DYNDNS_CHECK_WAIT_ANSWER: tick_check_answer(d); break;
    case DYNDNS_CHECK_CLOSE: tick_close(d, true); break;
    case DYNDNS_CHECK_ABORT: tick_abort(d, true); break;
    case DYNDNS_LOOKUP_PROVIDER: tick_provider_lookup(d); break;
    case DYNDNS_UPDATE_CONNECT: tick_connect(d, false); break;
    case DYNDNS_UPDATE_CONNECTING: tick_connecting(d, false); break;
    case DYNDNS_UPDATE_WAIT_ANSWER: tick_provider_answer(d); break;
    case DYNDNS_UPDATE_WAIT_SENT: tick_wait_sent(d, false); break;
    case DYNDNS_UPDATE_CLOSE: tick_close(d, false); break;
    case DYNDNS_UPDATE_ABORT: tick_abort(d, false); break;
    }
}
