/* SPDX-License-Identifier: GPL-3.0-or-later */
/* External I/O inputs IN0..IN2 (EINT0, EINT1, EINT3) and the unused EINT2 DTMF strobe.
 *
 * Edge interrupts are turned into level changes that are queued per input and reported to the peer
 * as the type-1 control message "IN1 IN2 IN0" (see radioctrl.h, send_ext_inputs). */
#ifndef RRC_EXT_IO_H
#define RRC_EXT_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum {
    EXT_IO_RING_SLOTS = 25,      /* index wraps at 0x19: 24 entries usable */
    EXT_IO_DTMF_SLOTS = 32,
    EXT_IO_FIO2PIN1_IN0 = 0x04,  /* P2.10 */
    EXT_IO_FIO2PIN1_IN1 = 0x08,  /* P2.11 */
    EXT_IO_FIO2PIN1_IN2 = 0x20,  /* P2.13 */
    EXT_IO_DEBUG_ISR = 3,        /* "extio: EINTn high/low" at debug level >= 3 */
};

enum ext_io_line { EXT_IO_IN0 = 0, EXT_IO_IN1 = 1, EXT_IO_IN2 = 2, EXT_IO_LINE_COUNT = 3 };

/* Hardware access. Every pointer except `log` must be set. EINT numbers are the hardware ones:
 * IN0 = 0, IN1 = 1, DTMF strobe = 2, IN2 = 3. */
struct ext_io_hal {
    void *ctx;
    uint8_t (*read_port2_byte1)(void *ctx);                    /* FIO2PIN1 */
    uint8_t (*read_port2_byte0)(void *ctx);                    /* FIO2PIN0 (DTMF nibble) */
    bool (*polarity_rising)(void *ctx, unsigned eint);         /* EXTPOLAR bit */
    void (*set_polarity)(void *ctx, unsigned eint, bool rising);
    void (*clear_int)(void *ctx, unsigned eint);               /* EXTINT = bit */
    void (*configure_edge)(void *ctx, unsigned eint, bool rising_first); /* EXTMODE |= bit; EXTPOLAR |= bit if rising_first; EXTINT = bit */
    bool (*install)(void *ctx, unsigned eint);                 /* install the EINT handler in the VIC, priority 15 */
    void (*irq_enable)(void *ctx, unsigned eint, bool enable); /* VIC enable / clear (DTMF pop) */
    /* Send the 3 bytes to the peer as a type-1 control message (header 0xff). */
    void (*send_inputs)(void *ctx, const uint8_t data[3]);
    log_fn log;                  /* may be NULL */
};

struct ext_io_ring {
    uint8_t slots[EXT_IO_RING_SLOTS];
    uint8_t write;   /* index of the last written slot */
    uint8_t read;    /* index of the last consumed slot */
};

struct ext_io {
    struct ext_io_hal hal;
    uint8_t debug_level;
    uint8_t level[EXT_IO_LINE_COUNT];        /* last edge direction */
    struct ext_io_ring ring[EXT_IO_LINE_COUNT];
    uint8_t report[EXT_IO_LINE_COUNT];       /* IN1, IN2, IN0 as sent (index = enum ext_io_line) */

    uint8_t dtmf[EXT_IO_DTMF_SLOTS];
    uint8_t dtmf_write, dtmf_read, dtmf_count;
};

void ext_io_init(struct ext_io *e, const struct ext_io_hal *hal);

/* Arms the edge interrupt of one input. `program_mode` is the "Program mode" setting; mode 0
 * installs nothing and returns false. */
bool ext_io_enable_line(struct ext_io *e, enum ext_io_line line, uint8_t program_mode);

/* Body of the EINT0 / EINT1 / EINT3 interrupt handlers. */
void ext_io_isr(struct ext_io *e, enum ext_io_line line);

/* Level of an input pin now (status page "Input n"): the masked FIO2PIN1 bit, high = true. */
bool ext_io_input_high(const struct ext_io *e, enum ext_io_line line);

/* Queue the raw pin states; note the values queued are the masked pin
 * bits (4, 8, 0x20), not 0/1. */
void ext_io_queue_manually(struct ext_io *e);

/* Empty all three queues. */
void ext_io_reset_queues(struct ext_io *e);

/* `keyer_enabled` is the keyer enable byte; `in0_mode` is the "IN0 mode" setting. Sends the 3-byte
 * report if any queue yielded a value. */
bool ext_io_send_inputs(struct ext_io *e, bool keyer_enabled, uint8_t program_mode, uint8_t in0_mode);

/* EINT2 / DTMF strobe (OpenRRC does not install it: the enable routine has no caller). */
bool ext_io_dtmf_enable(struct ext_io *e);
void ext_io_dtmf_isr(struct ext_io *e);
uint8_t ext_io_dtmf_pop(struct ext_io *e);   /* 0 when empty */
void ext_io_dtmf_drain(struct ext_io *e);

#endif
