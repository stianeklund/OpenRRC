/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "rtp.h"
#include "util/fmt.h"

#include <string.h>

enum {
    NO_BUFFER = 0xff,
    SEQ_LATE_LIMIT = 0xfff0,    /* (seq - last - 1) above this = late */
    SEQ_REORDER_FROM = 0xfff0,  /* (seq - queued) at or above this = seq precedes the entry */
    SILENCE_ALAW = 0x55,
    SILENCE_PCM = 0x00,
    CLASS_MASK_16BIT = 0x0492,  /* payload types 102,105,108,111 (bit = pt - 101) */
    CLASS_MASK_12BIT = 0x0249,  /* 101,104,107,110 */
    CLASS_MASK_4BIT = 0x1800,   /* 112,113 */
    CLASS_RANGE = 13            /* pt - 101 outside 0..12 is the 8 bit class */
};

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
}

uint8_t rtp_set_jitter_depth(struct rtp *r, uint8_t depth)
{
    if (depth >= 1 && depth <= RTP_JITTER_DEPTH_MAX)
        r->jitter_depth = depth;
    return r->jitter_depth;
}

uint8_t rtp_set_jitter_start(struct rtp *r, uint8_t start)
{
    if (start >= 1 && start < r->jitter_depth && start <= RTP_JITTER_DEPTH_MAX - 1)
        r->jitter_start = start;
    return r->jitter_start;
}

void rtp_set_tos(struct rtp *r, uint8_t tos) { r->tos = (uint8_t)(tos << 2); }

uint32_t rtp_jitter_delay_ms(const struct rtp *r, uint8_t packet_ms)
{
    return (uint32_t)packet_ms * r->jitter_start;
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

    if (!r->hal.udp_open(r->hal.ctx, local_port, r->tos)) {
        log_text(r, "rtp: cannot open the UDP socket\n");
        r->open = false;
        return false;
    }
    audio_lock(r, true);
    r->open = true;
    release_slots(r);
    r->queue_len = 0;
    r->pop_pending = false;
    r->prebuffering = true;
    r->tx_cur = NO_BUFFER;
    r->tx_ready = NO_BUFFER;
    r->tx_sending = NO_BUFFER;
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
    r->queue_len = 0;
    r->pop_pending = false;
    r->tx_cur = NO_BUFFER;
    r->tx_ready = NO_BUFFER;
    r->tx_sending = NO_BUFFER;
    audio_lock(r, false);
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

/* Insert in sequence order (16-bit wrap aware). Runs with the audio interrupt blocked (it reads the slots and sets last_seq). */
static enum insert_result queue_insert_locked(struct rtp *r, const uint8_t *data, size_t len)
{
    uint16_t seq = load_be16(&data[2]);

    if (r->queue_len > 0) {
        if ((uint16_t)(seq - r->last_seq - 1u) > SEQ_LATE_LIMIT)
            return INSERT_LATE;
    }

    unsigned pos = (unsigned)r->queue_len + 1u;
    for (unsigned i = r->queue_len; i >= 1; --i) {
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

    for (unsigned j = (unsigned)r->queue_len + 1u; j > pos; --j)
        r->slot[j] = r->slot[j - 1];
    r->slot[pos] = pkt;
    ++r->queue_len;
    return INSERT_QUEUED;
}

/* Returns true if queued. The log lines go out after the interrupt is unblocked. */
static bool queue_insert(struct rtp *r, const uint8_t *data, size_t len)
{
    audio_lock(r, true);
    const enum insert_result res = queue_insert_locked(r, data, len);
    audio_lock(r, false);
    if (res == INSERT_LATE)
        log_text(r, "*");
    else if (res == INSERT_DUPLICATE)
        log_text(r, "D");
    return res == INSERT_QUEUED;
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

    uint32_t ssrc = ((uint32_t)data[8] << 24) | ((uint32_t)data[9] << 16) | ((uint32_t)data[10] << 8) | data[11];
    if (ssrc != r->rx_ssrc) {
        r->rx_ssrc_changed = true;
        r->rx_ssrc = ssrc;
    }

    if (r->env->audio_off)
        return false;   /* OpenRRC option: the peer's audio is not played */
    if (r->queue_len >= r->jitter_depth)
        return false;
    return queue_insert(r, data, len);
}

bool rtp_playout_next(struct rtp *r, struct rtp_frame *out)
{
    const struct rtp_pkt *head = r->slot[1];
    if (head == NULL) {
        r->prebuffering = true;
        return false;
    }
    if (r->prebuffering && r->slot[r->jitter_start] == NULL)
        return false;
    r->prebuffering = false;
    r->pop_pending = true;
    r->last_seq = load_be16(&head->data[2]);
    out->data = head->data;
    out->len = head->len;
    return true;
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
