/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Program modes 5-9 of the RRC-1258.
 *
 *   5  TS480 / TM-D710 / TM-V71     CR-terminated frames
 *   6  "Aurora"                     chunked transparent serial + hook/on-off lines
 *   7  IC-R2500 / IC-2725           Icom CI-V, two variants
 *   8  TS2000 / TM-D700             CR-terminated frames
 *   9  IC-E2820                     CI-V plus a pulse link for PTT
 *
 * One `struct modes_b` runs one mode, as panel (next to the operator) or as radio
 * unit. Everything outside is reached through `struct modes_b_hal`; there are no
 * globals. The shared radio-control core (UDP framing, E0 padding, message types
 * other than 0) is not here: the caller strips it and passes the type-0 datagram.
 *
 * NOTE: the shared core header src/radio/radioctrl.h did not exist when this was
 * written; this HAL is the minimal interface these five modes need. */
#ifndef RRC_RADIO_MODES_B_H
#define RRC_RADIO_MODES_B_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum modes_b_mode {
    MODES_B_TS480 = 5,
    MODES_B_AURORA = 6,
    MODES_B_IC2725 = 7,
    MODES_B_TS2000 = 8,
    MODES_B_ICE2820 = 9,
};

/* SIP call state as the SIP session numbers it (sip_session.h enum sip_state). */
enum modes_b_call {
    MODES_B_CALL_IDLE = 0,
    MODES_B_CALL_IN_CALL = 2,
    MODES_B_CALL_ERROR = 6,
};

/* Datagram kinds the modes send (header/type pairs of the control-channel send). */
enum modes_b_udp_kind {
    MODES_B_UDP_RAW,       /* type 0, body = the bytes as read */
    MODES_B_UDP_CIV,       /* type 0, body = FE + data + FD (data given without FD) */
};

/* GPIO lines, named by LPC2387 port bit. Their board function is inferred. */
enum modes_b_pin {
    MODES_B_PIN_P0_11,     /* mode 6 radio power sense, low = on */
    MODES_B_PIN_P1_25,     /* "RTP LED" feedback */
    MODES_B_PIN_P1_30,     /* hook line (mode 6), power key sense (mode 7) */
    MODES_B_PIN_P3_25,     /* PTT / 8V sense */
    MODES_B_PIN_P3_26,     /* 8V / PTT drive, display-on sense in mode 6 */
};

enum {
    MODES_B_RX_BUF = 256,
    MODES_B_FRAME_MAX = 250,       /* CR/CI-V frame body cap (the CR/FD is added) */
    MODES_B_PULSE_MAX = 64,
    MODES_B_REPEAT_FRAME = 14,     /* mode 7 IC-2725 repeated status frame */
    MODES_B_CALL_COOLDOWN = 30,    /* 100 ms ticks after a CALL */
    MODES_B_HANGUP_COOLDOWN = 5,   /* 100 ms ticks after a HANGUP */
    MODES_B_KEEPALIVE_TICKS = 10,
    MODES_B_ACTIVITY_TICKS = 0xb4,
};

struct modes_b_hal {
    void *ctx;
    /* COM0. read returns 0..255 or -1 when empty. */
    int (*com_read)(void *ctx);
    void (*com_write)(void *ctx, uint8_t byte);
    void (*com_tx)(void *ctx, bool begin);             /* TX bracket; may be NULL */
    /* Radio-control UDP channel; the data excludes any type byte. */
    void (*udp_send)(void *ctx, enum modes_b_udp_kind kind, const uint8_t *data, size_t len);
    /* SIP session. */
    enum modes_b_call (*call_state)(void *ctx);
    void (*sip_call)(void *ctx);                       /* CALL the configured contact */
    void (*sip_hangup)(void *ctx);
    enum modes_b_call (*sip_answer)(void *ctx);        /* returns the state afterwards */
    void (*sip_info)(void *ctx, const char *text);     /* INFO with a radio body */
    void (*sip_force_error)(void *ctx);                /* session state := error before a retry */
    uint8_t (*peer_audio_quality)(void *ctx);
    void (*audio_set_coding)(void *ctx, uint8_t quality);
    void (*speaker_mute)(void *ctx, bool mute);
    void (*led)(void *ctx, unsigned index, uint16_t pattern);
    /* Lines. */
    bool (*pin_read)(void *ctx, enum modes_b_pin pin);
    void (*pin_write)(void *ctx, enum modes_b_pin pin, bool high);
    void (*uart_tx_connect)(void *ctx, bool connected); /* COM0 TX pin function */
    bool (*ptt_input)(void *ctx);
    bool (*fsk_active)(void *ctx);                     /* may be NULL */
    /* Mode 9 pulse link (TIMER0); may be NULL for other modes. */
    /* `extra_replays` further plays follow the first (0 for PTT on, 4 for PTT off). */
    void (*pulse_play)(void *ctx, const uint8_t *symbols, size_t count, uint8_t extra_replays);
    log_fn log;           /* may be NULL */
};

struct modes_b_config {
    enum modes_b_mode mode;
    bool panel;                  /* CtrlPanel */
    bool ic2725;                 /* mode 7 variant: P3.25 sampled at mode start */
    uint8_t audio_quality;       /* setting audioQ */
    uint16_t led0_pattern;       /* 0xff or 0xffff */
    uint16_t ptt_release_ticks;  /* 10 ms units, see modes_b_ptt_release_ticks */
    bool reconnect_on_idle;      /* setting "Auto connect" (mode 5 idle reconnect latch) */
    uint8_t debug_level;
};

struct modes_b {
    struct modes_b_hal hal;
    struct modes_b_config cfg;

    /* Serial framing. */
    uint8_t rx[MODES_B_RX_BUF];
    uint8_t rx_len;
    bool rx_gate;                 /* mode 9: a FE was seen */

    /* Flags shared with the host (written by other firmware parts). */
    bool reconnect_wanted;
    bool operator_hangup;
    bool sip_error_latch;         /* set by modes_b_note_sip_error */
    bool disconnect_latch;        /* next power_request() is true while in call */
    bool power_key_latch;         /* set by the core's 10 ms power key debouncer (radioctrl) */
    uint8_t remote_hangup;        /* set to 1 by a panel's RemoteDisconnect; the core's slow power filter shares the byte */

    /* State machine. */
    uint8_t conn_req;             /* connect/hang-up request */
    uint8_t cooldown;
    uint8_t keepalive;
    uint8_t head_alive;
    uint8_t activity;
    bool radio_on_sent;
    uint8_t err_led;
    bool audio_set;               /* once per call */
    bool ptt_sent;                /* last PTT input value sent over SIP */
    uint8_t ptt_out;
    uint8_t tx_memo;              /* written with every accepted PTT change */
    uint8_t rtp_ptt;
    bool keyer_ptt;               /* owned by the keyer */
    bool release_pending;
    uint16_t release_left;        /* 10 ms units */
    uint8_t v8_last;              /* last 8V state sent, 2 = none */

    /* Mode specific. */
    uint8_t power_cycle;          /* mode 9 */
    uint8_t no_comm;              /* mode 9 */
    uint8_t window;               /* mode 9 */
    uint8_t head_watchdog;        /* mode 9 */
    bool mute_from_head;          /* mode 6: head has spoken */
    bool power_off_request;       /* mode 6 */
    bool display_on;              /* mode 6 */
    bool hook_level;              /* mode 6 */
    uint16_t comm_test;           /* mode 7 R2500 */
    uint32_t poll_holdoff_ms;     /* mode 7 R2500 (1 ms units) */
    uint8_t repeat_left;          /* mode 7 IC-2725 */
    uint8_t repeat_frame[MODES_B_REPEAT_FRAME];
};

/* Release delay of a PTT that ended: audio packet size * jitter packets / 10 + 1. */
uint16_t modes_b_ptt_release_ticks(uint8_t packet_ms, uint8_t jitter_packets);

/* Mode dependent PTT drive for modes 5..9 (RTP, keyer and delayed release enter here): panel units ignore it. */
void modes_b_ptt(struct modes_b *m, uint8_t level, bool from_keyer);

void modes_b_init(struct modes_b *m, const struct modes_b_hal *hal,
                  const struct modes_b_config *cfg);

/* Serial rx handler: every main-loop pass. */
void modes_b_serial_poll(struct modes_b *m);

/* Periodic handler: every 100 ms. */
void modes_b_tick_100ms(struct modes_b *m);

/* 10 ms hook (the mode part of the 10 ms tick): delayed PTT release and the repeated status frame (mode 7 IC-2725).
 * The power key debounce is the core's (radioctrl_tick_10ms), not the module's. */
void modes_b_tick_10ms(struct modes_b *m);

/* 1 ms tick for the mode 7 IC-R2500 poll holdoff. */
void modes_b_tick_1ms(struct modes_b *m);

/* SIP INFO radio body. */
void modes_b_sip_data(struct modes_b *m, const char *text);

/* Type-0 radio datagram: dgram[0] is the type byte (must be 0), len includes it. */
void modes_b_udp_rx(struct modes_b *m, const uint8_t *dgram, size_t len);

/* The SIP layer reports an error (mode 7 IC-2725 and mode 9 use it). */
void modes_b_note_sip_error(struct modes_b *m);

#endif
