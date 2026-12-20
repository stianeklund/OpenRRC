/* SPDX-License-Identifier: GPL-3.0-or-later */
/* UART1-3 / COM port engine shared with the UART0 console.
 *
 * One `struct uart_port` per hardware UART: a receive ring, a transmit ring, the interrupt bodies and
 * the "Use USB Com Port as COMx" redirect (the rings then serve as the USB CDC endpoint buffers and the
 * UART is not touched). Registers are reached through `struct uart_hal`; nothing here touches hardware. */
#ifndef RRC_UART_COM_H
#define RRC_UART_COM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum {
    UART_RX_MAX = 256,           /* UART0/2/3 receive ring (UART1: 64) */
    UART_TX_MAX = 1024,          /* UART0 transmit ring */
    UART_COM_TX_MAX = 512,       /* UART2/3 transmit ring (UART1: 64) */
    UART_LINE_CODING_LEN = 7,
    UART_BAUD_BASE = 562526,     /* numerator of the divisor: PCLK / 16 at 9 MHz, within 0.005 % */
    UART_FCR_RESET_FIFOS = 0xc7, /* FIFO enable, reset both, RX trigger 14 bytes */
    UART_IER_STARTUP = 0x05,     /* RBR + RX line status; THRE is enabled on demand */
};

/* IER bits. */
enum {
    UART_IER_RDA = 0x01,
    UART_IER_THRE = 0x02,
    UART_IER_RLS = 0x04,
};

/* The hardware UART; the COM numbering is fixed by the settings table. */
enum uart_id {
    UART_ID_0 = 0,   /* COM1, also the debug console (boot: 38400 8N1), USB Comport 1 */
    UART_ID_1 = 1,   /* no settings, fixed 8N1; nothing opens it */
    UART_ID_2 = 2,   /* COM0, USB Comport 0 */
    UART_ID_3 = 3,   /* COM2, USB Comport 2 */
    UART_ID_COUNT = 4
};

/* Per-UART constants (interrupt wiring and ring sizes). */
struct uart_info {
    uint32_t base;           /* register block */
    uint8_t vic_irq;         /* VIC source number */
    uint8_t vic_priority;
    uint8_t pconp_bit;       /* PCONP power bit */
    uint8_t pclksel_reg;     /* 0 = PCLKSEL0, 1 = PCLKSEL1 */
    uint32_t pclksel_mask;   /* all ones: PCLK = CCLK / 8 */
    uint16_t rx_cap;
    uint16_t tx_cap;
    bool usb_capable;        /* can be redirected to a USB CDC port (panel units only) */
    bool idle_tracking;      /* keeps the "line went idle" latch (UART1 has none) */
    bool tx_always_blocks;   /* a full ring makes the writer wait (UART0: only with console_blocking) */
};

const struct uart_info *uart_info(enum uart_id id);

struct uart_hal {
    void *ctx;
    uint8_t (*read_lsr)(void *ctx);
    uint8_t (*read_rbr)(void *ctx);
    void (*write_thr)(void *ctx, uint8_t byte);
    void (*ier_clear)(void *ctx, uint8_t bits);   /* IER &= ~bits */
    void (*ier_set)(void *ctx, uint8_t bits);     /* IER |= bits */
    void (*usb_kick)(void *ctx);                  /* ask the USB layer to send the tx ring; may be NULL */
    void (*yield)(void *ctx);                     /* called while a blocking writer waits; may be NULL */
    log_fn log;     /* debug log; may be NULL */
    /* USB mode: block the USB interrupt (which pops the tx ring and pushes the rx ring) while the caller updates a ring.
     * Sections nest. May be NULL. */
    void (*usb_lock)(void *ctx);
    void (*usb_unlock)(void *ctx);
};

struct uart_port {
    enum uart_id id;
    struct uart_hal hal;

    /* Owner-maintained inputs (read live). */
    bool control_panel;        /* "Control panel" setting */
    bool usb_flag;             /* "Use USB Com Port as COMx" */
    uint8_t debug_level;
    bool console_blocking;     /* UART0 writers wait on a full ring */

    uint8_t *rx;               /* ring storage owned by the caller, uart_info(id)->rx_cap bytes */
    uint16_t rx_read, rx_write, rx_count;
    uint8_t *tx;               /* uart_info(id)->tx_cap bytes */
    uint16_t tx_read, tx_write, tx_count;

    bool idle_flag;            /* last receive interrupt was not "data available" */
    bool idle_latch;           /* idle_flag as of the last byte read, starts true */
    bool usb_hold;             /* suppresses the USB transmit kick during a burst */
    uint8_t char_timeout_ms;   /* reload value, USB mode (UART0/3) */
    uint8_t char_timer_ms;     /* counts down; reaching 0 sets idle_flag */
    uint16_t tx_overflow;      /* UART3 only */
    uint16_t rx_errors;        /* UART3 only: bytes dropped for a line error */
};

/* Computed register values for a hardware open (only valid when UART_OPEN_HW is returned). */
struct uart_open_plan {
    uint8_t lcr;     /* final line control, DLAB clear */
    uint8_t dll;
    uint8_t dlm;
    uint8_t fcr;     /* UART_FCR_RESET_FIFOS */
    uint8_t ier;     /* UART_IER_STARTUP, written after the interrupt is installed */
};

enum uart_open_result {
    UART_OPEN_BUSY,  /* UART0 only: transmit ring not empty; let the ISR drain it and retry */
    UART_OPEN_USB,   /* redirected to USB: hardware untouched */
    UART_OPEN_HW,    /* program `plan` */
};

/* Divisor = round(562526 / baud), rounding up when baud/2 < remainder.
 * baud 0 returns 0. The fractional divider is not used. */
uint32_t uart_baud_divisor(uint32_t baud);

/* LCR without DLAB: data bits 5..8 (anything else = 8), stop 2 sets bit 2, parity 1..4 =
 * odd, even, forced 1, forced 0 (anything else = none). */
uint8_t uart_lcr(uint8_t data_bits, uint8_t stop_bits, uint8_t parity);

/* P0.10 as TXD2 (true) or GPIO (false); returns the new PINSEL0 value. */
uint32_t uart_com_pinsel0_txd2(uint32_t pinsel0, bool uart_function);

/* `rx` and `tx` must hold uart_info(id)->rx_cap and ->tx_cap bytes and outlive the port (the caller sizes them per UART, so an unused
 * UART1 or the 512-byte COM rings do not pay for the 1 KiB UART0 ring). */
void uart_port_init(struct uart_port *p, enum uart_id id, const struct uart_hal *hal, uint8_t *rx, uint8_t *tx);

/* Open sequence of a UART. UART1 ignores data/stop/parity (fixed 8N1). */
enum uart_open_result uart_port_open(struct uart_port *p, uint32_t baud, uint8_t data_bits,
                                     uint8_t stop_bits, uint8_t parity, struct uart_open_plan *plan);

/* Interrupt body; `iir` is the raw IIR value read by the vector. */
void uart_port_isr(struct uart_port *p, uint8_t iir);

bool uart_port_usb_mode(const struct uart_port *p);

/* One byte to the transmit side. Returns false when the byte was dropped. In hardware mode a full ring
 * makes blocking ports call hal.yield (and give up if there is none); between yields the writer sends a byte itself when
 * the transmitter is idle, so the wait does not depend on the THRE interrupt alone. */
bool uart_port_put(struct uart_port *p, uint8_t byte);

/* Bytes the transmit ring can take now without waiting or dropping. */
size_t uart_port_tx_free(const struct uart_port *p);

/* Burst write: hold the USB kick, write, one kick at the end. len == 0 writes
 * nothing; otherwise ((len - 1) & 0xff) + 1 bytes are written (a 256-byte block writes 1 byte). */
void uart_port_put_block(struct uart_port *p, const uint8_t *data, size_t len);

/* Hold the USB kick (true) or release it and kick (false). USB mode only. */
void uart_port_set_hold(struct uart_port *p, bool hold);

/* Next received byte or -1. */
int uart_port_getc(struct uart_port *p);

/* "the last byte read ended a burst". */
bool uart_port_idle_latch(const struct uart_port *p);

/* Drain the receive ring, then (quirk kept) zero the transmit indices. */
void uart_port_flush(struct uart_port *p);

/* USB endpoint side. */
bool uart_port_usb_tx_pending(const struct uart_port *p);
bool uart_port_usb_tx_pop(struct uart_port *p, uint8_t *out);
void uart_port_usb_rx_push(struct uart_port *p, const uint8_t *data, size_t len);

/* CDC set-line-coding handler: logs and flushes (USB mode only). UART0/3 also derive the
 * character timeout, 50000 / baud truncated to a byte, at least 2. */
void uart_port_set_line_coding(struct uart_port *p, const uint8_t block[UART_LINE_CODING_LEN]);

/* 1 ms tick (from TIMER2): when the character timer runs out the line counts as idle. */
void uart_port_char_timeout_tick(struct uart_port *p);

void uart_port_clear_counters(struct uart_port *p);

/* ---- COM port settings ---- */

struct com_serial_params {
    uint16_t baud;
    uint8_t data_bits;
    uint8_t stop_bits;
    uint8_t parity;
};

struct com_settings {
    struct com_serial_params com0;   /* UART2 */
    uint8_t com0_char_timeout_ms;    /* COM0 character timeout in program mode 3 */
    bool com0_usb;
    uint8_t com1_mode;               /* UART0 */
    struct com_serial_params com1;
    bool com1_rts_cts;
    uint8_t com1_terminator;
    bool com1_usb;
    uint8_t com2_mode;               /* UART3 */
    struct com_serial_params com2;
    uint8_t com2_terminator;
    bool com2_usb;
};

enum {
    COM_CFG_BASE = 0x7fd00000,
    COM_CFG_COM0_BAUD = 0xc3d, COM_CFG_COM0_DATA = 0xc3f, COM_CFG_COM0_STOP = 0xc40,
    COM_CFG_COM0_PARITY = 0xc41, COM_CFG_COM0_TIMEOUT = 0xd9f, COM_CFG_COM0_USB = 0xda0,
    COM_CFG_COM1_MODE = 0xd1e, COM_CFG_COM1_BAUD = 0xd1f, COM_CFG_COM1_DATA = 0xd21,
    COM_CFG_COM1_STOP = 0xd22, COM_CFG_COM1_PARITY = 0xd23, COM_CFG_COM1_RTSCTS = 0xd80,
    COM_CFG_COM1_TERM = 0xd81, COM_CFG_COM1_USB = 0xda1,
    COM_CFG_COM2_MODE = 0xd73, COM_CFG_COM2_BAUD = 0xd74, COM_CFG_COM2_DATA = 0xd76,
    COM_CFG_COM2_STOP = 0xd77, COM_CFG_COM2_PARITY = 0xd78, COM_CFG_COM2_TERM = 0xd7f,
    COM_CFG_COM2_USB = 0xd9e,
    COM_CFG_MIN_LEN = 0xda2,
};

/* Decode from an image of the settings area; the COM_CFG_* offsets count from its first byte. False if `len` is too short. */
bool com_settings_load(const uint8_t *cfg, size_t len, struct com_settings *out);

#endif
