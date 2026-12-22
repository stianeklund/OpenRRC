/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_eth_clock.h"

#include "port/lpc2387/port_gpio.h"

/* Bring-up sequence: speed LED pin high before revision 7, PHY reset pulse P0.19 (10000 loops low, 1000000 loops
 * high), then P1.15 has to be seen low and high within 10000 polls each. */
enum {
    REF_CLK_PORT = 1,
    REF_CLK_BIT = 15,
    PHY_RESET_PORT = 0,
    PHY_RESET_BIT = 19,
    SPEED_LED_BIT_REV2 = 27,
    SPEED_LED_BIT_REV1 = 20,
    REV_NO_LED_BOARD_MAX = 6,
    RESET_LOW_LOOPS = 10000,
    RESET_SETTLE_LOOPS = 1000000,
    REF_CLK_POLLS = 10000
};

static void spin(uint32_t loops)
{
    for (volatile uint32_t i = 0; i < loops; ++i) {
    }
}

static bool wait_for(bool level)
{
    for (unsigned i = 0; i < REF_CLK_POLLS; ++i) {
        if (gpio_read(REF_CLK_PORT, REF_CLK_BIT) == level) {
            return true;
        }
    }
    return false;
}

bool port_eth_ref_clock_toggles(void)
{
    return wait_for(false) && wait_for(true);
}

bool port_eth_ref_clock_running(uint8_t hw_rev)
{
    if (hw_rev <= REV_NO_LED_BOARD_MAX) {
        gpio_set(PHY_RESET_PORT, hw_rev > 1 ? SPEED_LED_BIT_REV2 : SPEED_LED_BIT_REV1);
    }
    gpio_clear(PHY_RESET_PORT, PHY_RESET_BIT);
    spin(RESET_LOW_LOOPS);
    gpio_set(PHY_RESET_PORT, PHY_RESET_BIT);
    spin(RESET_SETTLE_LOOPS);
    return port_eth_ref_clock_toggles();
}
