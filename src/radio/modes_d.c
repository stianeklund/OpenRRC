/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Radio program modes 15..19. */
#include "modes_d.h"
#include "util/fmt.h"

#include <string.h>

static const uint8_t k_ft857_poll[MODES_D_FT857_POLL_LEN] = {0x80, 0x00, 0x7f, 0x00, 0x00, 0x7f, 0x00,
                                                            0x00, 0x7f, 0x7f, 0x7f, 0x00, 0x00};

/* Fake FTM-350 panel frame sent while the control panel end is silent. */
static const uint8_t k_ftm350_panel[MODES_D_FTM350_PANEL_LEN] = {
    0x80, 0x00, 0x40, 0x00, 0x00, 0x00, 0x28, 0x69, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x01};

static const char *const k_ts590_init[MODES_D_TS590_INIT_COUNT] = {
    "AI0;AI0;AI0;", "ID;", "EX0000000;", "EX0020000;", "AG0;", "AN;", "BC;", "BP;", "CA;", "CG;",
    "CN;", "CT;", "DA;", "FA;", "FB;", "FL;", "FR;", "FS;", "FT;", "GC;", "GT;", "IF;", "IS;", "KS;",
    "KY;", "LK;", "MD;", "MF;", "MG;", "ML;", "NB;", "NR;", "NT;", "PA;", "PC;", "PL;", "PR;", "RA;",
    "RG;", "RM;", "RT;", "SD;", "SL;", "SH;", "SQ0;", "TN;", "TO;", "TS;", "VD;", "VG;", "VX;", "XO;",
    "XT;", "UR;", "UT;", "VS0;"};

/* ---- helpers ---- */

#define RADIO_WARN LOG_TAG(LOG_RADIO, LOG_WARN)
#define RADIO_DEBUG LOG_TAG(LOG_RADIO, LOG_DEBUG)
#define RADIO_TRACE LOG_TAG(LOG_RADIO, LOG_TRACE)

static void say(const struct modes_d *m, uint8_t tag, const char *line)
{
    if (m->hal.log)
        m->hal.log(m->hal.ctx, tag, line);
}

static void dbg(const struct modes_d *m, const char *line) { say(m, RADIO_DEBUG, line); }
static void warn(const struct modes_d *m, const char *line) { say(m, RADIO_WARN, line); }

static void radio_write(const struct modes_d *m, const void *data, size_t len)
{
    if (len)
        m->hal.com_write(m->hal.ctx, (const uint8_t *)data, len);
}

static void radio_write_str(const struct modes_d *m, const char *s)
{
    radio_write(m, s, strlen(s));
}

static void udp_raw(const struct modes_d *m, const void *data, size_t len)
{
    m->hal.udp_send(m->hal.ctx, (const uint8_t *)data, len, MODES_D_HDR_RAW);
}

static bool is_digit(int c)
{
    return c >= '0' && c <= '9';
}

/* atoi on a NUL-terminated buffer (leading blanks, optional sign, digits). */
static int parse_int(const uint8_t *s)
{
    while (*s == ' ')
        ++s;
    bool neg = false;
    if (*s == '+' || *s == '-')
        neg = (*s++ == '-');
    int v = 0;
    while (is_digit(*s) && v < 100000000)
        v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

static bool starts(const uint8_t *msg, const char *prefix)
{
    return memcmp(msg, prefix, strlen(prefix)) == 0;
}

static bool is_cp(const struct modes_d *m)
{
    return m->cfg.control_panel;
}

/* Program mode 20 (OpenRRC): the mode 18 handlers for a CAT controller, see enum modes_d_mode. */
static bool is_ctrl(const struct modes_d *m)
{
    return m->mode == MODES_D_CTRL;
}

/* Modes 18 and 20 share the TS-590 link handlers. */
static bool ts590_link(const struct modes_d *m)
{
    return m->mode == MODES_D_TS590 || is_ctrl(m);
}

/* Mode 20 radio unit with the radio in AI2/AI4: the radio reports its changes, polling only checks that it is still there. */
static bool radio_reports(const struct modes_d *m)
{
    return is_ctrl(m) && m->ai_auto;
}

static bool in_call(const struct modes_d *m)
{
    return m->in.call_state == 2;
}

/* The prologue every radio-site UDP/SIP handler runs. */
static void rs_activity(struct modes_d *m)
{
    if (is_cp(m))
        return;
    m->hal.set_cat_alive(m->hal.ctx, MODES_D_ACTIVITY_TICKS);
    if (m->err_led_pending) {
        m->err_led_pending = false;
        m->hal.led_set(m->hal.ctx, 1, in_call(m) ? MODES_D_LED_ON : MODES_D_LED_OFF);
    }
}

/* Error blink pattern, requested once until a handler clears err_led_pending. */
static void blink_err_led(struct modes_d *m)
{
    if (m->err_led_pending)
        return;
    m->err_led_pending = true;
    m->hal.led_set(m->hal.ctx, 1, MODES_D_LED_ERROR);
}

static void led1(struct modes_d *m, uint16_t pattern)
{
    m->err_led_pending = false;
    m->hal.led_set(m->hal.ctx, 1, pattern);
}

/* The connection-request query. v2.95 calls it at fixed points of a pass, with short-circuit
 * evaluation, and every call consumes the request flags; a call that v2.95 skips must not eat a request. The
 * radio_modes glue supplies hal.wake; without it the pass consumes the sampled input (modes 15, 16, 18, 19) or the
 * mode 17 latch wake_flag itself. */
static bool query_wake(struct modes_d *m)
{
    if (m->hal.wake)
        return m->hal.wake(m->hal.ctx);
    if (m->mode == MODES_D_FTM350) {
        const bool flag = m->wake_flag;
        m->wake_flag = false;
        return flag;
    }
    const bool wake = m->in.wake;
    m->in.wake = false;
    return wake;
}

/* ---- init / tick ---- */

bool modes_d_init(struct modes_d *m, uint8_t mode, const struct modes_d_config *cfg,
                  const struct modes_d_hal *hal)
{
    if (mode < MODES_D_FT857 || mode > MODES_D_CTRL)
        return false;
    memset(m, 0, sizeof *m);
    m->cfg = *cfg;
    m->hal = *hal;
    m->mode = mode;
    m->hold = MODES_D_CALL_RETRY;
    m->power_stable = 2;
    m->power_sent = 2;
    m->gc_prev = '0';
    m->ex_counter = 3;
    return true;
}

static void dec16(uint16_t *v)
{
    if (*v)
        --*v;
}

void modes_d_tick_1ms(struct modes_d *m)
{
    if (m->rx_idle_ms != 0xffff)
        ++m->rx_idle_ms;
    if (m->tx_age_ms != 0xffff)
        ++m->tx_age_ms;
    dec16(&m->ack_ms);
    dec16(&m->keepalive_ms);
    dec16(&m->ps_hold_ms);
}

/* ---- mode 15: transmit queue ---- */

bool modes_d_ft857_put(struct modes_d *m, const uint8_t *data, size_t len)
{
    struct modes_d_ft857_queue *q = &m->queue;
    /* A full queue refuses a new frame; the waiting ones are kept (deviation from v2.95). */
    if (q->count >= MODES_D_FT857_SLOTS) {
        warn(m, "FT-857 send queue full");
        return false;
    }
    if (len > MODES_D_FT857_SLOT_DATA) {
        warn(m, "FT-857 frame too long");
        return false;
    }
    if (!is_cp(m) && len == 1 && data[0] == 0xff)
        return false;
    unsigned slot = q->wr / 2u;
    memcpy(q->data[slot], data, len);
    q->len[slot] = (uint8_t)len;
    q->wr = (uint8_t)(q->wr + 2);
    if (q->wr == 0x10)
        q->wr = 0;
    ++q->count;
    return true;
}

const uint8_t *modes_d_ft857_peek(const struct modes_d *m, size_t *len)
{
    const struct modes_d_ft857_queue *q = &m->queue;
    if (!q->count) {
        *len = 0;
        return NULL;
    }
    *len = q->len[q->rd / 2u];
    return q->data[q->rd / 2u];
}

bool modes_d_ft857_pop(struct modes_d *m)
{
    struct modes_d_ft857_queue *q = &m->queue;
    if (!q->count)
        return false;
    q->rd = (uint8_t)(q->rd + 2);
    if (q->rd == 0x10)
        q->rd = 0;
    --q->count;
    return true;
}

/* ---- mode 15: serial ---- */

static void ft857_reset_unpowered(struct modes_d *m)
{
    m->queue.count = 0;
    m->queue.wr = 0;
    m->queue.rd = 0;
    m->hal.com_flush_rx(m->hal.ctx);
    m->radio_alive = false;
    m->poll_enabled = false;
    /* Leave rx_count alone so a partial frame survives a power drop. */
}

static void ft857_idle_tx(struct modes_d *m)
{
    if (m->ack_ms || !m->queue.count)
        return;
    m->radio_alive = true;
    size_t len;
    const uint8_t *head = modes_d_ft857_peek(m, &len);
    uint8_t copy[MODES_D_FT857_SLOT_DATA];
    memcpy(copy, head, len);
    if (len == 1) {
        modes_d_ft857_pop(m);
        m->tx_state = 0;
        radio_write(m, copy, 1);
    } else if (m->tx_state == 2) {
        if (++m->tx_retries < 3) {
            radio_write(m, copy, len);
            m->ack_ms = 50;
        } else {
            modes_d_ft857_pop(m);
            m->tx_state = 0;
        }
    } else {
        static const uint8_t handshake = 0xa5;
        radio_write(m, &handshake, 1);
        m->tx_state = 1;
        m->ack_ms = 50;
    }
}

static void ft857_single(struct modes_d *m, uint8_t b)
{
    static const uint8_t ack = 0x06, ff = 0xff;
    const uint16_t release = is_cp(m) ? 0 : 2;
    switch (b) {
    case 0x06:
        if (m->tx_state == 1) {
            size_t len;
            const uint8_t *head = modes_d_ft857_peek(m, &len);
            uint8_t copy[MODES_D_FT857_SLOT_DATA];
            if (head)
                memcpy(copy, head, len);
            radio_write(m, copy, head ? len : 0);
            m->tx_retries = 0;
            m->tx_state = 2;
            m->ack_ms = 50;
        } else if (m->tx_state == 2) {
            modes_d_ft857_pop(m);
            m->tx_state = 0;
            m->ack_ms = release;
        }
        m->rx_armed = false;
        if (!m->keepalive_ms) {
            udp_raw(m, &ff, 1);
            m->keepalive_ms = 5000;
        }
        break;
    case 0x15:
        m->rx_armed = false;
        m->ack_ms = release;
        break;
    case 0xa5:
        radio_write(m, &ack, 1);
        m->tx_state = 0;
        m->rx_armed = true;
        m->ack_ms = 50;
        break;
    case 0xfc:
    case 0x00:
        udp_raw(m, &b, 1);
        m->rx_armed = false;
        m->tx_state = 0;
        m->keepalive_ms = 5000;
        m->ack_ms = 0;
        break;
    default: /* 0x90 (also acknowledged when the radio was seen) and every other byte */
        if (b == 0x90 && m->radio_alive)
            radio_write(m, &ack, 1);
        udp_raw(m, &b, 1);
        m->keepalive_ms = 5000;
        break;
    }
}

static void ft857_multi(struct modes_d *m)
{
    static const uint8_t ack = 0x06, nak = 0x15;
    bool good = false;
    if (m->rx_armed) {
        unsigned len_byte = m->rx[0];
        unsigned sum = 0;
        if (len_byte >= 2) {
            for (unsigned i = 1; i < len_byte; ++i)
                sum += m->rx[i];
        } else {
            len_byte = 1;
        }
        good = m->rx[len_byte] == (uint8_t)sum;
    }
    if (good) {
        radio_write(m, &ack, 1);
        m->ack_ms = is_cp(m) ? 0 : 2;
        udp_raw(m, m->rx, m->rx_count);
        m->keepalive_ms = 5000;
    } else {
        radio_write(m, &nak, 1);
        m->ack_ms = 50;
    }
    m->rx_armed = false;
}

/* Returns true when the byte completes (or breaks) a message. */
static bool ft857_feed(struct modes_d *m, uint8_t b)
{
    if (m->rx_count >= MODES_D_RX_MAX) {
        warn(m, "COM0 receive buffer full");
        return true;
    }
    m->rx[m->rx_count++] = b;
    if (m->rx_count == 1) {
        m->rx_expect = 1;
        if (b < 2 || b > 0x1f || ((b == 0x06 || b == 0x15) && !m->rx_armed))
            return true;
        m->rx_expect = (uint8_t)(b + 1);
        return false;
    }
    return m->rx_count == m->rx_expect;
}

static void ft857_block_poll(struct modes_d *m)
{
    int b;
    bool done = false;
    while (!done && (b = m->hal.com_read(m->hal.ctx)) != -1) {
        m->rx_idle_ms = 0;
        done = ft857_feed(m, (uint8_t)b);
    }
    if (!done) {
        if (!m->rx_count) {
            ft857_idle_tx(m);
            return;
        }
        if (m->rx_idle_ms <= 3 && m->rx_count < m->rx_expect)
            return;
    }
    if (m->rx_count <= 1)
        ft857_single(m, m->rx[0]);
    else
        ft857_multi(m);
    m->rx_count = 0;
    if (is_cp(m))
        m->data_seen = true;
}

static void ft857_track_ptt_serial(struct modes_d *m)
{
    const bool tx_bit_clear = !(m->rx[2] & 0x40);
    if (m->ptt_active && !tx_bit_clear) {
        m->ptt_active = false;
        m->hal.speaker_mute(m->hal.ctx, false);
        dbg(m, "CP-> speaker unmuted");
    } else if (!m->ptt_active && tx_bit_clear) {
        m->ptt_active = true;
        m->hal.speaker_mute(m->hal.ctx, true);
        dbg(m, "CP-> speaker muted");
    }
}

static void ft857_frame_poll(struct modes_d *m)
{
    if (m->poll_enabled && m->tx_age_ms > 0x18) {
        m->tx_age_ms = 0;
        radio_write(m, k_ft857_poll, sizeof k_ft857_poll);
    }
    int b;
    bool overflow = false;
    while ((b = m->hal.com_read(m->hal.ctx)) != -1) {
        m->rx_idle_ms = 0;
        if (m->rx_count >= MODES_D_RX_MAX) {
            warn(m, "COM0 receive buffer full");
            overflow = true;
            break;
        }
        m->rx[m->rx_count++] = (uint8_t)b;
    }
    if (!overflow && m->rx_count < MODES_D_RX_MAX && (!m->rx_count || m->rx_idle_ms < 4))
        return;
    if (is_cp(m)) {
        m->data_seen = true;
        if (m->rx[0] == 0x80 && m->rx_count == MODES_D_FT857_POLL_LEN)
            ft857_track_ptt_serial(m);
    } else if (!m->poll_enabled) {
        m->poll_enabled = true;
        m->tx_age_ms = 0;
    }
    udp_raw(m, m->rx, m->rx_count);
    m->rx_count = 0;
}

static void ft857_serial_poll(struct modes_d *m)
{
    /* unlike the other modes, this handler also runs the 8 V status sender on every main-loop pass */
    m->hal.eight_volt_status(m->hal.ctx, m->in.call_state);
    const bool powered = is_cp(m) ? m->in.p326 : m->in.p325;
    if (!powered) {
        ft857_reset_unpowered(m);
        return;
    }
    if (m->cfg.com0_baud == MODES_D_FT857_BAUD_FRAME)
        ft857_frame_poll(m);
    else
        ft857_block_poll(m);
}

static void ft857_udp_rx(struct modes_d *m, const uint8_t *p, size_t len)
{
    rs_activity(m);
    if (m->cfg.com0_baud != MODES_D_FT857_BAUD_FRAME) {
        modes_d_ft857_put(m, p, len);
        return;
    }
    if (!len)
        return;     /* frame mode drops an empty payload after the activity prologue */
    if (!is_cp(m) && len == MODES_D_FT857_POLL_LEN && p[0] == 0x80) {
        const bool tx_bit_clear = !(p[2] & 0x40);
        if (m->ptt_active && !tx_bit_clear)
            m->ptt_active = false;
        else if (!m->ptt_active && tx_bit_clear)
            m->ptt_active = true;
    }
    m->tx_age_ms = 0;
    radio_write(m, p, len);
}

/* ---- mode 16: serial ---- */

static void ft100_emit(struct modes_d *m)
{
    if (is_cp(m))
        m->data_seen = true;
    udp_raw(m, m->rx, m->rx_count);
    m->rx_count = 0;
    m->rx_expect = 0;
}

static void ft100_serial_poll(struct modes_d *m)
{
    if (!in_call(m)) {
        m->resend_valid = false;
        return;
    }
    if (m->resend_valid && m->tx_age_ms >= 100) {
        m->tx_age_ms = 0;
        radio_write(m, m->resend, sizeof m->resend);
    }
    int b;
    while ((b = m->hal.com_read(m->hal.ctx)) != -1) {
        m->rx_idle_ms = 0;
        if (m->rx_count >= MODES_D_RX_MAX) {
            warn(m, "COM0 receive buffer full");
            ft100_emit(m);
            return;
        }
        const uint8_t index = m->rx_count;
        m->rx[m->rx_count++] = (uint8_t)b;
        if (m->rx_count == MODES_D_RX_MAX) {
            ft100_emit(m);
            return;
        }
        if (b == 0xa5 && m->rx_expect == 0)
            m->rx_expect = (uint8_t)(index + (is_cp(m) ? 0x10 : 0x5a));
        if (m->rx_count == m->rx_expect) {
            ft100_emit(m);
            return;
        }
    }
    if (!m->rx_count)
        return;
    if (m->rx_idle_ms <= 3 && (m->rx_expect == 0 || m->rx_count < m->rx_expect))
        return;
    ft100_emit(m);
}

static void ft100_udp_rx(struct modes_d *m, const uint8_t *p, size_t len)
{
    rs_activity(m);
    if (!len)
        return;
    if (!is_cp(m) && len == sizeof m->resend) {
        memcpy(m->resend, p, len);
        m->resend_valid = true;
    }
    m->tx_age_ms = 0;
    radio_write(m, p, len);
}

/* ---- mode 17: serial ---- */

static void ftm350_track_mute(struct modes_d *m)
{
    const bool tx = (m->rx[3] & 0x40) != 0;
    if (m->ptt_active && !tx) {
        m->ptt_active = false;
        m->hal.speaker_mute(m->hal.ctx, false);
        dbg(m, "CP-> speaker unmuted");
    } else if (!m->ptt_active && tx) {
        m->ptt_active = true;
        m->hal.speaker_mute(m->hal.ctx, true);
        dbg(m, "CP-> speaker muted");
    }
}

static void ftm350_serial_poll(struct modes_d *m)
{
    if (!in_call(m)) {
        m->hal.pin_set(m->hal.ctx, MODES_D_PIN_COM_TXD, false);
        m->seen_big_rx = false;
        m->net_panel_seen = false;
        if (m->in.p011)
            m->wake_flag = true;
    } else {
        m->hal.pin_set(m->hal.ctx, MODES_D_PIN_COM_TXD, true);
        if (m->rx_idle_ms >= 0x3e9)
            m->wake_flag = true;
        if (!is_cp(m) && m->seen_big_rx && !m->net_panel_seen && m->tx_age_ms >= 0x33) {
            dbg(m, "sending a generated panel frame");
            m->tx_age_ms = 0;
            uint8_t frame[MODES_D_FTM350_PANEL_LEN];
            memcpy(frame, k_ftm350_panel, sizeof k_ftm350_panel);
            memset(frame + sizeof k_ftm350_panel, 0, sizeof frame - sizeof k_ftm350_panel);
            radio_write(m, frame, sizeof frame);
        }
    }
    int b;
    while ((b = m->hal.com_read(m->hal.ctx)) != -1) {
        m->rx_idle_ms = 0;
        if (m->rx_count >= MODES_D_RX_MAX) {
            warn(m, "COM0 receive buffer full");
            break;
        }
        m->rx[m->rx_count++] = (uint8_t)b;
    }
    if (m->rx_count <= MODES_D_RX_MAX - 1 && (!m->rx_count || m->rx_idle_ms < 5))
        return;
    const size_t n = m->rx_count;
    if (is_cp(m)) {
        m->data_seen = true;
        if (n <= 4) {
            udp_raw(m, m->rx, n);
            m->rx_count = 0;
            return;
        }
        if (m->rx[0] & 0x80)    /* only status frames (first byte with bit 7 set) carry the transmit bit */
            ftm350_track_mute(m);
    }
    if (n >= 0x33) {
        if (!m->seen_big_rx)
            m->tx_age_ms = 0;
        m->seen_big_rx = true;
    }
    udp_raw(m, m->rx, n);
    m->rx_count = 0;
}

static void ftm350_udp_rx(struct modes_d *m, const uint8_t *p, size_t len)
{
    rs_activity(m);
    if (!len)
        return;
    if (!is_cp(m) && (p[0] & 0x80)) {
        if (len < 4) {
            radio_write(m, p, len);
            return;
        }
        const bool tx = (p[3] & 0x40) != 0;
        if (m->ptt_active && !tx)
            m->ptt_active = false;
        else if (!m->ptt_active && tx)
            m->ptt_active = true;
    }
    if (len >= 0x33)
        m->net_panel_seen = true;
    radio_write(m, p, len);
}

/* ---- mode 18: TS-590 ---- */

const char *modes_d_ts590_init_string(unsigned index)
{
    return index < MODES_D_TS590_INIT_COUNT ? k_ts590_init[index] : NULL;
}

/* ---- program mode 20 option: pass-through groups of the mode 18 filter (enum modes_d_ts590_pass) ---- */

/* Mode 18 ignores the option byte and keeps the v2.95 twin filter; the translator reaches these checks in mode 20 only with
 * MODES_D_CTRL_FILTER. */
static bool ts590_pass(const struct modes_d *m, uint8_t group)
{
    return is_ctrl(m) && (m->cfg.ts590_pass & group) != 0;
}

/* A frame on its way to the control-side device: read from the radio on the radio unit, or arriving from the network on
 * the control panel. These are the radio's replies. */
static bool ts590_to_controller(const struct modes_d *m, bool net)
{
    return is_cp(m) == net;
}

/* A read-only command in the form the controller asks with, not a reply: "XX;", "VS3;", or MR with its channel. */
static bool ts590_bare_query(const uint8_t *a, size_t n)
{
    if (starts(a, "MR"))
        return n <= 7;
    if (starts(a, "VS"))
        return n == 4;
    return n == 3;
}

/* READONLY group: replies toward the controller, whatever the radio unit receives from the network (the control panel
 * has already chosen), and bare queries from the controller. A reply from the controller stays filtered: written to the
 * radio it would only be rejected with "?;". */
static bool ts590_pass_readonly(const struct modes_d *m, bool net, const uint8_t *a, size_t n)
{
    if (!ts590_pass(m, MODES_D_TS590_PASS_READONLY))
        return false;
    return ts590_to_controller(m, net) || !is_cp(m) || ts590_bare_query(a, n);
}

/* An antenna tune (AC with P3 = 1) seen by the control unit pauses the radio unit's polling for 5 s. */
static void ts590_autotune(const struct modes_d *m, const uint8_t *a, size_t n)
{
    if (is_cp(m) && n > 4 && starts(a, "AC") && a[4] == '1')
        udp_raw(m, "AUTO TUNE", 9);
}

size_t modes_d_ts590_translate(struct modes_d *m, bool net, uint8_t *a, size_t n)
{
    const bool cp = is_cp(m);
    a[n] = 0;
    if (net) {
        if (starts(a, "INIT DONE")) {
            m->remote_init_done = true;
            dbg(m, "far end init done");
            return 0;
        }
        if (starts(a, "AUTO TUNE")) {
            m->autotune_wait = 50;
            dbg(m, "auto tune started");
            return 0;
        }
        if (starts(a, "REINIT")) {
            if (cp) {
                m->init_index = 0;
                m->ex_counter = m->sg ? 5 : 3;
                m->init_phase = 0;
                dbg(m, "radio at the Radio-RRC restarted, init again");
            }
            return 0;
        }
    }
    if (is_ctrl(m)) {
        if (!cp && n == 4 && starts(a, "AI"))   /* the radio's answer or the controller's set: what the radio now reports */
            m->ai_auto = a[2] == '2' || a[2] == '4';
        /* The radio unit does not write a PS set from the controller: the radio follows the call, and a PS0; from the
         * controller ends it on the control unit (ts590_message). Not written, it changes nothing here either, so the radio
         * unit keeps polling. The PS; query passes. */
        if (!cp && net && n > 3 && starts(a, "PS"))
            return 0;
        if (!(m->cfg.ts590_pass & MODES_D_CTRL_FILTER)) {
            ts590_autotune(m, a, n);   /* unchanged CAT; an antenna tune still pauses the radio unit's polling */
            if (starts(a, "PS") && a[2] == '0')
                m->remote_init_done = false;
            return n;
        }
    }
    if (n < 2)
        return n;
    if (starts(a, "?;")) {
        warn(m, "TS-590 rejected a command");
        return ts590_pass(m, MODES_D_TS590_PASS_ERRORS) && ts590_to_controller(m, net) ? n : 0;
    }
    if (starts(a, "BY") || starts(a, "FV") || starts(a, "MR") || starts(a, "XI"))
        return ts590_pass_readonly(m, net, a, n) ? n : 0;
    if (n == 2)
        return 2;
    if (n > 4) {
        if (starts(a, "ID")) {
            const bool keep = ts590_pass_readonly(m, net, a, n);
            /* with pass-through the control panel takes S/SG from its own device only, not from the remote radio */
            if (!(keep && cp && net)) {
                m->sg = memcmp(a + 2, "023", 3) == 0;
                dbg(m, m->sg ? "TS-590SG found" : "TS-590S found");
            }
            return keep ? n : 0;
        }
        if (n >= 13 && cp && (starts(a, "FA") || starts(a, "FB"))) {
            const bool is_b = a[1] == 'B';
            uint64_t value = 0;
            for (unsigned i = 2; i < 13; ++i)
                value = value * 10 + (a[i] & 0xfu);
            if (is_b)
                m->freq_b = value;
            else
                m->freq_a = value;
            if (m->freq_a == m->freq_b)
                udp_raw(m, "VV;", 3);
        }
        if (starts(a, "AN")) {
            if (!cp && net) {
                memcpy(m->ant_pending, a + 2, 3);
                m->ant_pending[3] = 0;
            }
            return n;
        }
        if (n >= 10) {
            const char *menu_a = m->sg ? "EX002" : "EX000";
            const char *menu_b = m->sg ? "EX005" : "EX003";
            if (starts(a, menu_a)) {
                if (cp && m->init_phase <= 1) {
                    m->brightness = (char)a[9];
                    dbg(m, "display brightness saved");
                }
                return n;
            }
            if (starts(a, "EX000") || starts(a, "EX002") || starts(a, "EX003") || starts(a, "EX005")) {
                if (!starts(a, menu_b))
                    return n;
                if (!m->beep_restore)
                    return n;
                if (cp) {
                    m->beep_level = (char)a[9];
                    dbg(m, "beep level saved");
                    return 0;
                }
                return n;
            }
        }
        if (starts(a, "AC")) {
            ts590_autotune(m, a, n);
            return n;
        }
        if (n >= 0x25 && starts(a, "IF")) {
            if (ts590_pass(m, MODES_D_TS590_PASS_STATUS) && ts590_to_controller(m, net))
                return n;
            if (!cp || (is_ctrl(m) && net))
                return 0;
            if (a[0x17] != '1' && a[0x18] != '1')
                return 0;
            uint8_t digits[6];
            memcpy(digits, a + 0x12, 5);
            digits[5] = 0;
            const int16_t off = (int16_t)(uint16_t)parse_int(digits);
            const char *prefix = "";
            if (!m->beep_restore) {
                radio_write_str(m, m->sg ? "EX0050000;" : "EX0030000;");
                prefix = m->sg ? "EX00500000;" : "EX00300000;";
            }
            m->beep_restore = 10;
            char out[48];
            const int mag = off < 0 ? -off : off;
            const int len = fmt_snprintf(out, sizeof out, "%sRC;R%c%05d;", prefix, off >= 0 ? 'U' : 'D', mag);
            udp_raw(m, out, (size_t)len);
            return 0;
        }
    }
    /* messages of any length >= 3 from here */
    if (starts(a, "GC")) {
        if (cp || !net)
            return n;
        if (m->gc_prev == '0' && a[2] != '0') {
            radio_write_str(m, "GC3;");
        }
        m->gc_prev = (char)a[2];
        return n;
    }
    if (starts(a, "VS3") || starts(a, "VS4"))
        return ts590_pass_readonly(m, net, a, n) ? n : 0;
    /* the control panel cuts its device's RA/RM/PA replies down to set commands; a bare query is left alone on request */
    const bool cp_serial = cp && !net && !(ts590_pass(m, MODES_D_TS590_PASS_QUERIES) && n == 3);
    if (starts(a, "RA")) {
        if (cp_serial && (!is_ctrl(m) || n >= 5)) {
            a[4] = ';';
            a[5] = 0;
            return 5;
        }
        return n;
    }
    if (starts(a, "RM") || starts(a, "PA")) {
        if (cp_serial) {
            a[3] = ';';
            a[4] = 0;
            return 4;
        }
        return n;
    }
    if (starts(a, "RG")) {
        if (is_ctrl(m)) {
            if (!cp)
                return net || ts590_pass(m, MODES_D_TS590_PASS_RFGAIN) ? n : 0;
            /* The control unit writes fake RG values only when SMETER pass-through is off;
             * drop only local echoes of that value, never radio replies or bare RG; queries. */
            if (net || ts590_pass(m, MODES_D_TS590_PASS_SMETER) || n == 3)
                return n;
            return ((unsigned)parse_int(a + 2) & 0xffu) == m->gain_cache ? 0 : n;
        }
        if (cp)
            return ((unsigned)parse_int(a + 2) & 0xffu) == m->gain_cache ? 0 : n;
        return net ? n : 0;
    }
    if (starts(a, "SM")) {
        if (ts590_pass(m, MODES_D_TS590_PASS_SMETER))
            return n;
        const uint8_t v = (uint8_t)~((unsigned)parse_int(a + 2) << 3);
        if (cp) {
            if (net) {
                m->gain_cache = v;
                char out[16];
                (void)fmt_snprintf(out, sizeof out, "RG%03u;", (unsigned)v);
                radio_write_str(m, out);
            }
            return 0;
        }
        if (m->gain_cache != v) {
            m->gain_cache = v;
            return n;
        }
        return 0;
    }
    if (starts(a, "PS")) {
        if (a[2] == '0')
            m->remote_init_done = false;
        /* the radio's power state reaches the controller (the radio unit already sends one every 10 s); a controller
         * such as ARCI starts its session on the radio's PS1;. Bare PS; queries from the controller also pass and clear
         * the radio unit's 10 s hold-off so the reply goes straight back. */
        if (ts590_pass(m, MODES_D_TS590_PASS_STATUS)) {
            if (cp && net)
                return n;
            if (n == 3 && cp != net) {
                if (!cp)
                    m->ps_hold_ms = 0;
                return n;
            }
        }
        if (!m->ps_hold_ms && m->radio_on && !net) {
            m->ps_hold_ms = 10000;
            return n;
        }
        return 0;
    }
    return n;
}

static bool ts590_keep_char(uint8_t c)
{
    /* letters, digits, punctuation and blank */
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c > 0x20 && c < 0x7f) || c == ' ';
}

/* With COM2 in mode 9 the raw radio frame is copied to COM1 before the translator sees it. Panel: COM1 mode 6
 * only. Radio unit: COM1 modes 6, 7 and 11; 7 and 11 also send it to the peer's COM1 (type 3) while in a call. */
static void ts590_com1_mirror(const struct modes_d *m)
{
    const uint8_t com1 = m->cfg.com1_mode;

    if (m->cfg.com2_mode != 9 || m->hal.com1_write == NULL)
        return;
    if (is_cp(m)) {
        if (com1 == 6)
            m->hal.com1_write(m->hal.ctx, m->rx, m->rx_count);
        return;
    }
    if (com1 != 6 && com1 != 7 && com1 != 11)
        return;
    m->hal.com1_write(m->hal.ctx, m->rx, m->rx_count);
    if (com1 != 6 && in_call(m) && m->hal.udp_com1 != NULL)
        m->hal.udp_com1(m->hal.ctx, m->rx, m->rx_count);
}

/* Mode 20 control unit: a controller keeps polling after it switched the radio off, so its PS0; holds the link down until
 * its PS1; (or a connection request, ts590_periodic). Otherwise any later frame would bring the call back. */
static void ts590_ctrl_power(struct modes_d *m)
{
    if (is_ctrl(m) && is_cp(m) && m->rx_count == 4 && starts(m->rx, "PS") && (m->rx[2] == '0' || m->rx[2] == '1'))
        m->ctrl_off = m->rx[2] == '0';
}

static void ts590_message(struct modes_d *m)
{
    static const uint8_t ps_off[4] = {'P', 'S', '0', ';'};
    /* The extension travels over the ordinary CAT link, without local side effects. */
    if (is_ctrl(m) && is_cp(m) && m->rx_count >= 3 && memcmp(m->rx, "RRM", 3) == 0) {
        if (in_call(m) && ((m->rx_count == 4 && m->rx[3] == ';') ||
                           (m->rx_count == 5 && (m->rx[3] == '0' || m->rx[3] == '1') && m->rx[4] == ';')))
            udp_raw(m, m->rx, m->rx_count);
        m->rx_count = 0;
        return;
    }
    ts590_ctrl_power(m);
    if (memcmp(m->rx, ps_off, 4) != 0 && !m->ctrl_off) {
        m->radio_on = true;
    } else {
        if (m->radio_on)
            dbg(m, "TS-590 is off");
        m->radio_on = false;
    }
    m->rx_idle_ms = 0;
    if (is_cp(m))
        m->tx_age_ms = 0;
    if (m->hal.trace_rx != NULL)
        m->hal.trace_rx(m->hal.ctx, m->rx, m->rx_count);
    ts590_com1_mirror(m);
    if (!is_cp(m))
        m->hal.switch_send(m->hal.ctx, m->rx, m->rx_count, MODES_D_HDR_RAW);
    const size_t out = modes_d_ts590_translate(m, false, m->rx, m->rx_count);
    if (is_cp(m))
        m->data_seen = true;
    if (in_call(m) && out)
        udp_raw(m, m->rx, out);
    m->rx_count = 0;
}

static void ts590_serial_poll(struct modes_d *m)
{
    const uint16_t interval = m->cfg.slow_poll ? 10000 : 1000;
    if (is_cp(m)) {
        if (m->tx_age_ms >= interval) {
            m->tx_age_ms = 0;
            radio_write_str(m, "PS;");
        }
    } else {
        /* mode 20 with AI2/AI4: PS; only after a quiet interval, to see that the radio is still there */
        const bool quiet = !radio_reports(m) || m->rx_idle_ms >= interval;
        if (!m->autotune_wait && m->tx_age_ms >= interval && quiet) {
            m->tx_age_ms = 0;
            if (m->remote_init_done && in_call(m))
                radio_write_str(m, "PS;");
        }
    }
    if (!m->remote_init_done)
        m->rx_idle_ms = 0;
    if (m->rx_idle_ms > (m->cfg.slow_poll ? 12000 : 5000)) {
        if (m->radio_on)
            warn(m, "TS-590 not answering");
        m->radio_on = false;
    }
    int b;
    while ((b = m->hal.com_read(m->hal.ctx)) != -1) {
        if (m->rrm_discard) {
            if (b == ';') m->rrm_discard = false;
            continue;
        }
        if (b == ';') {
            m->rx[m->rx_count++] = ';';
            ts590_message(m);
            return;
        }
        if (m->rx_count > 0xf8) {
            if (is_ctrl(m) && is_cp(m) && memcmp(m->rx, "RRM", 3) == 0)
                m->rrm_discard = true;
            m->rx_count = 0;
            warn(m, "COM0 receive buffer full");
            continue;
        }
        if (!ts590_keep_char((uint8_t)b))
            continue;
        m->rx[m->rx_count++] = (uint8_t)b;
    }
}

static void ts590_udp_rx(struct modes_d *m, const uint8_t *p, size_t len)
{
    rs_activity(m);
    /* Never send the private namespace to a physical radio, including malformed
     * or concatenated datagrams. Only a complete, single command is executed. */
    if (is_ctrl(m) && !is_cp(m)) {
        for (size_t i = 0; i + 3 <= len; ++i) {
            if (memcmp(p + i, "RRM", 3) != 0)
                continue;
            int request = -2;
            if (i == 0 && len == 4 && p[3] == ';')
                request = -1;
            else if (i == 0 && len == 5 && (p[3] == '0' || p[3] == '1') && p[4] == ';')
                request = p[3] - '0';
            if (request >= -1 && m->hal.rtp_mute != NULL) {
                const uint8_t status = m->hal.rtp_mute(m->hal.ctx, request);
                const char reply[] = {'R', 'R', 'M', (char)('0' + (status & 1)),
                                      (char)('0' + ((status >> 1) & 1)), ';'};
                udp_raw(m, reply, sizeof reply);
            }
            return;
        }
    }
    uint8_t msg[MODES_D_BUF];
    memcpy(msg, p, len);
    const size_t out = modes_d_ts590_translate(m, true, msg, len);
    if (!out)
        return;
    radio_write(m, msg, out);
    if (starts(msg, "FA") || starts(msg, "FB")) {
        if (is_digit(m->ant_pending[0])) {
            char cmd[8];
            (void)fmt_snprintf(cmd, sizeof cmd, "AN%s;", m->ant_pending);
            radio_write_str(m, cmd);
            m->ant_pending[0] = 0;
        }
    }
}

/* ---- mode 18: init sequences (periodic) ---- */

enum { TS590_INIT_FINISHED = 0x16 };   /* init_phase after the master init (control unit) */

static void ts590_cp_init_step(struct modes_d *m)
{
    char cmd[24];
    const char menu = m->sg ? '2' : '0';
    if (m->in.p125 || m->init_delay) {
        m->init_index = 0;
        m->init_phase = 0;
        m->ex_counter = 3;
        return;
    }
    if (is_ctrl(m)) {
        /* no master init: the radio's state wins and the controller reads it itself; only release the radio unit */
        if (m->init_phase != TS590_INIT_FINISHED) {
            dbg(m, "mode 20: link up, no master init needed");
            udp_raw(m, "INIT DONE", 9);
            m->init_phase = TS590_INIT_FINISHED;
        }
        return;
    }
    if (m->init_index < MODES_D_TS590_INIT_COUNT) {
        if (m->init_index == 0) {
            dbg(m, "mode 18: master init started");
        } else if (m->init_index == 2 && m->sg) {
            m->init_index = 3;
            m->ex_counter = (uint8_t)(m->ex_counter + 2);
        }
        radio_write_str(m, k_ts590_init[m->init_index]);
        ++m->init_index;
        return;
    }
    if (m->init_phase == 0) {
        const unsigned last = m->sg ? 0x5d : 0x50;
        const unsigned n = m->ex_counter;
        if (n > last) {
            m->init_phase = 1;
            return;
        }
        const bool skip = m->sg ? (n == 0x43 || n == 0x44) : (n == 0x3d || n == 0x3e);
        if (!skip) {
            (void)fmt_snprintf(cmd, sizeof cmd, "EX%03u0000;", n);
            radio_write_str(m, cmd);
        }
        ++m->ex_counter;
    } else if (m->init_phase < 0x15) {
        (void)fmt_snprintf(cmd, sizeof cmd, "EX00%c0000%c;", menu, (m->init_phase & 1) ? '0' : '6');
        radio_write_str(m, cmd);
        ++m->init_phase;
    } else if (m->init_phase == 0x15) {
        dbg(m, "mode 18: master init done");
        udp_raw(m, "INIT DONE", 9);
        if (is_digit((uint8_t)m->brightness)) {
            (void)fmt_snprintf(cmd, sizeof cmd, "EX00%c0000%c;", menu, m->brightness);
            radio_write_str(m, cmd);
        }
        radio_write_str(m, "AI2;AI2;AI2;");
        m->init_phase = TS590_INIT_FINISHED;
    }
}

static void ts590_rs_init_step(struct modes_d *m)
{
    if (m->in.p125 || m->init_delay) {
        m->init_index = 0;
        m->init_phase = 0;
        return;
    }
    if (m->init_index < 1) {
        dbg(m, is_ctrl(m) ? "mode 20: radio init started" : "mode 18: slave init started");
        if (!is_ctrl(m))   /* mode 20 leaves the radio's AI setting to the controller */
            radio_write_str(m, k_ts590_init[0]);
        ++m->init_index;
        return;
    }
    if (!m->init_phase) {
        dbg(m, is_ctrl(m) ? "mode 20: radio init done" : "mode 18: slave init done");
        udp_raw(m, "REINIT", 6);
    }
    m->init_phase = 1;
    if (!m->remote_init_done || m->autotune_wait || radio_reports(m))
        return;
    if (m->slave_wait <= 4) {
        ++m->slave_wait;
        return;
    }
    m->slave_wait = 0;
    radio_write_str(m, "SM0;");
}

static void ts590_power_off(struct modes_d *m)
{
    m->remote_init_done = false;
    if (m->cfg.leave_radio_on)
        return;
    radio_write_str(m, "PS0;");
    radio_write_str(m, "PS0;");
    dbg(m, "TS-590 power off sent");
}

/* Radio unit, modes 18 to 20: the power line drops when there is no call (modes 18 and 20: not while the caller restarts its
 * call). With "leave radio on" it keeps its level: low after a restart of the unit, high after a call. */
static void rs_power_line_off(struct modes_d *m)
{
    if (!m->cfg.leave_radio_on)
        m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, false);
}

static void dec8(uint8_t *v)
{
    if (*v)
        --*v;
}

/* The part of the mode 18 periodic handler that runs before the 8V synchroniser: the countdowns and the beep-level restore. */
static void ts590_periodic_head(struct modes_d *m)
{
    dec8(&m->init_delay);
    dec8(&m->autotune_wait);
    if (m->beep_restore) {
        --m->beep_restore;
        if (!m->beep_restore && is_digit((uint8_t)m->beep_level)) {
            char cmd[24];
            (void)fmt_snprintf(cmd, sizeof cmd, "EX00%c0000%c;", m->sg ? '5' : '3', m->beep_level);
            udp_raw(m, cmd, strlen(cmd));
            m->beep_level = 0;
        }
    }
}

static void ts590_periodic(struct modes_d *m)
{
    const uint8_t s = m->in.call_state;
    if (!is_cp(m)) {
        switch (s) {
        case 0:
            if (m->radio_seen_on) {
                if (!m->in.call_restart)
                    ts590_power_off(m);
                else   /* no PS0; here, so a TX; from the controller would outlive the call it was sent in; the first ';'
                        * ends a command that reached the radio only in part */
                    radio_write_str(m, ";RX;");
                m->radio_on = false;
                m->remote_init_done = false;
                m->hal.set_cat_alive(m->hal.ctx, 0);
            }
            led1(m, MODES_D_LED_OFF);
            /* OpenRRC deviation: while the caller restarts its call the radio stays on. radio_seen_on stays set, so it is
             * still switched off if the new call ends or fails at any point. */
            if (!m->in.call_restart) {
                m->radio_seen_on = false;
                rs_power_line_off(m);
            }
            return;
        case 2:
            m->radio_seen_on = true;
            led1(m, MODES_D_LED_ON);
            m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, true);
            if (!m->radio_on) {
                radio_write_str(m, "PS1;PS;");
                dbg(m, "TS-590 power on sent");
                m->ai_auto = false;   /* (mode 20) unknown until the radio or the controller says again */
                m->init_index = 0;
                m->init_phase = 0;
                m->init_delay = 5;
                return;
            }
            ts590_rs_init_step(m);
            return;
        case 3:
            if (m->hal.sip_answer(m->hal.ctx) != 2)
                return;
            m->hal.set_codec(m->hal.ctx, true);
            led1(m, MODES_D_LED_OFF);
            m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, true);
            m->radio_on = false;
            return;
        case 6:
            if (m->radio_seen_on) {
                ts590_power_off(m);
                m->radio_on = false;
            }
            m->radio_seen_on = false;
            blink_err_led(m);
            rs_power_line_off(m);
            return;
        default:
            return;
        }
    }
    bool wk = m->in.wake;
    if (wk && s != 2)
        m->ctrl_off = false;   /* (mode 20) a connection request overrides the controller's PS0; */
    if (m->hold) {
        if (!wk)
            --m->hold;
        wk = false;
    }
    bool can_call = !m->hold && (m->radio_on || wk) && !m->in.call_inhibit;
    if (s == 6) {
        m->init_started = false;
        m->remote_init_done = false;
        if (can_call) {
            if (is_ctrl(m) && wk)
                m->radio_on = true;
            warn(m, "CP-> radio wanted on, calling again after an error");
            m->hal.sip_call(m->hal.ctx, false);
            m->hold = MODES_D_TS590_RETRY;
        }
        /* the control panel re-issues the error pattern and stores 2 on every pass, also over the 1 of a
         * communication timeout; the radio unit does it once */
        m->err_led_pending = true;
        m->error_byte_forced = true;
        m->hal.led_set(m->hal.ctx, 1, MODES_D_LED_ERROR);
    } else if (s == 0) {
        if (m->init_started) {
            m->radio_on = false;
            m->remote_init_done = false;
        }
        m->init_started = false;
        can_call = !m->hold && (m->radio_on || wk) && !m->in.call_inhibit;   /* radio_on may just have been cleared */
        if (can_call) {
            if (is_ctrl(m) && wk)
                m->radio_on = true;
            dbg(m, "CP-> radio wanted on, calling from idle");
            m->hal.sip_call(m->hal.ctx, false);
            m->hold = MODES_D_TS590_RETRY;
        }
        led1(m, MODES_D_LED_OFF);
    } else if (s != 2) {
        if (can_call) {
            if (is_ctrl(m) && wk)
                m->radio_on = true;
            dbg(m, "CP-> radio wanted on, calling again (other call state)");
            m->hal.sip_call(m->hal.ctx, true);
            m->hold = MODES_D_TS590_RETRY;
        }
    } else {
        if (!m->init_started) {
            m->init_started = true;
            dbg(m, "CP-> link up, audio on");
            m->hal.set_codec(m->hal.ctx, false);
            m->init_phase = 0;
            m->ex_counter = 3;
            m->init_delay = 25;
            m->init_index = 0;
            m->hold = 5;
            m->sg = false;
        } else if (!m->hold && (!m->radio_on || wk)) {
            m->hal.sip_hangup(m->hal.ctx);
            m->hold = 5;
        }
        led1(m, MODES_D_LED_ON);
        ts590_cp_init_step(m);
    }
}

/* ---- mode 19: IC-8100 CI-V ---- */

static void ic8100_frame_done(struct modes_d *m)
{
    m->rx[m->rx_count++] = 0xfd;
    uint8_t n = 0;
    while (m->rx[n] != 0xfd)
        ++n;
    m->rx_count = 0;
    if (!is_cp(m)) {
        m->hal.switch_send(m->hal.ctx, m->rx, n, MODES_D_HDR_CAT);
        m->hal.udp_send(m->hal.ctx, m->rx, n, MODES_D_HDR_CAT);
        return;
    }
    m->data_seen = true;
    if (n == 1 && m->rx[0] == 0xf0) {
        m->connect_event = 1;
        m->event_guard = 50;
    } else if (n == 2 && m->rx[0] == 0x08 && m->rx[1] == 0x80) {
        m->connect_event = 1;
        m->event_guard = 22;
    } else if (n == 2 && m->rx[0] == 0x08 && m->rx[1] == 0x00 && !m->event_guard) {
        m->connect_event = 0x20;
    }
    m->hal.udp_send(m->hal.ctx, m->rx, n, MODES_D_HDR_CAT);
}

static void ic8100_serial_poll(struct modes_d *m)
{
    int b;
    while ((b = m->hal.com_read(m->hal.ctx)) != -1) {
        if (b == 0xfe) {
            m->rx_count = 0;
            continue;
        }
        if (b == 0xfd) {
            ic8100_frame_done(m);
            return;
        }
        if (m->rx_count >= MODES_D_RX_MAX)
            warn(m, "COM0 receive buffer full");
        else
            m->rx[m->rx_count++] = (uint8_t)b;
    }
}

static void ic8100_udp_rx(struct modes_d *m, const uint8_t *p, size_t len)
{
    if (!len || p[0] != 0xfe) {
        warn(m, "network message of unknown type");
        return;
    }
    rs_activity(m);
    uint8_t out[MODES_D_BUF];
    size_t n = 0;
    out[n++] = 0xfe;
    for (size_t i = 1; i < len && p[i] != 0xfd; ++i)
        out[n++] = p[i];
    out[n++] = 0xfd;
    radio_write(m, out, n);
}

/* ---- periodic: modes 15 / 16 (identical logic), 17, 19 ---- */

/* A call attempt: hold-off elapsed, a request pending (or the panel still wants the link) and no call inhibit. */
static bool ft_may_call(struct modes_d *m)
{
    return !m->hold && (query_wake(m) || m->link_wanted) && !m->in.call_inhibit;
}

static void ft_cp_periodic(struct modes_d *m)
{
    const uint8_t s = m->in.call_state;
    if (m->hold && !query_wake(m))
        --m->hold;
    if (s == 2) {
        if (!m->audio_on) {
            m->audio_on = true;
            dbg(m, "CP-> link up, audio on");
            m->hal.set_codec(m->hal.ctx, false);
            m->hold = MODES_D_CALL_RETRY;
            m->remote_hangup = false;
        } else if (!m->hold) {
            if (m->remote_hangup || !m->in.p326) {
                m->link_wanted = false;
                dbg(m, "CP-> off requested, hanging up");
                m->hal.sip_hangup(m->hal.ctx);
                m->hold = 10;
            }
            if (m->in.p326 && m->power_sent != m->power_stable) {
                m->power_sent = m->power_stable;
                m->hal.sip_info(m->hal.ctx, m->power_sent ? "ONOFF1" : "ONOFF0");
            }
        }
        led1(m, MODES_D_LED_ON);
    } else if (s == 6) {
        m->audio_on = false;
        if (!m->in.p326)
            warn(m, "CP-> panel off, call error");
        if (ft_may_call(m)) {
            warn(m, "CP-> radio wanted on, calling again after an error");
            m->hal.sip_call(m->hal.ctx, false);
            m->hold = MODES_D_CALL_RETRY;
        }
        blink_err_led(m);
    } else if (s == 0) {
        m->audio_on = false;
        if (ft_may_call(m)) {
            m->link_wanted = true;
            dbg(m, "CP-> radio wanted on, calling from idle");
            m->hal.sip_call(m->hal.ctx, false);
            m->hold = MODES_D_CALL_RETRY;
        }
        led1(m, MODES_D_LED_OFF);
    } else if (ft_may_call(m)) {
        dbg(m, "CP-> radio wanted on, calling again (other call state)");
        m->hal.sip_call(m->hal.ctx, true);
        m->hold = MODES_D_CALL_RETRY;
    }
}

static void ft_rs_periodic(struct modes_d *m)
{
    const uint8_t s = m->in.call_state;
    if (m->hold)
        --m->hold;
    const bool key_held = m->in.p325 && m->hold && !m->cfg.leave_radio_on;   /* the key switches a radio that is on off */
    switch (s) {
    case 0:
        if (m->in.p325 && key_held) {
            m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, true);
            dbg(m, "R-> no call, radio off");
        } else {
            m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, false);
            m->radio_seen_on = false;
            m->hal.set_cat_alive(m->hal.ctx, 0);
        }
        m->hal.pin_set(m->hal.ctx, MODES_D_PIN_P326, false);
        led1(m, MODES_D_LED_OFF);
        break;
    case 2:
        if (m->in.p325) {
            if (!m->radio_seen_on) {
                dbg(m, "R-> radio power on seen");
                m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, false);
                m->radio_seen_on = true;
            }
        } else {
            m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, true);
            m->radio_seen_on = false;
        }
        led1(m, MODES_D_LED_ON);
        m->hold = 50;
        break;
    case 3:
        dbg(m, "R-> incoming call, answering");
        if (m->hal.sip_answer(m->hal.ctx) == 2) {
            m->hal.set_codec(m->hal.ctx, true);
            m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, false);
            m->radio_seen_on = false;
            led1(m, MODES_D_LED_OFF);
        }
        m->hold = 50;
        break;
    default:
        if (m->in.p325 && key_held) {
            m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, true);
            warn(m, "R-> call error, radio off");
        } else {
            m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, false);
            m->radio_seen_on = false;
        }
        m->hal.pin_set(m->hal.ctx, MODES_D_PIN_P326, false);
        blink_err_led(m);
        break;
    }
}

static void ftm350_periodic(struct modes_d *m)
{
    const uint8_t s = m->in.call_state;
    if (is_cp(m))
        m->hal.pin_set(m->hal.ctx, MODES_D_PIN_P326, true);
    if (m->hold) {
        --m->hold;
        (void)query_wake(m);
    }
    if (is_cp(m)) {
        switch (s) {
        case 0:
            m->audio_on = false;
            if (ft_may_call(m)) {
                dbg(m, "CP-> radio wanted on, calling from idle");
                m->hal.sip_call(m->hal.ctx, false);
                m->hold = MODES_D_CALL_RETRY;
            }
            led1(m, MODES_D_LED_OFF);
            break;
        case 2:
            if (!m->audio_on) {
                m->audio_on = true;
                dbg(m, "CP-> link up, audio on");
                m->hal.set_codec(m->hal.ctx, false);
            }
            if (m->hold || !query_wake(m)) {
                led1(m, MODES_D_LED_ON);
                break;
            }
            m->link_wanted = false;
            dbg(m, "CP-> off requested, hanging up");
            m->hal.sip_hangup(m->hal.ctx);
            m->hold = 10;
            led1(m, MODES_D_LED_ON);
            break;
        case 6:
            m->audio_on = false;
            if (ft_may_call(m)) {
                warn(m, "CP-> radio wanted on, calling again after an error");
                m->hal.sip_call(m->hal.ctx, false);
                m->hold = MODES_D_CALL_RETRY;
            }
            blink_err_led(m);
            break;
        default:
            if (ft_may_call(m)) {
                dbg(m, "CP-> radio wanted on, calling again (other call state)");
                m->hal.sip_call(m->hal.ctx, true);
                m->hold = MODES_D_CALL_RETRY;
            }
            break;
        }
        return;
    }
    switch (s) {
    case 0:
        if (m->radio_seen_on) {
            m->radio_seen_on = false;
            m->hal.set_cat_alive(m->hal.ctx, 0);
        }
        led1(m, MODES_D_LED_OFF);
        break;
    case 2:
        if (!m->radio_seen_on) {
            dbg(m, "R-> radio power on seen");
            m->radio_seen_on = true;
            m->hold = MODES_D_CALL_RETRY;
        } else if (!m->hold && query_wake(m)) {
            dbg(m, "R-> off requested, hanging up");
            m->hal.sip_hangup(m->hal.ctx);
            m->hold = 10;
        }
        led1(m, MODES_D_LED_ON);
        break;
    case 3:
        if (m->hal.sip_answer(m->hal.ctx) == 2) {
            m->hal.set_codec(m->hal.ctx, true);
            m->radio_seen_on = false;
            led1(m, MODES_D_LED_OFF);
            m->hold = MODES_D_CALL_RETRY;
        }
        break;
    default:
        m->radio_seen_on = false;
        blink_err_led(m);
        break;
    }
}

static void ic8100_periodic(struct modes_d *m)
{
    const uint8_t s = m->in.call_state;
    if (!is_cp(m)) {
        switch (s) {
        case 0:
            if (m->radio_seen_on) {
                m->radio_seen_on = false;
                m->hal.set_cat_alive(m->hal.ctx, 0);
            }
            led1(m, MODES_D_LED_OFF);
            rs_power_line_off(m);
            break;
        case 2:
            m->radio_seen_on = true;
            led1(m, MODES_D_LED_ON);
            m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, true);
            break;
        case 3:
            dbg(m, "R-> incoming call, answering");
            if (m->hal.sip_answer(m->hal.ctx) != 2)
                break;
            m->hal.set_codec(m->hal.ctx, true);
            m->radio_seen_on = false;
            led1(m, MODES_D_LED_OFF);
            m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, true);
            break;
        case 6:
            m->radio_seen_on = false;
            if (!m->err_led_pending) {
                m->err_led_pending = true;
                m->hal.led_set(m->hal.ctx, 1, MODES_D_LED_ERROR);
            }
            rs_power_line_off(m);
            break;
        default:
            break;
        }
        return;
    }
    dec8(&m->hold);
    dec8(&m->event_guard);
    if (m->connect_event >= 3)
        --m->connect_event;
    const bool wanted = m->connect_event == 1 || (m->link_wanted && !m->in.call_inhibit);
    switch (s) {
    case 6:
        m->audio_on = false;
        if (!m->hold && wanted) {
            m->connect_event = 0;
            warn(m, "CP-> radio wanted on, calling again after an error");
            m->hal.sip_call(m->hal.ctx, false);
            m->hold = MODES_D_CALL_RETRY;
        }
        m->err_led_pending = true;   /* stores 2 on every pass, also over the 1 of a timeout */
        m->error_byte_forced = true;
        m->hal.led_set(m->hal.ctx, 1, MODES_D_LED_ERROR);
        break;
    case 0:
        m->audio_on = false;
        if (!m->hold && wanted) {
            if (m->cfg.auto_connect)
                m->link_wanted = true;
            dbg(m, "CP-> radio wanted on, calling from idle");
            m->hal.sip_call(m->hal.ctx, false);
            m->connect_event = 0;
            m->hold = MODES_D_CALL_RETRY;
        }
        led1(m, MODES_D_LED_OFF);
        break;
    case 2:
        if (!m->audio_on) {
            m->audio_on = true;
            m->link_wanted = true;
            dbg(m, "CP-> link up, audio on");
            m->hal.set_codec(m->hal.ctx, false);
        }
        if (!m->hold && m->connect_event == 2) {
            m->connect_event = 0;
            m->link_wanted = false;
            dbg(m, "CP-> off requested, hanging up");
            m->hal.sip_hangup(m->hal.ctx);
            m->hold = 5;
        }
        led1(m, MODES_D_LED_ON);
        break;
    default:
        if (m->hold)
            break;
        if (m->connect_event != 1 && (!m->link_wanted || m->in.call_inhibit))
            break;
        m->connect_event = 0;
        dbg(m, "CP-> radio wanted on, calling again (other call state)");
        m->hal.sip_call(m->hal.ctx, true);
        m->hold = MODES_D_CALL_RETRY;
        break;
    }
}

void modes_d_periodic(struct modes_d *m)
{
    if (!m->in.link_ready)
        return;
    if (ts590_link(m))
        ts590_periodic_head(m);   /* v2.95 sends the beep restore before the 8V synchroniser */
    m->hal.eight_volt_status(m->hal.ctx, m->in.call_state);
    switch (m->mode) {
    case MODES_D_FT857:
    case MODES_D_FT100:
        if (is_cp(m)) {
            ft_cp_periodic(m);
        } else {
            ft_rs_periodic(m);
        }
        break;
    case MODES_D_FTM350:
        ftm350_periodic(m);
        break;
    case MODES_D_TS590:
    case MODES_D_CTRL:
        ts590_periodic(m);
        break;
    case MODES_D_IC8100:
        ic8100_periodic(m);
        break;
    default:
        break;
    }
}

/* ---- entry points ---- */

void modes_d_serial_poll(struct modes_d *m)
{
    switch (m->mode) {
    case MODES_D_FT857:
        ft857_serial_poll(m);
        break;
    case MODES_D_FT100:
        ft100_serial_poll(m);
        break;
    case MODES_D_FTM350:
        ftm350_serial_poll(m);
        break;
    case MODES_D_TS590:
    case MODES_D_CTRL:
        ts590_serial_poll(m);
        break;
    case MODES_D_IC8100:
        ic8100_serial_poll(m);
        break;
    default:
        break;
    }
}

void modes_d_udp_rx(struct modes_d *m, const uint8_t *dgram, size_t len)
{
    if (!in_call(m) || len < 1 || len > MODES_D_UDP_MAX || dgram[0] != 0)
        return;
    const uint8_t *p = dgram + 1;
    const size_t n = len - 1;
    switch (m->mode) {
    case MODES_D_FT857:
        ft857_udp_rx(m, p, n);
        break;
    case MODES_D_FT100:
        ft100_udp_rx(m, p, n);
        break;
    case MODES_D_FTM350:
        ftm350_udp_rx(m, p, n);
        break;
    case MODES_D_TS590:
    case MODES_D_CTRL:
        ts590_udp_rx(m, p, n);
        break;
    case MODES_D_IC8100:
        ic8100_udp_rx(m, p, n);
        break;
    default:
        break;
    }
}

/* ---- SIP radio data ---- */

static void sip_tail(struct modes_d *m, const char *body)
{
    if (is_cp(m)) {
        if (strcmp(body, "RemoteDisconnect") == 0 && in_call(m)) {
            m->remote_hangup = true;
            m->wake_flag = true;
            m->connect_event = 2;
            m->hal.remote_disconnect(m->hal.ctx);
            dbg(m, "CP-> radio unit asks to hang up");
        }
        if (m->mode != MODES_D_FTM350) {
            if (strcmp(body, "8VOn") == 0) {
                m->hal.pin_set(m->hal.ctx, MODES_D_PIN_P326, true);
                dbg(m, "CP-> radio unit reports 8V on");
            } else if (strcmp(body, "8VOff") == 0) {
                m->hal.pin_set(m->hal.ctx, MODES_D_PIN_P326, false);
                dbg(m, "CP-> radio unit reports 8V off");
            }
        }
        return;
    }
    if (strncmp(body, "8VOn", 4) == 0) {
        dbg(m, "R-> panel reports 8V on");
        m->hal.eight_volt_start(m->hal.ctx, strcmp(body, "8VOnFSK") == 0);
    } else if (strcmp(body, "8VOff") == 0) {
        dbg(m, "R-> panel reports 8V off");
        m->hal.eight_volt_stop(m->hal.ctx);
    }
}

void modes_d_sip_data(struct modes_d *m, const char *body)
{
    if (m->cfg.sip_debug)
        say(m, RADIO_TRACE, "SIP INFO in");
    if (m->err_led_pending) {
        m->err_led_pending = false;
        m->hal.led_set(m->hal.ctx, 1, in_call(m) ? MODES_D_LED_ON : MODES_D_LED_OFF);
    }
    if (ts590_link(m) || m->mode == MODES_D_IC8100) {
        sip_tail(m, body);
        return;
    }
    if (!is_cp(m))
        m->hal.set_cat_alive(m->hal.ctx, MODES_D_ACTIVITY_TICKS);
    if (m->mode != MODES_D_FTM350 && !is_cp(m) && m->in.p325) {
        if (strcmp(body, "ONOFF1") == 0) {
            m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, true);
            return;
        }
        if (strcmp(body, "ONOFF0") == 0) {
            m->hal.pin_set(m->hal.ctx, MODES_D_PIN_POWER_KEY, false);
            return;
        }
    }
    sip_tail(m, body);
}

/* ---- mode 10 twin radios: model classification ("ID" answers) ---- */

enum modes_d_yaesu_model modes_d_yaesu_classify_id(const char *msg)
{
    if (strncmp(msg, "ID", 2) != 0)
        return MODES_D_YAESU_NONE;
    const uint16_t n = (uint16_t)parse_int((const uint8_t *)msg + 2);
    if (n >= 100 && n <= 199)
        return MODES_D_YAESU_FT9000;
    if ((uint16_t)(n - 300) <= 49)
        return MODES_D_YAESU_FT950;
    if ((uint16_t)(n - 350) <= 49)
        return MODES_D_YAESU_FT5000;
    if ((uint16_t)(n - 240) <= 10)
        return MODES_D_YAESU_FT450;
    return MODES_D_YAESU_FT2000;
}
