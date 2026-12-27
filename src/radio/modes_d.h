/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Per-program-mode radio handlers, group D: modes 15..19.
 *
 *   15 Yaesu FT-857 / FT-8900     16 Yaesu FT-100     17 Yaesu FTM-350
 *   18 Kenwood TS-590 Twin        19 Icom IC-8100 (CI-V)
 *   20 Kenwood CAT controller (OpenRRC, not in v2.95): the mode 18 link without the twin emulation, for a CAT controller
 *      such as ARCI at the control end (see enum modes_d_mode).
 *
 * One `struct modes_d` is the state of the selected mode. The entry points are serial poll, periodic, SIP radio data
 * and UDP receive. Hardware and network effects go through `struct modes_d_hal`; inputs the caller
 * samples go through `struct modes_d_inputs`. Nothing here blocks or allocates.
 *
 * radio_modes.c connects this module to the radio control core (radioctrl.h): it implements the HAL and copies the
 * state bytes both sides model around each call. The core's power_filtered byte is `remote_hangup` here: a
 * pending hang-up request that "RemoteDisconnect" sets and the audio-up branch clears. */
#ifndef RRC_RADIO_MODES_D_H
#define RRC_RADIO_MODES_D_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum modes_d_mode {
    MODES_D_FT857 = 15,
    MODES_D_FT100 = 16,
    MODES_D_FTM350 = 17,
    MODES_D_TS590 = 18,
    MODES_D_IC8100 = 19,
    /* Deviation (OpenRRC program mode, not in v2.95): the mode 18 handlers with these differences. The control unit runs no
     * master init (the radio's state wins; the controller reads it itself after the radio's PS1;), and a PS0; from the
     * controller holds the link down until its PS1; or a connection request. The radio unit leaves the radio's AI setting
     * alone, does not poll SM0; while the radio reports in AI2/AI4, and never writes a PS set from the controller. CAT
     * passes unchanged unless cfg.ts590_pass has MODES_D_CTRL_FILTER (then the mode 18 translator with the pass-through
     * groups of enum modes_d_ts590_pass). */
    MODES_D_CTRL = 20,
};

enum {
    MODES_D_RX_MAX = 0xfa,         /* serial frame buffer cap */
    MODES_D_UDP_MAX = 0xfc,        /* largest control datagram payload */
    MODES_D_BUF = 0x100,           /* >= MODES_D_UDP_MAX + NUL, with room for rewrites */
    MODES_D_CALL_RETRY = 30,       /* 0x1e: hold-off after a call attempt (100 ms ticks) */
    MODES_D_TS590_RETRY = 55,      /* 0x37: mode 18 control panel hold-off */
    MODES_D_ACTIVITY_TICKS = 180,  /* 0xb4: radio unit watchdog reload on each control datagram */
    MODES_D_FT857_BAUD_FRAME = 19200, /* COM0 baud that selects the framed protocol in mode 15 */
    MODES_D_FT857_SLOTS = 8,
    MODES_D_FT857_SLOT_DATA = 0x20,
    MODES_D_FTM350_PANEL_LEN = 71,
    MODES_D_TS590_INIT_COUNT = 56,
    MODES_D_FT857_POLL_LEN = 13,
};

/* Control-channel header kinds used here. */
enum modes_d_hdr {
    MODES_D_HDR_CAT = 0,   /* 00 FE <bytes> FD */
    MODES_D_HDR_RAW = 1,   /* 00 <bytes> */
};

enum modes_d_pin {
    MODES_D_PIN_POWER_KEY,   /* P1.30 output: radio power key (true = driven high) */
    MODES_D_PIN_P326,        /* P3.26 output: CP panel-side line / RS "8 V" line */
    MODES_D_PIN_COM_TXD,     /* PINSEL0 COM0 TXD function enable (mode 17 only) */
};

enum modes_d_led {
    MODES_D_LED_OFF = 0,
    MODES_D_LED_ON = 0xffff,
    MODES_D_LED_ERROR = 0x0f0f,
};

struct modes_d_hal {
    void *ctx;

    /* COM0 */
    int (*com_read)(void *ctx);                                  /* next byte or -1 */
    void (*com_write)(void *ctx, const uint8_t *data, size_t len); /* one TX burst */
    void (*com_flush_rx)(void *ctx);

    /* Control channel (message type 0) and antenna switch (RS only). */
    void (*udp_send)(void *ctx, const uint8_t *data, size_t len, enum modes_d_hdr hdr);
    void (*switch_send)(void *ctx, const uint8_t *data, size_t len, enum modes_d_hdr hdr);

    void (*pin_set)(void *ctx, enum modes_d_pin pin, bool level);
    void (*led_set)(void *ctx, unsigned channel, uint16_t pattern);
    void (*speaker_mute)(void *ctx, bool mute);

    /* SIP. sip_answer returns the call state afterwards (2 = in call). */
    void (*sip_info)(void *ctx, const char *text);       /* INFO application/radio body */
    void (*sip_hangup)(void *ctx);
    void (*sip_call)(void *ctx, bool mark_session);      /* call the configured contact */
    uint8_t (*sip_answer)(void *ctx);
    void (*set_codec)(void *ctx, bool use_negotiated);   /* else the "Audio quality" setting */

    /* RS watchdog (radioctrl cat_alive). */
    void (*set_cat_alive)(void *ctx, uint8_t ticks);
    /* Side effects of the SIP radio-data handler that belong to other modules. */
    void (*remote_disconnect)(void *ctx);                /* flags set on "RemoteDisconnect" (CP) */
    void (*eight_volt_status)(void *ctx, uint8_t call_state);
    void (*eight_volt_start)(void *ctx, bool fsk);       /* RS, body "8VOn[FSK]" */
    void (*eight_volt_stop)(void *ctx);                  /* RS, body "8VOff" */

    log_fn log;            /* may be NULL */
    /* Hex trace of a complete frame read from the radio (the app decides whether it prints). May be NULL. */
    void (*trace_rx)(void *ctx, const uint8_t *data, size_t len);

    /* Mode 17 connection-request query (consumes the request flags). May be NULL: the pass then consumes
     * wake_flag itself. */
    bool (*wake)(void *ctx);

    /* Mode 18 CAT mirror (COM2 mode 9): a radio frame to local COM1 and as a
     * type-3 datagram to the peer's COM1. May be NULL. */
    void (*com1_write)(void *ctx, const uint8_t *data, size_t len);
    void (*udp_com1)(void *ctx, const uint8_t *data, size_t len);
    /* Mode 20 radio unit: temporary RTP mute, not persisted. Status bits: override=1, effective=2. */
    uint8_t (*rtp_mute)(void *ctx, int request); /* -1 query, 0 clear, 1 set; NULL means unsupported */
};

struct modes_d_config {
    bool control_panel;
    uint32_t com0_baud;
    uint8_t audio_quality;
    bool auto_connect;
    uint8_t debug_level;
    bool sip_debug;          /* logs "SIP INFO in" */
    bool slow_poll;          /* mode 18 poll 10 s instead of 1 s */
    uint8_t com1_mode;       /* running COM1 function (6, 7, 11 = CAT mirror targets) */
    uint8_t com2_mode;       /* running COM2 function (9 = logical parallel with COM0) */
    uint8_t ts590_pass;      /* OpenRRC option for program mode 20, enum modes_d_ts590_pass; mode 18 ignores it */
    bool leave_radio_on;     /* OpenRRC option, radio unit: the end of a call does not switch the radio off (not mode 17) */
};

/* OpenRRC option byte of program mode 20 (MODES_D_CTRL); program mode 18 ignores it and keeps the v2.95 twin filter.
 * MODES_D_CTRL_FILTER selects the mode 18 translator; each group bit then releases one group of that filter for the
 * controller. Frames are released toward the controller (radio replies); from the controller only bare queries are
 * released, because a reply from the controller would reach the radio as a command it rejects. Without
 * MODES_D_CTRL_FILTER the group bits do nothing (CAT passes unchanged). */
enum modes_d_ts590_pass {
    MODES_D_TS590_PASS_SMETER = 0x01,   /* SM readings and queries pass as SM; no SM-to-RG conversion, no de-duplication, no RG echo filter */
    MODES_D_TS590_PASS_RFGAIN = 0x02,   /* RG replies from the radio pass (radio unit only) */
    MODES_D_TS590_PASS_STATUS = 0x04,   /* IF replies pass (no RIT conversion), radio PS reaches controller, bare PS; queries pass */
    MODES_D_TS590_PASS_READONLY = 0x08, /* ID BY FV MR XI VS3 VS4 replies pass; bare queries from the controller too */
    MODES_D_TS590_PASS_QUERIES = 0x10,  /* bare RA; RM; PA; from the controller are no longer mangled (control unit only) */
    MODES_D_TS590_PASS_ERRORS = 0x20,   /* ?; from the radio passes to the controller (still logged) */
    MODES_D_TS590_PASS_ALL = 0x3f,
    MODES_D_CTRL_FILTER = 0x40,         /* filter CAT like mode 18; the groups above apply only with this bit */
    MODES_D_TS590_OPTION_MASK = 0x7f    /* every bit the option byte may hold */
};

/* Values the caller samples before each entry point. */
struct modes_d_inputs {
    uint8_t call_state;      /* SIP state, 2 = in call */
    bool link_ready;         /* network up, system state 7, radioctrl open */
    bool p325;               /* P3.25: RS radio power sense */
    bool p326;               /* P3.26: CP panel sense */
    bool p125;               /* P1.25: mode 18 busy input */
    bool p011;               /* P0.11: COM0 RXD level, mode 17 */
    bool wake;               /* connection request flags, consumed per pass */
    bool call_inhibit;
    bool call_restart;       /* modes 18 and 20: the old call of the same caller was dropped and its new one follows at once */
};

/* ---- mode 15 transmit queue ---- */
struct modes_d_ft857_queue {
    uint8_t len[MODES_D_FT857_SLOTS];
    uint8_t data[MODES_D_FT857_SLOTS][MODES_D_FT857_SLOT_DATA];
    uint8_t count;           /* pending entries, rejects a put above 15 */
    uint8_t wr;              /* 0..14 step 2 */
    uint8_t rd;
};

struct modes_d {
    struct modes_d_config cfg;
    struct modes_d_hal hal;
    struct modes_d_inputs in;
    uint8_t mode;

    /* mirror of radioctrl.power_stable; 2 = unknown */
    uint8_t power_stable;

    /* millisecond counters; call modes_d_tick_1ms() once per ms. */
    uint16_t rx_idle_ms;     /* zeroed on each COM0 byte (saturates, v2.95 wraps) */
    uint16_t tx_age_ms;
    uint16_t ack_ms;
    uint16_t keepalive_ms;
    uint16_t ps_hold_ms;

    /* serial frame buffer */
    uint8_t rx[MODES_D_BUF];
    uint8_t rx_count;
    bool rrm_discard;        /* discard oversized private control frame through its semicolon */
    uint8_t rx_expect;       /* expected frame length (modes 15, 16) */

    /* shared connection state */
    bool audio_on;           /* "audio coding applied" flag */
    uint8_t hold;            /* call hold-off, 100 ms ticks (init 30) */
    uint8_t power_sent;      /* power state last sent by INFO (init 2) */
    bool link_wanted;        /* control panel: set when it calls from idle, cleared when it hangs up; while set it calls
                              * again after a drop even without a pending request */
    bool radio_seen_on;
    bool err_led_pending;    /* "Last link error" byte is non-zero */
    bool error_byte_forced;  /* this pass stored 2 into the "Last link error" byte even over a 1 (modes 18/19 panel, SIP error); the glue exports it */
    bool data_seen;          /* control panel saw radio data */
    bool ptt_active;
    bool wake_flag;          /* mode 17 serial silence/RXD wake request */
    bool remote_hangup;      /* set by "RemoteDisconnect", cleared when audio comes up */
    uint8_t connect_event;   /* mode 19 */
    uint8_t event_guard;     /* mode 19 */

    /* mode 15 */
    struct modes_d_ft857_queue queue;
    bool radio_alive;
    bool poll_enabled;
    bool rx_armed;
    uint8_t tx_state;        /* 0 idle, 1 waiting for first ACK, 2 block sent */
    uint8_t tx_retries;
    /* mode 16 */
    bool resend_valid;
    uint8_t resend[16];
    /* mode 17 */
    bool seen_big_rx;
    bool net_panel_seen;

    /* mode 18 */
    bool sg;                 /* TS-590SG (ID023) */
    bool ai_auto;            /* mode 20 radio unit: the radio answered AI2 or AI4, so it reports changes itself */
    bool ctrl_off;           /* mode 20 control unit: the controller sent PS0; and has not sent PS1; since */
    bool radio_on;
    bool remote_init_done;
    uint8_t autotune_wait;   /* 100 ms ticks */
    bool init_started;
    uint8_t init_phase;
    uint8_t init_index;
    uint8_t ex_counter;
    uint8_t init_delay;
    uint8_t slave_wait;
    uint8_t beep_restore;
    char beep_level;
    char brightness;
    char gc_prev;
    uint8_t gain_cache;
    char ant_pending[4];
    uint64_t freq_a;
    uint64_t freq_b;
};

enum modes_d_yaesu_model {   /* model codes of the mode 10 twin radios */
    MODES_D_YAESU_NONE = 0,
    MODES_D_YAESU_FT450 = 0x01,
    MODES_D_YAESU_FT950 = 0x02,
    MODES_D_YAESU_FT2000 = 0x04,
    MODES_D_YAESU_FT5000 = 0x08,
    MODES_D_YAESU_FT9000 = 0x10,
};

/* `mode` must be 15..20; returns false otherwise. */
bool modes_d_init(struct modes_d *m, uint8_t mode, const struct modes_d_config *cfg,
                  const struct modes_d_hal *hal);

/* 1 ms tick (TIMER2). */
void modes_d_tick_1ms(struct modes_d *m);

/* The four entry points of the selected mode. */
void modes_d_serial_poll(struct modes_d *m);          /* every main-loop pass */
void modes_d_periodic(struct modes_d *m);             /* every 100 ms */
void modes_d_sip_data(struct modes_d *m, const char *body); /* SIP INFO radio-data body */
/* Type-0 control datagram: dgram[0] is the type byte (must be 0), len includes it. */
void modes_d_udp_rx(struct modes_d *m, const uint8_t *dgram, size_t len);

/* ---- pieces exposed for testing ---- */
bool modes_d_ft857_put(struct modes_d *m, const uint8_t *data, size_t len);
const uint8_t *modes_d_ft857_peek(const struct modes_d *m, size_t *len);
bool modes_d_ft857_pop(struct modes_d *m);

/* TS-590 CAT rewriting. `msg` has room for MODES_D_BUF bytes. Returns the new length,
 * 0 = drop. `from_net` = datagram from the peer, else read from the local radio. cfg.ts590_pass releases groups of
 * the filter (enum modes_d_ts590_pass); with 0 the result is the v2.95 one. */
size_t modes_d_ts590_translate(struct modes_d *m, bool from_net, uint8_t *msg, size_t len);

/* The 56 query strings the TS-590 control panel sends at connect. */
const char *modes_d_ts590_init_string(unsigned index);

/* Model classification of an "IDnnn;" answer (mode 10 twin radios). */
enum modes_d_yaesu_model modes_d_yaesu_classify_id(const char *msg);

#endif
