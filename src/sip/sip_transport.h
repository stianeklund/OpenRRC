/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Datagram entry point of the SIP session. */
#ifndef RRC_SIP_TRANSPORT_H
#define RRC_SIP_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>

#include "sip_parse.h"
#include "sip_session.h"

enum { SIP_RX_MAX = 1472 };  /* larger datagrams are dropped */

/* Filter and deliver one received datagram. `text` must be NUL-terminated
 * (len bytes before the NUL). `hooks` receives the parser's audio-setting
 * events and may be NULL. Returns true if the session handled the message. */
bool sip_transport_receive(struct sip_session *s, const char *text, size_t len,
                           const struct sip_peer *src, const struct sip_parse_hooks *hooks);

#endif
