/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Radio program modes 0-4. */
#include "modes_a.h"
#include "util/fmt.h"

#include <stdarg.h>
#include <string.h>

#define FE 0xFEu
#define FD 0xFDu
#define SEMICOLON ';'
#define CIV_CMD_TRANSCEIVER_STATUS 0x1Cu

static const char ptt_names[2][6] = {"rtp", "keyer"};

const uint8_t modes_a_ic7100_power_on[7] = {0xFE, 0xFE, 0x88, 0xE0, 0x18, 0x01, 0xFD};

/* ---- small helpers ------------------------------------------------------ */

/* The mode 4 handlers also run on behalf of modes 10 and 14 (peer fallback); a few rules look at the unit's real program mode. */
enum {
    PROGRAM_MODE_YAESU_CAT = 4,
    PROGRAM_MODE_FT450_TWIN = 10,
    PROGRAM_MODE_K3_TWIN = 14
};

static uint8_t program_mode(const struct modes_a *m)
{
    return m->cfg.program_mode != 0 ? m->cfg.program_mode : (uint8_t)m->mode;
}

static void say(struct modes_a *m, int level, const char *fmt, ...)
{
    char line[96];
    va_list ap;
    if (m->hal.log == NULL) {
        return;
    }
    va_start(ap, fmt);
    (void)fmt_vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    m->hal.log(m->hal.ctx, LOG_TAG_MIN(LOG_RADIO, level), line);
}

static int call_state(struct modes_a *m) { return m->hal.call_state(m->hal.ctx); }

static int sip(struct modes_a *m, enum sip_command cmd, const char *arg)
{
    return m->hal.sip_command(m->hal.ctx, cmd, arg);
}

static void led(struct modes_a *m, unsigned index, uint16_t pattern)
{
    m->hal.led_set(m->hal.ctx, index, pattern);
}

static void pin_p326(struct modes_a *m, bool level)
{
    m->p326 = level;
    m->hal.pin_set(m->hal.ctx, MODES_A_PIN_OUT_P326, level);
}

static bool dump_enabled(const struct modes_a *m) { return m->cfg.com0_dump || m->cfg.debug_level >= 3; }

static void dump(struct modes_a *m, char dir, const uint8_t *data, size_t len)
{
    if (m->hal.dump != NULL) {
        m->hal.dump(m->hal.ctx, dir, data, len);
    }
}

static void com0_write_all(struct modes_a *m, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        m->hal.com0_write(m->hal.ctx, data[i]);
    }
}

/* A whole message to COM0 as one burst. */
static void com0_burst(struct modes_a *m, const uint8_t *data, size_t len)
{
    if (len == 0) {
        return;
    }
    if (dump_enabled(m)) {
        dump(m, 'T', data, len);
    }
    m->hal.com0_tx_hold(m->hal.ctx, true);
    com0_write_all(m, data, len);
    m->hal.com0_tx_hold(m->hal.ctx, false);
}

/* A radio unit clears the "error" indicator whenever the panel talks to it. */
static void clear_error_led(struct modes_a *m)
{
    if (m->led_error_shown) {
        m->led_error_shown = false;
        led(m, 1, call_state(m) == SIP_STATE_IN_CALL ? MODES_A_LED_ON : MODES_A_LED_OFF);
    }
}

static void show_error_led(struct modes_a *m)
{
    if (!m->led_error_shown) {
        m->led_error_shown = true;
        led(m, 1, MODES_A_LED_ERROR);
    }
}

static void set_idle_led(struct modes_a *m, uint16_t pattern)
{
    m->led_error_shown = false;
    led(m, 1, pattern);
}

/* ---- connect requests --------------------------------------------------- */

void modes_a_connect_request(struct modes_a *m)
{
    if (!m->cfg.control_panel) {
        say(m, 0, "R-> asking the control unit to hang up");
        (void)sip(m, SIP_CMD_INFO, "RemoteDisconnect");
        return;
    }
    m->request_connect = true;
}

void modes_a_power_switch_changed(struct modes_a *m, bool level)
{
    m->power_switch = level ? 1 : 0;
    if (level) {
        m->request_power = true;
        if (m->cfg.debug_level > 0) {
            say(m, 1, "power on: P1.30 is high");
        }
    }
}

/* Reading consumes the latches. */
static bool on_request(struct modes_a *m)
{
    bool connect = m->request_connect;
    bool power = m->request_power;
    m->request_connect = false;
    m->request_power = false;
    if (m->request_remote_hangup) {
        m->request_remote_hangup = false;
        if (call_state(m) == SIP_STATE_IN_CALL) {
            return true;
        }
    }
    switch (m->mode) {
    case MODES_A_TRANSPARENT:
        return connect;
    case MODES_A_IC7100:
        return m->in.sense_8v || power;
    default:
        return connect || power;
    }
}

/* ---- PTT ---------------------------------------------------------------- */

static void ptt_off_cancel(struct modes_a *m)
{
    m->ptt_off_pending = false;
    m->ptt_off_ticks = 0;
}

static void ptt_off_schedule(struct modes_a *m)
{
    if (!m->ptt_off_pending) {
        m->ptt_off_ticks = (uint16_t)(m->cfg.frame_ms / 10u + 1u);
    }
    m->ptt_off_pending = true;
}

void modes_a_tick_1s(struct modes_a *m)
{
    if (m->cfg.control_panel) {
        if (m->panel_tx_recent != 0) {
            --m->panel_tx_recent;
        }
        return;
    }
    if (m->silence_ticks == 0) {
        return;
    }
    if (--m->silence_ticks != 0) {
        return;
    }
    say(m, 0, "link timeout, hanging up");
    (void)sip(m, SIP_CMD_HANGUP, NULL);
    if (m->mode == MODES_A_IC7100) {
        pin_p326(m, false);
    }
    if (!m->led_error_shown) {
        m->led_error_shown = true;
        led(m, 1, MODES_A_LED_ERROR);
    }
}

void modes_a_tick_ptt(struct modes_a *m)
{
    if (m->ptt_off_ticks != 0) {
        --m->ptt_off_ticks;
        if (m->ptt_off_ticks == 0) {
            if (m->cfg.debug_level > 0) {
                say(m, 1, "PTT off after delay");
            }
            modes_a_ptt(m, 0, MODES_A_PTT_RTP);
        }
    }
}

void modes_a_tick_1ms(struct modes_a *m)
{
    if (m->char_timer_ms != UINT16_MAX) {
        ++m->char_timer_ms;
    }
    if (m->keepalive_ms != UINT16_MAX) {
        ++m->keepalive_ms;
    }
}

void modes_a_ptt(struct modes_a *m, uint8_t level, enum modes_a_ptt_source source)
{
    const bool keyer = source == MODES_A_PTT_KEYER;

    if (!keyer) {
        ptt_off_cancel(m);
    }
    if (m->mode == MODES_A_TRANSPARENT) {
        m->tx_memo = level;
        if (!keyer) {
            pin_p326(m, level != 0);
        }
        return;
    }
    if (m->cfg.control_panel) {
        return;
    }
    if (m->ptt == level) {
        if (level == 0) {
            m->ptt_keyer = 0;
            m->ptt_rtp = 0;
        }
        return;
    }
    if (keyer) {
        if (m->mode == MODES_A_IC7100 || m->ptt_rtp != 0) {
            return;
        }
        m->ptt_keyer = level;
    } else {
        if (m->ptt_keyer != 0) {
            return;
        }
        m->ptt_rtp = level;
    }
    m->ptt = level;
    m->tx_memo = level;
    say(m, 0, "R-> PTT %u (%s)", level, ptt_names[keyer ? 1 : 0]);

    if (m->mode == MODES_A_IC7100) {
        const bool fast_link = m->cfg.com0_baud == MODES_A_BAUD_38400;
        const uint8_t bit = fast_link ? 2u : 1u;
        const uint8_t frame[4] = {FE, fast_link ? 0x11u : 0x00u,
                                  (uint8_t)(level != 0 ? (m->ic_flags | bit) : m->ic_flags), FD};
        com0_burst(m, frame, sizeof frame);
        return;
    }
    pin_p326(m, level != 0);
}

/* ---- shared SIP radio data ---------------------------------------------- */

static void common_sip_data(struct modes_a *m, const char *body)
{
    if (m->cfg.control_panel && strcmp(body, "RemoteDisconnect") == 0 &&
        call_state(m) == SIP_STATE_IN_CALL) {
        m->request_remote_hangup = true;
        m->remote_disconnect = 1;
        say(m, 0, "CP-> radio unit asks to hang up");
    }
    if (m->mode == MODES_A_TRANSPARENT) {
        return;
    }
    if (m->cfg.control_panel) {
        if (strcmp(body, "8VOn") == 0) {
            pin_p326(m, true);
            say(m, 0, "CP-> radio unit reports 8V on");
        } else if (strcmp(body, "8VOff") == 0) {
            pin_p326(m, false);
            say(m, 0, "CP-> radio unit reports 8V off");
        }
        return;
    }
    if (strncmp(body, "8VOn", 4) == 0) {
        say(m, 0, "R-> panel reports 8V on (PTT %u)", m->ptt);
        modes_a_ptt(m, strcmp(body, "8VOnFSK") != 0 ? 1u : 2u, MODES_A_PTT_RTP);
    } else if (strcmp(body, "8VOff") == 0) {
        say(m, 0, "R-> panel reports 8V off");
        ptt_off_schedule(m);
    }
}

void modes_a_sip_radio_data(struct modes_a *m, const char *body)
{
    if (m->cfg.sip_debug) {
        say(m, 2, "SIP INFO in: '%s'", body);
    }
    clear_error_led(m);

    switch (m->mode) {
    case MODES_A_TRANSPARENT:
        if (strcmp(body, "EOM1") == 0) {
            if (m->cfg.debug_level > 0) {
                say(m, 1, "E+M 1 received");
            }
            modes_a_ptt(m, 1, MODES_A_PTT_RTP);
        } else if (strcmp(body, "EOM0") == 0) {
            if (m->cfg.debug_level > 0) {
                say(m, 1, "E+M 0 received");
            }
            ptt_off_schedule(m);
        } else {
            common_sip_data(m, body);
        }
        break;
    case MODES_A_IC7100:
        if (m->cfg.control_panel) {
            common_sip_data(m, body);
            break;
        }
        m->silence_ticks = MODES_A_RADIO_TIMEOUT;
        if (m->cfg.debug_level > 2) {
            say(m, 3, "SIP INFO: %s", body);
        }
        if (!m->in.sense_8v) {
            common_sip_data(m, body);
        } else if (strcmp(body, "ONOFF1") == 0) {
            pin_p326(m, true);
            say(m, 0, "power on received");
        } else if (strcmp(body, "ONOFF0") == 0) {
            pin_p326(m, false);
            say(m, 0, "power off received");
        } else {
            common_sip_data(m, body);
        }
        break;
    default:
        common_sip_data(m, body);
        break;
    }
}

/* ---- 8V line synchronisation, modes 1-4 ---------------------------------- */

static void sync_8v(struct modes_a *m, int cs)
{
    if (!m->cfg.control_panel) {
        if (cs != SIP_STATE_IN_CALL) {
            m->last_8v_sent = 2;
            return;
        }
        if (program_mode(m) == PROGRAM_MODE_K3_TWIN) {
            return;   /* the K3 twin reports nothing from this line; the mode 4 handlers it falls back to inherit that */
        }
        const uint8_t now = m->in.sense_8v ? 1u : 0u;
        if (m->last_8v_sent != now) {
            say(m, 0, now ? "R-> sending 8V on" : "R-> sending 8V off");
            (void)sip(m, SIP_CMD_INFO, now ? "8VOn" : "8VOff");
            m->last_8v_sent = now;
        }
        return;
    }

    if ((cs == SIP_STATE_IDLE || cs == SIP_STATE_ERROR) && program_mode(m) != PROGRAM_MODE_K3_TWIN) {
        pin_p326(m, false);
    }
    if (cs != SIP_STATE_IN_CALL) {
        m->last_8v_sent = 2;
        return;
    }
    uint8_t now = (m->in.sense_8v && m->mode != MODES_A_IC7100) ? 1u : 0u;
    if (m->in.in0_ptt || m->in.keyer_ptt) {
        now = 1;
    }
    if (m->last_8v_sent == now) {
        return;
    }
    m->last_8v_sent = now;
    const char *body = m->in.fsk ? (now ? "8VOnFSK" : "8VOffFSK") : (now ? "8VOn" : "8VOff");
    (void)sip(m, SIP_CMD_INFO, body);
    say(m, 0, "CP-> sending 8V %u", now);
    m->ptt = now;
    if (m->in.fsk) {
        say(m, 0, "speaker mute skipped");
        return;
    }
    m->hal.mute_speaker(m->hal.ctx, now != 0);
    say(m, 0, "speaker mute %u", now);
}

/* ---- init --------------------------------------------------------------- */

static void reset_state(struct modes_a *m, enum modes_a_mode mode, const struct modes_a_config *cfg,
                        const struct modes_a_hal *hal)
{
    memset(m, 0, sizeof *m);
    m->mode = mode;
    m->cfg = *cfg;
    m->hal = *hal;
    m->retry_timer = MODES_A_CALL_RETRY;
    m->last_8v_sent = 2;
    m->last_sense_em = 0;
    m->remote_disconnect = 2;
    m->power_switch = 2;
    m->power_switch_sent = 2;
    m->comm_test_count = 1000;
    m->tx_port = 0;
}

void modes_a_init_peer_fallback(struct modes_a *m, const struct modes_a_config *cfg, const struct modes_a_hal *hal)
{
    reset_state(m, MODES_A_SERIAL_CAT, cfg, hal);
}

void modes_a_init(struct modes_a *m, enum modes_a_mode mode, const struct modes_a_config *cfg,
                  const struct modes_a_hal *hal)
{
    reset_state(m, mode, cfg, hal);
    if ((mode == MODES_A_ICOM_CIV || mode == MODES_A_FT8X7 || mode == MODES_A_SERIAL_CAT) &&
        !cfg->control_panel) {
        m->hal.pin_set(m->hal.ctx, MODES_A_PIN_OUT_P130, false);
    }
}

unsigned modes_a_ic7100_power_fe_count(uint32_t com2_baud)
{
    switch (com2_baud) {
    case 300:
    case 600:
        return 2;
    case 1200:
        return 3;
    case 4800:
        return 7;
    case 9600:
        return 13;
    case 19200:
        return 25;
    default:
        return 0;
    }
}

/* ---- serial rx ---------------------------------------------------------- */

static void send_serial_frame(struct modes_a *m, const uint8_t *data, size_t len,
                              enum modes_a_frame frame)
{
    m->hal.udp_send(m->hal.ctx, data, len, frame, MODES_A_MSG_SERIAL);
}

/* Mode 0: every byte is its own datagram. */
static void serial_rx_transparent(struct modes_a *m)
{
    if (call_state(m) != SIP_STATE_IN_CALL) {
        return;
    }
    for (int c = m->hal.com0_read(m->hal.ctx); c != -1; c = m->hal.com0_read(m->hal.ctx)) {
        const uint8_t b = (uint8_t)c;
        if (dump_enabled(m)) {
            dump(m, 'R', &b, 1);
        }
        send_serial_frame(m, &b, 1, MODES_A_FRAME_RAW);
    }
}

/* Mode 1: ICOM CI-V frames, FE restarts the frame, FD ends it. */
static void serial_rx_civ(struct modes_a *m)
{
    for (int c = m->hal.com0_read(m->hal.ctx); c != -1; c = m->hal.com0_read(m->hal.ctx)) {
        const uint8_t b = (uint8_t)c;
        if (m->cfg.debug_level >= 3) {
            say(m, 3, "COM0 in %02x", b);
        }
        if (b == FE) {
            m->rx_len = 0;
            if (m->cfg.sip_debug) {
                say(m, 2, "COM0 in: frame start");
            }
            continue;
        }
        if (b != FD) {
            if (m->rx_len >= MODES_A_RX_MAX) {
                say(m, 0, "COM0 receive buffer full");
            } else {
                m->rx[m->rx_len++] = b;
            }
            continue;
        }

        m->rx[m->rx_len++] = FD;
        if (dump_enabled(m)) {
            dump(m, 'R', m->rx, m->rx_len);
        }
        m->rx_len = 0;
        size_t body = 0;
        while (m->rx[body] != FD) {
            ++body;
        }
        if (m->cfg.control_panel) {
            m->panel_tx_recent = 2;
            /* command 0x1c, sub-command 0 (transceiver status), then one data byte */
            if (body == 5 && m->rx[2] == CIV_CMD_TRANSCEIVER_STATUS && m->rx[3] == 0) {
                m->ptt = m->rx[4] != 0 ? 1u : 0u;
                m->hal.mute_speaker(m->hal.ctx, m->ptt != 0);
                say(m, 0, "speaker mute %u (CAT)", m->ptt);
            }
        } else if (m->hal.antenna_tx != NULL) {
            m->hal.antenna_tx(m->hal.ctx, m->rx, body, MODES_A_FRAME_FEFE);
        }
        send_serial_frame(m, m->rx, body, MODES_A_FRAME_FEFE);
        return;
    }
}

/* Mode 2: head-link frames FE ... FD (extra leading FEs collapse into one). */
static void serial_rx_ic7100(struct modes_a *m)
{
    static const uint8_t keepalive_fast[4] = {FE, 0x00, 0x00, FD};
    static const uint8_t keepalive_slow[4] = {FE, 0x0B, 0x00, FD};
    const bool fast_link = m->cfg.com0_baud == MODES_A_BAUD_38400;

    if (call_state(m) != SIP_STATE_IN_CALL) {
        m->ic_flags = fast_link ? 8u : 2u;
        return;
    }
    if (!m->cfg.control_panel && m->in.sense_8v && m->keepalive_ms >= 100) {
        m->keepalive_ms = 0;
        com0_burst(m, fast_link ? keepalive_fast : keepalive_slow, 4);
    }

    for (int c = m->hal.com0_read(m->hal.ctx); c != -1; c = m->hal.com0_read(m->hal.ctx)) {
        const uint8_t b = (uint8_t)c;
        bool frame_done = false;
        if (m->cfg.debug_level >= 3) {
            say(m, 3, "COM0 in %02x", b);
        }
        if (b == FE) {
            m->rx[0] = FE;
            m->rx_len = 1;
            if (m->cfg.sip_debug) {
                say(m, 2, "COM0 in: frame start");
            }
        } else if (b == FD) {
            m->rx[m->rx_len++] = FD;
            frame_done = true;
        } else {
            m->rx[m->rx_len++] = b;
            frame_done = m->rx_len >= MODES_A_RX_MAX;
        }
        if (!frame_done) {
            continue;
        }

        if (dump_enabled(m)) {
            dump(m, 'R', m->rx, m->rx_len);
        }
        if (m->cfg.control_panel) {
            m->panel_tx_recent = 2;
            if (m->rx[0] == FE && m->rx[3] == FD) {
                const uint8_t keepalive_id = fast_link ? 0x00u : 0x0Bu;
                const uint8_t status_id = fast_link ? 0x11u : 0x00u;
                const uint8_t bit = fast_link ? 2u : 1u;
                if (m->rx[1] != keepalive_id || m->rx[2] != 0) {
                    if (m->rx[1] == status_id) {
                        m->ic_flags = (uint8_t)(m->rx[2] & (uint8_t)~bit);
                        m->ptt = (m->rx[2] & bit) != 0 ? 1u : 0u;
                        m->hal.mute_speaker(m->hal.ctx, m->ptt != 0);
                        if (m->cfg.debug_level >= 2) {
                            say(m, 2, m->ptt ? "CP-> speaker muted" : "CP-> speaker unmuted");
                        }
                    }
                } else {
                    ++m->comm_test_count;
                    if (m->comm_test_count < 1000) {
                        m->rx_len = 0;
                        return;
                    }
                    m->comm_test_count = 0;
                    if (m->cfg.debug_level >= 3) {
                        say(m, 3, "COM0 to network: link test");
                    }
                }
            }
        }
        if (m->rx_len != 0) {
            send_serial_frame(m, m->rx, m->rx_len, MODES_A_FRAME_RAW);
        }
        m->rx_len = 0;
        return;
    }
}

/* Mode 3: bytes are collected and flushed by size or by an idle timeout. */
static void flush_ft8x7(struct modes_a *m)
{
    if (dump_enabled(m)) {
        dump(m, 'R', m->rx, m->rx_len);
    }
    if (m->cfg.control_panel) {
        m->panel_tx_recent = 2;
    } else if (m->hal.antenna_tx != NULL) {
        m->hal.antenna_tx(m->hal.ctx, m->rx, m->rx_len, MODES_A_FRAME_RAW);
    }
    send_serial_frame(m, m->rx, m->rx_len, MODES_A_FRAME_RAW);
    m->rx_len = 0;
}

static void serial_rx_ft8x7(struct modes_a *m)
{
    for (int c = m->hal.com0_read(m->hal.ctx); c != -1; c = m->hal.com0_read(m->hal.ctx)) {
        m->char_timer_ms = 0;
        if (m->cfg.debug_level >= 3) {
            say(m, 3, "COM0 in %02x", (uint8_t)c);
        }
        if (m->rx_len < MODES_A_RX_MAX) {
            m->rx[m->rx_len++] = (uint8_t)c;
        } else {
            say(m, 0, "COM0 receive buffer full");
        }
        if (m->rx_len >= MODES_A_RX_MAX) {
            flush_ft8x7(m);
            return;
        }
    }
    if (m->rx_len >= MODES_A_RX_MAX ||
        (m->rx_len != 0 && m->cfg.char_timeout_ms < m->char_timer_ms)) {
        flush_ft8x7(m);
    }
}

/* Mode 4: ';' terminated CAT, optionally cross-routed to COM1. */
static void serial_rx_cat(struct modes_a *m)
{
    for (int c = m->hal.com0_read(m->hal.ctx); c != -1; c = m->hal.com0_read(m->hal.ctx)) {
        const uint8_t b = (uint8_t)c;
        if (m->cfg.debug_level >= 3) {
            say(m, 3, "COM0 in %02x", b);
        }
        if (b != SEMICOLON) {
            if (m->rx_len >= MODES_A_RX_MAX) {
                say(m, 0, "COM0 receive buffer full");
            } else {
                m->rx[m->rx_len++] = b;
            }
            continue;
        }

        m->rx[m->rx_len++] = SEMICOLON;
        m->cat_reply_seen = true;
        if (dump_enabled(m)) {
            dump(m, 'R', m->rx, m->rx_len);
        }
        const bool panel = m->cfg.control_panel;
        bool mirror_to_antenna = !panel;
        if (m->cfg.com2_mode == 9) {
            if (panel) {
                if (m->cfg.com1_mode == 6) {
                    m->hal.com1_write(m->hal.ctx, m->rx, m->rx_len);
                }
            } else if (m->cfg.com1_mode == 6 || m->cfg.com1_mode == 7) {
                m->hal.com1_write(m->hal.ctx, m->rx, m->rx_len);
                if (m->cfg.com1_mode == 7 && call_state(m) == SIP_STATE_IN_CALL) {
                    m->hal.udp_send(m->hal.ctx, m->rx, m->rx_len, MODES_A_FRAME_RAW, MODES_A_MSG_COM1);
                }
            }
        }
        if (mirror_to_antenna && m->hal.antenna_tx != NULL) {
            m->hal.antenna_tx(m->hal.ctx, m->rx, m->rx_len, MODES_A_FRAME_RAW);
        }
        if (call_state(m) == SIP_STATE_IN_CALL) {
            if (panel) {
                m->panel_tx_recent = 2;
            }
            send_serial_frame(m, m->rx, m->rx_len, MODES_A_FRAME_RAW);
        }
        m->rx_len = 0;
        return;
    }
}

void modes_a_serial_rx(struct modes_a *m)
{
    switch (m->mode) {
    case MODES_A_TRANSPARENT:
        serial_rx_transparent(m);
        break;
    case MODES_A_ICOM_CIV:
        serial_rx_civ(m);
        break;
    case MODES_A_IC7100:
        serial_rx_ic7100(m);
        break;
    case MODES_A_FT8X7:
        serial_rx_ft8x7(m);
        break;
    case MODES_A_SERIAL_CAT:
        serial_rx_cat(m);
        break;
    }
}

/* ---- UDP rx ------------------------------------------------------------- */

/* Mode 0 and 3: payload bytes go to COM0 unchanged. */
static void udp_forward_raw(struct modes_a *m, const uint8_t *payload, size_t len)
{
    if (dump_enabled(m)) {
        dump(m, 'T', payload, len);
    }
    if (m->cfg.control_panel) {
        m->hal.com0_tx_hold(m->hal.ctx, true);
        com0_write_all(m, payload, len);
        m->hal.com0_tx_hold(m->hal.ctx, false);
        return;
    }
    if (m->mode == MODES_A_FT8X7) {
        m->silence_ticks = MODES_A_RADIO_TIMEOUT;
    }
    clear_error_led(m);
    com0_write_all(m, payload, len);
}

/* Mode 1: "FE x ... FD"; the first two bytes are copied blindly. */
static void udp_forward_civ(struct modes_a *m, const uint8_t *payload, size_t len)
{
    if (len == 0 || payload[0] != FE) {
        say(m, 0, "network message of unknown type %02xh", len != 0 ? payload[0] : 0u);
        return;
    }
    if (dump_enabled(m)) {
        dump(m, 'T', payload, len);
    }
    m->hal.com0_tx_hold(m->hal.ctx, true);
    m->hal.com0_write(m->hal.ctx, payload[0]);
    if (len > 1) {
        m->hal.com0_write(m->hal.ctx, payload[1]);
    }
    if (!m->cfg.control_panel) {
        m->silence_ticks = MODES_A_RADIO_TIMEOUT;
        clear_error_led(m);
    }
    for (size_t i = 2; i < len && payload[i] != FD; ++i) {
        m->hal.com0_write(m->hal.ctx, payload[i]);
    }
    m->hal.com0_write(m->hal.ctx, FD);
    m->hal.com0_tx_hold(m->hal.ctx, false);
}

/* Mode 2: head-link frames; the radio unit tracks the PTT/flag bits. */
static void udp_forward_ic7100(struct modes_a *m, const uint8_t *msg, size_t len)
{
    /* msg[0] is the type byte, so a frame "FE x y FD" is msg[1..4]. */
    if (!m->cfg.control_panel) {
        m->silence_ticks = MODES_A_RADIO_TIMEOUT;
        clear_error_led(m);
        if (len >= 5 && msg[1] == FE && msg[4] == FD) {
            const bool fast_link = m->cfg.com0_baud == MODES_A_BAUD_38400;
            const uint8_t id = fast_link ? 0x11u : 0x00u;
            const uint8_t bit = fast_link ? 2u : 1u;
            if (msg[2] == id) {
                m->ic_flags = (uint8_t)(msg[3] & (uint8_t)~bit);
                m->ptt = (msg[3] & bit) != 0 ? 1u : 0u;
            }
        }
    }
    if (len > 1) {
        m->keepalive_ms = 0;
        com0_burst(m, msg + 1, len - 1);
    }
}

/* Mode 4: forward up to the first ';', then always terminate with ';'. */
static void udp_forward_cat(struct modes_a *m, const uint8_t *payload, size_t len)
{
    if (dump_enabled(m)) {
        dump(m, 'T', payload, len);
    }
    if (m->cfg.control_panel) {
        m->hal.com0_tx_hold(m->hal.ctx, true);
    } else {
        m->silence_ticks = MODES_A_RADIO_TIMEOUT;
        clear_error_led(m);
    }
    for (size_t i = 0; i < len && payload[i] != SEMICOLON; ++i) {
        m->hal.com0_write(m->hal.ctx, payload[i]);
    }
    m->hal.com0_write(m->hal.ctx, SEMICOLON);
    if (m->cfg.control_panel) {
        m->hal.com0_tx_hold(m->hal.ctx, false);
    }
}

void modes_a_udp_rx(struct modes_a *m, const uint8_t *data, size_t len, uint16_t src_port)
{
    uint8_t msg[MODES_A_UDP_MAX + 4];
    uint16_t n;

    if (m->tx_port != src_port) {
        say(m, 0, "peer UDP port now %u", src_port);
    }
    m->tx_port = src_port;
    if (m->cfg.sip_debug && len != 0) {
        say(m, 2, "network in, type %02xh", data[0]);
    }
    if (call_state(m) != SIP_STATE_IN_CALL) {
        return;
    }
    if (len == 0 || len > MODES_A_UDP_MAX) {
        say(m, 0, "datagram too long (limit %d, got %d)", MODES_A_UDP_MAX, (int)len);
        return;
    }
    memcpy(msg, data, len);
    n = (uint16_t)len;
    if (m->hal.dispatch(m->hal.ctx, msg, &n) != 0 || n == 0) {
        return;
    }
    const uint8_t *payload = msg + 1;
    const size_t plen = (size_t)n - 1u;

    switch (m->mode) {
    case MODES_A_TRANSPARENT:
    case MODES_A_FT8X7:
        udp_forward_raw(m, payload, plen);
        break;
    case MODES_A_ICOM_CIV:
        udp_forward_civ(m, payload, plen);
        break;
    case MODES_A_IC7100:
        udp_forward_ic7100(m, msg, n);
        break;
    case MODES_A_SERIAL_CAT:
        udp_forward_cat(m, payload, plen);
        break;
    }
}

/* ---- periodic supervisor ------------------------------------------------ */

static bool want_call(struct modes_a *m)
{
    return on_request(m) || m->stay_connected != 0;
}

static void place_call(struct modes_a *m)
{
    (void)sip(m, SIP_CMD_CALL, m->cfg.contact);
    m->retry_timer = MODES_A_CALL_RETRY;
}

static void hang_up(struct modes_a *m, uint8_t holdoff)
{
    (void)sip(m, SIP_CMD_HANGUP, NULL);
    m->retry_timer = holdoff;
}

static void connected_audio(struct modes_a *m)
{
    say(m, 0, "CP-> link up, audio quality %u", m->cfg.audio_quality);
    m->hal.audio_set_coding(m->hal.ctx, m->cfg.audio_quality);
}

/* States other than idle(0), in-call(2), error(6): the panel re-dials. */
static void panel_redial_other(struct modes_a *m, int cs)
{
    if (m->retry_timer != 0 || !want_call(m) || m->in.inhibit_connect) {
        return;
    }
    say(m, 0, "CP-> radio wanted on, calling again (call state %d)", cs);
    m->hal.set_call_state(m->hal.ctx, SIP_STATE_ERROR);
    place_call(m);
}

static void panel_error_redial(struct modes_a *m)
{
    if (m->retry_timer == 0 && want_call(m) && !m->in.inhibit_connect) {
        say(m, 0, "CP-> radio wanted on, calling again after an error");
        place_call(m);
    }
}

static void panel_supervise_basic(struct modes_a *m, int cs)
{
    if (m->retry_timer != 0 && !on_request(m)) {
        --m->retry_timer;
    }
    switch (cs) {
    case SIP_STATE_IDLE:
        m->connected_once = false;
        if (m->retry_timer == 0 && want_call(m) && !m->in.inhibit_connect) {
            if (m->mode == MODES_A_TRANSPARENT || m->cfg.auto_connect) {
                m->stay_connected = 1;
            }
            say(m, 0, "CP-> radio wanted on, calling from idle");
            place_call(m);
        }
        set_idle_led(m, MODES_A_LED_OFF);
        break;
    case SIP_STATE_IN_CALL:
        if (!m->connected_once) {
            m->connected_once = true;
            if (m->mode != MODES_A_TRANSPARENT) {
                m->stay_connected = 1;
            }
            connected_audio(m);
        }
        if (m->retry_timer == 0 && on_request(m)) {
            m->stay_connected = 0;
            say(m, 0, "CP-> off requested, hanging up");
            hang_up(m, MODES_A_HANGUP_HOLDOFF);
        }
        set_idle_led(m, MODES_A_LED_ON);
        break;
    case SIP_STATE_ERROR:
        m->connected_once = false;
        panel_error_redial(m);
        if (m->mode == MODES_A_ICOM_CIV) {
            /* the CI-V panel loop stores 2 and writes the error LED on every pass, also over the 1 of a
             * communication timeout; the other modes only when it is not shown yet */
            m->led_error_shown = true;
            m->error_byte_forced = true;
            led(m, 1, MODES_A_LED_ERROR);
        } else {
            show_error_led(m);
        }
        break;
    default:
        panel_redial_other(m, cs);
        break;
    }
}

static void panel_supervise_ic7100(struct modes_a *m, int cs)
{
    if (m->retry_timer != 0 && !on_request(m)) {
        --m->retry_timer;
    }
    switch (cs) {
    case SIP_STATE_IDLE:
        m->connected_once = false;
        if (m->retry_timer == 0 && want_call(m) && !m->in.inhibit_connect) {
            if (m->in.sense_8v) {
                m->stay_connected = 2;
            } else if (m->stay_connected >= 1 && m->stay_connected <= 0xFE) {
                --m->stay_connected;
            }
            say(m, 0, "CP-> radio wanted on, calling from idle");
            place_call(m);
        }
        set_idle_led(m, MODES_A_LED_OFF);
        break;
    case SIP_STATE_IN_CALL:
        if (!m->connected_once) {
            m->connected_once = true;
            connected_audio(m);
            m->retry_timer = MODES_A_CALL_RETRY;
            m->remote_disconnect = 0;
            m->stay_connected = 0xFF;
        } else if (m->retry_timer == 0) {
            if (m->remote_disconnect != 0 || !m->p326) {
                m->stay_connected = 0;
                say(m, 0, "CP-> off requested, hanging up (remote disconnect %u)", m->remote_disconnect);
                (void)sip(m, SIP_CMD_HANGUP, NULL);
                m->retry_timer = 10;
            }
            if (m->p326 && m->power_switch_sent != m->power_switch) {
                m->power_switch_sent = m->power_switch;
                (void)sip(m, SIP_CMD_INFO, m->power_switch != 0 ? "ONOFF1" : "ONOFF0");
                say(m, 0, "CP-> sending power switch %d", m->power_switch_sent != 0);
            }
        }
        set_idle_led(m, MODES_A_LED_ON);
        break;
    case SIP_STATE_ERROR:
        m->connected_once = false;
        if (m->p326) {
            say(m, 0, "CP-> panel off, call error");
        }
        panel_error_redial(m);
        show_error_led(m);
        break;
    default:
        if (m->retry_timer == 0 && want_call(m) && !m->in.inhibit_connect) {
            say(m, 0, "CP-> radio wanted on, calling again (call state %d)", cs);
            m->hal.set_call_state(m->hal.ctx, SIP_STATE_ERROR);
            place_call(m);
        }
        break;
    }
}

/* Power strings ("PS1;", "PS0;") go to the radio on COM0 inside a
 * TX bracket, or to COM2. "Yaesu" rule: COM2 when the peer flag is set, or
 * when the peer or the unit runs mode 4 and the Yaesu power option is on. K3 rule: COM2 when the
 * peer flag is set or the peer announced mode 4, whatever the option says. */
static void power_string(struct modes_a *m, const char *text, bool k3_rule)
{
    const size_t len = 4;
    bool to_com2 = m->in.ic7100_usb;

    if (k3_rule)
        to_com2 = to_com2 || m->in.peer_mode == PROGRAM_MODE_YAESU_CAT;
    else
        to_com2 = to_com2 || ((m->in.peer_mode == PROGRAM_MODE_YAESU_CAT || program_mode(m) == PROGRAM_MODE_YAESU_CAT) &&
                              m->cfg.yaesu_power_onoff);
    if (to_com2) {
        m->hal.com2_write(m->hal.ctx, (const uint8_t *)text, len);
        return;
    }
    m->hal.com0_tx_hold(m->hal.ctx, true);
    for (size_t i = 0; i < len; ++i)
        m->hal.com0_write(m->hal.ctx, (uint8_t)text[i]);
    m->hal.com0_tx_hold(m->hal.ctx, false);
}

/* Power-off states 0 and 6: send the power-off strings, twice each. */
static void radio_power_off(struct modes_a *m)
{
    if (m->mode != MODES_A_SERIAL_CAT || m->cfg.leave_radio_on)
        return;
    if (m->cfg.yaesu_power_onoff || program_mode(m) == PROGRAM_MODE_FT450_TWIN) {
        power_string(m, "PS0;", false);
        power_string(m, "PS0;", false);
    }
    if (program_mode(m) == PROGRAM_MODE_K3_TWIN) {
        power_string(m, "PS0;", true);
        power_string(m, "PS0;", true);
    }
}

/* The power line drops when there is no call. With "leave radio on" it keeps its level: low after a restart, high after a call. */
static void power_line_off(struct modes_a *m)
{
    if (!m->cfg.leave_radio_on)
        m->hal.pin_set(m->hal.ctx, MODES_A_PIN_OUT_P130, false);
}

static void radio_supervise_cat(struct modes_a *m, int cs)
{
    const bool yaesu_power = m->mode == MODES_A_SERIAL_CAT && m->cfg.yaesu_power_onoff;

    switch (cs) {
    case SIP_STATE_IDLE:
        if (m->radio_up) {
            radio_power_off(m);
            m->radio_up = false;
            m->silence_ticks = 0;
        }
        set_idle_led(m, MODES_A_LED_OFF);
        power_line_off(m);
        break;
    case SIP_STATE_IN_CALL:
        m->radio_up = true;
        set_idle_led(m, MODES_A_LED_ON);
        m->hal.pin_set(m->hal.ctx, MODES_A_PIN_OUT_P130, true);
        if (yaesu_power && !m->cat_reply_seen) {
            power_string(m, "PS1;", false);
        }
        break;
    case SIP_STATE_RINGING:
        say(m, 0, "R-> incoming call, answering");
        if (sip(m, SIP_CMD_ANSWER, NULL) == SIP_STATE_IN_CALL) {
            say(m, 0, "R-> link up, audio quality %u", m->in.negotiated_quality);
            m->hal.audio_set_coding(m->hal.ctx, m->in.negotiated_quality);
            m->radio_up = false;
            set_idle_led(m, MODES_A_LED_OFF);
            m->hal.pin_set(m->hal.ctx, MODES_A_PIN_OUT_P130, true);
            if (m->mode == MODES_A_SERIAL_CAT) {
                m->cat_reply_seen = false;   /* only the mode 4 supervisor owns this byte */
            }
        }
        break;
    case SIP_STATE_ERROR:
        if (m->radio_up)
            radio_power_off(m);
        m->radio_up = false;
        show_error_led(m);
        power_line_off(m);
        break;
    default:
        break;
    }
}

static void radio_supervise_transparent(struct modes_a *m, int cs)
{
    switch (cs) {
    case SIP_STATE_IDLE:
        if (m->radio_up) {
            m->radio_up = false;
            m->silence_ticks = 0;
        }
        set_idle_led(m, MODES_A_LED_OFF);
        break;
    case SIP_STATE_IN_CALL:
        m->radio_up = true;
        set_idle_led(m, MODES_A_LED_ON);
        break;
    case SIP_STATE_RINGING:
        say(m, 0, "R-> incoming call, answering");
        if (sip(m, SIP_CMD_ANSWER, NULL) == SIP_STATE_IN_CALL) {
            say(m, 0, "R-> link up, radio on, audio quality %u", m->in.negotiated_quality);
            m->hal.audio_set_coding(m->hal.ctx, m->in.negotiated_quality);
            m->radio_up = false;
            set_idle_led(m, MODES_A_LED_OFF);
        }
        break;
    case SIP_STATE_ERROR:
        m->radio_up = false;
        show_error_led(m);
        break;
    default:
        break;
    }
}

static void ic7100_send_power_on(struct modes_a *m)
{
    const unsigned fe_count = modes_a_ic7100_power_fe_count(m->cfg.com2_baud);
    static const uint8_t fe = FE;

    if (fe_count == 0) {
        say(m, 0, "IC-7100 power on: unknown COM2 baud rate");
        return;
    }
    say(m, 0, "IC-7100 power on sent with %u FE bytes", fe_count);
    for (unsigned i = 0; i < fe_count; ++i) {
        m->hal.com2_write(m->hal.ctx, &fe, 1);
    }
    m->hal.com2_write(m->hal.ctx, modes_a_ic7100_power_on, sizeof modes_a_ic7100_power_on);
}

static void radio_supervise_ic7100(struct modes_a *m, int cs)
{
    const bool head_link_on = m->in.ic7100_usb && m->cfg.com0_baud == MODES_A_BAUD_38400;

    if (m->retry_timer != 0) {
        --m->retry_timer;
    }
    switch (cs) {
    case SIP_STATE_IDLE:
        if (m->in.sense_8v && m->retry_timer != 0 && !m->cfg.leave_radio_on) {
            say(m, 0, "R-> no call, radio off");
            pin_p326(m, true);
        } else {
            pin_p326(m, false);
            m->radio_up = false;
            m->silence_ticks = 0;
        }
        set_idle_led(m, MODES_A_LED_OFF);
        break;
    case SIP_STATE_IN_CALL:
        if (head_link_on || m->in.sense_8v) {
            if (!m->radio_up) {
                say(m, 0, "R-> radio power on seen (IC-7100)");
                pin_p326(m, false);
                m->radio_up = true;
                if (head_link_on) {
                    ic7100_send_power_on(m);
                }
            }
        } else {
            pin_p326(m, true);
            m->radio_up = false;
        }
        set_idle_led(m, MODES_A_LED_ON);
        m->retry_timer = 50;
        break;
    case SIP_STATE_RINGING:
        say(m, 0, "R-> incoming call, answering (IC-7100)");
        if (sip(m, SIP_CMD_ANSWER, NULL) == SIP_STATE_IN_CALL) {
            say(m, 0, "R-> link up, radio on, audio quality %u", m->in.negotiated_quality);
            m->hal.audio_set_coding(m->hal.ctx, m->in.negotiated_quality);
            pin_p326(m, false);
            m->radio_up = false;
            set_idle_led(m, MODES_A_LED_OFF);
        }
        break;
    case SIP_STATE_ERROR:
        if (m->in.sense_8v && m->retry_timer != 0 && !m->cfg.leave_radio_on) {
            say(m, 0, "R-> call error, radio off");
            pin_p326(m, true);
        } else {
            pin_p326(m, false);
            m->radio_up = false;
        }
        show_error_led(m);
        break;
    default:
        break;
    }
}

/* Mode 0 E+M: the sense line is mirrored to the peer on both unit types. */
static void transparent_send_em(struct modes_a *m, int cs)
{
    const uint8_t sense = m->in.sense_8v ? 1u : 0u;
    if (cs != SIP_STATE_IN_CALL || sense == m->last_sense_em) {
        return;
    }
    m->last_sense_em = sense;
    m->ptt = sense ? 2u : 0u;    /* the PTT byte takes the sense bit (P3.25 & 2) */
    (void)sip(m, SIP_CMD_INFO, sense ? "EOM1" : "EOM0");
    if (m->cfg.debug_level > 0) {
        say(m, 1, "sending E+M %u by SIP", sense);
    }
}

void modes_a_periodic(struct modes_a *m)
{
    if (m->busy) {
        return;
    }
    m->busy = true;
    const int cs = call_state(m);
    if (m->hal.link_ready(m->hal.ctx)) {
        m->hal.led_set(m->hal.ctx, 0,
                       m->in.contact_resolving ? MODES_A_LED_RESOLVING : MODES_A_LED_ON);
        if (m->mode == MODES_A_TRANSPARENT) {
            transparent_send_em(m, cs);
            if (m->cfg.control_panel) {
                if (cs == SIP_STATE_IDLE || cs == SIP_STATE_ERROR) {
                    pin_p326(m, false);
                }
                panel_supervise_basic(m, cs);
            } else {
                radio_supervise_transparent(m, cs);
            }
        } else {
            sync_8v(m, cs);
            if (m->cfg.control_panel) {
                if (m->mode == MODES_A_IC7100) {
                    panel_supervise_ic7100(m, cs);
                } else {
                    panel_supervise_basic(m, cs);
                }
            } else if (m->mode == MODES_A_IC7100) {
                radio_supervise_ic7100(m, cs);
            } else {
                radio_supervise_cat(m, cs);
            }
        }
    }
    m->busy = false;
}
