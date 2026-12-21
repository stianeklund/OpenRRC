/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The one header a port (real LPC2387 board, ESP32-S3, host simulation) has to implement.
 * Every capability the composition root (app_main.c) needs from the outside world is listed here,
 * grouped by what it is.
 *
 * Rules for the port:
 *   - `ctx` is passed back verbatim to every callback of the group (one context per platform is fine);
 *   - the callbacks named "rx" in section 4 are the other direction: the port calls app_udp_rx(),
 *     app_tick_1ms() and app_uart_isr() of app_main.h;
 *   - callbacks marked (optional) may be NULL;
 *   - nothing here may block for longer than the routine it replaces would; `idle` is the only
 *     place the app waits, so a port can run its RTOS scheduler there. */
#ifndef RRC_PLATFORM_HAL_H
#define RRC_PLATFORM_HAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "audio/audio_control.h"
#include "audio/audio_mixer.h"
#include "hal/eth_hal.h"
#include "hal/status_led_hal.h"
#include "hal/system_info_data.h"
#include "io/adc.h"
#include "io/ext_io.h"
#include "io/rtc_time.h"
#include "io/spi_flash.h"
#include "radio/radio_modes.h"
#include "radio/radioctrl.h"
#include "serial/uart_com.h"

struct settings; /* only used through pointers; keeps hal free of a dependency on settings */

/* ---- 1. SoC and board ---- */

/* Reset reasons written to battery RAM before a watchdog reset (argument of the delayed reset). */
enum platform_reset_reason {
    PLATFORM_RESET_FACTORY_DEFAULTS = 3,
    PLATFORM_RESET_CW_POT_PROFILE = 0x0e,
};

/* Board setup stages of the pin configuration. */
enum platform_pin_stage {
    PLATFORM_PINS_RESET_DEFAULTS = 0,   /* before the hardware revision is known */
    PLATFORM_PINS_BOARD_SPECIFIC = 1    /* after it is known: revision dependent levels */
};

struct platform_system_hal {
    void *ctx;
    /* Watchdog: one call arms it (timeout in ms, reset on expiry), the other feeds it. */
    void (*watchdog_start)(void *ctx, uint32_t timeout_ms);
    void (*watchdog_feed)(void *ctx);
    /* Reset after `delay_ms`: stores `reason`, then lets the watchdog expire. Does not return on hardware. */
    void (*reset_after)(void *ctx, uint32_t delay_ms, uint8_t reason);
    /* First half of the clock setup: all peripheral clocks off, PLL (CCLK 72 MHz), flash accelerator, vectored interrupt controller. */
    void (*clocks_init)(void *ctx);
    void (*pins_init)(void *ctx, enum platform_pin_stage stage, uint8_t hw_rev);
    /* P1.24 level sampled once, before the pin becomes OUT1; "keyer enabled" for the Mini variant. */
    bool (*keyer_pin_sample)(void *ctx);
    /* P1.28 held low at boot requests a factory reset; P1.29 is the "HW-device" strap printed in the banner. */
    bool (*factory_reset_pin_low)(void *ctx);
    bool (*hw_device_strap)(void *ctx);
    void (*rtc_start)(void *ctx);
    /* TIMER2 at 1 kHz. The port calls app_tick_1ms() from the interrupt. */
    bool (*tick_timer_start)(void *ctx);
    /* SCB_RSID: returns the reset-source flags and clears them (the "Reset source" row of the system report). */
    uint32_t (*reset_source_take)(void *ctx);
    /* Board output set high at boot (the pin depends on the revision). */
    void (*board_output_init)(void *ctx, uint8_t hw_rev);
    /* SPI GPIO expander start-up sequence, five 3-byte writes; MCP23S17-like (assumed). */
    void (*io_expander_init)(void *ctx);
    /* Wait for the next 1 ms tick (or yield). Used by every busy loop that the app keeps. */
    void (*idle)(void *ctx);
    /* Console redirection to UART0. */
    void (*console_attach)(void *ctx);
    /* System log: free-form diagnostic lines from every module. May be NULL. */
    void (*log)(void *ctx, const char *line);
    /* The same sink for text printed in pieces (single characters, partial lines): nothing is appended. May be NULL. */
    void (*print)(void *ctx, const char *text);
    /* Real-time clock. rtc_read returns the calendar fields and whether the clock has been set since power-up
     * (year above 2006); rtc_write stops the clock, loads all eight fields and restarts it. Both may be NULL: no clock. */
    bool (*rtc_read)(void *ctx, struct rtc_time *out);
    void (*rtc_write)(void *ctx, const struct rtc_time *time);
    /* The numbers of the system report that opens the boot banner. May be NULL: the banner then starts at "HW-device". */
    void (*system_info)(void *ctx, struct system_info_data *out);
    /* OpenRRC diagnostic, not in v2.95 (optional, NULL = off). `trace` records the main-loop step about to run
     * (APP_TRACE_* below) where it survives a reset; `reset_trace` returns what the previous run left (false: nothing
     * valid) and clears the abort fields. A step with no abort before an unplanned reset is the step that starved the
     * watchdog. */
    void (*trace)(void *ctx, uint16_t where);
    bool (*reset_trace)(void *ctx, uint16_t *where, uint32_t *abort_kind, uint32_t *abort_pc);
    /* COMx trace lines of the debug menu: printed like log lines, but only when the console takes the whole line without
     * waiting; dropped and counted otherwise (OpenRRC change, see console_actions_trace). May be NULL: they go to log. */
    void (*trace_line)(void *ctx, const char *line);
};

/* Main-loop trace points: 0x01xx loop steps, 0x02ii per-ms slot i, 0x03ii 10 ms step i, 0x04ii 100 ms step i,
 * 0x05ii 1 s step i, 0x0600 minute task. */
enum {
    APP_TRACE_RADIO_POLL = 0x0101, APP_TRACE_KEYER_POLL = 0x0102, APP_TRACE_NET_POLL = 0x0103, APP_TRACE_RTP_SEND = 0x0104,
    APP_TRACE_USB_POLL = 0x0105, APP_TRACE_WEB_POLL = 0x0106, APP_TRACE_PER_MS = 0x0200, APP_TRACE_GROUP = 0x0300, APP_TRACE_MINUTE = 0x0600
};

/* ---- 2. Persistent store ---- */

struct platform_store_hal {
    void *ctx;
    /* Select the profile, read the settings block from SPI flash, verify and repair it.
     * Returns false when no valid block exists ("setup load error"); `out` then holds defaults for the caller to use. */
    bool (*settings_load)(void *ctx, struct settings *out);
    /* Write the sealed block back (discovery Config, web form). false: flash write failed. */
    bool (*settings_save)(void *ctx, const struct settings *s);
    /* The same save, with the backup record written too (the identity-changed flag set). Optional. */
    bool (*settings_save_backup)(void *ctx, const struct settings *s);
    /* Factory-reset path: write defaults for (device_type, program_mode) and erase the
     * stored profiles (flash sectors 0x101000.., 0x102000..0x116000, 0x160000..0x16a000). */
    void (*factory_reset)(void *ctx, uint8_t device_type, uint8_t program_mode);
    /* Console sys menu c/d: defaults for (device_type, program_mode) written into `live` and saved to the active profile.
     * Other profiles stay. Optional. false: flash write failed. */
    bool (*defaults_to_live)(void *ctx, struct settings *live, uint8_t device_type, uint8_t program_mode);
    /* Console sys menu p: makes `profile` (0..5) the selected one and loads it into `live`. Optional. false: flash error. */
    bool (*select_profile)(void *ctx, struct settings *live, uint8_t profile);
};

/* ---- 3. Serial ports ---- */

struct platform_serial_hal {
    void *ctx;
    /* Program the line registers of a UART after uart_port_open() returned UART_OPEN_HW. */
    void (*program)(void *ctx, enum uart_id id, const struct uart_open_plan *plan);
    /* COM0 TXD pin function switch. */
    void (*com0_txd_function)(void *ctx, bool uart_function);
    /* COM3 (USB CDC to FSK) ring protection against the USB interrupt, and the host transmit kick. */
    void (*com3_lock)(void *ctx);
    void (*com3_unlock)(void *ctx);
    void (*com3_kick_host_tx)(void *ctx);
};

/* ---- 4. Network ---- */

enum platform_socket {
    PLATFORM_SOCKET_SIP = 0,
    PLATFORM_SOCKET_RTP,
    PLATFORM_SOCKET_RADIO,        /* control channel (CMDPort) */
    PLATFORM_SOCKET_ANTENNA_SWITCH,
    PLATFORM_SOCKET_DISCOVERY,
    PLATFORM_SOCKET_STUN,         /* bound to the unit address and the port under test; must win over a SIP/RTP/CMD socket on the same port */
    PLATFORM_SOCKET_UDP_TEST_RECEIVE,   /* console sys menu 'b': prints what it receives */
    PLATFORM_SOCKET_UDP_TEST_SEND,      /* console sys menu 'a': one ephemeral local port per run */
    PLATFORM_SOCKET_SNTP,               /* UDP port 123 */
    PLATFORM_SOCKET_PING,               /* raw ICMP endpoint, not UDP: open ignores the port, send ignores the port and takes an ICMP message
                                         * without IP header, a received datagram is the whole IPv4 packet and src_port is 0 */
    PLATFORM_SOCKET_COUNT
};

/* Parameters of the network start. Addresses are network byte order as stored in the settings. */
struct platform_net_params {
    uint8_t mac[6];
    uint8_t ip[4];
    uint8_t netmask[4];
    uint8_t gateway[4];
    uint8_t dns[4];
    bool dhcp;
    uint8_t eth_mode;         /* "ethT": enum eth_mode */
    uint8_t ip_interface;     /* 0x4c3 */
};

/* What the interface actually uses: with DHCP the lease, otherwise the configured values. `dns_leased` is true
 * when `dns` is the server the DHCP offer carried and not the configured fallback. */
struct platform_net_lease {
    uint8_t netmask[4];
    uint8_t gateway[4];
    uint8_t dns[4];
    bool dns_leased;
};

/* Events of the TCP transport. A connection is an int handle (>= 0) issued by tcp_new or by an accept; handles of closed or failed
 * connections are reused, so a consumer must forget a handle once it has closed it or received `err`. Every callback runs in the
 * main loop (inside the stack's input or timer call), never from an interrupt, and may call the tcp_* members below. Errors are
 * the stack's (negative values, 0 = ok). */
struct platform_tcp_events {
    void *ctx;
    /* A connection arrived on `listener`. Return 0 to keep it; nonzero refuses it (the stack resets it). The handler may also
     * close `conn` itself (and then must return nonzero); it must not abort it (lwIP 1.2 aborts a refused connection itself). */
    int (*accept)(void *ctx, int listener, int conn);
    /* Bytes of a connection; the stack's receive window is reopened as soon as the callback returns, so copy what is kept.
     * One call per received segment. len == 0: the peer closed its side (the application still has to close). */
    void (*recv)(void *ctx, int conn, const uint8_t *data, size_t len);
    void (*sent)(void *ctx, int conn, size_t acked);    /* `acked` bytes of earlier writes were acknowledged */
    void (*err)(void *ctx, int conn, int err);          /* the connection is gone (reset, timeout, abort by peer) */
    void (*connected)(void *ctx, int conn, int err);    /* outgoing connection established */
    void (*poll)(void *ctx, int conn);                  /* periodic (about every 500 ms) per connection */
};

struct platform_net_hal {
    void *ctx;
    /* lwIP stack and netif creation with the given parameters. */
    void (*stack_init)(void *ctx, const struct platform_net_params *params);
    /* ENET_REF_CLK check of the network start (P1.15 toggling). false: the board has no running PHY clock. */
    bool (*ref_clock_running)(void *ctx);
    /* Start DHCP or install the static address on the netif after the EMAC is up. */
    void (*netif_configure)(void *ctx, const struct platform_net_params *params);
    bool (*link_up)(void *ctx);                 /* interface up and addressed */
    bool (*local_address)(void *ctx, uint8_t ip[4]);
    /* Per main-loop pass: move received frames into the stack, run its timers. */
    void (*poll)(void *ctx);

    /* UDP sockets. open binds `local_port` on any address; the port calls app_udp_rx() for each datagram. */
    bool (*udp_open)(void *ctx, enum platform_socket s, uint16_t local_port, uint8_t tos);
    void (*udp_close)(void *ctx, enum platform_socket s);
    bool (*udp_send)(void *ctx, enum platform_socket s, const uint8_t ip[4], uint16_t port,
                     const uint8_t *data, size_t len);
    bool (*udp_broadcast)(void *ctx, enum platform_socket s, const uint8_t *data, size_t len, uint16_t port);
    /* DNS: start a lookup, then poll for the result. */
    void (*dns_request)(void *ctx, const char *host);
    bool (*dns_result)(void *ctx, uint8_t ip[4]);

    /* TCP, shaped like lwIP's raw API with int handles. Without a stack: tcp_new/tcp_bind_listen/
     * tcp_connect/tcp_write fail (-1), tcp_close answers 0, tcp_send_space 0. Install the sink before the first tcp_new. */
    void (*tcp_set_events)(void *ctx, const struct platform_tcp_events *events);
    int (*tcp_new)(void *ctx);                                   /* handle, -1 = no pcb */
    int (*tcp_bind_listen)(void *ctx, int pcb, uint16_t port);   /* any address; 0 = ok, the handle then is the listener; else the pcb stays */
    int (*tcp_connect)(void *ctx, int pcb, const uint8_t ip[4], uint16_t port);   /* 0 = started, then `connected` */
    int (*tcp_write)(void *ctx, int pcb, const uint8_t *data, size_t len);        /* copied; 0 = queued (the stack may send at once) */
    void (*tcp_output)(void *ctx, int pcb);                      /* send what is queued now */
    int (*tcp_close)(void *ctx, int pcb);                        /* 0 = closing (queued data still goes out), handle released; else retry */
    void (*tcp_abort)(void *ctx, int pcb);                       /* reset now, handle released */
    size_t (*tcp_send_space)(void *ctx, int pcb);                    /* free send buffer in bytes */

    /* Mask, gateway and DNS server in use. Optional (NULL or false: not known, callers fall back to the configured values). */
    bool (*lease)(void *ctx, struct platform_net_lease *out);
    /* Multi-host DNS state. Optional (NULL: fall back to dns_result). */
    bool (*dns_idle)(void *ctx);
    bool (*dns_lookup)(void *ctx, const char *host, uint8_t ip[4]);
    /* Optional. Wi-Fi module bring-up (reset pulse, resident probe on board revision <= 6, ping); prints its own
     * console lines. True when a module is ready. */
    bool (*wifi_start)(void *ctx);
};

/* ---- 5. GPIO used by the radio modules ---- */

struct platform_gpio_hal {
    void *ctx;
    void (*write)(void *ctx, enum radioctrl_pin pin, bool level);
    bool (*read)(void *ctx, enum radioctrl_pin pin);
    /* Pins named by radio_modes_pin (P0.11 COM0 RXD level, P1.25). */
    bool (*read_extra)(void *ctx, enum radio_modes_pin pin);
    void (*write_extra)(void *ctx, enum radio_modes_pin pin, bool level);
    /* Port 1 direction word 0x47f80000 for a radio-side unit. */
    void (*configure_radio_outputs)(void *ctx);
    /* Optional: electrical level of any port pin, for the console hwtest `7` report (P1.27, P0.20). NULL reads 0. */
    bool (*read_port_pin)(void *ctx, uint8_t port, uint8_t bit);
};

/* ---- 6. Audio ---- */

struct platform_audio_hal {
    void *ctx;
    struct audio_control_hal control;   /* codec registers, tone voices */
    struct audio_mixer_hal mixer;       /* speech ring, tone mixing */
    struct i2s_audio_hal i2s;           /* I2S FIFO and interrupt steps */
    void (*speaker_mute)(void *ctx, bool mute);
    /* Block (true) or restore (false) the I2S interrupt around state it shares with the audio tick; sections nest. Optional. */
    void (*irq_mask)(void *ctx, bool masked);
};

/* ---- 7. Services outside this composition ---- */

/* Scheduler slots and loop steps whose module is not part of src/ yet.
 * The port (or a later module) implements them; the app only fixes when they run. */
enum app_service {
    APP_SERVICE_USB_SOF,            /* per-ms */
    APP_SERVICE_CONSOLE,            /* 10 ms slot 0: console menu */
    APP_SERVICE_SIP_AUDIO_NOTICE,   /* 10 ms slot 4: SIP notices to tones/LEDs */
    APP_SERVICE_TELNET_10MS,        /* 10 ms slot 5 */
    APP_SERVICE_NET_100MS,          /* 100 ms slot 1 */
    APP_SERVICE_DNS,                /* 100 ms slot 4 */
    APP_SERVICE_STUN,               /* 100 ms slot 5 */
    APP_SERVICE_TCP_100MS,          /* 100 ms slot 7: TCP router tick */
    APP_SERVICE_USB_100MS,          /* 100 ms slot 8: USB device and HID tick */
    APP_SERVICE_NET_1S,             /* 1 s slot 2: network second tick */
    APP_SERVICE_SNTP,               /* 1 s slot 3 */
    APP_SERVICE_DIAG,               /* 1 s slot 4 */
    APP_SERVICE_FLASH_UPDATE,       /* 1 s slot 8: update countdown */
    APP_SERVICE_LINK_UP,            /* 1 s slot 10 on link up: telnet listener, web listener, STUN endpoints */
    APP_SERVICE_DYNDNS,             /* 1 s slot 11: DynDNS */
    APP_SERVICE_PING,               /* 1 s slot 12 */
    APP_SERVICE_USB_INIT,           /* USB clock, interrupt, descriptors; runs at boot (and on the factory-reset path) */
    APP_SERVICE_LINK_EDGE,          /* run once on every link-down to link-up edge, before APP_SERVICE_MINUTE */
    APP_SERVICE_MINUTE,             /* minute task; also run once on every link-up edge */
    APP_SERVICE_USB_POLL,           /* loop step when USB is active */
    APP_SERVICE_KEYER_POLL,         /* loop steps (other modules' pollers) */
    APP_SERVICE_WEB_POLL,           /* loop step: one web response piece */
    APP_SERVICE_COUNT
};

struct platform_services_hal {
    void *ctx;
    void (*run)(void *ctx, enum app_service service);
    /* Boot-time configuration of services outside the composition. */
    void (*usb_cdc_register_ports)(void *ctx);
    /* CW pot profile selection needs the settings-store profile accessors. */
    uint8_t (*stored_profile)(void *ctx, bool *valid);
    void (*store_profile)(void *ctx, uint8_t profile);
    void (*profile_leds)(void *ctx, uint8_t profile);
};

/* ---- 8. Radio-side extras (everything the modes need that no module in src/ provides) ---- */

struct platform_radio_hal {
    void *ctx;
    bool (*ptt_input)(void *ctx);                    /* USB RTS PTT latch: third term of the PTT request */
    bool (*fsk_active)(void *ctx);                   /* PTT shadow (manual command and USB-COMFSK RTS) */
    bool (*usb_cw)(void *ctx);                       /* "USB DTR as CW" enabled and DTR asserted (keyer input) */
    /* TIMER0 pulse link (mode 9 and 13): replay symbols, send a PTT frame, arm capture. */
    void (*pulse_play)(void *ctx, const uint8_t *symbols, size_t count, uint8_t extra_replays);
    void (*pulse_ptt_frame)(void *ctx, bool on);
    void (*pulse_capture_init)(void *ctx);
    void (*pulse_trace)(void *ctx, bool on, void (*print)(void *ctx, const char *text), void *print_ctx);   /* "rx:" / "tx:" lines */
    /* radioctrl_hal members that belong to the mute-sequence module. */
    bool (*mute_sequence_take)(void *ctx, const uint8_t **data, size_t *len);
    void (*mute_sequence_clear)(void *ctx);          /* drop a captured frame */
};

/* ---- the aggregate ---- */

struct platform_hal {
    struct platform_system_hal system;
    struct platform_store_hal store;
    struct platform_serial_hal serial;
    struct uart_hal uart[UART_ID_COUNT];     /* register access of each UART; UART1 is unused */
    struct spi_flash_hal flash;
    struct adc_hal adc;
    /* External interrupt inputs IN0..IN2 and the DTMF decoder; `send_inputs` is supplied by the app. */
    struct ext_io_hal ext_io;
    struct status_led_hal led;
    struct eth_hal eth;
    struct platform_net_hal net;
    struct platform_gpio_hal gpio;
    struct platform_audio_hal audio;
    struct platform_services_hal services;
    struct platform_radio_hal radio;
};

#endif
