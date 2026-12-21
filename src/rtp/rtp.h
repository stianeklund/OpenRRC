/* SPDX-License-Identifier: GPL-3.0-or-later */
/* RTP audio transport of the RRC-1258. */
#ifndef RRC_RTP_H
#define RRC_RTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum {
    RTP_HEADER_LEN = 12,        /* fixed RTP header */
    RTP_FRAME_HEADER_LEN = 4,   /* flags, reserved, sample count: bytes 12..15 */
    RTP_DATA_OFFSET = 16,
    RTP_PKT_MAX = 336,          /* 0x150: largest datagram, also the tx buffer size */
    RTP_JITTER_DEPTH_MAX = 16,
    RTP_JITTER_DEPTH_DEFAULT = 4,
    RTP_JITTER_START_DEFAULT = 3,
    RTP_SLOTS = RTP_JITTER_DEPTH_MAX + 1,  /* slot 0 = last delivered, 1..depth = queue */
    RTP_HOLD_TICKS = 10,        /* tx keep-alive interval while audio is not needed */
    RTP_RX_ACTIVITY_TICKS = 3,
    RTP_RX_TIMEOUT_TICKS = 60,
    RTP_TX_SSRC = 0x12345678u,
    RTP_LONG_GAP_MS = 500,      /* stats: an arrival gap above this inside a continuous stream counts as a long gap */
    RTP_DELAY_WINDOW_MS = 2000, /* stats: the delay baseline is the lowest transit time of the last one to two windows */
    RTP_LOST_WINDOW = 32,       /* stats: a packet counted lost that arrives at most this far behind is taken off rx_lost */
    RTP_QUEUE_MIN_UNSET = 0xff  /* queue_min before any playout occurred */
};

/* Frame flags, byte 13. */
enum {
    RTP_FLAG_STEREO = 0x01,
    RTP_FLAG_PTT = 0x02,
    RTP_FLAG_PTT_ALT = 0x04
};

/* Payload types. 8 = G.711 A-law, 100..113 = coding numbers of audio_coding. */
enum { RTP_PT_ALAW = 8, RTP_PT_FIRST = 100, RTP_PT_LAST = 113 };

enum rtp_tx_mode { RTP_TX_NORMAL = 0, RTP_TX_CONTINUOUS = 1, RTP_TX_SQUELCH = 2 };

/* Special values of the "Program mode" setting. Others are rig types. */
enum { RTP_MODE_NONE = 0, RTP_MODE_AUDIO_ONLY = 11 };

/* Remote PTT state derived from a received frame (control-panel flags). */
enum rtp_rx_ptt {
    RTP_RX_PTT_RELEASE = 0,  /* start the PTT release hold timer */
    RTP_RX_PTT_ON = 1,
    RTP_RX_PTT_ON_ALT = 2
};

struct rtp_hal {
    void *ctx;
    /* Create the UDP socket bound to local_port with the given TOS byte. false = failed. */
    bool (*udp_open)(void *ctx, uint16_t local_port, uint8_t tos);
    void (*udp_close)(void *ctx);
    void (*udp_send)(void *ctx, const uint8_t ip[4], uint16_t port, const uint8_t *data, size_t len);
    void (*rx_ptt)(void *ctx, enum rtp_rx_ptt state);
    void (*link_lost_clear)(void *ctx);   /* an accepted frame arrived (or RTP was disabled) */
    log_fn log;
    /* rtp_disable clears the radio's PTT byte and its shadow. May be NULL. */
    void (*ptt_clear)(void *ctx);
    /* Block (true) or restore (false) the audio interrupt, which runs rtp_playout_next and rtp_tx_acquire, while the main loop
     * changes the jitter queue or takes the ready tx buffer. Sections nest. May be NULL. */
    void (*audio_lock)(void *ctx, bool locked);
    /* Free-running 1 ms clock (wraps) for the delay statistics, read when the main loop handles a datagram: arrival times
     * include the main loop's latency and have 1 ms resolution. May be NULL (no delay statistics). */
    uint32_t (*now_ms)(void *ctx);
};

/* Settings and radio state read at call time. The owner updates it; rtp_disable() clears ptt_state. */
struct rtp_env {
    bool call_active;      /* SIP call state == 2 */
    bool control_panel;    /* "Control panel" setting */
    uint8_t mode;          /* "Program mode" */
    enum rtp_tx_mode tx_mode;
    bool log_packets;      /* log received and sent packets for seq % 64 == 0 */
    bool log_ptt;          /* log the keep-alive restarts */
    uint8_t ptt_state;     /* the PTT byte: 0 off, 1 on, 2 on by the alternative PTT (radio side: only 1 throttles) */
    bool tx_inhibit;       /* radio control blocks audio transmission */
    bool alt_ptt;          /* sets RTP_FLAG_PTT_ALT while ptt_state != 0 on a control panel */
    bool rx_silent;        /* rx audio is silent (used by RTP_TX_SQUELCH) */
    /* OpenRRC option (not in v2.95): "Audio stream off", for digital modes whose audio does not go through this link. Frames
     * sent carry silence and only the keep-alive frame goes out, except while a control panel holds PTT (the PTT flag rides on
     * the frames); received audio is dropped, but PTT flags and the activity counter still follow the peer. */
    bool audio_off;
};

struct rtp_pkt {
    uint8_t data[RTP_PKT_MAX];
    uint16_t len;
    bool in_use;
};

struct rtp_frame {
    const uint8_t *data;
    uint16_t len;
};

/* Receive and playout statistics (instrumentation only: nothing here changes what is queued or played). A stream is
 * continuous while each packet's timestamp advances by exactly (sequence step x frames per packet) from the newest packet
 * before it; any other step (RFC 3550 DTX, the v2.95 keep-alive, which steps the sequence but not the timestamp, a new SSRC or
 * a format change) starts a new burst. */
struct rtp_stats {
    uint32_t rx_packets;        /* audio datagrams handed to the queue (not counted while audio_off) */
    uint32_t rx_lost;           /* sequence numbers skipped in a continuous stream that never arrived */
    uint32_t rx_reordered;      /* queued ahead of a packet already in the queue */
    uint32_t rx_late;           /* dropped: behind the last played packet */
    uint32_t rx_dup;            /* dropped: already queued */
    uint32_t rx_overflow;       /* dropped: queue full or no free buffer */
    uint32_t rx_resync;         /* new bursts after the first (see above) */
    uint32_t rx_long_gap;       /* continuous packets that arrived more than RTP_LONG_GAP_MS after the one before */
    uint32_t rx_underrun;       /* the queue ran empty while the stream went on (empty at the end of a burst is not counted) */
    uint32_t rx_main_stall;     /* the audio interrupt asked again before the main loop popped the frame: a frame replayed */
    uint32_t delay_cur_ms;      /* transit time of the newest continuous packet above the baseline (RTP_DELAY_WINDOW_MS) */
    uint32_t delay_max_ms;      /* highest delay_cur_ms */
    uint16_t rx_frames;         /* sample frames per packet of the current burst */
    uint8_t rx_rate_khz;        /* sample rate of the current burst in kHz, 0 = unknown payload type */
    uint8_t queue_min;          /* lowest queue length at playout while the stream went on (RTP_QUEUE_MIN_UNSET = none) */
    uint8_t queue_max;          /* highest queue length after queueing */
    bool delay_valid;           /* a burst with a known rate has started and now_ms is set */
};

struct rtp {
    struct rtp_hal hal;
    struct rtp_env *env;
    bool open;
    uint8_t dest_ip[4];
    uint8_t accept_ip[4];
    uint16_t tx_port;
    uint16_t local_port;
    uint8_t tos;
    uint8_t jitter_depth;
    uint8_t jitter_start;

    uint32_t tx_ts;
    uint8_t hold;
    uint8_t tx_cur;      /* 0xff = none */
    uint8_t tx_ready;    /* 0xff = none */
    uint8_t tx_sending;  /* buffer rtp_send is sending, 0xff = none: rtp_tx_acquire does not hand it out */
    uint8_t tx_buf[2][RTP_PKT_MAX];

    uint32_t rx_ssrc;
    bool rx_ssrc_changed;
    uint16_t last_seq;
    bool last_seq_valid;  /* a frame has been played since rtp_enable (set by the audio interrupt) */
    uint8_t queue_len;
    bool pop_pending;
    bool prebuffering;
    struct rtp_pkt *slot[RTP_SLOTS];
    struct rtp_pkt pool[RTP_SLOTS];

    /* Watchdog counters set on every accepted frame; the session timer decrements them. */
    uint8_t rx_activity;
    uint8_t rx_timeout;

    /* Statistics. The audio interrupt writes stats.rx_main_stall, play_min and play_drained; the main loop the rest. */
    struct rtp_stats stats;
    bool play_drained;          /* playout found the queue empty after playing; classified at the next packet */
    uint8_t play_min;           /* lowest queue length at playout since the last classified packet */
    bool rx_track_valid;
    uint16_t rx_track_seq;      /* newest packet of the burst */
    uint32_t rx_track_ts;
    uint32_t rx_track_ms;
    uint32_t rx_lost_mask;      /* bit k: rx_track_seq - 1 - k was counted lost */
    uint32_t delay_ts0;         /* reference packet of the current delay window: timestamp and arrival time */
    uint32_t delay_ms0;
    int32_t delay_min_prev;     /* lowest relative transit time of the previous and of the current window */
    int32_t delay_min_cur;
};

void rtp_init(struct rtp *r, const struct rtp_hal *hal, struct rtp_env *env);

/* Setters return the value in effect afterwards; invalid input leaves the old value. */
uint8_t rtp_set_jitter_depth(struct rtp *r, uint8_t depth);   /* 1..16 */
uint8_t rtp_set_jitter_start(struct rtp *r, uint8_t start);   /* 1..15 and < depth */
void rtp_set_tos(struct rtp *r, uint8_t tos);                 /* socket TOS byte = tos << 2 */
uint32_t rtp_jitter_delay_ms(const struct rtp *r, uint8_t packet_ms);
uint16_t rtp_tx_port(const struct rtp *r);
uint16_t rtp_local_port(const struct rtp *r);
/* The "RTP counter" of the status page: set to RTP_RX_TIMEOUT_TICKS by every accepted frame, counted down once a second,
 * 0 when the stream has stopped. */
uint8_t rtp_activity_counter(const struct rtp *r);
/* Arm the same counter from outside (the SIP 200 OK sets 30 s). */
void rtp_set_rx_timeout(struct rtp *r, uint8_t seconds);

/* Returns false if the socket could not be created. */
bool rtp_enable(struct rtp *r, const uint8_t dest_ip[4], uint16_t remote_port,
                const uint8_t accept_ip[4], uint16_t local_port);
void rtp_disable(struct rtp *r);

/* Datagram from the socket. Returns true if the frame was queued for playout. */
bool rtp_receive(struct rtp *r, const uint8_t src_ip[4], uint16_t src_port,
                 const uint8_t *data, size_t len);

/* Next frame to play, or false. The frame stays valid until the second rtp_send() after this
 * call; repeated calls without rtp_send() return the same frame. */
bool rtp_playout_next(struct rtp *r, struct rtp_frame *out);

/* Buffer for the next outgoing frame; the audio producer fills bytes 1..3 (payload type,
 * sequence), 12..15 and the data from byte 16. The previous buffer is released for sending. */
uint8_t *rtp_tx_acquire(struct rtp *r);

/* Main loop step: pops a played frame and sends the frame released by rtp_tx_acquire(). */
void rtp_send(struct rtp *r);

/* Decrement the keep-alive hold counter (once per console tick). */
void rtp_hold_tick(struct rtp *r);

/* Copy or clear the statistics. Main loop only: both block the audio interrupt. rtp_enable() also clears them. */
void rtp_stats_snapshot(const struct rtp *r, struct rtp_stats *out);
void rtp_stats_reset(struct rtp *r);

#endif
