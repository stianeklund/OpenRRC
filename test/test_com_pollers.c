/* SPDX-License-Identifier: GPL-3.0-or-later */
/* com_pollers: the receive side of the COM functions. These tests pin the behaviour that matters to the composition. */
#include <stdio.h>
#include <string.h>

#include "serial/com_pollers.h"
#include "test.h"

struct fake {
    uint8_t rx[4][600];
    unsigned head[4], tail[4];
    bool idle[4];
    bool call, rts, cts, trace;
    char events[1024];
};

static void note(struct fake *f, const char *fmt, unsigned a, unsigned b, const uint8_t *d, size_t n)
{
    size_t at = strlen(f->events);

    at += (size_t)snprintf(f->events + at, sizeof f->events - at, fmt, a, b);
    for (size_t i = 0; i < n; ++i)
        at += (size_t)snprintf(f->events + at, sizeof f->events - at, "%02x", d[i]);
    (void)snprintf(f->events + at, sizeof f->events - at, ";");
}

static void feed(struct fake *f, unsigned port, const char *bytes)
{
    for (; *bytes != '\0'; ++bytes)
        f->rx[port][f->tail[port]++] = (uint8_t)*bytes;
}

static int h_get(void *c, unsigned port)
{
    struct fake *f = c;

    return f->head[port] == f->tail[port] ? -1 : f->rx[port][f->head[port]++];
}
static bool h_idle(void *c, unsigned port) { return ((struct fake *)c)->idle[port]; }
static bool h_call(void *c) { return ((struct fake *)c)->call; }
static void h_udp(void *c, const uint8_t *d, size_t n, uint8_t hdr, uint8_t type) { note(c, "udp%u/%u:", type, hdr, d, n); }
static void h_switch(void *c, const uint8_t *d, size_t n) { note(c, "sw%u%u:", 0, 0, d, n); }
static bool h_wanted(void *c, unsigned port) { (void)port; return ((struct fake *)c)->trace; }
static void h_trace(void *c, unsigned port, const uint8_t *d, size_t n) { note(c, "tr%u%u:", port, 0, d, n); }
static void h_forward(void *c, unsigned port, const uint8_t *d, size_t n) { note(c, "fw%u%u:", port, 0, d, n); }
static void h_radio(void *c, const uint8_t *d, size_t n) { note(c, "rm%u%u:", 0, 0, d, n); }
static void h_wk(void *c, unsigned port, uint8_t b) { note(c, "wk%u%u:", port, 0, &b, 1); }
static void h_rts_raise(void *c) { note(c, "rts%u%u", 0, 0, NULL, 0); }
static bool h_rts(void *c) { return ((struct fake *)c)->rts; }
static bool h_cts(void *c) { return ((struct fake *)c)->cts; }
static void h_cat(void *c) { note(c, "cat%u%u", 0, 0, NULL, 0); }

static struct com_pollers make(struct fake *f)
{
    struct com_pollers p;
    static const struct com_poll_hal hal = {.get_byte = h_get, .idle_gap = h_idle, .call_active = h_call, .udp_send = h_udp,
        .switch_send = h_switch, .trace_wanted = h_wanted, .trace = h_trace, .forward = h_forward, .radio_message = h_radio,
        .winkeyer_byte = h_wk, .rts_raise = h_rts_raise, .rts_input = h_rts, .cts_input = h_cts, .cat_reply_seen = h_cat};

    memset(f, 0, sizeof *f);
    f->call = true;
    f->rts = true;
    com_pollers_init(&p, &hal, f);
    return p;
}

static void test_each_byte_is_its_own_datagram(void)
{
    struct fake f;
    struct com_pollers p = make(&f);

    com_pollers_configure(&p, 1, COM_FUNCTION_CHAR, 0, false);
    feed(&f, 1, "AB");
    com_pollers_poll(&p);
    CHECK_EQ_STR("udp3/1:41;udp3/1:42;", f.events);
}

static void test_cat_frames_end_on_semicolon_and_the_pass_goes_on(void)
{
    struct fake f;
    struct com_pollers p = make(&f);

    com_pollers_configure(&p, 1, COM_FUNCTION_CAT, 0, false);
    feed(&f, 1, "FA;MD;");
    com_pollers_poll(&p);
    CHECK_EQ_STR("udp3/1:46413b;udp3/1:4d443b;", f.events);
}

static void test_frame_start_resets_a_partial_frame(void)
{
    struct fake f;
    struct com_pollers p = make(&f);

    com_pollers_configure(&p, 1, COM_FUNCTION_ICOM, 0, false);
    feed(&f, 1, "x\xfe\x01\xfe\x02\xfd");
    com_pollers_poll(&p);
    CHECK(strstr(f.events, "udp3/1:fefe02fd;") != NULL);   /* the start byte is stored twice */
}

static void test_packet_function_waits_for_the_idle_gap(void)
{
    struct fake f;
    struct com_pollers p = make(&f);

    com_pollers_configure(&p, 2, COM_FUNCTION_TIMEOUT, 0, false);
    feed(&f, 2, "hi");
    com_pollers_poll(&p);
    CHECK(strstr(f.events, "udp") == NULL);
    f.idle[2] = true;
    com_pollers_poll(&p);
    CHECK(strstr(f.events, "udp6/1:6869;") != NULL);
}

static void test_overflow_drops_the_byte_and_keeps_the_frame(void)
{
    struct fake f;
    struct com_pollers p = make(&f);
    char big[300];

    com_pollers_configure(&p, 1, COM_FUNCTION_CAT, 0, false);
    memset(big, 'A', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    feed(&f, 1, big);
    com_pollers_poll(&p);
    CHECK_EQ_INT(249, p.line[0].length);
}

static void test_com3_is_ignored_on_a_radio_site(void)
{
    struct fake f;
    struct com_pollers p = make(&f);

    com_pollers_configure(&p, 3, COM_FUNCTION_COM3_PACKET, 0, false);
    feed(&f, 3, "ab");
    p.env.control_panel = false;
    com_pollers_poll(&p);
    CHECK_EQ_INT(0, f.head[3]);
    p.env.control_panel = true;
    com_pollers_poll(&p);
    CHECK(strstr(f.events, "udp9/255:6162;") != NULL);
}

/* WinKeyer on COM3 takes every waiting byte in one pass, so the USB flow control lets the PC's next packet in at once. */
static void test_winkeyer_on_com3_takes_every_waiting_byte(void)
{
    struct fake f;
    struct com_pollers p = make(&f);

    com_pollers_configure(&p, 3, COM_FUNCTION_WINKEYER, 0, false);
    p.env.control_panel = true;
    feed(&f, 3, "CQ");
    com_pollers_poll(&p);
    CHECK_EQ_INT(2, f.head[3]);
    CHECK_EQ_STR("wk30:43;wk30:51;", f.events);
}

static void test_cts_is_reported_on_change_only(void)
{
    struct fake f;
    struct com_pollers p = make(&f);

    com_pollers_configure(&p, 1, COM_FUNCTION_CAT, 0, true);
    f.cts = true;
    com_pollers_poll(&p);
    com_pollers_poll(&p);
    CHECK(strstr(f.events, "udp4/255:01;") != NULL);
    CHECK(strstr(strstr(f.events, "udp4/255:01;") + 1, "udp4/255") == NULL);
    f.cts = false;
    com_pollers_poll(&p);
    CHECK(strstr(f.events, "udp4/255:00;") != NULL);
}

static void test_rts_is_raised_when_the_input_goes_high_after_a_low(void)
{
    struct fake f;
    struct com_pollers p = make(&f);

    com_pollers_configure(&p, 1, COM_FUNCTION_CAT, 0, false);
    f.rts = false;
    com_pollers_poll(&p);
    CHECK_EQ_STR("", f.events);
    f.rts = true;
    com_pollers_poll(&p);
    CHECK_EQ_STR("rts00;", f.events);
}

static void test_no_call_clears_the_cts_memo_and_raises_rts(void)
{
    struct fake f;
    struct com_pollers p = make(&f);

    com_pollers_configure(&p, 1, COM_FUNCTION_CAT, 0, true);
    f.cts = true;
    com_pollers_poll(&p);
    f.call = false;
    com_pollers_poll(&p);
    CHECK_EQ_INT(0xff, p.cts_reported);
    CHECK(strstr(f.events, "rts") != NULL);
}

int main(void)
{
    RUN(test_each_byte_is_its_own_datagram);
    RUN(test_cat_frames_end_on_semicolon_and_the_pass_goes_on);
    RUN(test_frame_start_resets_a_partial_frame);
    RUN(test_packet_function_waits_for_the_idle_gap);
    RUN(test_overflow_drops_the_byte_and_keeps_the_frame);
    RUN(test_com3_is_ignored_on_a_radio_site);
    RUN(test_winkeyer_on_com3_takes_every_waiting_byte);
    RUN(test_cts_is_reported_on_change_only);
    RUN(test_rts_is_raised_when_the_input_goes_high_after_a_low);
    RUN(test_no_call_clears_the_cts_memo_and_raises_rts);
    return test_report("com_pollers");
}
