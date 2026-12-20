/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_uart.h"

#include <stddef.h>

#include "app/app_main.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_board.h"
#include "port/lpc2387/port_usb.h"
#include "port/lpc2387/port_vic.h"

/* PCONP and open-sequence constants of the four open routines. */
enum { LCR_DLAB = 0x80 };

static uint32_t base_of(void *ctx) { return ((const struct port_uart *)ctx)->base; }

static uint8_t uart_read_lsr(void *ctx) { return reg_read8(base_of(ctx) + UART_OFF_LSR); }
static uint8_t uart_read_rbr(void *ctx) { return reg_read8(base_of(ctx) + UART_OFF_RBR_THR_DLL); }
static void uart_write_thr(void *ctx, uint8_t byte) { reg_write8(base_of(ctx) + UART_OFF_RBR_THR_DLL, byte); }

static void uart_ier_clear(void *ctx, uint8_t bits)
{
    const uint32_t ier = base_of(ctx) + UART_OFF_IER_DLM;
    reg_write8(ier, (uint8_t)(reg_read8(ier) & (uint8_t)~bits));
}

static void uart_ier_set(void *ctx, uint8_t bits)
{
    const uint32_t ier = base_of(ctx) + UART_OFF_IER_DLM;
    reg_write8(ier, (uint8_t)(reg_read8(ier) | bits));
}

static void uart_usb_kick(void *ctx)
{
    const struct port_uart *u = ctx;
    if (u->usb_cdc_port >= 0) {
        port_usb_kick((enum usb_cdc_port_id)u->usb_cdc_port);
    }
}

/* USB mode: the rings are shared with the USB interrupt (CDC pump and OUT endpoint); nests with the CDC lock. */
static void uart_usb_lock(void *ctx) { (void)ctx; port_usb_irq_lock(); }
static void uart_usb_unlock(void *ctx) { (void)ctx; port_usb_irq_unlock(); }

/* The blocking writers spin until the interrupt handler has made room. */
static void uart_yield(void *ctx) { (void)ctx; }

void port_uart_fill(struct uart_hal hal[UART_ID_COUNT], struct port_uart ctx[UART_ID_COUNT])
{
    static const int cdc_port[UART_ID_COUNT] = { USB_CDC_PORT_COM1, -1, USB_CDC_PORT_COM0, USB_CDC_PORT_COM2 };
    for (unsigned id = 0; id < UART_ID_COUNT; ++id) {
        ctx[id].base = uart_info((enum uart_id)id)->base;
        ctx[id].usb_cdc_port = cdc_port[id];
        hal[id] = (struct uart_hal){
            .ctx = &ctx[id],
            .read_lsr = uart_read_lsr,
            .read_rbr = uart_read_rbr,
            .write_thr = uart_write_thr,
            .ier_clear = uart_ier_clear,
            .ier_set = uart_ier_set,
            .usb_kick = uart_usb_kick,
            .yield = uart_yield,
            .log = NULL,
            .usb_lock = uart_usb_lock,
            .usb_unlock = uart_usb_unlock,
        };
    }
}

static void uart_isr(enum uart_id id)
{
    const uint8_t iir = reg_read8(uart_info(id)->base + UART_OFF_IIR_FCR);
    app_uart_isr(port_app(), id, iir);
    port_vic_end_of_interrupt();
}

static void uart0_isr(void) PORT_IRQ_HANDLER;
static void uart0_isr(void) { uart_isr(UART_ID_0); }
static void uart2_isr(void) PORT_IRQ_HANDLER;
static void uart2_isr(void) { uart_isr(UART_ID_2); }
static void uart3_isr(void) PORT_IRQ_HANDLER;
static void uart3_isr(void) { uart_isr(UART_ID_3); }

/* Register order of the open routines: PCLK, power, divisor latch, line control, FIFO, vector, then IER.
 * UART0 additionally cycles its power bit first. A failed vector install leaves IER at 0. */
static void serial_program(void *ctx, enum uart_id id, const struct uart_open_plan *plan)
{
    (void)ctx;
    void (*isr)(void) = NULL;
    switch (id) {
    case UART_ID_0: isr = uart0_isr; break;
    case UART_ID_2: isr = uart2_isr; break;
    case UART_ID_3: isr = uart3_isr; break;
    default: return;   /* UART1 has no caller and no handler here */
    }
    const struct uart_info *info = uart_info(id);
    const uint32_t pclksel = info->pclksel_reg == 0 ? R_SCB_PCLKSEL0 : R_SCB_PCLKSEL1;
    if (id == UART_ID_0) {
        reg_write8(info->base + UART_OFF_IER_DLM, 0);
        reg_clear(R_SCB_PCONP, 1u << info->pconp_bit);
    }
    reg_or(pclksel, info->pclksel_mask);
    reg_or(R_SCB_PCONP, 1u << info->pconp_bit);
    reg_write8(info->base + UART_OFF_LCR, (uint8_t)(plan->lcr | LCR_DLAB));
    reg_write8(info->base + UART_OFF_IER_DLM, plan->dlm);
    reg_write8(info->base + UART_OFF_RBR_THR_DLL, plan->dll);
    reg_write8(info->base + UART_OFF_LCR, plan->lcr);
    reg_write8(info->base + UART_OFF_IIR_FCR, plan->fcr);
    if (port_vic_install(info->vic_irq, isr, info->vic_priority)) {
        reg_write8(info->base + UART_OFF_IER_DLM, plan->ier);
    }
}

static void serial_com0_txd_function(void *ctx, bool uart_function)
{
    (void)ctx;
    reg_write(R_PINCON_PINSEL0, uart_com_pinsel0_txd2(reg_read(R_PINCON_PINSEL0), uart_function));
}

/* The COM3 FIFO is shared with the USB interrupt: block that source while a ring is touched (nests with the CDC lock). */
static void serial_com3_lock(void *ctx) { (void)ctx; port_usb_irq_lock(); }
static void serial_com3_unlock(void *ctx) { (void)ctx; port_usb_irq_unlock(); }
static void serial_com3_kick(void *ctx) { (void)ctx; port_usb_kick(USB_CDC_PORT_FSK); }

void port_serial_fill(struct platform_serial_hal *hal)
{
    hal->program = serial_program;
    hal->com0_txd_function = serial_com0_txd_function;
    hal->com3_lock = serial_com3_lock;
    hal->com3_unlock = serial_com3_unlock;
    hal->com3_kick_host_tx = serial_com3_kick;
}
