/* SPDX-License-Identifier: GPL-3.0-or-later */
/* External interrupt inputs IN0..IN2 and the unused DTMF strobe (struct ext_io_hal). */
#ifndef RRC_PORT_EXTIO_H
#define RRC_PORT_EXTIO_H

#include "io/ext_io.h"

/* Fills every member except `send_inputs` (the application supplies it) and `log` (left NULL). */
void port_extio_fill(struct ext_io_hal *hal);

#endif
