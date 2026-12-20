/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "xmodem_rx.h"

#include "util/crc.h"

enum {
    BLOCK_OVERHEAD = 4,   /* number, complement, CRC high, CRC low */
};

static void emit(struct xm_rx_out *out, uint8_t byte, uint8_t count)
{
    for (uint8_t i = 0; i < count && out->len < XM_OUT_MAX; ++i)
        out->bytes[out->len++] = byte;
}

static void finish(struct xm_rx *rx, enum xm_rx_status status, struct xm_rx_out *out, bool cancel_sender)
{
    rx->status = status;
    rx->in_block = false;
    if (cancel_sender)
        emit(out, XM_CAN, 3);
}

static void reply(struct xm_rx *rx, uint8_t byte, uint32_t now_ms, struct xm_rx_out *out)
{
    emit(out, byte, 1);
    rx->last_ms = now_ms;
}

/* A damaged or incomplete attempt at the expected block. */
static void bad_attempt(struct xm_rx *rx, uint32_t now_ms, struct xm_rx_out *out)
{
    if (++rx->errors >= XM_MAX_ERRORS)
        finish(rx, XM_RX_ABORT_ERRORS, out, true);
    else
        reply(rx, XM_NAK, now_ms, out);
}

static void complete_block(struct xm_rx *rx, uint32_t now_ms, struct xm_rx_out *out)
{
    rx->in_block = false;
    const size_t size = rx->need - BLOCK_OVERHEAD;
    const uint8_t number = rx->buf[0];
    const uint8_t *data = &rx->buf[2];
    const uint16_t crc = (uint16_t)(rx->buf[2 + size] << 8 | rx->buf[3 + size]);

    if ((uint8_t)(number + rx->buf[1]) != 0xff || crc16_xmodem(data, size) != crc) {
        bad_attempt(rx, now_ms, out);
        return;
    }
    if (number == rx->expected) {
        if (!rx->sink.block(rx->sink.ctx, rx->offset, data, size)) {
            finish(rx, XM_RX_ABORT_SINK, out, true);
            return;
        }
        rx->offset += (uint32_t)size;
        rx->expected = (uint8_t)(rx->expected + 1);
        rx->errors = 0;
        rx->started = true;
        reply(rx, XM_ACK, now_ms, out);
        return;
    }
    if (rx->started && number == (uint8_t)(rx->expected - 1)) {   /* the sender missed our ACK */
        reply(rx, XM_ACK, now_ms, out);
        return;
    }
    finish(rx, XM_RX_ABORT_SEQUENCE, out, true);
}

static void begin_block(struct xm_rx *rx, size_t size, uint32_t now_ms)
{
    rx->in_block = true;
    rx->need = size + BLOCK_OVERHEAD;
    rx->have = 0;
    rx->last_ms = now_ms;
}

void xm_rx_start(struct xm_rx *rx, const struct xm_rx_sink *sink, uint32_t now_ms, struct xm_rx_out *out)
{
    *rx = (struct xm_rx){.sink = *sink, .status = XM_RX_RUNNING, .expected = 1, .starts = 1, .last_ms = now_ms};
    out->len = 0;
    emit(out, XM_CRC_REQUEST, 1);
}

void xm_rx_byte(struct xm_rx *rx, uint8_t byte, uint32_t now_ms, struct xm_rx_out *out)
{
    out->len = 0;
    if (rx->status != XM_RX_RUNNING)
        return;
    if (rx->in_block) {
        rx->buf[rx->have++] = byte;
        rx->last_ms = now_ms;
        if (rx->have == rx->need)
            complete_block(rx, now_ms, out);
        return;
    }
    if (byte == XM_CAN) {
        if (++rx->cans >= 2)
            finish(rx, XM_RX_CANCELLED_REMOTE, out, false);
        return;
    }
    rx->cans = 0;
    switch (byte) {
    case XM_SOH:
        begin_block(rx, XM_BLOCK_128, now_ms);
        break;
    case XM_STX:
        begin_block(rx, XM_BLOCK_1K, now_ms);
        break;
    case XM_EOT:
        emit(out, XM_ACK, 1);
        finish(rx, XM_RX_DONE, out, false);
        break;
    case XM_ESC:
        if (!rx->started)   /* the user leaves the loader; after the first block ESC is line noise */
            finish(rx, XM_RX_CANCELLED_LOCAL, out, false);
        break;
    default:                /* line noise between blocks */
        break;
    }
}

void xm_rx_tick(struct xm_rx *rx, uint32_t now_ms, struct xm_rx_out *out)
{
    out->len = 0;
    if (rx->status != XM_RX_RUNNING)
        return;
    const uint32_t elapsed = now_ms - rx->last_ms;   /* modulo 2^32: the counter may wrap */
    if (rx->in_block) {
        if (elapsed > XM_BYTE_TIMEOUT_MS) {
            rx->in_block = false;
            bad_attempt(rx, now_ms, out);
        }
        return;
    }
    if (!rx->started) {
        if (elapsed < XM_START_INTERVAL_MS)
            return;
        if (rx->starts >= XM_START_TRIES) {
            finish(rx, XM_RX_TIMEOUT, out, false);
            return;
        }
        ++rx->starts;
        reply(rx, XM_CRC_REQUEST, now_ms, out);
        return;
    }
    if (elapsed >= XM_IDLE_TIMEOUT_MS)
        finish(rx, XM_RX_TIMEOUT, out, true);
}

uint32_t xm_rx_received(const struct xm_rx *rx)
{
    return rx->offset;
}
