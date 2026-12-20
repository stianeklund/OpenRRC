/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Peer announcement. */
#include "radio/peer_announce.h"

#include <string.h>

enum {
    PROGRAM_MODE_IC7100 = 2,
    PROGRAM_MODE_FT450_TWIN = 10,
    PROGRAM_MODE_K3_TWIN = 14
};

struct peer_announce_result peer_announce(const struct peer_announce_input *in)
{
    struct peer_announce_result r;

    memset(&r, 0, sizeof r);
    r.peer_mode = PEER_MODE_UNKNOWN;
    if (in->control_panel)
        return r;
    if (in->is_nano && in->program_mode == PROGRAM_MODE_IC7100) {
        if (in->com0_baud != PEER_COM0_BAUD_IC7100_USB)
            return r;
        r.peer_flag = true;
        r.store_com2_mode = true;
        r.com2_mode = PROGRAM_MODE_IC7100;
        return r;
    }
    if (in->program_mode != PROGRAM_MODE_FT450_TWIN && in->program_mode != PROGRAM_MODE_K3_TWIN)
        return r;

    r.store_com2_mode = true;
    r.apply_com2_mode = true;
    r.peer_mode = in->peer_mode;
    if (in->peer_mode != PEER_PROGRAM_MODE_YAESU && !in->is_nano) {
        r.com2_mode = PEER_COM2_FUNCTION_CAT_BRIDGE;
        r.peer_flag = false;
        r.log_label = "RRC";
    } else {
        r.com2_mode = PEER_COM2_FUNCTION_CAT;
        r.peer_flag = in->is_nano;
        r.log_label = in->is_nano ? "PC" : "RRC";
    }
    return r;
}

bool peer_fallback_active(const struct peer_announce_result *state)
{
    return state->peer_flag || state->peer_mode == PEER_PROGRAM_MODE_YAESU;
}
