/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ENET_REF_CLK check and PHY reset at Ethernet start-up. */
#ifndef RRC_PORT_ETH_CLOCK_H
#define RRC_PORT_ETH_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

/* Up to board revision 6 first drives P0.27 high (P0.20 on revisions 0 and 1); then the PHY reset pulse on P0.19, then P1.15 has to be
 * seen low and high. False: no reference clock, Ethernet is skipped. */
bool port_eth_ref_clock_running(uint8_t hw_rev);

/* The P1.15 test alone: true when the line is seen low and then high. Drives no pin. */
bool port_eth_ref_clock_toggles(void);

#endif
