/* SPDX-License-Identifier: GPL-3.0-or-later */
/* UART COM port engine. */
#include "serial/uart_com.h"
#include "util/fmt.h"

#include <string.h>

enum {
    LSR_RDR = 0x01,
    LSR_THRE = 0x20,
    LSR_ERRORS = 0x9e,       /* OE | PE | FE | BI | RXFE */
    IIR_ID_THRE = 1,
    IIR_ID_RDA = 2,
    IIR_ID_RLS = 3,
    IIR_ID_CTI = 6,
    RDA_BUDGET = 13,         /* bytes read per "data available" interrupt (trigger level is 14) */
    IDLE_BUDGET = 255,       /* per timeout / line-status interrupt */
    UART1_RING = 64,
    CHAR_TIMEOUT_NUMERATOR = 50000,
    CHAR_TIMEOUT_MIN = 2,
};

static const struct uart_info infos[UART_ID_COUNT] = {
    [UART_ID_0] = { 0xe000c000u, 6, 10, 3, 0, 0x000000c0u, UART_RX_MAX, UART_TX_MAX, true, true, false },
    [UART_ID_1] = { 0xe0010000u, 7, 11, 4, 0, 0x00000300u, UART1_RING, UART1_RING, false, false, false },
    [UART_ID_2] = { 0xe0078000u, 28, 4, 24, 1, 0x00030000u, UART_RX_MAX, UART_COM_TX_MAX, true, true, true },
    [UART_ID_3] = { 0xe007c000u, 29, 4, 25, 1, 0x000c0000u, UART_RX_MAX, UART_COM_TX_MAX, true, true, true },
};

const struct uart_info *uart_info(enum uart_id id)
{
    return (unsigned)id < UART_ID_COUNT ? &infos[id] : NULL;
}

uint32_t uart_baud_divisor(uint32_t baud)
{
    if (baud == 0) {
        return 0;
    }
    uint32_t quotient = (uint32_t)UART_BAUD_BASE / baud;
    uint32_t remainder = (uint32_t)UART_BAUD_BASE % baud;
    if ((baud >> 1) < remainder) {
        ++quotient;
    }
    return quotient;
}

uint8_t uart_lcr(uint8_t data_bits, uint8_t stop_bits, uint8_t parity)
{
    uint32_t lcr = (uint32_t)data_bits - 5u;   /* unsigned: below 5 wraps and clamps to 8 bits */
    if (lcr >= 3u) {
        lcr = 3u;
    }
    if (stop_bits == 2) {
        lcr |= 4u;
    }
    if ((uint8_t)(parity - 1u) <= 3u) {
        lcr |= ((uint32_t)(parity - 1u) << 4) | 8u;
    }
    return (uint8_t)lcr;
}

uint32_t uart_com_pinsel0_txd2(uint32_t pinsel0, bool uart_function)
{
    return uart_function ? (pinsel0 | 0x100000u) : (pinsel0 & 0xffcfffffu);
}

void uart_port_init(struct uart_port *p, enum uart_id id, const struct uart_hal *hal, uint8_t *rx, uint8_t *tx)
{
    memset(p, 0, sizeof *p);
    p->id = id;
    p->hal = *hal;
    p->rx = rx;
    p->tx = tx;
    p->idle_latch = true;
    p->console_blocking = (id == UART_ID_0);   /* UART0 starts console-blocking */
}

static const struct uart_info *info_of(const struct uart_port *p)
{
    return &infos[p->id];
}

static void log_line(const struct uart_port *p, const char *line)
{
    if (p->hal.log != NULL) {
        p->hal.log(p->hal.ctx, LOG_TAG(LOG_COM, LOG_DEBUG), line);
    }
}

bool uart_port_usb_mode(const struct uart_port *p)
{
    return info_of(p)->usb_capable && p->control_panel && p->usb_flag;
}

static void ier_clear(struct uart_port *p, uint8_t bits)
{
    p->hal.ier_clear(p->hal.ctx, bits);
}

static void ier_set(struct uart_port *p, uint8_t bits)
{
    p->hal.ier_set(p->hal.ctx, bits);
}

static void kick(struct uart_port *p)
{
    if (p->hal.usb_kick != NULL) {
        p->hal.usb_kick(p->hal.ctx);
    }
}

/* USB mode: the USB interrupt pops the tx ring (CDC pump) and pushes the rx ring (OUT endpoint), so the other side changes the
 * ring with that source blocked. Otherwise an interrupt between the load and the store of the count would lose one update
 * and leave the count wrong until reboot. */
static void usb_lock(struct uart_port *p)
{
    if (p->hal.usb_lock != NULL) {
        p->hal.usb_lock(p->hal.ctx);
    }
}

static void usb_unlock(struct uart_port *p)
{
    if (p->hal.usb_unlock != NULL) {
        p->hal.usb_unlock(p->hal.ctx);
    }
}

/* ---- open ---- */

enum uart_open_result uart_port_open(struct uart_port *p, uint32_t baud, uint8_t data_bits,
                                     uint8_t stop_bits, uint8_t parity, struct uart_open_plan *plan)
{
    if (p->id == UART_ID_0 && p->tx_count != 0) {   /* only the UART0 open waits for the ring to drain */
        return UART_OPEN_BUSY;
    }
    p->idle_latch = true;
    if (uart_port_usb_mode(p)) {
        return UART_OPEN_USB;
    }

    uint32_t divisor = uart_baud_divisor(baud);
    plan->lcr = (p->id == UART_ID_1) ? 0x03u : uart_lcr(data_bits, stop_bits, parity);
    plan->dll = (uint8_t)(divisor & 0xffu);
    plan->dlm = (uint8_t)((divisor >> 8) & 0xffu);
    plan->fcr = UART_FCR_RESET_FIFOS;
    plan->ier = UART_IER_STARTUP;

    if (p->id != UART_ID_1 && p->debug_level != 0) {
        char line[24];
        (void)fmt_snprintf(line, sizeof line, "uart%d lcr %02x\n", (int)p->id, (unsigned)plan->lcr | 0x80u);
        log_line(p, line);
    }
    return UART_OPEN_HW;
}

/* ---- ring helpers ---- */

static uint16_t next_index(uint16_t index, uint16_t cap)
{
    ++index;
    return index >= cap ? 0 : index;
}

static void rx_push(struct uart_port *p, uint8_t byte)
{
    uint16_t cap = info_of(p)->rx_cap;
    if (p->rx_count < cap) {
        p->rx[p->rx_write] = byte;
        p->rx_write = next_index(p->rx_write, cap);
        ++p->rx_count;
    }
}

static void tx_push(struct uart_port *p, uint8_t byte)
{
    uint16_t cap = info_of(p)->tx_cap;
    p->tx[p->tx_write] = byte;
    p->tx_write = next_index(p->tx_write, cap);
    ++p->tx_count;
}

static uint8_t tx_pop(struct uart_port *p)
{
    uint8_t byte = p->tx[p->tx_read];
    p->tx_read = next_index(p->tx_read, info_of(p)->tx_cap);
    --p->tx_count;
    return byte;
}

/* ---- interrupt ---- */

static void isr_receive(struct uart_port *p, unsigned id)
{
    const struct uart_info *info = info_of(p);
    if (info->idle_tracking) {
        p->idle_flag = id != IIR_ID_RDA;
    }
    uint8_t lsr = p->hal.read_lsr(p->hal.ctx);
    if ((lsr & LSR_RDR) == 0) {
        return;
    }
    unsigned budget = (id == IIR_ID_RDA && info->idle_tracking) ? RDA_BUDGET : IDLE_BUDGET;
    do {
        --budget;
        uint8_t byte = p->hal.read_rbr(p->hal.ctx);
        if ((lsr & LSR_ERRORS) != 0) {
            if (p->id == UART_ID_3) {
                ++p->rx_errors;
            }
        } else {
            rx_push(p, byte);
        }
        lsr = p->hal.read_lsr(p->hal.ctx);
    } while ((lsr & LSR_RDR) != 0 && budget != 0);
}

static void isr_transmit(struct uart_port *p)
{
    uint8_t lsr = p->hal.read_lsr(p->hal.ctx);
    while ((lsr & LSR_THRE) != 0 && p->tx_count != 0) {
        p->hal.write_thr(p->hal.ctx, tx_pop(p));
        lsr = p->hal.read_lsr(p->hal.ctx);
    }
    if (p->tx_count == 0) {
        ier_clear(p, UART_IER_THRE);
    }
}

void uart_port_isr(struct uart_port *p, uint8_t iir)
{
    unsigned id = (unsigned)(iir >> 1) & 7u;
    switch (id) {
    case IIR_ID_THRE:
        isr_transmit(p);
        break;
    case IIR_ID_RDA:
    case IIR_ID_RLS:
    case IIR_ID_CTI:
        isr_receive(p, id);
        break;
    default:
        break;
    }
}

/* ---- transmit ---- */

static bool put_usb(struct uart_port *p, uint8_t byte)
{
    usb_lock(p);
    bool stored = p->tx_count < info_of(p)->tx_cap;
    if (stored) {
        tx_push(p, byte);
    }
    usb_unlock(p);
    if (!p->usb_hold) {
        kick(p);
    }
    return stored;
}

/* A writer that waits on a full ring sends the next byte itself when the transmitter is idle, with the THRE interrupt
 * off so the handler cannot take the same byte. OpenRRC hardening (v2.95 waits for the interrupt only): the wait ends even
 * when no THRE interrupt comes, so a lost interrupt cannot hold the main loop until the watchdog resets the unit. */
static void tx_pump_while_waiting(struct uart_port *p)
{
    ier_clear(p, UART_IER_THRE);
    if (p->tx_count != 0 && (p->hal.read_lsr(p->hal.ctx) & LSR_THRE) != 0) {
        p->hal.write_thr(p->hal.ctx, tx_pop(p));
    }
    if (p->tx_count != 0) {
        ier_set(p, UART_IER_THRE);
    }
}

static bool put_hw(struct uart_port *p, uint8_t byte)
{
    const struct uart_info *info = info_of(p);
    bool blocks = info->tx_always_blocks || (p->id == UART_ID_0 && p->console_blocking);
    if (blocks) {
        while (p->tx_count >= info->tx_cap) {
            if (p->hal.yield == NULL) {
                if (p->id == UART_ID_3) {
                    ++p->tx_overflow;
                }
                return false;
            }
            p->hal.yield(p->hal.ctx);
            tx_pump_while_waiting(p);
        }
    }
    if (p->tx_count == 0 && (p->hal.read_lsr(p->hal.ctx) & LSR_THRE) != 0) {
        p->hal.write_thr(p->hal.ctx, byte);
        return true;
    }
    if (p->tx_count >= info->tx_cap) {
        if (p->id == UART_ID_3) {
            ++p->tx_overflow;
        }
        return false;
    }
    ier_clear(p, UART_IER_THRE);
    tx_push(p, byte);
    ier_set(p, UART_IER_THRE);
    return true;
}

bool uart_port_put(struct uart_port *p, uint8_t byte)
{
    return uart_port_usb_mode(p) ? put_usb(p, byte) : put_hw(p, byte);
}

size_t uart_port_tx_free(const struct uart_port *p)
{
    return (size_t)(info_of(p)->tx_cap - p->tx_count);
}

void uart_port_put_block(struct uart_port *p, const uint8_t *data, size_t len)
{
    p->usb_hold = true;
    if (len != 0) {
        size_t count = ((len - 1u) & 0xffu) + 1u;
        for (size_t i = 0; i < count; ++i) {
            (void)uart_port_put(p, data[i]);
        }
    }
    if (uart_port_usb_mode(p)) {
        kick(p);
    }
    p->usb_hold = false;
}

void uart_port_set_hold(struct uart_port *p, bool hold)
{
    if (!uart_port_usb_mode(p)) {
        return;
    }
    p->usb_hold = hold;
    if (!hold) {
        kick(p);
    }
}

/* ---- receive ---- */

int uart_port_getc(struct uart_port *p)
{
    if (p->rx_count == 0) {
        return -1;
    }
    bool usb = uart_port_usb_mode(p);
    if (usb) {
        usb_lock(p);
    } else {
        ier_clear(p, UART_IER_RDA | UART_IER_RLS);
    }
    uint8_t byte = p->rx[p->rx_read];
    p->rx_read = next_index(p->rx_read, info_of(p)->rx_cap);
    --p->rx_count;
    p->idle_latch = p->idle_flag;
    if (usb) {
        usb_unlock(p);
    } else {
        ier_set(p, UART_IER_RDA | UART_IER_RLS);
    }
    return byte;
}

bool uart_port_idle_latch(const struct uart_port *p)
{
    return p->idle_latch;
}

void uart_port_flush(struct uart_port *p)
{
    while (uart_port_getc(p) != -1) {
    }
    const bool usb = uart_port_usb_mode(p);
    if (usb) {
        usb_lock(p);
    } else {
        ier_clear(p, UART_IER_THRE);   /* the next byte written switches it on again */
    }
    /* The count is cleared with the indexes: a count left over would send old bytes again. */
    p->tx_count = 0;
    p->tx_read = 0;
    p->tx_write = 0;
    if (usb) {
        usb_unlock(p);
    }
}

/* ---- USB endpoint side ---- */

bool uart_port_usb_tx_pending(const struct uart_port *p)
{
    return uart_port_usb_mode(p) && p->tx_count != 0;
}

bool uart_port_usb_tx_pop(struct uart_port *p, uint8_t *out)
{
    if (!uart_port_usb_mode(p) || p->tx_count == 0) {
        return false;
    }
    *out = tx_pop(p);
    return true;
}

static bool has_char_timeout(const struct uart_port *p)
{
    return p->id == UART_ID_0 || p->id == UART_ID_3;
}

void uart_port_usb_rx_push(struct uart_port *p, const uint8_t *data, size_t len)
{
    if (!uart_port_usb_mode(p)) {
        return;
    }
    for (size_t i = 0; i < len; ++i) {
        rx_push(p, data[i]);
    }
    if (has_char_timeout(p)) {
        p->char_timer_ms = p->char_timeout_ms;
    }
}

void uart_port_set_line_coding(struct uart_port *p, const uint8_t block[UART_LINE_CODING_LEN])
{
    if (!uart_port_usb_mode(p)) {
        return;
    }
    uint32_t baud = (uint32_t)block[0] | ((uint32_t)block[1] << 8) | ((uint32_t)block[2] << 16) |
                    ((uint32_t)block[3] << 24);
    static const unsigned usb_comport[UART_ID_COUNT] = { 1, 0, 0, 2 };
    char line[128];
    if (has_char_timeout(p)) {
        int32_t quotient = (baud == 0) ? 0 : CHAR_TIMEOUT_NUMERATOR / (int32_t)baud;
        uint8_t timeout = (uint8_t)quotient;
        if (timeout <= 1) {
            timeout = CHAR_TIMEOUT_MIN;
        }
        p->char_timeout_ms = timeout;
        (void)fmt_snprintf(line, sizeof line,
                       "usb port %u: %u baud, stop code %u, parity %u, %u data bits, char timeout %u ms\n",
                       usb_comport[p->id], (unsigned)baud, (unsigned)block[4], (unsigned)block[5],
                       (unsigned)block[6], (unsigned)timeout);
    } else {
        (void)fmt_snprintf(line, sizeof line,
                       "usb port %u: %u baud, stop code %u, parity %u, %u data bits\n",
                       usb_comport[p->id], (unsigned)baud, (unsigned)block[4], (unsigned)block[5],
                       (unsigned)block[6]);
    }
    log_line(p, line);
    uart_port_flush(p);
}

void uart_port_char_timeout_tick(struct uart_port *p)
{
    if (p->char_timer_ms == 0) {
        return;
    }
    if (--p->char_timer_ms == 0) {
        p->idle_flag = true;
    }
}

void uart_port_clear_counters(struct uart_port *p)
{
    p->tx_overflow = 0;
    p->rx_errors = 0;
}

/* ---- settings ---- */

static uint16_t cfg_u16(const uint8_t *cfg, unsigned off)
{
    return (uint16_t)(cfg[off] | (cfg[off + 1u] << 8));
}

static void load_params(const uint8_t *cfg, unsigned baud, unsigned data, unsigned stop, unsigned parity,
                        struct com_serial_params *out)
{
    out->baud = cfg_u16(cfg, baud);
    out->data_bits = cfg[data];
    out->stop_bits = cfg[stop];
    out->parity = cfg[parity];
}

bool com_settings_load(const uint8_t *cfg, size_t len, struct com_settings *out)
{
    if (len < COM_CFG_MIN_LEN) {
        return false;
    }
    load_params(cfg, COM_CFG_COM0_BAUD, COM_CFG_COM0_DATA, COM_CFG_COM0_STOP, COM_CFG_COM0_PARITY,
                &out->com0);
    out->com0_char_timeout_ms = cfg[COM_CFG_COM0_TIMEOUT];
    out->com0_usb = cfg[COM_CFG_COM0_USB] != 0;
    out->com1_mode = cfg[COM_CFG_COM1_MODE];
    load_params(cfg, COM_CFG_COM1_BAUD, COM_CFG_COM1_DATA, COM_CFG_COM1_STOP, COM_CFG_COM1_PARITY,
                &out->com1);
    out->com1_rts_cts = cfg[COM_CFG_COM1_RTSCTS] != 0;
    out->com1_terminator = cfg[COM_CFG_COM1_TERM];
    out->com1_usb = cfg[COM_CFG_COM1_USB] != 0;
    out->com2_mode = cfg[COM_CFG_COM2_MODE];
    load_params(cfg, COM_CFG_COM2_BAUD, COM_CFG_COM2_DATA, COM_CFG_COM2_STOP, COM_CFG_COM2_PARITY,
                &out->com2);
    out->com2_terminator = cfg[COM_CFG_COM2_TERM];
    out->com2_usb = cfg[COM_CFG_COM2_USB] != 0;
    return true;
}
