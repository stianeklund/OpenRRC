/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Filling in an outgoing message.
 *
 * A message is prepared in place, usually on top of a received one: responses
 * keep the peer's Via/From/To/Call-ID/CSeq, ACK keeps everything but the
 * request URI. */
#ifndef RRC_SIP_PREPARE_H
#define RRC_SIP_PREPARE_H

#include <stdbool.h>
#include <stdint.h>

#include "sip_msg.h"

/* Per-unit counters shared by all dialogs. */
struct sip_counters {
    uint16_t cseq;     /* last CSeq used; skips 0 on wrap */
    uint32_t tag_seed; /* tag, branch and Call-ID seed; bumped per new INVITE/REGISTER */
};

struct sip_identity {
    const char *user;       /* our SIP user, in From and Contact */
    const char *own_host;   /* used as From host when the target host equals it */
    uint8_t ip[4];          /* advertised IPv4 */
    uint16_t sip_port;      /* local SIP port (Via, From, response Contact) */
    uint16_t peer_sip_port; /* "SIP port" setting; stored as To port, never sent */
    bool control_panel;     /* "Control panel" unit: originates Call-ID and Contact */
};

/* Prepare `msg` as `method` towards `target`. `status` is the response code,
 * or for a request the challenge code (401/407) it answers, or 0. `target`
 * may point into `msg` (e.g. &msg->from to reply towards the sender); the
 * fields are then updated one after another, so a later
 * step sees what an earlier one wrote. */
void sip_prepare(struct sip_msg *msg, struct sip_counters *counters,
                 const struct sip_identity *id, enum sip_method method, uint16_t status,
                 const struct sip_name_addr *target, enum sip_body_type body);

/* Exchange From and To, e.g. to send a BYE inside a dialog the peer opened. */
void sip_swap_from_to(struct sip_msg *msg);

#endif
