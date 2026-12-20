/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Twin link simulator core (host tool, not firmware).
 *
 * Two copies of the program mode 18 handler (src/radio/modes_d.c), one as the radio unit ("server") and one as the
 * control panel ("client"), joined by an in-memory network: a datagram one end sends reaches the other end's UDP entry
 * point, and the SIP call is reduced to one shared call state. The caller connects each end's COM0 to a device: the
 * server to the radio (or a TS-590 emulator), the client to the controller (a second TS-590, an emulator or ARCI).
 *
 * The point is to see what the twin filter (and the OpenRRC pass-through option, enum modes_d_ts590_pass) does to
 * real device traffic without two RRC units. Every frame is reported at the points where it can be dropped: read from
 * a device, sent to the network after the filter, written to a device. No OS calls here; tools/twin_sim/twin_sim.c is
 * the POSIX front end and test/test_twin_link.c drives it with scripted devices. */
#ifndef OPENRRC_TWIN_LINK_H
#define OPENRRC_TWIN_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "radio/modes_d.h"

enum twin_side { TWIN_SERVER, TWIN_CLIENT, TWIN_SIDES };

/* Where a frame was seen, per end. */
enum twin_tap {
    TWIN_TAP_DEV_IN,    /* read from the end's device (radio for the server, controller for the client) */
    TWIN_TAP_NET_OUT,   /* sent to the peer after this end's filter */
    TWIN_TAP_DEV_OUT,   /* written to the end's device (forwarded frames and the end's own polls) */
    TWIN_TAP_COM1_OUT,  /* COM1 copy of the radio's raw frames (server COM1 mode 7 -> client COM1) */
    TWIN_TAPS
};

enum {
    TWIN_RX_RING = 4096,
    TWIN_QUEUE = 64,
    TWIN_PREFIXES = 26 * 26 + 2,      /* AA..ZZ, then "?;" and everything else */
    TWIN_PREFIX_ERROR = 26 * 26,
    TWIN_PREFIX_OTHER = 26 * 26 + 1,
};

struct twin_link_hooks {
    void *ctx;
    /* Bytes for the end's device (COM0 TX). */
    void (*dev_write)(void *ctx, enum twin_side side, const uint8_t *data, size_t len);
    /* COM1 copy for the client's COM1 (only with com1_mirror). May be NULL. */
    void (*com1_write)(void *ctx, const uint8_t *data, size_t len);
    /* Every frame at every tap (one call per COM burst or datagram; split at ';' for display). May be NULL. */
    void (*event)(void *ctx, enum twin_side side, enum twin_tap tap, const uint8_t *data, size_t len);
    /* Log lines of the mode 18 handler and of the link (tag as in util/log_line.h). May be NULL. */
    void (*log)(void *ctx, enum twin_side side, uint8_t tag, const char *text);
};

struct twin_link_config {
    uint8_t mode;               /* program mode of both ends: 18 (TS-590 twin, default for 0) or 20 (Kenwood CAT controller) */
    uint8_t pass[TWIN_SIDES];   /* cfg.ts590_pass per end */
    uint32_t com0_baud;
    bool com1_mirror;           /* server COM1 mode 7 + COM2 mode 9: raw radio frames also go to the client's COM1 */
    bool slow_poll;
};

struct twin_stats {
    uint32_t count[TWIN_SIDES][TWIN_TAPS][TWIN_PREFIXES];
};

struct twin_link;

struct twin_end {
    struct twin_link *link;
    enum twin_side side;
    struct modes_d md;
    uint8_t ring[TWIN_RX_RING];          /* device bytes not yet read by the handler */
    size_t ring_head, ring_len;
    uint32_t ring_dropped;
    uint8_t tok[MODES_D_BUF];            /* frame being assembled for the DEV_IN tap */
    size_t tok_len;
    uint16_t queue_len[TWIN_QUEUE];      /* datagrams for the peer, including the type byte */
    uint8_t queue[TWIN_QUEUE][MODES_D_UDP_MAX];
    unsigned queue_head, queue_count;
    uint32_t queue_dropped;
};

struct twin_link {
    struct twin_end end[TWIN_SIDES];
    struct twin_link_hooks hooks;
    struct twin_link_config cfg;
    uint8_t call_state;                  /* 0 idle, 2 in call: the one SIP state both ends see */
    unsigned periodic_ms;
    uint32_t uptime_ms;
    uint32_t calls, hangups;
    bool wake_pending;
    struct twin_stats stats;
};

void twin_link_init(struct twin_link *l, const struct twin_link_config *cfg, const struct twin_link_hooks *hooks);

/* Bytes the end's device sent. Returns the number taken (the rest is dropped and counted when the ring is full). */
size_t twin_link_dev_input(struct twin_link *l, enum twin_side side, const uint8_t *data, size_t len);

/* Runs `ms` milliseconds: 1 ms ticks, the 100 ms periodic handler, the serial polls and datagram delivery. */
void twin_link_advance(struct twin_link *l, unsigned ms);

void twin_link_set_pass(struct twin_link *l, enum twin_side side, uint8_t pass);
uint8_t twin_link_pass(const struct twin_link *l, enum twin_side side);

/* Ends the call as a SIP BYE would; the client calls again when its device answers. */
void twin_link_hangup(struct twin_link *l);

/* Connection request on the client (connect button, web or USB): seen by the next periodic pass. Starts the call even
 * when the client's device never answers PS; (a controller that only listens on another port). */
void twin_link_wake(struct twin_link *l);

/* ---- statistics: frames per two-letter command prefix at each tap ---- */
void twin_stats_add(struct twin_stats *s, enum twin_side side, enum twin_tap tap, const uint8_t *data, size_t len);
unsigned twin_stats_prefix(const uint8_t *frame, size_t len);   /* index into count[][][] */
void twin_stats_name(unsigned prefix, char out[6]);              /* "SM", "?;" or "other" */

#endif
