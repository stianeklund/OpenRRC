/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Program modes 10..14 of the RRC unit.
 *
 *   10  Yaesu FT-450/950/2000/5000/9000 "twin"  ';'-framed CAT, per-model translation
 *   11  Transparent, 2/4-wire                    byte pipe plus the E&M lead over SIP
 *   12  DX-SR8                                   byte pipe plus SWDS PTT strings
 *   13  ID-E880                                  FE..FD frames, ONOFF over SIP
 *   14  Elecraft K3 "twin"                       ';'-framed CAT, KS/PS handling
 *
 * Each mode has three handlers (serial rx, ~100 ms periodic, SIP radio
 * data) and one UDP receive callback. They are mc_serial_poll, mc_periodic, mc_sip_data and
 * mc_udp_rx. Everything that touches hardware, the network or the SIP session goes through
 * `struct mc_hal`; state lives in `struct mc_ctx`. No globals.
 *
 * radio_modes.c connects this module to the radio control core (radioctrl.h): it implements `struct mc_hal` and
 * copies the state bytes both sides model around each call.
 */
#ifndef RRC_RADIO_MODES_C_H
#define RRC_RADIO_MODES_C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum mc_mode {
    MC_MODE_YAESU_TWIN = 10,
    MC_MODE_TRANSPARENT = 11,
    MC_MODE_DX_SR8 = 12,
    MC_MODE_ID_E880 = 13,
    MC_MODE_K3_TWIN = 14,
};

/* Yaesu model codes. The values double as masks in the init tables. */
enum mc_yaesu_model {
    MC_YAESU_FT450 = 0x01,
    MC_YAESU_FT950 = 0x02,
    MC_YAESU_FT2000 = 0x04,
    MC_YAESU_FT5000 = 0x08,
    MC_YAESU_FT9000 = 0x10,
};

/* Same numbering as enum sip_state. */
enum mc_call_state {
    MC_CALL_IDLE = 0,
    MC_CALL_IN_CALL = 2,
    MC_CALL_RINGING = 3,
    MC_CALL_ERROR = 6,
};

enum mc_in_pin {
    MC_IN_SENSE,  /* P3.25: radio-on sense (radio unit) / local rig sense (panel) */
    MC_IN_BUSY,   /* P1.25: while high the init sequences are held back; E lead in mode 11 */
    MC_IN_KEY_READBACK, /* P3.26 read back (panel diagnostics only) */
};

enum mc_out_pin {
    MC_OUT_KEY,         /* P3.26: PTT / power key / 8V mirror, meaning depends on mode and role */
    MC_OUT_RADIO_POWER, /* P1.30: radio power line on the radio unit */
};

enum { MC_LED_STATUS = 0, MC_LED_CALL = 1 };
enum { MC_LED_OFF = 0x0000, MC_LED_DIM = 0x00ff, MC_LED_SOLID = 0xffff, MC_LED_ERROR = 0x0f0f };

enum { MC_UDP_TYPE_DATA = 0, MC_UDP_TYPE_COM1 = 3 };

/* Settings and flags owned by other firmware modules. The host refreshes them between
 * calls; this module only reads them. */
struct mc_env {
    bool ctrl_panel;          /* "CtrlPanel" */
    bool call_inhibit;        /* suppresses outgoing calls */
    bool led_dim;             /* status LED dimmed */
    uint8_t debug_level;      /* 0..3 */
    bool debug_sip;           /* log incoming SIP radio data */
    bool slow_poll;           /* "mode-10 debug" toggle: 10 s poll, 12 s timeout */
    bool keep_radio_on;       /* mode 11 panel: latch the call after the first power request */
    bool leave_radio_on;      /* OpenRRC option, radio unit: the end of a call does not switch the radio off (modes 10, 12, 14) */
    bool keyer_speed_sync;    /* mode 14 panel: forward the radio's keyer speed */
    bool keyer_ptt;           /* mode 10 panel: PTT held by the keyer */
    bool local_power_on;      /* panel: debounced power state of the local rig */
    bool peer_fallback;       /* radio unit: peer announced as nano/mode 4, use the mode 4 handlers */
    uint8_t com1_mode;        /* COM1 mode setting (6/7 = mirror COM0 traffic) */
    uint8_t com2_mode;        /* COM2 mode setting (6/9 = mirror) */
    uint8_t audio_quality;    /* configured quality, used by the panel */
    uint16_t negotiated_coding; /* coding the radio unit adopts after answering */
    uint16_t jitter_delay_ms; /* RTP jitter depth, scales the delayed PTT off */
};

enum mc_udp_result { MC_UDP_NOT_CONSUMED = 0, MC_UDP_CONSUMED = 1 };

struct mc_hal {
    void *user;

    /* COM0 */
    int (*serial_getc)(void *user);                 /* -1: empty */
    void (*serial_putc)(void *user, uint8_t byte);
    void (*serial_tx_enable)(void *user, bool on);  /* RS-485 style direction bracket */

    /* radioctrl UDP. type 0 = radio data. framed: payload is wrapped as FE data FD. */
    void (*udp_send)(void *user, uint8_t type, bool framed, const uint8_t *data, size_t len);
    /* Generic control-message dispatcher (types 1..10). Strips an E0 pad prefix and may
     * shrink *len. Returns MC_UDP_CONSUMED for everything but a type-0 message. */
    int (*udp_dispatch)(void *user, uint8_t *msg, size_t *len);
    void (*antenna_switch_send)(void *user, const uint8_t *data, size_t len);
    void (*mirror_serial)(void *user, int port, const uint8_t *data, size_t len); /* COM1 / COM2 */

    /* SIP session */
    int (*call_state)(void *user);
    void (*set_call_state)(void *user, int state);
    void (*sip_call)(void *user);          /* call the configured contact */
    void (*sip_hangup)(void *user);
    bool (*sip_answer)(void *user);        /* true when the call is now connected */
    void (*sip_send_data)(void *user, const char *body);

    /* Shared firmware services */
    bool (*link_ready)(void *user);        /* network + system ready + radioctrl open */
    bool (*power_event)(void *user);       /* read-and-clear */
    void (*note_remote_disconnect)(void *user);
    void (*set_led)(void *user, int led, uint16_t pattern);
    void (*audio_set_coding)(void *user, int coding);
    bool (*tone_playing)(void *user);
    void (*tone_stop)(void *user);
    bool (*pin_read)(void *user, enum mc_in_pin pin);
    void (*pin_write)(void *user, enum mc_out_pin pin, bool level);
    void (*speaker_mute)(void *user, bool mute);
    void (*mic_ptt_frame)(void *user, bool on);   /* mode 13 */
    void (*mic_capture_init)(void *user);         /* mode 13 */
    void (*radio_power_dir_init)(void *user);     /* radio unit P1.30 output, low (mode 13) */
    void (*power_sense_report)(void *user, int call_state); /* shared 8V reporter */
    void (*keyer_speed_set)(void *user, uint8_t wpm); /* mode 14 panel */

    /* Mode 4 handlers, used when env.peer_fallback is set. May be NULL. */
    void (*fallback_serial)(void *user);
    void (*fallback_periodic)(void *user);
    void (*fallback_udp)(void *user, const uint8_t *datagram, size_t len);

    log_fn log;
};

enum { MC_LINE_CAP = 256, MC_WINDOW = 18, MC_RIT_CAP = 16 };

struct mc_ctx {
    enum mc_mode mode;
    struct mc_hal hal;
    struct mc_env env;

    /* 1 kHz timers */
    uint16_t ms_since_rx;
    uint16_t ms_since_poll;
    uint16_t hold_ms;            /* 50 ms echo suppression after a TS toggle */
    uint16_t ps_hold_ms;
    uint16_t rg_block_ms[2];
    uint16_t rg_skip_ms[2];

    /* COM0 line state */
    uint8_t rx[MC_LINE_CAP];
    uint8_t rx_len;
    uint8_t window[MC_WINDOW];   /* mode 12: sliding window for the SWDS strings */
    uint8_t window_len;
    uint16_t comm_test;          /* mode 13 panel */

    /* shared call/radio state */
    bool radio_alive;            /* mode 10 / mode 14 */
    bool radio_flag;             /* radio unit switched the radio on for this call */
    bool want_call;
    bool in_call_seen;           /* panel entry actions done */
    bool led_error_shown;
    uint8_t holdoff;             /* call attempt hold-off, periodic ticks */
    uint8_t init_holdoff;        /* after entering the call, before the init sequence */
    uint8_t activity;            /* radio unit: loaded with 180 on traffic from the panel */
    uint8_t panel_activity;      /* panel: 2 after traffic from the rig */
    uint8_t init_index;
    bool init_done;
    bool ts_sent;                /* mode 10 FT-950 */
    uint8_t keyer_poll;          /* mode 14 */
    uint8_t last_power_sent;     /* mode 13: 0, 1, or 2 = nothing yet */

    /* PTT */
    uint8_t ptt_state;
    uint8_t ptt_out;
    uint8_t ptt_src_keyer;
    uint8_t ptt_src_rtp;
    uint16_t ptt_off_ticks;      /* 10 ms ticks until the delayed PTT off */
    bool ptt_off_armed;
    bool e_lead_last;            /* mode 11 */

    /* Yaesu translator */
    uint8_t local_model;
    uint8_t remote_model;
    uint8_t band[2];             /* leading two frequency digits of FA/FB */
    char fr_string[8];
    char rit_string[MC_RIT_CAP];
    char meter_select;
    uint8_t an_last[2];
    uint16_t rg_last[2];
    uint16_t rg_cur[2];
    uint16_t rg_prev[2];
    uint8_t vf_level[2];
    bool vf_known[2];

    /* K3 translator */
    bool k3_local;
    bool k3_remote;
};

bool mc_init(struct mc_ctx *ctx, enum mc_mode mode, const struct mc_hal *hal,
             const struct mc_env *env);
/* Start-up side effects performed when a mode is registered / radioctrl is opened. */
void mc_start(struct mc_ctx *ctx);

void mc_tick_ms(struct mc_ctx *ctx);   /* 1 kHz */
void mc_tick_10ms(struct mc_ctx *ctx); /* delayed PTT off, mode 11 E lead */

void mc_serial_poll(struct mc_ctx *ctx);
void mc_periodic(struct mc_ctx *ctx);  /* ~100 ms */
void mc_sip_data(struct mc_ctx *ctx, const char *body);
void mc_udp_rx(struct mc_ctx *ctx, const uint8_t *datagram, size_t len);

/* PTT entry. value 0/1, 2 = FSK PTT. from_keyer: keyer rather than RTP. */
void mc_ptt(struct mc_ctx *ctx, uint8_t value, bool from_keyer);

/* CAT translators. `buf` has MC_LINE_CAP bytes, `len` < MC_LINE_CAP. Returns the new
 * length; 0 means drop the frame. */
size_t mc_yaesu_translate(struct mc_ctx *ctx, bool from_udp, uint8_t *buf, size_t len);
size_t mc_k3_translate(struct mc_ctx *ctx, bool from_udp, uint8_t *buf, size_t len);

#endif
