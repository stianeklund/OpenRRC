/* SPDX-License-Identifier: GPL-3.0-or-later */
/* USB COM3 / FSK 64-byte FIFOs. */
#ifndef RRC_COM3_FIFO_H
#define RRC_COM3_FIFO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { COM3_FIFO_SIZE = 64, COM3_LINE_CODING_LEN = 7 };

struct com3_ring {
    uint8_t data[COM3_FIFO_SIZE];
    uint16_t read;
    uint16_t write;
    uint16_t count;
};

/* All callbacks may be NULL. `lock`/`unlock` must be recursive; `kick_host_tx` asks the USB layer to
 * send what is waiting in the to-host ring (it is called with the lock held). */
struct com3_fifo_hal {
    void *ctx;
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    void (*kick_host_tx)(void *ctx);
};

struct com3_fifo {
    struct com3_ring from_host;    /* PC -> FSK */
    struct com3_ring to_host;      /* FSK -> PC */
    bool hold;                     /* suppresses the transmit kick */
    bool control_panel;            /* every operation except pop_from_host is a no-op when false */
    bool flow_control;             /* the USB port waits for room instead of dropping (com3_fifo_from_host_room) */
    uint32_t dropped_from_host;    /* bytes lost to a full ring (saturating) */
    uint32_t dropped_to_host;
    struct com3_fifo_hal hal;
};

struct com3_line_coding {
    uint32_t baud;
    uint8_t stop_bits;
    uint8_t parity;
    uint8_t data_bits;
};

void com3_fifo_init(struct com3_fifo *f, const struct com3_fifo_hal *hal, bool control_panel);

/* USB OUT data from the PC. Excess bytes are dropped. */
void com3_fifo_push_from_host(struct com3_fifo *f, const uint8_t *data, size_t len);

/* Bytes the USB port may hand to push_from_host now. With flow control on, the free space of the ring: the port keeps
 * the rest of a packet and the PC waits. Off, or on a unit that is not a control panel, a whole ring: the port takes
 * every packet at once and the excess is dropped, as v2.95 does. */
size_t com3_fifo_from_host_room(struct com3_fifo *f);

/* Flow control on while COM3 runs a function that reads the port (WinKeyer, packet mode). Off for the others: they never
 * read it, and a PC writing to a port that never drains would wait for ever. */
void com3_fifo_set_flow_control(struct com3_fifo *f, bool on);

/* Next byte for the FSK transmitter (0..255), or -1 if none. */
int com3_fifo_pop_from_host(struct com3_fifo *f);

/* Data from the radio link towards the PC; kicks the USB transmit once after the batch. */
void com3_fifo_push_to_host(struct com3_fifo *f, const uint8_t *data, size_t len);

bool com3_fifo_to_host_pending(struct com3_fifo *f);
bool com3_fifo_pop_to_host(struct com3_fifo *f, uint8_t *out);

/* hold = true delays kicks; hold = false clears it and kicks. */
void com3_fifo_set_hold(struct com3_fifo *f, bool hold);

void com3_fifo_flush(struct com3_fifo *f);

/* Set-line-coding handler: decode the 7-byte block, flush both rings. Returns false (and does
 * nothing) on a unit that is not a control panel. */
bool com3_fifo_set_line_coding(struct com3_fifo *f, const uint8_t block[COM3_LINE_CODING_LEN],
                               struct com3_line_coding *out);

#endif
