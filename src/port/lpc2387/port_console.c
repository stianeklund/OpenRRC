/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_console.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app/console_actions.h"
#include "system/system_info.h"
#include "port/lpc2387/port_audio.h"
#include "port/lpc2387/port_lwip.h"
#include "port/lpc2387/port_system.h"
#include "port/lpc2387/port_web.h"
#include "util/fmt.h"
#include "util/text_ring.h"

enum {
    WRITE_SPIN_LIMIT = 200000,     /* a byte is dropped when the ring stays full for this many tries (v2.95 waits without limit) */
    FILL_BYTE = 0xaa,
    STACK_SCAN_SKIP = 4            /* the stack scan starts one word above the start of the free area */
};

extern char __rom_end;
extern char __data_start;
extern char __bss_end;
extern char __sys_stack_top;
extern char __svc_stack_top;
extern char __irq_stack_top;
extern void *_sbrk(int increment);

static struct console_actions g_console;
static struct app *g_app;

struct redirect {
    int (*read_key)(void *ctx);
    void (*write)(void *ctx, const uint8_t *data, size_t len);
    size_t (*room)(void *ctx);
    void *ctx;
};
static struct redirect g_redirect;

/* Whether UART0 carries the console, decided when the console is attached (before and after the settings
 * load), not per byte: during the load the live settings hold the image being read (0xff on blank flash), and the
 * firmware still prints its recovery messages there. */
static bool g_uart0_console;

static void latch_uart0_console(void)
{
    g_uart0_console = g_app != NULL && settings_get_number(&g_app->settings, SETTING_UART0_MODE) == 0;
}

static bool uart0_console_enabled(void) { return g_uart0_console; }

/* Console text raised in an interrupt handler (the I2S mixer, the external I/O inputs, the pulse timer, USB class requests)
 * waits here for the main loop. Printing it in the handler meant waiting for a full UART ring with every interrupt masked
 * (a watchdog reset), or calling lwIP and the Telnet session from the IRQ stack, which is too small for that and races the
 * main loop. A line that finds the queue full is dropped and counted; the main loop reports the count. */
enum { IRQ_LINE_MAX = LOG_LINE_PREFIX + 96 + 8 };   /* app_log's longest line, plus room */

static struct text_ring g_irq_text;
static uint16_t g_irq_dropped_seen;
static bool g_irq_draining;

/* Bytes the console's channel takes now without waiting: the free space of the UART0 ring, or what the redirected console
 * (Telnet) reports; a channel that cannot tell (the USB HID terminal) gives SIZE_MAX. */
static size_t console_room(void)
{
    if (g_redirect.write != NULL)
        return g_redirect.room != NULL ? g_redirect.room(g_redirect.ctx) : SIZE_MAX;
    return uart_port_tx_free(&g_app->uart[UART_ID_0]);
}

/* Main loop: prints the queued lines, oldest first, as log lines: a busy console drops them (counted) instead of holding the
 * main loop. Console output can log again (the Telnet writer polls the network); those lines print directly, after the
 * ones already taken. */
static void irq_text_drain(void)
{
    char line[IRQ_LINE_MAX];

    if (g_irq_draining || port_in_interrupt())
        return;
    g_irq_draining = true;
    while (text_ring_get(&g_irq_text, line, sizeof line))
        (void)console_actions_log_line(&g_console, line, console_room());
    const uint16_t dropped = g_irq_text.dropped;
    if (dropped != g_irq_dropped_seen) {
        char text[64];
        (void)fmt_snprintf(text, sizeof text, "%u console lines from interrupts dropped (queue full)",
                           (unsigned)(uint16_t)(dropped - g_irq_dropped_seen));
        g_irq_dropped_seen = dropped;
        app_log(g_app, LOG_TAG(LOG_SYS, LOG_WARN), text);
    }
    g_irq_draining = false;
}

/* True when the caller runs in an interrupt handler: the text was queued and the caller returns. */
static bool irq_text_defer(const char *text)
{
    if (!port_in_interrupt())
        return false;
    (void)text_ring_put(&g_irq_text, text);
    return true;
}

static int io_read_key(void *ctx)
{
    (void)ctx;
    if (g_redirect.read_key != NULL)
        return g_redirect.read_key(g_redirect.ctx);
    if (!uart0_console_enabled())
        return -1;
    return uart_port_getc(&g_app->uart[UART_ID_0]);
}

static void io_write(void *ctx, const uint8_t *data, size_t len)
{
    struct uart_port *uart = &g_app->uart[UART_ID_0];

    (void)ctx;
    if (port_in_interrupt())
        return;   /* last guard: console bytes never wait or reach lwIP in a handler (the text paths queue, see irq_text_defer) */
    if (g_redirect.write != NULL) {
        g_redirect.write(g_redirect.ctx, data, len);
        return;
    }
    if (!uart0_console_enabled())
        return;
    for (size_t i = 0; i < len; ++i) {
        for (unsigned spins = 0; !uart_port_put(uart, data[i]) && spins < WRITE_SPIN_LIMIT; ++spins) {
        }
    }
}

static void io_flush_input(void *ctx)
{
    (void)ctx;
    uart_port_flush(&g_app->uart[UART_ID_0]);
}

/* First byte at or above `p` that no longer holds the boot paint (startup.S fills the free RAM and the IRQ stack with 0xaa). */
static uintptr_t first_touched(uintptr_t p, uintptr_t end)
{
    while (p < end && *(const volatile uint8_t *)p == FILL_BYTE) {
        ++p;
    }
    return p;
}

/* Sys menu key 0. The free area starts at the newlib heap break, which is the end of .bss while
 * nothing has called malloc. */
static size_t io_memory_report(void *ctx, char *out, size_t cap)
{
    const uintptr_t free_start = (uintptr_t)_sbrk(0);
    const uintptr_t sys_top = (uintptr_t)&__sys_stack_top;
    const uintptr_t irq_top = (uintptr_t)&__irq_stack_top;
    const struct system_memory_map m = {
        .rom_end = (uint32_t)(uintptr_t)&__rom_end,
        .ram_start = (uint32_t)(uintptr_t)&__data_start,
        .ram_end = (uint32_t)(uintptr_t)&__bss_end,
        .free_start = (uint32_t)free_start,
        .sys_stack_low = (uint32_t)first_touched(free_start + STACK_SCAN_SKIP, sys_top),
        .sys_stack_top = (uint32_t)sys_top,
        .irq_stack_low = (uint32_t)first_touched((uintptr_t)&__svc_stack_top, irq_top),
        .irq_stack_top = (uint32_t)irq_top,
        .heap_max_block = port_lwip_heap_max_block(),
    };

    size_t n;

    (void)ctx;
    n = system_info_memory_map(&m, out, cap);
#ifdef PORT_LWIP_MEMSTATS
    if (n != 0)
        n += port_lwip_net_memory_report(out + n, cap - n);   /* lwIP high-water lines: measurement builds only */
#endif
    return n;
}

/* Root key v: the system report, from the same numbers as the web Info page. */
static size_t io_system_report(void *ctx, char *out, size_t cap)
{
    struct system_info_data d;

    (void)ctx;
    port_web_system_info(g_app, &d);
    return system_info_console_report(&d, out, cap);
}

#ifdef PORT_OPENRRC_BUILD
#define CONSOLE_BUILD PORT_OPENRRC_BUILD   /* the root page of the console names the build */
#else
#define CONSOLE_BUILD NULL
#endif

static void console_attach(void *ctx)
{
    (void)ctx;
    latch_uart0_console();
    console_actions_attach(&g_console);
}

static void console_log(void *ctx, const char *line)
{
    (void)ctx;
    if (irq_text_defer(line))
        return;
    irq_text_drain();   /* the lines of the handlers came first */
    (void)console_actions_log_line(&g_console, line, console_room());   /* dropped, not waited for, on a flooded console */
}

/* COMx and WinKeyer trace lines: printed only when they fit now (console_room); a channel that cannot tell (the USB HID
 * terminal) has only the guard against nested output. */
static void console_trace_line(void *ctx, const char *line)
{
    (void)ctx;
    if (irq_text_defer(line))
        return;
    irq_text_drain();
    (void)console_actions_trace(&g_console, line, console_room());
}

/* No interrupt handler prints through here today; one that did would get its text printed later as a log line. */
static void console_print(void *ctx, const char *text)
{
    (void)ctx;
    if (irq_text_defer(text))
        return;
    irq_text_drain();
    console_actions_print(&g_console, text);
}

/* A prompt waiting for a key runs the main loop (see console_actions wait_key). */
static void io_main_poll(void *ctx)
{
    (void)ctx;
    app_poll(g_app);
}

void port_console_fill(struct platform_system_hal *hal, struct app *app)
{
    const struct console_io io = { NULL, io_read_key, io_write, io_flush_input, io_memory_report, io_system_report,
                                   io_main_poll, CONSOLE_BUILD };

    g_app = app;
    text_ring_init(&g_irq_text);
    g_irq_dropped_seen = 0;
    console_actions_init(&g_console, app, port_audio(), &io);
    hal->console_attach = console_attach;
    hal->log = console_log;
    hal->print = console_print;
    hal->trace_line = console_trace_line;
}

void port_console_print_serial(const char *text)
{
    if (irq_text_defer(text))
        return;   /* printed later, on the console's current channel */
    const struct redirect saved = g_redirect;
    const bool saved_attached = g_console.attached;

    g_redirect = (struct redirect){ NULL, NULL, NULL, NULL };
    console_actions_set_attached(&g_console, uart0_console_enabled());
    console_actions_print(&g_console, text);
    console_actions_set_attached(&g_console, saved_attached);
    g_redirect = saved;
}

size_t port_console_serial_room(void)
{
    return uart0_console_enabled() ? uart_port_tx_free(&g_app->uart[UART_ID_0]) : SIZE_MAX;
}

void port_console_redirect(int (*read_key)(void *ctx), void (*write)(void *ctx, const uint8_t *data, size_t len),
                           size_t (*room)(void *ctx), void *ctx)
{
    g_redirect = (struct redirect){ read_key, write, room, ctx };
    if (read_key != NULL || write != NULL)
        console_actions_set_attached(&g_console, true);
    else {
        latch_uart0_console();
        console_actions_attach(&g_console);
    }
}

void port_console_poll(void)
{
    irq_text_drain();
    console_actions_poll(&g_console);
}

void port_console_sip_audio_notice(void) { console_actions_sip_audio_notice(&g_console); }

void port_console_log(const char *text)
{
    if (irq_text_defer(text))
        return;
    irq_text_drain();
    console_actions_log(&g_console, text);
}
