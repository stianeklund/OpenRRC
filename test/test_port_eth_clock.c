/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for src/port/lpc2387/port_eth_clock.c against a fake register file: the pin writes of the ENET_REF_CLK check per board
 * revision and the P1.15 clock test. */
#include <stdbool.h>
#include <stdint.h>

#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_eth_clock.h"
#include "port/lpc2387/port_gpio.h"
#include "test.h"

struct app *port_app(void) { return 0; }

enum { MAX_OPS = 8 };
struct pin_op {
    unsigned port, bit;
    bool high;
};
static struct pin_op ops[MAX_OPS];
static unsigned n_ops;
static unsigned clock_reads;
static enum { CLOCK_TOGGLES, CLOCK_STUCK_HIGH, CLOCK_STUCK_LOW } clock_mode;

uint32_t reg_read(uint32_t addr)
{
    CHECK(addr == gpio_reg(1, R_FIO0PIN));
    ++clock_reads;
    switch (clock_mode) {
    case CLOCK_TOGGLES: return (clock_reads & 1u) ? 0 : 1u << 15;
    case CLOCK_STUCK_HIGH: return 1u << 15;
    default: return 0;
    }
}

void reg_write(uint32_t addr, uint32_t value)
{
    const uint32_t off = addr - R_FIO0SET;
    unsigned bit = 0;
    while (bit < 31 && (value >> bit) != 1u)
        ++bit;
    if (n_ops < MAX_OPS)
        ops[n_ops] = (struct pin_op){off / 0x20u, bit, off % 0x20u == 0};
    ++n_ops;
}

static bool run(uint8_t hw_rev)
{
    n_ops = 0;
    clock_reads = 0;
    return port_eth_ref_clock_running(hw_rev);
}

static void check_op(unsigned i, unsigned port, unsigned bit, bool high)
{
    CHECK(i < n_ops);
    if (i >= n_ops || i >= MAX_OPS)
        return;
    CHECK_EQ_INT(port, ops[i].port);
    CHECK_EQ_INT(bit, ops[i].bit);
    CHECK_EQ_INT(high, ops[i].high);
}

/* Revision 5: P0.27 high first, then the PHY reset pulse on P0.19. */
static void test_revision_5(void)
{
    clock_mode = CLOCK_TOGGLES;
    CHECK(run(5));
    CHECK_EQ_INT(3, n_ops);
    check_op(0, 0, 27, true);
    check_op(1, 0, 19, false);
    check_op(2, 0, 19, true);
}

/* Revision 1 drives P0.20 instead; from revision 7 the pin is the 100 Mbit LED and is left alone here. */
static void test_other_revisions(void)
{
    clock_mode = CLOCK_TOGGLES;
    CHECK(run(1));
    CHECK_EQ_INT(3, n_ops);
    check_op(0, 0, 20, true);
    CHECK(run(6));
    check_op(0, 0, 27, true);
    CHECK(run(7));
    CHECK_EQ_INT(2, n_ops);
    check_op(0, 0, 19, false);
    check_op(1, 0, 19, true);
}

/* P1.15 has to be seen low and then high; a stuck line means no reference clock. */
static void test_stuck_clock(void)
{
    clock_mode = CLOCK_STUCK_HIGH;
    CHECK(!run(5));
    clock_mode = CLOCK_STUCK_LOW;
    CHECK(!run(5));
}

/* The bare clock test drives no pin. */
static void test_toggle_check_only(void)
{
    clock_mode = CLOCK_TOGGLES;
    n_ops = 0;
    clock_reads = 0;
    CHECK(port_eth_ref_clock_toggles());
    CHECK_EQ_INT(0, n_ops);
    clock_mode = CLOCK_STUCK_LOW;
    CHECK(!port_eth_ref_clock_toggles());
}

int main(void)
{
    RUN(test_toggle_check_only);
    RUN(test_revision_5);
    RUN(test_other_revisions);
    RUN(test_stuck_clock);
    return test_report("port_eth_clock");
}
