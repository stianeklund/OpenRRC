/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PTT mute marker frames, as v2.95 sends them on the wire. */
#include "io/ptt_marker.h"

const uint8_t ptt_marker_on[PTT_MARKER_LEN] = {[7] = 3, [8] = 1, [13] = 1, [28] = 1, [33] = 1};
const uint8_t ptt_marker_off[PTT_MARKER_LEN] = {[7] = 3, [13] = 1, [33] = 1};
