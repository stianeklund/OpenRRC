/* SPDX-License-Identifier: GPL-3.0-or-later */
/* USB COM3 / FSK FIFOs. */
#include "serial/com3_fifo.h"

static void lock(struct com3_fifo *f)
{
    if (f->hal.lock != NULL) {
        f->hal.lock(f->hal.ctx);
    }
}

static void unlock(struct com3_fifo *f)
{
    if (f->hal.unlock != NULL) {
        f->hal.unlock(f->hal.ctx);
    }
}

static void kick(struct com3_fifo *f)
{
    if (f->hal.kick_host_tx != NULL) {
        f->hal.kick_host_tx(f->hal.ctx);
    }
}

static void count_drop(uint32_t *counter)
{
    if (*counter != UINT32_MAX) {
        ++*counter;
    }
}

/* Append one byte; false (nothing stored) when the ring is full. */
static bool ring_put(struct com3_ring *r, uint8_t byte)
{
    if (r->count >= COM3_FIFO_SIZE) {
        return false;
    }
    r->data[r->write] = byte;
    r->write = (uint16_t)((r->write + 1u) % COM3_FIFO_SIZE);
    ++r->count;
    return true;
}

static bool ring_get(struct com3_ring *r, uint8_t *out)
{
    if (r->count == 0) {
        return false;
    }
    *out = r->data[r->read];
    r->read = (uint16_t)((r->read + 1u) % COM3_FIFO_SIZE);
    --r->count;
    return true;
}

static void ring_clear(struct com3_ring *r)
{
    r->read = 0;
    r->write = 0;
    r->count = 0;
}

void com3_fifo_init(struct com3_fifo *f, const struct com3_fifo_hal *hal, bool control_panel)
{
    ring_clear(&f->from_host);
    ring_clear(&f->to_host);
    f->hold = false;
    f->control_panel = control_panel;
    f->flow_control = false;
    f->dropped_from_host = 0;
    f->dropped_to_host = 0;
    f->hal = *hal;
}

void com3_fifo_push_from_host(struct com3_fifo *f, const uint8_t *data, size_t len)
{
    if (!f->control_panel || len == 0) {
        return;
    }
    lock(f);
    for (size_t i = 0; i < len; ++i) {
        if (!ring_put(&f->from_host, data[i])) {
            count_drop(&f->dropped_from_host);
        }
    }
    unlock(f);
}

size_t com3_fifo_from_host_room(struct com3_fifo *f)
{
    size_t room = COM3_FIFO_SIZE;
    lock(f);
    if (f->control_panel && f->flow_control) {
        room = (size_t)(COM3_FIFO_SIZE - f->from_host.count);
    }
    unlock(f);
    return room;
}

void com3_fifo_set_flow_control(struct com3_fifo *f, bool on)
{
    lock(f);
    f->flow_control = on;
    unlock(f);
}

int com3_fifo_pop_from_host(struct com3_fifo *f)
{
    uint8_t byte = 0;
    bool got;
    lock(f);
    got = ring_get(&f->from_host, &byte);
    unlock(f);
    return got ? (int)byte : -1;
}

void com3_fifo_push_to_host(struct com3_fifo *f, const uint8_t *data, size_t len)
{
    lock(f);
    f->hold = true;
    if (f->control_panel) {
        for (size_t i = 0; i < len; ++i) {
            if (!ring_put(&f->to_host, data[i])) {
                count_drop(&f->dropped_to_host);
            }
        }
        kick(f);
    }
    f->hold = false;
    unlock(f);
}

bool com3_fifo_to_host_pending(struct com3_fifo *f)
{
    bool pending;
    lock(f);
    pending = f->control_panel && f->to_host.count != 0;
    unlock(f);
    return pending;
}

bool com3_fifo_pop_to_host(struct com3_fifo *f, uint8_t *out)
{
    bool got = false;
    lock(f);
    if (f->control_panel) {
        got = ring_get(&f->to_host, out);
    }
    unlock(f);
    return got;
}

void com3_fifo_set_hold(struct com3_fifo *f, bool hold)
{
    if (!f->control_panel) {
        return;
    }
    lock(f);
    f->hold = hold;
    if (!hold) {
        kick(f);
    }
    unlock(f);
}

void com3_fifo_flush(struct com3_fifo *f)
{
    lock(f);
    ring_clear(&f->from_host);
    ring_clear(&f->to_host);
    unlock(f);
}

bool com3_fifo_set_line_coding(struct com3_fifo *f, const uint8_t block[COM3_LINE_CODING_LEN],
                               struct com3_line_coding *out)
{
    if (!f->control_panel) {
        return false;
    }
    out->baud = (uint32_t)block[0] | (uint32_t)block[1] << 8 | (uint32_t)block[2] << 16 |
                (uint32_t)block[3] << 24;
    out->stop_bits = block[4];
    out->parity = block[5];
    out->data_bits = block[6];
    com3_fifo_flush(f);
    return true;
}
