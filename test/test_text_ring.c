/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util/text_ring.h"
#include "test.h"

static void test_lines_come_out_in_order(void)
{
    static struct text_ring r;
    char out[64];

    text_ring_init(&r);
    CHECK(!text_ring_get(&r, out, sizeof out));
    CHECK(text_ring_put(&r, "first"));
    CHECK(text_ring_put(&r, ""));
    CHECK(text_ring_put(&r, "third line"));
    CHECK(text_ring_get(&r, out, sizeof out));
    CHECK_EQ_STR("first", out);
    CHECK(text_ring_get(&r, out, sizeof out));   /* an empty line is a line */
    CHECK_EQ_STR("", out);
    CHECK(text_ring_get(&r, out, sizeof out));
    CHECK_EQ_STR("third line", out);
    CHECK(!text_ring_get(&r, out, sizeof out));
    CHECK_EQ_INT(0, r.dropped);
}

/* A line that does not fit is refused whole and counted; the lines already queued are untouched. */
static void test_full_ring_refuses_whole_lines(void)
{
    static struct text_ring r;
    char line[100], out[128];

    text_ring_init(&r);
    memset(line, 'x', sizeof line - 1);
    line[sizeof line - 1] = '\0';                /* 99 characters + NUL = 100 bytes */
    for (int i = 0; i < TEXT_RING_SIZE / 100; ++i)
        CHECK(text_ring_put(&r, line));
    CHECK(!text_ring_put(&r, line));             /* 12 bytes left */
    CHECK(!text_ring_put(&r, "twelve chars"));   /* 12 characters + NUL = 13 */
    CHECK(text_ring_put(&r, "eleven char"));     /* exactly fills the ring */
    CHECK_EQ_INT(2, r.dropped);
    for (int i = 0; i < TEXT_RING_SIZE / 100; ++i) {
        CHECK(text_ring_get(&r, out, sizeof out));
        CHECK_EQ_STR(line, out);
    }
    CHECK(text_ring_get(&r, out, sizeof out));
    CHECK_EQ_STR("eleven char", out);
    CHECK(!text_ring_get(&r, out, sizeof out));
    CHECK(text_ring_put(&r, line));              /* room again */
}

/* The text wraps around the end of the buffer and the 16-bit indices wrap around their range. */
static void test_wraps_buffer_and_indices(void)
{
    static struct text_ring r;
    char line[32], out[32];
    bool same = true;

    text_ring_init(&r);
    for (unsigned i = 0; i < 10000; ++i) {   /* about 99 KB in all: both indices wrap */
        snprintf(line, sizeof line, "line %u", i);
        same = same && text_ring_put(&r, line);
        if (i % 3 == 2) {                        /* the reader runs late: up to three lines are queued */
            for (unsigned k = i - 2; k <= i; ++k) {
                snprintf(line, sizeof line, "line %u", k);
                same = same && text_ring_get(&r, out, sizeof out) && strcmp(out, line) == 0;
            }
        }
    }
    CHECK(same);
    CHECK((uint16_t)(r.head - r.tail) == 10);   /* "line 9999" and its NUL are still queued */
    CHECK_EQ_INT(0, r.dropped);
}

/* A small output buffer gets the start of the line; the whole line is still removed. */
static void test_short_output_buffer_cuts_the_line(void)
{
    static struct text_ring r;
    char out[5];

    text_ring_init(&r);
    CHECK(text_ring_put(&r, "abcdefgh"));
    CHECK(text_ring_put(&r, "next"));
    CHECK(text_ring_get(&r, out, sizeof out));
    CHECK_EQ_STR("abcd", out);
    CHECK(text_ring_get(&r, out, sizeof out));
    CHECK_EQ_STR("next", out);
    CHECK(text_ring_put(&r, "x"));
    CHECK(text_ring_get(&r, NULL, 0));            /* discard */
    CHECK(!text_ring_get(&r, out, sizeof out));
}

int main(void)
{
    RUN(test_lines_come_out_in_order);
    RUN(test_full_ring_refuses_whole_lines);
    RUN(test_wraps_buffer_and_indices);
    RUN(test_short_output_buffer_cuts_the_line);
    return test_report("text_ring");
}
