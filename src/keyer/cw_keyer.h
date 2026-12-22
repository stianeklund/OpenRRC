/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Keyer of the RRC-1258.
 *
 * One `struct cw_keyer` is both halves of the CW path:
 *   control panel (CP): iambic / straight-key keyer on the paddle inputs, a Morse text player for
 *     the IP announcement, and timestamped key events sent to the radio site (UDP type 5);
 *   radio site (RS): receives ASCII characters (UDP type 8) and key events (type 5 / 10), turns
 *     characters into timed key events, and replays the event queue on the key and PTT outputs.
 * All hardware and network effects go through `struct cw_keyer_hal`; sampled inputs are
 * written by the caller into `ck->in`. Nothing blocks or allocates. No globals.
 *
 * Call cw_keyer_tick_1ms() once per millisecond, from the 1 ms task
 * just before the WinKeyer tick. */
#ifndef RRC_KEYER_CW_KEYER_H
#define RRC_KEYER_CW_KEYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum {
    CWK_ASCII_QUEUE_MAX = 10,   /* characters waiting at the radio site */
    CWK_EVENT_QUEUE_MAX = 20,   /* timed key events waiting for replay */
    CWK_EVENT_WIRE_LEN = 8,     /* tick u32 LE, key, delay_ms, dit_ms, seq */
    CWK_ASCII_MSG_LEN = 7,      /* type 8 message: type, subtype, seq, weight, delay, wpm, char */
    CWK_ACK_LEN = 4,            /* type 8 acknowledgement: kind, seq, free, char */
    CWK_TEXT_MAX = 32,          /* longest Morse text (33 bytes are copied, incl. NUL) */
    CWK_OUTPUT_COUNT = 3,       /* OUT0..OUT2 */
    CWK_EVENT_AHEAD_MAX_MS = 2000,   /* an event further ahead than this belongs to another clock */
    CWK_KEY_STUCK_TIMEOUT_MS = 1000, /* key held without a new event is released after 1001 ms */
};

/* Subtype byte (offset 1) of the type 8 ASCII message. */
enum cwk_ascii_subtype {
    CWK_ASCII_CHAR = 1,
    CWK_ASCII_PURGE = 2,
    CWK_ASCII_CHAR_WORD_END = 7,   /* last character of a word: shorter gap after it */
};

/* First byte of the 4 byte acknowledgement sent back to the control panel. */
enum cwk_ack_kind {
    CWK_ACK_DONE = 3,      /* character fully keyed */
    CWK_ACK_PURGED = 4,
    CWK_ACK_QUEUED = 5,
    CWK_ACK_REJECTED = 6,
};

enum cwk_iambic {
    CWK_IAMBIC_SQUEEZE = 0,      /* classic squeeze keyer */
    CWK_IAMBIC_MODE_A = 1,
    CWK_IAMBIC_MODE_B = 2,
    CWK_IAMBIC_MODE_B_AUTO_SPACE = 3,
};

/* Settings "OUTn mode" values that the keyer drives. */
enum cwk_out_mode {
    CWK_OUT_KEYER = 1,        /* key line */
    CWK_OUT_KEYER_PTT = 5,    /* PTT line driven by keyer activity */
};

/* Setting "IN0 mode": value 1 makes the IN0 contact a straight key. */
enum cwk_in0_mode {
    CWK_IN0_STRAIGHT_KEY = 1,
};

/* Timed key transition. Same 8 bytes the control panel sends (UDP type 5). */
struct cwk_event {
    uint32_t tick;       /* ms on the sender's keying clock */
    uint8_t key;         /* bit 0 = key down; bits 7..1 = value for the receive hold-off counter */
    uint8_t delay_ms;    /* sender's "key delay": jitter buffer depth the receiver should use */
    uint8_t dit_ms;
    uint8_t seq;         /* wraps */
};

struct cw_keyer_hal {
    void *ctx;
    /* UDP type 8 acknowledgement to the control panel (CWK_ACK_LEN bytes). */
    void (*send_ack)(void *ctx, const uint8_t *msg, size_t len);
    /* UDP type 5 key event to the radio site (CP only). */
    void (*send_key_event)(void *ctx, const struct cwk_event *event);
    /* Drive OUT0..OUT2 (index 0..2). Called only for outputs configured for the function. */
    void (*output_set)(void *ctx, unsigned out, bool level);
    /* Radio PTT requested by the keyer (setting "PTT activated by Keyer"). */
    void (*keyer_ptt)(void *ctx, bool on);
    /* Local sidetone: start a burst / cut the running burst `release_ms` from now. */
    void (*sidetone_start)(void *ctx, uint16_t hz, uint8_t db, uint16_t duration_ms);
    void (*sidetone_release)(void *ctx, uint16_t release_ms);
    /* WinKeyer hook: manual paddling began (true) or ended (false). May be NULL. */
    void (*paddle_hook)(void *ctx, bool active);
    /* Debug text, already filtered by `config.debug_level`. May be NULL. */
    log_fn log;
};

/* Keyer settings and the neighbouring ones the keyer reads. */
struct cw_keyer_config {
    bool control_panel;          /* "Control panel" */
    bool enable;                 /* "Enable" */
    uint8_t speed_wpm;           /* "Speed wpm [0/10-40]"; below 10 = use the pot */
    uint8_t iambic;              /* enum cwk_iambic */
    bool paddle_reverse;
    uint8_t weight;              /* "Weight [25-40]": dah length in tenths of a dit (30 = 3:1) */
    uint16_t sidetone_hz;        /* 0 = no paddle sidetone */
    uint8_t sidetone_db;         /* attenuation, 0 = loudest */
    bool sidetone_key_input;     /* deviation from v2.95: local sidetone for straight key / external keyer / USB DTR */
    bool sidetone_paddle;        /* deviation from v2.95: local sidetone for the built-in iambic paddle keyer */
    uint16_t lf_delay_ms;        /* "Lf delay ms [0-500]": sidetone is cut this long (+5) after key-up */
    uint16_t key_delay_ms;       /* "Key delay ms [0-250]"; only the low byte travels in events */
    uint8_t out_mode[CWK_OUTPUT_COUNT];   /* OUT0..OUT2 mode */
    uint8_t in0_mode;
    bool ptt_as_ptt;             /* "PTT activated by Keyer" */
    uint16_t ptt_tail_ms;        /* "PTT tail delay ms [0-999]" */
    uint8_t speed_pot_min;       /* "Speed pot min wpm" */
    uint8_t speed_pot_max;
    bool ip_morse;               /* "IP identification (morse)", caller side */
    uint8_t audio_tone_db;       /* "Audio tones -db": text player volume when non-zero */
    uint8_t debug_level;
};

/* Values the caller samples before each tick. */
struct cw_keyer_inputs {
    bool paddle_tip_closed;      /* EINT3 input low */
    bool paddle_ring_closed;     /* EINT1 input low */
    bool straight_key_closed;    /* EINT0 input low */
    bool usb_dtr_cw;             /* "USB DTR as CW" enabled and DTR asserted */
    uint16_t speed_pot;          /* ADC channel 0, 0..1023 */
    bool k3_mini_strap;          /* P1.24 sampled at boot, meaningful on a CP */
};

struct cwk_ascii_entry {
    uint8_t seq;
    uint8_t character;
    bool word_end;
};

/* Control-panel keyer state. */
enum cwk_cp_state {
    CWK_CP_IDLE = 0,        /* waiting for a contact */
    CWK_CP_ELEMENT = 1,     /* key down */
    CWK_CP_GAP = 2,         /* one dit key up after an element */
    CWK_CP_CHAR_SPACE = 3,  /* mode B + auto space: remainder of the 3 dit character gap */
};

struct cw_keyer {
    struct cw_keyer_config cfg;
    struct cw_keyer_hal hal;
    struct cw_keyer_inputs in;

    uint8_t remote_wpm;              /* set by the K3/mini "KSnnn;" command */

    /* ---- shared output state ---- */
    bool event_flag;                 /* last queued events came from a type 10 message */
    uint8_t rx_hold;                 /* non-zero while the key is (or just was) down */
    bool key_active;                 /* CP keyer is in an element */

    /* ---- radio site: characters ---- */
    struct cwk_ascii_entry ascii[CWK_ASCII_QUEUE_MAX];
    uint8_t ascii_count;
    uint8_t ascii_delay_ms;          /* from the latest character message, min 1 */
    uint8_t ascii_wpm;
    uint8_t ascii_weight;
    bool done_pending;
    uint8_t done_seq;
    uint8_t done_char;
    uint8_t gen_seq;                 /* sequence number of generated events */
    uint32_t gen_tick;               /* generator clock */

    /* ---- radio site: replay ---- */
    struct cwk_event events[CWK_EVENT_QUEUE_MAX];
    uint8_t event_count;
    uint32_t play_tick;              /* local replay clock */
    uint32_t last_play_tick;         /* replay clock of the last played event, 0 = none */
    bool key_down;
    bool resync_pending;             /* queue idle, next event re-aligns the clock */
    uint8_t expected_seq;
    uint16_t ptt_tail;
    bool ptt_on;                     /* PTT lines last written (v2.95 rewrites them every ms) */

    /* ---- control panel: paddle FSM ---- */
    uint8_t cp_state;                /* enum cwk_cp_state */
    uint16_t cp_count;
    uint8_t cp_dit_ms;
    uint8_t cp_contacts;             /* 1 dit, 2 dah, 4 straight key (pending request) */
    uint8_t cp_opposite;
    uint32_t cp_tick;
    bool cp_key;
    bool cp_sidetone_on;             /* true while the current element started a local sidetone burst */
    uint8_t cp_key_param;
    uint8_t cp_seq;

    /* ---- control panel: Morse text player ---- */
    char text[CWK_TEXT_MAX + 1];
    uint8_t text_pos;                /* index of the next character */
    const char *pattern_next;
    bool text_active;
    uint16_t text_count;
};

/* Reset all state. `cfg` and `hal` are copied; `hal.log`, `paddle_hook` may be NULL. */
void cw_keyer_init(struct cw_keyer *ck, const struct cw_keyer_config *cfg,
                        const struct cw_keyer_hal *hal);

/* Apply new keyer settings: outputs off, event queue emptied. */
void cw_keyer_set_config(struct cw_keyer *ck, const struct cw_keyer_config *cfg);

/* The call ended or the link to the control panel is lost: a radio site forgets what it still had to send and drives the key
 * and PTT lines off. The radio PTT itself (hal.keyer_ptt) is not touched, the caller releases it. No effect on a panel. */
void cw_keyer_abort(struct cw_keyer *ck);

/* 1 ms task. */
void cw_keyer_tick_1ms(struct cw_keyer *ck);

/* UDP type 8 message (whole message incl. the type byte). Radio site only (false on a CP or a
 * short message, true when consumed). */
bool cw_keyer_ascii_rx(struct cw_keyer *ck, const uint8_t *msg, size_t len);

/* UDP type 5 / 10 message body (the 8 bytes after the type byte). `type10` is the
 * dispatcher's `type == 10`. False when too short or the queue is full (event dropped). */
bool cw_keyer_event_rx(struct cw_keyer *ck, const uint8_t *body, size_t len, bool type10);

/* Play `text` as Morse on the sidetone (CP; at most CWK_TEXT_MAX bytes are kept). */
void cw_keyer_play_text(struct cw_keyer *ck, const char *text);
bool cw_keyer_text_active(const struct cw_keyer *ck);
void cw_keyer_text_stop(struct cw_keyer *ck);

/* Speed set by a K3/mini "KSnnn;" command; used when the strap is set. */
void cw_keyer_set_remote_wpm(struct cw_keyer *ck, uint8_t wpm);

/* Speed source and dit length. */
unsigned cw_keyer_speed_wpm(const struct cw_keyer *ck);
uint8_t cw_keyer_dit_ms(unsigned wpm);                       /* (1200 / wpm) & 0xff, 0 for 0 */

/* Keyer enabled; receive hold-off active (RTP transmit is suppressed). */
bool cw_keyer_enabled(const struct cw_keyer *ck);
bool cw_keyer_rx_hold(const struct cw_keyer *ck);

/* Morse elements of a character ("" when none; characters 0x20..0xff). */
const char *cw_keyer_pattern(uint8_t character);

/* Event wire format helpers. */
void cwk_event_encode(const struct cwk_event *event, uint8_t out[CWK_EVENT_WIRE_LEN]);
void cwk_event_decode(const uint8_t in[CWK_EVENT_WIRE_LEN], struct cwk_event *event);

#endif
