/* SPDX-License-Identifier: GPL-3.0-or-later */
/* External I/O inputs. */
#include "io/ext_io.h"
#include "util/fmt.h"

#include <string.h>

enum { EINT_DTMF = 2, ISR_SETTLE_READS = 8 };

static const unsigned line_eint[EXT_IO_LINE_COUNT] = { 0, 1, 3 };
static const uint8_t line_pin_mask[EXT_IO_LINE_COUNT] = { EXT_IO_FIO2PIN1_IN0, EXT_IO_FIO2PIN1_IN1,
                                                          EXT_IO_FIO2PIN1_IN2 };
static const char dtmf_chars[16] = { 'D', '1', '2', '3', '4', '5', '6', '7',
                                     '8', '9', '0', '*', '#', 'A', 'B', 'C' };

void ext_io_init(struct ext_io *e, const struct ext_io_hal *hal)
{
    memset(e, 0, sizeof *e);
    e->hal = *hal;
    for (int i = 0; i < EXT_IO_LINE_COUNT; ++i) {
        e->level[i] = 1;      /* initial input level before the first sample */
        e->report[i] = 0xff;
    }
}

static void log_line(const struct ext_io *e, const char *line)
{
    if (e->hal.log != NULL) {
        e->hal.log(e->hal.ctx, LOG_TAG(LOG_IO, LOG_DEBUG), line);
    }
}

static void ring_push(struct ext_io_ring *r, uint8_t value)
{
    uint8_t next = (uint8_t)(r->write + 1u);
    if (next >= EXT_IO_RING_SLOTS) {
        next = 0;
    }
    if (r->read == next) {
        return;   /* full: the new value is dropped */
    }
    r->slots[next] = value;
    r->write = next;
}

static bool ring_pop(struct ext_io_ring *r, uint8_t *out)
{
    if (r->write == r->read) {
        return false;
    }
    uint8_t next = (uint8_t)(r->read + 1u);
    if (next >= EXT_IO_RING_SLOTS) {
        next = 0;
    }
    r->read = next;
    *out = r->slots[next];
    return true;
}

static void ring_clear(struct ext_io_ring *r)
{
    r->write = 0;
    r->read = 0;
}

bool ext_io_enable_line(struct ext_io *e, enum ext_io_line line, uint8_t program_mode)
{
    if (program_mode == 0) {
        return false;
    }
    bool pin_high = (e->hal.read_port2_byte1(e->hal.ctx) & line_pin_mask[line]) != 0;
    e->hal.configure_edge(e->hal.ctx, line_eint[line], !pin_high);
    return e->hal.install(e->hal.ctx, line_eint[line]);
}

/* Deviation from v2.95, where contact bounce can leave a paddle "closed": the level always follows the pin, also after two quick
 * edges inside one interrupt. The pin is read again after the interrupt was cleared,
 * so that an edge in between is not lost. The level starts as "open" and needs an edge: a mono plug that holds a contact closed at power-up
 * does not transmit. */
void ext_io_isr(struct ext_io *e, enum ext_io_line line)
{
    const unsigned eint = line_eint[line];
    bool high = ext_io_input_high(e, line);
    for (int i = 0; i < ISR_SETTLE_READS; ++i) {
        e->hal.set_polarity(e->hal.ctx, eint, !high);
        e->hal.clear_int(e->hal.ctx, eint);
        const bool now = ext_io_input_high(e, line);
        if (now == high)
            break;
        high = now;
    }
    if (e->debug_level >= EXT_IO_DEBUG_ISR) {
        char text[24];
        (void)fmt_snprintf(text, sizeof text, "extio: EINT%u %s\n", eint, high ? "high" : "low");
        log_line(e, text);
    }
    e->level[line] = high ? 1u : 0u;
    ring_push(&e->ring[line], e->level[line]);
}

void ext_io_queue_manually(struct ext_io *e)
{
    uint8_t pins = e->hal.read_port2_byte1(e->hal.ctx);
    if (e->debug_level != 0) {
        char text[64];
        (void)fmt_snprintf(text, sizeof text, "extio: inputs read, IN1=%d IN2=%d IN0=%d\n",
                       pins & EXT_IO_FIO2PIN1_IN1, pins & EXT_IO_FIO2PIN1_IN2,
                       pins & EXT_IO_FIO2PIN1_IN0);
        log_line(e, text);
    }
    for (int i = 0; i < EXT_IO_LINE_COUNT; ++i) {
        ring_push(&e->ring[i], (uint8_t)(e->hal.read_port2_byte1(e->hal.ctx) & line_pin_mask[i]));
    }
}

bool ext_io_input_high(const struct ext_io *e, enum ext_io_line line)
{
    return (unsigned)line < EXT_IO_LINE_COUNT && (e->hal.read_port2_byte1(e->hal.ctx) & line_pin_mask[line]) != 0;
}

void ext_io_reset_queues(struct ext_io *e)
{
    for (int i = 0; i < EXT_IO_LINE_COUNT; ++i) {
        ring_clear(&e->ring[i]);
    }
}

bool ext_io_send_inputs(struct ext_io *e, bool keyer_enabled, uint8_t program_mode, uint8_t in0_mode)
{
    bool any = false;

    if (keyer_enabled || program_mode == 0) {
        ring_clear(&e->ring[EXT_IO_IN1]);
    } else if (ring_pop(&e->ring[EXT_IO_IN1], &e->report[EXT_IO_IN1])) {
        any = true;
    }
    if (keyer_enabled) {
        ring_clear(&e->ring[EXT_IO_IN2]);
    } else if (ring_pop(&e->ring[EXT_IO_IN2], &e->report[EXT_IO_IN2])) {
        any = true;
    }
    if (in0_mode != 0) {
        ring_clear(&e->ring[EXT_IO_IN0]);
    } else if (ring_pop(&e->ring[EXT_IO_IN0], &e->report[EXT_IO_IN0])) {
        any = true;
    }
    if (!any) {
        return false;
    }
    if (e->debug_level != 0) {
        char text[64];
        (void)fmt_snprintf(text, sizeof text, "extio: inputs sent, IN1=%d IN2=%d IN0=%d\n",
                       e->report[EXT_IO_IN1], e->report[EXT_IO_IN2], e->report[EXT_IO_IN0]);
        log_line(e, text);
    }
    /* Wire order is IN1, IN2, IN0. */
    uint8_t message[3] = { e->report[EXT_IO_IN1], e->report[EXT_IO_IN2], e->report[EXT_IO_IN0] };
    e->hal.send_inputs(e->hal.ctx, message);
    return true;
}

bool ext_io_dtmf_enable(struct ext_io *e)
{
    e->hal.configure_edge(e->hal.ctx, EINT_DTMF, true);
    return e->hal.install(e->hal.ctx, EINT_DTMF);
}

void ext_io_dtmf_isr(struct ext_io *e)
{
    if (e->dtmf_count < EXT_IO_DTMF_SLOTS) {
        uint8_t nibble = e->hal.read_port2_byte0(e->hal.ctx) & 0x0fu;
        e->dtmf[e->dtmf_write] = (uint8_t)dtmf_chars[nibble];
        e->dtmf_write = (uint8_t)((e->dtmf_write + 1u) % EXT_IO_DTMF_SLOTS);
        ++e->dtmf_count;
    }
    e->hal.clear_int(e->hal.ctx, EINT_DTMF);
}

uint8_t ext_io_dtmf_pop(struct ext_io *e)
{
    if (e->dtmf_count == 0) {
        return 0;
    }
    e->hal.irq_enable(e->hal.ctx, EINT_DTMF, false);
    uint8_t value = e->dtmf[e->dtmf_read];
    e->dtmf_read = (uint8_t)((e->dtmf_read + 1u) % EXT_IO_DTMF_SLOTS);
    --e->dtmf_count;
    e->hal.irq_enable(e->hal.ctx, EINT_DTMF, true);
    return value;
}

void ext_io_dtmf_drain(struct ext_io *e)
{
    while (ext_io_dtmf_pop(e) != 0) {
    }
}
