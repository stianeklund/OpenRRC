/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Serial routing of the composition root: the COM1/COM2/COM3 pollers, the COM0 radio port with its COM2 mirror (COM2 mode 9),
 * the 'T'/'R' trace lines, and the bring-up of the UARTs and the COM3 FIFO. */
#include "app/app_internal.h"

#include <string.h>

enum {
    COM2_MODE_MIRROR_COM0 = 9,       /* "COM2 mode" value that mirrors the radio CAT port */
    CTS_PIN_REV_LAST_P209 = 2,       /* hardware revisions up to this read COM1 CTS on P2.9, later ones on P4.28 */
    COM0_TRACE_MODE_QUIET = 0x11     /* program mode whose COM0 'T' lines need the mode-10 debug switch */
};

/* ---- COM0 radio port and trace ---- */

/* COMx trace through the console: one line when the port's switch is on or the debug level is 3. The line goes to the
 * droppable trace sink when the platform has one: a busy console drops trace lines rather than stalling the main loop. */
void app_com_trace(const struct app *a, unsigned port, char dir, const uint8_t *data, size_t len)
{
    char line[COM_DEBUG_MAX_BYTES * 3 + 48];   /* "%02x " per byte, stamp, header, length */
    size_t n;

    if (len == 0 || !com_debug_wants_trace(&a->com_debug, port, a->debug_level))
        return;
    n = com_debug_format(&a->com_debug, port, dir, data, len, (uint16_t)a->timers.sip_nonce_secret, num8(a, SETTING_MODE), line, sizeof line);
    if (n == 0)
        return;
    if (a->hw->system.trace_line != NULL)
        a->hw->system.trace_line(a->hw->system.ctx, line);
    else if (a->hw->system.log != NULL)
        a->hw->system.log(a->hw->system.ctx, line);
}

/* Trace and forward to COM1 (UART0), COM2 (UART3) or the COM3 to-host FIFO; other ports are ignored. */
void app_com_forward(struct app *a, unsigned port, const uint8_t *data, size_t len)
{
    if (len == 0 || port < 1 || port > 3)
        return;
    app_com_trace(a, port, 'T', data, len);
    if (port == 1)
        uart_port_put_block(&a->uart[UART_ID_0], data, len);
    else if (port == 2)
        uart_port_put_block(&a->uart[UART_ID_3], data, len);
    else
        com3_fifo_push_to_host(&a->com3, data, len);
}

static void rc_com_write(void *c, enum radioctrl_com com, const uint8_t *d, size_t n)
{
    app_com_forward(c, com == RC_COM1 ? 1u : com == RC_COM2 ? 2u : 3u, d, n);
}

/* COM2 mode 9 makes COM2 (UART3) a second CAT port: the COM0 read, write and flush helpers serve
 * UART3 as well. The setting is read at every call. */
static bool com2_mirrors_com0(const struct app *a) { return num8(a, SETTING_COM2_MODE) == COM2_MODE_MIRROR_COM0; }

/* Bracket of a radio CAT write: hold the USB transmit kick of the mirrored COM2 (COM2 mode 9) and of COM0,
 * release and kick once at the end. Only USB-linked ports react (uart_port_set_hold); on hardware UARTs it does nothing. Pure software,
 * so no platform hook is involved. */
static void com0_tx_hold(struct app *a, bool hold)
{
    if (com2_mirrors_com0(a))
        uart_port_set_hold(&a->uart[UART_ID_3], hold);
    uart_port_set_hold(&a->uart[UART_ID_2], hold);
}

static void rc_tx_begin(void *c) { com0_tx_hold(c, true); }
static void rc_tx_end(void *c) { com0_tx_hold(c, false); }
static void rc_tx_byte(void *c, uint8_t b)
{
    struct app *a = c;

    if (com2_mirrors_com0(a))
        (void)uart_port_put(&a->uart[UART_ID_3], b);
    (void)uart_port_put(&a->uart[UART_ID_2], b);
}

/* A whole message to COM0 in one TX bracket. The 'T' trace line (COM0 switch or debug level 3) is not printed in program mode 0x11
 * unless the mode-10 debug switch is on. */
void app_com0_message(struct app *a, const uint8_t *data, size_t len)
{
    if (len == 0)
        return;
    if (num8(a, SETTING_MODE) != COM0_TRACE_MODE_QUIET || a->mode10_debug)
        app_com_trace(a, 0, 'T', data, len);
    com0_tx_hold(a, true);
    for (size_t i = 0, count = ((len - 1u) & 0xffu) + 1u; i < count; ++i)   /* the count is byte-wide: len 257 sends 1 byte */
        rc_tx_byte(a, data[i]);
    com0_tx_hold(a, false);
}

/* ---- radio_modes_hal ---- */

static int rm_com0_read(void *c)
{
    struct app *a = c;

    if (com2_mirrors_com0(a)) {
        const int byte = uart_port_getc(&a->uart[UART_ID_3]);
        if (byte != -1)
            return byte;
    }
    return uart_port_getc(&a->uart[UART_ID_2]);
}
static void rm_com0_message(void *c, const uint8_t *d, size_t n) { app_com0_message(c, d, n); }
static void rm_com0_trace_rx(void *c, const uint8_t *d, size_t n) { app_com_trace(c, 0, 'R', d, n); }
static void rm_flush(void *c)
{
    struct app *a = c;

    if (com2_mirrors_com0(a))
        uart_port_flush(&a->uart[UART_ID_3]);
    uart_port_flush(&a->uart[UART_ID_2]);
}
/* The peer announcement writes "COM2 mode" in the live settings and, on a mode 10/14 radio, sets up the COM2 function
 * (mode, COM2 terminator, no RTS/CTS). */
static void rm_com2_mode(void *c, uint8_t mode, bool apply_function)
{
    struct app *a = c;

    settings_set_number(&a->settings, SETTING_COM2_MODE, mode);
    if (apply_function)
        app_com_function_set(a, 2, mode, num8(a, SETTING_COM2_TERMINATOR), 0);
}

/* ---- COM pollers COM1, COM2, COM3 (panel only): bindings of serial/com_pollers ---- */

static struct uart_port *poll_uart(struct app *a, unsigned port) { return &a->uart[port == 1 ? UART_ID_0 : UART_ID_3]; }

static int cp_get_byte(void *c, unsigned port)
{
    struct app *a = c;

    return port == 3 ? com3_fifo_pop_from_host(&a->com3) : uart_port_getc(poll_uart(a, port));
}

static bool cp_idle_gap(void *c, unsigned port) { return uart_port_idle_latch(poll_uart(c, port)); }

static void cp_udp_send(void *c, const uint8_t *d, size_t n, uint8_t hdr, uint8_t type)
{
    (void)radioctrl_send(&((struct app *)c)->radio.rc, d, n, (enum radioctrl_hdr)hdr, type);
}

static void cp_switch_send(void *c, const uint8_t *d, size_t n) { (void)radioctrl_switch_send(&((struct app *)c)->radio.rc, d, n, RC_HDR_RAW); }

static bool cp_trace_wanted(void *c, unsigned port)
{
    const struct app *a = c;

    return com_debug_wants_trace(&a->com_debug, port, a->debug_level);
}

static void cp_trace(void *c, unsigned port, const uint8_t *d, size_t n) { app_com_trace(c, port, 'R', d, n); }
static void cp_forward(void *c, unsigned port, const uint8_t *d, size_t n) { app_com_forward(c, port, d, n); }
static void cp_winkeyer_byte(void *c, unsigned port, uint8_t b) { app_winkeyer_take_rx(c, port, b); }
static void cp_radio_message(void *c, const uint8_t *d, size_t n) { app_com0_message(c, d, n); }
static void cp_rts_raise(void *c) { const struct app *a = c; a->hw->gpio.write(a->hw->gpio.ctx, RC_PIN_RTS0, true); }
static bool cp_rts_input(void *c) { const struct app *a = c; return a->hw->gpio.read_extra(a->hw->gpio.ctx, RADIO_MODES_PIN_P125); }

/* The board revision picks the pin. */
static bool cp_cts_input(void *c)
{
    const struct app *a = c;

    return a->hw->gpio.read_extra(a->hw->gpio.ctx, a->hw_rev <= CTS_PIN_REV_LAST_P209 ? RADIO_MODES_PIN_P209 : RADIO_MODES_PIN_P428);
}

static void cp_cat_reply_seen(void *c) { radio_modes_cat_reply_seen(&((struct app *)c)->radio); }

static void com_pollers_bind(struct app *a)
{
    static const struct com_poll_hal hal = {.get_byte = cp_get_byte, .idle_gap = cp_idle_gap,
        .call_active = wk_call_active, .udp_send = cp_udp_send, .switch_send = cp_switch_send, .trace_wanted = cp_trace_wanted,
        .trace = cp_trace, .forward = cp_forward, .radio_message = cp_radio_message, .winkeyer_byte = cp_winkeyer_byte,
        .rts_raise = cp_rts_raise, .rts_input = cp_rts_input, .cts_input = cp_cts_input, .cat_reply_seen = cp_cat_reply_seen,
        .log = app_log_hook};

    com_pollers_init(&a->com_pollers, &hal, a);
}

/* USB flow control on COM3 while its function reads the port (com3_fifo_set_flow_control). */
static bool com3_reads_the_port(uint8_t mode) { return mode == COM_FUNCTION_WINKEYER || mode == COM_FUNCTION_COM3_PACKET; }

/* COM function setup (port, mode, terminator, rts/cts): the app keeps the values for the radio modes and hands them to the pollers. */
void app_com_function_set(struct app *a, unsigned port, uint8_t mode, uint8_t terminator, uint8_t rts_cts)
{
    if (port < 1 || port > 3)
        return;
    a->com_function[port - 1] = (struct app_com_function){mode, terminator, rts_cts};
    com_pollers_configure(&a->com_pollers, port, mode, terminator, rts_cts != 0);
    if (port == 3)
        com3_fifo_set_flow_control(&a->com3, com3_reads_the_port(mode));
}

void app_serial_poll(struct app *a)
{
    a->com_pollers.env.control_panel = control_panel(a);
    a->com_pollers.env.report_when_inactive = settings_report_when_inactive(&a->settings);
    com_pollers_poll(&a->com_pollers);
}

/* UART0's console blocking flag. */
static void cd_console_blocking(void *c, bool blocking) { ((struct app *)c)->uart[UART_ID_0].console_blocking = blocking; }

/* ---- boot ---- */

static void com3_lock(void *c) { const struct app *a = c; a->hw->serial.com3_lock(a->hw->serial.ctx); }
static void com3_unlock(void *c) { const struct app *a = c; a->hw->serial.com3_unlock(a->hw->serial.ctx); }
static void com3_kick(void *c) { const struct app *a = c; a->hw->serial.com3_kick_host_tx(a->hw->serial.ctx); }

/* Open one UART. UART0 may still be draining the console ring; the app idles until it is free. */
void app_serial_open_uart(struct app *a, enum uart_id id, uint32_t baud, uint8_t data, uint8_t stop, uint8_t parity)
{
    struct uart_open_plan plan;
    enum uart_open_result r;

    while ((r = uart_port_open(&a->uart[id], baud, data, stop, parity, &plan)) == UART_OPEN_BUSY)
        a->hw->system.idle(a->hw->system.ctx);
    if (r == UART_OPEN_HW)
        a->hw->serial.program(a->hw->serial.ctx, id, &plan);
}

/* main() step 10: COM function setup before the boot banner. */
void app_serial_boot_functions(struct app *a)
{
    app_com_function_set(a, 1, num8(a, SETTING_UART0_MODE), num8(a, SETTING_UART0_TERMINATOR), num8(a, SETTING_UART0_RTS_CTS));
    app_com_function_set(a, 2, num8(a, SETTING_COM2_MODE), num8(a, SETTING_COM2_TERMINATOR), 0);
    app_com_function_set(a, 3, num8(a, SETTING_COM3_MODE), 0, 0);
}

/* main() steps 11-14: UARTs and COM3 FIFO after the boot banner and port numbers. */
void app_serial_boot_uarts(struct app *a)
{
    struct com3_fifo_hal fifo_hal = {a, com3_lock, com3_unlock, com3_kick};

    a->uart[UART_ID_2].char_timeout_ms = num8(a, SETTING_UART2_TIMEOUT);
    app_serial_open_uart(a, UART_ID_2, num16(a, SETTING_UART2_BAUD_RATE), num8(a, SETTING_UART2_DATA_BITS),
                         num8(a, SETTING_UART2_STOP_BITS), num8(a, SETTING_UART2_PARITY));
    if (a->hw_rev > 3)
        app_serial_open_uart(a, UART_ID_3, num16(a, SETTING_COM2_BAUD_RATE), num8(a, SETTING_COM2_DATA_BITS),
                             num8(a, SETTING_COM2_STOP_BITS), num8(a, SETTING_COM2_PARITY));
    if (num8(a, SETTING_UART0_MODE) != 0)
        app_serial_open_uart(a, UART_ID_0, num16(a, SETTING_UART0_BAUD_RATE), num8(a, SETTING_UART0_DATA_BITS),
                             num8(a, SETTING_UART0_STOP_BITS), num8(a, SETTING_UART0_PARITY));
    com3_fifo_init(&a->com3, &fifo_hal, control_panel(a));
    com3_fifo_set_flow_control(&a->com3, com3_reads_the_port(a->com_function[2].mode));
}

/* The serial entries of the radio control and radio mode HAL tables; boot_radio fills the rest. */
void app_serial_radio_hal(struct radioctrl_hal *rc, struct radio_modes_hal *rm)
{
    rc->com_write = rc_com_write;
    rc->radio_tx_begin = rc_tx_begin;
    rc->radio_tx_byte = rc_tx_byte;
    rc->radio_tx_end = rc_tx_end;
    rm->com0_read = rm_com0_read;
    rm->com0_message = rm_com0_message;
    rm->com0_trace_rx = rm_com0_trace_rx;
    rm->com0_flush_rx = rm_flush;
    rm->com2_mode_set = rm_com2_mode;
}

/* app_init: the COM trace switches and the COM pollers. */
void app_serial_bind(struct app *a)
{
    com_debug_init(&a->com_debug, &(const struct com_debug_hal){.ctx = a, .set_console_blocking = cd_console_blocking});
    com_pollers_bind(a);
}
