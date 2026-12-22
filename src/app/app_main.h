/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Composition root of the RRC-1258 firmware: main() and the main-loop step.
 * One `struct app` owns every module instance and wires them through the single platform interface
 * (platform_hal.h). No globals.
 *
 *   app_init()      memory only, no hardware: what the startup code's .data/.bss setup gives the firmware
 *   app_boot()      main() up to the superloop (hardware, settings, then every module in boot order)
 *   app_poll()      one pass of the main-loop step (app_run calls it twice per iteration)
 *   app_tick_1ms()  TIMER2 interrupt
 *   app_udp_rx()    datagram for one of the sockets the app opened
 *   app_run()       app_boot() then app_poll() forever, for ports without their own main loop */
#ifndef RRC_APP_MAIN_H
#define RRC_APP_MAIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hal/platform_hal.h"
#include "app/loop_timing.h"
#include "app/scheduler.h"
#include "app/app_ping.h"
#include "app/app_sntp.h"
#include "app/app_stun.h"
#include "app/app_udp_test.h"
#include "app/status_led.h"
#include "util/log_line.h"
#include "audio/audio_coding.h"
#include "audio/audio_control.h"
#include "audio/audio_mixer.h"
#include "io/spi_flash.h"
#include "io/timers.h"
#include "io/ext_io.h"
#include "keyer/baudot.h"
#include "keyer/cw_keyer.h"
#include "net/discovery.h"
#include "net/ethernet_phy.h"
#include "radio/radio_modes.h"
#include "rtp/rtp.h"
#include "serial/com3_fifo.h"
#include "serial/com_debug.h"
#include "serial/com_pollers.h"
#include "serial/uart_com.h"
#include "winkeyer/winkeyer.h"
#include "settings/openrrc_options.h"
#include "settings/settings.h"
#include "sip/sip_session.h"

enum {
    APP_ETH_RETRY_FIRST_S = 5,            /* Ethernet start failed at boot: next attempt, then double the time up to the maximum */
    APP_ETH_RETRY_MAX_S = 60,
    APP_WATCHDOG_BOOT_MS = 5000,          /* armed before anything else; re-armed only after a factory-reset hold */
    APP_WATCHDOG_RESET_HOLD_MS = 60000,   /* armed while the factory-reset pin is held */
    APP_FACTORY_RESET_ARM_MS = 15000,     /* hold time until the defaults are written */
    APP_FACTORY_RESET_DONE_MS = 20000,    /* minimum hold time before the restart */
    APP_FACTORY_RESET_RESTART_MS = 1000,
    APP_LED_STEP_MS = 100,
    APP_SUPPLY_EXTERNAL_MIN = 0x271,      /* supply reading: below = USB power */
    APP_COM_BAUD_CONSOLE = 38400,         /* UART0 before the settings are read */
    APP_SIP_RX_MAX = 1472,
    APP_WINKEYER_LINE_MAX = 96            /* WinKeyer debug text gathered into lines; longer text is split */
};

enum app_boot_result {
    APP_BOOT_OK = 0,
    APP_BOOT_FACTORY_RESET_DONE   /* defaults written, restart requested through the platform */
};

/* Entries of the 100 ms LED patterns chosen at boot. */
enum { APP_LED_EXTERNAL_POWER = 0x00ff, APP_LED_USB_POWER = 0x3333 };

struct app_service_slot {
    struct app *app;
    enum app_service service;
};

/* Result of the COM function setup (port, mode, terminator, rts_cts): which settings the radio
 * modes' serial pass-through reads. */
struct app_com_function {
    uint8_t mode;
    uint8_t terminator;
    uint8_t rts_cts;
};

/* Ring storage of the three UARTs in use (UART1 is not used): sized per port, see uart_port_init(). */
struct app_uart_rings {
    uint8_t com1_rx[UART_RX_MAX], com1_tx[UART_TX_MAX];       /* UART0 */
    uint8_t com0_rx[UART_RX_MAX], com0_tx[UART_COM_TX_MAX];   /* UART2 */
    uint8_t com2_rx[UART_RX_MAX], com2_tx[UART_COM_TX_MAX];   /* UART3 */
};

struct app {
    const struct platform_hal *hw;

    /* --- board facts --- */
    uint8_t hw_rev;                 /* 0 = unreadable */
    bool keyer_pin;
    bool hw_test_mode;              /* the console's hardware test menu is running */
    bool settings_valid;
    bool identity_changed;          /* the next settings save also writes the backup record and trusts identity edits (console sys menu &, USB identity write) */
    uint8_t debug_level;            /* changed by the console */
    struct settings settings;
    struct app_com_function com_function[3];   /* COM1, COM2, COM3 payload-handling setup */
    struct com_pollers com_pollers;            /* the receive side of those functions */

    /* --- timing --- */
    struct ms_timers timers;
    struct scheduler sched;
    struct loop_timing loop;        /* OpenRRC: main-loop step times from the trace points (audio menu r, c clears) */
    struct status_led led;
    uint32_t uptime_s;
    uint32_t uptime_ms;             /* OpenRRC: log time stamps; counted by app_tick_1ms */
    uint8_t web_toggle_wait_s;      /* set to 3 by the status page Connect/Disconnect, counted down each second */
    struct app_service_slot service[APP_SERVICE_COUNT];

    /* --- serial and storage --- */
    struct uart_port uart[UART_ID_COUNT];
    struct app_uart_rings uart_rings;
    struct spi_flash flash;
    struct com3_fifo com3;
    struct baudot baudot;
    struct ext_io ext;

    /* --- network --- */
    struct eth_phy eth;
    bool eth_running;
    uint8_t eth_retry_wait_s;       /* OpenRRC: seconds until the next Ethernet start attempt, 0 = none planned */
    uint8_t eth_retry_interval_s;
    bool link_up_seen;              /* previous pass saw the link up */
    bool link_started;              /* 1 s slot 10 already started the listeners */
    bool resolving_dns;             /* re-entrancy guard for blocking sip_resolve */
    bool sip_receiving;             /* a SIP datagram is being handled (it may run the main loop: the settle wait) */
    uint32_t sip_nonce_key;         /* 0 = not drawn yet; see caller_nonce */
    uint8_t local_ip[4];
    struct platform_net_params net_params;
    struct discovery discovery;
    struct app_stun stun;           /* NAT test */
    /* Ports the SIP and SDP builders advertise: copied from the settings once per boot (main, before the loop), replaced only by a
     * successful STUN test. Later edits of the settings do not change them. */
    uint16_t sip_local_port;        /* Via, From, Contact */
    uint16_t rtp_audio_port;        /* SDP m=audio */
    uint16_t radio_data_port;       /* SDP m=data */
    struct app_udp_test udp_test;   /* console sys menu 'a' / 'b' */
    struct app_sntp sntp;           /* clock from the network */
    struct app_ping ping;           /* ICMP echo watchdog */

    /* --- call and audio --- */
    struct sip_session sip;
    struct call_history calls;      /* OpenRRC: call history for the status page, kept by app_poll */
    char sip_own_host[SIP_HOST_MAX + 1];     /* empty after boot */
    char sip_user[SIP_USER_MAX + 1];
    char sip_text[SIP_MSG_TEXT_MAX + 1];     /* serialiser scratch */
    char sip_rx[SIP_MSG_TEXT_MAX + 1];       /* NUL-terminated copy of the received datagram */
    struct rtp rtp;
    struct rtp_env rtp_env;
    bool rtp_mute_override;         /* mode 20 controller request, RAM only; a new call clears it */
    struct audio_coding coding;
    struct audio_mixer mixer;
    struct i2s_audio_io i2s;
    struct audio_control audio;
    uint8_t audio_quality;          /* "Audio quality" index in effect */

    /* --- radio --- */
    struct radio_modes radio;
    struct cw_keyer keyer;     /* paddle keyer / Morse player (control panel), key replay (radio site) */
    bool keyer_block_applied;  /* the boot copied the settings' keyer block (app_keyer_apply_settings) */
    struct winkeyer winkeyer;       /* WinKeyer host protocol on the COM ports set to function 8 */

    /* --- console debug menu toggles (all off at power-up) --- */
    struct com_debug com_debug;     /* COMx hex / ASCII trace and time stamp switches */
    bool debug2;                    /* SIP message and RTP packet traces */
    bool icom_mic_debug;            /* TIMER0 pulse link "rx:" / "tx:" traces */
    bool mode10_debug;              /* modes 10 / 18 poll slowly */
    bool winkeyer_debug;
    /* WinKeyer text waiting for its line end (app_keyer.c): it goes out a whole line at a time on the droppable trace sink */
    char winkeyer_line[APP_WINKEYER_LINE_MAX];
    uint8_t winkeyer_line_len;

    /* --- OpenRRC's own options (settings/openrrc_options.h), not part of the v2.95 settings --- */
    struct openrrc_options options;
};

/* Fixed power-up state of every module that needs none of the hardware. */
void app_init(struct app *a, const struct platform_hal *hw);

enum app_boot_result app_boot(struct app *a);

void app_poll(struct app *a);

void app_tick_1ms(struct app *a);

/* Datagram on one of the sockets of enum platform_socket. */
void app_udp_rx(struct app *a, enum platform_socket socket, const uint8_t src_ip[4], uint16_t src_port,
                const uint8_t *data, size_t len);

/* UART interrupt: IIR value of UART `id`. */
void app_uart_isr(struct app *a, enum uart_id id, uint8_t iir);

/* Copy the 12 keyer settings into the keyer: outputs off, event queue emptied.
 * Applied at boot on a control panel in a mode other than 0 and 11, and after the console's test preset. */
void app_keyer_apply_settings(struct app *a);

/* An HTTP upload by a logged-in client: an active call is hung up and the radio modes stop placing calls, until
 * app_resume_call or the restart after the update. */
void app_suspend_call(struct app *a);
/* The upload did not install anything: the radio modes may place calls again. */
void app_resume_call(struct app *a);

/* Debug menu toggles that other modules read; the new value is pushed to them. */
enum app_debug_flag { APP_DEBUG_DEBUG2, APP_DEBUG_ICOM_MIC, APP_DEBUG_MODE10, APP_DEBUG_WINKEYER };
/* Send `len` bytes to COM0 as one message (TX bracket, 'T' trace line); nothing for len 0. */
/* Set up the function of COM `port` (1..3) for the radio modes and the pollers. */
void app_com_function_set(struct app *a, unsigned port, uint8_t mode, uint8_t terminator, uint8_t rts_cts);
void app_com0_message(struct app *a, const uint8_t *data, size_t len);

bool app_debug_flag_get(const struct app *a, enum app_debug_flag flag);
void app_debug_flag_set(struct app *a, enum app_debug_flag flag, bool on);
void app_debug_com_trace_set(struct app *a, unsigned port, bool on);

/* Console debug level 0..3: copied into every module that reads it.
 * Callers keep it in range; the console steps it one at a time. */
void app_set_debug_level(struct app *a, uint8_t level);

/* OpenRRC log sink (util/log_line.h): drops a line below the debug level, else prints it with the uptime, subsystem and
 * level in front. app_log_hook is the same as a module log hook (log_fn) with the struct app as context. */
void app_log(const struct app *a, uint8_t tag, const char *text);
void app_log_hook(void *app, uint8_t tag, const char *text);

/* OpenRRC option of program mode 20: CAT filter and pass-through bits (enum modes_d_ts590_pass); mode 18 ignores them. The setter masks unknown bits and takes
 * effect on the next radio-mode pass; it does not write flash. app_options_save writes every option to flash; false
 * when the write failed (for example the read-only flash build). */
uint8_t app_ts590_pass_get(const struct app *a);
void app_ts590_pass_set(struct app *a, uint8_t bits);
/* OpenRRC option (not in v2.95), any program mode, both units: "audio stream off". The RTP link then sends only its keep-alive
 * frame (silence) and drops the peer's audio, while SIP, the data port, radio INFO and PTT flags go on. Like the pass-through
 * bits, the setter does not write flash. */
bool app_audio_off_get(const struct app *a);
void app_audio_off_set(struct app *a, bool off);
/* OpenRRC option (deviation from v2.95), control unit: per-source local sidetone bits (enum openrrc_sidetone_source).
 * Mask unknown bits; takes effect on the next 1 ms keyer tick without writing flash. */
uint8_t app_sidetone_sources_get(const struct app *a);
void app_sidetone_sources_set(struct app *a, uint8_t bits);
/* OpenRRC option (deviation from v2.95), radio unit: the end of a call does not switch the radio off. Offered in the program
 * modes of radio_modes_can_leave_on. The setter takes effect on the next radio-mode pass and does not write flash. */
bool app_leave_radio_on_offered(const struct app *a);
bool app_leave_radio_on_get(const struct app *a);
void app_leave_radio_on_set(struct app *a, bool leave);
bool app_options_save(struct app *a);
/* Hands the RTP receive options (smooth playout, loss concealment, adaptive delay) to the RTP module; they take effect on the next call.
 * Boot calls it after reading the options record. */
void app_rtp_options_apply(struct app *a);
/* The same three options as bits (web settings): set takes effect on the next call and does not write flash. */
enum { APP_RX_SMOOTH = 1, APP_RX_CONCEAL = 2, APP_RX_ADAPT = 4 };
uint8_t app_rx_playout_get(const struct app *a);
void app_rx_playout_set(struct app *a, uint8_t bits);
/* The options as stored in flash now; false (and the defaults in `out`) when there is no valid record. */
bool app_options_read_stored(struct app *a, struct openrrc_options *out);

/* Name of a program mode as the banner prints it ("unknown (n)" in `scratch` from PROGRAM_MODE_COUNT up). */
const char *app_program_mode_name(uint8_t mode, char scratch[16]);

/* Does not return on hardware. */
void app_run(struct app *a);

#endif
