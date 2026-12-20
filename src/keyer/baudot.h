/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Baudot (RTTY, 5-bit) FSK keyer on the OUT0..OUT2 lines.
 *
 * A queue of 5-bit codes is sent by a tick state machine (call baudot_tick() once per millisecond,
 * from the same tick as the keyers): start bit (space), five data bits LSB first, then the line
 * rests at mark for the stop time. 22 ticks per bit and 33 ticks stop time give 45.45 baud with
 * 1.5 stop bits. Each OUTn line follows the key only when its mode setting is 6 (line = mark) or
 * 7 (line = space, inverted); other modes are left alone. */
#ifndef RRC_KEYER_BAUDOT_H
#define RRC_KEYER_BAUDOT_H

#include <stdbool.h>
#include <stdint.h>
#include "util/log_line.h"

enum {
    BAUDOT_QUEUE_SLOTS = 32,
    BAUDOT_CODE_MASK = 0x1f,
    BAUDOT_BIT_TICKS = 22,
    BAUDOT_STOP_TICKS = 33,
    BAUDOT_DATA_BITS = 5,
    BAUDOT_OUT_COUNT = 3,
    BAUDOT_OUT_MODE_FOLLOW = 6,   /* "OUTn mode" value: pin high = mark */
    BAUDOT_OUT_MODE_INVERTED = 7, /* pin high = space */
};

struct baudot_hal {
    void *ctx;
    void (*set_out_pin)(void *ctx, unsigned out, bool high); /* OUT0..OUT2 level */
    log_fn log;                 /* may be NULL */
};

struct baudot {
    struct baudot_hal hal;
    uint8_t out_mode[BAUDOT_OUT_COUNT]; /* settings OUT0..2 mode */
    uint8_t debug_level;

    uint8_t queue[BAUDOT_QUEUE_SLOTS];
    uint16_t head, tail, count;
    uint8_t state;                      /* 0 idle, 1..5 data bit n sent, 6 stop */
    uint8_t countdown;
    uint8_t shift;
};

/* Line to mark, queue and state cleared. The countdown is left as it is. */
void baudot_init(struct baudot *b, const struct baudot_hal *hal);

/* Queue the low 5 bits of `code`. Returns `code`, or -1 when the queue holds 32 codes. */
int baudot_enqueue(struct baudot *b, int16_t code);

/* One millisecond. */
void baudot_tick(struct baudot *b);

/* Drive all lines whose mode is 6 or 7 to mark (true) or space (false). */
void baudot_set_line(struct baudot *b, bool mark);

#endif
