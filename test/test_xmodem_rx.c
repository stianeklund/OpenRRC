/* SPDX-License-Identifier: GPL-3.0-or-later */
/* XMODEM-CRC / XMODEM-1K receiver, driven by a scripted sender. */
#include "test.h"
#include "bootloader/xmodem_rx.h"
#include "util/crc.h"

enum { STORE_MAX = 300 * 1024 };

struct store {
    uint8_t data[STORE_MAX];
    uint32_t len;
    unsigned calls;
    unsigned refuse_at;   /* refuse the n-th call (1-based); 0 = never */
};

static struct store store;

static bool store_block(void *ctx, uint32_t offset, const uint8_t *data, size_t len)
{
    struct store *s = ctx;
    ++s->calls;
    if (s->refuse_at && s->calls == s->refuse_at)
        return false;
    if (offset != s->len || offset + len > STORE_MAX)
        return false;
    memcpy(&s->data[offset], data, len);
    s->len += (uint32_t)len;
    return true;
}

/* Receiver plus a log of everything it transmitted. */
struct link {
    struct xm_rx rx;
    uint32_t now;
    uint8_t sent[4096];
    size_t nsent;
};

static struct link link;

static void collect(const struct xm_rx_out *out)
{
    for (unsigned i = 0; i < out->len && link.nsent < sizeof link.sent; ++i)
        link.sent[link.nsent++] = out->bytes[i];
}

static void start(void)
{
    memset(&store, 0, sizeof store);
    memset(&link, 0, sizeof link);
    link.now = 1000;
    struct xm_rx_sink sink = {&store, store_block};
    struct xm_rx_out out;
    xm_rx_start(&link.rx, &sink, link.now, &out);
    collect(&out);
}

static void feed(const uint8_t *bytes, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        struct xm_rx_out out;
        link.now += 1;
        xm_rx_byte(&link.rx, bytes[i], link.now, &out);
        collect(&out);
    }
}

static void feed1(uint8_t b) { feed(&b, 1); }

static void wait_ms(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 10) {
        struct xm_rx_out out;
        link.now += 10;
        xm_rx_tick(&link.rx, link.now, &out);
        collect(&out);
    }
}

static uint8_t pattern(uint32_t i) { return (uint8_t)(i * 7u + (i >> 8)); }

/* One block as a sender builds it; `size` 128 (SOH) or 1024 (STX). */
static size_t make_block(uint8_t *dst, uint8_t number, uint32_t offset, size_t size)
{
    dst[0] = size == XM_BLOCK_1K ? XM_STX : XM_SOH;
    dst[1] = number;
    dst[2] = (uint8_t)(255 - number);
    for (size_t i = 0; i < size; ++i)
        dst[3 + i] = pattern(offset + (uint32_t)i);
    uint16_t crc = crc16_xmodem(&dst[3], size);
    dst[3 + size] = (uint8_t)(crc >> 8);
    dst[4 + size] = (uint8_t)crc;
    return size + 5;
}

static uint8_t blk[XM_BLOCK_1K + 5];

static void send_block(uint8_t number, uint32_t offset, size_t size)
{
    size_t n = make_block(blk, number, offset, size);
    feed(blk, n);
}

static uint8_t last_sent(void) { return link.nsent ? link.sent[link.nsent - 1] : 0; }

static bool data_ok(uint32_t len)
{
    if (store.len != len)
        return false;
    for (uint32_t i = 0; i < len; ++i)
        if (store.data[i] != pattern(i))
            return false;
    return true;
}

static void clean_transfer_128(void)
{
    start();
    CHECK_EQ_INT(1, link.nsent);
    CHECK_EQ_INT('C', link.sent[0]);
    for (uint8_t n = 1; n <= 3; ++n) {
        send_block(n, (uint32_t)(n - 1) * 128, 128);
        CHECK_EQ_INT(XM_ACK, last_sent());
    }
    feed1(XM_EOT);
    CHECK_EQ_INT(XM_ACK, last_sent());
    CHECK_EQ_INT(XM_RX_DONE, link.rx.status);
    CHECK(data_ok(384));
    CHECK_EQ_INT(384, xm_rx_received(&link.rx));
    CHECK_EQ_INT(5, link.nsent);   /* C, three ACKs, ACK of EOT */
}

static void mixed_block_sizes(void)
{
    start();
    send_block(1, 0, 1024);
    send_block(2, 1024, 128);
    send_block(3, 1152, 1024);
    feed1(XM_EOT);
    CHECK_EQ_INT(XM_RX_DONE, link.rx.status);
    CHECK(data_ok(2176));
}

static void crc_error_is_nakked_and_retried(void)
{
    start();
    size_t n = make_block(blk, 1, 0, 128);
    blk[n - 1] ^= 1;
    feed(blk, n);
    CHECK_EQ_INT(XM_NAK, last_sent());
    CHECK_EQ_INT(0, store.len);
    send_block(1, 0, 128);
    CHECK_EQ_INT(XM_ACK, last_sent());
    feed1(XM_EOT);
    CHECK(data_ok(128));
}

static void bad_complement_is_nakked(void)
{
    start();
    size_t n = make_block(blk, 1, 0, 128);
    blk[2] ^= 0x40;
    feed(blk, n);
    CHECK_EQ_INT(XM_NAK, last_sent());
    CHECK_EQ_INT(0, store.calls);
    send_block(1, 0, 128);
    CHECK_EQ_INT(XM_ACK, last_sent());
}

static void repeated_block_after_lost_ack(void)
{
    start();
    send_block(1, 0, 128);
    send_block(1, 0, 128);   /* sender did not see our ACK */
    CHECK_EQ_INT(XM_ACK, last_sent());
    send_block(2, 128, 128);
    feed1(XM_EOT);
    CHECK_EQ_INT(XM_RX_DONE, link.rx.status);
    CHECK_EQ_INT(2, store.calls);
    CHECK(data_ok(256));
}

static void block_zero_at_start_is_not_a_repeat(void)
{
    start();
    send_block(0, 0, 128);
    CHECK_EQ_INT(XM_RX_ABORT_SEQUENCE, link.rx.status);
    CHECK_EQ_INT(0, store.calls);
}

static void lost_sequence_aborts(void)
{
    start();
    send_block(1, 0, 128);
    send_block(3, 256, 128);
    CHECK_EQ_INT(XM_RX_ABORT_SEQUENCE, link.rx.status);
    CHECK(link.nsent >= 3);
    CHECK_EQ_INT(XM_CAN, link.sent[link.nsent - 1]);
    CHECK_EQ_INT(XM_CAN, link.sent[link.nsent - 2]);
    CHECK_EQ_INT(XM_CAN, link.sent[link.nsent - 3]);
    CHECK_EQ_INT(128, store.len);
}

static void stall_inside_block_is_nakked(void)
{
    start();
    (void)make_block(blk, 1, 0, 128);
    feed(blk, 40);   /* the sender stalls in the middle of the block */
    wait_ms(XM_BYTE_TIMEOUT_MS + 20);
    CHECK_EQ_INT(XM_NAK, last_sent());
    CHECK_EQ_INT(XM_RX_RUNNING, link.rx.status);
    send_block(1, 0, 128);
    CHECK_EQ_INT(XM_ACK, last_sent());
    feed1(XM_EOT);
    CHECK(data_ok(128));
}

static void start_requests_repeat_then_time_out(void)
{
    start();
    wait_ms(XM_START_INTERVAL_MS + 10);
    CHECK_EQ_INT(2, link.nsent);
    CHECK_EQ_INT('C', link.sent[1]);
    wait_ms(XM_START_INTERVAL_MS * (XM_START_TRIES - 2) + 100);
    CHECK_EQ_INT(XM_START_TRIES, link.nsent);
    CHECK_EQ_INT(XM_RX_RUNNING, link.rx.status);
    wait_ms(XM_START_INTERVAL_MS + 10);
    CHECK_EQ_INT(XM_RX_TIMEOUT, link.rx.status);
    CHECK_EQ_INT(XM_START_TRIES, link.nsent);
}

static void escape_before_start_cancels(void)
{
    start();
    feed1(XM_ESC);
    CHECK_EQ_INT(XM_RX_CANCELLED_LOCAL, link.rx.status);
    /* nothing else happens once finished */
    send_block(1, 0, 128);
    CHECK_EQ_INT(0, store.calls);
    CHECK_EQ_INT(1, link.nsent);
}

static void escape_after_start_is_line_noise(void)
{
    start();
    send_block(1, 0, 128);
    feed1(XM_ESC);
    CHECK_EQ_INT(XM_RX_RUNNING, link.rx.status);
    send_block(2, 128, 128);
    feed1(XM_EOT);
    CHECK(data_ok(256));
}

static void sender_cancel(void)
{
    start();
    send_block(1, 0, 128);
    feed1(XM_CAN);
    CHECK_EQ_INT(XM_RX_RUNNING, link.rx.status);   /* one CAN is noise */
    feed1(XM_CAN);
    CHECK_EQ_INT(XM_RX_CANCELLED_REMOTE, link.rx.status);
}

static void single_can_then_block_continues(void)
{
    start();
    feed1(XM_CAN);
    send_block(1, 0, 128);
    CHECK_EQ_INT(XM_ACK, last_sent());
    CHECK_EQ_INT(XM_RX_RUNNING, link.rx.status);
}

static void sink_refusal_aborts(void)
{
    start();
    store.refuse_at = 2;
    send_block(1, 0, 128);
    send_block(2, 128, 128);
    CHECK_EQ_INT(XM_RX_ABORT_SINK, link.rx.status);
    CHECK_EQ_INT(XM_CAN, last_sent());
}

static void too_many_errors_abort(void)
{
    start();
    size_t n = make_block(blk, 1, 0, 128);
    blk[10] ^= 0xff;
    for (unsigned i = 0; i < XM_MAX_ERRORS - 1; ++i) {
        feed(blk, n);
        CHECK_EQ_INT(XM_NAK, last_sent());
    }
    CHECK_EQ_INT(XM_RX_RUNNING, link.rx.status);
    feed(blk, n);
    CHECK_EQ_INT(XM_RX_ABORT_ERRORS, link.rx.status);
    CHECK_EQ_INT(XM_CAN, last_sent());
}

static void errors_reset_after_good_block(void)
{
    start();
    size_t n = make_block(blk, 1, 0, 128);
    blk[10] ^= 0xff;
    for (unsigned i = 0; i < XM_MAX_ERRORS - 1; ++i)
        feed(blk, n);
    send_block(1, 0, 128);
    n = make_block(blk, 2, 128, 128);
    blk[10] ^= 0xff;
    for (unsigned i = 0; i < XM_MAX_ERRORS - 1; ++i)
        feed(blk, n);
    CHECK_EQ_INT(XM_RX_RUNNING, link.rx.status);
    send_block(2, 128, 128);
    feed1(XM_EOT);
    CHECK(data_ok(256));
}

static void block_number_wraps(void)
{
    start();
    uint32_t offset = 0;
    for (unsigned i = 1; i <= 300; ++i) {
        send_block((uint8_t)i, offset, 128);
        offset += 128;
    }
    feed1(XM_EOT);
    CHECK_EQ_INT(XM_RX_DONE, link.rx.status);
    CHECK(data_ok(300 * 128));
}

static void silence_during_transfer_aborts(void)
{
    start();
    send_block(1, 0, 128);
    wait_ms(XM_IDLE_TIMEOUT_MS - 100);
    CHECK_EQ_INT(XM_RX_RUNNING, link.rx.status);
    wait_ms(200);
    CHECK_EQ_INT(XM_RX_TIMEOUT, link.rx.status);
    CHECK_EQ_INT(XM_CAN, last_sent());
}

static void garbage_between_blocks_is_ignored(void)
{
    start();
    const uint8_t noise[] = {0x00, 0xff, 'x', 0x0d, 0x0a};
    feed(noise, sizeof noise);
    send_block(1, 0, 128);
    feed(noise, sizeof noise);
    send_block(2, 128, 128);
    feed1(XM_EOT);
    CHECK(data_ok(256));
}

static void clock_wraps(void)
{
    memset(&store, 0, sizeof store);
    memset(&link, 0, sizeof link);
    link.now = 0xfffffff0u;
    struct xm_rx_sink sink = {&store, store_block};
    struct xm_rx_out out;
    xm_rx_start(&link.rx, &sink, link.now, &out);
    collect(&out);
    wait_ms(100);                 /* the counter wraps here; no early repeat or timeout */
    CHECK_EQ_INT(1, link.nsent);
    send_block(1, 0, 128);
    CHECK_EQ_INT(XM_ACK, last_sent());
    feed1(XM_EOT);
    CHECK(data_ok(128));
}

int main(void)
{
    RUN(clean_transfer_128);
    RUN(mixed_block_sizes);
    RUN(crc_error_is_nakked_and_retried);
    RUN(bad_complement_is_nakked);
    RUN(repeated_block_after_lost_ack);
    RUN(block_zero_at_start_is_not_a_repeat);
    RUN(lost_sequence_aborts);
    RUN(stall_inside_block_is_nakked);
    RUN(start_requests_repeat_then_time_out);
    RUN(escape_before_start_cancels);
    RUN(escape_after_start_is_line_noise);
    RUN(sender_cancel);
    RUN(single_can_then_block_continues);
    RUN(sink_refusal_aborts);
    RUN(too_many_errors_abort);
    RUN(errors_reset_after_good_block);
    RUN(block_number_wraps);
    RUN(silence_during_transfer_aborts);
    RUN(garbage_between_blocks_is_ignored);
    RUN(clock_wraps);
    return test_report("xmodem_rx");
}
