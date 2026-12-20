/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "baudot.h"
#include "util/fmt.h"


void baudot_set_line(struct baudot *b, bool mark)
{
    for (unsigned out = 0; out < BAUDOT_OUT_COUNT; ++out) {
        if (b->out_mode[out] == BAUDOT_OUT_MODE_FOLLOW)
            b->hal.set_out_pin(b->hal.ctx, out, mark);
        else if (b->out_mode[out] == BAUDOT_OUT_MODE_INVERTED)
            b->hal.set_out_pin(b->hal.ctx, out, !mark);
    }
}

void baudot_init(struct baudot *b, const struct baudot_hal *hal)
{
    b->hal = *hal;
    baudot_set_line(b, true);
    b->state = 0;
    b->head = 0;
    b->tail = 0;
    b->count = 0;
}

int baudot_enqueue(struct baudot *b, int16_t code)
{
    if (b->count >= BAUDOT_QUEUE_SLOTS)
        return -1;
    b->queue[b->tail] = (uint8_t)(code & BAUDOT_CODE_MASK);
    b->tail = (uint16_t)((b->tail + 1u) % BAUDOT_QUEUE_SLOTS);
    ++b->count;
    return code;
}

void baudot_tick(struct baudot *b)
{
    if (b->countdown != 0) {
        --b->countdown;
        if (b->countdown != 0)
            return;
    }

    if (b->state == 0) {
        if (b->count == 0)
            return;
        baudot_set_line(b, false); /* start bit */
        uint8_t code = b->queue[b->head];
        b->head = (uint16_t)((b->head + 1u) % BAUDOT_QUEUE_SLOTS);
        b->countdown = BAUDOT_BIT_TICKS;
        b->state = 1;
        b->shift = code;
        --b->count;
        if (b->debug_level != 0 && b->hal.log != NULL) {
            char line[24];
            fmt_snprintf(line, sizeof line, "baudot: sent %02x\n", (unsigned)code);
            b->hal.log(b->hal.ctx, LOG_TAG(LOG_KEYER, LOG_DEBUG), line);
        }
    } else if (b->state <= BAUDOT_DATA_BITS) {
        baudot_set_line(b, (b->shift & 1u) != 0);
        b->countdown = BAUDOT_BIT_TICKS;
        b->shift = (uint8_t)(b->shift >> 1);
        ++b->state;
    } else if (b->state == BAUDOT_DATA_BITS + 1) {
        baudot_set_line(b, true); /* stop */
        b->countdown = BAUDOT_STOP_TICKS;
        b->state = 0;
    }
}
