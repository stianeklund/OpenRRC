/* SPDX-License-Identifier: GPL-3.0-or-later */
/* UART COM engine tests against optional reference vectors. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fw_serial_vectors.h"
#include "serial/uart_com.h"
#include "serial/uart_console.h"
#include "test.h"

struct mock {
    uint8_t rx_fifo[512];
    size_t rx_len, rx_pos;
    uint8_t rx_lsr_flags[512];     /* error bits per byte */
    bool thre;                     /* transmit holding register empty */
    uint8_t thr[2048];
    size_t thr_len;
    uint8_t ier;
    int kicks;
    int yields;
    int yield_free_after;          /* make room after this many yields (0 = never) */
    struct uart_port *port;
    char log[512];
    int usb_depth;                 /* usb_lock nesting */
    int usb_locks;                 /* outermost usb_lock calls */
    void (*usb_irq)(struct mock *m);   /* USB interrupt raised inside the next locked section, run when it ends */
    bool usb_irq_pending;
};

static uint8_t m_lsr(void *c)
{
    struct mock *m = c;
    uint8_t v = m->thre ? 0x20 : 0;
    if (m->rx_pos < m->rx_len) {
        v |= 0x01 | m->rx_lsr_flags[m->rx_pos];
    }
    return v;
}
static uint8_t m_rbr(void *c)
{
    struct mock *m = c;
    return m->rx_fifo[m->rx_pos++];
}
static void m_thr(void *c, uint8_t b)
{
    struct mock *m = c;
    m->thr[m->thr_len++] = b;
    m->thre = false;
}
static void m_ier_clear(void *c, uint8_t bits)
{
    ((struct mock *)c)->ier = (uint8_t)(((struct mock *)c)->ier & ~bits);
}
static void m_ier_set(void *c, uint8_t bits)
{
    ((struct mock *)c)->ier = (uint8_t)(((struct mock *)c)->ier | bits);
}
static void m_kick(void *c)
{
    ((struct mock *)c)->kicks++;
}
static void m_yield(void *c)
{
    struct mock *m = c;
    m->yields++;
    if (m->yield_free_after != 0 && m->yields >= m->yield_free_after) {
        m->port->tx_count = 0;
    }
}
/* The USB interrupt is blocked between usb_lock and usb_unlock: one raised there runs when the outermost section ends, as the
 * VIC delivers a masked source once it is enabled again. */
static void m_usb_lock(void *c)
{
    struct mock *m = c;
    if (m->usb_depth++ == 0) {
        ++m->usb_locks;
        m->usb_irq_pending = m->usb_irq != NULL;
    }
}
static void m_usb_unlock(void *c)
{
    struct mock *m = c;
    if (--m->usb_depth == 0 && m->usb_irq_pending) {
        void (*irq)(struct mock *) = m->usb_irq;
        m->usb_irq = NULL;
        m->usb_irq_pending = false;
        irq(m);
    }
}
static void m_log(void *c, uint8_t tag, const char *line)
{
    (void)tag;
    struct mock *m = c;
    strncat(m->log, line, sizeof m->log - strlen(m->log) - 1);
}

static void setup(struct mock *m, struct uart_port *p, enum uart_id id)
{
    memset(m, 0, sizeof *m);
    m->thre = true;
    struct uart_hal hal = { m, m_lsr, m_rbr, m_thr, m_ier_clear, m_ier_set, m_kick, NULL, m_log, m_usb_lock, m_usb_unlock };
    static uint8_t rx[UART_RX_MAX];
    static uint8_t tx[UART_TX_MAX];
    uart_port_init(p, id, &hal, rx, tx);
    m->port = p;
}

static void feed(struct mock *m, const uint8_t *d, size_t n)
{
    memcpy(m->rx_fifo, d, n);
    m->rx_len = n;
    m->rx_pos = 0;
    memset(m->rx_lsr_flags, 0, sizeof m->rx_lsr_flags);
}

/* Independent model of the divisor routine: signed 64-bit divmod, then +1 when baud/2 < remainder. */
static uint32_t model_divisor(uint32_t baud)
{
    int64_t q = (int64_t)FW_BAUD_BASE / (int64_t)baud;
    int64_t r = (int64_t)FW_BAUD_BASE % (int64_t)baud;
    if ((int64_t)(baud >> 1) < r) {
        q += 1;
    }
    return (uint32_t)q;
}

static void test_divisor_table(void)
{
    CHECK_EQ_INT(FW_BAUD_BASE, UART_BAUD_BASE);
    CHECK_EQ_INT(0, uart_baud_divisor(0));
    for (int i = 0; i < FW_BAUD_COUNT; ++i) {
        uint32_t baud = (uint32_t)strtoul(FW_BAUD_VALUE[i], NULL, 10);
        CHECK_EQ_STR(FW_BAUD_LABEL[i], FW_BAUD_VALUE[i]);
        CHECK_EQ_INT(model_divisor(baud), uart_baud_divisor(baud));
    }
    /* hand-computed anchors */
    CHECK_EQ_INT(59, uart_baud_divisor(9600));
    CHECK_EQ_INT(15, uart_baud_divisor(38400));
    CHECK_EQ_INT(10, uart_baud_divisor(57600));
    CHECK_EQ_INT(9, uart_baud_divisor(64000));
    CHECK_EQ_INT(2813, uart_baud_divisor(200));
    CHECK_EQ_INT(1875, uart_baud_divisor(300));
    CHECK_EQ_INT(58, uart_baud_divisor(9700));   /* 57.99 */
}

static void test_lcr(void)
{
    CHECK_EQ_INT(0x03, uart_lcr(8, 1, 0));
    CHECK_EQ_INT(0x00, uart_lcr(5, 1, 0));
    CHECK_EQ_INT(0x02, uart_lcr(7, 1, 0));
    CHECK_EQ_INT(0x03, uart_lcr(4, 1, 0));    /* below 5 wraps and clamps to 8 bits */
    CHECK_EQ_INT(0x03, uart_lcr(9, 1, 0));
    CHECK_EQ_INT(0x07, uart_lcr(8, 2, 0));
    CHECK_EQ_INT(0x03 | 0x08, uart_lcr(8, 1, 1));            /* odd */
    CHECK_EQ_INT(0x03 | 0x18, uart_lcr(8, 1, 2));            /* even */
    CHECK_EQ_INT(0x03 | 0x28, uart_lcr(8, 1, 3));            /* forced 1 */
    CHECK_EQ_INT(0x03 | 0x38, uart_lcr(8, 1, 4));            /* forced 0 */
    CHECK_EQ_INT(0x03, uart_lcr(8, 1, 5));
    CHECK_EQ_INT(0x07 | 0x18, uart_lcr(8, 2, 2));
    CHECK_EQ_INT(0x03, uart_lcr(8, 3, 0));                   /* only 2 selects two stop bits */
}

static void test_pinsel(void)
{
    CHECK_EQ_INT(0x00100000u, uart_com_pinsel0_txd2(0, true));
    CHECK_EQ_INT(0x00300000u, uart_com_pinsel0_txd2(0x00300000u, true));   /* only ORs bit 20 */
    CHECK_EQ_INT(0, uart_com_pinsel0_txd2(0x00300000u, false));
    CHECK_EQ_INT(0xffcfffffu, uart_com_pinsel0_txd2(0xffffffffu, false));
}

static void test_open(void)
{
    struct mock m;
    struct uart_port p;
    struct uart_open_plan plan;

    setup(&m, &p, UART_ID_2);
    p.debug_level = 1;
    CHECK_EQ_INT(UART_OPEN_HW, uart_port_open(&p, 9600, 8, 1, 0, &plan));
    CHECK_EQ_INT(0x03, plan.lcr);
    CHECK_EQ_INT(59, plan.dll);
    CHECK_EQ_INT(0, plan.dlm);
    CHECK_EQ_INT(0xc7, plan.fcr);
    CHECK_EQ_INT(5, plan.ier);
    char expect[32];
    snprintf(expect, sizeof expect, "uart2 lcr %02x\n", 0x03 | 0x80);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(expect, m.log);
    CHECK(p.idle_latch);

    /* low baud: the divisor spills into DLM */
    CHECK_EQ_INT(UART_OPEN_HW, uart_port_open(&p, 200, 8, 1, 0, &plan));
    CHECK_EQ_INT(2813 & 0xff, plan.dll);
    CHECK_EQ_INT(2813 >> 8, plan.dlm);

    setup(&m, &p, UART_ID_3);
    p.debug_level = 2;
    CHECK_EQ_INT(UART_OPEN_HW, uart_port_open(&p, 38400, 7, 2, 2, &plan));
    CHECK_EQ_INT(0x02 | 0x04 | 0x18, plan.lcr);
    snprintf(expect, sizeof expect, "uart3 lcr %02x\n", plan.lcr | 0x80u);
    CHECK_EQ_STR(expect, m.log);

    setup(&m, &p, UART_ID_0);
    p.debug_level = 1;
    CHECK_EQ_INT(UART_OPEN_HW, uart_console_open_boot(&p, &plan));
    CHECK_EQ_INT(15, plan.dll);
    CHECK_EQ_STR("uart0 lcr 83\n", m.log);
    snprintf(expect, sizeof expect, "uart0 lcr %02x\n", 0x83);
    CHECK_EQ_STR(expect, m.log);

    /* debug level 0: no log line */
    setup(&m, &p, UART_ID_0);
    CHECK_EQ_INT(UART_OPEN_HW, uart_port_open(&p, 9600, 8, 1, 0, &plan));
    CHECK_EQ_STR("", m.log);

    /* UART0 waits for its transmit ring to drain */
    p.tx_count = 3;
    CHECK_EQ_INT(UART_OPEN_BUSY, uart_port_open(&p, 9600, 8, 1, 0, &plan));
    p.tx_count = 0;

    /* USB redirect: panel units only, hardware untouched */
    p.control_panel = true;
    p.usb_flag = true;
    CHECK_EQ_INT(UART_OPEN_USB, uart_port_open(&p, 9600, 8, 1, 0, &plan));
    p.control_panel = false;
    CHECK_EQ_INT(UART_OPEN_HW, uart_port_open(&p, 9600, 8, 1, 0, &plan));

    /* UART1 is fixed 8N1 */
    setup(&m, &p, UART_ID_1);
    p.control_panel = true;
    p.usb_flag = true;
    CHECK(!uart_port_usb_mode(&p));
    CHECK_EQ_INT(UART_OPEN_HW, uart_port_open(&p, 9600, 7, 2, 2, &plan));
    CHECK_EQ_INT(0x03, plan.lcr);
}

static void test_isr_receive(void)
{
    struct mock m;
    struct uart_port p;
    uint8_t data[40];
    for (int i = 0; i < 40; ++i) {
        data[i] = (uint8_t)(i + 1);
    }

    setup(&m, &p, UART_ID_2);
    feed(&m, data, 40);
    uart_port_isr(&p, 0x04);              /* IIR id 2: data available */
    CHECK_EQ_INT(13, p.rx_count);         /* at most 13 bytes per RDA interrupt */
    CHECK(!p.idle_flag);
    uart_port_isr(&p, 0x0c);              /* IIR id 6: character timeout */
    CHECK_EQ_INT(40, p.rx_count);
    CHECK(p.idle_flag);
    CHECK_EQ_INT(1, uart_port_getc(&p));
    CHECK(uart_port_idle_latch(&p));

    /* line errors drop the byte; UART3 counts them */
    setup(&m, &p, UART_ID_3);
    uint8_t three[3] = { 0x11, 0x22, 0x33 };
    feed(&m, three, 3);
    m.rx_lsr_flags[1] = 0x08;             /* framing error on the second byte */
    uart_port_isr(&p, 0x06);              /* id 3: line status */
    CHECK_EQ_INT(2, p.rx_count);
    CHECK_EQ_INT(1, p.rx_errors);
    CHECK_EQ_INT(0x11, uart_port_getc(&p));
    CHECK_EQ_INT(0x33, uart_port_getc(&p));
    CHECK_EQ_INT(-1, uart_port_getc(&p));
    uart_port_clear_counters(&p);
    CHECK_EQ_INT(0, p.rx_errors);

    /* ring full: the newest bytes are lost, 256 stay */
    setup(&m, &p, UART_ID_0);
    for (int round = 0; round < 25; ++round) {
        uint8_t blk[13];
        for (int i = 0; i < 13; ++i) {
            blk[i] = (uint8_t)(round * 13 + i);
        }
        feed(&m, blk, 13);
        uart_port_isr(&p, 0x04);
    }
    CHECK_EQ_INT(256, p.rx_count);
    CHECK_EQ_INT(0, uart_port_getc(&p));
    p.rx_count = 256;
    CHECK(m.ier == 0x05);                 /* RDA + RLS re-enabled after the read */

    /* unknown IIR ids do nothing */
    setup(&m, &p, UART_ID_2);
    feed(&m, three, 3);
    uart_port_isr(&p, 0x00);
    uart_port_isr(&p, 0x01);
    CHECK_EQ_INT(0, p.rx_count);

    /* UART1: 64-byte ring, no idle tracking, up to 255 bytes per interrupt */
    setup(&m, &p, UART_ID_1);
    uint8_t big[100];
    memset(big, 0x5a, sizeof big);
    feed(&m, big, 100);
    uart_port_isr(&p, 0x04);
    CHECK_EQ_INT(64, p.rx_count);
    CHECK_EQ_INT(100, (int)m.rx_pos);
    CHECK(!p.idle_flag);
}

static void test_isr_transmit(void)
{
    struct mock m;
    struct uart_port p;

    setup(&m, &p, UART_ID_2);
    m.thre = false;
    CHECK(uart_port_put(&p, 'A'));        /* THR busy: queue it */
    CHECK(uart_port_put(&p, 'B'));
    CHECK_EQ_INT(2, p.tx_count);
    CHECK(m.ier & UART_IER_THRE);
    m.thre = true;
    uart_port_isr(&p, 0x02);              /* id 1: THRE */
    CHECK_EQ_INT(1, (int)m.thr_len);      /* one byte per THRE: the register is busy again */
    CHECK_EQ_INT('A', m.thr[0]);
    CHECK(m.ier & UART_IER_THRE);
    m.thre = true;
    uart_port_isr(&p, 0x02);
    CHECK_EQ_INT('B', m.thr[1]);
    CHECK_EQ_INT(0, p.tx_count);
    CHECK(!(m.ier & UART_IER_THRE));      /* nothing left: THRE interrupt off */
}

static void test_put_direct_and_full(void)
{
    struct mock m;
    struct uart_port p;

    setup(&m, &p, UART_ID_0);
    CHECK(p.console_blocking);            /* initial value 1 in .data */
    uart_console_set_blocking(&p, false);
    CHECK(uart_port_put(&p, 0x42));       /* ring empty and THR free: written directly */
    CHECK_EQ_INT(1, (int)m.thr_len);
    CHECK_EQ_INT(0, p.tx_count);

    /* UART0 console drops when full unless blocking is selected */
    m.thre = false;
    for (int i = 0; i < 1024; ++i) {
        CHECK(uart_port_put(&p, (uint8_t)i));
    }
    CHECK_EQ_INT(1024, p.tx_count);
    CHECK(!uart_port_put(&p, 0x77));
    CHECK_EQ_INT(1024, p.tx_count);
    CHECK_EQ_INT(0, m.yields);

    /* blocking: the writer yields until the ISR made room */
    uart_console_set_blocking(&p, true);
    p.hal.yield = m_yield;
    m.yield_free_after = 3;
    CHECK(uart_port_put(&p, 0x78));
    CHECK_EQ_INT(3, m.yields);
    CHECK_EQ_INT(1, p.tx_count);

    /* UART3 always blocks; without a yield hook the byte is dropped and counted */
    setup(&m, &p, UART_ID_3);
    m.thre = false;
    for (int i = 0; i < 512; ++i) {
        CHECK(uart_port_put(&p, 1));
    }
    CHECK(!uart_port_put(&p, 2));
    CHECK_EQ_INT(1, p.tx_overflow);
}

/* OpenRRC hardening: a writer waiting on a full ring sends a byte itself when the transmitter is idle, so the wait ends
 * even if no THRE interrupt comes (it would otherwise hold the main loop until the watchdog resets the unit). */
static void test_blocking_writer_drains_without_the_interrupt(void)
{
    struct mock m;
    struct uart_port p;

    setup(&m, &p, UART_ID_2);
    p.hal.yield = m_yield;              /* yields, never makes room: only the writer's own pump can */
    m.thre = false;
    for (int i = 0; i < UART_COM_TX_MAX; ++i) {
        CHECK(uart_port_put(&p, (uint8_t)i));
    }
    CHECK_EQ_INT(0, (int)uart_port_tx_free(&p));
    m.thre = true;                      /* the transmitter went idle, but its interrupt never runs */
    CHECK(uart_port_put(&p, 0xee));
    CHECK_EQ_INT(1, m.yields);
    CHECK_EQ_INT(1, (int)m.thr_len);
    CHECK_EQ_INT(0, m.thr[0]);          /* the oldest byte went out first */
    CHECK_EQ_INT(UART_COM_TX_MAX, p.tx_count);
    CHECK(m.ier & UART_IER_THRE);       /* the interrupt stays armed for the rest */
    CHECK_EQ_INT(0, (int)uart_port_tx_free(&p));

    m.thre = true;
    uart_port_isr(&p, 0x02);            /* the handler still drains as before */
    CHECK_EQ_INT(1, (int)uart_port_tx_free(&p));
    CHECK_EQ_INT(1, m.thr[1]);
}

static void test_usb_mode(void)
{
    struct mock m;
    struct uart_port p;
    uint8_t out;

    setup(&m, &p, UART_ID_3);
    p.control_panel = true;
    p.usb_flag = true;
    CHECK(uart_port_usb_mode(&p));

    /* tx: queued for the USB IN endpoint, one kick per byte */
    CHECK(uart_port_put(&p, 'x'));
    CHECK_EQ_INT(1, m.kicks);
    CHECK_EQ_INT(0, (int)m.thr_len);
    CHECK(uart_port_usb_tx_pending(&p));
    CHECK(uart_port_usb_tx_pop(&p, &out));
    CHECK_EQ_INT('x', out);
    CHECK(!uart_port_usb_tx_pending(&p));
    CHECK(!uart_port_usb_tx_pop(&p, &out));

    /* hold: kicks suppressed, released with one kick */
    m.kicks = 0;
    uart_port_set_hold(&p, true);
    uart_port_put(&p, 1);
    uart_port_put(&p, 2);
    CHECK_EQ_INT(0, m.kicks);
    uart_port_set_hold(&p, false);
    CHECK_EQ_INT(1, m.kicks);

    /* burst: one kick at the end */
    m.kicks = 0;
    const uint8_t blk[3] = { 7, 8, 9 };
    uart_port_put_block(&p, blk, 3);
    CHECK_EQ_INT(1, m.kicks);
    uart_port_put_block(&p, blk, 0);
    CHECK_EQ_INT(2, m.kicks);             /* an empty burst still kicks */
    CHECK(!p.usb_hold);

    /* the hold has no effect on a hardware-mode port */
    p.usb_flag = false;
    m.kicks = 0;
    uart_port_set_hold(&p, false);
    CHECK_EQ_INT(0, m.kicks);

    /* rx from the host: no IER traffic, idle latch follows the character timer */
    p.usb_flag = true;
    p.rx_count = p.rx_read = p.rx_write = 0;
    p.char_timeout_ms = 3;
    const uint8_t host[2] = { 0xa1, 0xa2 };
    uart_port_usb_rx_push(&p, host, 2);
    CHECK_EQ_INT(2, p.rx_count);
    CHECK_EQ_INT(3, p.char_timer_ms);
    m.ier = 0;
    CHECK_EQ_INT(0xa1, uart_port_getc(&p));
    CHECK_EQ_INT(0, m.ier);
    CHECK(!p.idle_latch);                 /* the read copies idle_flag (still false) */
    uart_port_char_timeout_tick(&p);
    uart_port_char_timeout_tick(&p);
    CHECK(!p.idle_flag);
    uart_port_char_timeout_tick(&p);
    CHECK(p.idle_flag);
    uart_port_char_timeout_tick(&p);      /* stays at 0 */
    CHECK_EQ_INT(0, p.char_timer_ms);
    CHECK_EQ_INT(0xa2, uart_port_getc(&p));
    CHECK(uart_port_idle_latch(&p));

    /* usb rx push ignored when not in USB mode, and full ring drops */
    p.usb_flag = false;
    uart_port_usb_rx_push(&p, host, 2);
    CHECK_EQ_INT(0, p.rx_count);
    p.usb_flag = true;
    uint8_t big[300];
    memset(big, 1, sizeof big);
    uart_port_usb_rx_push(&p, big, sizeof big);
    CHECK_EQ_INT(256, p.rx_count);
}

static void irq_tx_pop(struct mock *m)
{
    uint8_t b;
    CHECK(uart_port_usb_tx_pop(m->port, &b));
}

static void irq_rx_push(struct mock *m)
{
    const uint8_t b = 0x77;
    uart_port_usb_rx_push(m->port, &b, 1);
}

static unsigned ring_fill(uint16_t write, uint16_t read, uint16_t cap) { return (unsigned)(write + cap - read) % cap; }

/* USB mode: the USB interrupt pops the tx ring and pushes the rx ring, so the main loop changes a ring only with that interrupt
 * blocked (deviation from v2.95, which loses a count update when it strikes between load and store). An interrupt
 * raised inside the section runs after it, and the count always matches the bytes in the ring. */
static void test_usb_rings_are_changed_with_the_usb_interrupt_blocked(void)
{
    struct mock m;
    struct uart_port p;
    const struct uart_info *info = uart_info(UART_ID_0);

    setup(&m, &p, UART_ID_0);
    p.control_panel = true;
    p.usb_flag = true;
    p.usb_hold = true;
    for (uint8_t i = 0; i < 5; ++i)
        CHECK(uart_port_put(&p, i));
    CHECK_EQ_INT(5, m.usb_locks);

    m.usb_irq = irq_tx_pop;             /* the CDC pump takes one byte while put is in its section */
    CHECK(uart_port_put(&p, 0x99));
    CHECK_EQ_INT(6, m.usb_locks);
    CHECK_EQ_INT(0, m.usb_depth);
    CHECK(m.usb_irq == NULL);           /* it ran, after the section */
    CHECK_EQ_INT(5, p.tx_count);
    CHECK_EQ_INT(5, (int)ring_fill(p.tx_write, p.tx_read, info->tx_cap));

    const uint8_t host[5] = { 1, 2, 3, 4, 5 };
    uart_port_usb_rx_push(&p, host, sizeof host);   /* the interrupt side takes no lock */
    CHECK_EQ_INT(6, m.usb_locks);
    m.usb_irq = irq_rx_push;            /* the OUT endpoint delivers a byte while getc is in its section */
    CHECK_EQ_INT(1, uart_port_getc(&p));
    CHECK_EQ_INT(7, m.usb_locks);
    CHECK(m.usb_irq == NULL);
    CHECK_EQ_INT(5, p.rx_count);
    CHECK_EQ_INT(5, (int)ring_fill(p.rx_write, p.rx_read, info->rx_cap));

    const int before = m.usb_locks;
    uart_port_flush(&p);
    CHECK(m.usb_locks > before);        /* each getc and the tx index reset */
    CHECK_EQ_INT(0, m.usb_depth);

    /* hardware mode: the UART interrupt is blocked through IER, the USB lock is not used */
    p.usb_flag = false;
    const int hw_before = m.usb_locks;
    CHECK(uart_port_put(&p, 'h'));
    feed(&m, host, 1);
    uart_port_isr(&p, 0x04);
    CHECK_EQ_INT(1, uart_port_getc(&p));
    CHECK_EQ_INT(hw_before, m.usb_locks);
}

#define USB_PORT "usb port %u: %u baud, stop code %u, parity %u, %u data bits\n"
#define USB_PORT_TIMEOUT "usb port %u: %u baud, stop code %u, parity %u, %u data bits, char timeout %u ms\n"

static void test_line_coding(void)
{
    struct mock m;
    struct uart_port p;
    char expect[200];
    const uint8_t block[7] = { 0x80, 0x25, 0x00, 0x00, 1, 0, 8 };   /* 9600 */

    setup(&m, &p, UART_ID_0);
    p.control_panel = true;
    p.usb_flag = true;
    uint8_t x = 5;
    uart_port_usb_rx_push(&p, &x, 1);
    p.tx_write = 5;
    p.tx_read = 2;
    uart_port_set_line_coding(&p, block);
    /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR("usb port 1: 9600 baud, stop code 1, parity 0, 8 data bits, char timeout 5 ms\n", m.log);   /* 50000 / 9600 */
    snprintf(expect, sizeof expect, USB_PORT_TIMEOUT, 1u, 9600u, 1u, 0u, 8u, 5u);
    CHECK_EQ_STR(expect, m.log);
    CHECK_EQ_INT(5, p.char_timeout_ms);
    CHECK_EQ_INT(0, p.rx_count);
    CHECK_EQ_INT(0, p.tx_read);
    CHECK_EQ_INT(0, p.tx_write);

    const uint8_t fast[7] = { 0x00, 0xc2, 0x01, 0x00, 2, 2, 7 };    /* 115200 */
    m.log[0] = 0;
    uart_port_set_line_coding(&p, fast);
    snprintf(expect, sizeof expect, USB_PORT_TIMEOUT, 1u, 115200u, 2u, 2u, 7u, 2u);
    CHECK_EQ_STR(expect, m.log);                                    /* minimum timeout is 2 */

    const uint8_t slow[7] = { 100, 0, 0, 0, 1, 0, 8 };               /* 50000/100 = 500 -> 244 */
    m.log[0] = 0;
    uart_port_set_line_coding(&p, slow);
    snprintf(expect, sizeof expect, USB_PORT_TIMEOUT, 1u, 100u, 1u, 0u, 8u, 244u);
    CHECK_EQ_STR(expect, m.log);

    setup(&m, &p, UART_ID_3);
    p.control_panel = true;
    p.usb_flag = true;
    uart_port_set_line_coding(&p, block);
    snprintf(expect, sizeof expect, USB_PORT_TIMEOUT, 2u, 9600u, 1u, 0u, 8u, 5u);
    CHECK_EQ_STR(expect, m.log);

    setup(&m, &p, UART_ID_2);
    p.control_panel = true;
    p.usb_flag = true;
    uart_port_set_line_coding(&p, block);
    snprintf(expect, sizeof expect, USB_PORT, 0u, 9600u, 1u, 0u, 8u);
    CHECK_EQ_STR(expect, m.log);

    /* ignored when the port is not USB-mapped */
    setup(&m, &p, UART_ID_2);
    uart_port_set_line_coding(&p, block);
    CHECK_EQ_STR("", m.log);
}

static void test_burst_length_quirk(void)
{
    struct mock m;
    struct uart_port p;
    uint8_t blk[300];
    memset(blk, 3, sizeof blk);

    setup(&m, &p, UART_ID_0);
    m.thre = false;
    uart_port_put_block(&p, blk, 256);
    CHECK_EQ_INT(256, p.tx_count);        /* (256-1)&0xff + 1 */
    uart_port_put_block(&p, blk, 257);
    CHECK_EQ_INT(257, p.tx_count);        /* 257 -> 1 byte */
    CHECK(!p.usb_hold);
}

static void test_settings_and_menus(void)
{
    uint8_t cfg[COM_CFG_MIN_LEN];
    memset(cfg, 0, sizeof cfg);
    cfg[COM_CFG_COM0_BAUD] = 0x00; cfg[COM_CFG_COM0_BAUD + 1] = 0x96;   /* 38400 */
    cfg[COM_CFG_COM0_DATA] = 8; cfg[COM_CFG_COM0_STOP] = 1; cfg[COM_CFG_COM0_PARITY] = 2;
    cfg[COM_CFG_COM0_TIMEOUT] = 7; cfg[COM_CFG_COM0_USB] = 1;
    cfg[COM_CFG_COM1_MODE] = 4;
    cfg[COM_CFG_COM1_BAUD] = 0x80; cfg[COM_CFG_COM1_BAUD + 1] = 0x25;   /* 9600 */
    cfg[COM_CFG_COM1_DATA] = 7; cfg[COM_CFG_COM1_STOP] = 2; cfg[COM_CFG_COM1_PARITY] = 1;
    cfg[COM_CFG_COM1_RTSCTS] = 1; cfg[COM_CFG_COM1_TERM] = 0x0d; cfg[COM_CFG_COM1_USB] = 1;
    cfg[COM_CFG_COM2_MODE] = 9;
    cfg[COM_CFG_COM2_BAUD] = 0x00; cfg[COM_CFG_COM2_BAUD + 1] = 0x4b;   /* 19200 */
    cfg[COM_CFG_COM2_DATA] = 8; cfg[COM_CFG_COM2_STOP] = 1; cfg[COM_CFG_COM2_PARITY] = 0;
    cfg[COM_CFG_COM2_TERM] = 0x0a; cfg[COM_CFG_COM2_USB] = 0;

    struct com_settings s;
    CHECK(!com_settings_load(cfg, COM_CFG_MIN_LEN - 1, &s));
    CHECK(com_settings_load(cfg, sizeof cfg, &s));
    CHECK_EQ_INT(38400, s.com0.baud);
    CHECK_EQ_INT(2, s.com0.parity);
    CHECK_EQ_INT(7, s.com0_char_timeout_ms);
    CHECK(s.com0_usb);
    CHECK_EQ_INT(4, s.com1_mode);
    CHECK_EQ_INT(9600, s.com1.baud);
    CHECK_EQ_INT(2, s.com1.stop_bits);
    CHECK(s.com1_rts_cts);
    CHECK_EQ_INT(0x0d, s.com1_terminator);
    CHECK(s.com1_usb);
    CHECK_EQ_INT(9, s.com2_mode);
    CHECK_EQ_INT(19200, s.com2.baud);
    CHECK_EQ_INT(0x0a, s.com2_terminator);
    CHECK(!s.com2_usb);

    /* every baud menu value fits the 16-bit setting and has a divisor */
    for (int i = 0; i < FW_BAUD_COUNT; ++i) {
        unsigned long baud = strtoul(FW_BAUD_VALUE[i], NULL, 10);
        CHECK(baud <= 0xffff);
        CHECK(uart_baud_divisor((uint32_t)baud) != 0);
    }
    /* the COM2 "Logical parallel with COM0" entry has value 9, and mode 8 is WinKeyer */
    CHECK_EQ_STR("9", FW_COM2_MODE_MENU_PANEL_VALUE[1]);
    CHECK_EQ_STR("8", FW_COM2_MODE_MENU_PANEL_VALUE[7]);
    CHECK_EQ_STR("11", FW_COM1_MODE_MENU_RADIO_VALUE[8]);
    CHECK_EQ_STR("0", FW_COM1_MODE_MENU_PANEL_VALUE[0]);
}

static void test_flush_and_info(void)
{
    struct mock m;
    struct uart_port p;
    const uint8_t d[4] = { 1, 2, 3, 4 };

    setup(&m, &p, UART_ID_2);
    feed(&m, d, 4);
    uart_port_isr(&p, 0x04);
    p.idle_flag = true;
    p.tx_read = 3;
    p.tx_write = 9;
    p.tx_count = 6;
    m.ier |= 0x02;
    uart_port_flush(&p);
    CHECK_EQ_INT(0, p.rx_count);
    CHECK(p.idle_latch);
    CHECK_EQ_INT(0, p.tx_read);
    CHECK_EQ_INT(0, p.tx_write);
    CHECK_EQ_INT(0, p.tx_count);        /* nothing old goes out afterwards */
    CHECK_EQ_INT(0, m.ier & 0x02);

    CHECK_EQ_INT(28, uart_info(UART_ID_2)->vic_irq);
    CHECK_EQ_INT(29, uart_info(UART_ID_3)->vic_irq);
    CHECK_EQ_INT(6, uart_info(UART_ID_0)->vic_irq);
    CHECK_EQ_INT(7, uart_info(UART_ID_1)->vic_irq);
    CHECK(uart_info((enum uart_id)9) == NULL);
}

int main(void)
{
    RUN(test_divisor_table);
    RUN(test_lcr);
    RUN(test_pinsel);
    RUN(test_open);
    RUN(test_isr_receive);
    RUN(test_isr_transmit);
    RUN(test_put_direct_and_full);
    RUN(test_blocking_writer_drains_without_the_interrupt);
    RUN(test_usb_mode);
    RUN(test_usb_rings_are_changed_with_the_usb_interrupt_blocked);
    RUN(test_line_coding);
    RUN(test_burst_length_quirk);
    RUN(test_settings_and_menus);
    RUN(test_flush_and_info);
    return test_report("uart_com");
}
