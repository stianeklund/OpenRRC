/* SPDX-License-Identifier: GPL-3.0-or-later */
/* EMAC register map, EMAC SRAM access and the ref clock check / speed LED pin (struct eth_hal). */
#ifndef RRC_PORT_EMAC_H
#define RRC_PORT_EMAC_H

#include "net/ethernet_phy.h"

void port_emac_fill(struct eth_hal *hal);

#endif
