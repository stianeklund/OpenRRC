/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Twin link simulator core. See twin_link.h. */
#include "twin_link.h"

#include <stdio.h>
#include <string.h>

#define LINK_INFO LOG_TAG(LOG_SIP, LOG_INFO)
#define LINK_WARN LOG_TAG(LOG_NET, LOG_WARN)

static struct twin_end *end_of(void *ctx) { return (struct twin_end *)ctx; }
static struct twin_end *peer_of(struct twin_end *e) { return &e->link->end[e->side == TWIN_SERVER ? TWIN_CLIENT : TWIN_SERVER]; }

static void link_log(struct twin_link *l, enum twin_side side, uint8_t tag, const char *text)
{
    if (l->hooks.log)
        l->hooks.log(l->hooks.ctx, side, tag, text);
}

static void tap(struct twin_link *l, enum twin_side side, enum twin_tap t, const uint8_t *data, size_t len)
{
    if (!len)
        return;
    twin_stats_add(&l->stats, side, t, data, len);
    if (l->hooks.event)
        l->hooks.event(l->hooks.ctx, side, t, data, len);
}

/* ---- call state ---- */

static void set_call(struct twin_link *l, uint8_t state)
{
    if (l->call_state == state)
        return;
    l->call_state = state;
    if (state == 2) {
        ++l->calls;
        link_log(l, TWIN_CLIENT, LINK_INFO, "link: call up");
    } else {
        ++l->hangups;
        link_log(l, TWIN_CLIENT, LINK_INFO, "link: call down");
        for (unsigned i = 0; i < TWIN_SIDES; ++i)
            l->end[i].queue_count = 0;
    }
}

/* ---- HAL ---- */

static int h_read(void *ctx)
{
    struct twin_end *e = end_of(ctx);
    if (!e->ring_len)
        return -1;
    const uint8_t b = e->ring[e->ring_head];
    e->ring_head = (e->ring_head + 1) % TWIN_RX_RING;
    --e->ring_len;
    return b;
}

static void h_write(void *ctx, const uint8_t *data, size_t len)
{
    struct twin_end *e = end_of(ctx);
    tap(e->link, e->side, TWIN_TAP_DEV_OUT, data, len);
    if (e->link->hooks.dev_write)
        e->link->hooks.dev_write(e->link->hooks.ctx, e->side, data, len);
}

static void h_flush(void *ctx)
{
    struct twin_end *e = end_of(ctx);
    e->ring_len = 0;
}

static void h_udp(void *ctx, const uint8_t *data, size_t len, enum modes_d_hdr hdr)
{
    struct twin_end *e = end_of(ctx);
    struct twin_link *l = e->link;
    tap(l, e->side, TWIN_TAP_NET_OUT, data, len);
    const size_t extra = hdr == MODES_D_HDR_CAT ? 3u : 1u;
    if (len + extra > MODES_D_UDP_MAX || e->queue_count == TWIN_QUEUE) {
        ++e->queue_dropped;
        link_log(l, e->side, LINK_WARN, "link: datagram dropped (too long or queue full)");
        return;
    }
    const unsigned slot = (e->queue_head + e->queue_count) % TWIN_QUEUE;
    uint8_t *d = e->queue[slot];
    size_t n = 0;
    d[n++] = 0;
    if (hdr == MODES_D_HDR_CAT)
        d[n++] = 0xfe;
    memcpy(d + n, data, len);
    n += len;
    if (hdr == MODES_D_HDR_CAT)
        d[n++] = 0xfd;
    e->queue_len[slot] = (uint16_t)n;
    ++e->queue_count;
}

static void h_switch(void *ctx, const uint8_t *data, size_t len, enum modes_d_hdr hdr)
{
    (void)ctx, (void)data, (void)len, (void)hdr;   /* antenna switch port: not simulated */
}

static void h_pin(void *ctx, enum modes_d_pin pin, bool level) { (void)ctx, (void)pin, (void)level; }
static void h_led(void *ctx, unsigned channel, uint16_t pattern) { (void)ctx, (void)channel, (void)pattern; }
static void h_mute(void *ctx, bool mute) { (void)ctx, (void)mute; }

static void h_info(void *ctx, const char *text)
{
    /* SIP INFO radio bodies: mode 18 only sends them in the 8 V and power paths, which the link does not model. */
    struct twin_end *e = end_of(ctx);
    char line[64];
    (void)snprintf(line, sizeof line, "link: SIP INFO \"%s\" (not delivered)", text);
    link_log(e->link, e->side, LINK_INFO, line);
}

static void h_hangup(void *ctx) { set_call(end_of(ctx)->link, 0); }
static void h_call(void *ctx, bool mark) { (void)mark; set_call(end_of(ctx)->link, 2); }
static uint8_t h_answer(void *ctx) { set_call(end_of(ctx)->link, 2); return 2; }
static void h_codec(void *ctx, bool negotiated) { (void)ctx, (void)negotiated; }
static void h_alive(void *ctx, uint8_t ticks) { (void)ctx, (void)ticks; }
static void h_remote_disconnect(void *ctx) { (void)ctx; }
static void h_v8_status(void *ctx, uint8_t state) { (void)ctx, (void)state; }
static void h_v8_start(void *ctx, bool fsk) { (void)ctx, (void)fsk; }
static void h_v8_stop(void *ctx) { (void)ctx; }

static void h_log(void *ctx, uint8_t tag, const char *text)
{
    struct twin_end *e = end_of(ctx);
    link_log(e->link, e->side, tag, text);
}

static void h_com1_local(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx, (void)data, (void)len;   /* the server's own COM1 copy: not connected */
}

static void h_udp_com1(void *ctx, const uint8_t *data, size_t len)
{
    /* type-3 datagram to the client, which writes it to its COM1 (client COM1 mode 7) */
    struct twin_link *l = end_of(ctx)->link;
    tap(l, TWIN_CLIENT, TWIN_TAP_COM1_OUT, data, len);
    if (l->hooks.com1_write)
        l->hooks.com1_write(l->hooks.ctx, data, len);
}

/* ---- public ---- */

void twin_link_init(struct twin_link *l, const struct twin_link_config *cfg, const struct twin_link_hooks *hooks)
{
    memset(l, 0, sizeof *l);
    l->cfg = *cfg;
    if (hooks)
        l->hooks = *hooks;
    for (unsigned i = 0; i < TWIN_SIDES; ++i) {
        struct twin_end *e = &l->end[i];
        e->link = l;
        e->side = (enum twin_side)i;
        const struct modes_d_config mc = {
            .control_panel = e->side == TWIN_CLIENT,
            .com0_baud = cfg->com0_baud ? cfg->com0_baud : 57600,
            .audio_quality = 0,
            .auto_connect = false,
            .debug_level = 2,
            .sip_debug = false,
            .slow_poll = cfg->slow_poll,
            .com1_mode = (uint8_t)(cfg->com1_mirror && e->side == TWIN_SERVER ? 7 : 0),
            .com2_mode = (uint8_t)(cfg->com1_mirror && e->side == TWIN_SERVER ? 9 : 0),
            .ts590_pass = (uint8_t)(cfg->pass[i] & MODES_D_TS590_OPTION_MASK),
        };
        const struct modes_d_hal hal = {
            .ctx = e,
            .com_read = h_read,
            .com_write = h_write,
            .com_flush_rx = h_flush,
            .udp_send = h_udp,
            .switch_send = h_switch,
            .pin_set = h_pin,
            .led_set = h_led,
            .speaker_mute = h_mute,
            .sip_info = h_info,
            .sip_hangup = h_hangup,
            .sip_call = h_call,
            .sip_answer = h_answer,
            .set_codec = h_codec,
            .set_cat_alive = h_alive,
            .remote_disconnect = h_remote_disconnect,
            .eight_volt_status = h_v8_status,
            .eight_volt_start = h_v8_start,
            .eight_volt_stop = h_v8_stop,
            .log = h_log,
            .wake = NULL,
            .com1_write = h_com1_local,
            .udp_com1 = h_udp_com1,
        };
        (void)modes_d_init(&e->md, cfg->mode == MODES_D_CTRL ? MODES_D_CTRL : MODES_D_TS590, &mc, &hal);
    }
}

static void tok_feed(struct twin_link *l, struct twin_end *e, uint8_t b)
{
    if (e->tok_len < sizeof e->tok)
        e->tok[e->tok_len++] = b;
    if (b == ';' || e->tok_len == sizeof e->tok) {
        tap(l, e->side, TWIN_TAP_DEV_IN, e->tok, e->tok_len);
        e->tok_len = 0;
    }
}

size_t twin_link_dev_input(struct twin_link *l, enum twin_side side, const uint8_t *data, size_t len)
{
    struct twin_end *e = &l->end[side];
    size_t taken = 0;
    for (; taken < len; ++taken) {
        if (e->ring_len == TWIN_RX_RING) {
            e->ring_dropped += (uint32_t)(len - taken);
            link_log(l, side, LINK_WARN, "link: device input overflow");
            break;
        }
        e->ring[(e->ring_head + e->ring_len) % TWIN_RX_RING] = data[taken];
        ++e->ring_len;
        tok_feed(l, e, data[taken]);
    }
    return taken;
}

static void sample_inputs(struct twin_link *l)
{
    for (unsigned i = 0; i < TWIN_SIDES; ++i) {
        struct modes_d_inputs *in = &l->end[i].md.in;
        in->call_state = l->call_state;
        in->link_ready = true;
        in->p325 = true;    /* radio powered (only the Yaesu modes read it) */
        in->p326 = false;
        in->p125 = false;   /* mode 18 busy input idle */
        in->p011 = true;
        in->call_inhibit = false;
    }
}

static void deliver(struct twin_link *l)
{
    for (unsigned i = 0; i < TWIN_SIDES; ++i) {
        struct twin_end *e = &l->end[i];
        struct twin_end *p = peer_of(e);
        while (e->queue_count) {
            const unsigned slot = e->queue_head;
            e->queue_head = (e->queue_head + 1) % TWIN_QUEUE;
            --e->queue_count;
            sample_inputs(l);
            modes_d_udp_rx(&p->md, e->queue[slot], e->queue_len[slot]);
        }
    }
}

void twin_link_advance(struct twin_link *l, unsigned ms)
{
    while (ms--) {
        ++l->uptime_ms;
        for (unsigned i = 0; i < TWIN_SIDES; ++i)
            modes_d_tick_1ms(&l->end[i].md);
        if (++l->periodic_ms >= 100) {
            l->periodic_ms = 0;
            for (unsigned i = 0; i < TWIN_SIDES; ++i) {
                sample_inputs(l);
                if (i == TWIN_CLIENT && l->wake_pending) {
                    l->end[i].md.in.wake = true;   /* sampled for one periodic pass, like the request flags */
                    l->wake_pending = false;
                }
                modes_d_periodic(&l->end[i].md);
                l->end[i].md.in.wake = false;
            }
        }
        /* The firmware polls COM0 on every main-loop pass, many times per millisecond; one frame per poll. */
        for (unsigned pass = 0; pass < 64; ++pass) {
            bool any = false;
            for (unsigned i = 0; i < TWIN_SIDES; ++i) {
                struct twin_end *e = &l->end[i];
                if (pass && !e->ring_len)
                    continue;
                any = true;
                sample_inputs(l);
                modes_d_serial_poll(&e->md);
            }
            deliver(l);
            if (!any)
                break;
        }
    }
}

void twin_link_set_pass(struct twin_link *l, enum twin_side side, uint8_t pass)
{
    l->cfg.pass[side] = (uint8_t)(pass & MODES_D_TS590_OPTION_MASK);
    l->end[side].md.cfg.ts590_pass = l->cfg.pass[side];
}

uint8_t twin_link_pass(const struct twin_link *l, enum twin_side side)
{
    return l->end[side].md.cfg.ts590_pass;
}

void twin_link_hangup(struct twin_link *l)
{
    set_call(l, 0);
}

void twin_link_wake(struct twin_link *l)
{
    l->wake_pending = true;
}

/* ---- statistics ---- */

static bool upper(uint8_t c) { return c >= 'A' && c <= 'Z'; }

unsigned twin_stats_prefix(const uint8_t *frame, size_t len)
{
    if (len >= 2 && upper(frame[0]) && upper(frame[1]))
        return (unsigned)(frame[0] - 'A') * 26u + (unsigned)(frame[1] - 'A');
    if (len >= 1 && frame[0] == '?')
        return TWIN_PREFIX_ERROR;
    return TWIN_PREFIX_OTHER;
}

void twin_stats_name(unsigned prefix, char out[6])
{
    if (prefix < TWIN_PREFIX_ERROR) {
        out[0] = (char)('A' + prefix / 26u);
        out[1] = (char)('A' + prefix % 26u);
        out[2] = 0;
    } else if (prefix == TWIN_PREFIX_ERROR) {
        memcpy(out, "?;", 3);
    } else {
        memcpy(out, "other", 6);
    }
}

void twin_stats_add(struct twin_stats *s, enum twin_side side, enum twin_tap t, const uint8_t *data, size_t len)
{
    size_t start = 0;
    for (size_t i = 0; i < len; ++i) {
        if (data[i] != ';')
            continue;
        ++s->count[side][t][twin_stats_prefix(data + start, i + 1 - start)];
        start = i + 1;
    }
    if (start < len)   /* text without ';' ("INIT DONE", "REINIT", ...) */
        ++s->count[side][t][TWIN_PREFIX_OTHER];
}
