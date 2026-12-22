/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Per-program-mode radio handlers, group A: modes 0-4.
 *
 *   0 Transparent          1 ICOM CI-V          2 IC-7100/IC-706/IC-703 head link
 *   3 FT-8x7 / FT-1000x    4 Yaesu / Kenwood / Elecraft (';' terminated CAT)
 *
 * One `struct modes_a` is the state of the selected mode. Each mode has
 * three handlers (serial rx, periodic, SIP radio data) plus a UDP rx
 * callback; they are the four entry points below. All hardware and network
 * effects go through `struct modes_a_hal`; nothing here blocks or allocates.
 *
 * NOTE: the shared core header src/radio/radioctrl.h did not exist when this
 * was written, so the minimal HAL needed is defined here. When the core
 * appears, `udp_send`, `dispatch` and `sip_command` should be mapped onto it. */
#ifndef RRC_RADIO_MODES_A_H
#define RRC_RADIO_MODES_A_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../sip/sip_session.h"
#include "util/log_line.h"

enum modes_a_mode {
    MODES_A_TRANSPARENT = 0,
    MODES_A_ICOM_CIV = 1,
    MODES_A_IC7100 = 2,
    MODES_A_FT8X7 = 3,
    MODES_A_SERIAL_CAT = 4,
};

enum {
    MODES_A_RX_MAX = 250,          /* serial frame buffer cap (0xfa) */
    MODES_A_UDP_MAX = 252,         /* largest UDP payload accepted (0xfc) */
    MODES_A_RX_BUF = MODES_A_RX_MAX + 6,
    MODES_A_BAUD_38400 = 38400,
    MODES_A_RADIO_TIMEOUT = 180,   /* 0xb4: radio unit drops the call after this many ticks of silence */
    MODES_A_CALL_RETRY = 30,       /* 0x1e */
    MODES_A_HANGUP_HOLDOFF = 5,
};

/* Header kinds of the control-channel send. */
enum modes_a_frame {
    MODES_A_FRAME_RAW = 1,    /* payload as given */
    MODES_A_FRAME_FEFE = 2,   /* payload is wrapped as FE FE <payload> FD */
};

/* Wire message type (first datagram byte, after the optional E0 pad). */
enum {
    MODES_A_MSG_SERIAL = 0,
    MODES_A_MSG_COM1 = 3,
};

enum modes_a_pin {
    MODES_A_PIN_OUT_P326,   /* P3.26 output: PTT (modes 0,1,3,4), power button (mode 2), 8V to head (panel) */
    MODES_A_PIN_OUT_P130,   /* P1.30 output: "link up" on a radio unit in modes 1,3,4 */
};

enum modes_a_led {
    MODES_A_LED_OFF = 0,
    MODES_A_LED_RESOLVING = 0x00ff,
    MODES_A_LED_ON = 0xffff,
    MODES_A_LED_ERROR = 0x0f0f,
};

enum modes_a_ptt_source {
    MODES_A_PTT_RTP = 0,
    MODES_A_PTT_KEYER = 1,
};

struct modes_a_hal {
    void *ctx;

    /* COM0. read: next received byte or -1. tx_hold(true) opens a burst on a
     * control-panel unit. */
    int (*com0_read)(void *ctx);
    void (*com0_write)(void *ctx, uint8_t byte);
    void (*com0_tx_hold)(void *ctx, bool hold);
    /* COM1/COM2 line writes (mode 4 routing, Yaesu power commands). */
    void (*com1_write)(void *ctx, const uint8_t *data, size_t len);
    void (*com2_write)(void *ctx, const uint8_t *data, size_t len);

    /* Control channel. */
    void (*udp_send)(void *ctx, const uint8_t *data, size_t len, enum modes_a_frame frame,
                     uint8_t msg_type);
    /* Antenna-switch mirror (radio unit only). */
    void (*antenna_tx)(void *ctx, const uint8_t *data, size_t len, enum modes_a_frame frame);
    /* Core control-message dispatcher (radioctrl_dispatch_msg): strips the E0
     * pad in place, handles types 1-10, returns 0 when the message is serial
     * data (type 0) that the mode must handle. *len counts the type byte. */
    int (*dispatch)(void *ctx, uint8_t *msg, uint16_t *len);

    /* SIP. Returns the session state after the command (sip_session_command
     * is void in the C session; the HAL wrapper reads the state). */
    int (*sip_command)(void *ctx, enum sip_command cmd, const char *arg);
    int (*call_state)(void *ctx);           /* enum sip_state */
    void (*set_call_state)(void *ctx, int state);
    bool (*link_ready)(void *ctx);          /* network up, session layer ready, control socket open */

    void (*audio_set_coding)(void *ctx, uint8_t quality);
    void (*mute_speaker)(void *ctx, bool mute);
    void (*pin_set)(void *ctx, enum modes_a_pin pin, bool level);
    void (*led_set)(void *ctx, unsigned index, uint16_t pattern);

    /* Optional (may be NULL): hex/ascii dump of serial traffic, one log line. */
    void (*dump)(void *ctx, char dir, const uint8_t *data, size_t len);
    log_fn log;
};

struct modes_a_config {
    bool control_panel;
    uint32_t com0_baud;
    uint32_t com2_baud;
    uint16_t char_timeout_ms;     /* mode 3 */
    uint8_t audio_quality;
    bool auto_connect;
    bool yaesu_power_onoff;
    bool leave_radio_on;          /* OpenRRC option, radio unit: the end of a call does not switch the radio off */
    uint8_t com1_mode;            /* 6 = CAT to COM0 (local), 7 = CAT to COM2 (remote) */
    uint8_t com2_mode;            /* 9 selects the mode-4 cross-routing */
    uint8_t debug_level;
    bool com0_dump;
    bool sip_debug;
    uint32_t frame_ms;            /* audio frame time: packet size x frames */
    const char *contact;          /* SIP contact called by a control panel */
    /* Program mode the unit runs. 0 means the mode this instance was initialised with. It
     * differs from `mode` only for the peer-fallback instance (modes 10 and 14 run the mode 4 handlers). */
    uint8_t program_mode;
};

/* Sampled inputs the caller refreshes before each entry point. */
struct modes_a_inputs {
    bool sense_8v;                /* P3.25 */
    bool in0_ptt;                 /* IN0 mode 2 and pin low */
    bool keyer_ptt;               /* keyer/FSK PTT active */
    bool inhibit_connect;         /* set once a web request hung the call up */
    bool fsk;                     /* USB-COMFSK in use */
    bool contact_resolving;
    bool ic7100_usb;              /* set by the peer announcement (peer_announce.h) */
    uint8_t peer_mode;            /* Program mode the peer announced, 0xff unknown */
    uint8_t negotiated_quality;
};

struct modes_a {
    enum modes_a_mode mode;
    struct modes_a_config cfg;
    struct modes_a_inputs in;
    struct modes_a_hal hal;

    uint8_t rx[MODES_A_RX_BUF];
    uint8_t rx_len;
    uint16_t char_timer_ms;       /* ms since the last COM0 byte (mode 3), saturating */
    uint16_t keepalive_ms;        /* mode 2 radio unit: ms since the last head frame */
    uint16_t comm_test_count;      /* mode 2 panel */
    uint8_t ic_flags;             /* mode 2: head flag bits other than PTT/mute */
    bool cat_reply_seen;          /* mode 4: a ';' arrived since the call came up */

    /* Link supervisor. */
    bool busy;
    uint8_t retry_timer;
    bool connected_once;
    uint8_t stay_connected;       /* reconnect wanted (mode 2 counts 2..0, 0xff after connect) */
    bool radio_up;
    bool led_error_shown;         /* "Last link error" byte is non-zero */
    bool error_byte_forced;       /* this pass stored 2 into the "Last link error" byte even over a 1 (mode 1 panel, SIP error); the glue exports it */
    uint8_t silence_ticks;        /* radio unit */
    uint8_t panel_tx_recent;
    uint8_t last_8v_sent;         /* 0, 1 or 2 = unknown */
    uint8_t last_sense_em;        /* mode 0 */
    bool request_connect;
    bool request_power;
    bool request_remote_hangup;
    uint8_t remote_disconnect;    /* initially 2 */
    uint8_t power_switch;         /* 0/1, initially 2 = unknown */
    uint8_t power_switch_sent;    /* initially 2 */
    bool p326;                    /* last level written to P3.26 */
    uint16_t tx_port;             /* UDP source port of the last rx datagram */

    /* PTT. */
    uint8_t ptt;                  /* 0 off, 1 on, 2 on (FSK) */
    uint8_t tx_memo;              /* the transmit memo the PTT routine writes with every accepted change */
    uint8_t ptt_keyer;
    uint8_t ptt_rtp;
    bool ptt_off_pending;
    uint16_t ptt_off_ticks;
};

/* Mode selection (its side effects for this group). */
void modes_a_init(struct modes_a *m, enum modes_a_mode mode, const struct modes_a_config *cfg,
                  const struct modes_a_hal *hal);

/* State for the mode 4 handlers that modes 10 and 14 run when the peer announced itself as mode 4 or
 * as a nano/PC client. Same as modes_a_init(m, MODES_A_SERIAL_CAT, ...) but
 * without the output writes of a mode selection: the hosting mode has already configured the pins. */
void modes_a_init_peer_fallback(struct modes_a *m, const struct modes_a_config *cfg, const struct modes_a_hal *hal);

/* Entry points installed by the mode. */
void modes_a_serial_rx(struct modes_a *m);   /* main loop, every pass */
void modes_a_periodic(struct modes_a *m);    /* slot 3 of the 100 ms rotation: about 1 Hz */
void modes_a_udp_rx(struct modes_a *m, const uint8_t *data, size_t len, uint16_t src_port);
void modes_a_sip_radio_data(struct modes_a *m, const char *body);

/* Timers and events. */
void modes_a_tick_1ms(struct modes_a *m);    /* Timer2 */
/* Once per second (radio-unit part): the silence watchdog of a radio unit hangs the
 * call up when no control datagram arrived for MODES_A_RADIO_TIMEOUT seconds. */
void modes_a_tick_1s(struct modes_a *m);
void modes_a_tick_ptt(struct modes_a *m);    /* delayed PTT-off countdown */
void modes_a_connect_request(struct modes_a *m);   /* web 'P', auto connect */
void modes_a_power_switch_changed(struct modes_a *m, bool level);   /* debounced; also raises the wake request */
/* level: 0 off, 1 on, 2 on (FSK). */
void modes_a_ptt(struct modes_a *m, uint8_t level, enum modes_a_ptt_source source);

/* Pure helper: number of 0xFE preamble bytes the IC-7100 power-on command
 * needs for a COM2 baud rate; 0 for an unsupported rate. */
unsigned modes_a_ic7100_power_fe_count(uint32_t com2_baud);

/* The 7-byte IC-7100 power-on command that follows the preamble. */
extern const uint8_t modes_a_ic7100_power_on[7];

#endif
