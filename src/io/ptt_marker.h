/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The two 47-symbol "PTT mute marker" frames. A control panel's pulse link carries them to the radio unit, and
 * type 7 radio-control messages carry them over the network. The TIMER0 pulse engine (io/timers), mode 9
 * (radio/modes_b) and the radio-control parser (radio/radioctrl) all use these same two frames. */
#ifndef RRC_PTT_MARKER_H
#define RRC_PTT_MARKER_H

#include <stdint.h>

enum { PTT_MARKER_LEN = 47 };

/* Each symbol n is one pulse interval of n + 1 pulse units. The frames differ only at symbols 8 and 28. */
extern const uint8_t ptt_marker_on[PTT_MARKER_LEN];
extern const uint8_t ptt_marker_off[PTT_MARKER_LEN];

#endif
