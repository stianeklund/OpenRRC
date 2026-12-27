/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Glue between the shared radio-control core (radioctrl.h) and the four per-mode modules
 * modes_a (modes 0-4), modes_b (5-9), modes_c (10-14) and modes_d (15-19).
 *
 * The four modules each carry their own HAL and their own copy of several state bytes that the core
 * also models. This unit
 *   - owns one `struct radioctrl` and the state of the one selected mode module,
 *   - builds the 20-entry handler table for radioctrl_select_mode(),
 *   - maps every module HAL onto radioctrl_hal plus the small `struct radio_modes_hal` for what the core
 *     does not provide (serial receive, SIP call commands, LEDs, pulse link, tones),
 *   - copies the state bytes both sides model in and out around each entry point.
 *
 * Wiring rules for the application:
 *   - radioctrl_hal.mute_sequence must call radio_modes_mute_sequence();
 *   - the UDP receive callback of the radio socket calls radio_modes_udp_rx();
 *   - radioctrl_tick_1s() and radioctrl_open() run at 1 Hz (1 s group slots 5 and 7);
 *   - modes_a_tick_1s() is not called: radioctrl_tick_1s() already does the same watchdog work. */
#ifndef RRC_RADIO_MODES_H
#define RRC_RADIO_MODES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "modes_a.h"
#include "modes_b.h"
#include "modes_c.h"
#include "modes_d.h"
#include "peer_announce.h"
#include "rtp_ptt_off.h"
#include "radioctrl.h"

enum radio_modes_group {
    RADIO_MODES_GROUP_NONE = 0,
    RADIO_MODES_GROUP_A,   /* modes 0..4 */
    RADIO_MODES_GROUP_B,   /* modes 5..9 */
    RADIO_MODES_GROUP_C,   /* modes 10..14 */
    RADIO_MODES_GROUP_D    /* modes 15..19 */
};

/* Pins the modules use that radioctrl_pin does not name. */
enum radio_modes_pin {
    RADIO_MODES_PIN_P011,  /* COM0 RXD level (mode 6 radio power sense, mode 17 wake) */
    RADIO_MODES_PIN_P125,  /* busy input (modes 11, 18); "RTP LED" feedback output in mode 6 */
    RADIO_MODES_PIN_IN0,   /* IN0 contact, P2.10 (FIO2PIN1 bit 2): PTT when "IN0 mode" is PTT and the pin is low */
    RADIO_MODES_PIN_P209,  /* COM1 CTS input of boards with hardware revision <= 2, read by the COM pollers */
    RADIO_MODES_PIN_P428,  /* COM1 CTS input of later boards */
};

/* Capabilities of the modules that radioctrl_hal lacks. All are required except where marked. */
struct radio_modes_hal {
    void *ctx;
    int (*com0_read)(void *ctx);                           /* next COM0 byte or -1 */
    bool (*system_ready)(void *ctx);                       /* STUN done == 7 */
    /* Run a SIP session command; returns the call state afterwards. */
    int (*sip_command)(void *ctx, int command, const char *arg);
    void (*set_call_state)(void *ctx, int state);
    void (*audio_set_coding)(void *ctx, int quality);      /* "Audio quality" index */
    void (*led_set)(void *ctx, unsigned index, uint16_t pattern);
    bool (*pin_read)(void *ctx, enum radio_modes_pin pin);
    void (*pin_write)(void *ctx, enum radio_modes_pin pin, bool level);
    void (*com0_txd_enable)(void *ctx, bool on);
    bool (*ptt_input)(void *ctx);
    bool (*fsk_active)(void *ctx);
    bool (*usb_ptt)(void *ctx);                            /* USB RTS PTT latch, read live */
    void (*com0_flush_rx)(void *ctx);
    /* TIMER0 pulse link (timers.h): replay symbols, PTT frames, capture arming. */
    void (*pulse_play)(void *ctx, const uint8_t *symbols, size_t count, uint8_t extra_replays);
    void (*pulse_ptt_frame)(void *ctx, bool on);
    void (*pulse_capture_init)(void *ctx);                 /* modes 9, 13 */
    bool (*tone_playing)(void *ctx);
    void (*tone_stop)(void *ctx);
    void (*keyer_speed_set)(void *ctx, uint8_t wpm);
    /* Optional. A peer announcement changed the COM2 mode: store the "COM2 mode"
     * setting; when `apply_function` is set also reconfigure the running COM2 function. */
    void (*com2_mode_set)(void *ctx, uint8_t mode, bool apply_function);
    /* Optional, group D (modes 15..19). com0_message: trace and write one whole message to the radio (NULL: the
     * radioctrl TX bracket, untraced). com0_trace_rx: trace a frame read from the radio. */
    void (*com0_message)(void *ctx, const uint8_t *data, size_t len);
    void (*com0_trace_rx)(void *ctx, const uint8_t *data, size_t len);
    uint8_t (*rtp_mute)(void *ctx, int request); /* optional: -1 query, 0 clear, 1 set */
};

/* Setup values the module configurations need beyond struct radioctrl_config. */
struct radio_modes_settings {
    uint32_t com0_baud;
    uint32_t com2_baud;
    uint16_t char_timeout_ms;
    uint8_t audio_quality;
    bool yaesu_power_onoff;
    uint8_t com1_mode;            /* as set by the COM function setup */
};

/* Flags other firmware parts own; the application refreshes them. */
struct radio_modes_env {
    bool com0_dump;
    bool sip_debug;
    bool slow_poll;               /* mode 10/18 debug toggles */
    bool inhibit_connect;
    bool ic7100_usb;
    uint8_t negotiated_quality;
    bool keep_radio_on;
    bool leave_radio_on;          /* OpenRRC option, radio unit: the end of a call does not switch the radio off, read live */
    bool call_restart;            /* the old call of the same caller was dropped and its new one follows at once */
    bool keyer_speed_sync;
    bool call_inhibit;
    uint8_t ts590_pass;           /* OpenRRC option of program mode 20 (enum modes_d_ts590_pass), read live */
};

/* True for the program modes in which the radio unit itself switches the radio off at the end of a call and can leave it on.
 * Not modes 6 and 13: there the line that holds the radio on is also released with PTT, and PTT must always drop. */
bool radio_modes_can_leave_on(uint8_t program_mode);

struct radio_modes {
    struct radioctrl rc;          /* the handlers recover this struct from &rc: keep it a member */
    struct radio_modes_hal hal;
    struct radio_modes_settings set;
    struct radio_modes_env env;
    enum radio_modes_group group;
    union {
        struct modes_a a;
        struct modes_b b;
        struct mc_ctx c;
        struct modes_d d;
    } m;
    /* Peer announcement: modes 10 and 14 hand over to the mode 4 handlers, which run on
     * their own instance because `m` holds the state of the selected group. */
    struct peer_announce_result peer;
    struct modes_a fallback_a;
    uint8_t last_8v_radio;        /* last 8V state sent by a radio unit (2 = uninitialised/not in call) */
    uint8_t last_8v_panel;        /* last 8V state sent by a control panel (2 = uninitialised/not in call) */
    bool latch_remote_hangup;     /* consumed by radio_modes_wake */
    bool latch_wake;
};

void radio_modes_init(struct radio_modes *rm, const struct radioctrl_config *cfg,
                      const struct radioctrl_hal *rc_hal, const struct radio_modes_hal *hal,
                      const struct radio_modes_settings *set);

/* The RADIOCTRL_MODE_COUNT handler sets installed by radioctrl_select_mode; entries of unknown modes do not exist. */
const struct radioctrl_mode_handlers *const *radio_modes_table(void);

/* Group of a program mode, RADIO_MODES_GROUP_NONE for mode >= 21. */
enum radio_modes_group radio_modes_group_of(uint8_t mode);

/* Select rm->rc.cfg.mode. Call once after radio_modes_init. */
void radio_modes_select(struct radio_modes *rm);

/* Called by the SIP parser: INVITE -> (false, 0xff), User-Agent -> (nano, Mode=),
 * a=device:rrc-nano -> (true, 0xff). Radio units only. */
void radio_modes_peer_announce(struct radio_modes *rm, bool is_nano, uint8_t peer_mode);

/* Called by the one-second RTP watchdog when the audio stream stops during a call:
 * a radio unit releases the radio's PTT. */
void radio_modes_rtp_timeout(struct radio_modes *rm);

/* The call is over: if the radio transmits, release its PTT the way the mode needs, and forget who keyed it. */
void radio_modes_call_ended(struct radio_modes *rm);

/* Datagram received on the radio socket (the per-mode UDP callbacks). Only the other end of the call is heard
 * (radioctrl_from_peer). */
void radio_modes_udp_rx(struct radio_modes *rm, const uint8_t *data, size_t len, const uint8_t src_ip[4], uint16_t src_port);

/* The COM2 poller closed a frame. Only the mode 4 supervisor reads this flag, so it lands in the mode A state
 * (or, in the other groups, in the instance the peer fallback runs on). */
void radio_modes_cat_reply_seen(struct radio_modes *rm);

/* Type-7 control message (mute marker / pulse frame), already gated on a call and applied to the mute flag by radioctrl: replays the
 * symbols on TIMER0 in every mode. Wire radioctrl_hal.mute_sequence to this. */
void radio_modes_mute_sequence(struct radio_modes *rm, const uint8_t *data, size_t len);

/* 1 ms tick of the modes' own timers (TIMER2). */
void radio_modes_tick_1ms(struct radio_modes *rm);

/* Shared 8V / PTT sense synchronisation, called by modes_c and modes_d. */
void radio_modes_eight_volt_report(struct radio_modes *rm, int call_state);

/* The SIP layer reports an error (modes 7 and 9 use it). */
void radio_modes_note_sip_error(struct radio_modes *rm);

/* Mode dependent PTT drive; wire radioctrl_hal.ptt_set to this. */
void radio_modes_ptt(struct radio_modes *rm, uint8_t level, bool from_keyer);

/* Live "Radio" indicator for the status page. */
bool radio_modes_radio_on(const struct radio_modes *rm);

/* Read and clear the connection-request latches (mode dependent). */
bool radio_modes_wake(struct radio_modes *rm);

#endif
