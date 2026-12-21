/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for com3_fifo.c: ring behaviour, panel gating, kick/hold rules, line coding. */
#include <stdio.h>

#include "fw_com3_vectors.h"
#include "serial/com3_fifo.h"
#include "test.h"

struct fake {
    int kicks;
    int lock_depth;
    int max_lock_depth;
    int lock_calls;
    int bytes_pending_at_kick;
    struct com3_fifo *fifo;
};

static void fake_lock(void *ctx)
{
    struct fake *f = ctx;
    ++f->lock_calls;
    if (++f->lock_depth > f->max_lock_depth) {
        f->max_lock_depth = f->lock_depth;
    }
}

static void fake_unlock(void *ctx)
{
    struct fake *f = ctx;
    --f->lock_depth;
}

static void fake_kick(void *ctx)
{
    struct fake *f = ctx;
    ++f->kicks;
    CHECK(f->lock_depth > 0);                       /* kicked with the lock held */
    f->bytes_pending_at_kick = f->fifo->to_host.count;
}

static void setup(struct com3_fifo *c, struct fake *f, bool panel)
{
    struct com3_fifo_hal hal = {f, fake_lock, fake_unlock, fake_kick};
    memset(f, 0, sizeof *f);
    f->fifo = c;
    com3_fifo_init(c, &hal, panel);
}

static void test_constants_match_reference(void)
{
    CHECK_EQ_INT(FW_COM3_RING_SIZE, COM3_FIFO_SIZE);
    CHECK_EQ_INT(COM3_FIFO_SIZE - 1, FW_COM3_MAX_INDEX_POP);
    CHECK_EQ_INT(COM3_FIFO_SIZE - 1, FW_COM3_MAX_INDEX_PUSH_TO_HOST);
    CHECK_EQ_INT(COM3_FIFO_SIZE - 1, FW_COM3_MAX_INDEX_PUSH_FROM_HOST);
    CHECK_EQ_INT(0x7fd020e8u, FW_COM3_RING_A_ADDR);
}

static void test_from_host_fifo_order_and_wrap(void)
{
    struct com3_fifo c;
    struct fake f;
    uint8_t chunk[40];
    int next_in = 0, next_out = 0;
    setup(&c, &f, true);
    CHECK_EQ_INT(-1, com3_fifo_pop_from_host(&c));
    /* several rounds so the indices wrap past 63 */
    for (int round = 0; round < 7; ++round) {
        for (size_t i = 0; i < sizeof chunk; ++i) {
            chunk[i] = (uint8_t)next_in++;
        }
        com3_fifo_push_from_host(&c, chunk, sizeof chunk);
        for (size_t i = 0; i < sizeof chunk; ++i) {
            CHECK_EQ_INT((uint8_t)next_out++, com3_fifo_pop_from_host(&c));
        }
        CHECK_EQ_INT(-1, com3_fifo_pop_from_host(&c));
    }
    CHECK_EQ_INT(0, c.dropped_from_host);
}

static void test_from_host_overflow_drops_newest(void)
{
    struct com3_fifo c;
    struct fake f;
    uint8_t big[100];
    setup(&c, &f, true);
    for (size_t i = 0; i < sizeof big; ++i) {
        big[i] = (uint8_t)i;
    }
    com3_fifo_push_from_host(&c, big, sizeof big);
    CHECK_EQ_INT(36, c.dropped_from_host);
    for (int i = 0; i < 64; ++i) {
        CHECK_EQ_INT(i, com3_fifo_pop_from_host(&c));
    }
    CHECK_EQ_INT(-1, com3_fifo_pop_from_host(&c));
    /* a byte with value 0xff is distinct from "empty" */
    uint8_t ff = 0xff;
    com3_fifo_push_from_host(&c, &ff, 1);
    CHECK_EQ_INT(255, com3_fifo_pop_from_host(&c));
}

/* USB flow control: with it on, the room is the free space of the ring; off, or on a radio site, a whole ring (the USB
 * port then takes every packet and push_from_host drops the excess, as before). */
static void test_from_host_room(void)
{
    struct com3_fifo c;
    struct fake f;
    uint8_t ten[10] = {0};
    setup(&c, &f, true);
    com3_fifo_push_from_host(&c, ten, sizeof ten);
    CHECK_EQ_INT(COM3_FIFO_SIZE, com3_fifo_from_host_room(&c));
    com3_fifo_set_flow_control(&c, true);
    CHECK_EQ_INT(COM3_FIFO_SIZE - 10, com3_fifo_from_host_room(&c));
    CHECK_EQ_INT(f.lock_depth, 0);
    setup(&c, &f, false);
    com3_fifo_set_flow_control(&c, true);
    CHECK_EQ_INT(COM3_FIFO_SIZE, com3_fifo_from_host_room(&c));
    setup(&c, &f, true);
    CHECK(!c.flow_control);                         /* init turns it off */
}

static void test_to_host_batch_kicks_once(void)
{
    struct com3_fifo c;
    struct fake f;
    uint8_t data[5] = {1, 2, 3, 4, 5};
    uint8_t out = 0;
    setup(&c, &f, true);
    CHECK(!com3_fifo_to_host_pending(&c));
    com3_fifo_push_to_host(&c, data, sizeof data);
    CHECK_EQ_INT(1, f.kicks);
    CHECK_EQ_INT(5, f.bytes_pending_at_kick);   /* kick comes after the whole batch */
    CHECK(!c.hold);
    CHECK(com3_fifo_to_host_pending(&c));
    for (uint8_t i = 1; i <= 5; ++i) {
        CHECK(com3_fifo_pop_to_host(&c, &out));
        CHECK_EQ_INT(i, out);
    }
    CHECK(!com3_fifo_pop_to_host(&c, &out));
    CHECK(!com3_fifo_to_host_pending(&c));
    /* an empty push still kicks */
    com3_fifo_push_to_host(&c, data, 0);
    CHECK_EQ_INT(2, f.kicks);
}

static void test_to_host_overflow(void)
{
    struct com3_fifo c;
    struct fake f;
    uint8_t big[70];
    uint8_t out = 0;
    setup(&c, &f, true);
    for (size_t i = 0; i < sizeof big; ++i) {
        big[i] = (uint8_t)(i + 1);
    }
    com3_fifo_push_to_host(&c, big, sizeof big);
    CHECK_EQ_INT(6, c.dropped_to_host);
    for (int i = 1; i <= 64; ++i) {
        CHECK(com3_fifo_pop_to_host(&c, &out));
        CHECK_EQ_INT(i, out);
    }
    CHECK(!com3_fifo_pop_to_host(&c, &out));
}

static void test_non_panel_gating(void)
{
    struct com3_fifo c;
    struct fake f;
    uint8_t data[3] = {1, 2, 3};
    uint8_t out = 0;
    setup(&c, &f, false);
    com3_fifo_push_from_host(&c, data, 3);
    CHECK_EQ_INT(-1, com3_fifo_pop_from_host(&c));
    com3_fifo_push_to_host(&c, data, 3);
    CHECK_EQ_INT(0, f.kicks);
    CHECK(!com3_fifo_to_host_pending(&c));
    CHECK(!com3_fifo_pop_to_host(&c, &out));
    com3_fifo_set_hold(&c, false);
    CHECK_EQ_INT(0, f.kicks);
    struct com3_line_coding lc;
    CHECK(!com3_fifo_set_line_coding(&c, (const uint8_t[7]){0}, &lc));
    /* the pop is not gated: data that was in the ring before the setting changed can still be read */
    c.control_panel = true;
    com3_fifo_push_from_host(&c, data, 3);
    c.control_panel = false;
    CHECK_EQ_INT(1, com3_fifo_pop_from_host(&c));
}

static void test_hold(void)
{
    struct com3_fifo c;
    struct fake f;
    setup(&c, &f, true);
    com3_fifo_set_hold(&c, true);
    CHECK(c.hold);
    CHECK_EQ_INT(0, f.kicks);
    com3_fifo_set_hold(&c, false);
    CHECK(!c.hold);
    CHECK_EQ_INT(1, f.kicks);
}

static void test_flush_and_line_coding(void)
{
    struct com3_fifo c;
    struct fake f;
    uint8_t data[10] = {0};
    uint8_t out = 0;
    struct com3_line_coding lc;
    /* 115200 baud, 1 stop bit (0), no parity, 8 data bits */
    const uint8_t block[7] = {0x00, 0xC2, 0x01, 0x00, 0x00, 0x00, 0x08};
    setup(&c, &f, true);
    com3_fifo_push_from_host(&c, data, sizeof data);
    com3_fifo_push_to_host(&c, data, sizeof data);
    CHECK(com3_fifo_set_line_coding(&c, block, &lc));
    CHECK_EQ_INT(115200, lc.baud);
    CHECK_EQ_INT(0, lc.stop_bits);
    CHECK_EQ_INT(0, lc.parity);
    CHECK_EQ_INT(8, lc.data_bits);
    CHECK_EQ_INT(-1, com3_fifo_pop_from_host(&c));
    CHECK(!com3_fifo_pop_to_host(&c, &out));
    /* rings work after the flush */
    com3_fifo_push_from_host(&c, data, 2);
    CHECK_EQ_INT(0, com3_fifo_pop_from_host(&c));
}

static void test_locking_is_balanced_and_recursive(void)
{
    struct com3_fifo c;
    struct fake f;
    uint8_t data[2] = {1, 2};
    uint8_t out = 0;
    setup(&c, &f, true);
    com3_fifo_push_from_host(&c, data, 2);
    (void)com3_fifo_pop_from_host(&c);
    com3_fifo_push_to_host(&c, data, 2);
    (void)com3_fifo_to_host_pending(&c);
    (void)com3_fifo_pop_to_host(&c, &out);
    com3_fifo_set_hold(&c, false);
    com3_fifo_flush(&c);
    CHECK_EQ_INT(0, f.lock_depth);
    CHECK(f.lock_calls >= 7);
    CHECK_EQ_INT(1, f.max_lock_depth);
    /* NULL hooks are allowed */
    struct com3_fifo_hal none = {0};
    com3_fifo_init(&c, &none, true);
    com3_fifo_push_to_host(&c, data, 2);
    CHECK(com3_fifo_pop_to_host(&c, &out));
}

int main(void)
{
    RUN(test_constants_match_reference);
    RUN(test_from_host_fifo_order_and_wrap);
    RUN(test_from_host_overflow_drops_newest);
    RUN(test_from_host_room);
    RUN(test_to_host_batch_kicks_once);
    RUN(test_to_host_overflow);
    RUN(test_non_panel_gating);
    RUN(test_hold);
    RUN(test_flush_and_line_coding);
    RUN(test_locking_is_balanced_and_recursive);
    return test_report("com3_fifo");
}
