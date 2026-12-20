/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WinKeyer (K1EL WK2 style) serial emulation of the RRC-1258 control panel.
 *
 * A host logging program talks WinKeyer over any of the three serial ports
 * that are set to WinKeyer mode. This module parses the byte stream, queues
 * text in a 128 byte buffer and keys it out as Morse, one element at a time,
 * from a 1 ms tick. Everything the outside world sees goes through the HAL:
 * serial bytes to the host, key events to the remote radio, the local
 * sidetone, the speed source and the call state. There are no globals. */
#ifndef RRC_WINKEYER_H
#define RRC_WINKEYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WINKEYER_PORT_COUNT 3u      /* serial ports 1..3 can run WinKeyer */
#define WINKEYER_BUFFER_SIZE 128u   /* text/command ring buffer */
#define WINKEYER_CMD_MAX 24u        /* command assembly buffer */

#define WINKEYER_REVISION 0x17u         /* reply to "host open" */
#define WINKEYER_STATUS_IDLE 0xC0u
#define WINKEYER_STATUS_BUSY 0xC4u
#define WINKEYER_STATUS_BREAKIN_BUSY 0xC6u  /* paddle took over the key */
#define WINKEYER_SPEED_POT_BASE 0x80u       /* speed pot byte: 0x80 | (wpm - min) & 0x3F */
#define WINKEYER_GET_VALUES_LEN 15u         /* admin "get values" reply, all zero */

#define WINKEYER_DEFAULT_DAH_RATIO_X10 30u
#define WINKEYER_DEFAULT_SIDETONE_HZ 800u
#define WINKEYER_DEFAULT_SIDETONE_VOLUME 20u
#define WINKEYER_DEFAULT_KEY_PARAM 50u

/* Key transition for the remote radio (8 byte packet in v2.95:
 * u32 timestamp, state, key_param, dit_ms, sequence). */
struct winkeyer_key_event {
    uint32_t timestamp_ms; /* internal 1 ms clock; key-up is stamped in advance */
    bool key_down;
    uint8_t key_param;
    uint8_t dit_ms;
    uint8_t sequence;      /* counts every event, wraps; first event is 1 */
};

struct winkeyer_hal {
    void *ctx;
    /* Write bytes to serial port 1..3. */
    void (*serial_write)(void *ctx, unsigned port, const uint8_t *data, size_t len);
    /* True when serial port 1..3 is in WinKeyer mode (re-queried on every write). */
    bool (*port_is_winkeyer)(void *ctx, unsigned port);
    /* Current speed in WPM (speed pot, fixed speed or remote speed). */
    unsigned (*speed_wpm)(void *ctx);
    /* True while the SIP call to the radio is established. */
    bool (*call_active)(void *ctx);
    /* Send a key transition to the remote radio. */
    void (*key_event)(void *ctx, const struct winkeyer_key_event *event);
    /* Play a local sidetone burst. */
    void (*sidetone)(void *ctx, uint16_t hz, uint8_t volume, uint16_t duration_ms);
    /* Console debug text, printed as it comes: fragments carry their own line ends. May be NULL. */
    void (*print)(void *ctx, const char *text);
};

struct winkeyer_config {
    bool control_panel;       /* "Control panel" unit; the tick does nothing otherwise */
    bool keyer_enabled;       /* keyer on; also gates the paddle lockout */
    uint8_t dah_ratio_x10;    /* dah length in dits * 10 (30 = 3:1) */
    uint16_t sidetone_hz;     /* 0 = no local sidetone */
    uint8_t sidetone_volume;
    uint8_t key_param;        /* copied into every key event */
    bool debug;               /* console toggle "winkeyer-debug" */
};

struct winkeyer {
    struct winkeyer_config config;
    struct winkeyer_hal hal;

    uint8_t ring[WINKEYER_BUFFER_SIZE];
    uint8_t ring_count;  /* queued bytes, 0..128 */
    uint8_t ring_head;   /* next byte to send */
    uint8_t ring_tail;   /* append position (movable by 16h commands) */

    uint8_t cmd[WINKEYER_CMD_MAX];
    uint8_t cmd_len;

    bool echo;           /* WK mode bit 2: echo sent characters back */
    bool busy_reported;  /* 0xC4 was sent and 0xC0 is still owed */
    bool paddle_lock;    /* manual paddling: buffered commands are refused */
    bool insert_mode;    /* 16h 01: inserting at tail instead of appending */
    bool merge_pending;  /* 1Bh merge: next gap is one dit */

    uint8_t pot_min_wpm;       /* from command 05h */
    uint8_t reported_wpm;      /* last speed seen by the tick */
    uint8_t host_wpm;          /* command 02h speed, 0 = use the speed source */
    uint8_t buffered_wpm;      /* 1Ch buffered speed, 0 = none */
    uint8_t wait_seconds;      /* 1Ah wait, decremented by winkeyer_tick_second */
    uint16_t countdown_ms;     /* time left in the current element + gap */
    uint32_t now_ms;           /* internal clock, +1 per tick */
    uint8_t event_sequence;
    const char *pattern;       /* remaining elements of the current character */
};

void winkeyer_init(struct winkeyer *wk, const struct winkeyer_config *config,
                   const struct winkeyer_hal *hal);

/* One byte received on any WinKeyer-mode serial port (all ports share the parser). */
void winkeyer_rx_byte(struct winkeyer *wk, uint8_t byte);

/* Call every 1 ms. */
void winkeyer_tick_ms(struct winkeyer *wk);

/* Call every second (advances the 1Ah wait). */
void winkeyer_tick_second(struct winkeyer *wk);

/* Manual paddle started (true) or finished (false). Starting flushes the buffer. */
void winkeyer_paddle(struct winkeyer *wk, bool active);

/* Dit length in ms for a speed: (1200 / wpm) & 0xFF,
 * 0 for wpm 0. */
uint8_t winkeyer_dit_ms(unsigned wpm);

/* Morse elements ('.' and '-') of a character byte; "" when the byte has none. */
const char *winkeyer_pattern(uint8_t character);

#endif
