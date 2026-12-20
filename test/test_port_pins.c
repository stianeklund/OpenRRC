/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for the board-specific pin stage of src/port/lpc2387/port_pins.c against a fake register file: the register writes of
 * pin stage 1 and of the boot output for board revision 5 and its neighbours. */
#include <stdbool.h>
#include <stdint.h>

#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_gpio.h"
#include "port/lpc2387/port_pins.h"
#include "test.h"

struct app *port_app(void) { return 0; }

enum { MAX_WRITES = 32 };
struct reg_op {
    uint32_t addr;
    uint32_t value;
};
static struct reg_op ops[MAX_WRITES];
static unsigned n_ops;

uint32_t reg_read(uint32_t addr)
{
    (void)addr;
    return 0;
}

void reg_write(uint32_t addr, uint32_t value)
{
    if (n_ops < MAX_WRITES)
        ops[n_ops] = (struct reg_op){ addr, value };
    ++n_ops;
}

static uint32_t set_of(unsigned port) { return gpio_reg(port, R_FIO0SET); }
static uint32_t dir_of(unsigned port) { return gpio_reg(port, R_FIO0DIR); }

static void check_ops(const struct reg_op *expected, unsigned n, const char *what)
{
    if (n_ops != n) {
        fprintf(stderr, "%s: expected %u writes, got %u\n", what, n, n_ops);
        ++test_failures;
    }
    for (unsigned i = 0; i < n && i < n_ops && i < MAX_WRITES; ++i) {
        if (ops[i].addr != expected[i].addr || ops[i].value != expected[i].value) {
            fprintf(stderr, "%s: write %u expected [%08x]=%08x, got [%08x]=%08x\n", what, i, (unsigned)expected[i].addr,
                    (unsigned)expected[i].value, (unsigned)ops[i].addr, (unsigned)ops[i].value);
            ++test_failures;
        }
    }
}

static void stage1(uint8_t hw_rev, struct port_board *board)
{
    n_ops = 0;
    port_pins_init(board, PLATFORM_PINS_BOARD_SPECIFIC, hw_rev);
}

/* Revisions 4 and 5 share one path: chip selects P1.20 / P1.26, PINSEL0 with TXD3/RXD3, and no PINMODE3 write (that starts at 6). */
static void test_stage1_revision_5(void)
{
    struct port_board board = { 0 };
    const struct reg_op rev5[] = {
        { dir_of(1), 0x07f80000u }, { set_of(1), 1u << 20 }, { set_of(1), 1u << 26 }, { set_of(1), 1u << 21 },
        { set_of(0), 1u << 22 },    { set_of(2), 1u << 8 },  { R_PINCON_PINSEL0, 0xc055555au },
    };

    stage1(5, &board);
    CHECK_EQ_INT(5, board.hw_rev);
    check_ops(rev5, sizeof rev5 / sizeof rev5[0], "stage 1 rev 5");
    stage1(4, &board);
    check_ops(rev5, sizeof rev5 / sizeof rev5[0], "stage 1 rev 4");

    struct reg_op rev6[sizeof rev5 / sizeof rev5[0] + 1];
    for (unsigned i = 0; i < sizeof rev5 / sizeof rev5[0]; ++i)
        rev6[i] = rev5[i];
    rev6[sizeof rev5 / sizeof rev5[0]] = (struct reg_op){ R_PINCON_PINMODE3, 0x00800000u };
    stage1(6, &board);
    check_ops(rev6, sizeof rev6 / sizeof rev6[0], "stage 1 rev 6");
}

/* Revision 3 and below keep P0.0/P0.1 as GPIO chip selects and write the old FIO0DIR. */
static void test_stage1_old_board(void)
{
    struct port_board board = { 0 };
    const struct reg_op rev3[] = {
        { dir_of(1), 0x07f80000u }, { set_of(0), 1u << 20 }, { set_of(1), 1u << 26 }, { set_of(0), 1u << 1 },
        { set_of(0), 1u << 0 },     { set_of(1), 1u << 21 }, { set_of(0), 1u << 22 }, { set_of(2), 1u << 8 },
        { dir_of(0), 0x18790403u },
    };

    stage1(3, &board);
    check_ops(rev3, sizeof rev3 / sizeof rev3[0], "stage 1 rev 3");
}

/* Boot output: P4.29 from revision 2 on, P0.28 on revisions 0 and 1. */
static void test_board_output(void)
{
    struct port_board board = { 5 };

    n_ops = 0;
    port_pins_board_output_init(&board);
    CHECK(n_ops == 1 && ops[0].addr == set_of(4) && ops[0].value == 1u << 29);
    board.hw_rev = 1;
    n_ops = 0;
    port_pins_board_output_init(&board);
    CHECK(n_ops == 1 && ops[0].addr == set_of(0) && ops[0].value == 1u << 28);
}

int main(void)
{
    RUN(test_stage1_revision_5);
    RUN(test_stage1_old_board);
    RUN(test_board_output);
    return test_report("port_pins");
}
