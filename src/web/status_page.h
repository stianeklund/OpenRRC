/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Content of the /status.htm page (and the last block of the /exportHTML report).
 * The page generator takes the live values as plain data so the row order and the conditions can be
 * tested; reading the values from the SIP, RTP, DNS, ping and I/O modules is the caller's job. The
 * texts are those of v2.95. */
#ifndef RRC_NET_STATUS_PAGE_H
#define RRC_NET_STATUS_PAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "web/html_sink.h"
#include "sip/call_history.h"

enum status_sip_state {
    STATUS_SIP_IDLE = 0,
    STATUS_SIP_CONNECTED = 2,
    STATUS_SIP_CONNECT_REQUEST = 3,
    STATUS_SIP_ERROR = 6
};

enum status_ping_state {
    STATUS_PING_OFF = 0,
    STATUS_PING_UNKNOWN = 1,
    STATUS_PING_OK = 2,
    STATUS_PING_ERROR = 3
};

struct status_page_input {
    bool is_panel;                 /* "Control panel" unit */
    uint8_t program_mode;          /* setting "mode": picks whether the connect/disconnect button exists */
    bool pin_p5;                   /* P5.4 on a panel, P5.2 on a radio; shown ON/OFF */
    bool radio_on;                 /* the "Radio" row */

    uint8_t sip_state;             /* enum status_sip_state; any other value prints "Unknown(n)" */
    uint8_t sip_error;             /* 0 none, 1 communication timeout, 2 SIP error */
    uint8_t rtp_counter;           /* packets seen recently: > 58 excellent, 0 error, else stalled */
    uint8_t udp_cmd_counter;       /* command channel packets: 0 is an error while connected */
    int sip_command_timeout;
    int jitter_buffer_size;
    int jitter_delay;
    uint8_t dual_rx;
    uint8_t audio_packet_size;     /* shown while connected */
    int8_t audio_quality;          /* shown while connected; 100 or more is a coding name */
    bool nat_known;                /* setting "Stun server" is not empty (here: fills the padding after audio_quality) */
    const char *audio_quality_name;

    const char *external_ip;       /* "Extern IP/Host" setting; row only when not empty */
    const char *nat_type_name;

    int sip_out_port, sip_in_port, audio_out_port, audio_in_port, cmd_out_port, cmd_in_port;
    int external_sip_port, external_audio_port, external_cmd_port;
    uint8_t other_party_ip[4];
    const char *peer_agent;        /* the peer's User-Agent text, "RRC1258-<12 digits>..."; may be NULL */

    bool input_high[3];            /* inputs 0..2 (input 0 is listed on a panel only) */
    bool output_high[3];

    unsigned ddns_code;            /* radio only: 0 unknown, 1 OK, 2 or more error code */
    uint8_t ping_state;            /* radio only, enum status_ping_state */
    unsigned ping_ms;
    const char *dns_status;
    const char *profile_name;      /* NULL: "Unknown" */
    bool ptt_on;
    bool antenna_connected;        /* radio only */
    uint8_t antenna_ip[4];
    bool common_network;           /* here: fills the padding after antenna_ip */
    unsigned antenna_port;

    struct call_history calls;     /* OpenRRC: the overview's call rows */
};

/* Appends "<H3>Status</H3>", the optional connect/disconnect form, the table and its closing, ending
 * with "</table><br>\n". status_page_build() does it into a plain buffer: the length, 0 when `cap` is too small. */
void status_page_write(struct html_sink *out, const struct status_page_input *in);
/* Browser-only layout; the legacy export uses status_page_write. */
void status_page_write_overview(struct html_sink *out, const struct status_page_input *in, uint32_t uptime_s);
bool status_page_link_healthy(const struct status_page_input *in);
size_t status_page_build(char *out, size_t cap, const struct status_page_input *in);

/* True when the connect/disconnect button is offered: always on a panel in the modes 0, 1, 3, 4
 * and 11, and (as "Disconnect" only) on a radio outside mode 11 while connected. */
bool status_page_has_button(const struct status_page_input *in);

#endif
