/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Program modes 5-9. */
#include "modes_b.h"
#include "io/ptt_marker.h"
#include "util/fmt.h"

#include <stdarg.h>
#include <string.h>

enum {
    CR = 0x0d,
    CIV_START = 0xfe,
    CIV_END = 0xfd,
    LED_CALL = 1,
    LED_BLINK_ERROR = 0xf0f,
    LED_IN_CALL = 0xffff,
    ERR_LED_BLINKING = 2,
    FRAME_CAP = 250,
    UNKNOWN_LEVEL = 2,
    CONN_REQ_CONNECT = 1,
    CONN_REQ_HANGUP = 2,
    CONN_REQ_DELAYED = 0x11,
    POLL_HOLDOFF_MS = 100,
    POLL_HOLDOFF_AFTER_RX_MS = 0xaa,
    REPEAT_PERIOD = 15,
    MODE9_WINDOW_TICKS = 50,
    MODE9_POWER_CYCLE_TICKS = 6,
    MODE9_NO_COMM_TICKS = 50,
    MODE9_WATCHDOG_TICKS = 10,
};



uint16_t modes_b_ptt_release_ticks(uint8_t packet_ms, uint8_t jitter_packets)
{
    unsigned total = (unsigned)packet_ms * jitter_packets;
    return (uint16_t)(total / 10u + 1u);
}

/* ---- small helpers ---------------------------------------------------- */

static enum modes_b_call call_state(const struct modes_b *m)
{
    return m->hal.call_state(m->hal.ctx);
}

static bool in_call(const struct modes_b *m) { return call_state(m) == MODES_B_CALL_IN_CALL; }

static void put(const struct modes_b *m, uint8_t byte) { m->hal.com_write(m->hal.ctx, byte); }

static void tx_bracket(const struct modes_b *m, bool begin)
{
    if (m->hal.com_tx != NULL) {
        m->hal.com_tx(m->hal.ctx, begin);
    }
}

static bool pin(const struct modes_b *m, enum modes_b_pin p) { return m->hal.pin_read(m->hal.ctx, p); }

static void pin_set(const struct modes_b *m, enum modes_b_pin p, bool high)
{
    m->hal.pin_write(m->hal.ctx, p, high);
}

static void led(const struct modes_b *m, unsigned index, uint16_t pattern)
{
    m->hal.led(m->hal.ctx, index, pattern);
}

static void logf_(const struct modes_b *m, const char *fmt, ...)
{
    char text[96];
    va_list ap;

    if (m->hal.log == NULL) {
        return;
    }
    va_start(ap, fmt);
    (void)fmt_vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    m->hal.log(m->hal.ctx, LOG_TAG(LOG_RADIO, LOG_DEBUG), text);
}

static void info(const struct modes_b *m, const char *text) { m->hal.sip_info(m->hal.ctx, text); }

static void start_call(struct modes_b *m)
{
    m->hal.sip_call(m->hal.ctx);
    m->cooldown = MODES_B_CALL_COOLDOWN;
}

static void start_hangup(struct modes_b *m)
{
    logf_(m, "CP-> off requested, hanging up");
    m->hal.sip_hangup(m->hal.ctx);
    m->cooldown = MODES_B_HANGUP_COOLDOWN;
}

static void retry_call(struct modes_b *m, enum modes_b_call state)
{
    logf_(m, "CP-> radio wanted on, calling again (call state %d)", (int)state);
    m->hal.sip_force_error(m->hal.ctx);
    start_call(m);
}

static void send_keepalive(struct modes_b *m)
{
    m->keepalive = (uint8_t)(m->keepalive - 1u);
    if (m->keepalive == 0) {
        m->keepalive = MODES_B_KEEPALIVE_TICKS;
        put(m, 0xff);
        put(m, CR);
        if (m->cfg.debug_level != 0) {
            logf_(m, m->cfg.panel ? "CP-> sending keep-alive FF 0D" : "R-> sending keep-alive FF 0D");
        }
    }
}

/* LED 1 and the error-blink flag, as set at the end of most periodic paths. */
static void call_led(struct modes_b *m, uint16_t pattern)
{
    m->err_led = 0;
    led(m, LED_CALL, pattern);
}

static void blink_error_led(struct modes_b *m)
{
    if (m->err_led == 0) {
        m->err_led = ERR_LED_BLINKING;
        led(m, LED_CALL, LED_BLINK_ERROR);
    }
}

/* Every SIP radio-data entry first ends an error blink. */
static void clear_error_blink(struct modes_b *m)
{
    if (m->err_led != 0) {
        m->err_led = 0;
        led(m, LED_CALL, in_call(m) ? LED_IN_CALL : 0);
    }
}

/* Reading it consumes the latches. Only modes 6 and 7 use it here. */
static bool power_request(struct modes_b *m)
{
    bool key = m->power_key_latch;
    m->power_key_latch = false;
    if (m->disconnect_latch) {
        m->disconnect_latch = false;
        if (in_call(m)) {
            return true;
        }
    }
    if (m->cfg.mode == MODES_B_AURORA) {
        return !pin(m, MODES_B_PIN_P0_11) || key;
    }
    return pin(m, MODES_B_PIN_P3_25) || key;
}

static bool reconnect_due(struct modes_b *m)
{
    return power_request(m) || m->reconnect_wanted;
}

/* ---- PTT -------------------------------------------------------------- */

static void ptt_release_cancel(struct modes_b *m)
{
    m->release_pending = false;
    m->release_left = 0;
}

/* Drive the radio's PTT. Panels ignore it. */
void modes_b_ptt(struct modes_b *m, uint8_t level, bool from_keyer)
{
    if (!from_keyer) {
        ptt_release_cancel(m);
    }
    if (m->cfg.panel) {
        return;
    }
    if (m->ptt_out == level) {
        if (level == 0) {
            m->keyer_ptt = false;
            m->rtp_ptt = 0;
        }
        return;
    }
    if (from_keyer) {
        if (m->rtp_ptt != 0) {
            return;
        }
        m->keyer_ptt = level != 0;
    } else {
        if (m->keyer_ptt) {
            return;
        }
        m->rtp_ptt = level;
    }
    m->ptt_out = level;
    m->tx_memo = level;
    logf_(m, "R-> PTT %u (%s)", (unsigned)level, from_keyer ? "keyer" : "rtp");
    if (m->cfg.mode == MODES_B_ICE2820 && m->hal.pulse_play != NULL) {
        if (level != 0) {
            m->hal.pulse_play(m->hal.ctx, ptt_marker_on, PTT_MARKER_LEN, 0);
        } else {
            m->hal.pulse_play(m->hal.ctx, ptt_marker_off, PTT_MARKER_LEN, 4);
        }
    }
    pin_set(m, MODES_B_PIN_P3_26, level != 0);
}

static void ptt_set(struct modes_b *m, uint8_t level) { modes_b_ptt(m, level, false); }

static void ptt_release_later(struct modes_b *m)
{
    if (!m->release_pending) {
        m->release_left = m->cfg.ptt_release_ticks;
    }
    m->release_pending = true;
}

/* Panel: PTT input changed -> INFO PTT1/PTT0 and speaker mute. */
static void ptt_poll(struct modes_b *m)
{
    bool now = m->hal.ptt_input(m->hal.ctx);
    if (now != m->ptt_sent) {
        m->ptt_sent = now;
        m->ptt_out = now ? 1 : 0;
        info(m, now ? "PTT1" : "PTT0");
        m->hal.speaker_mute(m->hal.ctx, now);
        if (m->cfg.debug_level != 0) {
            logf_(m, "sending PTT %d by SIP", now ? 1 : 0);
        }
    }
}

/* ---- init ------------------------------------------------------------- */

void modes_b_init(struct modes_b *m, const struct modes_b_hal *hal, const struct modes_b_config *cfg)
{
    memset(m, 0, sizeof *m);
    m->hal = *hal;
    m->cfg = *cfg;
    m->keepalive = MODES_B_KEEPALIVE_TICKS;
    m->v8_last = UNKNOWN_LEVEL;
    m->cooldown = (cfg->mode == MODES_B_ICE2820) ? 0 : MODES_B_CALL_COOLDOWN;
    if (cfg->mode == MODES_B_ICE2820) {
        m->head_watchdog = MODE9_WATCHDOG_TICKS;
    }
    if (cfg->mode == MODES_B_AURORA && !cfg->panel) {
        hal->uart_tx_connect(hal->ctx, true);
        hal->pin_write(hal->ctx, MODES_B_PIN_P1_30, false);
    }
}

/* ---- SIP radio data --------------------------------------------------- */

/* Shared SIP radio-data handling, as far as modes 5-9 are concerned. */
static void sip_common(struct modes_b *m, const char *text)
{
    if (m->cfg.panel && strcmp(text, "RemoteDisconnect") == 0 && in_call(m)) {
        m->power_off_request = true;
        m->disconnect_latch = true;
        m->remote_hangup = 1;
        m->conn_req = (m->cfg.mode == MODES_B_TS2000) ? CONN_REQ_CONNECT : CONN_REQ_HANGUP;
    }
    if (m->cfg.mode != MODES_B_AURORA && m->cfg.mode != MODES_B_IC2725) {
        return;
    }
    if (m->cfg.panel) {
        if (strcmp(text, "8VOn") == 0) {
            pin_set(m, MODES_B_PIN_P3_26, true);
        } else if (strcmp(text, "8VOff") == 0) {
            pin_set(m, MODES_B_PIN_P3_26, false);
        }
    } else if (strncmp(text, "8VOn", 4) == 0) {
        ptt_set(m, strcmp(text, "8VOnFSK") == 0 ? 2 : 1);
    } else if (strcmp(text, "8VOff") == 0) {
        ptt_release_later(m);
    }
}

void modes_b_sip_data(struct modes_b *m, const char *text)
{
    clear_error_blink(m);
    if (m->cfg.panel) {
        sip_common(m, text);
        return;
    }
    switch (m->cfg.mode) {
    case MODES_B_TS480:
    case MODES_B_TS2000:
        if (strcmp(text, "PTT1") == 0 || strcmp(text, "8VOn") == 0) {
            if (m->cfg.debug_level != 0) {
                logf_(m, "PTT 1 received");
            }
            ptt_set(m, 1);
        } else if (strcmp(text, "PTT0") == 0 || strcmp(text, "8VOff") == 0) {
            if (m->cfg.debug_level != 0) {
                logf_(m, "PTT 0 received");
            }
            ptt_release_later(m);
        } else {
            sip_common(m, text);
        }
        break;
    case MODES_B_ICE2820:
        if (strcmp(text, "PTT1") == 0) {
            if (m->cfg.debug_level != 0) {
                logf_(m, "PTT 1 received");
            }
            ptt_set(m, 1);
        } else if (strcmp(text, "PTT0") == 0) {
            if (m->cfg.debug_level != 0) {
                logf_(m, "PTT 0 received");
            }
            ptt_release_later(m);
        } else {
            sip_common(m, text);
        }
        break;
    case MODES_B_AURORA:
        if (m->cfg.debug_level >= 3) {
            logf_(m, "SIP INFO: %s", text);
        }
        if (strcmp(text, "PTT1") == 0) {
            if (m->cfg.debug_level != 0) {
                logf_(m, "PTT 1 received");
            }
            ptt_set(m, 1);
        } else if (strcmp(text, "PTT0") == 0) {
            if (m->cfg.debug_level != 0) {
                logf_(m, "PTT 0 received");
            }
            ptt_release_later(m);
        } else if (strcmp(text, "ONOFF1") == 0) {
            if (!pin(m, MODES_B_PIN_P3_25)) {
                m->hal.uart_tx_connect(m->hal.ctx, false);
            }
            if (m->cfg.debug_level != 0) {
                logf_(m, "on/off 1 received");
            }
        } else if (strcmp(text, "ONOFF0") == 0) {
            m->hal.uart_tx_connect(m->hal.ctx, true);
            if (m->cfg.debug_level != 0) {
                logf_(m, "on/off 0 received");
            }
        } else if (strcmp(text, "HOOK1") == 0) {
            pin_set(m, MODES_B_PIN_P1_30, true);
            if (m->cfg.debug_level != 0) {
                logf_(m, "hook 1 received");
            }
        } else if (strcmp(text, "HOOK0") == 0) {
            pin_set(m, MODES_B_PIN_P1_30, false);
            if (m->cfg.debug_level != 0) {
                logf_(m, "hook 0 received");
            }
        } else {
            sip_common(m, text);
        }
        break;
    case MODES_B_IC2725:
        m->activity = MODES_B_ACTIVITY_TICKS;
        sip_common(m, text);
        break;
    }
}

void modes_b_note_sip_error(struct modes_b *m) { m->sip_error_latch = true; }

/* ---- serial rx -------------------------------------------------------- */

static void forward_raw(struct modes_b *m)
{
    if (in_call(m)) {
        m->hal.udp_send(m->hal.ctx, MODES_B_UDP_RAW, m->rx, m->rx_len);
    }
    m->rx_len = 0;
}

/* Modes 5 and 8: CR-terminated frames, one frame per call. */
static void cr_serial_poll(struct modes_b *m)
{
    for (int c = m->hal.com_read(m->hal.ctx); c != -1; c = m->hal.com_read(m->hal.ctx)) {
        if (c != CR) {
            if (m->rx_len < FRAME_CAP) {
                m->rx[m->rx_len++] = (uint8_t)c;
            }
            continue;
        }
        m->rx[m->rx_len++] = CR;
        if (m->cfg.panel) {
            const uint8_t *f = m->rx;
            size_t n = m->rx_len;
            m->head_alive = 2;
            if (m->cfg.mode == MODES_B_TS480) {
                if (n == 3 && (f[0] == '0' || f[0] == 0x80) && f[2] == CR) {
                    if (f[1] == '1' || f[1] == 'B' || f[1] == 'A' || f[1] == 'E') {
                        m->conn_req = CONN_REQ_CONNECT;
                    }
                    if (f[1] == '0') {
                        m->conn_req = CONN_REQ_DELAYED;
                    }
                }
            } else if (n >= 3 && f[n - 3] == 0x80) {
                if (f[n - 2] == '0') {
                    m->conn_req = CONN_REQ_CONNECT;
                } else if (f[n - 2] == '1') {
                    m->conn_req = CONN_REQ_HANGUP;
                }
            }
        }
        forward_raw(m);
        return;
    }
}

/* Mode 6: chunks of up to 250 bytes, forwarded as read. */
static void v8_mirror(struct modes_b *m, enum modes_b_call state);

static void aurora_serial_poll(struct modes_b *m)
{
    v8_mirror(m, call_state(m));
    if (!pin(m, MODES_B_PIN_P3_26)) {
        m->mute_from_head = false;
    }
    m->rx_len = 0;
    for (int c = m->hal.com_read(m->hal.ctx); c != -1; c = m->hal.com_read(m->hal.ctx)) {
        m->rx[m->rx_len++] = (uint8_t)c;
        if (m->rx_len >= FRAME_CAP) {
            break;
        }
    }
    if (m->rx_len == 0) {
        return;
    }
    /* Bytes 2 and 3 are tested whatever the chunk length: a short chunk sees what the previous one left there. */
    if (m->rx[0] == '!' && m->rx[2] == 0x08 && m->rx[3] == 0xff) {
        m->power_off_request = true;
    }
    if (m->cfg.panel) {
        m->head_alive = 2;
    }
    if (!in_call(m)) {
        m->rx_len = 0;
        return;
    }
    if (m->rx[0] != 0) {
        m->mute_from_head = true;
    }
    forward_raw(m);
}

static size_t civ_length(const struct modes_b *m)
{
    size_t n = 0;
    while (n < m->rx_len && m->rx[n] != CIV_END) {
        ++n;
    }
    return n;
}

static void civ_send(struct modes_b *m, size_t n)
{
    m->hal.udp_send(m->hal.ctx, MODES_B_UDP_CIV, m->rx, n);
}

static void mute_and_ptt(struct modes_b *m, bool on)
{
    m->ptt_out = on ? 1 : 0;
    m->hal.speaker_mute(m->hal.ctx, on);
}

/* Mode 7 panel frame inspection; returns true when the frame is to be sent. */
static bool ic2725_panel_frame(struct modes_b *m, size_t n)
{
    const uint8_t *f = m->rx;
    if (n == 2 && f[0] == 0x08 && (f[1] & 0xfb) == 0x40) {
        m->conn_req = in_call(m) ? CONN_REQ_DELAYED : CONN_REQ_CONNECT;
    } else if (n == 3 && f[0] == 0x08 && f[1] == 0x08) {
        if (f[2] == 0x88) {
            mute_and_ptt(m, true);
        } else if (f[2] == 0x08) {
            mute_and_ptt(m, false);
        }
    }
    return n != 0;
}

static bool r2500_panel_frame(struct modes_b *m, size_t n)
{
    const uint8_t *f = m->rx;
    if (n == 2 && f[0] == 0 && f[1] == 0) {
        ++m->comm_test;
        if (m->comm_test <= 999) {
            return false;
        }
        m->comm_test = 0;
        return true;
    }
    if (n >= 2 && f[0] == 0x00 && f[1] == 0x03) {
        mute_and_ptt(m, true);
    } else if (n >= 2 && f[0] == 0x00 && f[1] == 0x02) {
        mute_and_ptt(m, false);
    }
    return n != 0;
}

static void ic2725_serial_poll(struct modes_b *m)
{
    if (!m->cfg.ic2725) {
        if (!in_call(m)) {
            return;
        }
        if (!m->cfg.panel && pin(m, MODES_B_PIN_P3_25) && m->poll_holdoff_ms == 0) {
            static const uint8_t poll[4] = {CIV_START, 0x00, 0x00, CIV_END};
            m->poll_holdoff_ms = POLL_HOLDOFF_MS;
            tx_bracket(m, true);
            for (size_t i = 0; i < sizeof poll; ++i) {
                put(m, poll[i]);
            }
            tx_bracket(m, false);
        }
    }
    for (int c = m->hal.com_read(m->hal.ctx); c != -1; c = m->hal.com_read(m->hal.ctx)) {
        if (c == CIV_START) {
            m->rx_len = 0;
            continue;
        }
        if (c != CIV_END) {
            if (m->rx_len < FRAME_CAP) {
                m->rx[m->rx_len++] = (uint8_t)c;
            }
            continue;
        }
        m->rx[m->rx_len++] = CIV_END;
        size_t n = civ_length(m);
        m->rx_len = 0;
        if (m->cfg.panel) {
            m->head_alive = 2;
            if (!(m->cfg.ic2725 ? ic2725_panel_frame(m, n) : r2500_panel_frame(m, n))) {
                return;
            }
        }
        civ_send(m, n);
        return;
    }
}

static void ice2820_serial_poll(struct modes_b *m)
{
    for (int c = m->hal.com_read(m->hal.ctx); c != -1; c = m->hal.com_read(m->hal.ctx)) {
        if (c == CIV_START) {
            m->rx_len = 0;
            m->rx_gate = true;
            continue;
        }
        if (c != CIV_END) {
            if (m->rx_gate && m->rx_len < FRAME_CAP) {
                m->rx[m->rx_len++] = (uint8_t)c;
            }
            continue;
        }
        m->rx[m->rx_len++] = CIV_END;
        m->rx_gate = false;
        size_t n = civ_length(m);
        m->rx_len = 0;
        if (!m->cfg.panel) {
            civ_send(m, n);
            return;
        }
        m->head_watchdog = MODE9_WATCHDOG_TICKS;
        m->head_alive = 2;
        if (n == 1 && m->rx[0] == 0xf0) {
            m->conn_req = CONN_REQ_CONNECT;
        }
        /* The radio's 08 00 poll is dropped while the 5 s window is open. */
        if (n == 2 && in_call(m) && m->window != 0 && m->rx[0] == 0x08 && m->rx[1] == 0x00) {
            return;
        }
        m->window = MODE9_WINDOW_TICKS;
        if (n == 2 && m->rx[0] == 0x01 && m->rx[1] == 0x10) {
            m->conn_req = 3;
        }
        civ_send(m, n);
        return;
    }
}

void modes_b_serial_poll(struct modes_b *m)
{
    switch (m->cfg.mode) {
    case MODES_B_TS480:
    case MODES_B_TS2000:
        cr_serial_poll(m);
        break;
    case MODES_B_AURORA:
        aurora_serial_poll(m);
        break;
    case MODES_B_IC2725:
        ic2725_serial_poll(m);
        break;
    case MODES_B_ICE2820:
        ice2820_serial_poll(m);
        break;
    }
}

/* ---- 8V mirror (mode 7 R2500 and mode 6) ------------------------------ */

static void v8_mirror(struct modes_b *m, enum modes_b_call state)
{
    bool fsk = m->hal.fsk_active != NULL && m->hal.fsk_active(m->hal.ctx);
    if (m->cfg.panel) {
        if (state == MODES_B_CALL_IDLE || state == MODES_B_CALL_ERROR) {
            pin_set(m, MODES_B_PIN_P3_26, false);
        }
        if (state != MODES_B_CALL_IN_CALL) {
            m->v8_last = UNKNOWN_LEVEL;
            return;
        }
        if (m->cfg.mode == MODES_B_AURORA) {
            return;
        }
        uint8_t now = m->hal.ptt_input(m->hal.ctx) ? 1 : 0;
        if (m->v8_last == now) {
            return;
        }
        m->v8_last = now;
        info(m, now ? (fsk ? "8VOnFSK" : "8VOn") : (fsk ? "8VOffFSK" : "8VOff"));
        m->ptt_out = now;
        if (!fsk) {
            m->hal.speaker_mute(m->hal.ctx, now != 0);
        }
        return;
    }
    if (state != MODES_B_CALL_IN_CALL) {
        m->v8_last = UNKNOWN_LEVEL;
        return;
    }
    uint8_t now = pin(m, MODES_B_PIN_P3_25) ? 1 : 0;
    if (m->cfg.mode == MODES_B_AURORA && now != 0) {
        m->hal.uart_tx_connect(m->hal.ctx, true);
    }
    if (m->v8_last != now) {
        info(m, now ? "8VOn" : "8VOff");
        m->v8_last = now;
    }
}

/* ---- UDP rx ----------------------------------------------------------- */

static void put_until(const struct modes_b *m, const uint8_t *p, size_t len, uint8_t stop)
{
    for (size_t i = 0; i < len && p[i] != stop; ++i) {
        put(m, p[i]);
    }
}

void modes_b_udp_rx(struct modes_b *m, const uint8_t *dgram, size_t len)
{
    if (len == 0 || dgram[0] != 0 || !in_call(m)) {
        return;
    }
    const uint8_t *p = dgram + 1;
    size_t plen = len - 1;

    switch (m->cfg.mode) {
    case MODES_B_TS480:
    case MODES_B_TS2000:
        if (m->cfg.panel) {
            tx_bracket(m, true);
        } else {
            m->activity = MODES_B_ACTIVITY_TICKS;
            clear_error_blink(m);
        }
        put_until(m, p, plen, CR);
        put(m, CR);
        if (m->cfg.panel) {
            tx_bracket(m, false);
        }
        break;
    case MODES_B_AURORA:
        if (m->cfg.panel) {
            if (!m->mute_from_head) {
                return;
            }
        } else {
            clear_error_blink(m);
        }
        tx_bracket(m, true);
        for (size_t i = 0; i < plen; ++i) {
            put(m, p[i]);
        }
        tx_bracket(m, false);
        break;
    case MODES_B_IC2725:
    case MODES_B_ICE2820:
        if (plen == 0 || p[0] != CIV_START) {
            return;
        }
        if (m->cfg.mode == MODES_B_ICE2820) {
            m->no_comm = 0;
        }
        tx_bracket(m, true);
        put(m, CIV_START);
        if (!m->cfg.panel) {
            m->activity = MODES_B_ACTIVITY_TICKS;
            clear_error_blink(m);
            if (m->cfg.mode == MODES_B_IC2725 && m->cfg.ic2725) {
                m->repeat_left = REPEAT_PERIOD;
                /* Both patterns need bytes p[1..]; shorter datagrams do not match. */
                if (plen >= 3 && p[1] == 0x08 && p[2] == 0x08) {
                    if (plen >= 5 && p[3] == 0x88 && p[4] == CIV_END) {
                        m->ptt_out = 1;
                        if (m->cfg.debug_level >= 2) {
                            logf_(m, "radio reports PTT on");
                        }
                    } else if (plen >= 5 && p[3] == 0x08 && p[4] == CIV_END) {
                        m->ptt_out = 0;
                        if (m->cfg.debug_level >= 2) {
                            logf_(m, "radio reports PTT off");
                        }
                    }
                } else if (plen >= MODES_B_REPEAT_FRAME && p[1] == 0x00) {
                    /* The 14 byte frame is copied from p[1] even when the datagram
                     * ends one byte earlier; bytes past the end are zero here. */
                    size_t have = plen - 1;
                    memset(m->repeat_frame, 0, sizeof m->repeat_frame);
                    memcpy(m->repeat_frame, p + 1,
                           have < MODES_B_REPEAT_FRAME ? have : (size_t)MODES_B_REPEAT_FRAME);
                }
            }
        }
        put_until(m, p + 1, plen - 1, CIV_END);
        put(m, CIV_END);
        tx_bracket(m, false);
        if (m->cfg.mode == MODES_B_IC2725) {
            m->poll_holdoff_ms = POLL_HOLDOFF_AFTER_RX_MS;
        }
        break;
    }
}

/* ---- periodic: shared radio-side states -------------------------------- */

/* Returns true when the state was handled here (3, 6), false for 0 and 2. */
static bool radio_answer_or_error(struct modes_b *m, enum modes_b_call state)
{
    if (state == 3) {
        logf_(m, "R-> incoming call, answering");
        if (m->hal.sip_answer(m->hal.ctx) == MODES_B_CALL_IN_CALL) {
            uint8_t quality = m->hal.peer_audio_quality(m->hal.ctx);
            logf_(m, "R-> link up, radio on, audio quality %d", (int)quality);
            m->hal.audio_set_coding(m->hal.ctx, quality);
            m->radio_on_sent = false;
            call_led(m, 0);
        }
        return true;
    }
    if (state == MODES_B_CALL_ERROR) {
        if (m->cfg.mode == MODES_B_ICE2820 && pin(m, MODES_B_PIN_P3_25)) {
            logf_(m, "R-> call error, radio off");
        }
        m->radio_on_sent = false;
        blink_error_led(m);
        return true;
    }
    return false;
}

static void audio_once(struct modes_b *m)
{
    if (!m->audio_set) {
        m->audio_set = true;
        logf_(m, "CP-> link up, audio quality %d", (int)m->cfg.audio_quality);
        m->hal.audio_set_coding(m->hal.ctx, m->cfg.audio_quality);
    }
}

static bool reconnect_wanted_idle(const struct modes_b *m)
{
    return m->reconnect_wanted && !m->operator_hangup;
}

/* ---- periodic: modes 5 and 8 ------------------------------------------ */

static void cr_radio_tick(struct modes_b *m, enum modes_b_call state, uint8_t on_byte)
{
    if (state == MODES_B_CALL_IDLE) {
        if (m->radio_on_sent) {
            m->activity = 0;
            m->radio_on_sent = false;
        }
        call_led(m, 0);
    } else if (state == MODES_B_CALL_IN_CALL) {
        if (!m->radio_on_sent) {
            put(m, on_byte);
            put(m, '1');
            put(m, CR);
            m->radio_on_sent = true;
            logf_(m, on_byte == 0x80 ? "R-> sending radio on: 80 31 0D"
                                     : "R-> sending radio on: 30 31 0D");
        }
        send_keepalive(m);
        call_led(m, LED_IN_CALL);
    } else {
        radio_answer_or_error(m, state);
    }
}

static void ts480_panel_tick(struct modes_b *m, enum modes_b_call state)
{
    pin_set(m, MODES_B_PIN_P3_26, true);
    if (m->cooldown != 0) {
        --m->cooldown;
    }
    if (m->conn_req >= 3) {
        --m->conn_req;
    }
    bool wanted = m->conn_req == CONN_REQ_CONNECT || reconnect_wanted_idle(m);
    if (state == MODES_B_CALL_IN_CALL) {
        ptt_poll(m);
        audio_once(m);
        if (m->cooldown == 0 && m->conn_req == CONN_REQ_HANGUP) {
            m->conn_req = 0;
            start_hangup(m);
        }
        send_keepalive(m);
        call_led(m, LED_IN_CALL);
    } else if (state == MODES_B_CALL_ERROR) {
        m->audio_set = false;
        if (m->cooldown == 0 && wanted) {
            logf_(m, "CP-> radio wanted on, calling again after an error");
            m->conn_req = 0;
            start_call(m);
        }
        blink_error_led(m);
    } else if (state == MODES_B_CALL_IDLE) {
        m->audio_set = false;
        if (m->cooldown == 0 && wanted) {
            if (m->cfg.reconnect_on_idle) {
                m->reconnect_wanted = true;
            }
            logf_(m, "CP-> radio wanted on, calling from idle");
            m->conn_req = 0;
            start_call(m);
        }
        call_led(m, 0);
    } else if (m->cooldown == 0 && wanted) {
        m->conn_req = 0;
        retry_call(m, state);
    }
}

static void ts2000_panel_tick(struct modes_b *m, enum modes_b_call state)
{
    pin_set(m, MODES_B_PIN_P3_26, true);
    if (m->cooldown != 0) {
        --m->cooldown;
    }
    bool wanted = m->conn_req == CONN_REQ_HANGUP;
    if (state == MODES_B_CALL_IN_CALL) {
        ptt_poll(m);
        audio_once(m);
        if (m->cooldown == 0 && m->conn_req == CONN_REQ_CONNECT) {
            m->conn_req = 0;
            start_hangup(m);
        }
        send_keepalive(m);
        call_led(m, LED_IN_CALL);
    } else if (state == MODES_B_CALL_ERROR) {
        m->audio_set = false;
        if (m->cooldown == 0 && wanted) {
            logf_(m, "CP-> radio wanted on, calling again after an error");
            m->conn_req = 0;
            start_call(m);
        }
        blink_error_led(m);
    } else if (state == MODES_B_CALL_IDLE) {
        m->audio_set = false;
        if (m->cooldown == 0 && wanted) {
            logf_(m, "CP-> radio wanted on, calling from idle");
            m->conn_req = 0;
            start_call(m);
        }
        call_led(m, 0);
    } else if (m->cooldown == 0 && wanted) {
        m->conn_req = 0;
        retry_call(m, state);
    }
}

/* ---- periodic: mode 6 -------------------------------------------------- */

static void aurora_panel_tick(struct modes_b *m, enum modes_b_call state)
{
    if (state == MODES_B_CALL_IDLE) {
        m->audio_set = false;
        if (m->cooldown == 0 && reconnect_due(m) && !m->operator_hangup) {
            logf_(m, "CP-> radio wanted on, calling from idle");
            m->reconnect_wanted = true;
            start_call(m);
            m->display_on = false;
            m->ptt_sent = false;
            m->hook_level = false;
        }
        call_led(m, 0);
    } else if (state == MODES_B_CALL_IN_CALL) {
        ptt_poll(m);
        bool hook = pin(m, MODES_B_PIN_P1_30);
        if (hook != m->hook_level) {
            m->hook_level = hook;
            info(m, hook ? "HOOK1" : "HOOK0");
        }
        if (!m->audio_set) {
            info(m, "ONOFF1");
            audio_once(m);
        }
        if (pin(m, MODES_B_PIN_P3_26)) {
            m->display_on = true;
        } else if (m->display_on) {
            m->display_on = false;
            m->reconnect_wanted = false;
            m->hal.sip_hangup(m->hal.ctx);
        } else if (m->cooldown == 0) {
            start_hangup(m);
            m->cooldown = MODES_B_CALL_COOLDOWN;
        }
        if (m->power_off_request) {
            m->power_off_request = false;
            if (m->cooldown == 0 && pin(m, MODES_B_PIN_P1_25)) {
                m->reconnect_wanted = false;
                start_hangup(m);
            }
        }
        call_led(m, LED_IN_CALL);
    } else if (state == MODES_B_CALL_ERROR) {
        m->audio_set = false;
        if (m->cooldown == 0 && reconnect_due(m) && !m->operator_hangup) {
            logf_(m, "CP-> radio wanted on, calling again after an error");
            start_call(m);
        }
        blink_error_led(m);
    } else if (m->cooldown == 0 && reconnect_due(m) && !m->operator_hangup) {
        retry_call(m, state);
    }
}

static void aurora_radio_tick(struct modes_b *m, enum modes_b_call state)
{
    if (state == MODES_B_CALL_IDLE) {
        if (m->radio_on_sent) {
            m->activity = 0;
            m->radio_on_sent = false;
        }
        m->hal.uart_tx_connect(m->hal.ctx, true);
        call_led(m, 0);
    } else if (state == MODES_B_CALL_IN_CALL) {
        if (!m->radio_on_sent && pin(m, MODES_B_PIN_P3_25)) {
            m->radio_on_sent = true;
        }
        m->cooldown = MODES_B_CALL_COOLDOWN;
        call_led(m, LED_IN_CALL);
    } else if (state == MODES_B_CALL_ERROR) {
        m->hal.uart_tx_connect(m->hal.ctx, true);
        radio_answer_or_error(m, state);
    } else {
        radio_answer_or_error(m, state);
    }
}

/* ---- periodic: mode 7 -------------------------------------------------- */

static void ic2725_panel_tick(struct modes_b *m, enum modes_b_call state)
{
    const bool v2725 = m->cfg.ic2725;
    if (m->cooldown != 0) {
        if (v2725 || !power_request(m)) {
            --m->cooldown;
        }
    }
    if (m->conn_req >= 3) {
        --m->conn_req;
    }
    if (v2725) {
        pin_set(m, MODES_B_PIN_P3_26, true);
    }
    if (state == MODES_B_CALL_IN_CALL) {
        audio_once(m);
        if (v2725) {
            if (m->cooldown == 0 && m->conn_req == CONN_REQ_HANGUP) {
                m->conn_req = 0;
                m->reconnect_wanted = false;
                start_hangup(m);
                pin_set(m, MODES_B_PIN_P3_26, false);
            }
        } else if (m->cooldown == 0 && power_request(m)) {
            m->reconnect_wanted = false;
            start_hangup(m);
        }
        call_led(m, LED_IN_CALL);
    } else if (state == MODES_B_CALL_IDLE) {
        m->audio_set = false;
        if (m->cooldown == 0) {
            if (v2725 && m->conn_req == CONN_REQ_CONNECT) {
                logf_(m, "CP-> radio wanted on, calling from idle");
                m->conn_req = 0;
                start_call(m);
            } else if (!v2725 && reconnect_due(m) && !m->operator_hangup) {
                logf_(m, "CP-> radio wanted on, calling from idle");
                m->reconnect_wanted = true;
                start_call(m);
            }
        }
        call_led(m, 0);
    } else if (state == MODES_B_CALL_ERROR) {
        if (v2725 && m->sip_error_latch) {
            pin_set(m, MODES_B_PIN_P3_26, false);
            m->sip_error_latch = false;
        }
        m->audio_set = false;
        if (m->cooldown == 0) {
            if (v2725 && m->conn_req == CONN_REQ_CONNECT) {
                logf_(m, "CP-> radio wanted on, calling again after an error");
                m->conn_req = 0;
                start_call(m);
            } else if (!v2725 && reconnect_due(m) && !m->operator_hangup) {
                logf_(m, "CP-> radio wanted on, calling again after an error");
                start_call(m);
            }
        }
        blink_error_led(m);
    } else if (m->cooldown == 0) {
        if (v2725) {
            if (m->conn_req == CONN_REQ_CONNECT) {
                m->conn_req = 0;
                retry_call(m, state);
            }
        } else if (reconnect_due(m) && !m->operator_hangup) {
            retry_call(m, state);
        }
    }
}

static void ic2725_radio_tick(struct modes_b *m, enum modes_b_call state)
{
    const bool v2725 = m->cfg.ic2725;
    if (state == MODES_B_CALL_IDLE) {
        if (v2725) {
            if (m->radio_on_sent) {
                m->repeat_left = 0;
                m->activity = 0;
            }
        } else {
            pin_set(m, MODES_B_PIN_P3_26, false);
        }
        m->radio_on_sent = false;
        call_led(m, 0);
    } else if (state == MODES_B_CALL_IN_CALL) {
        if (!m->radio_on_sent && (v2725 || pin(m, MODES_B_PIN_P3_25))) {
            m->radio_on_sent = true;
        }
        call_led(m, LED_IN_CALL);
    } else if (state == 3) {
        if (m->hal.sip_answer(m->hal.ctx) == MODES_B_CALL_IN_CALL) {
            static const uint8_t power_on[8] = {0xfe, 0x08, 0x40, 0xfd, 0xfe, 0x04, 0x09, 0xfd};
            m->hal.audio_set_coding(m->hal.ctx, m->hal.peer_audio_quality(m->hal.ctx));
            pin_set(m, MODES_B_PIN_P3_26, true);
            m->radio_on_sent = false;
            call_led(m, 0);
            if (v2725) {
                for (size_t i = 0; i < sizeof power_on; ++i) {
                    put(m, power_on[i]);
                }
            }
        }
    } else if (state == MODES_B_CALL_ERROR) {
        if (v2725) {
            if (m->radio_on_sent) {
                m->repeat_left = 0;
            }
        } else {
            pin_set(m, MODES_B_PIN_P3_26, false);
        }
        m->radio_on_sent = false;
        blink_error_led(m);
    }
}

/* ---- periodic: mode 9 -------------------------------------------------- */

static void ice2820_panel_tick(struct modes_b *m, enum modes_b_call state)
{
    if (m->power_cycle != 0) {
        pin_set(m, MODES_B_PIN_P3_26, false);
    } else {
        if (!pin(m, MODES_B_PIN_P3_26)) {
            m->no_comm = MODE9_NO_COMM_TICKS;
        }
        pin_set(m, MODES_B_PIN_P3_26, true);
    }
    if (m->head_watchdog != 0 && --m->head_watchdog == 0 && state == MODES_B_CALL_IN_CALL) {
        m->conn_req = CONN_REQ_HANGUP;
    }
    if (m->cooldown != 0) {
        --m->cooldown;
    }
    if (m->window != 0) {
        --m->window;
    }
    if (m->power_cycle != 0) {
        --m->power_cycle;
    }
    if (m->no_comm != 0 && --m->no_comm == 0) {
        m->power_cycle = MODE9_POWER_CYCLE_TICKS;
    }
    if (state == MODES_B_CALL_IDLE) {
        m->audio_set = false;
        if (m->cooldown == 0 && m->conn_req == CONN_REQ_CONNECT) {
            logf_(m, "CP-> radio wanted on, calling from idle");
            m->conn_req = 0;
            start_call(m);
        }
        call_led(m, 0);
    } else if (state == MODES_B_CALL_IN_CALL) {
        ptt_poll(m);
        audio_once(m);
        if (m->cooldown == 0) {
            if (m->conn_req == CONN_REQ_HANGUP) {
                m->conn_req = 0;
                start_hangup(m);
            }
            if (m->conn_req == 3) {
                m->conn_req = 0;
                if (pin(m, MODES_B_PIN_P1_25)) {
                    logf_(m, "CP-> off requested, hanging up (RTP LED input)");
                    m->hal.sip_hangup(m->hal.ctx);
                    m->power_cycle = MODE9_POWER_CYCLE_TICKS;
                    m->cooldown = MODES_B_HANGUP_COOLDOWN;
                }
            }
        }
        call_led(m, LED_IN_CALL);
    } else if (state == MODES_B_CALL_ERROR) {
        if (m->sip_error_latch) {
            logf_(m, "CP-> panel power off after a call error");
            m->sip_error_latch = false;
            m->power_cycle = MODE9_POWER_CYCLE_TICKS;
        }
        m->audio_set = false;
        if (m->cooldown == 0 && m->conn_req == CONN_REQ_CONNECT) {
            logf_(m, "CP-> radio wanted on, calling again after an error");
            m->conn_req = 0;
            start_call(m);
        }
        blink_error_led(m);
    } else if (m->cooldown == 0 && m->conn_req == CONN_REQ_CONNECT) {
        m->conn_req = 0;
        retry_call(m, state);
    }
}

static void ice2820_radio_tick(struct modes_b *m, enum modes_b_call state)
{
    if (state == MODES_B_CALL_IDLE) {
        if (m->radio_on_sent) {
            m->activity = 0;
            m->radio_on_sent = false;
        }
        call_led(m, 0);
    } else if (state == MODES_B_CALL_IN_CALL) {
        m->radio_on_sent = true;
        put(m, CIV_START);
        put(m, 0x08);
        put(m, 0x00);
        put(m, CIV_END);
        call_led(m, LED_IN_CALL);
    } else {
        radio_answer_or_error(m, state);
    }
}

/* ---- periodic entry points -------------------------------------------- */

void modes_b_tick_100ms(struct modes_b *m)
{
    enum modes_b_call state = call_state(m);
    led(m, 0, m->cfg.led0_pattern);

    if (m->cfg.mode == MODES_B_AURORA) {
        if (m->cooldown != 0) {
            --m->cooldown;
        }
    }
    if (m->cfg.mode == MODES_B_IC2725 && !m->cfg.ic2725) {
        v8_mirror(m, state);
    }
    switch (m->cfg.mode) {
    case MODES_B_TS480:
        if (m->cfg.panel) {
            ts480_panel_tick(m, state);
        } else {
            cr_radio_tick(m, state, '0');
        }
        break;
    case MODES_B_TS2000:
        if (m->cfg.panel) {
            ts2000_panel_tick(m, state);
        } else {
            cr_radio_tick(m, state, 0x80);
        }
        break;
    case MODES_B_AURORA:
        if (m->cfg.panel) {
            aurora_panel_tick(m, state);
        } else {
            aurora_radio_tick(m, state);
        }
        break;
    case MODES_B_IC2725:
        if (m->cfg.panel) {
            ic2725_panel_tick(m, state);
        } else {
            ic2725_radio_tick(m, state);
        }
        break;
    case MODES_B_ICE2820:
        if (m->cfg.panel) {
            ice2820_panel_tick(m, state);
        } else {
            ice2820_radio_tick(m, state);
        }
        break;
    }
}

void modes_b_tick_10ms(struct modes_b *m)
{
    if (m->release_left != 0 && --m->release_left == 0) {
        ptt_set(m, 0);
    }
    if (m->cfg.mode == MODES_B_IC2725 && m->cfg.ic2725 && m->repeat_left != 0 && --m->repeat_left == 0) {
        put(m, CIV_START);
        for (size_t i = 0; i < MODES_B_REPEAT_FRAME; ++i) {
            put(m, m->repeat_frame[i]);
        }
        put(m, CIV_END);
        m->repeat_left = REPEAT_PERIOD;
    }
}

void modes_b_tick_1ms(struct modes_b *m)
{
    if (m->poll_holdoff_ms != 0) {
        --m->poll_holdoff_ms;
    }
}
