/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Radio mode glue. */
#include "radio_modes.h"
#include "util/fmt.h"

#include <stddef.h>
#include <string.h>

enum {
    SIP_CALL_STATE_IN_CALL = 2,
    SIP_CALL_STATE_ERROR = 6,
    ACTIVITY_UNKNOWN = 2,
    LED_ON = 0xffff,
    LED_RESOLVING = 0x00ff,
    MODE_ICOM_CIV_RADIO_SITE_FIRST = 0,
    MODE_TS480 = 5,
    MODE_AURORA = 6,
    MODE_IC2725 = 7,
    MODE_ICE2820 = 9,
    MODE_YAESU_FT100 = 16,
    MODE_FTM350 = 17,
    MODE_IC7100 = 2,
    MODE_TRANSPARENT_EM = 11,
    MODE_K3_TWIN = 14,
    MODE_GROUP_D_LAST = 20   /* 15..19 of v2.95 and OpenRRC mode 20 (modes_d.h MODES_D_CTRL) */
};

static const char CAT_PS_OFF[] = "PS0;";

static struct radio_modes *from_rc(struct radioctrl *rc)
{
    return (struct radio_modes *)((char *)rc - offsetof(struct radio_modes, rc));
}

static struct radio_modes *from_ctx(void *ctx)
{
    return (struct radio_modes *)ctx;
}

enum radio_modes_group radio_modes_group_of(uint8_t mode)
{
    if (mode <= 4)
        return RADIO_MODES_GROUP_A;
    if (mode <= 9)
        return RADIO_MODES_GROUP_B;
    if (mode <= 14)
        return RADIO_MODES_GROUP_C;
    if (mode <= MODE_GROUP_D_LAST)
        return RADIO_MODES_GROUP_D;
    return RADIO_MODES_GROUP_NONE;
}

/* ---- small helpers over the core hal ---- */

static bool in_call(const struct radio_modes *rm)
{
    return rm->rc.hal.call_state(rm->rc.hal.ctx) == SIP_CALL_STATE_IN_CALL;
}

static bool pin_read(struct radio_modes *rm, enum radioctrl_pin pin)
{
    return rm->rc.hal.gpio_read(rm->rc.hal.ctx, pin);
}

static void pin_write(struct radio_modes *rm, enum radioctrl_pin pin, bool level)
{
    rm->rc.hal.gpio_write(rm->rc.hal.ctx, pin, level);
}

static void log_line(struct radio_modes *rm, uint8_t tag, const char *line)
{
    if (rm->rc.hal.log != NULL)
        rm->rc.hal.log(rm->rc.hal.ctx, tag, line);
}

static bool link_ready(struct radio_modes *rm)
{
    return rm->rc.hal.network_up(rm->rc.hal.ctx) && rm->rc.ready && rm->hal.system_ready(rm->hal.ctx);
}

static void radio_write(struct radio_modes *rm, const uint8_t *data, size_t len)
{
    size_t i;

    rm->rc.hal.radio_tx_begin(rm->rc.hal.ctx);
    for (i = 0; i < len; ++i)
        rm->rc.hal.radio_tx_byte(rm->rc.hal.ctx, data[i]);
    rm->rc.hal.radio_tx_end(rm->rc.hal.ctx);
}

static int sip_run(struct radio_modes *rm, enum sip_command cmd, const char *arg)
{
    return rm->hal.sip_command(rm->hal.ctx, (int)cmd, arg);
}

static void sip_call_contact(struct radio_modes *rm)
{
    (void)sip_run(rm, SIP_CMD_CALL, rm->rc.cfg.sip_contact);
}

/* ---- state bytes shared by the core and the modules ---- */

static void to_u8(uint8_t *mod, bool rc)
{
    if ((*mod != 0) != rc)
        *mod = rc ? 1U : 0U;
}

static void to_bool(bool *mod, bool rc)
{
    *mod = rc;
}

/* Export of a module's bool view of the "Last link error" byte (comm_lost_led): the mode handlers store 2 when it is 0 and clear it to 0; the communication
 * timeout (radioctrl) stores 1 when it is 0. Only an on/off change is exported, so a 1 survives a module that keeps
 * its error LED on. */
static void export_error_byte(struct radio_modes *rm, bool on)
{
    if ((rm->rc.comm_lost_led != 0) != on)
        rm->rc.comm_lost_led = on ? 2U : 0U;
}

static void import_a(struct radio_modes *rm, struct modes_a *a)
{
    struct radioctrl *rc = &rm->rc;

    a->tx_port = rc->tx_port;
    a->panel_tx_recent = rc->panel_activity;
    a->silence_ticks = rc->cat_alive;
    to_bool(&a->led_error_shown, rc->comm_lost_led != 0);
    to_bool(&a->request_power, rc->power_on_request);
    to_bool(&a->request_connect, rc->disconnect_request);
    a->remote_disconnect = rc->power_filtered;
    a->power_switch = rc->power_stable;
    a->ptt = rc->mute_flag;
    to_u8(&a->ptt_keyer, rc->ptt_by_keyer);
    to_u8(&a->ptt_rtp, rc->ptt_by_rtp);
    a->tx_memo = rc->tx_flag ? 1U : 0U;
}

static void export_a(struct radio_modes *rm, struct modes_a *a)
{
    struct radioctrl *rc = &rm->rc;

    rc->tx_port = a->tx_port;
    rc->panel_activity = a->panel_tx_recent;
    rc->cat_alive = a->silence_ticks;
    if (a->error_byte_forced) {
        rc->comm_lost_led = 2;
        a->error_byte_forced = false;
    } else {
        export_error_byte(rm, a->led_error_shown);
    }
    rc->power_on_request = a->request_power;
    rc->disconnect_request = a->request_connect;
    rc->power_filtered = a->remote_disconnect;
    rc->power_stable = a->power_switch;
    rc->mute_flag = a->ptt;
    rc->ptt_by_keyer = a->ptt_keyer != 0;
    rc->ptt_by_rtp = a->ptt_rtp != 0;
    rc->tx_flag = a->tx_memo != 0;
}

/* Modes 5, 7 and 9 keep their connect/hang-up request in the byte the core also writes (radioctrl_remote_disconnect). */
static bool shares_connect_byte(const struct radio_modes *rm)
{
    const uint8_t mode = rm->rc.cfg.mode;

    return mode == MODE_TS480 || mode == MODE_IC2725 || mode == MODE_ICE2820;
}

static void import_b(struct radio_modes *rm)
{
    struct radioctrl *rc = &rm->rc;
    struct modes_b *b = &rm->m.b;

    b->activity = rc->cat_alive;
    b->head_alive = rc->panel_activity;
    b->err_led = rc->comm_lost_led ? (b->err_led != 0 ? b->err_led : 1U) : 0U;
    to_bool(&b->power_key_latch, rc->power_on_request);
    b->ptt_out = rc->mute_flag;
    to_u8(&b->rtp_ptt, rc->ptt_by_rtp);
    to_bool(&b->keyer_ptt, rc->ptt_by_keyer);
    b->tx_memo = rc->tx_flag ? 1U : 0U;
    b->remote_hangup = rc->power_filtered;
    if (shares_connect_byte(rm))
        b->conn_req = rc->connect_phase;
}

static void export_b(struct radio_modes *rm)
{
    struct radioctrl *rc = &rm->rc;
    const struct modes_b *b = &rm->m.b;

    rc->cat_alive = b->activity;
    rc->panel_activity = b->head_alive;
    export_error_byte(rm, b->err_led != 0);
    rc->power_on_request = b->power_key_latch;
    rc->mute_flag = b->ptt_out;
    rc->ptt_by_rtp = b->rtp_ptt != 0;
    rc->ptt_by_keyer = b->keyer_ptt;
    rc->tx_flag = b->tx_memo != 0;
    rc->power_filtered = b->remote_hangup;
    if (shares_connect_byte(rm))
        rc->connect_phase = b->conn_req;
}

static void import_c(struct radio_modes *rm)
{
    struct radioctrl *rc = &rm->rc;
    struct mc_ctx *c = &rm->m.c;

    c->activity = rc->cat_alive;
    c->panel_activity = rc->panel_activity;
    to_bool(&c->led_error_shown, rc->comm_lost_led != 0);
    c->ptt_state = rc->mute_flag;
    to_u8(&c->ptt_out, rc->tx_flag);
    to_u8(&c->ptt_src_keyer, rc->ptt_by_keyer);
    to_u8(&c->ptt_src_rtp, rc->ptt_by_rtp);
    if (c->mode == MC_MODE_TRANSPARENT)
        c->e_lead_last = rc->em_state != 0;
}

static void export_c(struct radio_modes *rm)
{
    struct radioctrl *rc = &rm->rc;
    const struct mc_ctx *c = &rm->m.c;

    rc->cat_alive = c->activity;
    rc->panel_activity = c->panel_activity;
    export_error_byte(rm, c->led_error_shown);
    rc->mute_flag = c->ptt_state;
    rc->tx_flag = c->ptt_out != 0;
    rc->ptt_by_keyer = c->ptt_src_keyer != 0;
    rc->ptt_by_rtp = c->ptt_src_rtp != 0;
    if (c->mode == MC_MODE_TRANSPARENT)
        rc->em_state = c->e_lead_last ? 2U : 0U;
}

static void import_d(struct radio_modes *rm)
{
    struct radioctrl *rc = &rm->rc;
    struct modes_d *d = &rm->m.d;

    d->power_stable = rc->power_stable;
    /* Any nonzero value is a pending hang-up request. */
    if ((rc->power_filtered != 0) != d->remote_hangup)
        d->remote_hangup = rc->power_filtered != 0;
    to_bool(&d->err_led_pending, rc->comm_lost_led != 0);
    to_bool(&d->ptt_active, rc->mute_flag != 0);
    d->connect_event = rc->connect_phase;
    d->wake_flag = rm->latch_wake;
    d->data_seen = false;
}

static void export_d(struct radio_modes *rm)
{
    struct radioctrl *rc = &rm->rc;
    struct modes_d *d = &rm->m.d;

    rc->power_stable = d->power_stable;
    if ((rc->power_filtered != 0) != d->remote_hangup)
        rc->power_filtered = d->remote_hangup ? 1U : 0U;
    if (d->error_byte_forced) {
        rc->comm_lost_led = 2;
        d->error_byte_forced = false;
    } else {
        export_error_byte(rm, d->err_led_pending);
    }
    /* modes_d writes the byte only on an on/off transition (1 or 0); a level the PTT entry
     * stored (2 after an FSK start) stays while the mode keeps it on. */
    if ((rc->mute_flag != 0) != d->ptt_active)
        rc->mute_flag = d->ptt_active ? 1U : 0U;
    rc->connect_phase = d->connect_event;
    rm->latch_wake = d->wake_flag;
    if (d->data_seen)
        rc->panel_activity = 2;
    d->data_seen = rc->panel_activity != 0;
}

/* ---- group A ---- */

static int a_com0_read(void *ctx) { return from_ctx(ctx)->hal.com0_read(from_ctx(ctx)->hal.ctx); }

static void a_com0_write(void *ctx, uint8_t b)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->rc.hal.radio_tx_byte(rm->rc.hal.ctx, b);
}

static void a_tx_hold(void *ctx, bool hold)
{
    struct radio_modes *rm = from_ctx(ctx);

    if (hold)
        rm->rc.hal.radio_tx_begin(rm->rc.hal.ctx);
    else
        rm->rc.hal.radio_tx_end(rm->rc.hal.ctx);
}

static void a_com1_write(void *ctx, const uint8_t *d, size_t n)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->rc.hal.com_write(rm->rc.hal.ctx, RC_COM1, d, n);
}

static void a_com2_write(void *ctx, const uint8_t *d, size_t n)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->rc.hal.com_write(rm->rc.hal.ctx, RC_COM2, d, n);
}

static void a_udp_send(void *ctx, const uint8_t *d, size_t n, enum modes_a_frame frame, uint8_t type)
{
    (void)radioctrl_send(&from_ctx(ctx)->rc, d, n,
                         frame == MODES_A_FRAME_FEFE ? RC_HDR_CAT_DOUBLE : RC_HDR_RAW, type);
}

static void a_antenna_tx(void *ctx, const uint8_t *d, size_t n, enum modes_a_frame frame)
{
    (void)radioctrl_switch_send(&from_ctx(ctx)->rc, d, n,
                                frame == MODES_A_FRAME_FEFE ? RC_HDR_CAT_DOUBLE : RC_HDR_RAW);
}

static int a_dispatch(void *ctx, uint8_t *msg, uint16_t *len)
{
    return (int)radioctrl_dispatch_msg(&from_ctx(ctx)->rc, msg, len);
}

static int h_sip_command(void *ctx, enum sip_command cmd, const char *arg)
{
    return sip_run(from_ctx(ctx), cmd, arg);
}

static int h_call_state(void *ctx)
{
    struct radio_modes *rm = from_ctx(ctx);

    return rm->rc.hal.call_state(rm->rc.hal.ctx);
}

static void h_set_call_state(void *ctx, int state)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->hal.set_call_state(rm->hal.ctx, state);
}

static bool h_link_ready(void *ctx) { return link_ready(from_ctx(ctx)); }

static void h_audio_set_coding(void *ctx, int quality)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->hal.audio_set_coding(rm->hal.ctx, quality);
}

static void b_audio_set_coding(void *ctx, uint8_t quality) { h_audio_set_coding(ctx, quality); }

static void h_mute(void *ctx, bool mute)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->rc.hal.speaker_mute(rm->rc.hal.ctx, mute);
}

static void h_led(void *ctx, unsigned index, uint16_t pattern)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->hal.led_set(rm->hal.ctx, index, pattern);
}


static void a_pin_set(void *ctx, enum modes_a_pin pin, bool level)
{
    pin_write(from_ctx(ctx), pin == MODES_A_PIN_OUT_P326 ? RC_PIN_RADIO_PTT : RC_PIN_POWER_P130, level);
}

static void a_log(void *ctx, uint8_t tag, const char *line) { log_line(from_ctx(ctx), tag, line); }

static void build_a(struct radio_modes *rm, struct modes_a *a)
{
    struct modes_a_config *c = &a->cfg;
    struct modes_a_inputs *in = &a->in;
    const struct radioctrl_config *cfg = &rm->rc.cfg;

    c->control_panel = cfg->control_panel;
    c->com0_baud = rm->set.com0_baud;
    c->com2_baud = rm->set.com2_baud;
    c->char_timeout_ms = rm->set.char_timeout_ms;
    c->audio_quality = rm->set.audio_quality;
    c->auto_connect = cfg->auto_connect;
    c->yaesu_power_onoff = rm->set.yaesu_power_onoff;
    c->leave_radio_on = rm->env.leave_radio_on;
    c->com1_mode = rm->set.com1_mode;
    c->com2_mode = cfg->com2_function;
    c->debug_level = cfg->debug_level;
    c->com0_dump = rm->env.com0_dump;
    c->sip_debug = rm->env.sip_debug;
    c->frame_ms = cfg->ptt_delay_ms;
    c->contact = cfg->sip_contact;
    c->program_mode = cfg->mode;
    in->peer_mode = rm->peer.peer_mode;
    in->sense_8v = pin_read(rm, RC_PIN_SENSE_P325);
    in->in0_ptt = radioctrl_in0_ptt(cfg->in0_mode, rm->hal.pin_read(rm->hal.ctx, RADIO_MODES_PIN_IN0));
    in->keyer_ptt = rm->hal.usb_ptt(rm->hal.ctx);
    in->inhibit_connect = rm->env.inhibit_connect;
    in->fsk = rm->hal.fsk_active(rm->hal.ctx);
    in->contact_resolving = rm->rc.resolve_ttl != 0;
    in->ic7100_usb = rm->env.ic7100_usb;
    in->negotiated_quality = rm->env.negotiated_quality;
}

static void enter_a(struct radio_modes *rm)
{
    import_a(rm, &rm->m.a);
    build_a(rm, &rm->m.a);
}

static void leave_a(struct radio_modes *rm)
{
    export_a(rm, &rm->m.a);
}

static void fill_a_hal(struct radio_modes *rm, struct modes_a_hal *hal)
{
    hal->ctx = rm;
    hal->com0_read = a_com0_read;
    hal->com0_write = a_com0_write;
    hal->com0_tx_hold = a_tx_hold;
    hal->com1_write = a_com1_write;
    hal->com2_write = a_com2_write;
    hal->udp_send = a_udp_send;
    hal->antenna_tx = a_antenna_tx;
    hal->dispatch = a_dispatch;
    hal->sip_command = h_sip_command;
    hal->call_state = h_call_state;
    hal->set_call_state = h_set_call_state;
    hal->link_ready = h_link_ready;
    hal->audio_set_coding = b_audio_set_coding;
    hal->mute_speaker = h_mute;
    hal->pin_set = a_pin_set;
    hal->led_set = h_led;
    hal->log = a_log;
}

static void a_pin_set_discard(void *ctx, enum modes_a_pin pin, bool level)
{
    (void)ctx;
    (void)pin;
    (void)level;
}

static void init_a(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);
    struct modes_a_hal hal;

    memset(&hal, 0, sizeof hal);
    struct modes_a_config cfg;

    fill_a_hal(rm, &hal);
    memset(&cfg, 0, sizeof cfg);
    rm->group = RADIO_MODES_GROUP_A;
    /* The mode selection (radioctrl_init, drive_power_line) already clears P1.30 once; the module's own
     * clear in modes_a_init would repeat that write, which is wanted only once. */
    hal.pin_set = a_pin_set_discard;
    modes_a_init(&rm->m.a, (enum modes_a_mode)rc->cfg.mode, &cfg, &hal);
    rm->m.a.hal.pin_set = a_pin_set;
    enter_a(rm);
}

static void poll_a(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);

    enter_a(rm);
    modes_a_serial_rx(&rm->m.a);
    leave_a(rm);
}

static void periodic_a(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);

    enter_a(rm);
    modes_a_periodic(&rm->m.a);
    leave_a(rm);
}

static void sip_a(struct radioctrl *rc, const char *body)
{
    struct radio_modes *rm = from_rc(rc);

    enter_a(rm);
    modes_a_sip_radio_data(&rm->m.a, body);
    leave_a(rm);
}

static void tick10_a(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);

    enter_a(rm);
    modes_a_tick_ptt(&rm->m.a);
    leave_a(rm);
}

static void comm_timeout_ic7100(struct radioctrl *rc)
{
    pin_write(from_rc(rc), RC_PIN_RADIO_PTT, false);
}

/* ---- group B ---- */

static int b_com_read(void *ctx) { return from_ctx(ctx)->hal.com0_read(from_ctx(ctx)->hal.ctx); }

static void b_com_write(void *ctx, uint8_t b)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->rc.hal.radio_tx_byte(rm->rc.hal.ctx, b);
}

static void b_com_tx(void *ctx, bool begin) { a_tx_hold(ctx, begin); }

static void b_udp_send(void *ctx, enum modes_b_udp_kind kind, const uint8_t *d, size_t n)
{
    struct radioctrl *rc = &from_ctx(ctx)->rc;

    switch (kind) {
    case MODES_B_UDP_RAW:
        (void)radioctrl_send(rc, d, n, RC_HDR_RAW, RC_MSG_CAT);
        break;
    case MODES_B_UDP_CIV:
        (void)radioctrl_send(rc, d, n, RC_HDR_CAT, RC_MSG_CAT);
        break;
    }
}

static enum modes_b_call b_call_state(void *ctx) { return (enum modes_b_call)h_call_state(ctx); }

static void b_sip_call(void *ctx) { sip_call_contact(from_ctx(ctx)); }

static void b_sip_hangup(void *ctx)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->rc.hal.sip_disconnect(rm->rc.hal.ctx);
}

static enum modes_b_call b_sip_answer(void *ctx)
{
    return (enum modes_b_call)sip_run(from_ctx(ctx), SIP_CMD_ANSWER, NULL);
}

static void b_sip_info(void *ctx, const char *text)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->rc.hal.sip_send_info(rm->rc.hal.ctx, text);
}

static void b_sip_force_error(void *ctx) { h_set_call_state(ctx, SIP_CALL_STATE_ERROR); }

static uint8_t b_peer_quality(void *ctx) { return from_ctx(ctx)->env.negotiated_quality; }

static bool b_pin_read(void *ctx, enum modes_b_pin pin)
{
    struct radio_modes *rm = from_ctx(ctx);

    switch (pin) {
    case MODES_B_PIN_P0_11:
        return rm->hal.pin_read(rm->hal.ctx, RADIO_MODES_PIN_P011);
    case MODES_B_PIN_P1_25:
        return rm->hal.pin_read(rm->hal.ctx, RADIO_MODES_PIN_P125);
    case MODES_B_PIN_P1_30:
        return pin_read(rm, RC_PIN_POWER_P130);
    case MODES_B_PIN_P3_25:
        return pin_read(rm, RC_PIN_SENSE_P325);
    case MODES_B_PIN_P3_26:
        return pin_read(rm, RC_PIN_RADIO_PTT);
    }
    return false;
}

static void b_pin_write(void *ctx, enum modes_b_pin pin, bool high)
{
    struct radio_modes *rm = from_ctx(ctx);

    switch (pin) {
    case MODES_B_PIN_P0_11:
        break;
    case MODES_B_PIN_P1_25:
        rm->hal.pin_write(rm->hal.ctx, RADIO_MODES_PIN_P125, high);
        break;
    case MODES_B_PIN_P1_30:
        pin_write(rm, RC_PIN_POWER_P130, high);
        break;
    case MODES_B_PIN_P3_25:
        break;
    case MODES_B_PIN_P3_26:
        pin_write(rm, RC_PIN_RADIO_PTT, high);
        break;
    }
}

static void b_txd(void *ctx, bool connected)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->hal.com0_txd_enable(rm->hal.ctx, connected);
}

static bool b_ptt_input(void *ctx)
{
    struct radio_modes *rm = from_ctx(ctx);

    return rm->hal.ptt_input(rm->hal.ctx);
}

static bool b_fsk_active(void *ctx)
{
    struct radio_modes *rm = from_ctx(ctx);

    return rm->hal.fsk_active(rm->hal.ctx);
}

static void b_pulse_play(void *ctx, const uint8_t *symbols, size_t count, uint8_t extra)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->hal.pulse_play(rm->hal.ctx, symbols, count, extra);
}

static void build_b(struct radio_modes *rm)
{
    struct modes_b_config *c = &rm->m.b.cfg;
    const struct radioctrl_config *cfg = &rm->rc.cfg;

    c->mode = (enum modes_b_mode)cfg->mode;
    c->panel = cfg->control_panel;
    c->ic2725 = rm->rc.ic2725_flag;
    c->audio_quality = rm->set.audio_quality;
    c->led0_pattern = rm->rc.resolve_ttl != 0 ? LED_RESOLVING : LED_ON;
    c->ptt_release_ticks = (uint16_t)(cfg->ptt_delay_ms / 10U + 1U);
    c->reconnect_on_idle = cfg->auto_connect;
    c->debug_level = cfg->debug_level;
}

static void b_log(void *ctx, uint8_t tag, const char *line) { log_line(ctx, tag, line); }

static void enter_b(struct radio_modes *rm)
{
    import_b(rm);
    build_b(rm);
}

static void b_pin_write_discard(void *ctx, enum modes_b_pin pin, bool high)
{
    (void)ctx;
    (void)pin;
    (void)high;
}

static void init_b(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);
    struct modes_b_hal hal;

    memset(&hal, 0, sizeof hal);
    struct modes_b_config cfg;

    hal.ctx = rm;
    hal.com_read = b_com_read;
    hal.com_write = b_com_write;
    hal.com_tx = b_com_tx;
    hal.udp_send = b_udp_send;
    hal.call_state = b_call_state;
    hal.sip_call = b_sip_call;
    hal.sip_hangup = b_sip_hangup;
    hal.sip_answer = b_sip_answer;
    hal.sip_info = b_sip_info;
    hal.sip_force_error = b_sip_force_error;
    hal.peer_audio_quality = b_peer_quality;
    hal.audio_set_coding = b_audio_set_coding;
    hal.speaker_mute = h_mute;
    hal.led = h_led;
    hal.pin_read = b_pin_read;
    hal.pin_write = b_pin_write;
    hal.uart_tx_connect = b_txd;
    hal.ptt_input = b_ptt_input;
    hal.fsk_active = b_fsk_active;
    hal.pulse_play = b_pulse_play;
    hal.log = b_log;
    memset(&cfg, 0, sizeof cfg);
    cfg.mode = (enum modes_b_mode)rc->cfg.mode;
    cfg.panel = rc->cfg.control_panel;
    cfg.ic2725 = rc->ic2725_flag;
    cfg.debug_level = rc->cfg.debug_level;
    rm->group = RADIO_MODES_GROUP_B;
    /* The Aurora init clears P1.30 itself; the mode selection (drive_power_line) has already done that once. */
    hal.pin_write = b_pin_write_discard;
    modes_b_init(&rm->m.b, &hal, &cfg);
    rm->m.b.hal.pin_write = b_pin_write;
    if (rc->cfg.mode == MODE_ICE2820)
        rm->hal.pulse_capture_init(rm->hal.ctx);
    enter_b(rm);
}

static void poll_b(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);

    enter_b(rm);
    modes_b_serial_poll(&rm->m.b);
    export_b(rm);
}

static void periodic_b(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);

    if (!link_ready(rm))      /* periodic work requires the network, STUN and the core to be up */
        return;
    enter_b(rm);
    modes_b_tick_100ms(&rm->m.b);
    export_b(rm);
}

static void sip_b(struct radioctrl *rc, const char *body)
{
    struct radio_modes *rm = from_rc(rc);

    enter_b(rm);
    modes_b_sip_data(&rm->m.b, body);
    export_b(rm);
}

static void tick10_b(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);

    enter_b(rm);
    modes_b_tick_10ms(&rm->m.b);
    export_b(rm);
}

static void comm_timeout_aurora(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);

    pin_write(rm, RC_PIN_RADIO_PTT, false);
    pin_write(rm, RC_PIN_POWER_P130, false);
    rm->hal.com0_txd_enable(rm->hal.ctx, true);
}

/* ---- group C ---- */

static int c_getc(void *ctx) { return from_ctx(ctx)->hal.com0_read(from_ctx(ctx)->hal.ctx); }

static void c_putc(void *ctx, uint8_t b) { a_com0_write(ctx, b); }

static void c_tx_enable(void *ctx, bool on) { a_tx_hold(ctx, on); }

static void c_udp_send(void *ctx, uint8_t type, bool framed, const uint8_t *d, size_t n)
{
    (void)radioctrl_send(&from_ctx(ctx)->rc, d, n, framed ? RC_HDR_CAT : RC_HDR_RAW, type);
}

static int c_dispatch(void *ctx, uint8_t *msg, size_t *len)
{
    uint16_t n = (uint16_t)*len;
    enum radioctrl_dispatch_result r = radioctrl_dispatch_msg(&from_ctx(ctx)->rc, msg, &n);

    *len = n;
    return r != RC_DISPATCH_NOT_CONTROL ? MC_UDP_CONSUMED : MC_UDP_NOT_CONSUMED;
}

static void c_antenna(void *ctx, const uint8_t *d, size_t n)
{
    (void)radioctrl_switch_send(&from_ctx(ctx)->rc, d, n, RC_HDR_RAW);
}

static void c_mirror(void *ctx, int port, const uint8_t *d, size_t n)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->rc.hal.com_write(rm->rc.hal.ctx, port == 1 ? RC_COM1 : RC_COM2, d, n);
}

static void c_sip_call(void *ctx) { sip_call_contact(from_ctx(ctx)); }

static void c_sip_hangup(void *ctx) { b_sip_hangup(ctx); }

static bool c_sip_answer(void *ctx)
{
    return sip_run(from_ctx(ctx), SIP_CMD_ANSWER, NULL) == SIP_CALL_STATE_IN_CALL;
}

static void c_sip_data(void *ctx, const char *body) { b_sip_info(ctx, body); }

static bool c_power_event(void *ctx) { return radio_modes_wake(from_ctx(ctx)); }

static void c_note_remote_disconnect(void *ctx)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->latch_remote_hangup = true;
    rm->rc.power_filtered = 1;
    rm->rc.connect_phase = 2;
}

static void c_set_led(void *ctx, int led, uint16_t pattern)
{
    h_led(ctx, led < 0 ? 0U : (unsigned)led, pattern);
}

static void c_audio_set_coding(void *ctx, int coding) { h_audio_set_coding(ctx, coding); }

static bool c_tone_playing(void *ctx)
{
    struct radio_modes *rm = from_ctx(ctx);

    return rm->hal.tone_playing(rm->hal.ctx);
}

static void c_tone_stop(void *ctx)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->hal.tone_stop(rm->hal.ctx);
}

static bool c_pin_read(void *ctx, enum mc_in_pin pin)
{
    struct radio_modes *rm = from_ctx(ctx);

    switch (pin) {
    case MC_IN_SENSE:
        return pin_read(rm, RC_PIN_SENSE_P325);
    case MC_IN_BUSY:
        return rm->hal.pin_read(rm->hal.ctx, RADIO_MODES_PIN_P125);
    case MC_IN_KEY_READBACK:
        return pin_read(rm, RC_PIN_RADIO_PTT);
    }
    return false;
}

static void c_pin_write(void *ctx, enum mc_out_pin pin, bool level)
{
    pin_write(from_ctx(ctx), pin == MC_OUT_KEY ? RC_PIN_RADIO_PTT : RC_PIN_POWER_P130, level);
}

static void c_mic_ptt_frame(void *ctx, bool on)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->hal.pulse_ptt_frame(rm->hal.ctx, on);
}

static void c_mic_capture_init(void *ctx)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->hal.pulse_capture_init(rm->hal.ctx);
}

static void c_radio_power_dir_init(void *ctx)
{
    (void)ctx;      /* done once by the mode selection (drive_power_line) */
}

static void c_power_sense_report(void *ctx, int call_state)
{
    radio_modes_eight_volt_report(from_ctx(ctx), call_state);
}

static void c_keyer_speed(void *ctx, uint8_t wpm)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->hal.keyer_speed_set(rm->hal.ctx, wpm);
}

static void c_log(void *ctx, uint8_t tag, const char *line) { log_line(from_ctx(ctx), tag, line); }

static void build_c(struct radio_modes *rm)
{
    struct mc_env *e = &rm->m.c.env;
    const struct radioctrl_config *cfg = &rm->rc.cfg;

    e->ctrl_panel = cfg->control_panel;
    e->call_inhibit = rm->env.call_inhibit;
    e->led_dim = rm->rc.resolve_ttl != 0;
    e->debug_level = cfg->debug_level;
    e->debug_sip = rm->env.sip_debug;
    e->slow_poll = rm->env.slow_poll;
    e->keep_radio_on = rm->env.keep_radio_on;
    e->leave_radio_on = rm->env.leave_radio_on;
    e->keyer_speed_sync = rm->env.keyer_speed_sync;
    e->keyer_ptt = rm->hal.usb_ptt(rm->hal.ctx);
    e->local_power_on = rm->rc.power_stable == 1;
    e->peer_fallback = peer_fallback_active(&rm->peer);
    e->com1_mode = rm->set.com1_mode;
    e->com2_mode = cfg->com2_function;
    e->audio_quality = rm->set.audio_quality;
    e->negotiated_coding = rm->env.negotiated_quality;
    e->jitter_delay_ms = cfg->ptt_delay_ms;
}

static void enter_c(struct radio_modes *rm)
{
    import_c(rm);
    build_c(rm);
}

static void init_fallback(struct radio_modes *rm)
{
    struct modes_a_hal hal;

    memset(&hal, 0, sizeof hal);
    struct modes_a_config cfg;

    fill_a_hal(rm, &hal);
    memset(&cfg, 0, sizeof cfg);
    modes_a_init_peer_fallback(&rm->fallback_a, &cfg, &hal);
}

/* The 8V report keeps one "last 8V state sent" byte per side (radio unit, panel) for every caller, so
 * the mode 10/14 handlers and the mode 4 functions they hand over to see the same value. */
static uint8_t *last_8v_byte(struct radio_modes *rm)
{
    return rm->rc.cfg.control_panel ? &rm->last_8v_panel : &rm->last_8v_radio;
}

/* Mode 4 handlers run on behalf of modes 10 and 14. The group C state is flushed to the shared bytes
 * first and reloaded afterwards, so that the nested entry does not overwrite either side's changes.
 * Besides the bytes the core owns (radioctrl) the two handler sets share the COM0 line buffer and its
 * length, the radio-switched-on flag, the want-call byte
 * and the panel traffic mark: the peer announcement can arrive in the middle of a line or of a call. */
static void fallback_enter(struct radio_modes *rm)
{
    struct mc_ctx *c = &rm->m.c;
    struct modes_a *a = &rm->fallback_a;

    export_c(rm);
    import_a(rm, a);
    build_a(rm, a);
    a->radio_up = c->radio_flag;
    a->stay_connected = c->want_call ? 1U : 0U;
    a->panel_tx_recent = c->panel_activity;
    a->rx_len = c->rx_len;
    memcpy(a->rx, c->rx, sizeof a->rx < sizeof c->rx ? sizeof a->rx : sizeof c->rx);
    a->last_8v_sent = *last_8v_byte(rm);
}

static void fallback_leave(struct radio_modes *rm)
{
    struct mc_ctx *c = &rm->m.c;
    struct modes_a *a = &rm->fallback_a;

    export_a(rm, a);
    c->radio_flag = a->radio_up;
    c->want_call = a->stay_connected != 0;
    c->panel_activity = a->panel_tx_recent;
    c->rx_len = a->rx_len;
    memcpy(c->rx, a->rx, sizeof a->rx < sizeof c->rx ? sizeof a->rx : sizeof c->rx);
    *last_8v_byte(rm) = a->last_8v_sent;
    import_c(rm);
}

static void run_fallback(struct radio_modes *rm, void (*entry)(struct radio_modes *rm))
{
    fallback_enter(rm);
    entry(rm);
    fallback_leave(rm);
}

static void fallback_serial_entry(struct radio_modes *rm) { modes_a_serial_rx(&rm->fallback_a); }

static void fallback_periodic_entry(struct radio_modes *rm) { modes_a_periodic(&rm->fallback_a); }

static void c_fallback_serial(void *user) { run_fallback(from_ctx(user), fallback_serial_entry); }

static void c_fallback_periodic(void *user) { run_fallback(from_ctx(user), fallback_periodic_entry); }

static void c_fallback_udp(void *user, const uint8_t *datagram, size_t len)
{
    struct radio_modes *rm = from_ctx(user);

    fallback_enter(rm);
    modes_a_udp_rx(&rm->fallback_a, datagram, len, rm->rc.tx_port);
    fallback_leave(rm);
}

static void init_c(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);
    struct mc_hal hal;

    memset(&hal, 0, sizeof hal);
    struct mc_env env;

    hal.user = rm;
    hal.serial_getc = c_getc;
    hal.serial_putc = c_putc;
    hal.serial_tx_enable = c_tx_enable;
    hal.udp_send = c_udp_send;
    hal.udp_dispatch = c_dispatch;
    hal.antenna_switch_send = c_antenna;
    hal.mirror_serial = c_mirror;
    hal.call_state = h_call_state;
    hal.set_call_state = h_set_call_state;
    hal.sip_call = c_sip_call;
    hal.sip_hangup = c_sip_hangup;
    hal.sip_answer = c_sip_answer;
    hal.sip_send_data = c_sip_data;
    hal.link_ready = h_link_ready;
    hal.power_event = c_power_event;
    hal.note_remote_disconnect = c_note_remote_disconnect;
    hal.set_led = c_set_led;
    hal.audio_set_coding = c_audio_set_coding;
    hal.tone_playing = c_tone_playing;
    hal.tone_stop = c_tone_stop;
    hal.pin_read = c_pin_read;
    hal.pin_write = c_pin_write;
    hal.speaker_mute = h_mute;
    hal.mic_ptt_frame = c_mic_ptt_frame;
    hal.mic_capture_init = c_mic_capture_init;
    hal.radio_power_dir_init = c_radio_power_dir_init;
    hal.power_sense_report = c_power_sense_report;
    hal.keyer_speed_set = c_keyer_speed;
    hal.fallback_serial = c_fallback_serial;
    hal.fallback_periodic = c_fallback_periodic;
    hal.fallback_udp = c_fallback_udp;
    hal.log = c_log;
    init_fallback(rm);
    memset(&env, 0, sizeof env);
    env.ctrl_panel = rc->cfg.control_panel;
    rm->group = RADIO_MODES_GROUP_C;
    (void)mc_init(&rm->m.c, (enum mc_mode)rc->cfg.mode, &hal, &env);
    enter_c(rm);
    mc_start(&rm->m.c);
    export_c(rm);
}

static void poll_c(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);

    enter_c(rm);
    mc_serial_poll(&rm->m.c);
    export_c(rm);
}

static void periodic_c(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);

    enter_c(rm);
    mc_periodic(&rm->m.c);
    export_c(rm);
}

static void sip_c(struct radioctrl *rc, const char *body)
{
    struct radio_modes *rm = from_rc(rc);

    enter_c(rm);
    mc_sip_data(&rm->m.c, body);
    export_c(rm);
}

static void tick10_c(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);

    enter_c(rm);
    mc_tick_10ms(&rm->m.c);
    export_c(rm);
}

static void comm_timeout_k3(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);
    const uint8_t *text = (const uint8_t *)CAT_PS_OFF;

    if (rm->env.leave_radio_on)
        return;
    radio_write(rm, text, sizeof CAT_PS_OFF - 1U);
    radio_write(rm, text, sizeof CAT_PS_OFF - 1U);
}

/* ---- group D ---- */

static int d_com_read(void *ctx) { return from_ctx(ctx)->hal.com0_read(from_ctx(ctx)->hal.ctx); }

static void d_com_write(void *ctx, const uint8_t *d, size_t n)
{
    struct radio_modes *rm = from_ctx(ctx);

    if (rm->hal.com0_message != NULL)
        rm->hal.com0_message(rm->hal.ctx, d, n);   /* traced */
    else
        radio_write(rm, d, n);
}

static void d_trace_rx(void *ctx, const uint8_t *d, size_t n)
{
    struct radio_modes *rm = from_ctx(ctx);

    if (rm->hal.com0_trace_rx != NULL)
        rm->hal.com0_trace_rx(rm->hal.ctx, d, n);
}

static void d_com_flush_rx(void *ctx)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->hal.com0_flush_rx(rm->hal.ctx);
}

static void d_udp_send(void *ctx, const uint8_t *d, size_t n, enum modes_d_hdr hdr)
{
    (void)radioctrl_send(&from_ctx(ctx)->rc, d, n, hdr == MODES_D_HDR_CAT ? RC_HDR_CAT : RC_HDR_RAW,
                         RC_MSG_CAT);
}

static void d_udp_com1(void *ctx, const uint8_t *d, size_t n) { (void)radioctrl_send(&from_ctx(ctx)->rc, d, n, RC_HDR_RAW, RC_MSG_COM1); }

static void d_switch_send(void *ctx, const uint8_t *d, size_t n, enum modes_d_hdr hdr)
{
    (void)radioctrl_switch_send(&from_ctx(ctx)->rc, d, n, hdr == MODES_D_HDR_CAT ? RC_HDR_CAT : RC_HDR_RAW);
}

static void d_pin_set(void *ctx, enum modes_d_pin pin, bool level)
{
    struct radio_modes *rm = from_ctx(ctx);

    switch (pin) {
    case MODES_D_PIN_POWER_KEY:
        pin_write(rm, RC_PIN_POWER_P130, level);
        break;
    case MODES_D_PIN_P326:
        pin_write(rm, RC_PIN_RADIO_PTT, level);
        break;
    case MODES_D_PIN_COM_TXD:
        rm->hal.com0_txd_enable(rm->hal.ctx, level);
        break;
    }
}

static void d_sip_call(void *ctx, bool mark_session)
{
    if (mark_session)
        h_set_call_state(ctx, SIP_CALL_STATE_ERROR);
    sip_call_contact(from_ctx(ctx));
}

static uint8_t d_sip_answer(void *ctx) { return (uint8_t)sip_run(from_ctx(ctx), SIP_CMD_ANSWER, NULL); }

static void d_set_codec(void *ctx, bool use_negotiated)
{
    struct radio_modes *rm = from_ctx(ctx);

    h_audio_set_coding(ctx, use_negotiated ? rm->env.negotiated_quality : rm->set.audio_quality);
}

static void d_set_cat_alive(void *ctx, uint8_t ticks) { from_ctx(ctx)->rc.cat_alive = ticks; }

static void d_remote_disconnect(void *ctx) { c_note_remote_disconnect(ctx); }

static void d_eight_volt_status(void *ctx, uint8_t state) { c_power_sense_report(ctx, state); }

static void ptt_pin_level(struct radio_modes *rm, uint8_t level, bool from_keyer);

static void d_eight_volt_start(void *ctx, bool fsk)
{
    struct radio_modes *rm = from_ctx(ctx);

    radioctrl_ptt_delay_cancel(&rm->rc);
    ptt_pin_level(rm, fsk ? 2U : 1U, false);
}

static void d_eight_volt_stop(void *ctx) { radioctrl_ptt_delay_arm(&from_ctx(ctx)->rc); }

static void d_led(void *ctx, unsigned channel, uint16_t pattern) { h_led(ctx, channel, pattern); }

static void d_log(void *ctx, uint8_t tag, const char *line) { log_line(from_ctx(ctx), tag, line); }

static void build_d(struct radio_modes *rm)
{
    struct modes_d_config *c = &rm->m.d.cfg;
    struct modes_d_inputs *in = &rm->m.d.in;
    const struct radioctrl_config *cfg = &rm->rc.cfg;

    c->control_panel = cfg->control_panel;
    c->com0_baud = rm->set.com0_baud;
    c->audio_quality = rm->set.audio_quality;
    c->auto_connect = cfg->auto_connect;
    c->leave_radio_on = rm->env.leave_radio_on;
    c->debug_level = cfg->debug_level;
    c->sip_debug = rm->env.sip_debug;
    c->slow_poll = rm->env.slow_poll;
    c->com1_mode = rm->set.com1_mode;
    c->com2_mode = cfg->com2_function;
    c->ts590_pass = rm->env.ts590_pass;
    in->call_state = (uint8_t)rm->rc.hal.call_state(rm->rc.hal.ctx);
    in->link_ready = link_ready(rm);
    in->p325 = pin_read(rm, RC_PIN_SENSE_P325);
    in->p326 = pin_read(rm, RC_PIN_RADIO_PTT);
    in->p125 = rm->hal.pin_read(rm->hal.ctx, RADIO_MODES_PIN_P125);
    in->p011 = rm->hal.pin_read(rm->hal.ctx, RADIO_MODES_PIN_P011);
    in->call_inhibit = rm->env.call_inhibit || rm->env.inhibit_connect;
    in->call_restart = rm->env.call_restart;
}

static void enter_d(struct radio_modes *rm)
{
    import_d(rm);
    build_d(rm);
}

/* Wake query for mode 17: the wake latch is the module's wake_flag, which radio_modes_wake consumes. */
static bool d_wake(void *ctx)
{
    struct radio_modes *rm = from_ctx(ctx);
    const bool wake = radio_modes_wake(rm);

    rm->m.d.wake_flag = rm->latch_wake;
    return wake;
}

static uint8_t d_rtp_mute(void *ctx, int request)
{
    struct radio_modes *rm = from_ctx(ctx);
    return rm->hal.rtp_mute(rm->hal.ctx, request);
}

static void init_d(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);
    struct modes_d_hal hal;

    memset(&hal, 0, sizeof hal);
    struct modes_d_config cfg;

    hal.ctx = rm;
    hal.com_read = d_com_read;
    hal.com_write = d_com_write;
    hal.com_flush_rx = d_com_flush_rx;
    hal.udp_send = d_udp_send;
    hal.switch_send = d_switch_send;
    hal.pin_set = d_pin_set;
    hal.led_set = d_led;
    hal.speaker_mute = h_mute;
    hal.sip_info = b_sip_info;
    hal.sip_hangup = b_sip_hangup;
    hal.sip_call = d_sip_call;
    hal.sip_answer = d_sip_answer;
    hal.set_codec = d_set_codec;
    hal.set_cat_alive = d_set_cat_alive;
    hal.wake = d_wake;
    hal.remote_disconnect = d_remote_disconnect;
    hal.eight_volt_status = d_eight_volt_status;
    hal.eight_volt_start = d_eight_volt_start;
    hal.eight_volt_stop = d_eight_volt_stop;
    hal.log = d_log;
    hal.trace_rx = d_trace_rx;
    hal.com1_write = a_com1_write;
    hal.udp_com1 = d_udp_com1;
    if (rm->hal.rtp_mute != NULL)
        hal.rtp_mute = d_rtp_mute;
    memset(&cfg, 0, sizeof cfg);
    rm->group = RADIO_MODES_GROUP_D;
    (void)modes_d_init(&rm->m.d, rc->cfg.mode, &cfg, &hal);
    enter_d(rm);
}

/* Feeds the connection-request flag consumed by the periodic handlers of modes 18, 19 and 20. Modes 15, 16 and 17 query the
 * wake function themselves, at the points where they need it (modes_d_hal.wake). */
static void sample_wake(struct radio_modes *rm)
{
    const uint8_t mode = rm->rc.cfg.mode;

    if (mode != 15 && mode != 16 && mode != MODE_FTM350)
        rm->m.d.in.wake = radio_modes_wake(rm);
}

static void poll_d(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);

    enter_d(rm);
    modes_d_serial_poll(&rm->m.d);
    export_d(rm);
}

static void periodic_d(struct radioctrl *rc)
{
    struct radio_modes *rm = from_rc(rc);

    enter_d(rm);
    sample_wake(rm);
    modes_d_periodic(&rm->m.d);
    export_d(rm);
}

static void sip_d(struct radioctrl *rc, const char *body)
{
    struct radio_modes *rm = from_rc(rc);

    enter_d(rm);
    modes_d_sip_data(&rm->m.d, body);
    export_d(rm);
}

/* ---- handler table ---- */

static const struct radioctrl_mode_handlers HANDLERS_A_PLAIN = {
    .poll = poll_a, .periodic = periodic_a, .sip_data = sip_a, .init = init_a, .tick_10ms = tick10_a};
static const struct radioctrl_mode_handlers HANDLERS_A_POWER = {
    .poll = poll_a, .periodic = periodic_a, .sip_data = sip_a, .init = init_a, .tick_10ms = tick10_a,
    .drive_power_line = true};
static const struct radioctrl_mode_handlers HANDLERS_A_IC7100 = {
    .poll = poll_a, .periodic = periodic_a, .sip_data = sip_a, .init = init_a, .tick_10ms = tick10_a,
    .on_comm_timeout = comm_timeout_ic7100};

static const struct radioctrl_mode_handlers HANDLERS_B_PLAIN = {
    .poll = poll_b, .periodic = periodic_b, .sip_data = sip_b, .init = init_b, .tick_10ms = tick10_b};
static const struct radioctrl_mode_handlers HANDLERS_B_AURORA = {
    .poll = poll_b, .periodic = periodic_b, .sip_data = sip_b, .init = init_b, .tick_10ms = tick10_b,
    .on_comm_timeout = comm_timeout_aurora, .drive_power_line = true};

static const struct radioctrl_mode_handlers HANDLERS_C_PLAIN = {
    .poll = poll_c, .periodic = periodic_c, .sip_data = sip_c, .init = init_c, .tick_10ms = tick10_c};
static const struct radioctrl_mode_handlers HANDLERS_C_POWER = {
    .poll = poll_c, .periodic = periodic_c, .sip_data = sip_c, .init = init_c, .tick_10ms = tick10_c,
    .drive_power_line = true};
static const struct radioctrl_mode_handlers HANDLERS_C_K3 = {
    .poll = poll_c, .periodic = periodic_c, .sip_data = sip_c, .init = init_c, .tick_10ms = tick10_c,
    .on_comm_timeout = comm_timeout_k3};

static const struct radioctrl_mode_handlers HANDLERS_D_PLAIN = {
    .poll = poll_d, .periodic = periodic_d, .sip_data = sip_d, .init = init_d};
static const struct radioctrl_mode_handlers HANDLERS_D_POWER = {
    .poll = poll_d, .periodic = periodic_d, .sip_data = sip_d, .init = init_d, .drive_power_line = true};

static const struct radioctrl_mode_handlers *const TABLE[RADIOCTRL_MODE_COUNT] = {
    &HANDLERS_A_PLAIN,  /* 0 transparent */
    &HANDLERS_A_POWER,  /* 1 Icom CI-V */
    &HANDLERS_A_IC7100, /* 2 IC-7100 / IC-706 head link */
    &HANDLERS_A_POWER,  /* 3 FT-8x7 / FT-1000 */
    &HANDLERS_A_POWER,  /* 4 serial CAT */
    &HANDLERS_B_PLAIN,  /* 5 TS-480 */
    &HANDLERS_B_AURORA, /* 6 Aurora */
    &HANDLERS_B_PLAIN,  /* 7 IC-2725 / R2500 */
    &HANDLERS_B_PLAIN,  /* 8 TS-2000 */
    &HANDLERS_B_PLAIN,  /* 9 IC-E2820 */
    &HANDLERS_C_PLAIN,  /* 10 Yaesu twin */
    &HANDLERS_C_PLAIN,  /* 11 transparent 2/4-wire */
    &HANDLERS_C_PLAIN,  /* 12 DX-SR8 */
    &HANDLERS_C_POWER,  /* 13 ID-E880 */
    &HANDLERS_C_K3,     /* 14 K3 twin */
    &HANDLERS_D_POWER,  /* 15 FT-857 */
    &HANDLERS_D_POWER,  /* 16 FT-100 */
    &HANDLERS_D_PLAIN,  /* 17 FTM-350 */
    &HANDLERS_D_PLAIN,  /* 18 TS-590 twin */
    &HANDLERS_D_POWER,  /* 19 IC-8100 */
    &HANDLERS_D_PLAIN,  /* 20 Kenwood CAT controller (OpenRRC): mode 18 without the twin emulation */
};

bool radio_modes_can_leave_on(uint8_t program_mode)
{
    static const uint32_t MODES = 1u << 1 | 1u << 2 | 1u << 3 | 1u << 4 | 1u << 10 | 1u << 12 | 1u << 14 | 1u << 15 | 1u << 16 |
                                  1u << 18 | 1u << 19 | 1u << 20;

    return program_mode < RADIOCTRL_MODE_COUNT && (MODES >> program_mode & 1u) != 0;
}

const struct radioctrl_mode_handlers *const *radio_modes_table(void)
{
    return TABLE;
}

/* ---- public API ---- */

void radio_modes_init(struct radio_modes *rm, const struct radioctrl_config *cfg,
                      const struct radioctrl_hal *rc_hal, const struct radio_modes_hal *hal,
                      const struct radio_modes_settings *set)
{
    memset(&rm->m, 0, sizeof rm->m);
    rm->hal = *hal;
    rm->set = *set;
    memset(&rm->env, 0, sizeof rm->env);
    rm->group = RADIO_MODES_GROUP_NONE;
    memset(&rm->peer, 0, sizeof rm->peer);
    rm->peer.peer_mode = PEER_MODE_UNKNOWN;
    memset(&rm->fallback_a, 0, sizeof rm->fallback_a);
    rm->last_8v_radio = 2;
    rm->last_8v_panel = 2;
    rm->latch_remote_hangup = false;
    rm->latch_wake = false;
    radioctrl_init(&rm->rc, cfg, rc_hal);
}

void radio_modes_select(struct radio_modes *rm)
{
    rm->group = RADIO_MODES_GROUP_NONE;
    radioctrl_select_mode(&rm->rc, TABLE, rm->rc.cfg.mode);
}

static void rt_cancel(void *ctx)
{
    struct radio_modes *rm = from_ctx(ctx);

    switch (rm->group) {
    case RADIO_MODES_GROUP_A:
        rm->m.a.ptt_off_pending = false;
        rm->m.a.ptt_off_ticks = 0;
        break;
    case RADIO_MODES_GROUP_B:
        rm->m.b.release_pending = false;
        rm->m.b.release_left = 0;
        break;
    case RADIO_MODES_GROUP_C:
        rm->m.c.ptt_off_armed = false;
        rm->m.c.ptt_off_ticks = 0;
        break;
    case RADIO_MODES_GROUP_D:
    case RADIO_MODES_GROUP_NONE:
        break;
    }
    radioctrl_ptt_delay_cancel(&rm->rc);
}

static void rt_clear_tx(void *ctx) { from_ctx(ctx)->rc.tx_flag = false; }

static void rt_bracketed(void *ctx, const uint8_t *d, size_t n) { radio_write(from_ctx(ctx), d, n); }

static void rt_byte(void *ctx, uint8_t b)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->rc.hal.radio_tx_byte(rm->rc.hal.ctx, b);
}

static void rt_pin(void *ctx, enum rtp_ptt_off_pin pin, bool level)
{
    pin_write(from_ctx(ctx), pin == RTP_PTT_OFF_PIN_P326 ? RC_PIN_RADIO_PTT : RC_PIN_POWER_P130, level);
}

static void rt_pulse_off(void *ctx)
{
    struct radio_modes *rm = from_ctx(ctx);

    rm->hal.pulse_ptt_frame(rm->hal.ctx, false);
}

static void rt_log(void *ctx, uint8_t tag, const char *line) { log_line(from_ctx(ctx), tag, line); }

/* The PTT byte, the transmit shadow and the two "keyed by" marks, with the groups' copies: this can run while a group is
 * entered (it hangs the call up from its periodic), and its export must not bring an old value back. */
static void clear_ptt_state(struct radio_modes *rm)
{
    struct radioctrl *rc = &rm->rc;

    rc->mute_flag = 0;
    rc->tx_flag = false;
    rc->ptt_by_keyer = false;
    rc->ptt_by_rtp = false;
    rm->fallback_a.ptt = 0;
    rm->fallback_a.tx_memo = 0;
    rm->fallback_a.ptt_keyer = 0;
    rm->fallback_a.ptt_rtp = 0;
    switch (rm->group) {
    case RADIO_MODES_GROUP_A:
        rm->m.a.ptt = 0;
        rm->m.a.tx_memo = 0;
        rm->m.a.ptt_keyer = 0;
        rm->m.a.ptt_rtp = 0;
        break;
    case RADIO_MODES_GROUP_B:
        rm->m.b.ptt_out = 0;
        rm->m.b.tx_memo = 0;
        rm->m.b.keyer_ptt = false;
        rm->m.b.rtp_ptt = 0;
        break;
    case RADIO_MODES_GROUP_C:
        rm->m.c.ptt_state = 0;
        rm->m.c.ptt_out = 0;
        rm->m.c.ptt_src_keyer = 0;
        rm->m.c.ptt_src_rtp = 0;
        break;
    case RADIO_MODES_GROUP_D:
        rm->m.d.ptt_active = false;
        break;
    case RADIO_MODES_GROUP_NONE:
        break;
    }
}

static void release_ptt(struct radio_modes *rm, const char *reason)
{
    struct rtp_ptt_off_config cfg;
    struct rtp_ptt_off_hal hal;

    memset(&hal, 0, sizeof hal);

    cfg.control_panel = rm->rc.cfg.control_panel;
    cfg.program_mode = rm->rc.cfg.mode;
    cfg.com0_baud = (uint16_t)rm->set.com0_baud;
    cfg.head_flags = rm->group == RADIO_MODES_GROUP_A ? rm->m.a.ic_flags : 0;
    cfg.ic2725_variant = rm->rc.ic2725_flag;
    cfg.reason = reason;
    hal.ctx = rm;
    hal.cancel_delayed_release = rt_cancel;
    hal.clear_tx_memo = rt_clear_tx;
    hal.com0_bracketed = rt_bracketed;
    hal.com0_byte = rt_byte;
    hal.pin_write = rt_pin;
    hal.pulse_ptt_off = rt_pulse_off;
    hal.log = rt_log;
    rtp_ptt_off(&cfg, &hal);
}

void radio_modes_rtp_timeout(struct radio_modes *rm)
{
    if (rm->rc.cfg.control_panel)
        return;
    release_ptt(rm, NULL);
    /* The stored PTT state is cleared too, so that the PTT flag of the next audio frame counts as a change. Deviation from
     * v2.95, where the radio stays in receive until the operator lets go and presses again. */
    clear_ptt_state(rm);
}

/* The end of a call releases the radio's PTT in every mode. Deviation from v2.95, where modes 7, 9 and 13 do not. */
void radio_modes_call_ended(struct radio_modes *rm)
{
    const struct radioctrl *rc = &rm->rc;

    if (rc->mute_flag != 0 || rc->tx_flag || rc->ptt_by_keyer || rc->ptt_by_rtp)
        release_ptt(rm, "ptt off: call ended");
    clear_ptt_state(rm);
}

void radio_modes_peer_announce(struct radio_modes *rm, bool is_nano, uint8_t peer_mode)
{
    struct peer_announce_input in;
    char line[64];

    in.control_panel = rm->rc.cfg.control_panel;
    in.program_mode = rm->rc.cfg.mode;
    in.com0_baud = rm->set.com0_baud;
    in.is_nano = is_nano;
    in.peer_mode = peer_mode;
    rm->peer = peer_announce(&in);
    rm->env.ic7100_usb = rm->peer.peer_flag;
    if (rm->peer.store_com2_mode) {
        if (rm->peer.apply_com2_mode)
            rm->rc.cfg.com2_function = rm->peer.com2_mode;
        if (rm->hal.com2_mode_set != NULL)
            rm->hal.com2_mode_set(rm->hal.ctx, rm->peer.com2_mode, rm->peer.apply_com2_mode);
    }
    if (rm->peer.log_label != NULL) {
        (void)fmt_snprintf(line, sizeof line, "R-> mode 10/14, peer user agent %s [%u]", rm->peer.log_label,
                       (unsigned)peer_mode);
        log_line(rm, LOG_TAG(LOG_RADIO, LOG_DEBUG), line);
    }
}

void radio_modes_cat_reply_seen(struct radio_modes *rm)
{
    if (rm->group == RADIO_MODES_GROUP_A)
        rm->m.a.cat_reply_seen = true;
    else
        rm->fallback_a.cat_reply_seen = true;
}

void radio_modes_udp_rx(struct radio_modes *rm, const uint8_t *data, size_t len, const uint8_t src_ip[4], uint16_t src_port)
{
    const uint8_t *cat = NULL;
    size_t cat_len = 0;

    /* Deviation from v2.95, which takes radio commands and the send port from any sender. */
    if (!radioctrl_from_peer(&rm->rc, src_ip))
        return;
    switch (rm->group) {
    case RADIO_MODES_GROUP_A:
        enter_a(rm);
        modes_a_udp_rx(&rm->m.a, data, len, src_port);
        leave_a(rm);
        break;
    case RADIO_MODES_GROUP_C:
        enter_c(rm);
        rm->rc.tx_port = src_port;
        mc_udp_rx(&rm->m.c, data, len);
        export_c(rm);
        break;
    case RADIO_MODES_GROUP_B:
        if (radioctrl_receive(&rm->rc, data, len, src_port, &cat, &cat_len) == RC_DISPATCH_NOT_CONTROL &&
            cat_len > 0) {
            enter_b(rm);
            modes_b_udp_rx(&rm->m.b, cat, cat_len);
            export_b(rm);
        }
        break;
    case RADIO_MODES_GROUP_D:
        if (radioctrl_receive(&rm->rc, data, len, src_port, &cat, &cat_len) == RC_DISPATCH_NOT_CONTROL &&
            cat_len > 0) {
            enter_d(rm);
            modes_d_udp_rx(&rm->m.d, cat, cat_len);
            export_d(rm);
        }
        break;
    case RADIO_MODES_GROUP_NONE:
        break;
    }
}

void radio_modes_mute_sequence(struct radio_modes *rm, const uint8_t *data, size_t len)
{
    rm->hal.pulse_play(rm->hal.ctx, data, len, 0);
}

void radio_modes_tick_1ms(struct radio_modes *rm)
{
    switch (rm->group) {
    case RADIO_MODES_GROUP_A:
        modes_a_tick_1ms(&rm->m.a);
        break;
    case RADIO_MODES_GROUP_B:
        modes_b_tick_1ms(&rm->m.b);
        break;
    case RADIO_MODES_GROUP_C:
        mc_tick_ms(&rm->m.c);
        break;
    case RADIO_MODES_GROUP_D:
        modes_d_tick_1ms(&rm->m.d);
        break;
    case RADIO_MODES_GROUP_NONE:
        break;
    }
}

/* Write the PTT byte (mute_flag) from glue code that can run while a group is entered (the 8V report is called back from a
 * group's periodic): the group's copy of the byte is written as well, so its export does not undo the write. */
static void set_ptt_byte(struct radio_modes *rm, uint8_t value)
{
    rm->rc.mute_flag = value;
    switch (rm->group) {
    case RADIO_MODES_GROUP_A: rm->m.a.ptt = value; break;
    case RADIO_MODES_GROUP_B: rm->m.b.ptt_out = value; break;
    case RADIO_MODES_GROUP_C: rm->m.c.ptt_state = value; break;
    case RADIO_MODES_GROUP_D: rm->m.d.ptt_active = value != 0; break;
    case RADIO_MODES_GROUP_NONE: break;
    }
}

void radio_modes_eight_volt_report(struct radio_modes *rm, int call_state)
{
    const uint8_t mode = rm->rc.cfg.mode;
    char line[64];

    if (!rm->rc.cfg.control_panel) {
        if (call_state != 2) {
            rm->last_8v_radio = 2;
            return;
        }
        if (mode == 14 || mode == 17)
            return;
        uint8_t now = pin_read(rm, RC_PIN_SENSE_P325) ? 1u : 0u;
        if (now != 0 && mode == 6)
            rm->hal.com0_txd_enable(rm->hal.ctx, true);
        if (rm->last_8v_radio != now) {
            log_line(rm, LOG_TAG(LOG_RADIO, LOG_DEBUG), now != 0 ? "R-> sending 8V on" : "R-> sending 8V off");
            (void)rm->hal.sip_command(rm->hal.ctx, 6, now != 0 ? "8VOn" : "8VOff");
            rm->last_8v_radio = now;
        }
        return;
    }

    if (mode != 14 && mode != 17 && (call_state == 0 || call_state == 6))
        pin_write(rm, RC_PIN_RADIO_PTT, false);
    if (call_state != 2) {
        rm->last_8v_panel = 2;
        return;
    }
    if (mode == 6 || mode == 13)
        return;

    uint8_t now = (pin_read(rm, RC_PIN_SENSE_P325) && mode != 2) ? 1u : 0u;
    if (!rm->hal.pin_read(rm->hal.ctx, RADIO_MODES_PIN_IN0) && rm->rc.cfg.in0_mode == 2)
        now = 1;
    if (rm->hal.usb_ptt(rm->hal.ctx))
        now = 1;
    if (rm->last_8v_panel == now)
        return;
    rm->last_8v_panel = now;
    if (mode == 12)
        return;

    const bool fsk = rm->hal.fsk_active(rm->hal.ctx);
    const char *body = fsk ? (now != 0 ? "8VOnFSK" : "8VOffFSK") : (now != 0 ? "8VOn" : "8VOff");
    (void)rm->hal.sip_command(rm->hal.ctx, 6, body);
    set_ptt_byte(rm, now);   /* the PTT byte, not the transmit shadow */
    if (fsk) {
        (void)fmt_snprintf(line, sizeof line, "CP-> sending 8V %d, speaker mute skipped", (int)now);
        log_line(rm, LOG_TAG(LOG_RADIO, LOG_DEBUG), line);
        return;
    }
    rm->rc.hal.speaker_mute(rm->rc.hal.ctx, now != 0);
    (void)fmt_snprintf(line, sizeof line, "CP-> sending 8V %d, speaker mute %d", (int)now, (int)now);
    log_line(rm, LOG_TAG(LOG_RADIO, LOG_DEBUG), line);
}

void radio_modes_note_sip_error(struct radio_modes *rm)
{
    if (rm->group != RADIO_MODES_GROUP_B)
        return;
    enter_b(rm);
    modes_b_note_sip_error(&rm->m.b);
    export_b(rm);
}

bool radio_modes_wake(struct radio_modes *rm)
{
    struct radioctrl *rc = &rm->rc;
    const bool power = rc->power_on_request;
    bool request = rc->disconnect_request;

    rc->disconnect_request = false;
    rc->power_on_request = false;
    if (rm->latch_remote_hangup) {
        rm->latch_remote_hangup = false;
        if (in_call(rm))
            return true;
    }
    switch (rc->cfg.mode) {
    case 0:
    case MODE_TRANSPARENT_EM:
        break;
    case 1:
    case 3:
    case 4:
    case 10:
    case MODE_K3_TWIN:
        request = power || request;
        break;
    case MODE_IC7100:
    case MODE_IC2725:
    case 12:
        if (pin_read(rm, RC_PIN_SENSE_P325))
            return true;
        request = power;
        break;
    case MODE_AURORA:
        if (!rm->hal.pin_read(rm->hal.ctx, RADIO_MODES_PIN_P011))
            return true;
        request = power;
        break;
    case 13:
    case 15:
    case MODE_YAESU_FT100:
        request = power;
        break;
    case MODE_FTM350:
        if (rm->latch_wake) {
            rm->latch_wake = false;
            request = true;
        }
        break;
    default:
        request = false;
        break;
    }
    return request;
}

/* "R-> PTT %u (%s)": the PTT drive logs the level for every radio-side mode other than 0 and 11 before it drives the
 * radio. */
static void log_ptt_level(struct radio_modes *rm, uint8_t level, bool from_keyer)
{
    char line[40];

    (void)fmt_snprintf(line, sizeof line, "R-> PTT %u (%s)", (unsigned)level, from_keyer ? "keyer" : "rtp");
    log_line(rm, LOG_TAG(LOG_RADIO, LOG_DEBUG), line);
}

/* PTT drive for the modes without a PTT routine of their own (group D): only P3.26 is driven.
 * The PTT byte holds the level (1, or 2 after an FSK start or a remote alternative PTT) and the call is dropped
 * when it already equals it. */
static void ptt_pin_level(struct radio_modes *rm, uint8_t level, bool from_keyer)
{
    struct radioctrl *rc = &rm->rc;
    const bool on = level != 0;

    if (rc->cfg.control_panel)
        return;
    if (rc->mute_flag == level) {
        if (!on) {
            rc->ptt_by_keyer = false;
            rc->ptt_by_rtp = false;
        }
        return;
    }
    if (from_keyer) {
        if (rc->ptt_by_rtp)
            return;
        rc->ptt_by_keyer = on;
    } else {
        if (rc->ptt_by_keyer)
            return;
        rc->ptt_by_rtp = on;
    }
    rc->mute_flag = level;
    rc->tx_flag = on;
    rm->m.d.ptt_active = on;
    log_ptt_level(rm, level, from_keyer);
    pin_write(rm, RC_PIN_RADIO_PTT, on);
}

void radio_modes_ptt(struct radio_modes *rm, uint8_t level, bool from_keyer)
{
    if (!from_keyer)
        radioctrl_ptt_delay_cancel(&rm->rc);
    switch (rm->group) {
    case RADIO_MODES_GROUP_A:
        enter_a(rm);
        modes_a_ptt(&rm->m.a, level, from_keyer ? MODES_A_PTT_KEYER : MODES_A_PTT_RTP);
        leave_a(rm);
        break;
    case RADIO_MODES_GROUP_C:
        enter_c(rm);
        mc_ptt(&rm->m.c, level, from_keyer);
        export_c(rm);
        break;
    case RADIO_MODES_GROUP_B:
        enter_b(rm);
        modes_b_ptt(&rm->m.b, level, from_keyer);
        export_b(rm);
        break;
    case RADIO_MODES_GROUP_D:
        ptt_pin_level(rm, level, from_keyer);
        break;
    case RADIO_MODES_GROUP_NONE:
        rm->rc.mute_flag = level;
        break;
    }
}

bool radio_modes_radio_on(const struct radio_modes *rm)
{
    return rm->rc.panel_activity != 0;
}
