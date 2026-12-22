/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/rtp/rtp.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

static const uint8_t PEER[4] = {192, 168, 1, 50};
static const uint8_t OTHER[4] = {192, 168, 1, 51};

struct fake {
    int opens, closes, sends, ptt_calls, clears;
    uint16_t open_port;
    uint8_t open_tos;
    bool open_ok;
    uint8_t sent[RTP_PKT_MAX];
    size_t sent_len;
    uint8_t sent_ip[4];
    uint16_t sent_port;
    enum rtp_rx_ptt ptt_last;
    char logs[512];
    /* Audio interrupt model: blocked between audio_lock(true) and the matching (false); one raised inside a locked section
     * (tick_on_lock) runs when the outermost section ends, as the VIC delivers a masked source once it is enabled again. */
    int lock_depth, locks;
    void (*tick_on_lock)(void);
    bool tick_pending;
    void (*tick_in_send)(void);         /* audio tick while udp_send runs (outside any locked section) */
    uint32_t now_ms;
};

static struct fake fk;
static struct rtp_env env;
static struct rtp rtp;

static bool f_open(void *c, uint16_t port, uint8_t tos)
{
    (void)c;
    ++fk.opens;
    fk.open_port = port;
    fk.open_tos = tos;
    return fk.open_ok;
}
static void f_close(void *c) { (void)c; ++fk.closes; }
static void f_send(void *c, const uint8_t ip[4], uint16_t port, const uint8_t *d, size_t n)
{
    (void)c;
    if (fk.tick_in_send != NULL) {
        void (*tick)(void) = fk.tick_in_send;
        fk.tick_in_send = NULL;
        tick();
    }
    ++fk.sends;
    memcpy(fk.sent, d, n);
    fk.sent_len = n;
    memcpy(fk.sent_ip, ip, 4);
    fk.sent_port = port;
}
static void f_ptt(void *c, enum rtp_rx_ptt s) { (void)c; ++fk.ptt_calls; fk.ptt_last = s; }
static void f_clear(void *c) { (void)c; ++fk.clears; }
static uint32_t f_now_ms(void *c) { (void)c; return fk.now_ms; }
static void f_audio_lock(void *c, bool locked)
{
    (void)c;
    if (locked) {
        if (fk.lock_depth++ == 0) {
            ++fk.locks;
            fk.tick_pending = fk.tick_on_lock != NULL;
        }
        return;
    }
    if (--fk.lock_depth == 0 && fk.tick_pending) {
        void (*tick)(void) = fk.tick_on_lock;
        fk.tick_on_lock = NULL;
        fk.tick_pending = false;
        tick();
    }
}
static void f_log(void *c, uint8_t tag, const char *t)
{
    (void)tag;
    (void)c;
    size_t used = strlen(fk.logs), n = strlen(t);
    if (used + n < sizeof fk.logs)
        memcpy(&fk.logs[used], t, n + 1);
}

static void setup(void)
{
    struct rtp_hal hal = {NULL, f_open, f_close, f_send, f_ptt, f_clear, f_log, NULL, f_audio_lock, f_now_ms};
    memset(&fk, 0, sizeof fk);
    fk.open_ok = true;
    memset(&env, 0, sizeof env);
    env.call_active = true;
    env.mode = 2;
    rtp_init(&rtp, &hal, &env);
}

static void enable(void)
{
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
}

static size_t make_pkt(uint8_t *b, uint8_t pt, uint16_t seq, uint8_t flags, uint32_t ssrc, size_t len)
{
    memset(b, 0, len);
    b[0] = 0x80;
    b[1] = pt;
    b[2] = (uint8_t)(seq >> 8);
    b[3] = (uint8_t)seq;
    b[8] = (uint8_t)(ssrc >> 24);
    b[9] = (uint8_t)(ssrc >> 16);
    b[10] = (uint8_t)(ssrc >> 8);
    b[11] = (uint8_t)ssrc;
    b[13] = flags;
    b[16] = (uint8_t)seq;  /* marker byte in the data to identify the frame */
    return len;
}

static bool rx(uint16_t seq)
{
    uint8_t b[40];
    size_t n = make_pkt(b, 100, seq, 0, 1, sizeof b);
    return rtp_receive(&rtp, PEER, 13001, b, n);
}

static int play_seq(void)
{
    struct rtp_frame f;
    if (rtp_playout_next(&rtp, &f) != RTP_PLAY_FRAME)
        return -1;
    int s = (f.data[2] << 8) | f.data[3];
    rtp_send(&rtp);
    return s;
}

static void defaults_and_setters(void)
{
    setup();
    CHECK_EQ_INT(4, rtp_set_jitter_depth(&rtp, 0));
    CHECK_EQ_INT(3, rtp_set_jitter_start(&rtp, 0));
    CHECK_EQ_INT(4, rtp_set_jitter_depth(&rtp, 17));
    CHECK_EQ_INT(16, rtp_set_jitter_depth(&rtp, 16));
    CHECK_EQ_INT(1, rtp_set_jitter_depth(&rtp, 1));
    CHECK_EQ_INT(1, rtp.jitter_depth);
    CHECK_EQ_INT(1, rtp.jitter_start);               /* pulled down from 3: a start of 3 never fills a buffer of 1 */
    CHECK_EQ_INT(1, rtp_set_jitter_start(&rtp, 1));  /* start must be < depth: rejected, 1 stays */
    rtp_set_jitter_depth(&rtp, 8);
    CHECK_EQ_INT(7, rtp_set_jitter_start(&rtp, 7));
    CHECK_EQ_INT(7, rtp_set_jitter_start(&rtp, 8));
    CHECK_EQ_INT(7, rtp_set_jitter_start(&rtp, 0));
    rtp_set_jitter_depth(&rtp, 16);
    CHECK_EQ_INT(15, rtp_set_jitter_start(&rtp, 15));
    CHECK_EQ_INT(15, rtp_set_jitter_start(&rtp, 16));
    CHECK_EQ_INT(300, rtp_jitter_delay_ms(&rtp, 20));
    rtp_set_tos(&rtp, 46);
    CHECK_EQ_INT(184, rtp.tos);
}

static void enable_disable(void)
{
    setup();
    rtp_set_tos(&rtp, 46);
    uint8_t dest[4] = {10, 0, 0, 7};
    CHECK(rtp_enable(&rtp, dest, 20000, dest, 13001));
    CHECK_EQ_INT(13001, fk.open_port);
    CHECK_EQ_INT(184, fk.open_tos);
    CHECK_EQ_STR("rtp: enable, send to 10.0.0.7:20000, accept 10.0.0.7, local port 13001\n", fk.logs);
    CHECK_EQ_INT(20000, rtp_tx_port(&rtp));
    CHECK_EQ_INT(13001, rtp_local_port(&rtp));
    CHECK(rtp.prebuffering);

    env.ptt_state = 1;
    rtp.rx_timeout = 30;
    rtp.rx_activity = 2;
    fk.logs[0] = 0;
    rtp_disable(&rtp);
    CHECK_EQ_STR("rtp: disable\n", fk.logs);
    CHECK_EQ_INT(1, fk.closes);
    CHECK_EQ_INT(0, env.ptt_state);
    CHECK_EQ_INT(0, rtp.rx_timeout);
    CHECK_EQ_INT(0, rtp.rx_activity);
    CHECK_EQ_INT(1, fk.clears);

    rtp_disable(&rtp);  /* second disable: counters only, no socket action */
    CHECK_EQ_INT(1, fk.closes);
    CHECK_EQ_INT(2, fk.clears);
    CHECK(rtp_tx_acquire(&rtp) == NULL);
}

static void enable_failure(void)
{
    setup();
    fk.open_ok = false;
    CHECK(!rtp_enable(&rtp, PEER, 1, PEER, 2));
    CHECK(strstr(fk.logs, "rtp: cannot open the UDP socket\n") != NULL);
    CHECK(!rx(1));
}

static void rx_filters(void)
{
    uint8_t b[64];
    setup();
    enable();
    size_t n = make_pkt(b, 100, 1, 0, 1, 32);

    env.call_active = false;
    CHECK(!rtp_receive(&rtp, PEER, 13001, b, n));
    CHECK_EQ_INT(0, rtp.rx_timeout);
    env.call_active = true;

    CHECK(!rtp_receive(&rtp, OTHER, 13001, b, n));
    CHECK_EQ_INT(0, rtp.rx_timeout);
    CHECK_EQ_INT(0, fk.ptt_calls);

    CHECK(!rtp_receive(&rtp, PEER, 13001, b, 15));  /* shorter than the frame header */
    b[0] = 0x40;
    CHECK(!rtp_receive(&rtp, PEER, 13001, b, n));   /* bit 7 clear */
    b[0] = 0xc0;                                    /* only bit 7 matters */
    CHECK(rtp_receive(&rtp, PEER, 13001, b, n));
    CHECK_EQ_INT(1, rtp.queue_len);

    uint8_t big[RTP_PKT_MAX + 1];
    n = make_pkt(big, 100, 2, 0, 1, sizeof big);
    CHECK(!rtp_receive(&rtp, PEER, 13001, big, n));
    CHECK(strstr(fk.logs, "rtp: received packet too large\n") != NULL);
    n = make_pkt(big, 100, 3, 0, 1, RTP_PKT_MAX);
    CHECK(rtp_receive(&rtp, PEER, 13001, big, n));
}

static void rx_payload_types(void)
{
    uint8_t b[32];
    for (int pt = 0; pt < 128; ++pt) {
        setup();
        enable();
        size_t n = make_pkt(b, (uint8_t)pt, 1, 0, 1, sizeof b);
        bool want = pt == 8 || (pt >= 100 && pt <= 113);
        CHECK_EQ_INT(want, rtp_receive(&rtp, PEER, 13001, b, n));
        if (!want) {
            char exp[64];
            (void)snprintf(exp, sizeof exp, "rtp: unknown payload type %i\n", pt);
            CHECK(strstr(fk.logs, exp) != NULL);
        }
    }
    setup();
    enable();
    make_pkt(b, 0x80 | 100, 1, 0, 1, sizeof b);  /* marker bit is ignored */
    CHECK(rtp_receive(&rtp, PEER, 13001, b, sizeof b));
}

static void rx_side_effects(void)
{
    uint8_t b[32];
    setup();
    enable();
    fk.logs[0] = 0;
    size_t n = make_pkt(b, 100, 5, 0, 1, sizeof b);
    CHECK(rtp_receive(&rtp, PEER, 40000, b, n));
    CHECK_EQ_INT(40000, rtp_tx_port(&rtp));
    CHECK_EQ_STR("rtp: send port now 40000\n", fk.logs);
    CHECK_EQ_INT(3, rtp.rx_activity);
    CHECK_EQ_INT(60, rtp.rx_timeout);
    CHECK_EQ_INT(60, rtp_activity_counter(&rtp));
    CHECK_EQ_INT(1, fk.clears);
    fk.logs[0] = 0;
    CHECK(rtp_receive(&rtp, PEER, 40000, b, n) == false);  /* duplicate */
    CHECK_EQ_STR("D", fk.logs);

    /* transmit goes to the new port */
    uint8_t *t = rtp_tx_acquire(&rtp);
    make_pkt(t, 100, 1, 0, 0, 20);
    rtp_tx_acquire(&rtp);
    rtp_send(&rtp);
    CHECK_EQ_INT(40000, fk.sent_port);
    CHECK(memcmp(fk.sent_ip, PEER, 4) == 0);
}

static void rx_log_every_64(void)
{
    setup();
    enable();
    env.log_packets = true;
    rx(64);
    CHECK_EQ_STR("rtp: enable, send to 192.168.1.50:13001, accept 192.168.1.50, local port 13001\nrtp: packet received\n", fk.logs);
    fk.logs[0] = 0;
    rx(65);
    CHECK_EQ_STR("", fk.logs);
}

static void rx_ptt_mapping(void)
{
    uint8_t b[32];
    setup();
    enable();
    size_t n;

    n = make_pkt(b, 100, 1, 2, 1, sizeof b);
    CHECK(rtp_receive(&rtp, PEER, 13001, b, n));
    CHECK_EQ_INT(RTP_RX_PTT_ON, fk.ptt_last);
    n = make_pkt(b, 100, 2, 4, 1, sizeof b);
    rtp_receive(&rtp, PEER, 13001, b, n);
    CHECK_EQ_INT(RTP_RX_PTT_ON_ALT, fk.ptt_last);
    n = make_pkt(b, 100, 3, 6, 1, sizeof b);
    rtp_receive(&rtp, PEER, 13001, b, n);
    CHECK_EQ_INT(RTP_RX_PTT_ON_ALT, fk.ptt_last);
    n = make_pkt(b, 100, 4, 1, 1, sizeof b);  /* stereo bit only */
    rtp_receive(&rtp, PEER, 13001, b, n);
    CHECK_EQ_INT(RTP_RX_PTT_RELEASE, fk.ptt_last);
    CHECK_EQ_INT(4, fk.ptt_calls);

    /* ignored on a control panel and in modes 0 and 11 */
    env.control_panel = true;
    n = make_pkt(b, 100, 5, 2, 1, sizeof b);
    rtp_receive(&rtp, PEER, 13001, b, n);
    env.control_panel = false;
    env.mode = 0;
    n = make_pkt(b, 100, 6, 2, 1, sizeof b);
    rtp_receive(&rtp, PEER, 13001, b, n);
    env.mode = 11;
    n = make_pkt(b, 100, 7, 2, 1, sizeof b);
    rtp_receive(&rtp, PEER, 13001, b, n);
    CHECK_EQ_INT(4, fk.ptt_calls);

    /* rejected packets never key the radio (deviation D1) */
    env.mode = 2;
    n = make_pkt(b, 100, 8, 2, 1, sizeof b);
    CHECK(!rtp_receive(&rtp, OTHER, 13001, b, n));
    CHECK_EQ_INT(4, fk.ptt_calls);
}

/* A copy or a late packet from before the release must not key the transmitter again (deviation from v2.95). */
static void rx_ptt_ignores_old_packets(void)
{
    uint8_t b[32];
    setup();
    enable();
#define PTT_PKT(seq, flags, ssrc) (void)rtp_receive(&rtp, PEER, 13001, b, make_pkt(b, 100, (seq), (flags), (ssrc), sizeof b))
    PTT_PKT(65534, 2, 1);
    PTT_PKT(65535, 2, 1);
    CHECK_EQ_INT(RTP_RX_PTT_ON, fk.ptt_last);
    PTT_PKT(1, 0, 1);                      /* released, number 0 is late */
    CHECK_EQ_INT(RTP_RX_PTT_RELEASE, fk.ptt_last);
    const int calls = fk.ptt_calls;
    PTT_PKT(0, 2, 1);
    PTT_PKT(65535, 2, 1);
    PTT_PKT(1, 0, 1);
    CHECK_EQ_INT(calls, fk.ptt_calls);
    PTT_PKT(2, 2, 1);
    CHECK_EQ_INT(RTP_RX_PTT_ON, fk.ptt_last);

    PTT_PKT(1, 0, 7);                      /* another sender numbers on its own */
    CHECK_EQ_INT(RTP_RX_PTT_RELEASE, fk.ptt_last);
    PTT_PKT(5000, 2, 7);
    PTT_PKT(10, 0, 7);                     /* far back: the sender started over */
    CHECK_EQ_INT(RTP_RX_PTT_RELEASE, fk.ptt_last);

    PTT_PKT(11, 2, 7);
    enable();                              /* a new call starts without history */
    PTT_PKT(11, 0, 7);
    CHECK_EQ_INT(RTP_RX_PTT_RELEASE, fk.ptt_last);
#undef PTT_PKT
}

static void ssrc_tracking(void)
{
    uint8_t b[32];
    setup();
    enable();
    rtp.rx_ssrc_changed = false;
    size_t n = make_pkt(b, 100, 1, 0, 0xdeadbeef, sizeof b);
    rtp_receive(&rtp, PEER, 13001, b, n);
    CHECK(rtp.rx_ssrc_changed);
    CHECK(rtp.rx_ssrc == 0xdeadbeefu);
    rtp.rx_ssrc_changed = false;
    n = make_pkt(b, 100, 2, 0, 0xdeadbeef, sizeof b);
    rtp_receive(&rtp, PEER, 13001, b, n);
    CHECK(!rtp.rx_ssrc_changed);
    n = make_pkt(b, 100, 3, 0, 7, sizeof b);
    rtp_receive(&rtp, PEER, 13001, b, n);
    CHECK(rtp.rx_ssrc_changed);
    CHECK_EQ_INT(3, rtp.queue_len);  /* a new SSRC does not flush the queue */
}

static void playout_prebuffers(void)
{
    setup();
    enable();
    CHECK_EQ_INT(-1, play_seq());
    rx(1);
    rx(2);
    CHECK_EQ_INT(-1, play_seq());  /* start threshold is 3 */
    CHECK(rtp.prebuffering);
    rx(3);
    CHECK_EQ_INT(1, play_seq());
    CHECK_EQ_INT(2, play_seq());
    CHECK_EQ_INT(3, play_seq());
    CHECK_EQ_INT(-1, play_seq());   /* underrun */
    CHECK(rtp.prebuffering);
    rx(4);
    rx(5);
    CHECK_EQ_INT(-1, play_seq());   /* refills to 3 again */
    rx(6);
    CHECK_EQ_INT(4, play_seq());
    rx(7);
    CHECK_EQ_INT(5, play_seq());
    CHECK_EQ_INT(6, play_seq());
    CHECK_EQ_INT(7, play_seq());
    CHECK_EQ_INT(0, rtp.queue_len);
}

static void playout_repeats_without_send(void)
{
    struct rtp_frame f;
    setup();
    enable();
    rx(1); rx(2); rx(3);
    CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
    CHECK_EQ_INT(1, f.data[3]);
    CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));  /* not removed until rtp_send() */
    CHECK_EQ_INT(1, f.data[3]);
    CHECK_EQ_INT(40, f.len);
    rtp_send(&rtp);
    CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
    CHECK_EQ_INT(2, f.data[3]);
}

static void reorder_and_duplicates(void)
{
    setup();
    enable();
    rx(10);
    rx(12);
    rx(11);
    CHECK_EQ_INT(3, rtp.queue_len);
    fk.logs[0] = 0;
    CHECK(!rx(11));
    CHECK_EQ_STR("D", fk.logs);
    CHECK_EQ_INT(3, rtp.queue_len);
    CHECK_EQ_INT(10, play_seq());
    CHECK_EQ_INT(11, play_seq());
    CHECK_EQ_INT(12, play_seq());
}

static void sequence_wraparound(void)
{
    setup();
    enable();
    rtp_set_jitter_depth(&rtp, 8);
    rtp_set_jitter_start(&rtp, 1);
    rx(65530);
    CHECK_EQ_INT(65530, play_seq());
    rtp_set_jitter_start(&rtp, 4);
    rx(65535);
    rx(1);
    rx(65534);
    rx(0);
    CHECK_EQ_INT(65534, play_seq());
    CHECK_EQ_INT(65535, play_seq());
    CHECK_EQ_INT(0, play_seq());
    CHECK_EQ_INT(1, play_seq());
}

static void late_frames_dropped(void)
{
    setup();
    enable();
    rx(100); rx(101); rx(102);
    CHECK_EQ_INT(100, play_seq());
    rx(103);
    fk.logs[0] = 0;
    CHECK(!rx(100));  /* equal to the last played */
    CHECK_EQ_STR("*", fk.logs);
    CHECK(!rx(86));   /* 14 behind: late */
    CHECK(rx(85));    /* 15 behind: still accepted, but more than 16 behind the queue tail */
    CHECK_EQ_INT(4, rtp.queue_len);
    CHECK_EQ_INT(101, play_seq());  /* so it is appended unsorted (reorder window is 16) */
}

static void late_check_needs_nonempty_queue(void)
{
    setup();
    enable();
    rx(100); rx(101); rx(102);
    play_seq(); play_seq(); play_seq();
    CHECK_EQ_INT(0, rtp.queue_len);
    CHECK(rx(90));  /* empty queue: no lateness test */
    CHECK_EQ_INT(1, rtp.queue_len);
}

static void queue_full_drops(void)
{
    setup();
    enable();
    rtp_set_jitter_depth(&rtp, 2);
    rtp_set_jitter_start(&rtp, 1);
    CHECK(rx(1));
    CHECK(rx(2));
    CHECK(!rx(3));
    CHECK_EQ_INT(2, rtp.queue_len);
    CHECK_EQ_INT(1, play_seq());
    CHECK(rx(3));  /* room again after the pop */
    CHECK_EQ_INT(2, play_seq());
    CHECK_EQ_INT(3, play_seq());
}

static void pool_never_leaks(void)
{
    setup();
    enable();
    rtp_set_jitter_depth(&rtp, 16);
    rtp_set_jitter_start(&rtp, 2);
    uint16_t seq = 1;
    for (int round = 0; round < 200; ++round) {
        rx(seq++);
        rx(seq++);
        if (play_seq() < 0)
            continue;
    }
    for (int i = 0; i < 40; ++i)
        play_seq();
    int used = 0;
    for (int i = 0; i < RTP_SLOTS; ++i)
        used += rtp.pool[i].in_use;
    CHECK(used <= RTP_JITTER_DEPTH_MAX);
    rtp_disable(&rtp);
    used = 0;
    for (int i = 0; i < RTP_SLOTS; ++i)
        used += rtp.pool[i].in_use;
    CHECK_EQ_INT(0, used);
}

static void tx_double_buffer(void)
{
    setup();
    enable();
    uint8_t *a = rtp_tx_acquire(&rtp);
    CHECK(a != NULL);
    rtp_send(&rtp);  /* nothing ready yet */
    CHECK_EQ_INT(0, fk.sends);
    uint8_t *b = rtp_tx_acquire(&rtp);
    CHECK(b != NULL && b != a);
    make_pkt(a, 100, 1, 0, 0, 20);
    rtp_send(&rtp);
    CHECK_EQ_INT(1, fk.sends);
    rtp_send(&rtp);  /* consumed: no resend */
    CHECK_EQ_INT(1, fk.sends);
    CHECK(rtp_tx_acquire(&rtp) == a);
}

/* Fill a frame the way the audio engine does and send it through the pipeline. */
static void send_audio(uint8_t pt, uint8_t flags, uint16_t samples, uint16_t seq)
{
    uint8_t *t = rtp_tx_acquire(&rtp);
    make_pkt(t, pt, seq, flags, 0, RTP_PKT_MAX);
    memset(&t[16], 0xAA, RTP_PKT_MAX - 16);
    t[14] = (uint8_t)samples;
    t[15] = (uint8_t)(samples >> 8);
    t[0] = 0;
    rtp_tx_acquire(&rtp);
    rtp_send(&rtp);
}

static void tx_header_and_lengths(void)
{
    setup();
    env.mode = 2;
    env.tx_mode = RTP_TX_CONTINUOUS;
    enable();
    fk.sends = 0;

    send_audio(102, 0, 80, 7);  /* L16MB mono 80 samples */
    CHECK_EQ_INT(1, fk.sends);
    CHECK_EQ_INT(12 + 164, fk.sent_len);
    CHECK_EQ_INT(0x80, fk.sent[0]);
    CHECK_EQ_INT(102, fk.sent[1]);
    CHECK_EQ_INT(0, fk.sent[2]);
    CHECK_EQ_INT(7, fk.sent[3]);
    CHECK_EQ_INT(0x12, fk.sent[8]);
    CHECK_EQ_INT(0x34, fk.sent[9]);
    CHECK_EQ_INT(0x56, fk.sent[10]);
    CHECK_EQ_INT(0x78, fk.sent[11]);
    CHECK_EQ_INT(80, fk.sent[7]);  /* timestamp includes the current frame */
    CHECK_EQ_INT(0, fk.sent[4] | fk.sent[5] | fk.sent[6]);
    CHECK_EQ_INT(13001, fk.sent_port);

    send_audio(102, 0, 80, 8);
    CHECK_EQ_INT(160, fk.sent[7]);
    send_audio(102, 0, 100, 9);
    CHECK_EQ_INT(260 & 0xff, fk.sent[7]);
    CHECK_EQ_INT(1, fk.sent[6]);

    send_audio(102, RTP_FLAG_STEREO, 80, 10);  /* 2 channels */
    CHECK_EQ_INT(12 + 4 + 320, fk.sent_len);
    send_audio(105, 0, 80, 11);
    CHECK_EQ_INT(12 + 164, fk.sent_len);

    send_audio(101, 0, 80, 12);  /* 12 bit: 1.5 bytes/sample */
    CHECK_EQ_INT(12 + 4 + 120, fk.sent_len);
    send_audio(104, RTP_FLAG_STEREO, 80, 13);
    CHECK_EQ_INT(12 + 4 + 240, fk.sent_len);

    send_audio(8, 0, 160, 14);   /* A-law, 8 bit */
    CHECK_EQ_INT(12 + 164, fk.sent_len);
    send_audio(100, RTP_FLAG_STEREO, 40, 15);
    CHECK_EQ_INT(12 + 4 + 80, fk.sent_len);
    send_audio(103, 0, 100, 16);  /* 103 is an 8 bit class */
    CHECK_EQ_INT(12 + 104, fk.sent_len);

    send_audio(112, 0, 80, 17);   /* 4 bit */
    CHECK_EQ_INT(12 + 40 + 8, fk.sent_len);
    send_audio(113, RTP_FLAG_STEREO, 80, 18);
    CHECK_EQ_INT(12 + 80 + 12, fk.sent_len);
}

static void tx_oversize_dropped(void)
{
    setup();
    env.tx_mode = RTP_TX_CONTINUOUS;
    enable();
    int before = fk.sends;
    send_audio(102, 0, 200, 1);  /* 404 bytes of data cannot fit */
    CHECK_EQ_INT(before, fk.sends);
    send_audio(100, 0, 321, 2);  /* 12 + 325 = 337 bytes */
    CHECK_EQ_INT(before, fk.sends);
    send_audio(100, 0, 320, 3);  /* exactly 336 bytes fits */
    CHECK_EQ_INT(before + 1, fk.sends);
    CHECK_EQ_INT(RTP_PKT_MAX, fk.sent_len);
}

static void tx_flags_control_panel(void)
{
    setup();
    env.control_panel = true;
    env.tx_mode = RTP_TX_CONTINUOUS;
    enable();
    send_audio(100, 0, 80, 1);
    CHECK_EQ_INT(0, fk.sent[13]);
    env.ptt_state = 1;
    send_audio(100, 0, 80, 2);
    CHECK_EQ_INT(RTP_FLAG_PTT, fk.sent[13]);
    env.alt_ptt = true;
    send_audio(100, RTP_FLAG_STEREO, 40, 3);
    CHECK_EQ_INT(RTP_FLAG_STEREO | RTP_FLAG_PTT | RTP_FLAG_PTT_ALT, fk.sent[13]);
    env.ptt_state = 0;
    send_audio(100, 0, 80, 4);
    CHECK_EQ_INT(0, fk.sent[13]);

    env.control_panel = false;  /* the radio never sets PTT flags */
    env.ptt_state = 1;
    send_audio(100, 0, 80, 5);
    CHECK_EQ_INT(0, fk.sent[13]);
}

/* OpenRRC option: no audio stream. */
static void audio_off_tx_keepalive_only(void)
{
    setup();
    env.control_panel = false;
    env.tx_mode = RTP_TX_CONTINUOUS;   /* the option wins over continuous */
    env.audio_off = true;
    enable();
    send_audio(100, 0, 80, 1);   /* first frame is the keep-alive, with silence */
    CHECK_EQ_INT(1, fk.sends);
    CHECK_EQ_INT(0x55, fk.sent[16]);   /* A-law silence, not the 0xAA the producer wrote */
    send_audio(100, 0, 80, 2);
    send_audio(100, 0, 80, 3);
    CHECK_EQ_INT(1, fk.sends);
    for (int i = 0; i < RTP_HOLD_TICKS; ++i)
        rtp_hold_tick(&rtp);
    send_audio(100, 0, 80, 4);
    CHECK_EQ_INT(2, fk.sends);
    env.mode = RTP_MODE_NONE;    /* program mode 0 does not bypass it */
    for (int i = 0; i < RTP_HOLD_TICKS; ++i)
        rtp_hold_tick(&rtp);
    send_audio(100, 0, 80, 5);
    send_audio(100, 0, 80, 6);
    CHECK_EQ_INT(3, fk.sends);
    env.audio_off = false;       /* back on: every frame */
    send_audio(100, 0, 80, 7);
    send_audio(100, 0, 80, 8);
    CHECK_EQ_INT(5, fk.sends);
}

static void audio_off_panel_ptt_keeps_flag(void)
{
    setup();
    env.control_panel = true;
    env.audio_off = true;
    env.ptt_state = 1;
    enable();
    send_audio(100, 0, 80, 1);   /* PTT held: frames carry the flag at full rate, silenced */
    send_audio(100, 0, 80, 2);
    CHECK_EQ_INT(2, fk.sends);
    CHECK_EQ_INT(RTP_FLAG_PTT, fk.sent[13]);
    CHECK_EQ_INT(0x55, fk.sent[16]);   /* A-law silence, not the 0xAA the producer wrote */
}

static void audio_off_rx_dropped(void)
{
    setup();
    env.audio_off = true;
    enable();
    CHECK(!rx(1));               /* not queued */
    CHECK_EQ_INT(0, rtp.queue_len);
    CHECK_EQ_INT(RTP_RX_TIMEOUT_TICKS, rtp_activity_counter(&rtp));   /* the stream still counts as alive */
    env.audio_off = false;
    CHECK(rx(2));
    CHECK_EQ_INT(1, rtp.queue_len);
}

/* With the audio stream off no coding carries audio: 12 bit and ADPCM frames are zeroed too, which is silence for both (the
 * audio-only program mode still sends them as produced, as v2.95 does: tx_audio_only_mode_blanks_audio). */
static void audio_off_blanks_every_coding(void)
{
    static const uint8_t pts[] = {100, 101, 102, 104, 112, 113};
    for (unsigned k = 0; k < sizeof pts; ++k) {
        for (uint8_t flags = 0; flags <= RTP_FLAG_STEREO; flags = (uint8_t)(flags + RTP_FLAG_STEREO)) {
            setup();
            env.audio_off = true;
            enable();
            send_audio(pts[k], flags, 8, 1);
            CHECK_EQ_INT(1, fk.sends);
            CHECK(fk.sent_len > RTP_DATA_OFFSET);
            const uint8_t silence = pts[k] == 100 ? 0x55 : 0;
            unsigned wrong = 0;
            for (size_t i = RTP_DATA_OFFSET; i < fk.sent_len; ++i)
                wrong += fk.sent[i] != silence ? 1u : 0u;
            CHECK_EQ_INT(0, wrong);
        }
    }
}

static void tx_inhibit_and_closed(void)
{
    setup();
    env.tx_mode = RTP_TX_CONTINUOUS;
    enable();
    env.tx_inhibit = true;
    send_audio(100, 0, 80, 1);
    CHECK_EQ_INT(0, fk.sends);
    env.tx_inhibit = false;
    send_audio(100, 0, 80, 2);  /* the inhibited frame is gone, not retried */
    CHECK_EQ_INT(1, fk.sends);
    CHECK_EQ_INT(2, fk.sent[3]);
}

static void tx_throttle_panel(void)
{
    setup();
    env.control_panel = true;
    env.tx_mode = RTP_TX_NORMAL;
    env.log_ptt = true;
    enable();
    fk.logs[0] = 0;

    send_audio(100, 0, 80, 1);   /* PTT off: first frame goes out */
    CHECK_EQ_INT(1, fk.sends);
    CHECK_EQ_STR("rtp: control panel keep-alive, PTT off\n", fk.logs);
    CHECK_EQ_INT(10, rtp.hold);
    for (uint16_t s = 2; s < 6; ++s)
        send_audio(100, 0, 80, s);
    CHECK_EQ_INT(1, fk.sends);   /* the following frames are held back */
    for (int i = 0; i < 10; ++i)
        rtp_hold_tick(&rtp);
    CHECK_EQ_INT(0, rtp.hold);
    rtp_hold_tick(&rtp);
    CHECK_EQ_INT(0, rtp.hold);
    send_audio(100, 0, 80, 6);
    CHECK_EQ_INT(2, fk.sends);

    env.ptt_state = 1;           /* keyed: every frame */
    send_audio(100, 0, 80, 7);
    send_audio(100, 0, 80, 8);
    CHECK_EQ_INT(4, fk.sends);

    env.ptt_state = 0;
    env.tx_mode = RTP_TX_CONTINUOUS;
    rtp.hold = 5;
    send_audio(100, 0, 80, 9);   /* continuous: never throttled */
    CHECK_EQ_INT(5, fk.sends);
}

static void tx_throttle_radio(void)
{
    setup();
    env.control_panel = false;
    env.tx_mode = RTP_TX_NORMAL;
    enable();

    send_audio(100, 0, 80, 1);   /* radio receiving: every frame */
    send_audio(100, 0, 80, 2);
    CHECK_EQ_INT(2, fk.sends);

    env.ptt_state = 1;           /* radio transmitting: keep-alive only */
    send_audio(100, 0, 80, 3);
    CHECK_EQ_INT(3, fk.sends);
    send_audio(100, 0, 80, 4);
    CHECK_EQ_INT(3, fk.sends);
    env.ptt_state = 0;
    send_audio(100, 0, 80, 5);   /* the hold counter does not block unthrottled frames */
    CHECK_EQ_INT(4, fk.sends);

    env.tx_mode = RTP_TX_SQUELCH;
    rtp.hold = 0;
    env.rx_silent = false;
    send_audio(100, 0, 80, 6);
    send_audio(100, 0, 80, 7);
    CHECK_EQ_INT(6, fk.sends);
    env.rx_silent = true;
    send_audio(100, 0, 80, 8);   /* silent: one keep-alive, then held */
    send_audio(100, 0, 80, 9);
    CHECK_EQ_INT(7, fk.sends);

    env.mode = RTP_MODE_NONE;    /* mode 0 is never throttled */
    send_audio(100, 0, 80, 10);
    send_audio(100, 0, 80, 11);
    CHECK_EQ_INT(9, fk.sends);
}

static void tx_audio_only_mode_blanks_audio(void)
{
    setup();
    env.mode = RTP_MODE_AUDIO_ONLY;
    env.tx_mode = RTP_TX_NORMAL;
    enable();

    send_audio(102, 0, 8, 1);     /* PCM16: zeros after the frame header */
    CHECK_EQ_INT(12 + 20, fk.sent_len);
    CHECK_EQ_INT(0, fk.sent[16]);
    CHECK_EQ_INT(0, fk.sent[31]);
    rtp.hold = 0;
    send_audio(100, 0, 8, 2);     /* 8 bit: A-law silence */
    CHECK_EQ_INT(0x55, fk.sent[16]);
    CHECK_EQ_INT(0x55, fk.sent[23]);
    rtp.hold = 0;
    send_audio(101, 0, 8, 3);     /* 12 bit is sent as produced */
    CHECK_EQ_INT(0xAA, fk.sent[16]);
    rtp.hold = 0;
    send_audio(112, 0, 8, 4);
    CHECK_EQ_INT(0xAA, fk.sent[16]);

    env.tx_mode = RTP_TX_CONTINUOUS;  /* continuous: the real audio passes */
    send_audio(102, 0, 8, 5);
    CHECK_EQ_INT(0xAA, fk.sent[16]);
}

/* A sample count whose 16-bit body length wraps below the 4 byte frame header made the silence fill
 * underflow. v2.95 sends the short datagram; so do we, without a crash. */
static void tx_audio_only_wrapped_length(void)
{
    setup();
    env.mode = RTP_MODE_AUDIO_ONLY;
    env.tx_mode = RTP_TX_NORMAL;
    enable();
    send_audio(100, 0, 0xFFFE, 1);   /* 8 bit class: n2 = (0xFFFE + 4) mod 65536 = 2 */
    CHECK_EQ_INT(12 + 2, fk.sent_len);
    send_audio(102, 0, 0xFFFF, 2);   /* 16 bit class: n2 = 2 * 0xFFFF + 4 mod 65536 = 2 */
    CHECK_EQ_INT(1, fk.sends);       /* throttled: only one keep-alive frame per hold period */
}

static void tx_debug_log_every_64(void)
{
    setup();
    env.tx_mode = RTP_TX_CONTINUOUS;
    env.log_packets = true;
    enable();
    fk.logs[0] = 0;
    send_audio(100, 0, 8, 64);
    CHECK_EQ_STR("rtp: packet sent\n", fk.logs);
    fk.logs[0] = 0;
    send_audio(100, 0, 8, 65);
    CHECK_EQ_STR("", fk.logs);
}

static void enable_resets_tx_state(void)
{
    setup();
    env.tx_mode = RTP_TX_CONTINUOUS;
    enable();
    send_audio(100, 0, 80, 1);
    send_audio(100, 0, 80, 2);
    CHECK_EQ_INT(160, fk.sent[7]);
    rtp_tx_acquire(&rtp);  /* leaves a ready frame behind */
    enable();
    send_audio(100, 0, 80, 3);
    CHECK_EQ_INT(80, fk.sent[7]);  /* timestamp restarted */
    CHECK_EQ_INT(3, fk.sent[3]);
}

/* ---- the audio interrupt (rtp_playout_next, rtp_tx_acquire) against the main loop ---- */

static int tick_played = -2;
static uint8_t *tick_buffer;

static void tick_play(void)
{
    struct rtp_frame f;
    tick_played = rtp_playout_next(&rtp, &f) == RTP_PLAY_FRAME ? (f.data[2] << 8) | f.data[3] : -1;
}

static void tick_acquire_b2(void)
{
    tick_buffer = rtp_tx_acquire(&rtp);
    CHECK(tick_buffer != NULL);
    make_pkt(tick_buffer, 100, 0xb2, 0, 0, RTP_PKT_MAX);
    memset(&tick_buffer[16], 0xb2, RTP_PKT_MAX - 16);
    tick_buffer[14] = 80;
    tick_buffer[15] = 0;
}

/* An audio tick while rtp_send pops the played frame runs after the pop: every frame plays once, in order. Without the lock the
 * queue shift can be caught half way, so the tick replays the played frame and the next one is dropped. */
static void lock_tick_during_pop_plays_each_frame_once(void)
{
    struct rtp_frame f;

    setup();
    enable();
    for (uint16_t s = 1; s <= 4; ++s)    /* jitter depth 4 */
        CHECK(rx(s));
    CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
    CHECK_EQ_INT(1, f.data[3]);
    tick_played = -2;
    fk.tick_on_lock = tick_play;
    const int locks = fk.locks;
    rtp_send(&rtp);
    CHECK(fk.locks > locks);
    CHECK_EQ_INT(0, fk.lock_depth);
    CHECK_EQ_INT(2, tick_played);         /* ran after the pop: frame 1 is not replayed */
    CHECK_EQ_INT(2, play_seq());          /* still the playout frame until rtp_send pops it */
    CHECK_EQ_INT(3, play_seq());          /* nothing skipped */
    CHECK_EQ_INT(4, play_seq());
}

/* A tick while a datagram is queued runs after the insert. */
static void lock_tick_during_insert_runs_after_it(void)
{
    setup();
    enable();
    CHECK(rx(1));
    CHECK(rx(2));
    CHECK(rx(3));
    tick_played = -2;
    fk.tick_on_lock = tick_play;
    CHECK(rx(4));
    CHECK_EQ_INT(0, fk.lock_depth);
    CHECK_EQ_INT(1, tick_played);
    CHECK_EQ_INT(1, play_seq());          /* repeated until rtp_send pops it */
    CHECK_EQ_INT(2, play_seq());
    CHECK_EQ_INT(3, play_seq());
    CHECK_EQ_INT(4, play_seq());
}

/* The tick swaps buffers while rtp_send takes the ready one: it runs after the take, so the ready frame is sent, not lost. */
static void lock_tick_during_tx_take_keeps_the_ready_frame(void)
{
    setup();
    env.tx_mode = RTP_TX_CONTINUOUS;
    enable();
    uint8_t *t = rtp_tx_acquire(&rtp);
    make_pkt(t, 100, 0xa0, 0, 0, RTP_PKT_MAX);
    memset(&t[16], 0xa0, RTP_PKT_MAX - 16);
    t[14] = 80;
    t[15] = 0;
    (void)rtp_tx_acquire(&rtp);           /* A0 ready, the other buffer being filled */
    fk.tick_on_lock = tick_acquire_b2;
    fk.sends = 0;
    rtp_send(&rtp);
    CHECK_EQ_INT(1, fk.sends);
    CHECK_EQ_INT(0xa0, fk.sent[16]);
}

/* The main loop is a whole frame late and the tick comes while A0 is on its way out: it must not get A0's buffer to refill.
 * It refills the current buffer instead (that finished frame is dropped); the frame sent is A0, and the next one is B2. The
 * firmware swaps anyway, so the datagram on the wire carries the new frame's bytes. */
static void lock_tick_during_udp_send_does_not_refill_the_frame_in_flight(void)
{
    setup();
    env.tx_mode = RTP_TX_CONTINUOUS;
    enable();
    uint8_t *a0 = rtp_tx_acquire(&rtp);
    make_pkt(a0, 100, 0xa0, 0, 0, RTP_PKT_MAX);
    memset(&a0[16], 0xa0, RTP_PKT_MAX - 16);
    a0[14] = 80;
    a0[15] = 0;
    uint8_t *a1 = rtp_tx_acquire(&rtp);   /* A0 ready, A1 being filled */
    memset(a1, 0xa1, RTP_PKT_MAX);
    fk.tick_in_send = tick_acquire_b2;
    fk.sends = 0;
    rtp_send(&rtp);
    CHECK_EQ_INT(1, fk.sends);
    CHECK_EQ_INT(0xa0, fk.sent[16]);      /* A0 intact on the wire */
    CHECK(tick_buffer == a1);             /* the tick refilled A1's buffer, not A0's */
    (void)rtp_tx_acquire(&rtp);           /* next tick: B2 ready */
    rtp_send(&rtp);
    CHECK_EQ_INT(2, fk.sends);
    CHECK_EQ_INT(0xb2, fk.sent[16]);
    CHECK_EQ_INT(0, fk.lock_depth);
}

static bool rx_ex(uint8_t pt, uint16_t seq, uint32_t ts, uint16_t frames, uint32_t ssrc)
{
    uint8_t b[RTP_DATA_OFFSET + 8];
    make_pkt(b, pt, seq, 0, ssrc, sizeof b);
    b[4] = (uint8_t)(ts >> 24);
    b[5] = (uint8_t)(ts >> 16);
    b[6] = (uint8_t)(ts >> 8);
    b[7] = (uint8_t)ts;
    b[14] = (uint8_t)frames;
    b[15] = (uint8_t)(frames >> 8);
    return rtp_receive(&rtp, PEER, 13001, b, sizeof b);
}

static void stats_in_order_delay_and_watermarks(void)
{
    struct rtp_stats st;

    setup();
    enable();
    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(RTP_QUEUE_MIN_UNSET, st.queue_min);
    CHECK_EQ_INT(0, st.queue_max);
    CHECK(!st.delay_valid);

    /* 20 ms @ 8 kHz = 160 frames; packets 1..3 on schedule, 4..5 delayed +18 ms, 6 back on schedule. */
    fk.now_ms = 1000;
    CHECK(rx_ex(100, 1, 160, 160, 1));
    fk.now_ms = 1020;
    CHECK(rx_ex(100, 2, 320, 160, 1));
    fk.now_ms = 1040;
    CHECK(rx_ex(100, 3, 480, 160, 1));
    fk.now_ms = 1078;
    CHECK(rx_ex(100, 4, 640, 160, 1));
    CHECK_EQ_INT(1, play_seq());
    fk.now_ms = 1098;
    CHECK(rx_ex(100, 5, 800, 160, 1));
    CHECK_EQ_INT(2, play_seq());
    fk.now_ms = 1100;
    CHECK(rx_ex(100, 6, 960, 160, 1));

    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(6, st.rx_packets);
    CHECK_EQ_INT(0, st.rx_lost);
    CHECK_EQ_INT(0, st.rx_reordered);
    CHECK_EQ_INT(0, st.rx_late);
    CHECK_EQ_INT(0, st.rx_dup);
    CHECK_EQ_INT(0, st.rx_overflow);
    CHECK_EQ_INT(0, st.rx_resync);
    CHECK(st.delay_valid);
    CHECK_EQ_INT(0, st.delay_cur_ms);
    CHECK_EQ_INT(18, st.delay_max_ms);
    CHECK_EQ_INT(4, st.queue_max);
    CHECK_EQ_INT(4, st.queue_min);
    CHECK_EQ_INT(160, st.rx_frames);
    CHECK_EQ_INT(8, st.rx_rate_khz);
}

static void stats_loss_vs_reorder_vs_late(void)
{
    struct rtp_stats st;

    setup();
    enable();
    fk.now_ms = 100;
    CHECK(rx_ex(100, 1, 160, 160, 1));
    fk.now_ms = 140;
    CHECK(rx_ex(100, 3, 480, 160, 1));
    fk.now_ms = 145;
    CHECK(rx_ex(100, 2, 320, 160, 1));  /* arrives in time -> recovered */
    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(1, st.rx_reordered);
    CHECK_EQ_INT(0, st.rx_lost);
    CHECK_EQ_INT(0, st.rx_late);

    fk.now_ms = 160;
    CHECK(rx_ex(100, 4, 640, 160, 1));
    CHECK_EQ_INT(1, play_seq());
    CHECK_EQ_INT(2, play_seq());
    CHECK_EQ_INT(3, play_seq());
    CHECK_EQ_INT(4, play_seq());
    /* Queue now has last_seq == 4; send seq 6 (gap of 1) so queue is non-empty, then late seq 2, then dup seq 6. */
    fk.now_ms = 200;
    CHECK(rx_ex(100, 6, 960, 160, 1));
    fk.now_ms = 210;
    CHECK(!rx_ex(100, 2, 320, 160, 1));
    fk.now_ms = 215;
    CHECK(!rx_ex(100, 6, 960, 160, 1));

    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(1, st.rx_lost);
    CHECK_EQ_INT(1, st.rx_late);
    CHECK_EQ_INT(1, st.rx_dup);
    CHECK_EQ_INT(7, st.rx_packets);
}

static void stats_v295_keepalive_dtx_does_not_count_as_loss(void)
{
    struct rtp_stats st;

    setup();
    rtp_set_jitter_depth(&rtp, 8);
    enable();
    fk.now_ms = 0;
    for (uint16_t s = 1; s <= 5; ++s) {
        CHECK(rx_ex(100, s, (uint32_t)s * 160u, 160, 1));
        fk.now_ms += 20;
    }
    /* v2.95 keep-alive: seq jumps by 50, tx_ts advances by only 1 frame (160), 1000 ms later. */
    fk.now_ms += 980;
    CHECK(rx_ex(100, 55, 6u * 160u, 160, 1));
    fk.now_ms += 20;
    CHECK(rx_ex(100, 56, 7u * 160u, 160, 1));
    fk.now_ms += 20;
    CHECK(rx_ex(100, 57, 8u * 160u, 160, 1));

    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(0, st.rx_lost);
    CHECK_EQ_INT(1, st.rx_resync);
    CHECK_EQ_INT(0, st.delay_max_ms);
    CHECK_EQ_INT(0, st.delay_cur_ms);
}

static void stats_rfc3550_dtx_and_ssrc_resync(void)
{
    struct rtp_stats st;

    setup();
    enable();
    fk.now_ms = 0;
    CHECK(rx_ex(100, 1, 160, 160, 1));
    /* RFC 3550 DTX: seq advances by 1, tx_ts jumps by 8000. */
    fk.now_ms = 20;
    CHECK(rx_ex(100, 2, 8160, 160, 1));
    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(0, st.rx_lost);
    CHECK_EQ_INT(1, st.rx_resync);

    /* SSRC change triggers a resync and keeps rx_ssrc_changed asserted. */
    rtp.rx_ssrc_changed = false;
    fk.now_ms = 40;
    CHECK(rx_ex(100, 3, 8320, 160, 2));
    CHECK(rtp.rx_ssrc_changed);
    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(0, st.rx_lost);
    CHECK_EQ_INT(2, st.rx_resync);
}

static void stats_overflow_underrun_and_main_stall(void)
{
    struct rtp_stats st;
    struct rtp_frame f;

    setup();
    enable();
    fk.now_ms = 0;
    for (uint16_t s = 1; s <= 4; ++s) {
        CHECK(rx_ex(100, s, (uint32_t)s * 160u, 160, 1));
        fk.now_ms += 20;
    }
    /* Queue is full (depth 4): seq 5 overflows, seq 6 after popping 1 must NOT count as lost. */
    CHECK(!rx_ex(100, 5, 5u * 160u, 160, 1));
    /* Two playout calls without rtp_send() -> 1 main stall. */
    CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
    CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
    rtp_send(&rtp);
    fk.now_ms += 20;
    CHECK(rx_ex(100, 6, 6u * 160u, 160, 1));

    /* Drain the queue and poll twice while empty: one drain, not yet classified. */
    for (int i = 0; i < 4; ++i) {
        CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
        rtp_send(&rtp);
    }
    CHECK_EQ_INT(RTP_PLAY_NONE, rtp_playout_next(&rtp, &f));
    CHECK_EQ_INT(RTP_PLAY_NONE, rtp_playout_next(&rtp, &f));

    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(1, st.rx_overflow);
    CHECK_EQ_INT(0, st.rx_lost);
    CHECK_EQ_INT(1, st.rx_main_stall);
    CHECK_EQ_INT(0, st.rx_underrun);

    /* The stream goes on: that drain was an underrun. */
    fk.now_ms += 20;
    CHECK(rx_ex(100, 7, 7u * 160u, 160, 1));
    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(1, st.rx_underrun);
    CHECK_EQ_INT(1, st.queue_min);
}

static void stats_short_high_rate_frames_and_reset(void)
{
    struct rtp_stats st;

    setup();
    enable();
    /* L16 24 kHz stereo (pt 111), 80 frames = 3.33 ms. */
    fk.now_ms = 1000;
    CHECK(rx_ex(111, 1, 80, 80, 7));
    fk.now_ms = 1003;
    CHECK(rx_ex(111, 2, 160, 80, 7));
    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(24, st.rx_rate_khz);
    CHECK_EQ_INT(80, st.rx_frames);
    CHECK_EQ_INT(2, st.rx_packets);

    /* rtp_disable() preserves stats for inspection after hangup. */
    rtp_disable(&rtp);
    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(2, st.rx_packets);
    CHECK_EQ_INT(24, st.rx_rate_khz);

    /* rtp_stats_reset() clears counters and restores queue_min sentinel. */
    rtp_stats_reset(&rtp);
    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(0, st.rx_packets);
    CHECK_EQ_INT(RTP_QUEUE_MIN_UNSET, st.queue_min);
    CHECK(!st.delay_valid);

    /* rtp_enable() resets stats for the new call. */
    enable();
    CHECK(rx_ex(111, 10, 800, 80, 7));
    enable();
    rtp_stats_snapshot(&rtp, &st);
    CHECK_EQ_INT(0, st.rx_packets);
    CHECK_EQ_INT(RTP_QUEUE_MIN_UNSET, st.queue_min);
}

/* 20 ms A-law 8 kHz packet of the stream: sequence s, timestamp s * 160, arriving at `now`. */
static bool rx_at(uint32_t now, uint16_t seq, uint32_t ts)
{
    fk.now_ms = now;
    return rx_ex(100, seq, ts, 160, 1);
}

static struct rtp_stats stats(void)
{
    struct rtp_stats st;
    rtp_stats_snapshot(&rtp, &st);
    return st;
}

/* The audio stream switched off and back on during a call: the packets dropped meanwhile are not counted lost and make no
 * long arrival gap, and the queue that ran empty is no underrun (adaptive delay keeps its target and floor). */
static void audio_off_during_call_resumes_as_new_burst(void)
{
    setup();
    rtp_set_jitter_depth(&rtp, 8);  /* leave room for an incorrect underrun raise */
    rtp_set_adaptive_delay(&rtp, true);
    enable();
    uint16_t s = 1;
    for (; s <= 3; ++s)
        CHECK(rx_at(s * 20u, s, s * 160u));
    for (int i = 0; i < 3; ++i)
        CHECK_EQ_INT(i + 1, play_seq());
    env.audio_off = true;
    for (; s <= 60; ++s) {
        CHECK(!rx_at(s * 20u, s, s * 160u));
        CHECK_EQ_INT(-1, play_seq());
    }
    env.audio_off = false;
    for (; s <= 63; ++s)
        CHECK(rx_at(s * 20u, s, s * 160u));
    CHECK_EQ_INT(61, play_seq());
    CHECK(rx_at(64u * 20u, 64, 64u * 160u));   /* adapt_control sees what the restart reported */
    CHECK_EQ_INT(0, stats().rx_lost);
    CHECK_EQ_INT(0, stats().rx_long_gap);
    CHECK_EQ_INT(0, stats().rx_underrun);
    CHECK_EQ_INT(RTP_JITTER_START_DEFAULT, rtp.target);
    CHECK_EQ_INT(RTP_JITTER_START_DEFAULT, rtp.ctl_floor);
}

static void stats_network_stall_is_loss_and_delay_not_resync(void)
{
    setup();
    rtp_set_jitter_depth(&rtp, 16);
    enable();
    for (uint16_t s = 1; s <= 5; ++s)
        CHECK(rx_at((uint32_t)(s - 1u) * 20u, s, (uint32_t)s * 160u));
    /* 580 ms stall, seq 6..10 lost; 11 is due at 200 ms */
    CHECK(rx_at(780, 11, 11u * 160u));
    struct rtp_stats st = stats();
    CHECK_EQ_INT(5, st.rx_lost);
    CHECK_EQ_INT(0, st.rx_resync);
    CHECK_EQ_INT(1, st.rx_long_gap);
    CHECK_EQ_INT(580, st.delay_cur_ms);
    CHECK_EQ_INT(580, st.delay_max_ms);

    /* Same stall without loss: the backlog arrives in a burst. */
    setup();
    rtp_set_jitter_depth(&rtp, 16);
    enable();
    for (uint16_t s = 1; s <= 5; ++s)
        CHECK(rx_at((uint32_t)(s - 1u) * 20u, s, (uint32_t)s * 160u));
    for (uint16_t s = 6; s <= 10; ++s)
        CHECK(rx_at(680u + (uint32_t)(s - 6u), s, (uint32_t)s * 160u));   /* 6 is due at 100 ms */
    st = stats();
    CHECK_EQ_INT(0, st.rx_lost);
    CHECK_EQ_INT(0, st.rx_resync);
    CHECK_EQ_INT(1, st.rx_long_gap);
    CHECK_EQ_INT(580, st.delay_max_ms);
    CHECK_EQ_INT(504, st.delay_cur_ms);   /* 10 is due at 180 ms, arrives at 684 */
}

/* One 20 ms packet per playout tick, as the I2S interrupt and the network deliver them. */
static void spurt(uint16_t first, uint16_t count, uint32_t ts_offset, uint32_t *now)
{
    for (uint16_t s = first; s < first + count; ++s) {
        CHECK(rx_at(*now, s, ((uint32_t)s + ts_offset) * 160u));
        (void)play_seq();
        *now += 20;
    }
}

static void stats_burst_end_is_not_an_underrun(void)
{
    uint32_t now = 0;

    setup();
    enable();
    spurt(1, 6, 0, &now);
    while (play_seq() >= 0) {}   /* the talk spurt ends: the queue drains */
    now += 2000;
    spurt(7, 6, 100, &now);      /* RFC 3550 DTX: the timestamp went on, the sequence did not */
    while (play_seq() >= 0) {}
    struct rtp_stats st = stats();
    CHECK_EQ_INT(0, st.rx_underrun);
    CHECK_EQ_INT(1, st.rx_resync);
    CHECK_EQ_INT(3, st.queue_min);   /* the steady depth, not the drain at the end of a spurt */

    /* The stream goes on after the drain: a real underrun, and the queue did run down to 1. */
    CHECK(rx_at(now, 13, (13u + 100u) * 160u));
    st = stats();
    CHECK_EQ_INT(1, st.rx_underrun);
    CHECK_EQ_INT(1, st.queue_min);
    CHECK_EQ_INT(1, st.rx_resync);

    /* v2.95 keep-alives (one frame a second, the sequence steps by 50, the timestamp by one frame) fill and drain the queue. */
    setup();
    enable();
    for (uint16_t i = 0; i < 9; ++i) {
        CHECK(rx_at(1000u * i, (uint16_t)(1u + 50u * i), 160u * (i + 1u)));
        (void)play_seq();
        (void)play_seq();
    }
    st = stats();
    CHECK_EQ_INT(0, st.rx_underrun);
    CHECK_EQ_INT(8, st.rx_resync);
    CHECK_EQ_INT(0, st.rx_lost);
}

static void stats_delay_baseline_follows_clock_skew(void)
{
    /* 60 s continuous; the sender's clock runs 0.1 % slow against ours. A fixed baseline would end at 60 ms. */
    setup();
    enable();
    for (uint16_t s = 1; s <= 3000; ++s) {
        CHECK(rx_at((uint32_t)s * 20020u / 1000u, s, (uint32_t)s * 160u));
        (void)play_seq();
    }
    struct rtp_stats st = stats();
    CHECK(st.delay_max_ms <= 5);
    CHECK_EQ_INT(0, st.rx_lost);

    /* 0.1 % fast */
    setup();
    enable();
    for (uint16_t s = 1; s <= 3000; ++s) {
        CHECK(rx_at((uint32_t)s * 19980u / 1000u, s, (uint32_t)s * 160u));
        (void)play_seq();
    }
    CHECK(stats().delay_max_ms <= 1);
}

static void stats_delay_over_many_windows(void)
{
    /* 10 s on schedule (five windows), then one packet 9 ms late: measured against the rebased baseline. */
    setup();
    enable();
    uint16_t s = 1;
    for (; s <= 500; ++s) {
        CHECK(rx_at((uint32_t)s * 20u, s, (uint32_t)s * 160u));
        (void)play_seq();
    }
    CHECK(rx_at((uint32_t)s * 20u + 9u, s, (uint32_t)s * 160u));
    struct rtp_stats st = stats();
    CHECK_EQ_INT(9, st.delay_cur_ms);
    CHECK_EQ_INT(9, st.delay_max_ms);
    CHECK_EQ_INT(0, st.rx_long_gap);
}

static void stats_lost_then_late_counts_once(void)
{
    setup();
    enable();
    CHECK(rx_at(0, 1, 160));
    CHECK(rx_at(20, 2, 320));
    CHECK(rx_at(60, 4, 640));
    CHECK(rx_at(80, 5, 800));
    CHECK_EQ_INT(1, (int)stats().rx_lost);
    CHECK_EQ_INT(1, play_seq());
    CHECK_EQ_INT(2, play_seq());
    CHECK_EQ_INT(4, play_seq());
    CHECK(!rx_at(100, 3, 480));   /* it did arrive, too late to play */
    struct rtp_stats st = stats();
    CHECK_EQ_INT(0, st.rx_lost);
    CHECK_EQ_INT(1, st.rx_late);
}

static void stats_reorder_across_a_resync_keeps_old_losses(void)
{
    setup();
    rtp_set_jitter_depth(&rtp, 16);
    enable();
    CHECK(rx_at(0, 10, 10u * 160u));
    for (uint16_t s = 12; s <= 18; ++s)          /* 11 lost */
        CHECK(rx_at((uint32_t)(s - 10u) * 20u, s, (uint32_t)s * 160u));
    CHECK(rx_at(200, 20, 50000u));               /* a new burst starts at 20 */
    CHECK(rx_at(201, 19, 19u * 160u));           /* the old burst's last packet, never counted lost */
    struct rtp_stats st = stats();
    CHECK_EQ_INT(1, st.rx_lost);
    CHECK_EQ_INT(1, st.rx_resync);
    CHECK_EQ_INT(1, st.rx_reordered);
}

static void stats_sequence_wrap_with_loss(void)
{
    setup();
    rtp_set_jitter_depth(&rtp, 8);
    enable();
    CHECK(rx_at(0, 65534, 0));
    CHECK(rx_at(20, 65535, 160));
    CHECK(rx_at(60, 1, 480));                    /* 0 missing */
    CHECK_EQ_INT(1, (int)stats().rx_lost);
    CHECK(rx_at(61, 0, 320));                    /* recovered by the queue */
    struct rtp_stats st = stats();
    CHECK_EQ_INT(0, st.rx_lost);
    CHECK_EQ_INT(1, st.rx_reordered);
    CHECK_EQ_INT(0, st.rx_late);
    CHECK_EQ_INT(0, st.rx_resync);
}

static void stats_timestamp_and_clock_wrap(void)
{
    setup();
    rtp_set_jitter_depth(&rtp, 8);
    enable();
    const uint32_t ts0 = 0xffffff00u, now0 = 0xffffffd0u;
    for (uint16_t i = 0; i < 6; ++i) {
        const uint32_t late = i == 5 ? 7u : 0u;
        CHECK(rx_at(now0 + 20u * i + late, (uint16_t)(100u + i), ts0 + 160u * i));
        (void)play_seq();
    }
    struct rtp_stats st = stats();
    CHECK_EQ_INT(0, st.rx_lost);
    CHECK_EQ_INT(0, st.rx_resync);
    CHECK_EQ_INT(0, st.rx_long_gap);
    CHECK_EQ_INT(7, st.delay_cur_ms);
}

static void stats_without_clock(void)
{
    struct rtp_hal hal = {NULL, f_open, f_close, f_send, f_ptt, f_clear, f_log, NULL, f_audio_lock, NULL};

    setup();
    rtp_init(&rtp, &hal, &env);
    enable();
    CHECK(rx_ex(100, 1, 160, 160, 1));
    CHECK(rx_ex(100, 2, 320, 160, 1));
    CHECK(rx_ex(100, 4, 640, 160, 1));
    struct rtp_stats st = stats();
    CHECK_EQ_INT(1, st.rx_lost);
    CHECK_EQ_INT(0, st.rx_resync);
    CHECK_EQ_INT(0, st.rx_long_gap);
    CHECK(!st.delay_valid);
    CHECK_EQ_INT(8, st.rx_rate_khz);
}

static void stats_format_change_is_a_resync(void)
{
    setup();
    rtp_set_jitter_depth(&rtp, 8);
    enable();
    CHECK(rx_at(0, 1, 160));
    CHECK(rx_at(20, 2, 320));
    fk.now_ms = 40;
    CHECK(rx_ex(106, 3, 640, 320, 1));         /* 16 kHz, 320 frames */
    fk.now_ms = 60;
    CHECK(rx_ex(106, 4, 960, 320, 1));
    struct rtp_stats st = stats();
    CHECK_EQ_INT(1, st.rx_resync);
    CHECK_EQ_INT(0, st.rx_lost);
    CHECK_EQ_INT(16, st.rx_rate_khz);
    CHECK_EQ_INT(320, st.rx_frames);
    CHECK_EQ_INT(0, st.delay_cur_ms);
}

static void stats_not_counted_while_audio_off(void)
{
    setup();
    enable();
    env.audio_off = true;
    CHECK(!rx_at(0, 1, 160));
    CHECK(!rx_at(20, 3, 480));
    struct rtp_stats st = stats();
    CHECK_EQ_INT(0, st.rx_packets);
    CHECK_EQ_INT(0, st.rx_lost);
    CHECK_EQ_INT(0, st.rx_frames);
}

static void late_check_waits_for_first_playout(void)
{
    /* After boot last_seq is 0: a stream starting at 65533 is not late. */
    setup();
    enable();
    CHECK(rx(65533));
    CHECK(rx(65534));
    CHECK(rx(65535));
    CHECK_EQ_INT(3, rtp.queue_len);
    CHECK_EQ_INT(65533, play_seq());
    CHECK(!rx(65533));   /* once a frame has played, the check applies */

    /* A new call starting a little behind the previous call's last frame. */
    setup();
    enable();
    rx(1000); rx(1001); rx(1002);
    CHECK_EQ_INT(1000, play_seq());
    enable();
    CHECK(rx(995));
    CHECK(rx(996));
    CHECK(rx(997));
    CHECK_EQ_INT(995, play_seq());
}

/* Smooth playout: the audio interrupt frees each frame itself, so playout goes on while the main loop is stalled. */
static void smooth_interrupt_pops_without_the_main_loop(void)
{
    struct rtp_frame f;

    setup();
    rtp_set_smooth_playout(&rtp, true);
    rtp_set_jitter_depth(&rtp, 8);
    rtp_set_jitter_start(&rtp, 2);
    enable();
    for (uint16_t s = 1; s <= 5; ++s)
        CHECK(rx_at(s * 20u, s, (uint32_t)s * 160u));
    for (uint16_t s = 1; s <= 5; ++s) {
        CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
        CHECK_EQ_INT(s, f.data[3]);
    }
    CHECK_EQ_INT(RTP_PLAY_NONE, rtp_playout_next(&rtp, &f));
    CHECK_EQ_INT(0, stats().rx_main_stall);
    rtp_send(&rtp);                      /* pops nothing more */
    CHECK_EQ_INT(0, rtp.queue_len);
    unsigned used = 0;
    for (int i = 0; i < RTP_SLOTS; ++i)
        used += rtp.pool[i].in_use ? 1u : 0u;
    CHECK_EQ_INT(1, used);               /* only the frame played last, in slot 0 */
    CHECK(rx_at(200, 6, 960));           /* the next call of the stream refills */
    CHECK(rx_at(220, 7, 1120));
    CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
    CHECK_EQ_INT(6, f.data[3]);
}

static void smooth_gap_wrap_and_late_reorder(void)
{
    struct rtp_frame f;

    setup();
    rtp_set_smooth_playout(&rtp, true);
    rtp_set_jitter_start(&rtp, 2);
    enable();
    CHECK(rx_at(0, 65535, UINT32_MAX - 159u));
    CHECK(rx_at(60, 2, 320));  /* two missing packets, across both sequence and timestamp wrap */
    CHECK_EQ_INT(65535, play_seq());
    rtp_stats_reset(&rtp);
    CHECK_EQ_INT(RTP_PLAY_GAP, rtp_playout_next(&rtp, &f));
    rtp_send(&rtp);
    CHECK_EQ_INT(1, rtp.queue_len);
    CHECK(!rx_at(65, 0, 0));   /* its turn has passed */
    CHECK(rx_at(66, 1, 160));  /* still in time */
    CHECK_EQ_INT(1, play_seq());
    CHECK_EQ_INT(2, play_seq());
    CHECK_EQ_INT(1, stats().rx_gap_filled);
    CHECK_EQ_INT(1, stats().rx_late);
}

static uint16_t frame_seq(const struct rtp_frame *f) { return (uint16_t)((f->data[2] << 8) | f->data[3]); }

/* Short packets (8 kHz, 32 frames = 4 ms, so 60 ms of gaps would be 15): at most 14 gaps are filled, so a late packet for
 * the first of them is still caught by the late check once the frame after the gaps plays. A hole of 15 restarts playout,
 * which goes straight on (the queue holds the start level) with a crossfade. */
static void smooth_gap_fill_stays_inside_the_late_check(void)
{
    struct rtp_frame f;

    for (uint16_t hole = 14; hole <= 15; ++hole) {
        setup();
        rtp_set_smooth_playout(&rtp, true);
        rtp_set_jitter_depth(&rtp, 16);
        rtp_set_jitter_start(&rtp, 2);
        enable();
        uint16_t s = 1;
        for (; s <= 2; ++s)
            CHECK(rx_ex(100, s, s * 32u, 32, 1));
        CHECK_EQ_INT(1, play_seq());
        CHECK_EQ_INT(2, play_seq());
        const uint16_t missing = s;
        s = (uint16_t)(s + hole);
        for (int i = 0; i < 4; ++i, ++s)
            CHECK(rx_ex(100, s, (uint32_t)s * 32u, 32, 1));
        unsigned gaps = 0;
        enum rtp_play p;
        while ((p = rtp_playout_next(&rtp, &f)) == RTP_PLAY_GAP)
            ++gaps;
        CHECK_EQ_INT(RTP_PLAY_FRAME, p);
        CHECK_EQ_INT(missing + hole, frame_seq(&f));
        CHECK_EQ_INT(hole == 14 ? 14 : 0, gaps);
        CHECK_EQ_INT(hole == 15, f.splice);
        if (hole == 14) {
            CHECK(!rx_ex(100, missing, missing * 32u, 32, 1));
            CHECK_EQ_INT(1, stats().rx_late);
        } else {
            CHECK_EQ_INT(0, stats().rx_gap_filled);
        }
    }
}

/* A new burst (here the timestamp jumps, as after RFC 3550 DTX) with the start level already queued: playout goes straight
 * on without a pause, so the first frame of the burst is crossfaded instead of stepping from the last one. */
static void smooth_new_burst_without_pause_is_spliced(void)
{
    struct rtp_frame f;

    setup();
    rtp_set_smooth_playout(&rtp, true);
    rtp_set_jitter_depth(&rtp, 8);
    rtp_set_jitter_start(&rtp, 2);
    enable();
    CHECK(rx_ex(100, 1, 160, 160, 1));
    CHECK(rx_ex(100, 2, 320, 160, 1));
    CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
    CHECK_EQ_INT(1, frame_seq(&f));
    CHECK(rx_ex(100, 3, 16000, 160, 1));
    CHECK(rx_ex(100, 4, 16160, 160, 1));
    CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
    CHECK_EQ_INT(2, frame_seq(&f));
    CHECK(!f.splice);
    CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
    CHECK_EQ_INT(3, frame_seq(&f));
    CHECK(f.splice);
    CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
    CHECK_EQ_INT(4, frame_seq(&f));
    CHECK(!f.splice);
}

static void smooth_overflow_setup(unsigned depth)
{
    setup();
    rtp_set_jitter_depth(&rtp, (uint8_t)depth);
    rtp_set_jitter_start(&rtp, depth == 4 ? 3 : 6);
    rtp_set_concealment(&rtp, true);
    rtp_set_adaptive_delay(&rtp, true);
    enable();
}

/* An SDP a=jittersize below the configured delay (4 and 3 here) without an a=jitterdelay, or a buffer size setting at or
 * below the delay setting: playout must still start, in every playout mode. */
static void smaller_buffer_pulls_the_start_down(void)
{
    for (unsigned mode = 0; mode < 3; ++mode) {   /* v2.95 playout, smooth playout, adaptive delay */
        setup();
        rtp_set_smooth_playout(&rtp, mode >= 1);
        rtp_set_adaptive_delay(&rtp, mode == 2);
        CHECK_EQ_INT(2, rtp_set_jitter_depth(&rtp, 2));
        CHECK_EQ_INT(1, rtp.jitter_start);
        enable();
        CHECK(rx(1));
        CHECK_EQ_INT(1, play_seq());
        CHECK_EQ_INT(1, rtp_ptt_hold_packets(&rtp));
    }
}

/* Catch-up after a poll stall can drop the newest packet despite an unbroken input sequence. Filling that hole with
 * noise must not cause another overflow on the very next arrival. Here the queue still has room for one arrival when the
 * hole comes up (the frame playing does not count toward the depth), so the hole is filled. */
static void smooth_overflow_does_not_feed_back(void)
{
    for (unsigned depth = 4; depth <= 10; depth += 6) {
        smooth_overflow_setup(depth);
        uint16_t seq = 1;
        for (; seq <= depth; ++seq)
            CHECK(rx_ex(109, seq, (uint32_t)seq * 160u, 160, 1));
        CHECK(!rx_ex(109, seq, (uint32_t)seq * 160u, 160, 1));
        ++seq;
        CHECK_EQ_INT(1, play_seq());
        CHECK_EQ_INT(2, play_seq());
        unsigned gaps = 0;
        for (unsigned i = 0; i < 50; ++i) {
            ++fk.now_ms;
            CHECK(rx_ex(109, seq, (uint32_t)seq * 160u, 160, 1));
            ++seq;
            struct rtp_frame f;
            const enum rtp_play p = rtp_playout_next(&rtp, &f);
            if (p == RTP_PLAY_GAP) {
                ++gaps;
                CHECK_EQ_INT(depth + 1u, rtp.last_seq);
                continue;
            }
            CHECK_EQ_INT(RTP_PLAY_FRAME, p);
            CHECK_EQ_INT(i + 3u, f.data[3]);   /* the gap took the place of the dropped packet */
            CHECK(!f.splice);
        }
        CHECK_EQ_INT(1, gaps);
        CHECK_EQ_INT(1, stats().rx_overflow);
        CHECK_EQ_INT(1, stats().rx_gap_filled);
        CHECK_EQ_INT(0, stats().rx_lost);
    }
}

/* The same with the queue completely full (depth packets behind the one playing) when the hole comes up: a packet time of
 * noise would overflow the next arrival, so the head is played at once with a crossfade. */
static void smooth_overflow_at_full_queue_skips(void)
{
    for (unsigned depth = 4; depth <= 10; depth += 6) {
        smooth_overflow_setup(depth);
        uint16_t seq = 1;
        for (; seq <= depth; ++seq)
            CHECK(rx_ex(109, seq, (uint32_t)seq * 160u, 160, 1));
        CHECK_EQ_INT(1, play_seq());
        CHECK(rx_ex(109, seq, (uint32_t)seq * 160u, 160, 1));   /* depth waiting behind the frame playing */
        ++seq;
        CHECK(!rx_ex(109, seq, (uint32_t)seq * 160u, 160, 1));
        ++seq;
        for (unsigned i = 0; i < 50; ++i) {
            struct rtp_frame f;
            CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
            const unsigned expected = i + 2u + (i + 2u > depth + 1u ? 1u : 0u);
            CHECK_EQ_INT(expected, f.data[3]);
            CHECK_EQ_INT(expected == depth + 3u, f.splice);
            ++fk.now_ms;
            CHECK(rx_ex(109, seq, (uint32_t)seq * 160u, 160, 1));
            ++seq;
        }
        CHECK_EQ_INT(1, stats().rx_overflow);
        CHECK_EQ_INT(0, stats().rx_gap_filled);
        CHECK_EQ_INT(depth, stats().queue_max);
    }
}

static void smooth_large_gap_and_dtx_rebuffer(void)
{
    struct rtp_frame f;

    setup();
    rtp_set_smooth_playout(&rtp, true);
    rtp_set_jitter_start(&rtp, 2);
    enable();
    CHECK(rx_at(0, 10, 1600));
    CHECK(rx_at(100, 15, 2400));   /* four missing packets: 80 ms > cap */
    CHECK_EQ_INT(10, play_seq());
    CHECK_EQ_INT(RTP_PLAY_NONE, rtp_playout_next(&rtp, &f));
    CHECK(rx_at(120, 16, 2560));
    CHECK_EQ_INT(15, play_seq());
    CHECK_EQ_INT(16, play_seq());
    CHECK(rx_at(1000, 18, 2720));  /* short sequence gap, but keep-alive timestamp step */
    CHECK_EQ_INT(RTP_PLAY_NONE, rtp_playout_next(&rtp, &f));
    CHECK(rx_at(1020, 19, 2880));
    CHECK_EQ_INT(18, play_seq());
    CHECK_EQ_INT(19, play_seq());
    CHECK_EQ_INT(0, stats().rx_gap_filled);
}

static void smooth_new_ssrc_keeps_the_in_flight_packet(void)
{
    struct rtp_frame f;

    setup();
    rtp_set_smooth_playout(&rtp, true);
    rtp_set_jitter_start(&rtp, 2);
    enable();
    for (uint16_t s = 20; s <= 23; ++s)
        CHECK(rx_at(s, s, (uint32_t)s * 160u));
    CHECK_EQ_INT(RTP_PLAY_FRAME, rtp_playout_next(&rtp, &f));
    CHECK_EQ_INT(20, f.data[3]);
    CHECK(rx_ex(100, 20, 160, 160, 2));  /* same sequence, new SSRC, full queue */
    CHECK_EQ_INT(2, rtp.queue_len);
    CHECK_EQ_INT(1, f.data[11]);          /* mixer still owns the old packet */
    rtp_send(&rtp);
    CHECK_EQ_INT(RTP_PLAY_NONE, rtp_playout_next(&rtp, &f));
    CHECK(rx_ex(100, 21, 320, 160, 2));
    CHECK_EQ_INT(20, play_seq());
    CHECK_EQ_INT(21, play_seq());
    CHECK(!rx_ex(100, 20, 160, 160, 2)); /* late even with an empty queue */
    CHECK_EQ_INT(1, stats().rx_late);
}


/* ---- Adaptive delay: a link model ----
 * Time runs in 1 ms steps. Packet i (seq 1000 + i, 20 ms at 8 kHz) leaves the sender at i * send_us and arrives extra(i) us
 * later (up to 64 packets out of order). The receiver plays one packet time every 20 ms and polls again after 1 ms while
 * it has nothing (the mixer's smooth mode). A pause after packet `pause_after` starts a new burst (timestamp jump). */
struct link {
    unsigned packets;
    uint32_t send_us;
    uint32_t (*extra)(unsigned i);
    uint8_t start, depth;
    unsigned stats_reset_every;   /* 0 = never */
    unsigned pause_after;         /* 0 = no pause */
};

struct link_result {
    unsigned frames, gaps, repeats, drops, silent_after_start;
    uint8_t target_max;
    bool order_ok;
    uint32_t trace;               /* what played, to compare runs */
};

static uint32_t extra_none(unsigned i) { (void)i; return 0; }

enum { LINK_PACKETS_MAX = 8000, LINK_REORDER = 64 };

static void link_run(const struct link *l, struct link_result *res)
{
    static bool arrived[LINK_PACKETS_MAX];
    struct rtp_frame f;
    unsigned next = 0, delivered = 0, gaps_since = 0;
    uint32_t next_play = 0;
    int last = -1;
    bool started = false, restarted = false;

    setup();
    rtp_set_adaptive_delay(&rtp, true);
    rtp_set_jitter_depth(&rtp, l->depth);
    rtp_set_jitter_start(&rtp, l->start);
    enable();
    memset(res, 0, sizeof *res);
    memset(arrived, 0, sizeof arrived);
    CHECK(l->packets <= LINK_PACKETS_MAX);
    res->order_ok = true;
    res->target_max = rtp.target;
    const uint32_t pause_us = 1000000u;
    const uint32_t end_ms = (uint32_t)(((uint64_t)l->packets * l->send_us + pause_us) / 1000u) + 1000u;
    for (uint32_t t = 0; t < end_ms; ++t) {
        for (unsigned i = next; i < l->packets && i < next + LINK_REORDER; ++i) {
            const bool paused = l->pause_after != 0 && i > l->pause_after;
            const uint64_t at_us = (uint64_t)i * l->send_us + l->extra(i) + (paused ? pause_us : 0u);
            if (arrived[i] || at_us / 1000u > t)
                continue;
            fk.now_ms = t;
            (void)rx_ex(100, (uint16_t)(1000u + i), (uint32_t)i * 160u + (paused ? 80000u : 0u), 160, 1);
            arrived[i] = true;
            ++delivered;
            if (l->stats_reset_every != 0 && delivered % l->stats_reset_every == 0)
                rtp_stats_reset(&rtp);
        }
        while (next < l->packets && arrived[next])
            ++next;
        if (rtp.target > res->target_max)
            res->target_max = rtp.target;
        if (t < next_play)
            continue;
        const enum rtp_play p = rtp_playout_next(&rtp, &f);
        res->trace = res->trace * 31u + (uint32_t)p;
        if (p == RTP_PLAY_NONE) {
            next_play = t + 1u;
            if (started && next < l->packets)
                ++res->silent_after_start;
            restarted = true;
            continue;
        }
        next_play = t + 20u;
        if (p == RTP_PLAY_GAP) {
            ++res->gaps;
            ++gaps_since;
            continue;
        }
        const int seq = (f.data[2] << 8) | f.data[3];
        res->trace = res->trace * 31u + (uint32_t)seq;
        ++res->frames;
        if (f.splice && seq == last) {
            ++res->repeats;
        } else if (f.splice) {
            ++res->drops;
            if (!restarted && seq != last + 2 + (int)gaps_since)
                res->order_ok = false;
        } else if (started && !restarted && seq != last + 1 + (int)gaps_since) {
            res->order_ok = false;
        }
        started = true;
        restarted = false;
        gaps_since = 0;
        last = seq;
    }
}

static void adapt_steady_link_changes_nothing(void)
{
    const struct link l = {3000, 20000, extra_none, 4, 10, 0, 0};
    struct link_result res;

    link_run(&l, &res);
    CHECK(res.order_ok);
    CHECK_EQ_INT(3000, res.frames);
    CHECK_EQ_INT(0, res.repeats + res.drops + res.gaps);
    CHECK_EQ_INT(4, res.target_max);
    CHECK_EQ_INT(0, stats().rx_underrun);
}

/* Packets 500 and 501 are held up 40 ms and arrive together with 502: the level dips for one window only. */
static uint32_t extra_stall(unsigned i) { return i >= 500 && i < 502 ? (502u - i) * 20000u : 0u; }

static void adapt_short_stall_is_not_drift(void)
{
    const struct link l = {3000, 20000, extra_stall, 4, 10, 0, 0};
    struct link_result res;

    link_run(&l, &res);
    CHECK(res.order_ok);
    CHECK_EQ_INT(0, res.repeats + res.drops + res.gaps + res.silent_after_start);
    CHECK_EQ_INT(4, res.target_max);
    CHECK_EQ_INT(4, rtp.target);
}

/* The sender's clock runs 0.1 % fast (6 packets in 2 min): packets are dropped, the queue never fills up. */
static void adapt_drift_fast_sender_drops(void)
{
    const struct link l = {6000, 19980, extra_none, 4, 10, 0, 0};
    struct link_result res;

    link_run(&l, &res);
    CHECK(res.order_ok);
    CHECK(res.drops >= 4 && res.drops <= 6);
    CHECK_EQ_INT(0, res.repeats + res.gaps + res.silent_after_start);
    CHECK_EQ_INT(0, stats().rx_overflow);
    CHECK_EQ_INT(4, res.target_max);
    CHECK(stats().queue_max <= 6);
}

/* At the highest target (the buffer size minus one, the default 4 and 3 included) a fast sender is still met with planned
 * drops, not overflows: the frame playing does not take a place in the buffer. */
static void adapt_drift_fast_sender_drops_at_the_ceiling(void)
{
    static const uint8_t sizes[][2] = {{3, 4}, {9, 10}};
    for (unsigned k = 0; k < 2; ++k) {
        const struct link l = {6000, 19980, extra_none, sizes[k][0], sizes[k][1], 0, 0};
        struct link_result res;

        link_run(&l, &res);
        CHECK(res.order_ok);
        CHECK(res.drops >= 4 && res.drops <= 6);
        CHECK_EQ_INT(res.drops, stats().rx_adapt_drop);
        CHECK_EQ_INT(0, stats().rx_overflow);
        CHECK_EQ_INT(0, res.repeats + res.gaps + res.silent_after_start);
        CHECK_EQ_INT(sizes[k][1], stats().queue_max);
    }
}

/* Smooth playout without adaptive delay at the default 4 and 3, sender 0.1 % fast: nothing corrects the drift, so the queue
 * overflows now and then. Each overflow costs one packet, skipped with a crossfade, never a run of filled gaps. */
static void smooth_drift_fast_sender_skips_single_packets(void)
{
    struct rtp_frame f;
    unsigned next = 0, gaps = 0, splices = 0;
    uint32_t next_play = 0;

    setup();
    rtp_set_smooth_playout(&rtp, true);
    rtp_set_concealment(&rtp, true);
    enable();
    for (uint32_t t = 0; t < 121000u; ++t) {
        while (next < 6000u && (uint64_t)next * 19980u / 1000u <= t) {
            fk.now_ms = t;
            (void)rx_ex(100, (uint16_t)(1000u + next), next * 160u, 160, 1);
            ++next;
        }
        if (t < next_play)
            continue;
        const enum rtp_play p = rtp_playout_next(&rtp, &f);
        next_play = t + (p == RTP_PLAY_NONE ? 1u : 20u);
        if (p == RTP_PLAY_GAP)
            ++gaps;
        else if (p == RTP_PLAY_FRAME && f.splice)
            ++splices;
    }
    CHECK_EQ_INT(0, gaps);
    CHECK(stats().rx_overflow >= 3 && stats().rx_overflow <= 6);
    CHECK_EQ_INT(stats().rx_overflow, splices);
}

/* 0.2 % slow with a start of 2: the first underrun cannot be avoided (the level has no room below its steady band), but
 * playout restarts at the raised target, so the repeats keep up from there and no second underrun raises the floor again. */
static void adapt_drift_slow_sender_one_underrun(void)
{
    const struct link l = {6000, 20040, extra_none, 2, 10, 0, 0};
    struct link_result res;

    link_run(&l, &res);
    CHECK(res.order_ok);
    CHECK_EQ_INT(1, stats().rx_underrun);
    CHECK_EQ_INT(3, res.target_max);
    CHECK_EQ_INT(3, rtp.ctl_floor);
    CHECK(res.repeats >= 6);
    CHECK_EQ_INT(0, res.drops + res.gaps);
}

/* Packets 300..302 are held up together and arrive after their times were played as gaps: one delay spike, so the target
 * goes up by one, not by three. */
static uint32_t extra_three_together(unsigned i) { return i >= 300 && i < 303 ? 6150000u - i * 20000u : 0u; }

static void adapt_late_burst_raises_once(void)
{
    const struct link l = {3000, 20000, extra_three_together, 5, 10, 0, 0};
    struct link_result res;

    link_run(&l, &res);
    CHECK(res.order_ok);
    CHECK_EQ_INT(3, res.gaps);
    CHECK_EQ_INT(3, stats().rx_late);
    CHECK_EQ_INT(6, res.target_max);
    CHECK(res.repeats <= 1);
}

/* 0.1 % slow: packets are played twice before the queue runs empty. */
static void adapt_drift_slow_sender_repeats(void)
{
    const struct link l = {6000, 20020, extra_none, 4, 10, 0, 0};
    struct link_result res;

    link_run(&l, &res);
    CHECK(res.order_ok);
    CHECK(res.repeats >= 3 && res.repeats <= 6);
    CHECK_EQ_INT(0, res.drops + res.gaps + res.silent_after_start);
    CHECK_EQ_INT(0, stats().rx_underrun);
    CHECK_EQ_INT(4, res.target_max);
}

/* Clearing the statistics (console c) does not change what is played. */
static void adapt_ignores_stats_reset(void)
{
    struct link l = {3000, 19980, extra_stall, 4, 10, 0, 0};
    struct link_result a, b;

    link_run(&l, &a);
    l.stats_reset_every = 37;
    link_run(&l, &b);
    CHECK(a.drops > 0);
    CHECK_EQ_INT((int)a.trace, (int)b.trace);
    CHECK_EQ_INT(a.drops, b.drops);
}

/* Packet 300 comes 50 ms late, after its time was played as a gap: the target goes up by one at once, and back down after
 * the calm windows. */
static uint32_t extra_one_late(unsigned i) { return i == 300 ? 50000u : 0u; }

static void adapt_late_packet_raises_then_calm_lowers(void)
{
    const struct link l = {3000, 20000, extra_one_late, 2, 8, 0, 0};
    struct link_result res;

    link_run(&l, &res);
    CHECK_EQ_INT(1, res.gaps);
    CHECK_EQ_INT(1, stats().rx_late);
    CHECK_EQ_INT(3, res.target_max);
    CHECK_EQ_INT(1, res.repeats);
    CHECK_EQ_INT(1, res.drops);
    CHECK_EQ_INT(2, rtp.target);
    CHECK_EQ_INT(0, res.silent_after_start);
}

/* Packets 300-304 are held up 100 ms: the queue runs empty (an underrun on the same stream), the target goes up. */
static uint32_t extra_long_stall(unsigned i) { return i >= 300 && i < 305 ? (305u - i) * 20000u : 0u; }

static void adapt_underrun_raises_target(void)
{
    const struct link l = {1000, 20000, extra_long_stall, 2, 8, 0, 0};
    struct link_result res;

    link_run(&l, &res);
    CHECK(res.order_ok);
    CHECK(res.silent_after_start > 0);
    CHECK_EQ_INT(1, stats().rx_underrun);
    CHECK_EQ_INT(3, res.target_max);
    CHECK_EQ_INT(3, rtp.target);       /* not yet calm for long enough */
    CHECK_EQ_INT(0, res.repeats);      /* the burst after the stall filled the queue already */
    CHECK(res.drops >= 1);             /* and the surplus goes */
}

/* A new burst (timestamp jump, a PTT pause) restarts playout but is no underrun. */
static void adapt_new_burst_is_not_an_underrun(void)
{
    const struct link l = {1000, 20000, extra_none, 2, 8, 0, 500};
    struct link_result res;

    link_run(&l, &res);
    CHECK(res.silent_after_start > 0);
    CHECK_EQ_INT(2, res.target_max);
    CHECK_EQ_INT(0, res.repeats + res.drops);
    CHECK_EQ_INT(1, stats().rx_resync);
}

/* The target stops one below the buffer size; the configured delay (PTT release hold) never moves. */
static uint32_t extra_many_late(unsigned i) { return i % 200 == 100 ? 120000u : 0u; }

static void adapt_target_is_bounded(void)
{
    const struct link l = {2000, 20000, extra_many_late, 2, 4, 0, 0};
    struct link_result res;

    link_run(&l, &res);
    CHECK_EQ_INT(3, res.target_max);
    CHECK_EQ_INT(2, rtp.jitter_start);
    CHECK_EQ_INT(40, (int)rtp_jitter_delay_ms(&rtp, 20));
    CHECK_EQ_INT(3, rtp_ptt_hold_packets(&rtp));     /* the PTT release hold covers the highest target */
    setup();
    rtp_set_jitter_depth(&rtp, 4);
    rtp_set_jitter_start(&rtp, 2);
    CHECK_EQ_INT(2, rtp_ptt_hold_packets(&rtp));     /* without the option: the configured delay */
}

/* Delay 2, sender 0.1 % slow: the level has no room below its band, so the first shortfall is an underrun. Its target
 * stays for the call and repeats take over; no second underrun. */
static void adapt_slow_drift_at_small_delay_underruns_once(void)
{
    const struct link l = {6000, 20020, extra_none, 2, 8, 0, 0};
    struct link_result res;

    link_run(&l, &res);
    CHECK(res.order_ok);
    CHECK_EQ_INT(1, stats().rx_underrun);
    CHECK_EQ_INT(3, rtp.target);
    CHECK_EQ_INT(3, res.target_max);
    CHECK(res.repeats >= 2);
    CHECK_EQ_INT(0, res.drops);
}

/* A packet that comes after its time was played as a gap raises the target once; a second copy of it does not. */
static void adapt_late_duplicate_raises_once(void)
{
    struct rtp_frame f;

    setup();
    rtp_set_adaptive_delay(&rtp, true);
    rtp_set_jitter_depth(&rtp, 8);
    rtp_set_jitter_start(&rtp, 2);
    enable();
    CHECK(rx_at(0, 100, 0));
    CHECK(rx_at(20, 101, 160));
    CHECK(rx_at(60, 103, 480));
    CHECK_EQ_INT(100, play_seq());
    CHECK_EQ_INT(101, play_seq());
    CHECK_EQ_INT(RTP_PLAY_GAP, rtp_playout_next(&rtp, &f));   /* 102 */
    CHECK(!rx_at(70, 102, 320));
    CHECK_EQ_INT(3, rtp.target);
    CHECK(!rx_at(71, 102, 320));   /* a network duplicate */
    CHECK_EQ_INT(3, rtp.target);
    CHECK_EQ_INT(2, stats().rx_late);
}

/* SDP makes the buffer smaller during a call: the target follows at once, so playout does not wait for a level the queue
 * cannot hold. */
static void adapt_target_follows_a_smaller_buffer(void)
{
    setup();
    rtp_set_adaptive_delay(&rtp, true);
    rtp_set_jitter_depth(&rtp, 8);
    rtp_set_jitter_start(&rtp, 2);
    enable();
    rtp.target = 7;   /* raised by late packets earlier in the call */
    CHECK_EQ_INT(4, rtp_set_jitter_depth(&rtp, 4));
    CHECK_EQ_INT(3, rtp.target);
    for (uint16_t i = 0; i < 3; ++i)
        CHECK(rx_at(i * 20u, (uint16_t)(100u + i), i * 160u));
    CHECK_EQ_INT(100, play_seq());
}

int main(void)
{
    RUN(defaults_and_setters);
    RUN(lock_tick_during_pop_plays_each_frame_once);
    RUN(lock_tick_during_insert_runs_after_it);
    RUN(lock_tick_during_tx_take_keeps_the_ready_frame);
    RUN(lock_tick_during_udp_send_does_not_refill_the_frame_in_flight);
    RUN(enable_disable);
    RUN(enable_failure);
    RUN(rx_filters);
    RUN(rx_payload_types);
    RUN(rx_side_effects);
    RUN(rx_log_every_64);
    RUN(rx_ptt_mapping);
    RUN(rx_ptt_ignores_old_packets);
    RUN(ssrc_tracking);
    RUN(playout_prebuffers);
    RUN(playout_repeats_without_send);
    RUN(reorder_and_duplicates);
    RUN(sequence_wraparound);
    RUN(late_frames_dropped);
    RUN(late_check_needs_nonempty_queue);
    RUN(queue_full_drops);
    RUN(pool_never_leaks);
    RUN(tx_double_buffer);
    RUN(tx_header_and_lengths);
    RUN(tx_oversize_dropped);
    RUN(tx_flags_control_panel);
    RUN(audio_off_tx_keepalive_only);
    RUN(audio_off_panel_ptt_keeps_flag);
    RUN(audio_off_rx_dropped);
    RUN(audio_off_blanks_every_coding);
    RUN(audio_off_during_call_resumes_as_new_burst);
    RUN(tx_inhibit_and_closed);
    RUN(tx_throttle_panel);
    RUN(tx_throttle_radio);
    RUN(tx_audio_only_mode_blanks_audio);
    RUN(tx_debug_log_every_64);
    RUN(tx_audio_only_wrapped_length);
    RUN(enable_resets_tx_state);
    RUN(stats_in_order_delay_and_watermarks);
    RUN(stats_loss_vs_reorder_vs_late);
    RUN(stats_v295_keepalive_dtx_does_not_count_as_loss);
    RUN(stats_rfc3550_dtx_and_ssrc_resync);
    RUN(stats_overflow_underrun_and_main_stall);
    RUN(stats_short_high_rate_frames_and_reset);
    RUN(stats_network_stall_is_loss_and_delay_not_resync);
    RUN(stats_burst_end_is_not_an_underrun);
    RUN(stats_delay_baseline_follows_clock_skew);
    RUN(stats_delay_over_many_windows);
    RUN(stats_lost_then_late_counts_once);
    RUN(stats_reorder_across_a_resync_keeps_old_losses);
    RUN(stats_sequence_wrap_with_loss);
    RUN(stats_timestamp_and_clock_wrap);
    RUN(stats_without_clock);
    RUN(stats_format_change_is_a_resync);
    RUN(stats_not_counted_while_audio_off);
    RUN(late_check_waits_for_first_playout);
    RUN(smooth_interrupt_pops_without_the_main_loop);
    RUN(smooth_gap_wrap_and_late_reorder);
    RUN(smaller_buffer_pulls_the_start_down);
    RUN(smooth_gap_fill_stays_inside_the_late_check);
    RUN(smooth_new_burst_without_pause_is_spliced);
    RUN(smooth_overflow_does_not_feed_back);
    RUN(smooth_overflow_at_full_queue_skips);
    RUN(smooth_large_gap_and_dtx_rebuffer);
    RUN(smooth_new_ssrc_keeps_the_in_flight_packet);
    RUN(adapt_steady_link_changes_nothing);
    RUN(adapt_short_stall_is_not_drift);
    RUN(adapt_drift_fast_sender_drops);
    RUN(adapt_drift_fast_sender_drops_at_the_ceiling);
    RUN(adapt_drift_slow_sender_one_underrun);
    RUN(adapt_late_burst_raises_once);
    RUN(smooth_drift_fast_sender_skips_single_packets);
    RUN(adapt_drift_slow_sender_repeats);
    RUN(adapt_ignores_stats_reset);
    RUN(adapt_late_packet_raises_then_calm_lowers);
    RUN(adapt_underrun_raises_target);
    RUN(adapt_new_burst_is_not_an_underrun);
    RUN(adapt_target_is_bounded);
    RUN(adapt_slow_drift_at_small_delay_underruns_once);
    RUN(adapt_late_duplicate_raises_once);
    RUN(adapt_target_follows_a_smaller_buffer);
    return test_report("rtp");
}
