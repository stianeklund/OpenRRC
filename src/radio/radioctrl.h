/* SPDX-License-Identifier: GPL-3.0-or-later */
/* radioctrl core: the UDP "control channel" between a control panel and a radio-side
 * unit, plus the plug-in point for the 20 per-program-mode radio modules.
 *
 * Interface for the per-mode modules (written separately):
 *   - provide a `const struct radioctrl_mode_handlers` (poll / periodic / sip_data / ...);
 *   - the application passes a table of 20 of them to radioctrl_select_mode();
 *   - from inside a handler use only the functions declared below and the public
 *     fields of struct radioctrl (config, hal, flags). Everything else is core-internal.
 *
 * No globals: all state lives in struct radioctrl. No OS, no network, no GPIO calls:
 * hardware is reached through struct radioctrl_hal. */
#ifndef RRC_RADIOCTRL_H
#define RRC_RADIOCTRL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "io/ptt_marker.h"
#include "util/log_line.h"

enum { RADIOCTRL_MODE_COUNT = 21 }; /* program modes 0..19 of v2.95 and OpenRRC mode 20 ("Program mode" setting) */

/* ---- sizes, caps and magic bytes ---- */
enum {
    RADIOCTRL_RX_MAX = 0xfc,       /* larger datagrams are dropped ("datagram too long") */
    RADIOCTRL_TX_MAX = 512,        /* host buffer limit of this implementation */
    RADIOCTRL_PAD_MARK = 0xe0,     /* padding header: E0 <total pad length> FF.. */
    RADIOCTRL_CAT_START = 0xfe,    /* CAT frame start (type 0 datagrams: 00 FE <bytes> FD) */
    RADIOCTRL_CAT_END = 0xfd,
    RADIOCTRL_SWITCH_TYPE = 0x65,  /* antenna-switch datagrams start with 'e' */
    RADIOCTRL_MUTE_PATTERN_LEN = PTT_MARKER_LEN,   /* type 7 messages carry a PTT mute marker */
    RADIOCTRL_SIP_PEER_RESOLVE_TTL = 15, /* 100 ms ticks to resolve the radio's DNS name */
    RADIOCTRL_SWITCH_TTL = 60,     /* 100 ms ticks an antenna switch stays "connected" after its last packet */
};

/* First byte of a control-channel datagram. */
enum radioctrl_msg_type {
    RC_MSG_CAT = 0,        /* radio CAT stream, framed FE .. FD (handled by the per-mode rx) */
    RC_MSG_OUTPUTS = 1,    /* OUT1, OUT2, OUT0 levels; also carries the CP's input states back */
    RC_MSG_KEEPALIVE = 2,
    RC_MSG_COM1 = 3,       /* raw bytes to COM1 (or COM2 if COM1 forwarding is off) */
    RC_MSG_RTS0 = 4,       /* RTS_0 pin level */
    RC_MSG_TIMED_A = 5,    /* 8-byte timed event, queued for the keyer (type 5 and 10 share a queue) */
    RC_MSG_COM2 = 6,       /* raw bytes to COM2 */
    RC_MSG_MUTE_SEQ = 7,   /* 47-byte audio-mute marker / timed sequence */
    RC_MSG_KEYER_ASCII = 8,/* keyer ASCII text (remote side only) */
    RC_MSG_FSK = 9,        /* 5-bit codes pushed into the FSK/Baudot ring */
    RC_MSG_TIMED_B = 10,
};

/* Result of radioctrl_dispatch_msg(). */
enum radioctrl_dispatch_result {
    RC_DISPATCH_NOT_CONTROL = 0, /* type 0: not a control message, caller parses the CAT stream */
    RC_DISPATCH_HANDLED = 1,
    RC_DISPATCH_UNKNOWN = 2,     /* unknown type (logged); treated as handled by callers */
    RC_DISPATCH_DROPPED = 3,     /* malformed padding header (implementation deviation) */
};

/* Header kind argument of radioctrl_send(). */
enum radioctrl_hdr {
    RC_HDR_CAT = 0,       /* 00 FE data FD */
    RC_HDR_RAW = 1,       /* 00 data */
    RC_HDR_CAT_DOUBLE = 2,/* 00 FE FE data FD */
    RC_HDR_NONE = 0xff,   /* only meaningful with a nonzero message type: type data */
};

enum radioctrl_com { RC_COM1 = 1, RC_COM2 = 2, RC_COM3 = 3 };

/* Pins the core touches. "Level" is the electrical level (true = high). */
enum radioctrl_pin {
    RC_PIN_OUT0,           /* P0.21 */
    RC_PIN_OUT1,           /* P1.24 */
    RC_PIN_OUT2,           /* P1.23 */
    RC_PIN_RTS0,           /* P2.8 */
    RC_PIN_SENSE_P022,     /* P0.22: input sensed for OUT mode "Connect" on board_rev >= 7 */
    RC_PIN_SENSE_P119,     /* P1.19: same, board_rev < 7 */
    RC_PIN_POWER_P130,     /* P1.30: radio power-on input (control panel) */
    RC_PIN_SENSE_P325,     /* P3.25: 8 V / E+M / power input depending on mode */
    RC_PIN_RADIO_PTT,      /* P3.26: PTT output towards the radio */
    RC_PIN_COUNT
};

enum radioctrl_sock { RC_SOCK_RADIO = 0, RC_SOCK_SWITCH = 1 };

/* Settings used by the core (names from the setup table). */
enum radioctrl_out_mode { /* OUTn mode values, from the setup menu list */
    RC_OUT_IO = 0, RC_OUT_KEYER = 1, RC_OUT_PTT = 2, RC_OUT_CONNECT = 3,
    RC_OUT_ONOFF = 4, RC_OUT_KEYER_PTT = 5, RC_OUT_RTTY = 6, RC_OUT_RTTY_INV = 7,
};

/* "IN0 mode" setting (setup menu list "I/O, Keyer, PTT"). */
enum radioctrl_in0_mode { RC_IN0_IO = 0, RC_IN0_KEYER = 1, RC_IN0_PTT = 2 };

/* IN0 contact as a PTT input (in the 8 V sampler and in the PTT input): "IN0 mode" is PTT and the pin is pulled low. */
bool radioctrl_in0_ptt(uint8_t in0_mode, bool in0_pin_high);

/* PTT request of the local radio side: the sense line P3.25 high, or IN0 acting as PTT, or the keyer/FSK PTT latch. */
bool radioctrl_ptt_request(bool sense_p325_high, uint8_t in0_mode, bool in0_pin_high, bool keyer_latch);

struct radioctrl_config {
    bool control_panel;           /* "Control panel": true = CP unit, false = radio side */
    uint8_t mode;                 /* "Program mode", 0..19 */
    uint16_t cmd_port;            /* "UDP cmd port": local bind port of the control channel */
    uint16_t antenna_switch_port; /* "UDP antenna-switch port" */
    uint16_t min_data_size;       /* "UDP cmd min-data-size": pad datagrams up to this size */
    uint8_t out_mode[3];          /* OUT0..OUT2 mode (enum radioctrl_out_mode) */
    bool out_onoff[3];            /* OUT0..OUT2 on/off */
    uint8_t in0_mode;             /* "IN0 mode", enum radioctrl_in0_mode */
    bool auto_connect;            /* "Auto connect" */
    bool full_duplex;             /* "Full duplex" */
    uint8_t ptt_off_mute_delay;   /* "PTT-off mute delay", x8 ms */
    uint8_t debug_level;          /* console debug level */
    uint8_t com2_mode;            /* "COM2 mode", 9 = logical parallel with COM0 (USB-COMFSK is COM3) */
    bool com1_log;                /* log RTS0 changes below debug level 3 too */
    uint16_t ptt_delay_ms;        /* audio packet length times the packets that PTT is held for */
    bool com1_forward;            /* COM1 accepts type 3 datagrams */
    uint8_t com2_function;        /* COM2 function: 7 = takes type 3, !=0 = takes type 6 */
    uint8_t board_rev;            /* hardware revision byte, >= 7 selects P0.22 for CONNECT_IN */
    char sip_contact[33];         /* "Sip contact (Radio RRC IP/hostname)", control panel only */
};

/* Hardware abstraction. Every function pointer except `log` must be set. */
struct radioctrl_hal {
    void *ctx;
    bool (*network_up)(void *ctx);
    uint8_t (*call_state)(void *ctx);                /* SIP call state, 2 = in call */
    /* Create and bind a socket; the port layer attaches the rx callback for cfg.mode
     * (RC_SOCK_RADIO) or calls radioctrl_switch_receive (RC_SOCK_SWITCH). false = out of memory. */
    bool (*udp_open)(void *ctx, enum radioctrl_sock sock, uint16_t local_port);
    /* Send one datagram on a socket; false = out of buffers (core then requests a reset). */
    bool (*udp_send)(void *ctx, enum radioctrl_sock sock, const uint8_t ip[4], uint16_t port,
                     const uint8_t *data, size_t len);
    void (*gpio_write)(void *ctx, enum radioctrl_pin pin, bool level);
    bool (*gpio_read)(void *ctx, enum radioctrl_pin pin);
    void (*com_write)(void *ctx, enum radioctrl_com com, const uint8_t *data, size_t len);
    /* Bytes towards the radio's CAT serial port. begin/end bracket one logical write. */
    void (*radio_tx_begin)(void *ctx);
    void (*radio_tx_byte)(void *ctx, uint8_t b);
    void (*radio_tx_end)(void *ctx);
    void (*keyer_ascii)(void *ctx, const uint8_t *msg, size_t len);          /* type 8 */
    void (*keyer_timed_event)(void *ctx, const uint8_t ev[8], bool type_b);  /* types 5/10 */
    void (*fsk_push)(void *ctx, uint8_t code5);                              /* type 9 */
    void (*mute_sequence)(void *ctx, const uint8_t *data, size_t len);       /* type 7 payload */
    void (*speaker_mute)(void *ctx, bool mute);
    void (*sip_send_info)(void *ctx, const char *text);   /* SIP INFO "application/radio" body */
    void (*sip_disconnect)(void *ctx);                    /* terminate the call (state machine event 2) */
    void (*resolve_name)(void *ctx, const char *name);    /* start DNS lookup of the sip contact */
    bool (*resolve_result)(void *ctx, uint8_t ip[4]);     /* true once resolved */
    void (*request_reset)(void *ctx, uint32_t delay_ms, uint8_t reason);
    void (*ptt_set)(void *ctx, bool on, bool from_keyer); /* mode dependent PTT drive */
    /* Control panel: take the queued 47-byte mute sequence; true if one was pending. */
    bool (*mute_sequence_take)(void *ctx, const uint8_t **data, size_t *len);
    void (*send_ext_inputs)(void *ctx);                   /* report IN0..IN2 edges (type 1) */
    void (*reset_ext_inputs)(void *ctx);                  /* empty the extra-input queues */
    void (*queue_ext_inputs)(void *ctx);                  /* queue the present pin states (link-up only) */
    void (*mute_sequence_clear)(void *ctx);               /* discard a mute sequence captured before the call (link-up only) */
    void (*configure_outputs)(void *ctx);                 /* radio side: port 1 direction word 0x47f80000 */
    void (*status_led)(void *ctx, uint16_t pattern);      /* 0 off, 0xffff on, 0xf0f blink */
    log_fn log;             /* may be NULL */
};

struct radioctrl;
typedef void (*radioctrl_poll_fn)(struct radioctrl *rc);     /* every main-loop pass */
typedef void (*radioctrl_periodic_fn)(struct radioctrl *rc); /* every 100 ms */
/* SIP INFO radio-data (body type 3), NUL-terminated text such as "EOM1", "8VOn". */
typedef void (*radioctrl_sip_data_fn)(struct radioctrl *rc, const char *body);

/* What a program-mode module plugs in. NULL entries mean "do nothing". */
struct radioctrl_mode_handlers {
    radioctrl_poll_fn poll;
    radioctrl_periodic_fn periodic;
    radioctrl_sip_data_fn sip_data;
    void (*init)(struct radioctrl *rc);  /* extras the mode selection does per mode (optional) */
    void (*tick_10ms)(struct radioctrl *rc);          /* optional, called at the end of radioctrl_tick_10ms */
    void (*on_comm_timeout)(struct radioctrl *rc);    /* optional: radio side lost the CAT stream (180 s) */
    bool drive_power_line;               /* radio side: configure port 1 outputs and drive P1.30 low */
};

struct radioctrl {
    struct radioctrl_config cfg;
    struct radioctrl_hal hal;
    struct radioctrl_mode_handlers mode;

    /* --- public to mode modules (read/write) --- */
    uint8_t mute_flag;   /* PTT byte. 0 off; 1 on; 2 on by the alternative (FSK) PTT or E+M */
    bool tx_flag;        /* transmit state */
    bool ptt_by_keyer;
    bool ptt_by_rtp;

    /* --- core-internal --- */
    uint16_t tx_port;           /* destination port of the control channel (last rx source) */
    uint8_t peer_ip[4];
    bool peer_known;
    uint8_t resolve_ttl;        /* 0 none, 0xff failed, else seconds left */
    uint8_t resolve_retry;      /* seconds since the lookup failed */
    uint8_t send_failures;      /* datagrams in a row the stack did not take */
    bool opened;                /* radio socket exists */
    bool switch_open;           /* antenna-switch socket exists */
    uint8_t comm_lost_led;      /* status.htm "Last link error": 0 none, 1 communication timeout (tick), 2 mode error */
    bool ptt_delay_armed;
    uint8_t rx_buf[RADIOCTRL_RX_MAX]; /* flattened datagram of the last radioctrl_receive() */
    bool ready;
    uint8_t rx_alive;           /* 45 ticks (4.5 s) after each datagram */
    uint8_t cat_alive;          /* 180 ticks (18 s), reloaded by the per-mode rx on each CAT frame (radio side) */
    uint8_t panel_activity;     /* reloaded to 2 by control-panel traffic, decremented every tick */
    uint8_t keepalive_ticks;     /* 100 ms ticks */
    uint8_t switch_ip[4];       /* destination of antenna-switch datagrams */
    uint16_t switch_port;
    uint8_t switch_ttl;
    uint8_t auto_connect_ticks;
    uint8_t link_phase;         /* 2 = link established */
    bool disconnect_request;    /* consumed by the connection logic */
    uint16_t ptt_off_ticks;     /* 10 ms ticks until delayed PTT off */
    uint16_t wait_ticks;
    bool ic2725_flag;           /* P3.25 level sampled when mode 7 was selected */
    uint8_t connect_phase;      /* mode 5 control panel connect state machine, shared */
    bool power_on_request;      /* set when the debounced power input goes high */
    uint8_t power_stable;       /* debounced power input, 2 = unknown */
    uint8_t power_filtered;     /* slow-debounced power input, 2 = unknown */
    uint8_t power_samples[3];
    uint8_t power_sample_n;
    uint8_t power_slow_n;
    uint8_t em_state;           /* last E+M level sent (mode 11) */
};

/* ---- lifecycle ---- */
void radioctrl_init(struct radioctrl *rc, const struct radioctrl_config *cfg,
                    const struct radioctrl_hal *hal);

/* Install a mode's handlers. `table` has RADIOCTRL_MODE_COUNT entries (any may be
 * NULL = stubs). Unknown mode: stubs plus a log line. */
void radioctrl_select_mode(struct radioctrl *rc,
                           const struct radioctrl_mode_handlers *const table[RADIOCTRL_MODE_COUNT],
                           uint8_t mode);

/* Every 100 ms: open the sockets once the network is up (retried until it succeeds). */
void radioctrl_open(struct radioctrl *rc);

/* ---- tx ---- */
/* `type` != 0: datagram = [type] data (hdr ignored).
 * type == 0: hdr selects the CAT framing. Returns false when nothing was sent. */
bool radioctrl_send(struct radioctrl *rc, const uint8_t *data, size_t len, enum radioctrl_hdr hdr,
                    uint8_t type);
/* 8-byte type-5 message if socket and peer exist. */
void radioctrl_send_timed(struct radioctrl *rc, const uint8_t ev[8]);
/* hdr RC_HDR_CAT / RC_HDR_CAT_DOUBLE / other (= raw). Radio side only. */
bool radioctrl_switch_send(struct radioctrl *rc, const uint8_t *data, size_t len, enum radioctrl_hdr hdr);
/* Set the peer (radio) IPv4 address. */
void radioctrl_set_peer(struct radioctrl *rc, const uint8_t ip[4]);
/* A call is up and `ip` is its other end. The port does not count: a NAT router may change it. */
bool radioctrl_from_peer(const struct radioctrl *rc, const uint8_t ip[4]);

/* ---- rx ---- */
/* Control channel datagram from `src_port` (the udp rx front end minus the CAT parser).
 * Returns the dispatch result; for RC_DISPATCH_NOT_CONTROL `cat` / `cat_len` give the datagram after
 * the optional padding header for the mode's own CAT parsing (starts with the 00 type byte). Callers
 * pass the datagram already flattened; datagrams > RADIOCTRL_RX_MAX are dropped (returns RC_DISPATCH_DROPPED). */
enum radioctrl_dispatch_result radioctrl_receive(struct radioctrl *rc, const uint8_t *data, size_t len,
                                                 uint16_t src_port, const uint8_t **cat, size_t *cat_len);
/* Core of the above: strips padding, dispatches in place on a RADIOCTRL_RX_MAX buffer.
 * `len` is updated to the length after padding removal. */
enum radioctrl_dispatch_result radioctrl_dispatch_msg(struct radioctrl *rc, uint8_t *msg, uint16_t *len);
/* Call from a per-mode rx handler after it accepted a CAT frame from the control panel: radio side
 * re-arms the 18 s communication watchdog and clears the "communication lost" LED state. */
void radioctrl_note_cat_frame(struct radioctrl *rc);

/* Status page values. The command counter is 45 right after a datagram of the control channel and runs down in 100 ms steps;
 * 0 means the channel is silent. The PTT state is the transmit memo (tx_flag). */
uint8_t radioctrl_cmd_activity(const struct radioctrl *rc);
bool radioctrl_ptt_on(const struct radioctrl *rc);
/* An antenna switch is known (its time-to-live byte switch_ttl is non-zero); switch_ip / switch_port then hold its address. */
bool radioctrl_switch_configured(const struct radioctrl *rc);
/* Antenna-switch socket rx. */
void radioctrl_switch_receive(struct radioctrl *rc, const uint8_t *data, size_t len, const uint8_t src_ip[4],
                              uint16_t src_port);

/* ---- timers ---- */
void radioctrl_tick_1s(struct radioctrl *rc);   /* 1 s group slot 5: its counters count seconds */
void radioctrl_tick_10ms(struct radioctrl *rc); /* PTT-off delay, wait counter */
void radioctrl_update_outputs(struct radioctrl *rc); /* every main-loop pass */

/* PTT-off mute delay: arm / cancel the 10 ms countdown. */
void radioctrl_ptt_delay_arm(struct radioctrl *rc);
void radioctrl_ptt_delay_cancel(struct radioctrl *rc);

/* Destination port of the control channel, normally learned from the last rx source. */
void radioctrl_set_tx_port(struct radioctrl *rc, uint16_t port);

/* Settle wait after a connect: the main loop spins until the counter, ticked by
 * radioctrl_tick_10ms, reaches 0 (0.5 s, or 2 s in modes 15 and 16). The port layer does the spinning. */
void radioctrl_start_settle_wait(struct radioctrl *rc);
bool radioctrl_settle_done(const struct radioctrl *rc);

/* Remote-disconnect request received from the peer. */
void radioctrl_remote_disconnect(struct radioctrl *rc);

/* True if `msg` is exactly one of the two 47-byte mute markers (one per function). */
bool radioctrl_is_mute_on(const uint8_t *msg, size_t len);
bool radioctrl_is_mute_off(const uint8_t *msg, size_t len);

#endif
