/* SPDX-License-Identifier: GPL-3.0-or-later */
/* radioctrl core. */
#include "radioctrl.h"
#include "util/fmt.h"

#include <ctype.h>
#include <stdarg.h>
#include <string.h>

enum {
    SEND_FAIL_RESET_MS = 5000, /* radioctrl udp alloc error: reboot after 5 s */
    SEND_FAIL_RESET_REASON = 7,
    RX_ALIVE_TICKS = 45,
    CAT_ALIVE_TICKS = 180,
    KEEPALIVE_IN_CALL_TICKS = 30,
    KEEPALIVE_IDLE_TICKS = 15,
    CALL_STATE_IN_CALL = 2,
    RESOLVE_FAILED = 0xff,
    RESOLVE_RETRY_SECONDS = 30,
    SEND_FAILURES_MAX = 10,
    POWER_UNKNOWN = 2,
    POWER_SAMPLES = 3,
    POWER_SLOW_TICKS = 100,
    LED_OFF = 0,
    LED_ON = 0xffff,
    LED_BLINK = 0x0f0f,
    MODE_COM_TIMEOUT_RADIO_PTT = 2,
    MODE_COM_TIMEOUT_POWER_LINE = 6,
    MODE_5 = 5,
    MODE_EM = 11,
    MODE_IC2725 = 7,
};

static void logf_(const struct radioctrl *rc, const char *fmt, ...)
{
    char line[160];
    va_list ap;

    if (rc->hal.log == NULL)
        return;
    va_start(ap, fmt);
    (void)fmt_vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    rc->hal.log(rc->hal.ctx, LOG_TAG(LOG_RADIO, LOG_DEBUG), line);
}

static bool debug_at_least(const struct radioctrl *rc, unsigned level)
{
    return rc->cfg.debug_level >= level;
}

static bool in_call(const struct radioctrl *rc)
{
    return rc->hal.call_state(rc->hal.ctx) == CALL_STATE_IN_CALL;
}

static bool pin_read(const struct radioctrl *rc, enum radioctrl_pin pin)
{
    return rc->hal.gpio_read(rc->hal.ctx, pin);
}

static void pin_write(const struct radioctrl *rc, enum radioctrl_pin pin, bool level)
{
    rc->hal.gpio_write(rc->hal.ctx, pin, level);
}

bool radioctrl_in0_ptt(uint8_t in0_mode, bool in0_pin_high)
{
    return in0_mode == RC_IN0_PTT && !in0_pin_high;
}

bool radioctrl_ptt_request(bool sense_p325_high, uint8_t in0_mode, bool in0_pin_high, bool keyer_latch)
{
    return sense_p325_high || radioctrl_in0_ptt(in0_mode, in0_pin_high) || keyer_latch;
}

bool radioctrl_is_mute_on(const uint8_t *msg, size_t len)
{
    return len == RADIOCTRL_MUTE_PATTERN_LEN && memcmp(msg, ptt_marker_on, len) == 0;
}

bool radioctrl_is_mute_off(const uint8_t *msg, size_t len)
{
    return len == RADIOCTRL_MUTE_PATTERN_LEN && memcmp(msg, ptt_marker_off, len) == 0;
}

void radioctrl_init(struct radioctrl *rc, const struct radioctrl_config *cfg,
                    const struct radioctrl_hal *hal)
{
    memset(rc, 0, sizeof *rc);
    rc->cfg = *cfg;
    rc->hal = *hal;
    rc->keepalive_ticks = 1;            /* .data initial values */
    rc->auto_connect_ticks = 5;
    rc->power_stable = POWER_UNKNOWN;
    rc->power_filtered = POWER_UNKNOWN;
}

void radioctrl_select_mode(struct radioctrl *rc,
                           const struct radioctrl_mode_handlers *const table[RADIOCTRL_MODE_COUNT],
                           uint8_t mode)
{
    const struct radioctrl_mode_handlers *h = NULL;

    memset(&rc->mode, 0, sizeof rc->mode);
    if (mode >= RADIOCTRL_MODE_COUNT) {
        logf_(rc, "unknown program mode %d\n", mode);
        return;
    }
    h = table[mode];
    if (h != NULL)
        rc->mode = *h;
    if (mode == MODE_IC2725) {
        rc->ic2725_flag = pin_read(rc, RC_PIN_SENSE_P325);
        logf_(rc, "IC-2725 option %u\n", rc->ic2725_flag ? 1U : 0U);
    }
    if (rc->mode.drive_power_line && !rc->cfg.control_panel) {
        rc->hal.configure_outputs(rc->hal.ctx);
        pin_write(rc, RC_PIN_POWER_P130, false);
    }
    if (rc->mode.init != NULL)
        rc->mode.init(rc);
}

/* ---- peer and ports ---- */

void radioctrl_set_peer(struct radioctrl *rc, const uint8_t ip[4])
{
    memcpy(rc->peer_ip, ip, 4);
    rc->peer_known = true;
}

bool radioctrl_from_peer(const struct radioctrl *rc, const uint8_t ip[4])
{
    return in_call(rc) && rc->peer_known && memcmp(rc->peer_ip, ip, 4) == 0;
}

void radioctrl_set_tx_port(struct radioctrl *rc, uint16_t port)
{
    rc->tx_port = port;
    logf_(rc, "UDP send port set to %d\n", port);
}

/* Parse "a.b.c.d" (decimal octets, nothing else). */
static bool parse_dotted_quad(const char *s, uint8_t out[4])
{
    for (int i = 0; i < 4; ++i) {
        unsigned v = 0;
        int digits = 0;

        while (isdigit((unsigned char)*s) && digits < 4) {
            v = v * 10U + (unsigned)(*s - '0');
            ++s;
            ++digits;
        }
        if (digits == 0 || v > 255U)
            return false;
        out[i] = (uint8_t)v;
        if (i < 3) {
            if (*s != '.')
                return false;
            ++s;
        }
    }
    return *s == '\0';
}

void radioctrl_open(struct radioctrl *rc)
{
    uint8_t ip[4];

    if (rc->opened || !rc->hal.network_up(rc->hal.ctx))
        return;
    if (rc->cfg.control_panel) {
        if (rc->cfg.sip_contact[0] == '\0') {
            logf_(rc, "no SIP contact set\n");
            return;
        }
        if (isdigit((unsigned char)rc->cfg.sip_contact[0]) &&
            parse_dotted_quad(rc->cfg.sip_contact, ip)) {
            radioctrl_set_peer(rc, ip);
        } else {
            rc->hal.resolve_name(rc->hal.ctx, rc->cfg.sip_contact);
            rc->resolve_ttl = RADIOCTRL_SIP_PEER_RESOLVE_TTL;
        }
    } else {
        rc->peer_known = false;
    }
    if (!rc->hal.udp_open(rc->hal.ctx, RC_SOCK_RADIO, rc->cfg.cmd_port)) {
        logf_(rc, "cannot open the radio control UDP port\n");
        return;
    }
    if (rc->cfg.mode == MODE_EM)
        pin_write(rc, RC_PIN_RADIO_PTT, true);
    if (!rc->cfg.control_panel) {
        memset(rc->switch_ip, 0xff, sizeof rc->switch_ip);
        rc->switch_port = 0;
        rc->switch_ttl = 0;
        if (rc->hal.udp_open(rc->hal.ctx, RC_SOCK_SWITCH, rc->cfg.antenna_switch_port))
            rc->switch_open = true;
        else
            logf_(rc, "antenna switch: cannot open the UDP port\n");
    }
    rc->ready = true;
    rc->opened = true;
}

/* ---- tx ---- */

bool radioctrl_send(struct radioctrl *rc, const uint8_t *data, size_t len, enum radioctrl_hdr hdr,
                    uint8_t type)
{
    uint8_t buf[RADIOCTRL_TX_MAX];
    size_t msg_len;
    size_t pad = 0;
    size_t pos = 0;

    if (rc->hal.network_up == NULL || !rc->hal.network_up(rc->hal.ctx) || !in_call(rc))
        return false;
    if (!rc->opened) {
        logf_(rc, "radio control send failed: no UDP socket\n");
        return false;
    }
    if (!rc->peer_known) {
        logf_(rc, "radio control send failed: no peer address\n");
        return false;
    }
    if (type != 0 || hdr == RC_HDR_RAW)
        msg_len = len + 1;
    else if (hdr == RC_HDR_CAT)
        msg_len = len + 3;
    else if (hdr == RC_HDR_CAT_DOUBLE)
        msg_len = len + 4;
    else {
        logf_(rc, "unknown header type %d, datagram not sent\n", (int)hdr);
        return false;
    }
    if (debug_at_least(rc, 3))
        logf_(rc, "sending a %d-byte message\n", (int)msg_len);
    if ((size_t)rc->cfg.min_data_size > msg_len) {
        pad = (size_t)rc->cfg.min_data_size - msg_len;
        if (pad < 2)
            pad = 2;
    }
    if (pad + msg_len > sizeof buf)
        return false;
    if (pad != 0) {
        buf[pos++] = RADIOCTRL_PAD_MARK;
        buf[pos++] = (uint8_t)pad;
        memset(buf + pos, 0xff, pad - 2);
        pos += pad - 2;
    }
    buf[pos++] = type;
    if (type == 0 && hdr == RC_HDR_CAT)
        buf[pos++] = RADIOCTRL_CAT_START;
    else if (type == 0 && hdr == RC_HDR_CAT_DOUBLE) {
        buf[pos++] = RADIOCTRL_CAT_START;
        buf[pos++] = RADIOCTRL_CAT_START;
    }
    memcpy(buf + pos, data, len);
    pos += len;
    if (type == 0 && (hdr == RC_HDR_CAT || hdr == RC_HDR_CAT_DOUBLE))
        buf[pos++] = RADIOCTRL_CAT_END;
    if (!rc->hal.udp_send(rc->hal.ctx, RC_SOCK_RADIO, rc->peer_ip, rc->tx_port, buf, pos)) {
        logf_(rc, "no buffer for the radio control datagram\n");
        /* Deviation from v2.95, which restarts after a single one: a short lack of buffers or a lost route is no reason. */
        if (++rc->send_failures >= SEND_FAILURES_MAX) {
            rc->send_failures = 0;
            rc->hal.request_reset(rc->hal.ctx, SEND_FAIL_RESET_MS, SEND_FAIL_RESET_REASON);
        }
        return false;
    }
    rc->send_failures = 0;
    return true;
}

void radioctrl_send_timed(struct radioctrl *rc, const uint8_t ev[8])
{
    if (rc->opened && rc->peer_known)
        (void)radioctrl_send(rc, ev, 8, RC_HDR_NONE, RC_MSG_TIMED_A);
}

bool radioctrl_switch_send(struct radioctrl *rc, const uint8_t *data, size_t len, enum radioctrl_hdr hdr)
{
    uint8_t buf[RADIOCTRL_TX_MAX];
    size_t pos = 0;

    if (rc->cfg.control_panel || !rc->hal.network_up(rc->hal.ctx))
        return false;
    if (!rc->switch_open) {
        logf_(rc, "antenna switch: no UDP socket\n");
        return false;
    }
    if (rc->switch_ttl == 0)
        return false;
    if (len + 4 > sizeof buf)
        return false;
    buf[pos++] = RADIOCTRL_SWITCH_TYPE;
    if (hdr == RC_HDR_CAT || hdr == RC_HDR_CAT_DOUBLE) {
        buf[pos++] = RADIOCTRL_CAT_START;
        if (hdr == RC_HDR_CAT_DOUBLE)
            buf[pos++] = RADIOCTRL_CAT_START;
    }
    memcpy(buf + pos, data, len);
    pos += len;
    if (hdr == RC_HDR_CAT || hdr == RC_HDR_CAT_DOUBLE)
        buf[pos++] = RADIOCTRL_CAT_END;
    if (!rc->hal.udp_send(rc->hal.ctx, RC_SOCK_SWITCH, rc->switch_ip, rc->switch_port, buf, pos)) {
        logf_(rc, "antenna switch: no buffer for the datagram\n");
        return false;
    }
    return true;
}

/* ---- rx ---- */

static void com_forward(struct radioctrl *rc, enum radioctrl_com com, const uint8_t *data, size_t len)
{
    if (len != 0)
        rc->hal.com_write(rc->hal.ctx, com, data, len);
}

static void apply_output_byte(struct radioctrl *rc, uint8_t value, unsigned idx, enum radioctrl_pin pin)
{
    /* 0xff = leave alone; only in mode "I/O"; the pin is active low: nonzero drives it low. */
    if (value != 0xff && rc->cfg.out_mode[idx] == RC_OUT_IO)
        pin_write(rc, pin, value == 0);
}

enum radioctrl_dispatch_result radioctrl_dispatch_msg(struct radioctrl *rc, uint8_t *msg, uint16_t *len)
{
    size_t n = *len;
    uint8_t type;

    if (n >= 2 && msg[0] == RADIOCTRL_PAD_MARK) {
        size_t skip = msg[1];

        if (skip > n)
            return RC_DISPATCH_DROPPED;
        memmove(msg, msg + skip, n - skip);
        n -= skip;
        *len = (uint16_t)n;
    }
    if (n == 0)
        return RC_DISPATCH_DROPPED;
    type = msg[0];
    switch (type) {
    case RC_MSG_CAT:
        return RC_DISPATCH_NOT_CONTROL;
    case RC_MSG_OUTPUTS: {
        uint8_t o1 = n > 1 ? msg[1] : 0xff;
        uint8_t o2 = n > 2 ? msg[2] : 0xff;
        uint8_t o0 = n > 3 ? msg[3] : 0xff;

        if (rc->cfg.debug_level != 0)
            logf_(rc, "outputs: out1 %d, out2 %d, out0 %d\n", o1, o2, o0);
        apply_output_byte(rc, o1, 1, RC_PIN_OUT1);
        apply_output_byte(rc, o2, 2, RC_PIN_OUT2);
        apply_output_byte(rc, o0, 0, RC_PIN_OUT0);
        return RC_DISPATCH_HANDLED;
    }
    case RC_MSG_TIMED_A:
    case RC_MSG_TIMED_B: {
        uint8_t ev[8] = {0};

        memcpy(ev, msg + 1, n - 1 < sizeof ev ? n - 1 : sizeof ev);
        rc->hal.keyer_timed_event(rc->hal.ctx, ev, type == RC_MSG_TIMED_B);
        return RC_DISPATCH_HANDLED;
    }
    case RC_MSG_KEEPALIVE:
        if (debug_at_least(rc, 2))
            logf_(rc, "keep-alive received\n");
        return RC_DISPATCH_HANDLED;
    case RC_MSG_COM1:
        if (rc->cfg.com1_forward)
            com_forward(rc, RC_COM1, msg + 1, (n - 1) & 0xff);
        else if (rc->cfg.com2_function == 7)
            com_forward(rc, RC_COM2, msg + 1, (n - 1) & 0xff);
        return RC_DISPATCH_HANDLED;
    case RC_MSG_RTS0:
        if (rc->cfg.com1_log || debug_at_least(rc, 3))
            logf_(rc, "RTS0 set to %d\n", n > 1 ? msg[1] : 0);
        pin_write(rc, RC_PIN_RTS0, n > 1 && msg[1] != 0);
        return RC_DISPATCH_HANDLED;
    case RC_MSG_COM2:
        if (rc->cfg.com2_function != 0)
            com_forward(rc, RC_COM2, msg + 1, (n - 1) & 0xff);
        return RC_DISPATCH_HANDLED;
    case RC_MSG_MUTE_SEQ:
        if (in_call(rc)) {
            size_t plen = (n - 1) & 0xff;

            if (radioctrl_is_mute_on(msg + 1, plen))
                rc->mute_flag = 1;
            else if (radioctrl_is_mute_off(msg + 1, plen))
                rc->mute_flag = 0;
            rc->hal.mute_sequence(rc->hal.ctx, msg + 1, plen);
        }
        return RC_DISPATCH_HANDLED;
    case RC_MSG_KEYER_ASCII:
        if (!rc->cfg.control_panel)
            rc->hal.keyer_ascii(rc->hal.ctx, msg, n);
        return RC_DISPATCH_HANDLED;
    case RC_MSG_FSK:
        for (size_t i = 1; i < n; ++i)
            rc->hal.fsk_push(rc->hal.ctx, msg[i]);
        return RC_DISPATCH_HANDLED;
    default:
        logf_(rc, "unknown control message type %d\n", type);
        return RC_DISPATCH_UNKNOWN;
    }
}

enum radioctrl_dispatch_result radioctrl_receive(struct radioctrl *rc, const uint8_t *data, size_t len,
                                                 uint16_t src_port, const uint8_t **cat, size_t *cat_len)
{
    enum radioctrl_dispatch_result r;
    uint16_t n;

    if (rc->tx_port != src_port)
        logf_(rc, "peer UDP port now %d\n", src_port);
    rc->tx_port = src_port;
    if (!in_call(rc))
        return RC_DISPATCH_DROPPED;
    rc->rx_alive = RX_ALIVE_TICKS;
    if (len > RADIOCTRL_RX_MAX) {
        logf_(rc, "datagram too long (limit %d, got %d)\n", RADIOCTRL_RX_MAX, (int)len);
        return RC_DISPATCH_DROPPED;
    }
    memcpy(rc->rx_buf, data, len);
    n = (uint16_t)len;
    r = radioctrl_dispatch_msg(rc, rc->rx_buf, &n);
    if (cat != NULL)
        *cat = rc->rx_buf;
    if (cat_len != NULL)
        *cat_len = n;
    return r;
}

uint8_t radioctrl_cmd_activity(const struct radioctrl *rc) { return rc->rx_alive; }

/* status.htm "PTT" reads the PTT byte (mute_flag). */
bool radioctrl_ptt_on(const struct radioctrl *rc) { return rc->mute_flag != 0; }

bool radioctrl_switch_configured(const struct radioctrl *rc) { return rc->switch_ttl != 0; }

void radioctrl_note_cat_frame(struct radioctrl *rc)
{
    if (rc->cfg.control_panel)
        return;
    rc->cat_alive = CAT_ALIVE_TICKS;
    if (rc->comm_lost_led) {
        rc->comm_lost_led = 0;
        rc->hal.status_led(rc->hal.ctx, in_call(rc) ? LED_ON : LED_OFF);
    }
}

void radioctrl_switch_receive(struct radioctrl *rc, const uint8_t *data, size_t len,
                              const uint8_t src_ip[4], uint16_t src_port)
{
    /* The switch is a device of its own, so the call's peer says nothing about it. Deviation from v2.95, where any sender takes
     * over: the first device keeps its place until it has been silent for RADIOCTRL_SWITCH_TTL seconds. */
    if (rc->switch_ttl != 0 && memcmp(rc->switch_ip, src_ip, 4) != 0)
        return;
    if (rc->switch_ttl == 0)
        logf_(rc, "antenna switch connected from %u.%u.%u.%u port %u\n", src_ip[0], src_ip[1], src_ip[2],
              src_ip[3], src_port);
    rc->switch_ttl = RADIOCTRL_SWITCH_TTL;
    rc->switch_port = src_port;
    memcpy(rc->switch_ip, src_ip, 4);
    if (len == 0 || data[0] != RADIOCTRL_SWITCH_TYPE)
        return;
    if ((rc->cfg.mode != 1 && rc->cfg.mode != 3) || rc->cfg.com2_function == 9) {
        com_forward(rc, RC_COM2, data + 1, (len - 1) & 0xff);
    } else if (len > 1) {
        size_t n = (len - 1) & 0xff;

        rc->hal.radio_tx_begin(rc->hal.ctx);
        for (size_t i = 0; i < n; ++i)
            rc->hal.radio_tx_byte(rc->hal.ctx, data[1 + i]);
        rc->hal.radio_tx_end(rc->hal.ctx);
    }
}

/* ---- PTT delay, disconnect, wait ---- */

void radioctrl_ptt_delay_arm(struct radioctrl *rc)
{
    if (!rc->ptt_delay_armed)
        rc->ptt_off_ticks = (uint16_t)(rc->cfg.ptt_delay_ms / 10U + 1U);
    rc->ptt_delay_armed = true;
}

void radioctrl_ptt_delay_cancel(struct radioctrl *rc)
{
    rc->ptt_delay_armed = false;
    rc->ptt_off_ticks = 0;
}

void radioctrl_remote_disconnect(struct radioctrl *rc)
{
    if (!rc->cfg.control_panel) {
        logf_(rc, "R-> asking the control unit to hang up\n");
        rc->hal.sip_send_info(rc->hal.ctx, "RemoteDisconnect");
        return;
    }
    rc->disconnect_request = true;
    if (rc->cfg.mode == MODE_5)
        rc->connect_phase = in_call(rc) ? 2 : 1;
}

void radioctrl_start_settle_wait(struct radioctrl *rc)
{
    rc->wait_ticks = (rc->cfg.mode == 0x0f || rc->cfg.mode == 0x10) ? 200 : 50;
}

bool radioctrl_settle_done(const struct radioctrl *rc)
{
    return rc->wait_ticks == 0;
}

/* ---- timers ---- */

static void tick_resolve(struct radioctrl *rc)
{
    uint8_t ip[4];

    if (rc->resolve_ttl == 0)
        return;
    if (rc->resolve_ttl == RESOLVE_FAILED) {
        /* Deviation from v2.95, which never asks again: a panel that starts before its Internet link then needs a restart
         * before it connects on its own. */
        if (++rc->resolve_retry >= RESOLVE_RETRY_SECONDS && rc->hal.network_up(rc->hal.ctx)) {
            rc->hal.resolve_name(rc->hal.ctx, rc->cfg.sip_contact);
            rc->resolve_ttl = RADIOCTRL_SIP_PEER_RESOLVE_TTL;
        } else if (rc->resolve_retry > RESOLVE_RETRY_SECONDS) {
            rc->resolve_retry = RESOLVE_RETRY_SECONDS;
        }
        return;
    }
    if (rc->hal.resolve_result(rc->hal.ctx, ip)) {
        radioctrl_set_peer(rc, ip);
        rc->resolve_ttl = 0;
        logf_(rc, "SIP contact '%s' is %u.%u.%u.%u\n", rc->cfg.sip_contact, ip[0], ip[1],
              ip[2], ip[3]);
    }
    if (rc->resolve_ttl != 0) {
        --rc->resolve_ttl;
        if (rc->resolve_ttl == 0) {
            logf_(rc, "cannot resolve SIP contact '%s'\n", rc->cfg.sip_contact);
            rc->resolve_ttl = RESOLVE_FAILED;
            rc->resolve_retry = 0;
        }
    }
}

static void tick_comm_timeout(struct radioctrl *rc)
{
    if (rc->cat_alive == 0)
        return;
    --rc->cat_alive;
    if (rc->cat_alive != 0)
        return;
    logf_(rc, "link timeout, hanging up\n");
    rc->hal.sip_disconnect(rc->hal.ctx);
    if (rc->cfg.mode == MODE_COM_TIMEOUT_RADIO_PTT) {
        pin_write(rc, RC_PIN_RADIO_PTT, false);
    } else if (rc->cfg.mode == MODE_COM_TIMEOUT_POWER_LINE) {
        pin_write(rc, RC_PIN_RADIO_PTT, false);
        pin_write(rc, RC_PIN_POWER_P130, false);
    }
    if (rc->mode.on_comm_timeout != NULL)
        rc->mode.on_comm_timeout(rc);
    if (!rc->comm_lost_led) {
        rc->comm_lost_led = 1;      /* communication timeout */
        rc->hal.status_led(rc->hal.ctx, LED_BLINK);
    }
}

void radioctrl_tick_1s(struct radioctrl *rc)
{
    if (rc->rx_alive != 0)
        --rc->rx_alive;
    if (rc->switch_ttl != 0) {
        --rc->switch_ttl;
        if (rc->switch_ttl == 0)
            logf_(rc, "antenna switch timed out\n");
    }
    if (!in_call(rc)) {
        rc->keepalive_ticks = KEEPALIVE_IDLE_TICKS;
    } else {
        --rc->keepalive_ticks;
        if (rc->keepalive_ticks == 0) {
            (void)radioctrl_send(rc, (const uint8_t *)"Dummy", 5, RC_HDR_NONE, RC_MSG_KEEPALIVE);
            rc->keepalive_ticks = KEEPALIVE_IN_CALL_TICKS;
            if (debug_at_least(rc, 2))
                logf_(rc, "sending keep-alive\n");
        }
    }
    if (rc->cfg.control_panel) {
        if (rc->panel_activity != 0)
            --rc->panel_activity;
    } else {
        tick_comm_timeout(rc);
    }
    tick_resolve(rc);
    if (rc->ready && rc->cfg.control_panel && rc->cfg.auto_connect && rc->resolve_ttl == 0 &&
        rc->auto_connect_ticks != 0) {
        --rc->auto_connect_ticks;
        if (rc->auto_connect_ticks == 0) {
            logf_(rc, "auto connect: trying\n");
            radioctrl_remote_disconnect(rc);
        }
    }
}

static void tick_power_input(struct radioctrl *rc)
{
    bool level;

    if (rc->cfg.mode == MODE_COM_TIMEOUT_POWER_LINE)
        return;
    level = pin_read(rc, rc->cfg.mode == MODE_COM_TIMEOUT_RADIO_PTT ? RC_PIN_SENSE_P325
                                                                    : RC_PIN_POWER_P130);
    if (rc->power_stable != (uint8_t)level) {
        bool check = rc->power_sample_n >= POWER_SAMPLES;

        if (!check) {
            rc->power_samples[rc->power_sample_n++] = (uint8_t)level;
            check = rc->power_sample_n == POWER_SAMPLES;
        }
        if (check) {
            if (rc->power_samples[0] == rc->power_samples[1] &&
                rc->power_samples[1] == rc->power_samples[2] && rc->power_samples[2] == (uint8_t)level) {
                rc->power_stable = (uint8_t)level;
                if (level) {
                    rc->power_on_request = true;
                    if (debug_at_least(rc, 1))
                        logf_(rc, "power on: P1.30 is high\n");
                }
            }
            rc->power_sample_n = 0;
        }
    } else {
        rc->power_sample_n = 0;
    }
    if (rc->power_filtered != (uint8_t)level) {
        if (++rc->power_slow_n >= POWER_SLOW_TICKS) {
            rc->power_filtered = (uint8_t)level;
            rc->power_slow_n = 0;
        }
    } else {
        rc->power_slow_n = 0;
    }
}

static void tick_em_input(struct radioctrl *rc)
{
    uint8_t now = pin_read(rc, RC_PIN_SENSE_P325) ? 2 : 0;

    if (!in_call(rc) || now == rc->em_state)
        return;
    rc->em_state = now;
    rc->mute_flag = now;   /* the sense bit itself, 0 or 2 */
    rc->hal.sip_send_info(rc->hal.ctx, now != 0 ? "EOM1" : "EOM0");
    if (debug_at_least(rc, 1))
        logf_(rc, "sending E+M %d by SIP\n", now != 0);
}

void radioctrl_tick_10ms(struct radioctrl *rc)
{
    if (rc->wait_ticks != 0)
        --rc->wait_ticks;
    if (rc->ptt_off_ticks != 0) {
        --rc->ptt_off_ticks;
        if (rc->ptt_off_ticks == 0) {
            if (debug_at_least(rc, 1))
                logf_(rc, "PTT off after delay\n");
            rc->hal.ptt_set(rc->hal.ctx, false, false);
        }
    }
    if (rc->cfg.control_panel) {
        if (rc->cfg.mode == MODE_COM_TIMEOUT_POWER_LINE)
            return;
        tick_power_input(rc);
    }
    if (rc->cfg.mode == MODE_EM)
        tick_em_input(rc);
    if (rc->mode.tick_10ms != NULL)
        rc->mode.tick_10ms(rc);
}

/* ---- output pin policy ---- */

static bool connect_sense(const struct radioctrl *rc)
{
    return pin_read(rc, rc->cfg.board_rev >= 7 ? RC_PIN_SENSE_P022 : RC_PIN_SENSE_P119);
}

static const enum radioctrl_pin out_pins[3] = {RC_PIN_OUT0, RC_PIN_OUT1, RC_PIN_OUT2};

/* Level for OUTn on the radio side while the link is up; false in `*drive` = leave the pin alone. */
static bool remote_linked_level(const struct radioctrl *rc, unsigned i, bool *drive)
{
    uint8_t mode = rc->cfg.out_mode[i];
    bool tx_follows = rc->cfg.mode == 0 || rc->cfg.mode == MODE_EM;

    *drive = true;
    if (mode == RC_OUT_CONNECT)
        return connect_sense(rc);
    if (mode == RC_OUT_ONOFF)
        return rc->cfg.out_onoff[i];
    if (mode == RC_OUT_PTT)
        return tx_follows ? rc->tx_flag : rc->mute_flag != 0;
    *drive = false;
    return false;
}

/* Remote, link down: modes below ON/OFF drive low, ON/OFF follows its setting, others are untouched. */
static void remote_unlinked_pin(struct radioctrl *rc, unsigned i)
{
    uint8_t mode = rc->cfg.out_mode[i];

    if (mode < RC_OUT_ONOFF)
        pin_write(rc, out_pins[i], false);
    else if (mode == RC_OUT_ONOFF)
        pin_write(rc, out_pins[i], rc->cfg.out_onoff[i]);
}

static void update_outputs_unlinked(struct radioctrl *rc)
{
    if (rc->cfg.control_panel) {
        if (rc->cfg.out_mode[0] == RC_OUT_CONNECT)
            pin_write(rc, RC_PIN_OUT0, false);
        if (rc->cfg.out_mode[1] == RC_OUT_IO)
            pin_write(rc, RC_PIN_OUT1, false);
        if (rc->cfg.out_mode[2] == RC_OUT_IO)
            pin_write(rc, RC_PIN_OUT2, false);
    } else {
        for (unsigned i = 0; i < 3; ++i)
            remote_unlinked_pin(rc, i);
    }
    {
        uint8_t m = rc->cfg.mode;
        bool keep = m == 0x0c || m == 2 || rc->ic2725_flag;
        bool radio_side_only = m == 8 || m == 5 || m == 9 || m == 0x0e || m == 0x11;

        if (!keep && (!radio_side_only || !rc->cfg.control_panel))
            pin_write(rc, RC_PIN_RADIO_PTT, false);
    }
    rc->hal.reset_ext_inputs(rc->hal.ctx);
}

static void update_outputs_cp_linked(struct radioctrl *rc)
{
    const uint8_t *seq;
    size_t seq_len;

    if (rc->cfg.out_mode[0] == RC_OUT_CONNECT)
        pin_write(rc, RC_PIN_OUT0, connect_sense(rc));
    if (!rc->hal.mute_sequence_take(rc->hal.ctx, &seq, &seq_len)) {
        rc->hal.send_ext_inputs(rc->hal.ctx);
        return;
    }
    if (radioctrl_is_mute_on(seq, seq_len)) {
        rc->mute_flag = 1;
        rc->hal.speaker_mute(rc->hal.ctx, true);
        if (debug_at_least(rc, 2))
            logf_(rc, "CP-> speaker muted\n");
    } else if (radioctrl_is_mute_off(seq, seq_len)) {
        rc->mute_flag = 0;
        rc->hal.speaker_mute(rc->hal.ctx, false);
        if (debug_at_least(rc, 2))
            logf_(rc, "CP-> speaker unmuted\n");
    }
    (void)radioctrl_send(rc, seq, seq_len, RC_HDR_RAW, RC_MSG_MUTE_SEQ);
    rc->hal.send_ext_inputs(rc->hal.ctx);
}

void radioctrl_update_outputs(struct radioctrl *rc)
{
    bool linked;

    if (rc->link_phase != CALL_STATE_IN_CALL) {
        if (in_call(rc) && rc->ready) {
            rc->hal.reset_ext_inputs(rc->hal.ctx);
            rc->hal.queue_ext_inputs(rc->hal.ctx);
            rc->hal.mute_sequence_clear(rc->hal.ctx);
            rc->link_phase = CALL_STATE_IN_CALL;
        }
    } else if (!in_call(rc)) {
        rc->link_phase = rc->hal.call_state(rc->hal.ctx);
    }
    if (rc->cfg.control_panel && rc->cfg.out_mode[0] == RC_OUT_IO)
        pin_write(rc, RC_PIN_OUT0, connect_sense(rc));
    linked = in_call(rc) && rc->ready;
    if (!linked) {
        update_outputs_unlinked(rc);
        return;
    }
    if (rc->cfg.control_panel) {
        update_outputs_cp_linked(rc);
        return;
    }
    for (unsigned i = 0; i < 3; ++i) {
        bool drive;
        bool level = remote_linked_level(rc, i, &drive);

        if (drive)
            pin_write(rc, out_pins[i], level);
    }
    rc->hal.send_ext_inputs(rc->hal.ctx);
}
