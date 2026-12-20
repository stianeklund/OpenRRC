/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Private to src/app: what app_main.c and the glue files split out of it (app_serial.c, app_keyer.c, app_sip.c) share.
 * The public interface stays in app_main.h; nothing outside src/app includes this header. Each glue file exposes a few
 * entry points that app_main.c calls at the same place in the boot sequence, the scheduler table or the main loop. */
#ifndef RRC_APP_APP_INTERNAL_H
#define RRC_APP_APP_INTERNAL_H

#include "app/app_main.h"

/* ---- setting accessors ---- */

static inline uint8_t num8(const struct app *a, enum settings_id id)
{
    return (uint8_t)settings_get_number(&a->settings, id);
}

static inline uint16_t num16(const struct app *a, enum settings_id id)
{
    return (uint16_t)settings_get_number(&a->settings, id);
}

static inline bool control_panel(const struct app *a)
{
    return settings_is_control_panel(&a->settings);
}

#define SYS_INFO LOG_TAG(LOG_SYS, LOG_INFO)
#define SYS_ERROR LOG_TAG(LOG_SYS, LOG_ERROR)
#define NET_INFO LOG_TAG(LOG_NET, LOG_INFO)
#define NET_ERROR LOG_TAG(LOG_NET, LOG_ERROR)

static inline void say(const struct app *a, uint8_t tag, const char *text) { app_log(a, tag, text); }

/* A call is up (the radio side of the WinKeyer and the COM pollers ask). */
static inline bool wk_call_active(void *c) { return ((const struct app *)c)->sip.state == SIP_STATE_IN_CALL; }

/* ---- app_serial.c: serial routing, COM pollers, UART bring-up ---- */

/* COMx trace through the console, and trace-and-forward of a block to COM1, COM2 or the COM3 to-host FIFO. */
void app_com_trace(const struct app *a, unsigned port, char dir, const uint8_t *data, size_t len);
void app_com_forward(struct app *a, unsigned port, const uint8_t *data, size_t len);

void app_serial_bind(struct app *a);                  /* app_init: COM trace switches and COM pollers */
void app_serial_boot_functions(struct app *a);        /* main() step 10 */
void app_serial_boot_uarts(struct app *a);            /* main() steps 11-14 */
void app_serial_open_uart(struct app *a, enum uart_id id, uint32_t baud, uint8_t data, uint8_t stop, uint8_t parity);
void app_serial_poll(struct app *a);                  /* the COM pollers' share of app_poll */
void app_serial_radio_hal(struct radioctrl_hal *rc, struct radio_modes_hal *rm);   /* serial entries of boot_radio's tables */

/* ---- app_keyer.c: paddle keyer, WinKeyer, baudot ---- */

void app_keyer_bind(struct app *a);                   /* app_init: WinKeyer engine and paddle keyer */
void app_keyer_boot_baudot(struct app *a);            /* boot_services: baudot output */
void app_keyer_radio_hal(struct radioctrl_hal *rc, struct radio_modes_hal *rm);   /* keyer entries of boot_radio's tables */

/* Scheduler tasks: the 1 ms slots 0 (keyer), 1 (WinKeyer), 2 (baudot) and the 1 s slot 13 (WinKeyer). */
void app_keyer_tick_1ms(void *ctx);
void app_winkeyer_tick_1ms(void *ctx);
void app_baudot_tick_1ms(void *ctx);
void app_winkeyer_tick_1s(void *ctx);

/* A byte received on a COM port set to the WinKeyer function (called from the COM pollers). */
void app_winkeyer_take_rx(struct app *a, unsigned port, int byte);

/* ---- app_sip.c: SIP session glue, the SIP datagram path, the STUN service ---- */

void app_sip_boot(struct app *a);                     /* main() boot_services: SIP session and socket */
void app_sip_receive(struct app *a, const uint8_t src_ip[4], uint16_t src_port, const uint8_t *data, size_t len);
void app_sip_radio_hal(struct radioctrl_hal *rc, struct radio_modes_hal *rm);   /* SIP entries of boot_radio's tables */

/* STUN service: start at the first link-up second, and the 100 ms tick that also writes "Extern IP/Host" and the ports. */
void app_sip_stun_start(struct app *a);
void app_sip_stun_tick(struct app *a);

/* ---- app_main.c ---- */

/* The "Audio quality" index in effect and the coding it selects (SIP and the radio modes both set it). */
void app_apply_audio_quality(struct app *a, int quality);

#endif
