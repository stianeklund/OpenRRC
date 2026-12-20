/* SPDX-License-Identifier: GPL-3.0-or-later */
/* XMODEM-CRC / XMODEM-1K receiver of the replacement bootloader.
 *
 * A state machine without I/O: the caller feeds received bytes and time steps (milliseconds of a free-running counter that may wrap)
 * and transmits whatever the call puts into `out`. Accepted data blocks go to the sink in order, each exactly once. */
#ifndef RRC_BOOTLOADER_XMODEM_RX_H
#define RRC_BOOTLOADER_XMODEM_RX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    XM_SOH = 0x01,
    XM_STX = 0x02,
    XM_EOT = 0x04,
    XM_ACK = 0x06,
    XM_NAK = 0x15,
    XM_CAN = 0x18,
    XM_ESC = 0x1b,
    XM_CRC_REQUEST = 'C',

    XM_BLOCK_128 = 128,
    XM_BLOCK_1K = 1024,
    XM_START_INTERVAL_MS = 3000,   /* 'C' repeat interval before the first block */
    XM_START_TRIES = 10,
    XM_BYTE_TIMEOUT_MS = 1000,     /* gap allowed between two bytes of one block */
    XM_IDLE_TIMEOUT_MS = 10000,    /* silence allowed after an ACK or NAK */
    XM_MAX_ERRORS = 10,            /* consecutive bad attempts at one block */
    XM_OUT_MAX = 3,
};

enum xm_rx_status {
    XM_RX_RUNNING = 0,
    XM_RX_DONE,              /* EOT acknowledged */
    XM_RX_CANCELLED_LOCAL,   /* ESC before the first block */
    XM_RX_CANCELLED_REMOTE,  /* CAN CAN from the sender */
    XM_RX_TIMEOUT,           /* no sender, or silence during the transfer */
    XM_RX_ABORT_SEQUENCE,    /* block number neither expected nor a repeat */
    XM_RX_ABORT_ERRORS,      /* XM_MAX_ERRORS bad attempts at one block */
    XM_RX_ABORT_SINK,        /* the sink refused a block */
};

/* Called once per new block, in order. `offset` is the byte offset of `data` in the transfer. Return false to abort. */
struct xm_rx_sink {
    void *ctx;
    bool (*block)(void *ctx, uint32_t offset, const uint8_t *data, size_t len);
};

/* Bytes the caller must transmit after a call (0 to XM_OUT_MAX). */
struct xm_rx_out {
    uint8_t len;
    uint8_t bytes[XM_OUT_MAX];
};

struct xm_rx {
    struct xm_rx_sink sink;
    enum xm_rx_status status;
    bool in_block;
    bool started;            /* at least one block accepted */
    uint8_t expected;        /* next block number */
    uint8_t errors;          /* consecutive bad attempts at the expected block */
    uint8_t starts;          /* 'C' sent so far */
    uint8_t cans;            /* consecutive CAN while waiting for a header */
    uint32_t offset;         /* bytes delivered so far */
    uint32_t last_ms;        /* last byte inside a block, or last ACK/NAK/'C' sent */
    size_t need;             /* bytes of the current block after the header byte: number, complement, data, CRC */
    size_t have;
    uint8_t buf[2 + XM_BLOCK_1K + 2];
};

/* Start: puts the first 'C' into `out`. */
void xm_rx_start(struct xm_rx *rx, const struct xm_rx_sink *sink, uint32_t now_ms, struct xm_rx_out *out);
void xm_rx_byte(struct xm_rx *rx, uint8_t byte, uint32_t now_ms, struct xm_rx_out *out);
/* Call at least every few milliseconds while no byte arrives. */
void xm_rx_tick(struct xm_rx *rx, uint32_t now_ms, struct xm_rx_out *out);

/* Bytes delivered to the sink so far (the transfer size once XM_RX_DONE; the sender's padding included). */
uint32_t xm_rx_received(const struct xm_rx *rx);

#endif
