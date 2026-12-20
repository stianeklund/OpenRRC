/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for the LED pins of src/port/lpc2387/port_led.c against a fake register file: channel index -> pin and polarity per board
 * revision, as the LED step and all-off path drive them. */
#include <stdbool.h>
#include <stdint.h>

#include "app/status_led.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_led.h"
#include "test.h"

struct app *port_app(void) { return 0; }

enum { MAX_WRITES = 16 };
struct gpio_write {
    unsigned port;
    unsigned bit;
    bool set;
};
static struct gpio_write writes[MAX_WRITES];
static unsigned n_writes;

uint32_t reg_read(uint32_t addr)
{
    (void)addr;
    CHECK(false);
    return 0;
}

void reg_write(uint32_t addr, uint32_t value)
{
    const uint32_t off = addr - R_FIO0SET;
    const unsigned port = off / 0x20u;
    const bool set = off % 0x20u == 0;
    unsigned bit = 0;

    CHECK(port < 5 && (set || off % 0x20u == R_FIO0CLR - R_FIO0SET));
    CHECK(value != 0 && (value & (value - 1u)) == 0);
    while (bit < 32 && (value >> bit) != 1u)
        ++bit;
    if (n_writes < MAX_WRITES)
        writes[n_writes] = (struct gpio_write){ port, bit, set };
    ++n_writes;
}

static void check_write(unsigned i, unsigned port, unsigned bit, bool set)
{
    CHECK(i < n_writes);
    if (i >= n_writes || i >= MAX_WRITES)
        return;
    CHECK_EQ_INT(port, writes[i].port);
    CHECK_EQ_INT(bit, writes[i].bit);
    CHECK_EQ_INT(set, writes[i].set);
}

static void drive_one(uint8_t hw_rev, enum status_led_channel channel, unsigned port, unsigned bit)
{
    struct port_board board = { hw_rev };
    struct status_led_hal hal;

    port_led_fill(&hal, &board);
    n_writes = 0;
    hal.drive(hal.ctx, channel, true);
    CHECK_EQ_INT(1, n_writes);
    check_write(0, port, bit, true);
}

/* Index 1 (call state) is the revision-dependent pin; index 2 (audio loss) is P1.25 on every board. */
static void test_channel_pins_per_revision(void)
{
    drive_one(5, STATUS_LED_CALL, 1, 19);
    drive_one(5, STATUS_LED_AUDIO, 1, 25);
    drive_one(6, STATUS_LED_CALL, 1, 19);
    drive_one(7, STATUS_LED_CALL, 0, 22);
    drive_one(8, STATUS_LED_CALL, 0, 22);
    drive_one(8, STATUS_LED_AUDIO, 1, 25);
}

/* Index 0 is active low on P0.28 from revision 2, active high on P4.28 before. */
static void test_status_polarity(void)
{
    struct port_board board = { 1 };
    struct status_led_hal hal;

    port_led_fill(&hal, &board);
    n_writes = 0;
    hal.drive(hal.ctx, STATUS_LED_STATUS, true);
    check_write(0, 4, 28, true);
    board.hw_rev = 2;
    n_writes = 0;
    hal.drive(hal.ctx, STATUS_LED_STATUS, true);
    check_write(0, 0, 28, false);
}

/* All off writes P0.28, then the index 1 pin, then P1.25. */
static void test_all_off_order(void)
{
    struct port_board board = { 5 };
    struct status_led_hal hal;
    struct status_led led;

    port_led_fill(&hal, &board);
    status_led_init(&led, &hal);
    n_writes = 0;
    status_led_set(&led, STATUS_LED_ALL, STATUS_LED_PATTERN_OFF);
    CHECK_EQ_INT(3, n_writes);
    check_write(0, 0, 28, true);
    check_write(1, 1, 19, false);
    check_write(2, 1, 25, false);
}

int main(void)
{
    RUN(test_channel_pins_per_revision);
    RUN(test_status_polarity);
    RUN(test_all_off_order);
    return test_report("port_led");
}
