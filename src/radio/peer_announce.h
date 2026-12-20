/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What a radio unit does when the calling peer announces itself. The SIP parser reports the peer
 * through three events: an INVITE (not nano, mode 0xff), a User-Agent (nano flag, Mode=), and
 * `a=device:rrc-nano` (nano, mode 0xff). */
#ifndef RRC_RADIO_PEER_ANNOUNCE_H
#define RRC_RADIO_PEER_ANNOUNCE_H

#include <stdbool.h>
#include <stdint.h>

enum {
    PEER_MODE_UNKNOWN = 0xff,
    PEER_PROGRAM_MODE_YAESU = 4,
    PEER_COM2_FUNCTION_CAT_BRIDGE = 9, /* COM2 function that routes mode 4 frames to COM1 */
    PEER_COM2_FUNCTION_CAT = 4,
    PEER_COM0_BAUD_IC7100_USB = 38400
};

struct peer_announce_input {
    bool control_panel;
    uint8_t program_mode;
    uint32_t com0_baud;
    bool is_nano;            /* peer is a Microbit-1274 / RRC-Nano / PC client */
    uint8_t peer_mode;       /* Program mode the peer announced, PEER_MODE_UNKNOWN if none */
};

struct peer_announce_result {
    bool peer_flag;
    uint8_t peer_mode;       /* PEER_MODE_UNKNOWN when the call changed nothing */
    bool store_com2_mode;    /* write the COM2 mode setting */
    uint8_t com2_mode;       /* its new value */
    bool apply_com2_mode;    /* also reconfigure the running COM2 function */
    const char *log_label;   /* user-agent label for "R-> mode 10/14, peer user agent %s [%u]", NULL = no log */
};

/* Always clears the peer flag and sets the peer mode to unknown first. */
struct peer_announce_result peer_announce(const struct peer_announce_input *in);

/* True when modes 10 and 14 must run the mode 4 handlers (flag set or peer mode 4). */
bool peer_fallback_active(const struct peer_announce_result *state);

#endif
