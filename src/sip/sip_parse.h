/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Parser for the RRC SIP dialect.
 *
 * The parser is pure: everything in a message that changes the audio path is
 * reported as events, in message order, so the session layer can apply the
 * settings in that order. */
#ifndef RRC_SIP_PARSE_H
#define RRC_SIP_PARSE_H

#include "sip_msg.h"
#include "sip_text.h"

enum sip_parse_event {
    SIP_EVENT_INVITE,       /* start line was INVITE: load configured audio */
    SIP_EVENT_USER_AGENT,   /* value: peer is a "Microbit 1274"; extra: Mode= or 0xff */
    SIP_EVENT_PTIME,        /* value: a=ptime: */
    SIP_EVENT_JITTER_SIZE,  /* value: a=jittersize: */
    SIP_EVENT_JITTER_DELAY, /* value: a=jitterdelay: */
    SIP_EVENT_DUAL_RX,      /* value: a=dualrx: */
    SIP_EVENT_NANO_DEVICE,  /* a=device:rrc-nano */
    SIP_EVENT_DATA_PORT,    /* value: m=data port */
};

struct sip_parse_hooks {
    struct sip_resolver resolver;
    /* NULL = parse only (the temporary parse that screens other callers). */
    void (*on_event)(void *ctx, enum sip_parse_event event, int value, int extra);
    void *event_ctx;
};

/* Parse NUL-terminated datagram text into `msg` (fully overwritten).
 * `hooks` may be NULL. Returns the status code (0 for requests). */
int sip_parse(struct sip_msg *msg, const char *text, const struct sip_parse_hooks *hooks);

#endif
