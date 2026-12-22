/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "rtp.h"
#include "audio/audio_coding.h"
#include "util/fmt.h"

#include <string.h>

enum {
    NO_BUFFER = 0xff,
    SEQ_LATE_LIMIT = 0xfff0,    /* (seq - last - 1) above this = late: the last played and the 14 before it */
    /* Smooth playout: longest run of filled gaps. When the frame after the run plays, the first gap lies `run` behind it, so
     * a run of 15 would put a late packet for it just outside the late check (it was then queued and played out of turn). */
    GAP_FILL_MAX = 0xffffu - SEQ_LATE_LIMIT - 1u,
    SEQ_REORDER_FROM = 0xfff0,  /* (seq - queued) at or above this = seq precedes the entry */
    SILENCE_ALAW = 0x55,
    SILENCE_PCM = 0x00,
    CLASS_MASK_16BIT = 0x0492,  /* payload types 102,105,108,111 (bit = pt - 101) */
    CLASS_MASK_12BIT = 0x0249,  /* 101,104,107,110 */
    CLASS_MASK_4BIT = 0x1800,   /* 112,113 */
    CLASS_RANGE = 13            /* pt - 101 outside 0..12 is the 8 bit class */
};

_Static_assert(GAP_FILL_MAX == 14, "a filled gap stays inside the late check until the frame after it has played");
_Static_assert(GAP_FILL_MAX < 16, "ctl_gap_mask has a bit for every filled gap the late check still covers");

enum sample_class { CLASS_8BIT, CLASS_12BIT, CLASS_16BIT, CLASS_4BIT };

static void log_text(const struct rtp *r, const char *text)
{
    if (r->hal.log != NULL)
        r->hal.log(r->hal.ctx, LOG_TAG(LOG_RTP, LOG_DEBUG), text);
}

/* The audio interrupt runs rtp_playout_next and rtp_tx_acquire. Deviation: the main loop changes the jitter queue and takes
 * the ready tx buffer with that interrupt blocked; v2.95 does neither, so a tick between the steps
 * replays one frame and drops the next, loses the ready frame, or refills the buffer being sent. */
static void audio_lock(const struct rtp *r, bool locked)
{
    if (r->hal.audio_lock != NULL)
        r->hal.audio_lock(r->hal.ctx, locked);
}

static uint16_t load_be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

static uint32_t load_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Sample rate of a payload type in kHz, 0 = unknown. */
static uint8_t payload_rate_khz(uint8_t pt)
{
    return (uint8_t)(audio_coding_rate(pt) / 1000u);
}

static void stats_reset_locked(struct rtp *r)
{
    memset(&r->stats, 0, sizeof r->stats);
    r->stats.queue_min = RTP_QUEUE_MIN_UNSET;
    r->play_drained = false;
    r->play_min = RTP_QUEUE_MIN_UNSET;
    r->rx_track_valid = false;
}

static void store_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static bool payload_type_valid(uint8_t pt)
{
    return pt == RTP_PT_ALAW || (pt >= RTP_PT_FIRST && pt <= RTP_PT_LAST);
}

static enum sample_class classify(uint8_t pt)
{
    unsigned k = (unsigned)(pt & 0x7f) - 101u;  /* wraps for pt < 101: out of range */
    if (k < CLASS_RANGE) {
        unsigned bit = 1u << k;
        if (bit & CLASS_MASK_16BIT)
            return CLASS_16BIT;
        if (bit & CLASS_MASK_12BIT)
            return CLASS_12BIT;
        if (bit & CLASS_MASK_4BIT)
            return CLASS_4BIT;
    }
    return CLASS_8BIT;
}

void rtp_init(struct rtp *r, const struct rtp_hal *hal, struct rtp_env *env)
{
    memset(r, 0, sizeof *r);
    r->hal = *hal;
    r->env = env;
    r->jitter_depth = RTP_JITTER_DEPTH_DEFAULT;
    r->jitter_start = RTP_JITTER_START_DEFAULT;
    r->tx_cur = NO_BUFFER;
    r->tx_ready = NO_BUFFER;
    r->tx_sending = NO_BUFFER;
    r->prebuffering = true;
    stats_reset_locked(r);
}

/* Adaptive delay: highest target, the buffer size minus one, never below the configured delay. */
static uint8_t adapt_ceiling(const struct rtp *r)
{
    uint8_t top = r->jitter_depth > 1 ? (uint8_t)(r->jitter_depth - 1u) : 1u;
    if (top > RTP_JITTER_DEPTH_MAX - 1)
        top = RTP_JITTER_DEPTH_MAX - 1;
    return top > r->jitter_start ? top : r->jitter_start;
}

/* Adaptive delay: keep the target between the configured delay and the ceiling, which SDP can change during a call. */
static void adapt_clamp_locked(struct rtp *r)
{
    const uint8_t top = adapt_ceiling(r);
    if (r->ctl_floor < r->jitter_start)
        r->ctl_floor = r->jitter_start;
    if (r->ctl_floor > top)
        r->ctl_floor = top;
    if (r->target < r->ctl_floor)
        r->target = r->ctl_floor;
    if (r->target > top)
        r->target = top;
}

uint8_t rtp_ptt_hold_packets(const struct rtp *r)
{
    return r->adapt || r->adapt_next ? adapt_ceiling(r) : r->jitter_start;
}

/* A smaller buffer takes effect on the target at once: playout must not wait for a level the queue cannot hold. */
static void adapt_follow_config_locked(struct rtp *r)
{
    if (r->adapt)
        adapt_clamp_locked(r);
}

/* Deviation: a buffer at or below the start level pulls the start level down (to depth - 1, or 1 for a buffer of one).
 * Otherwise playout waits for a level the queue never reaches and the call stays silent: a buffer size setting at or
 * below the delay setting, or an SDP a=jittersize below the delay without an a=jitterdelay, left the old start in place. */
uint8_t rtp_set_jitter_depth(struct rtp *r, uint8_t depth)
{
    audio_lock(r, true);
    if (depth >= 1 && depth <= RTP_JITTER_DEPTH_MAX) {
        r->jitter_depth = depth;
        if (r->jitter_start >= depth)
            r->jitter_start = depth > 1 ? (uint8_t)(depth - 1u) : 1u;
    }
    adapt_follow_config_locked(r);
    audio_lock(r, false);
    return r->jitter_depth;
}

uint8_t rtp_set_jitter_start(struct rtp *r, uint8_t start)
{
    audio_lock(r, true);
    if (start >= 1 && start < r->jitter_depth && start <= RTP_JITTER_DEPTH_MAX - 1)
        r->jitter_start = start;
    adapt_follow_config_locked(r);
    audio_lock(r, false);
    return r->jitter_start;
}

void rtp_set_tos(struct rtp *r, uint8_t tos) { r->tos = (uint8_t)(tos << 2); }

uint32_t rtp_jitter_delay_ms(const struct rtp *r, uint8_t packet_ms)
{
    return (uint32_t)packet_ms * r->jitter_start;
}

void rtp_set_smooth_playout(struct rtp *r, bool on)
{
    r->smooth_next = on;
}

void rtp_set_concealment(struct rtp *r, bool on) { r->conceal_next = on; }

void rtp_set_adaptive_delay(struct rtp *r, bool on) { r->adapt_next = on; }

static void adapt_reset_locked(struct rtp *r)
{
    r->target = r->jitter_start;
    r->ctl_floor = r->jitter_start;
    r->adjust = 0;
    r->ctl_level_min = RTP_LEVEL_UNSET;
    r->ctl_drained = false;
    r->ctl_underrun = false;
    r->ctl_rebuffered = false;
    r->ctl_late = false;
    r->ctl_disturbed = false;
    r->ctl_gap_mask = 0;
    r->ctl_window_valid = false;
    r->ctl_high_run = 0;
    r->ctl_low_run = 0;
    r->ctl_calm_run = 0;
}

uint16_t rtp_tx_port(const struct rtp *r) { return r->tx_port; }
uint16_t rtp_local_port(const struct rtp *r) { return r->local_port; }
uint8_t rtp_activity_counter(const struct rtp *r) { return r->rx_timeout; }
void rtp_set_rx_timeout(struct rtp *r, uint8_t seconds) { r->rx_timeout = seconds; }

static void release_slots(struct rtp *r)
{
    for (int i = 0; i < RTP_SLOTS; ++i) {
        if (r->slot[i] != NULL)
            r->slot[i]->in_use = false;
        r->slot[i] = NULL;
    }
}

bool rtp_enable(struct rtp *r, const uint8_t dest_ip[4], uint16_t remote_port,
                const uint8_t accept_ip[4], uint16_t local_port)
{
    char text[96];
    (void)fmt_snprintf(text, sizeof text, "rtp: enable, send to %u.%u.%u.%u:%u, accept %u.%u.%u.%u, local port %u\n", dest_ip[0],
                   dest_ip[1], dest_ip[2], dest_ip[3], (unsigned)remote_port, accept_ip[0],
                   accept_ip[1], accept_ip[2], accept_ip[3], (unsigned)local_port);
    log_text(r, text);

    memcpy(r->dest_ip, dest_ip, 4);
    memcpy(r->accept_ip, accept_ip, 4);
    r->tx_port = remote_port;
    r->local_port = local_port;
    r->tx_ts = 0;
    r->rx_ssrc_changed = true;
    r->ptt_seq_valid = false;
    r->rx_audio_skipped = false;

    if (!r->hal.udp_open(r->hal.ctx, local_port, r->tos)) {
        log_text(r, "rtp: cannot open the UDP socket\n");
        r->open = false;
        return false;
    }
    audio_lock(r, true);
    r->open = true;
    r->conceal = r->conceal_next;
    r->adapt = r->adapt_next;
    r->smooth = r->smooth_next || r->conceal || r->adapt;
    adapt_reset_locked(r);
    release_slots(r);
    ++r->epoch;
    r->queue_len = 0;
    r->pop_pending = false;
    r->prebuffering = true;
    r->last_seq_valid = false;
    r->tx_cur = NO_BUFFER;
    r->tx_ready = NO_BUFFER;
    r->tx_sending = NO_BUFFER;
    stats_reset_locked(r);
    audio_lock(r, false);
    return true;
}

void rtp_disable(struct rtp *r)
{
    r->rx_activity = 0;
    r->env->ptt_state = 0;
    if (r->hal.ptt_clear != NULL)
        r->hal.ptt_clear(r->hal.ctx);
    r->rx_timeout = 0;
    if (r->hal.link_lost_clear != NULL)
        r->hal.link_lost_clear(r->hal.ctx);
    if (!r->open)
        return;
    log_text(r, "rtp: disable\n");
    r->hal.udp_close(r->hal.ctx);
    audio_lock(r, true);
    r->open = false;
    release_slots(r);
    ++r->epoch;
    r->queue_len = 0;
    r->pop_pending = false;
    r->tx_cur = NO_BUFFER;
    r->tx_ready = NO_BUFFER;
    r->tx_sending = NO_BUFFER;
    r->rx_track_valid = false;
    audio_lock(r, false);
}

enum { PTT_STALE_WINDOW = 32 };   /* packets */

/* Deviation from v2.95, which takes the PTT state of every packet: a copy or a late packet from before the release keyed the
 * transmitter again. Only a packet newer than the last one counts. The window is short, so a sender that starts its numbers
 * over is believed again soon. */
static bool ptt_is_stale(struct rtp *r, uint32_t ssrc, uint16_t seq)
{
    if (r->ptt_seq_valid && ssrc == r->rx_ssrc && (uint16_t)(r->ptt_seq - seq) < PTT_STALE_WINDOW)
        return true;
    r->ptt_seq = seq;
    r->ptt_seq_valid = true;
    return false;
}

static void apply_remote_ptt(struct rtp *r, uint8_t frame_flags)
{
    const struct rtp_env *e = r->env;
    if (e->control_panel || e->mode == RTP_MODE_NONE || e->mode == RTP_MODE_AUDIO_ONLY || r->hal.rx_ptt == NULL)
        return;
    enum rtp_rx_ptt state = RTP_RX_PTT_RELEASE;
    if (frame_flags & RTP_FLAG_PTT_ALT)
        state = RTP_RX_PTT_ON_ALT;
    else if (frame_flags & RTP_FLAG_PTT)
        state = RTP_RX_PTT_ON;
    r->hal.rx_ptt(r->hal.ctx, state);
}

static struct rtp_pkt *pool_take(struct rtp *r)
{
    for (int i = 0; i < RTP_SLOTS; ++i) {
        if (!r->pool[i].in_use) {
            r->pool[i].in_use = true;
            return &r->pool[i];
        }
    }
    return NULL;
}

enum insert_result { INSERT_QUEUED, INSERT_LATE, INSERT_DUPLICATE, INSERT_NO_BUFFER };

/* Packets waiting to be played: the jitter depth limits these. With smooth playout the frame playing stays queued until the
 * next packet boundary; counting it would leave one packet less room than configured (none at all at depth 4, start 3, so
 * a sender whose clock runs slightly fast overflows) and would keep adaptive delay from ever seeing a surplus at its
 * highest target. Without smooth playout the main loop pops the frame right away, as in v2.95. */
static unsigned queue_waiting(const struct rtp *r)
{
    return (unsigned)r->queue_len - (r->smooth && r->pop_pending ? 1u : 0u);
}

/* A smooth-playout queue contains one SSRC, except for the head if it is still waiting to be popped. Keep that head
 * and slot[0] alive: either can be the packet the mixer is reading. */
static void discard_other_stream_locked(struct rtp *r, uint32_t ssrc)
{
    const unsigned pending = r->pop_pending ? 1u : 0u;
    if (r->queue_len <= pending || load_be32(&r->slot[r->queue_len]->data[8]) == ssrc)
        return;
    while (r->queue_len > pending) {
        const unsigned i = r->queue_len--;
        r->slot[i]->in_use = false;
        r->slot[i] = NULL;
    }
}

static uint16_t frame_samples(const uint8_t *data)
{
    return (uint16_t)(data[14] | (data[15] << 8));
}

/* Insert in sequence order (16-bit wrap aware). Runs with the audio interrupt blocked (it reads the slots and sets last_seq).
 * Deviation: no late check before the first frame of the call is played. last_seq then still holds 0 or the previous
 * call's last frame, and the first frames of a stream starting within 15 behind it (from 65522 up after boot) were dropped. */
static enum insert_result queue_insert_locked(struct rtp *r, const uint8_t *data, size_t len, uint8_t gap_limit,
                                              bool *reordered)
{
    const uint16_t seq = load_be16(&data[2]);
    unsigned pending = 0;
    bool check_late = r->queue_len > 0;

    if (r->smooth) {
        const uint32_t ssrc = load_be32(&data[8]);
        discard_other_stream_locked(r, ssrc);
        pending = r->pop_pending ? 1u : 0u;
        const struct rtp_pkt *last = r->slot[pending];
        /* Unlike v2.95, check even when the queue is empty, but only against the same SSRC. */
        check_late = last != NULL && load_be32(&last->data[8]) == ssrc;
    }
    const unsigned old_len = r->queue_len;
    *reordered = false;
    if (queue_waiting(r) >= r->jitter_depth)
        return INSERT_NO_BUFFER;
    if (check_late && r->last_seq_valid) {
        if ((uint16_t)(seq - r->last_seq - 1u) > SEQ_LATE_LIMIT) {
            /* Adaptive delay: this packet's time was played as a gap, so the delay was too short for it. A packet that was
             * played (a duplicate) does not count, and neither does a second copy of a late one: its bit is cleared. */
            const uint16_t k = (uint16_t)(r->last_seq - seq);
            if (r->adapt && k < 16u && ((r->ctl_gap_mask >> k) & 1u) != 0) {
                r->ctl_late = true;
                r->ctl_gap_mask = (uint16_t)(r->ctl_gap_mask & ~(1u << k));
            }
            return INSERT_LATE;
        }
    }

    unsigned pos = old_len + 1u;
    for (unsigned i = old_len; i > pending; --i) {
        uint16_t queued = load_be16(&r->slot[i]->data[2]);
        if (queued == seq)
            return INSERT_DUPLICATE;
        if ((uint16_t)(seq - queued) < SEQ_REORDER_FROM)
            break;
        pos = i;
    }

    struct rtp_pkt *pkt = pool_take(r);
    if (pkt == NULL)
        return INSERT_NO_BUFFER;
    memcpy(pkt->data, data, len);
    pkt->len = (uint16_t)len;
    pkt->gap_limit = gap_limit;

    for (unsigned j = old_len + 1u; j > pos; --j)
        r->slot[j] = r->slot[j - 1];
    r->slot[pos] = pkt;
    ++r->queue_len;
    *reordered = (pos <= old_len);
    if (queue_waiting(r) > r->stats.queue_max)
        r->stats.queue_max = (uint8_t)queue_waiting(r);
    return INSERT_QUEUED;
}

/* The log lines go out after the interrupt is unblocked. */
static enum insert_result queue_insert(struct rtp *r, const uint8_t *data, size_t len, uint8_t gap_limit, bool *reordered)
{
    audio_lock(r, true);
    const enum insert_result res = queue_insert_locked(r, data, len, gap_limit, reordered);
    audio_lock(r, false);
    if (res == INSERT_LATE)
        log_text(r, "*");
    else if (res == INSERT_DUPLICATE)
        log_text(r, "D");
    return res;
}

_Static_assert(RTP_LOST_WINDOW == 32, "rx_lost_mask holds one bit per sequence number of the window");

/* What the playout did since the last classified packet: whether the queue ran empty, and its lowest length. */
static void take_play_notes(struct rtp *r, bool *drained, uint8_t *play_min)
{
    audio_lock(r, true);
    *drained = r->play_drained;
    *play_min = r->play_min;
    r->play_drained = false;
    r->play_min = RTP_QUEUE_MIN_UNSET;
    audio_lock(r, false);
}

/* Bit k of the lost mask stands for rx_track_seq - 1 - k. Moving the newest packet `step` ahead marks the step - 1 numbers
 * skipped. */
static uint32_t lost_mask_advance(uint32_t mask, uint16_t step)
{
    const uint32_t kept = step < RTP_LOST_WINDOW ? mask << step : 0u;
    const uint32_t skipped = step > RTP_LOST_WINDOW ? 0xffffffffu : (1u << (step - 1u)) - 1u;
    return kept | skipped;
}

static void delay_restart(struct rtp *r, uint32_t ts, uint32_t now)
{
    r->delay_ts0 = ts;
    r->delay_ms0 = now;
    r->delay_min_prev = 0;
    r->delay_min_cur = 0;
    r->stats.delay_cur_ms = 0;
}

/* Transit time relative to the window's reference packet: elapsed arrival time minus elapsed timestamp. The delay is how far
 * it lies above the lowest value of the current and the previous window, a moving baseline: against a fixed one, the clock
 * skew between the two ends would add up over a call. Each window starts at its first packet, so the elapsed times stay
 * short, and the previous minimum is rebased on that packet. */
static void track_delay(struct rtp *r, uint32_t ts, uint32_t now, uint8_t rate_khz)
{
    const uint32_t rx_ms = now - r->delay_ms0;
    const uint32_t tx_ms = (uint32_t)(ts - r->delay_ts0) / rate_khz;
    const int32_t rel = (int32_t)(rx_ms - tx_ms);

    if (rel < r->delay_min_cur)
        r->delay_min_cur = rel;
    const int32_t base = r->delay_min_prev < r->delay_min_cur ? r->delay_min_prev : r->delay_min_cur;
    const uint32_t delay = (uint32_t)rel - (uint32_t)base;
    r->stats.delay_cur_ms = delay;
    if (delay > r->stats.delay_max_ms)
        r->stats.delay_max_ms = delay;
    if (rx_ms >= (uint32_t)RTP_DELAY_WINDOW_MS) {
        r->delay_min_prev = (int32_t)((uint32_t)r->delay_min_cur - (uint32_t)rel);
        r->delay_min_cur = 0;
        r->delay_ts0 = ts;
        r->delay_ms0 = now;
    }
}

/* Statistics for a datagram handed to the queue. Main loop only. Continuity is judged by sequence and timestamp alone (see
 * struct rtp_stats): a network stall keeps the stream continuous, so its losses and its delay are counted. */
static void stats_track_rx(struct rtp *r, uint16_t seq, uint32_t ts, uint16_t frames, uint8_t rate_khz,
                           bool ssrc_changed, enum insert_result res)
{
    if (res == INSERT_DUPLICATE)
        return;

    const bool has_time = (r->hal.now_ms != NULL);
    const uint32_t now = has_time ? r->hal.now_ms(r->hal.ctx) : 0u;
    bool drained;
    uint8_t play_min;

    if (r->rx_track_valid && !ssrc_changed && frames != 0 && frames == r->stats.rx_frames &&
        rate_khz == r->stats.rx_rate_khz) {
        const uint16_t step = (uint16_t)(seq - r->rx_track_seq);
        if (step == 0)
            return;
        if (step >= 0x8000u) {
            /* behind the newest packet: one counted lost has arrived after all (reordered, late or dropped as overflow) */
            const unsigned k = (unsigned)(uint16_t)(r->rx_track_seq - seq) - 1u;
            if (k < RTP_LOST_WINDOW && (r->rx_lost_mask & (1u << k)) != 0) {
                r->rx_lost_mask &= ~(1u << k);
                --r->stats.rx_lost;
            }
            return;
        }
        if ((uint32_t)(ts - r->rx_track_ts) == (uint32_t)step * frames) {
            /* the stream went on: a queue that ran empty since the last packet was an underrun */
            take_play_notes(r, &drained, &play_min);
            if (drained)
                ++r->stats.rx_underrun;
            if (play_min < r->stats.queue_min)
                r->stats.queue_min = play_min;
            r->stats.rx_lost += step - 1u;
            r->rx_lost_mask = lost_mask_advance(r->rx_lost_mask, step);
            if (has_time && (uint32_t)(now - r->rx_track_ms) > (uint32_t)RTP_LONG_GAP_MS)
                ++r->stats.rx_long_gap;
            r->rx_track_seq = seq;
            r->rx_track_ts = ts;
            r->rx_track_ms = now;
            if (has_time && rate_khz != 0)
                track_delay(r, ts, now, rate_khz);
            return;
        }
    }

    /* A new burst. The playout since the last packet belonged to the burst before: it ends by draining the queue. */
    take_play_notes(r, &drained, &play_min);
    if (r->rx_track_valid)
        ++r->stats.rx_resync;
    r->rx_track_valid = true;
    r->rx_track_seq = seq;
    r->rx_track_ts = ts;
    r->rx_track_ms = now;
    r->rx_lost_mask = 0;
    r->stats.rx_frames = frames;
    r->stats.rx_rate_khz = rate_khz;
    delay_restart(r, ts, now);
    if (has_time && rate_khz != 0 && frames != 0)
        r->stats.delay_valid = true;
}

/* Adaptive delay, main loop with the audio interrupt blocked. A late packet or an underrun raises the target at once. After a
 * late packet the new packet's worth of delay comes from playing one packet twice (or from cancelling a pending drop). After an
 * underrun playout has already restarted at the new target (rtp_playout_next waits for it): no repeat. */
static void adapt_raise_locked(struct rtp *r, bool lengthen)
{
    r->ctl_disturbed = true;
    r->ctl_high_run = 0;
    r->ctl_low_run = 0;
    r->ctl_calm_run = 0;
    if (r->target < adapt_ceiling(r)) {
        ++r->target;
        if (lengthen && r->adjust <= 0)
            r->adjust = (int8_t)(r->adjust + 1);
    }
    /* An underrun costs a restart (silence): its target stays for the call. With a target of 2 or less a slow sender clock
     * shows up only as underruns (the level has no room below its steady band), so without this the calm windows would
     * lower the target again and the next underrun would follow. */
    if (!lengthen)
        r->ctl_floor = r->target;
}

/* One window's lowest level (packet times queued after the one playing). The level holds at target - 1 or target - 2 with
 * a steady stream (it depends on when packets arrive within a packet time); jitter only lowers it. So a level at or above the
 * target for RTP_ADAPT_RUN windows is a surplus (the sender's clock is fast, or the path got shorter): drop one packet. A
 * level three or more below the target for as long is a shortfall that has not caused an underrun yet (the sender's clock is
 * slow, or the path got longer): play one packet twice. A stall makes one low window and is ignored. */
static void adapt_window_locked(struct rtp *r, uint8_t level, bool rebuffered, bool disturbed)
{
    adapt_clamp_locked(r);
    if (level == RTP_LEVEL_UNSET || rebuffered || disturbed) {
        r->ctl_high_run = 0;
        r->ctl_low_run = 0;
        return;
    }
    const uint8_t t = r->target;
    r->ctl_high_run = (uint8_t)(level >= t ? r->ctl_high_run + 1u : 0u);
    r->ctl_low_run = (uint8_t)(level + 3u <= t ? r->ctl_low_run + 1u : 0u);
    if (r->ctl_calm_run < RTP_ADAPT_CALM_RUN)
        ++r->ctl_calm_run;
    if (r->adjust != 0)
        return;
    if (r->ctl_high_run >= RTP_ADAPT_RUN) {
        r->adjust = -1;
        r->ctl_high_run = 0;
    } else if (r->ctl_low_run >= RTP_ADAPT_RUN && queue_waiting(r) < r->jitter_depth) {
        r->adjust = 1;
        r->ctl_low_run = 0;
    } else if (r->ctl_calm_run >= RTP_ADAPT_CALM_RUN && t > r->ctl_floor && level + 2u >= t) {
        /* Calm, and the margin was not used: one packet less. */
        --r->target;
        r->adjust = -1;
        r->ctl_calm_run = 0;
    }
}

/* One delay spike usually makes several packets late (they arrive together after their gaps were played), so late packets
 * raise the target once per window: one raise per late packet overshot by the number of packets held up, and the level
 * then took repeats and drops to settle. An underrun always raises it. */
static void adapt_control(struct rtp *r, uint32_t now)
{
    audio_lock(r, true);
    if (r->ctl_underrun || (r->ctl_late && !r->ctl_disturbed))
        adapt_raise_locked(r, !r->ctl_underrun);
    r->ctl_underrun = false;
    r->ctl_late = false;
    const uint32_t elapsed = now - r->ctl_window_ms;
    if (!r->ctl_window_valid || elapsed >= 2u * RTP_ADAPT_WINDOW_MS) {
        /* First packet, or none for a while: start a fresh window. */
        r->ctl_window_valid = true;
        r->ctl_window_ms = now;
        r->ctl_level_min = RTP_LEVEL_UNSET;
        r->ctl_rebuffered = false;
        r->ctl_disturbed = false;
        r->ctl_high_run = 0;
        r->ctl_low_run = 0;
    } else if (elapsed >= RTP_ADAPT_WINDOW_MS) {
        const uint8_t level = r->ctl_level_min;
        const bool rebuffered = r->ctl_rebuffered, disturbed = r->ctl_disturbed;
        r->ctl_window_ms = now;
        r->ctl_level_min = RTP_LEVEL_UNSET;
        r->ctl_rebuffered = false;
        r->ctl_disturbed = false;
        adapt_window_locked(r, level, rebuffered, disturbed);
    }
    audio_lock(r, false);
}

/* The audio stream option was switched back on during the call. The peer's stream went on while its packets were dropped:
 * what follows is a new burst for the statistics (not packets lost and an arrival gap), and a queue that ran empty meanwhile
 * was not an underrun for adaptive delay. */
static void resume_after_audio_off(struct rtp *r)
{
    r->rx_audio_skipped = false;
    r->rx_track_valid = false;
    audio_lock(r, true);
    r->ctl_drained = false;
    audio_lock(r, false);
}

bool rtp_receive(struct rtp *r, const uint8_t src_ip[4], uint16_t src_port,
                 const uint8_t *data, size_t len)
{
    if (!r->open || !r->env->call_active)
        return false;
    if (memcmp(src_ip, r->accept_ip, 4) != 0)
        return false;
    if (len > RTP_PKT_MAX) {
        log_text(r, "rtp: received packet too large\n");
        return false;
    }
    if (len < RTP_DATA_OFFSET || (data[0] & 0x80) == 0)
        return false;
    uint8_t pt = data[1] & 0x7f;
    if (!payload_type_valid(pt)) {
        char text[64];
        (void)fmt_snprintf(text, sizeof text, "rtp: unknown payload type %i\n", pt);
        log_text(r, text);
        return false;
    }

    const uint32_t ssrc = load_be32(&data[8]);
    const uint16_t seq = load_be16(&data[2]);
    if (!ptt_is_stale(r, ssrc, seq))
        apply_remote_ptt(r, data[13]);
    if (r->hal.link_lost_clear != NULL)
        r->hal.link_lost_clear(r->hal.ctx);
    r->rx_activity = RTP_RX_ACTIVITY_TICKS;
    r->rx_timeout = RTP_RX_TIMEOUT_TICKS;

    if (src_port != r->tx_port) {
        char text[48];
        (void)fmt_snprintf(text, sizeof text, "rtp: send port now %d\n", (int)src_port);
        log_text(r, text);
    }
    r->tx_port = src_port;

    if (r->env->log_packets && (load_be16(&data[2]) & 0x3f) == 0)
        log_text(r, "rtp: packet received\n");

    const bool ssrc_changed = (ssrc != r->rx_ssrc);
    if (ssrc_changed) {
        r->rx_ssrc_changed = true;
        r->rx_ssrc = ssrc;
    }

    if (r->env->audio_off) {
        r->rx_audio_skipped = true;
        return false;   /* OpenRRC option: the peer's audio is not played */
    }
    if (r->rx_audio_skipped)
        resume_after_audio_off(r);

    const uint32_t ts = load_be32(&data[4]);
    const uint16_t frames = frame_samples(data);
    const uint8_t rate_khz = payload_rate_khz(pt);
    const unsigned cap = r->smooth && frames != 0 ? (unsigned)rate_khz * RTP_GAP_FILL_MS / frames : 0;
    /* Keep filled gaps inside the late window, even for short packets (24 kHz stereo L16 packets last 3.3 ms). */
    const uint8_t gap_limit = (uint8_t)(cap < GAP_FILL_MAX ? cap : GAP_FILL_MAX);
    ++r->stats.rx_packets;

    if (!r->smooth && r->queue_len >= r->jitter_depth) {
        ++r->stats.rx_overflow;
        stats_track_rx(r, seq, ts, frames, rate_khz, ssrc_changed, INSERT_NO_BUFFER);
        return false;
    }
    bool reordered = false;
    const enum insert_result res = queue_insert(r, data, len, gap_limit, &reordered);
    if (res == INSERT_LATE)
        ++r->stats.rx_late;
    else if (res == INSERT_DUPLICATE)
        ++r->stats.rx_dup;
    else if (res == INSERT_NO_BUFFER)
        ++r->stats.rx_overflow;
    else if (reordered)
        ++r->stats.rx_reordered;
    stats_track_rx(r, seq, ts, frames, rate_khz, ssrc_changed, res);
    if (r->adapt && r->hal.now_ms != NULL)
        adapt_control(r, r->hal.now_ms(r->hal.ctx));
    return res == INSERT_QUEUED;
}

/* Frees the frame played last (slot 0) and moves the frame just played there. With smooth playout the audio interrupt does
 * it when it asks for the next frame; otherwise the main loop does it in rtp_send (v2.95). */
static void pop_played(struct rtp *r)
{
    if (!r->pop_pending)
        return;
    r->pop_pending = false;
    if (r->slot[0] != NULL)
        r->slot[0]->in_use = false;
    for (int i = 0; i < RTP_SLOTS - 1; ++i)
        r->slot[i] = r->slot[i + 1];
    r->slot[RTP_SLOTS - 1] = NULL;
    if (r->queue_len > 0)
        --r->queue_len;
}

/* Compare two actual packets, not the receive statistics: clearing the counters or receiving a packet out of order
 * must not change playout. This runs at packet boundaries, and the receive path has already computed the gap limit. */
static bool continuous_pair(const uint8_t *last, const uint8_t *head, uint16_t step)
{
    const uint16_t frames = frame_samples(head);
    return frames != 0 && (last[1] & 0x7f) == (head[1] & 0x7f) &&
           ((last[13] ^ head[13]) & RTP_FLAG_STEREO) == 0 && load_be32(&last[8]) == load_be32(&head[8]) &&
           frames == frame_samples(last) && (uint32_t)(load_be32(&head[4]) - load_be32(&last[4])) == (uint32_t)step * frames;
}

/* Adaptive delay, audio interrupt: packet times queued after the one now playing (or played as a gap). Missing packets
 * count: they are played as gaps. */
static void note_level(struct rtp *r)
{
    const struct rtp_pkt *newest = r->slot[r->queue_len];
    uint16_t level = 0;
    if (r->queue_len > 0 && newest != NULL)
        level = (uint16_t)(load_be16(&newest->data[2]) - r->last_seq);
    if (level >= 0x8000u)
        level = 0;
    if (level >= RTP_LEVEL_UNSET)
        level = RTP_LEVEL_UNSET - 1u;
    if (level < r->ctl_level_min)
        r->ctl_level_min = (uint8_t)level;
}

/* Adaptive delay: the frame before is played again (+1) or the head is dropped (-1), at a boundary inside a continuous
 * stream with the head next in sequence. Returns true if the frame before is to be played again. */
static bool adapt_adjust(struct rtp *r, struct rtp_pkt **head, struct rtp_frame *out)
{
    const uint16_t seq = load_be16(&(*head)->data[2]);
    if (r->adjust > 0 && load_be16(&r->slot[0]->data[2]) == r->last_seq) {
        /* The head waits a packet time; slot 0 is not freed at the next boundary because nothing is pending. */
        r->adjust = 0;
        ++r->stats.rx_adapt_repeat;
        out->data = r->slot[0]->data;
        out->len = r->slot[0]->len;
        out->splice = true;
        return true;
    }
    if (r->adjust < 0 && r->queue_len >= 2 && load_be16(&r->slot[2]->data[2]) == (uint16_t)(seq + 1u) &&
        continuous_pair((*head)->data, r->slot[2]->data, 1)) {
        r->adjust = 0;
        ++r->stats.rx_adapt_drop;
        (*head)->in_use = false;
        for (unsigned i = 1; i < r->queue_len; ++i)
            r->slot[i] = r->slot[i + 1];
        r->slot[r->queue_len] = NULL;
        --r->queue_len;
        r->last_seq = seq;
        r->ctl_gap_mask = (uint16_t)((unsigned)r->ctl_gap_mask << 1);
        *head = r->slot[1];
        out->splice = true;
    }
    return false;
}

/* Adaptive delay: playout is about to start again. After running empty on the same continuous stream, that is an underrun. */
static bool restart_after_underrun(const struct rtp *r, const struct rtp_pkt *head)
{
    if (!r->ctl_drained || r->slot[0] == NULL)
        return false;
    const uint8_t *last = r->slot[0]->data;
    const uint16_t step = (uint16_t)(load_be16(&head->data[2]) - load_be16(&last[2]));
    return step != 0 && step < 0x8000u && continuous_pair(last, head->data, step);
}

static void note_restart(struct rtp *r, bool underrun)
{
    r->ctl_rebuffered = true;
    if (underrun)
        r->ctl_underrun = true;
    r->ctl_drained = false;
    r->ctl_gap_mask = 0;
    r->adjust = 0;
}

enum rtp_play rtp_playout_next(struct rtp *r, struct rtp_frame *out)
{
    out->splice = false;
    /* Deviation (smooth playout): the interrupt frees the finished frame itself, so a main loop that is late by more than
     * one packet no longer makes it play the frame again. */
    if (r->smooth)
        pop_played(r);
    struct rtp_pkt *head = r->slot[1];
    if (head == NULL) {
        if (!r->prebuffering) {
            r->play_drained = true;     /* stats: an underrun or the end of a burst, told apart at the next packet */
            r->ctl_drained = true;
        }
        r->prebuffering = true;
        r->adjust = 0;
        return RTP_PLAY_NONE;
    }
    if (r->smooth && !r->prebuffering && r->slot[0] != NULL) {
        const uint8_t *last = r->slot[0]->data;
        const uint16_t seq = load_be16(&head->data[2]);
        const uint16_t step = (uint16_t)(seq - load_be16(&last[2]));
        if (step == 0 || step - 1u > head->gap_limit || !continuous_pair(last, head->data, step)) {
            /* New burst or a gap beyond the cap: start again at the configured delay. If the queue already holds that
             * much, playout goes straight on without a pause: crossfade from the last output instead of stepping. */
            r->prebuffering = true;
            out->splice = true;
        } else if (seq != (uint16_t)(r->last_seq + 1u)) {
            /* At a full queue, spending a packet time without consuming the head makes the next arrival overflow,
             * creating another hole to fill. Play the head now and crossfade across the skipped audio. Nothing is
             * playing at this point, so every queued packet counts as waiting. */
            if (r->queue_len >= r->jitter_depth) {
                out->splice = true;
                r->ctl_gap_mask = 0;
            } else {
                r->last_seq = (uint16_t)(r->last_seq + 1u);
                r->ctl_gap_mask = (uint16_t)(((unsigned)r->ctl_gap_mask << 1) | 1u);
                ++r->stats.rx_gap_filled;
                if (r->conceal)
                    ++r->stats.rx_concealed;
                if (r->adapt)
                    note_level(r);
                return RTP_PLAY_GAP;
            }
        } else if (r->adapt && r->adjust != 0 && adapt_adjust(r, &head, out)) {
            note_level(r);
            return RTP_PLAY_FRAME;
        }
    }
    const uint8_t start = r->adapt ? r->target : r->jitter_start;
    if (r->prebuffering && r->slot[start] == NULL)
        return RTP_PLAY_NONE;
    if (r->prebuffering && r->adapt) {
        /* An underrun raises the target by one (adapt_control, at the next packet) without a repeat, which assumes the
         * delayed packets arrived together and refilled the queue. When the sender's clock is slow they do not: playout
         * would restart a packet short of the new target, and the next underrun would follow. Restart at the new
         * target instead; after a stall the queue usually holds it already. */
        const bool underrun = restart_after_underrun(r, head);
        if (underrun && start < adapt_ceiling(r) && r->slot[start + 1u] == NULL)
            return RTP_PLAY_NONE;
        note_restart(r, underrun);
    }
    if (r->pop_pending)
        ++r->stats.rx_main_stall;
    if (r->queue_len < r->play_min)
        r->play_min = r->queue_len;
    r->prebuffering = false;
    r->pop_pending = true;
    r->last_seq = load_be16(&head->data[2]);
    r->last_seq_valid = true;
    r->ctl_gap_mask = (uint16_t)((unsigned)r->ctl_gap_mask << 1);
    if (r->adapt)
        note_level(r);
    out->data = head->data;
    out->len = head->len;
    return RTP_PLAY_FRAME;
}

uint8_t *rtp_tx_acquire(struct rtp *r)
{
    if (!r->open)
        return NULL;
    const uint8_t next = (uint8_t)((r->tx_cur + 1u) & 1u);
    if (next == r->tx_sending) {
        /* rtp_send is still sending the other buffer (the main loop is a whole frame late): refill the current one, its
         * finished frame is dropped, and the frame on its way out stays intact. */
        return r->tx_buf[r->tx_cur];
    }
    r->tx_ready = r->tx_cur;
    r->tx_cur = next;
    return r->tx_buf[r->tx_cur];
}

/* Decide whether this frame is sent. While the audio is not needed only one frame per
 * RTP_HOLD_TICKS goes out. */
static bool throttle_allows(struct rtp *r)
{
    const struct rtp_env *e = r->env;
    if (e->mode == RTP_MODE_NONE && !e->audio_off)
        return true;

    bool quiet;
    if (e->control_panel) {
        bool no_ptt = (e->mode == RTP_MODE_AUDIO_ONLY) ? true : (e->ptt_state == 0);
        quiet = e->tx_mode != RTP_TX_CONTINUOUS && no_ptt;
    } else {
        quiet = e->tx_mode != RTP_TX_CONTINUOUS && (e->mode == RTP_MODE_AUDIO_ONLY || e->ptt_state == 1);
        if (!quiet && e->tx_mode == RTP_TX_SQUELCH)
            quiet = e->rx_silent;
    }
    /* OpenRRC option: no audio stream. A control panel keeps sending while it holds PTT: the flag rides on the frames. */
    if (e->audio_off && !(e->control_panel && e->ptt_state != 0))
        quiet = true;
    if (!quiet)
        return true;
    if (r->hold != 0)
        return false;
    if (e->log_ptt)
        log_text(r, e->control_panel ? "rtp: control panel keep-alive, PTT off\n" : "rtp: radio unit keep-alive, PTT on\n");
    r->hold = RTP_HOLD_TICKS;
    return true;
}

static uint16_t body_len(enum sample_class cls, uint16_t count, bool stereo)
{
    switch (cls) {
    case CLASS_16BIT: return (uint16_t)(count * 2u + 4u);
    case CLASS_12BIT: return (uint16_t)((count * 3u) / 2u + 4u);
    case CLASS_4BIT: return (uint16_t)(count / 2u + (stereo ? 12u : 8u));
    case CLASS_8BIT: break;
    }
    return (uint16_t)(count + 4u);
}

static void send_frame(struct rtp *r, uint8_t *pkt)
{
    const struct rtp_env *e = r->env;
    if (e->ptt_state != 0 && e->control_panel) {
        pkt[13] |= RTP_FLAG_PTT;
        if (e->alt_ptt)
            pkt[13] |= RTP_FLAG_PTT_ALT;
    }

    pkt[0] = 0x80;
    uint16_t samples = (uint16_t)(pkt[14] | (pkt[15] << 8));
    r->tx_ts += samples;
    bool stereo = (pkt[13] & RTP_FLAG_STEREO) != 0;
    uint16_t count = stereo ? (uint16_t)((samples & 0x7fffu) << 1) : samples;

    enum sample_class cls = classify(pkt[1]);
    uint16_t n2 = body_len(cls, count, stereo);
    size_t total = (size_t)RTP_HEADER_LEN + n2;
    if (total > RTP_PKT_MAX)
        return;

    if (e->audio_off || (e->mode == RTP_MODE_AUDIO_ONLY && e->tx_mode != RTP_TX_CONTINUOUS)) {
        /* n2 is 16 bit and wraps for an absurd sample count: no data bytes then. */
        size_t data_len = n2 > RTP_FRAME_HEADER_LEN ? (size_t)n2 - RTP_FRAME_HEADER_LEN : 0;
        if (cls == CLASS_16BIT)
            memset(&pkt[RTP_DATA_OFFSET], SILENCE_PCM, data_len);
        else if (cls == CLASS_8BIT)
            memset(&pkt[RTP_DATA_OFFSET], SILENCE_ALAW, data_len);
        else if (e->audio_off)
            /* The audio-only mode sends 12 bit and ADPCM frames as produced (v2.95); the OpenRRC option must not send
             * any audio. Zero bytes are silence in both: 12 bit samples of 0, and ADPCM state 0 with codes of 0. */
            memset(&pkt[RTP_DATA_OFFSET], 0, data_len);
    }

    store_be32(&pkt[4], r->tx_ts);
    store_be32(&pkt[8], RTP_TX_SSRC);
    if (e->log_packets && (load_be16(&pkt[2]) & 0x3f) == 0)
        log_text(r, "rtp: packet sent\n");
    r->hal.udp_send(r->hal.ctx, r->dest_ip, r->tx_port, pkt, total);
}

void rtp_send(struct rtp *r)
{
    audio_lock(r, true);
    if (!r->smooth)
        pop_played(r);
    const uint8_t ready = r->tx_ready;
    r->tx_ready = NO_BUFFER;
    if (ready < 2)
        r->tx_sending = ready;
    audio_lock(r, false);
    if (ready >= 2)
        return;
    if (r->open && !r->env->tx_inhibit && throttle_allows(r))
        send_frame(r, r->tx_buf[ready]);
    audio_lock(r, true);
    r->tx_sending = NO_BUFFER;
    audio_lock(r, false);
}

void rtp_hold_tick(struct rtp *r)
{
    if (r->hold != 0)
        --r->hold;
}

void rtp_stats_snapshot(const struct rtp *r, struct rtp_stats *out)
{
    audio_lock(r, true);
    *out = r->stats;
    audio_lock(r, false);
}

void rtp_stats_reset(struct rtp *r)
{
    audio_lock(r, true);
    stats_reset_locked(r);
    audio_lock(r, false);
}
