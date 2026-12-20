/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Entry of the LPC2387 port: owns the one `struct app`, the one `struct platform_hal` and the board facts, wires every
 * register-level HAL into them and hands control to app_run(). Called by startup.S after .data/.bss. */
#include <stddef.h>
#include <string.h>

#include "app/app_main.h"
#include "port/lpc2387/port_adc.h"
#include "port/lpc2387/port_audio.h"
#include "port/lpc2387/port_board.h"
#include "port/lpc2387/port_console.h"
#include "port/lpc2387/port_emac.h"
#include "port/lpc2387/port_expander.h"
#include "port/lpc2387/port_extio.h"
#include "port/lpc2387/port_hid.h"
#include "port/lpc2387/port_i2s.h"
#include "port/lpc2387/port_iap.h"
#include "port/lpc2387/port_net.h"
#include "port/lpc2387/port_led.h"
#include "port/lpc2387/port_radio_io.h"
#include "port/lpc2387/port_services.h"
#include "port/lpc2387/port_staging.h"
#include "port/lpc2387/port_spi_flash.h"
#include "port/lpc2387/port_store.h"
#include "port/lpc2387/port_system.h"
#include "port/lpc2387/port_uart.h"
#include "port/lpc2387/port_tcp_services.h"
#include "port/lpc2387/port_usb.h"
#include "port/lpc2387/port_web.h"

static struct app g_app;
static struct platform_hal g_hal;
static struct port_board g_board;
static struct port_uart g_uart_ctx[UART_ID_COUNT];

struct app *port_app(void) { return &g_app; }

static void system_info(void *ctx, struct system_info_data *out)
{
    (void)ctx;
    port_web_system_info(&g_app, out);
}

static void wire_platform(void)
{
    memset(&g_hal, 0, sizeof g_hal);
    port_usb_radio_fill(&g_hal.radio);

    port_system_fill(&g_hal.system, &g_board);
    port_expander_fill(&g_hal.system, &g_board);
    port_net_fill(&g_hal.net, &g_app);
    port_audio_fill(&g_hal.audio, &g_app, &g_board);
    port_console_fill(&g_hal.system, &g_app);
    port_serial_fill(&g_hal.serial);
    port_uart_fill(g_hal.uart, g_uart_ctx);
    port_spi_flash_fill(&g_hal.flash, &g_board);
    port_adc_fill(&g_hal.adc);
    port_extio_fill(&g_hal.ext_io);
    port_led_fill(&g_hal.led, &g_board);
    port_emac_fill(&g_hal.eth);
    port_i2s_fill(&g_hal.audio.i2s);
    port_gpio_fill(&g_hal.gpio);
    port_pulse_fill(&g_hal.radio);
    port_services_fill(&g_hal.services, &g_app);
    port_store_fill(&g_hal.store, &g_app);
    g_hal.system.system_info = system_info;
}

/* Returns only if the application returns (factory reset requested: the watchdog restarts the unit). */
void port_main(void)
{
    wire_platform();
    app_init(&g_app, &g_hal);
#ifdef RRC_SPI_FLASH_READONLY
    spi_flash_set_read_only(&g_app.flash, true);
#endif
    port_staging_init(&g_app);
    port_tcp_services_start(&g_app, &g_hal.net);
    port_usb_setup(&g_app);
    port_hid_setup(&g_app);
    app_run(&g_app);
    for (;;) {
    }
}
