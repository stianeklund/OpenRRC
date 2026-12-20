/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Facts about the board that several port units need. The one writer is port_pins (pin stage 1 learns the revision). */
#ifndef RRC_PORT_BOARD_H
#define RRC_PORT_BOARD_H

#include <stdint.h>

struct port_board {
    uint8_t hw_rev;   /* 0 until pin stage 1 ran */
};

/* The single application instance every interrupt handler works on (no argument reaches an IRQ vector). */
struct app;
struct app *port_app(void);

#endif
