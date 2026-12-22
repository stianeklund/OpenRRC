/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Program modes 10..14. */
#include "modes_c.h"
#include "util/fmt.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum {
    UDP_MAX_DATAGRAM = 0xfc,      /* larger datagrams are dropped */
    CAT_LINE_RESET = 0xf8,        /* ';' framed modes: reset the line above this length */
    PIPE_FLUSH_LEN = 0xfa,        /* modes 12/13 buffers */
    PIPE_FLUSH_GAP_MS = 6,        /* mode 12: silence that ends a packet */
    YAESU_POLL_MS = 100,
    K3_POLL_MS = 500,
    SLOW_POLL_MS = 10000,
    YAESU_RX_TIMEOUT_MS = 5000,
    K3_RX_TIMEOUT_MS = 3000,
    SLOW_RX_TIMEOUT_MS = 12000,
    TS_ECHO_HOLD_MS = 50,
    PS_FORWARD_HOLD_MS = 10000,
    RG_HOLD_MS = 500,
    ACTIVITY_TICKS = 180,
    HOLDOFF_PANEL_TICKS = 30,     /* panel: after a call attempt, modes 11..13 */
    HOLDOFF_CAT_TICKS = 55,       /* panel: after a call attempt, modes 10 and 14 */
    HOLDOFF_HANGUP_TICKS = 5,
    INIT_HOLDOFF_UNIT_TICKS = 5,  /* mode 10 radio unit after sending PS1 */
    INIT_HOLDOFF_YAESU_TICKS = 25,
    INIT_HOLDOFF_K3_TICKS = 20,
    KS_POLL_TICKS = 100,
    COMM_TEST_PERIOD = 1000,
    ID_K3 = 17,
};

static const char CAT_PS_OFF[] = "PS0;";
static const char CAT_PS_ON[] = "PS1;";
static const char CAT_PS_POLL[] = "PS;";
static const char CAT_KS_POLL[] = "KS;";
static const char CAT_TS_OFF[] = "TS0;";
static const char CAT_TS_ON[] = "TS1;";
static const char SWDS_PTT_ON[] = "SWDS000100000100\r\n";
static const char SWDS_PTT_OFF[] = "SWDS000000000100\r\n";
static const uint8_t ICOM_COMM_TEST[] = {0x01, 0x40};
static const uint8_t ICOM_KEEPALIVE[] = {0xfe, 0x01, 0x40, 0xfd};

struct mc_init_cmd {
    const char *text;
    uint8_t mask; /* Yaesu: model bits that get the command; K3: 1 = K3 */
};

/* Yaesu S-meter calibration anchors {raw_meter, dB_rel_S9} from Hamlib (LGPL-2.1-or-later,
 * rigs/yaesu/ft450.h, ft950.h, ft2000.h, ft5000.h, ft9000.h; see THIRD_PARTY.md).
 * OpenRRC deviation from v2.95: maps the remote meter reading (RM/SM, 0-255) to dB via piecewise-linear
 * interpolation of these anchors, then linearly across RG (255 = S0 / full RF gain down to 0 = S9+60). */
struct mc_smeter_point {
    uint8_t raw;
    int8_t db;
};

static const struct mc_smeter_point yaesu_str_cal_ft450[] = {
    {10, -60},  /* S0  */
    {125, 0},   /* S9  */
    {240, 60},  /* +60 */
};

static const struct mc_smeter_point yaesu_str_cal_newcat[] = {
    {0, -54},   /* S0  */
    {12, -48},  /* S1  */
    {27, -42},  /* S2  */
    {40, -36},  /* S3  */
    {55, -30},  /* S4  */
    {65, -24},  /* S5  */
    {80, -18},  /* S6  */
    {95, -12},  /* S7  */
    {112, -6},  /* S8  */
    {130, 0},   /* S9  */
    {150, 10},  /* +10 */
    {172, 20},  /* +20 */
    {190, 30},  /* +30 */
    {220, 40},  /* +40 */
    {240, 50},  /* +50 */
    {255, 60},  /* +60 */
};

static const struct mc_init_cmd yaesu_master_init[] = {
    {"AI0;AI0;AI0;", 0x1f},
    {"ID;", 0x1f},
    {"AC;", 0x1f},
    {"AG0;", 0x03},
    {"AG0;AG1;", 0x1c},
    {"AL0;AL1;", 0x10},
    {"AN0;", 0x06},
    {"AN0;AN1;", 0x18},
    {"BC0;", 0x06},
    {"BC0;BC1;", 0x18},
    {"BI;", 0x1f},
    {"BP00;BP01;", 0x07},
    {"BP00;BP01;BP10;BP11;", 0x18},
    {"CA0;CA1;", 0x18},
    {"CM;", 0x10},
    {"CN0;", 0x03},
    {"CN0;CN1;", 0x1c},
    {"CO00;CO01;", 0x07},
    {"CO00;CO01;CO10;CO11;", 0x18},
    {"CS;", 0x1f},
    {"CT0;", 0x03},
    {"CT0;CT1;", 0x1c},
    {"DA;", 0x1f},
    {"DS;", 0x1d},
    {"FA;", 0x1f},
    {"FB;", 0x1f},
    {"FR;", 0x1e},
    {"FS;", 0x1f},
    {"FT;", 0x1f},
    {"GT0;", 0x03},
    {"GT0;GT1;", 0x1c},
    {"IF;", 0x1f},
    {"IS0;", 0x07},
    {"IS0;IS1;", 0x18},
    {"KC00;KC01;", 0x10},
    {"KM1;KM2;KM3;", 0x01},
    {"KM1;KM2;KM3;KM4;KM5;", 0x1e},
    {"KP;", 0x1f},
    {"KR;", 0x1f},
    {"KS;", 0x1f},
    {"LK;", 0x1f},
    {"LM0;", 0x02},
    {"LM0;LM1;", 0x1d},
    {"MD0;", 0x03},
    {"MD0;MD1;", 0x1c},
    {"MG;", 0x1f},
    {"ML0;", 0x01},
    {"ML0;ML1;", 0x1e},
    {"MS;", 0x1f},
    {"MX;", 0x1e},
    {"NA0;", 0x03},
    {"NA0;NA1;", 0x1c},
    {"NB0;", 0x03},
    {"NB0;NB1;", 0x1c},
    {"NL0;", 0x02},
    {"NL0;NL1;", 0x1c},
    {"NR0;", 0x03},
    {"NR0;NR1;", 0x1c},
    {"OS0;", 0x03},
    {"OS0;OS1;", 0x1c},
    {"PA0;", 0x07},
    {"PA0;PA1;", 0x18},
    {"PB;", 0x01},
    {"PB0;", 0x02},
    {"PB0;PB1;", 0x1c},
    {"PC;", 0x1f},
    {"PL;", 0x1e},
    {"PR;", 0x1e},
    {"RA0;", 0x07},
    {"RA0;RA1;", 0x18},
    {"RF0;", 0x06},
    {"RF0;RF1;", 0x18},
    {"RL0;", 0x07},
    {"RL0;RL1;", 0x18},
    {"RO;", 0x1e},
    {"RT;", 0x1f},
    {"SC;", 0x1f},
    {"SD;", 0x1f},
    {"SF;", 0x1e},
    {"SH0;", 0x07},
    {"SH0;SH1;", 0x18},
    {"SQ0;", 0x03},
    {"SQ0;SQ1;", 0x1c},
    {"ST;", 0x01},
    {"VD;", 0x1f},
    {"VF0;", 0x06},
    {"VF0;VF1;", 0x18},
    {"VG;", 0x1f},
    {"VR;", 0x01},
    {"VS;", 0x1f},
    {"VV;", 0x01},
    {"VX;", 0x1f},
    {"XT;", 0x1e},
    {"AI1;AI1;AI1;", 0x1f},
    {NULL, 0},
};

static const struct mc_init_cmd yaesu_slave_init[] = {
    {"ID;", 0x1f},
    {"AN0;", 0x06},
    {"AN0;AN1;", 0x18},
    {"RG0255;", 0x03},
    {"RG0255;RG1255;", 0x1c},
    {"VF0;", 0x06},
    {"VF0;VF1;", 0x18},
    {NULL, 0},
};

static const struct mc_init_cmd k3_master_init[] = {
    {"RRT;", 0x01},
    {"RRT;", 0x01},
    {"ID;", 0x01},
    {NULL, 0},
};

static const struct mc_init_cmd k3_slave_init[] = {
    {"RRR;", 0x01},
    {"RRR;", 0x01},
    {"ID;", 0x01},
    {NULL, 0},
};

/* ------------------------------------------------------------------------------------ */
/* helpers                                                                              */
/* ------------------------------------------------------------------------------------ */

#if defined(__GNUC__) || defined(__clang__)
#define MC_PRINTF(f, a) __attribute__((format(printf, f, a)))
#else
#define MC_PRINTF(f, a)
#endif

static void logf_(const struct mc_ctx *ctx, const char *fmt, ...) MC_PRINTF(2, 3);

static void logf_(const struct mc_ctx *ctx, const char *fmt, ...)
{
    char text[96];
    va_list ap;

    if (ctx->hal.log == NULL) {
        return;
    }
    va_start(ap, fmt);
    (void)fmt_vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    ctx->hal.log(ctx->hal.user, LOG_TAG(LOG_RADIO, LOG_DEBUG), text);
}

static int call_state(const struct mc_ctx *ctx)
{
    return ctx->hal.call_state(ctx->hal.user);
}

static bool in_call(const struct mc_ctx *ctx)
{
    return call_state(ctx) == MC_CALL_IN_CALL;
}

/* Printable CAT byte: letters, digits, punctuation and blank. */
static bool is_cat_byte(int c)
{
    return c >= 0x20 && c <= 0x7e;
}

static bool starts2(const uint8_t *s, const char *p)
{
    return s[0] == (uint8_t)p[0] && s[1] == (uint8_t)p[1];
}

/* atoi() for the numeric fields of CAT strings: optional blanks and sign, then digits. */
static int parse_int(const uint8_t *s)
{
    int sign = 1;
    int v = 0;

    while (*s == ' ') {
        ++s;
    }
    if (*s == '+' || *s == '-') {
        sign = *s == '-' ? -1 : 1;
        ++s;
    }
    while (*s >= '0' && *s <= '9' && v < 100000000) {
        v = v * 10 + (*s - '0');
        ++s;
    }
    return sign * v;
}

/* Low 16 bits of atoi() (unsigned short arithmetic). */
static unsigned parse_u16(const uint8_t *s)
{
    return (unsigned)parse_int(s) & 0xffffu;
}

/* Serial writes. ser_write brackets the bytes with the direction control; the length is
 * 8 bit. ser_put writes without the bracket. */
static void ser_write(const struct mc_ctx *ctx, const uint8_t *data, size_t len)
{
    size_t i;

    len &= 0xffu;
    if (len == 0) {
        return;
    }
    ctx->hal.serial_tx_enable(ctx->hal.user, true);
    for (i = 0; i < len; ++i) {
        ctx->hal.serial_putc(ctx->hal.user, data[i]);
    }
    ctx->hal.serial_tx_enable(ctx->hal.user, false);
}

static void ser_write_str(const struct mc_ctx *ctx, const char *text)
{
    ser_write(ctx, (const uint8_t *)text, strlen(text));
}

static void ser_put(const struct mc_ctx *ctx, const uint8_t *data, size_t len)
{
    size_t i;

    for (i = 0; i < len; ++i) {
        ctx->hal.serial_putc(ctx->hal.user, data[i]);
    }
}

/* Like ser_write, but an empty payload still toggles the direction bracket (modes 11 and 12 panel). */
static void ser_write_bracket(const struct mc_ctx *ctx, const uint8_t *data, size_t len)
{
    ctx->hal.serial_tx_enable(ctx->hal.user, true);
    for (size_t i = 0; i < len; ++i) {
        ctx->hal.serial_putc(ctx->hal.user, data[i]);
    }
    ctx->hal.serial_tx_enable(ctx->hal.user, false);
}

static void udp_data(const struct mc_ctx *ctx, const uint8_t *data, size_t len)
{
    ctx->hal.udp_send(ctx->hal.user, MC_UDP_TYPE_DATA, false, data, len);
}

static void led_status(const struct mc_ctx *ctx)
{
    /* A "dim" flag selects the pattern: dim -> 0x00ff, else solid. */
    ctx->hal.set_led(ctx->hal.user, MC_LED_STATUS,
                     ctx->env.led_dim ? (uint16_t)MC_LED_DIM : (uint16_t)MC_LED_SOLID);
}

static void led_call(const struct mc_ctx *ctx, uint16_t pattern)
{
    ctx->hal.set_led(ctx->hal.user, MC_LED_CALL, pattern);
}

/* Inbound traffic clears a displayed error blink. */
static void led_clear_error(struct mc_ctx *ctx)
{
    if (ctx->led_error_shown) {
        ctx->led_error_shown = false;
        led_call(ctx, in_call(ctx) ? (uint16_t)MC_LED_SOLID : (uint16_t)MC_LED_OFF);
    }
}

static void led_idle(struct mc_ctx *ctx)
{
    ctx->led_error_shown = false;
    led_call(ctx, MC_LED_OFF);
}

static void led_connected(struct mc_ctx *ctx)
{
    ctx->led_error_shown = false;
    led_call(ctx, MC_LED_SOLID);
}

/* Show the error blink once. */
static void led_error(struct mc_ctx *ctx)
{
    if (!ctx->led_error_shown) {
        ctx->led_error_shown = true;
        led_call(ctx, MC_LED_ERROR);
    }
}

static void key_pin(const struct mc_ctx *ctx, bool level)
{
    ctx->hal.pin_write(ctx->hal.user, MC_OUT_KEY, level);
}

static void radio_power(const struct mc_ctx *ctx, bool level)
{
    ctx->hal.pin_write(ctx->hal.user, MC_OUT_RADIO_POWER, level);
}

static bool in_pin(const struct mc_ctx *ctx, enum mc_in_pin pin)
{
    return ctx->hal.pin_read(ctx->hal.user, pin);
}

static uint16_t add_sat(uint16_t v)
{
    return v == 0xffffu ? v : (uint16_t)(v + 1u);
}

static void sub_sat(uint16_t *v)
{
    if (*v != 0) {
        --*v;
    }
}

/* ------------------------------------------------------------------------------------ */
/* PTT                                                                                  */
/* ------------------------------------------------------------------------------------ */

static void ptt_delay_cancel(struct mc_ctx *ctx)
{
    ctx->ptt_off_ticks = 0;
    ctx->ptt_off_armed = false;
}

static void ptt_delay_arm(struct mc_ctx *ctx)
{
    if (!ctx->ptt_off_armed) {
        ctx->ptt_off_ticks = (uint16_t)(ctx->env.jitter_delay_ms / 10u + 1u);
    }
    ctx->ptt_off_armed = true;
}

void mc_ptt(struct mc_ctx *ctx, uint8_t value, bool from_keyer)
{
    if (!from_keyer) {
        ptt_delay_cancel(ctx);
    }
    if (ctx->mode == MC_MODE_TRANSPARENT) {
        ctx->ptt_out = value;
        if (!from_keyer) {
            key_pin(ctx, value == 0); /* active low */
        }
        return;
    }
    if (ctx->env.ctrl_panel) {
        return;
    }
    if (ctx->ptt_state == value) {
        if (value == 0) {
            ctx->ptt_src_keyer = 0;
            ctx->ptt_src_rtp = 0;
        }
        return;
    }
    if (from_keyer) {
        if (ctx->mode == MC_MODE_DX_SR8 || ctx->ptt_src_rtp != 0) {
            return;
        }
        ctx->ptt_src_keyer = value;
    } else {
        if (ctx->ptt_src_keyer != 0) {
            return;
        }
        ctx->ptt_src_rtp = value;
    }
    ctx->ptt_state = value;
    ctx->ptt_out = value;
    logf_(ctx, "R-> PTT %u (%s)", (unsigned)value, from_keyer ? "keyer" : "rtp");

    if (ctx->mode == MC_MODE_DX_SR8) {
        const char *frame = value != 0 ? SWDS_PTT_ON : SWDS_PTT_OFF;

        ser_put(ctx, (const uint8_t *)frame, MC_WINDOW);
        return;
    }
    if (ctx->mode == MC_MODE_ID_E880) {
        ctx->hal.mic_ptt_frame(ctx->hal.user, value != 0);
    }
    key_pin(ctx, value != 0);
}

/* ------------------------------------------------------------------------------------ */
/* SIP radio data, common part                                                          */
/* ------------------------------------------------------------------------------------ */

static void ps_off_twice(const struct mc_ctx *ctx)
{
    /* The string is sent twice, back to back. */
    ser_write_str(ctx, CAT_PS_OFF);
    ser_write_str(ctx, CAT_PS_OFF);
}

/* Radio unit, no call any more: switch the radio off, unless the OpenRRC option "leave radio on" is set. The power line then
 * keeps its level: low after a restart, high after a call. */
static void unit_ps_off(const struct mc_ctx *ctx)
{
    if (!ctx->env.leave_radio_on) {
        ps_off_twice(ctx);
    }
}

static void unit_power_line_off(const struct mc_ctx *ctx)
{
    if (!ctx->env.leave_radio_on) {
        radio_power(ctx, false);
    }
}

static void sip_data_common(struct mc_ctx *ctx, const char *body)
{
    if (ctx->env.ctrl_panel && strcmp(body, "RemoteDisconnect") == 0 && in_call(ctx)) {
        if (ctx->mode == MC_MODE_YAESU_TWIN || ctx->mode == MC_MODE_K3_TWIN) {
            ps_off_twice(ctx);
            ctx->radio_alive = false;
        }
        ctx->hal.note_remote_disconnect(ctx->hal.user);
        logf_(ctx, "CP-> radio unit asks to hang up");
    }
    if (ctx->mode == MC_MODE_TRANSPARENT) {
        return;
    }
    if (ctx->env.ctrl_panel) {
        if (ctx->mode == MC_MODE_K3_TWIN) {
            return;
        }
        if (strcmp(body, "8VOn") == 0) {
            key_pin(ctx, true);
            logf_(ctx, "CP-> radio unit reports 8V on");
        } else if (strcmp(body, "8VOff") == 0) {
            key_pin(ctx, false);
            logf_(ctx, "CP-> radio unit reports 8V off");
        }
        return;
    }
    if (ctx->mode == MC_MODE_DX_SR8) {
        return;
    }
    if (strncmp(body, "8VOn", 4) == 0) {
        logf_(ctx, "R-> panel reports 8V on (PTT %u)", (unsigned)ctx->ptt_state);
        mc_ptt(ctx, strcmp(body, "8VOnFSK") != 0 ? 1u : 2u, false);
    } else if (strcmp(body, "8VOff") == 0) {
        logf_(ctx, "R-> panel reports 8V off");
        ptt_delay_arm(ctx);
    }
}

static void sip_data_pre(struct mc_ctx *ctx, const char *body)
{
    if (ctx->env.debug_sip) {
        logf_(ctx, "SIP INFO in: '%s'", body);
    }
    led_clear_error(ctx);
}

void mc_sip_data(struct mc_ctx *ctx, const char *body)
{
    sip_data_pre(ctx, body);
    switch (ctx->mode) {
    case MC_MODE_TRANSPARENT:
        if (strcmp(body, "EOM1") == 0) {
            if (ctx->env.debug_level != 0) {
                logf_(ctx, "E+M 1 received");
            }
            mc_ptt(ctx, 1, false);
        } else if (strcmp(body, "EOM0") == 0) {
            if (ctx->env.debug_level != 0) {
                logf_(ctx, "E+M 0 received");
            }
            ptt_delay_arm(ctx);
        } else {
            sip_data_common(ctx, body);
        }
        break;
    case MC_MODE_DX_SR8:
        if (!ctx->env.ctrl_panel) {
            ctx->activity = ACTIVITY_TICKS;
            if (ctx->env.debug_level > 2) {
                logf_(ctx, "SIP INFO: %s", body);
            }
        }
        sip_data_common(ctx, body);
        break;
    case MC_MODE_ID_E880:
        if (ctx->env.ctrl_panel) {
            sip_data_common(ctx, body);
            break;
        }
        ctx->activity = ACTIVITY_TICKS;
        if (ctx->env.debug_level > 2) {
            logf_(ctx, "SIP INFO: %s", body);
        }
        if (strcmp(body, "ONOFF1") == 0) {
            radio_power(ctx, true);
            if (ctx->env.debug_level != 0) {
                logf_(ctx, "power on received");
            }
        } else if (strcmp(body, "ONOFF0") == 0) {
            radio_power(ctx, false);
            if (ctx->env.debug_level != 0) {
                logf_(ctx, "power off received");
            }
        } else {
            sip_data_common(ctx, body);
        }
        break;
    case MC_MODE_YAESU_TWIN:
    case MC_MODE_K3_TWIN:
        sip_data_common(ctx, body);
        break;
    }
}

/* ------------------------------------------------------------------------------------ */
/* init, timers                                                                         */
/* ------------------------------------------------------------------------------------ */

bool mc_init(struct mc_ctx *ctx, enum mc_mode mode, const struct mc_hal *hal,
             const struct mc_env *env)
{
    if (ctx == NULL || hal == NULL || env == NULL || mode < MC_MODE_YAESU_TWIN ||
        mode > MC_MODE_K3_TWIN) {
        return false;
    }
    memset(ctx, 0, sizeof *ctx);
    ctx->mode = mode;
    ctx->hal = *hal;
    ctx->env = *env;
    /* initial values */
    ctx->holdoff = HOLDOFF_PANEL_TICKS;
    ctx->local_model = MC_YAESU_FT2000;
    ctx->remote_model = MC_YAESU_FT2000;
    ctx->k3_local = true;
    ctx->k3_remote = true;
    ctx->rg_last[0] = ctx->rg_last[1] = 0xffffu;
    ctx->rg_cur[0] = ctx->rg_cur[1] = 0xffffu;
    ctx->rg_prev[0] = ctx->rg_prev[1] = 0xffffu;
    ctx->vf_level[0] = ctx->vf_level[1] = 0x80;
    ctx->last_power_sent = 2;
    ctx->keyer_poll = KS_POLL_TICKS;
    ctx->comm_test = COMM_TEST_PERIOD;
    return true;
}

void mc_start(struct mc_ctx *ctx)
{
    switch (ctx->mode) {
    case MC_MODE_TRANSPARENT:
        key_pin(ctx, true); /* idle = inactive (active low) */
        break;
    case MC_MODE_ID_E880:
        ctx->hal.mic_capture_init(ctx->hal.user);
        if (!ctx->env.ctrl_panel) {
            ctx->hal.radio_power_dir_init(ctx->hal.user);
        }
        break;
    case MC_MODE_YAESU_TWIN:
    case MC_MODE_DX_SR8:
    case MC_MODE_K3_TWIN:
        break;
    }
}

void mc_tick_ms(struct mc_ctx *ctx)
{
    ctx->ms_since_rx = add_sat(ctx->ms_since_rx);
    ctx->ms_since_poll = add_sat(ctx->ms_since_poll);
    sub_sat(&ctx->hold_ms);
    sub_sat(&ctx->ps_hold_ms);
    sub_sat(&ctx->rg_block_ms[0]);
    sub_sat(&ctx->rg_block_ms[1]);
    sub_sat(&ctx->rg_skip_ms[0]);
    sub_sat(&ctx->rg_skip_ms[1]);
}

void mc_tick_10ms(struct mc_ctx *ctx)
{
    if (ctx->ptt_off_ticks != 0 && --ctx->ptt_off_ticks == 0) {
        logf_(ctx, "PTT off after delay");
        mc_ptt(ctx, 0, false);
    }
    if (ctx->mode == MC_MODE_TRANSPARENT && in_call(ctx)) {
        bool lead = in_pin(ctx, MC_IN_SENSE);

        if (lead != ctx->e_lead_last) {
            ctx->e_lead_last = lead;
            ctx->ptt_state = lead ? 2u : 0u;   /* the PTT byte takes the sense bit (P3.25 & 2) */
            ctx->hal.sip_send_data(ctx->hal.user, lead ? "EOM1" : "EOM0");
            if (ctx->env.debug_level != 0) {
                logf_(ctx, "sending E+M %d by SIP", lead ? 1 : 0);
            }
        }
    }
}

/* ------------------------------------------------------------------------------------ */
/* Yaesu translator                                                                     */
/* ------------------------------------------------------------------------------------ */

/* Bounded append into a frame buffer; v2.95 has no bound, we clamp to the cap. */
struct frame_out {
    uint8_t *buf;
    size_t len;
};

static void out_str(struct frame_out *o, const char *text)
{
    size_t n = strlen(text);

    if (o->len + n > (size_t)(MC_LINE_CAP - 1)) {
        n = (size_t)(MC_LINE_CAP - 1) - o->len;
    }
    memcpy(o->buf + o->len, text, n);
    o->len += n;
    o->buf[o->len] = '\0';
}

static void out_fmt(struct frame_out *o, const char *fmt, ...) MC_PRINTF(2, 3);

static void out_fmt(struct frame_out *o, const char *fmt, ...)
{
    char text[24];
    va_list ap;

    va_start(ap, fmt);
    (void)fmt_vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    out_str(o, text);
}

static size_t out_finish(struct frame_out *o)
{
    return o->len & 0xffu;
}

static uint8_t yaesu_id_to_model(unsigned id)
{
    if (id >= 100 && id <= 199) {
        return MC_YAESU_FT9000;
    }
    if (id >= 300 && id <= 349) {
        return MC_YAESU_FT950;
    }
    if (id >= 350 && id <= 399) {
        return MC_YAESU_FT5000;
    }
    if (id >= 240 && id <= 250) {
        return MC_YAESU_FT450;
    }
    return MC_YAESU_FT2000;
}

static const char *yaesu_model_name(uint8_t model)
{
    switch (model) {
    case MC_YAESU_FT9000: return "FT9000";
    case MC_YAESU_FT950: return "FT950";
    case MC_YAESU_FT5000: return "FT5000";
    case MC_YAESU_FT450: return "FT450";
    default: return "FT2000";
    }
}

/* Convert a remote Yaesu meter reading (0..255) to a local RG value (255..0) by interpolating
 * the Hamlib S-meter calibration points in dB and inverting linearly onto 0..255. */
static uint8_t yaesu_meter_to_rg(uint8_t remote, uint8_t meter)
{
    const struct mc_smeter_point *cal;
    size_t count;

    if (remote == MC_YAESU_FT450) {
        cal = yaesu_str_cal_ft450;
        count = sizeof yaesu_str_cal_ft450 / sizeof yaesu_str_cal_ft450[0];
    } else {
        cal = yaesu_str_cal_newcat;
        count = sizeof yaesu_str_cal_newcat / sizeof yaesu_str_cal_newcat[0];
    }
    if (meter <= cal[0].raw) {
        return 255u;
    }
    if (meter >= cal[count - 1].raw) {
        return 0u;
    }
    const uint32_t db_max = (uint32_t)(cal[count - 1].db - cal[0].db);
    for (size_t i = 0; i + 1 < count; ++i) {
        if (meter <= cal[i + 1].raw) {
            const uint32_t dr = (uint32_t)(cal[i + 1].raw - cal[i].raw);
            const uint32_t dd = (uint32_t)(cal[i + 1].db - cal[i].db);
            const uint32_t dm = (uint32_t)(meter - cal[i].raw);
            const uint32_t db_rem = (uint32_t)(cal[count - 1].db - cal[i].db);
            const uint32_t num = 255u * (db_rem * dr - dm * dd);
            const uint32_t den = dr * db_max;
            return (uint8_t)((num + den / 2u) / den);
        }
    }
    return 0u;
}

static size_t send_rg(struct mc_ctx *ctx, uint8_t *buf, unsigned ch, uint8_t value)
{
    struct frame_out o = {buf, 0};

    if (ctx->rg_last[ch] == value) {
        return 0;
    }
    ctx->rg_last[ch] = value;
    buf[0] = '\0';
    out_fmt(&o, "RG%u%03u;", ch, (unsigned)value);
    return out_finish(&o);
}

/* Panel side (ctrl_panel): rewrites traffic between the local rig and the radio unit. */
static size_t yaesu_panel(struct mc_ctx *ctx, bool from_udp, uint8_t *buf, size_t n,
                          const uint8_t *s)
{
    struct frame_out o = {buf, n};
    unsigned ch;

    if (starts2(s, "CA") && ctx->local_model == MC_YAESU_FT9000 &&
        ctx->remote_model == MC_YAESU_FT5000 && parse_u16(s + 3) >= 0x65) {
        memcpy(buf + 3, "100;", 5);
    }
    if (starts2(s, "FA")) {
        if (ctx->hold_ms != 0) {
            return 0;
        }
        ctx->band[0] = (uint8_t)((s[3] & 0xfu) + (s[2] & 0xfu) * 10u);
        if (strcmp("RC;", ctx->rit_string) != 0) {
            out_str(&o, ctx->rit_string);
        }
        return out_finish(&o);
    }
    if (starts2(s, "FB")) {
        if (ctx->hold_ms != 0) {
            return 0;
        }
        ctx->band[1] = (uint8_t)((s[3] & 0xfu) + (s[2] & 0xfu) * 10u);
    }
    if (starts2(s, "FT") && ctx->remote_model != MC_YAESU_FT450) {
        buf[2] = (uint8_t)(buf[2] + 2u);
    }
    if (starts2(s, "GT") && buf[3] >= '5') {
        buf[3] = '4';
    }
    if (starts2(s, "IF")) {
        if (ctx->hold_ms != 0) {
            return 0;
        }
        /* IF reply -> "FA" + 8 freq digits + ";" + clarifier string for the panel rig */
        if (memcmp("0000", s + 14, 4) != 0) {
            (void)fmt_snprintf(ctx->rit_string, sizeof ctx->rit_string, "RC;%s%.4s;",
                           s[13] != '-' ? "RU" : "RD", (const char *)s + 14);
        } else {
            memcpy(ctx->rit_string, "RC;", 4);
        }
        buf[0] = 'F';
        buf[1] = 'A';
        buf[2] = '\0';
        o.len = 2;
        out_fmt(&o, "%.8s;", (const char *)s + 5);
        out_str(&o, ctx->rit_string);
        return out_finish(&o);
    }
    if (starts2(s, "MS") && ctx->local_model == MC_YAESU_FT9000 &&
        ctx->remote_model == MC_YAESU_FT5000) {
        static const char map[] = {'2', '1', '4', '3', '0'};

        if (s[2] >= '0' && s[2] <= '4') {
            buf[2] = (uint8_t)map[s[2] - '0'];
        }
    }
    if ((starts2(s, "PC") || starts2(s, "PL") || starts2(s, "VG")) &&
        ctx->local_model == MC_YAESU_FT950 && ctx->remote_model != MC_YAESU_FT950) {
        unsigned v = (parse_u16(s + 2)) * 0xffu / 100u;

        if (v >= 0xff) {
            v = 0xff;
        }
        o.len = 2;
        out_fmt(&o, "%03u;", v);
    }
    if (starts2(s, "PS")) {
        if (from_udp) {
            if (s[2] == '1') {
                ctx->init_index = 0;
                ctx->init_done = false;
            }
            return 0;
        }
        if (ctx->ps_hold_ms != 0) {
            return 0;
        }
        ctx->ps_hold_ms = PS_FORWARD_HOLD_MS;
    }
    if (starts2(s, "RF")) {
        uint8_t c = buf[3];

        if (c >= '9') {
            buf[3] = '0';
        } else if (c == '8') {
            buf[3] = '5';
        } else if (c == '7') {
            buf[3] = '4';
        } else if (c >= '4') {
            buf[3] = '0';
        }
    }
    if (starts2(s, "RG")) {
        unsigned v = parse_u16(s + 3);

        ch = s[2] & 1u;
        if (from_udp) {
            if (!ctx->init_done || ctx->rg_block_ms[ch] != 0) {
                return 0;
            }
            ctx->rg_prev[ch] = ctx->rg_cur[ch];
            ctx->rg_cur[ch] = (uint16_t)v;
            ctx->rg_block_ms[ch] = RG_HOLD_MS;
        } else {
            if (ctx->rg_cur[ch] == (uint16_t)v) {
                ctx->rg_prev[ch] = ctx->rg_cur[ch];
                ctx->rg_cur[ch] = 0xffffu;
                ctx->rg_block_ms[ch] = 0;
                return 0;
            }
            if (ctx->rg_prev[ch] == (uint16_t)v) {
                ctx->rg_prev[ch] = 0xffffu;
                return 0;
            }
            if (ctx->rg_skip_ms[ch] == 0) {
                ctx->rg_skip_ms[ch] = RG_HOLD_MS;
                return 0;
            }
            ctx->rg_skip_ms[ch] = RG_HOLD_MS;
        }
    }
    if (starts2(s, "RO")) {
        buf[3] = ';';
        return 4;
    }
    if (starts2(s, "RT") && ctx->hold_ms != 0) {
        return 0;
    }
    if (starts2(s, "SF") && ctx->local_model == MC_YAESU_FT9000 &&
        ctx->remote_model == MC_YAESU_FT5000 && s[2] == '0' && s[3] > '0') {
        buf[3] = (uint8_t)(buf[3] - 1u);
    }
    {
        static const char drop[][3] = {"?;", "BG", "BY", "ID", "IF", "MR", "OI",
                                       "RI", "RM", "RS", "SM", "TS", "TX", "UL"};
        size_t i;

        for (i = 0; i < sizeof drop / sizeof drop[0]; ++i) {
            if (starts2(s, drop[i])) {
                return 0;
            }
        }
    }
    return n;
}

/* Radio unit side: forwards panel traffic to the radio and condenses radio replies. */
static size_t yaesu_unit(struct mc_ctx *ctx, bool from_udp, uint8_t *buf, size_t n,
                         const uint8_t *s)
{
    struct frame_out o = {buf, n};

    if (starts2(s, "AN")) {
        unsigned slot = s[2] & 1u;

        if (from_udp) {
            memcpy(buf + 4, (s[2] & 1u) ? ";AN15;" : ";AN05;", 6);
            if (ctx->local_model != MC_YAESU_FT5000 && ctx->local_model != MC_YAESU_FT9000) {
                if (ctx->local_model != MC_YAESU_FT2000) {
                    n = 5;
                } else {
                    n = ctx->an_last[slot] != s[4] ? 10u : 5u;
                }
            } else {
                n = s[4] != '1' ? 5u : 10u;
                if (ctx->remote_model == MC_YAESU_FT2000) {
                    bool ten = n == 10;

                    memcpy(buf + n, buf, n);
                    buf[n + 2] = '1';
                    n <<= 1;
                    if (ten) {
                        buf[0x11] = '1';
                    }
                }
            }
            o.len = n;
        }
        ctx->an_last[slot] = s[4];
    }
    if (starts2(s, "FA")) {
        ctx->band[0] = (uint8_t)((s[3] & 0xfu) + (s[2] & 0xfu) * 10u);
    }
    if (starts2(s, "FB")) {
        ctx->band[1] = (uint8_t)((s[3] & 0xfu) + (s[2] & 0xfu) * 10u);
    }
    if (starts2(s, "FR") && strlen((const char *)s) <= 7) {
        memcpy(ctx->fr_string, s, strlen((const char *)s) + 1);
    }
    if (starts2(s, "MS")) {
        ctx->meter_select = (char)s[2];
    }
    if (starts2(s, "PS")) {
        return 0;
    }
    if (starts2(s, "RG")) {
        ctx->rg_last[s[2] & 1u] = 0xffffu;
    }
    if (starts2(s, "RM")) {
        uint8_t idx;

        if (ctx->local_model != MC_YAESU_FT9000) {
            idx = (uint8_t)parse_int(s + 3);
            return send_rg(ctx, buf, 0, yaesu_meter_to_rg(ctx->remote_model, idx));
        }
        idx = (uint8_t)parse_int(s + 4);
        if (s[3] != '0') {
            return send_rg(ctx, buf, 1, yaesu_meter_to_rg(ctx->remote_model, idx));
        }
        return send_rg(ctx, buf, 0, yaesu_meter_to_rg(ctx->remote_model, idx));
    }
    if (memcmp(s, "SM1", 3) == 0) {
        return send_rg(ctx, buf, 1, yaesu_meter_to_rg(ctx->remote_model, (uint8_t)parse_int(s + 3)));
    }
    if (starts2(s, "TX")) {
        if (s[2] >= '2') {
            buf[2] = '1';
        }
        return n;
    }
    if (starts2(s, "VF")) {
        unsigned slot = s[2] & 1u;
        unsigned target;
        unsigned span;
        unsigned half;
        unsigned level;
        unsigned steps;
        char sign;

        if (!from_udp) {
            if (s[3] == '0') {
                ctx->vf_known[slot] = false;
            } else if (s[3] == '1') {
                ctx->vf_level[slot] = (uint8_t)parse_int(s + 4);
                ctx->vf_known[slot] = true;
            }
            return 0;
        }
        target = parse_u16(s + 4);
        if (ctx->band[slot] >= 10) {
            if (ctx->band[slot] >= 0x12) {
                span = 0x7f;
                half = 0x3f;
            } else {
                span = 0x55;
                half = 0x2a;
            }
        } else {
            span = 0x29;
            half = 0x14;
        }
        level = ctx->vf_level[slot];
        sign = level <= target ? '+' : '-';
        {
            uint8_t sel = s[3];

            o.len = 0;
            buf[0] = '\0';
            if (sel == '0') {
                out_fmt(&o, "VF%u0+0;", slot);
            }
            if (sel == '1') {
                unsigned diff = target > level ? target - level : level - target;

                if (!ctx->vf_known[slot]) {
                    out_fmt(&o, "VF%u1+0;", slot);
                }
                for (steps = ((half + diff * 10u) / span) & 0xffu; steps != 0;) {
                    unsigned chunk = steps < 9u ? steps : 9u;

                    out_fmt(&o, "VF%u1%c%u;", slot, sign, chunk);
                    steps -= chunk;
                }
            }
            if (sel == '2') {
                out_fmt(&o, "VF%u2+0;", slot);
            }
            out_fmt(&o, "VF%u;", slot);
        }
        return out_finish(&o);
    }
    if (starts2(s, "VS") && ctx->local_model == MC_YAESU_FT950) {
        out_str(&o, ctx->fr_string);
        n = o.len & 0xffu;
    }
    return from_udp ? n : 0;
}

size_t mc_yaesu_translate(struct mc_ctx *ctx, bool from_udp, uint8_t *buf, size_t len)
{
    uint8_t s[20];

    if (len >= MC_LINE_CAP) {
        return 0;
    }
    buf[len] = '\0';
    memset(s, 0, sizeof s);
    memcpy(s, buf, len < sizeof s ? len : sizeof s - 1);   /* always terminated */
    if (starts2(s, "ID")) {
        uint8_t model = yaesu_id_to_model(parse_u16(s + 2));

        if (from_udp) {
            ctx->remote_model = model;
            logf_(ctx, "remote Yaesu %s [%s]", yaesu_model_name(model), (const char *)s);
            return 0;
        }
        ctx->local_model = model;
        logf_(ctx, "local Yaesu %s [%s]", yaesu_model_name(model), (const char *)s);
        return len;
    }
    return ctx->env.ctrl_panel ? yaesu_panel(ctx, from_udp, buf, len, s)
                               : yaesu_unit(ctx, from_udp, buf, len, s);
}

/* ------------------------------------------------------------------------------------ */
/* K3 translator                                                                        */
/* ------------------------------------------------------------------------------------ */

size_t mc_k3_translate(struct mc_ctx *ctx, bool from_udp, uint8_t *buf, size_t len)
{
    uint8_t s[0x30];

    if (len >= MC_LINE_CAP) {
        return 0;
    }
    buf[len] = '\0';
    memset(s, 0, sizeof s);
    memcpy(s, buf, len < sizeof s ? len : sizeof s - 1);   /* always terminated */
    if (starts2(s, "ID")) {
        if ((parse_u16(s + 2)) != ID_K3) {
            return from_udp ? 0 : len;
        }
        if (from_udp) {
            ctx->k3_remote = true;
            logf_(ctx, "remote Elecraft K3 [%s]", (const char *)s);
            return 0;
        }
        ctx->k3_local = true;
        logf_(ctx, "local Elecraft K3 [%s]", (const char *)s);
        return len;
    }
    if (ctx->env.ctrl_panel) {
        if (starts2(s, "PS")) {
            if (from_udp) {
                if (s[2] == '1') {
                    ctx->init_index = 0;
                    ctx->init_done = false;
                }
                return 0;
            }
            if (ctx->ps_hold_ms != 0) {
                return 0;
            }
            ctx->ps_hold_ms = PS_FORWARD_HOLD_MS;
        }
        if (ctx->env.keyer_speed_sync && starts2(s, "KS")) {
            if (s[2] >= '0' && s[2] <= '9') {
                ctx->hal.keyer_speed_set(ctx->hal.user, (uint8_t)parse_int(s + 2));
            }
            return 0;
        }
    } else if (starts2(s, "PS")) {
        return 0;
    }
    return len;
}

/* ------------------------------------------------------------------------------------ */
/* Modes 10 and 14: ';' framed CAT, serial side                                         */
/* ------------------------------------------------------------------------------------ */

static const char *yaesu_unit_poll_text(const struct mc_ctx *ctx)
{
    switch (ctx->local_model) {
    case MC_YAESU_FT450:
        return "RM0;";
    case MC_YAESU_FT950:
        if (ctx->ptt_state != 0) {
            switch (ctx->meter_select) {
            case '0':
                return "RM3;";
            case '1':
                return "RM4;";
            case '3':
                return "RM6;";
            default:
                break;
            }
        }
        return "RM0;";
    case MC_YAESU_FT9000:
        return "RM00;RM01;";
    default:
        return "RM0;SM1;";
    }
}

/* Frames to COM1 / COM2 mirrors. Returns nothing; may also send type 3 over UDP. */
static void mirror_frame(const struct mc_ctx *ctx, bool k3)
{
    uint8_t com1 = ctx->env.com1_mode;
    uint8_t com2 = ctx->env.com2_mode;
    const uint8_t *data = ctx->rx;
    size_t len = ctx->rx_len;

    if (ctx->env.ctrl_panel) {
        if (com1 == 6) {
            ctx->hal.mirror_serial(ctx->hal.user, 1, data, len);
        }
        if (k3 && com2 == 6) {
            ctx->hal.mirror_serial(ctx->hal.user, 2, data, len);
        }
        return;
    }
    if (com1 >= 6 && com1 <= 7) {
        ctx->hal.mirror_serial(ctx->hal.user, 1, data, len);
        if (com1 == 7 && in_call(ctx)) {
            ctx->hal.udp_send(ctx->hal.user, MC_UDP_TYPE_COM1, false, data, len);
        }
    }
}

/* K3 "local command" filter. */
static bool k3_local_command(const struct mc_ctx *ctx)
{
    uint8_t c0 = ctx->rx[0];

    if (c0 == 'J' || c0 == 'Q') {
        return true;
    }
    if (c0 == 'R') {
        return ctx->rx[1] == 'R';
    }
    return c0 == 'W' || c0 == 'Y' || c0 == 'Z' || (c0 == 'K' && ctx->rx[1] == 'S');
}

static void yaesu_serial(struct mc_ctx *ctx)
{
    const uint16_t poll_ms = ctx->env.slow_poll ? SLOW_POLL_MS : YAESU_POLL_MS;
    const uint16_t timeout_ms = ctx->env.slow_poll ? SLOW_RX_TIMEOUT_MS : YAESU_RX_TIMEOUT_MS;
    int c;

    if (ctx->env.peer_fallback && ctx->hal.fallback_serial != NULL) {
        ctx->hal.fallback_serial(ctx->hal.user);
        return;
    }
    if (ctx->env.ctrl_panel && ctx->local_model == MC_YAESU_FT950) {
        /* FT-950: PTT is not CAT-visible, so TS0/TS1 follows the PTT state. */
        if (ctx->ts_sent) {
            if (ctx->ptt_state == 0 && !ctx->env.keyer_ptt) {
                ctx->ts_sent = false;
                ser_write_str(ctx, CAT_TS_OFF);
                ctx->hold_ms = TS_ECHO_HOLD_MS;
            }
        } else if (ctx->ptt_state != 0 || ctx->env.keyer_ptt) {
            ctx->ts_sent = true;
            ser_write_str(ctx, CAT_TS_ON);
            ctx->hold_ms = TS_ECHO_HOLD_MS;
        }
    }
    if (ctx->ms_since_poll >= poll_ms) {
        ctx->ms_since_poll = 0;
        if (ctx->env.ctrl_panel) {
            ser_write_str(ctx, CAT_PS_POLL);
        } else if (in_call(ctx) && ctx->radio_alive) {
            ser_write_str(ctx, yaesu_unit_poll_text(ctx));
        }
    }
    if (ctx->ms_since_rx > timeout_ms) {
        ctx->radio_alive = false;
    }

    for (c = ctx->hal.serial_getc(ctx->hal.user); c != -1;
         c = ctx->hal.serial_getc(ctx->hal.user)) {
        if (ctx->env.debug_level > 2) {
            logf_(ctx, "COM in %02x", (unsigned)c);
        }
        if (c == ';') {
            ctx->rx[ctx->rx_len++] = ';';
            ctx->radio_alive = memcmp(ctx->rx, CAT_PS_OFF, 4) != 0;
            ctx->ms_since_rx = 0;
            if (ctx->env.ctrl_panel) {
                ctx->ms_since_poll = 0;
            }
            if (ctx->env.com2_mode == 9) {
                mirror_frame(ctx, false);
            }
            if (!ctx->env.ctrl_panel) {
                ctx->hal.antenna_switch_send(ctx->hal.user, ctx->rx, ctx->rx_len);
            }
            ctx->rx_len = (uint8_t)mc_yaesu_translate(ctx, false, ctx->rx, ctx->rx_len);
            if (ctx->env.ctrl_panel) {
                ctx->panel_activity = 2;
            }
            if (in_call(ctx) && ctx->rx_len != 0) {
                udp_data(ctx, ctx->rx, ctx->rx_len);
            }
            ctx->rx_len = 0;
            return;
        }
        if (ctx->rx_len > CAT_LINE_RESET) {
            ctx->rx_len = 0;
            logf_(ctx, "COM0 receive buffer full");
            continue;
        }
        if (!is_cat_byte(c)) {
            continue;
        }
        ctx->rx[ctx->rx_len++] = (uint8_t)c;
    }
}

static void k3_serial(struct mc_ctx *ctx)
{
    const uint16_t poll_ms = ctx->env.slow_poll ? SLOW_POLL_MS : K3_POLL_MS;
    const uint16_t timeout_ms = ctx->env.slow_poll ? SLOW_RX_TIMEOUT_MS : K3_RX_TIMEOUT_MS;
    int c;

    if (ctx->env.peer_fallback && ctx->hal.fallback_serial != NULL) {
        ctx->hal.fallback_serial(ctx->hal.user);
        return;
    }
    if (ctx->ms_since_poll >= poll_ms) {
        ctx->ms_since_poll = 0;
        if (ctx->env.ctrl_panel || in_call(ctx)) {
            ser_write_str(ctx, CAT_PS_POLL);
        }
    }
    if (ctx->ms_since_rx > timeout_ms) {
        ctx->radio_alive = false;
    }

    for (c = ctx->hal.serial_getc(ctx->hal.user); c != -1;
         c = ctx->hal.serial_getc(ctx->hal.user)) {
        if (ctx->env.debug_level > 2) {
            logf_(ctx, "COM in %02x", (unsigned)c);
        }
        if (c == ';') {
            bool local_cmd;

            ctx->rx[ctx->rx_len++] = ';';
            if (memcmp(ctx->rx, CAT_PS_OFF, 4) != 0) {
                if (ctx->rx_len >= 4) {
                    ctx->radio_alive = true;
                }
            } else {
                ctx->radio_alive = false;
            }
            ctx->ms_since_rx = 0;
            ctx->ms_since_poll = 0;
            if (ctx->rx_len < 2) {
                ctx->rx_len = 0;
                return;
            }
            local_cmd = k3_local_command(ctx);
            if ((ctx->env.com2_mode == 9 || ctx->env.com2_mode == 6) && !local_cmd) {
                mirror_frame(ctx, true);
            }
            if (!ctx->env.ctrl_panel && !local_cmd) {
                ctx->hal.antenna_switch_send(ctx->hal.user, ctx->rx, ctx->rx_len);
            }
            ctx->rx_len = (uint8_t)mc_k3_translate(ctx, false, ctx->rx, ctx->rx_len);
            if (ctx->env.ctrl_panel) {
                ctx->panel_activity = 2;
            }
            if (in_call(ctx) && ctx->rx_len != 0 && (k3_local_command(ctx) || starts2(ctx->rx, "PS"))) {
                udp_data(ctx, ctx->rx, ctx->rx_len);
            }
            ctx->rx_len = 0;
            return;
        }
        if (ctx->rx_len > CAT_LINE_RESET) {
            ctx->rx_len = 0;
            logf_(ctx, "COM0 receive buffer full");
            continue;
        }
        ctx->rx[ctx->rx_len++] = (uint8_t)c;
    }
}

/* ------------------------------------------------------------------------------------ */
/* Modes 11, 12, 13: byte pipes, serial side                                            */
/* ------------------------------------------------------------------------------------ */

static void window_push(struct mc_ctx *ctx, uint8_t byte)
{
    if (ctx->window_len >= MC_WINDOW) {
        memmove(ctx->window, ctx->window + 1, MC_WINDOW - 1);
        ctx->window[MC_WINDOW - 1] = byte;
    } else {
        ctx->window[ctx->window_len++] = byte;
    }
}

static bool window_is(const struct mc_ctx *ctx, const char *text)
{
    return memcmp(text, ctx->window, MC_WINDOW) == 0;
}

static void transparent_serial(struct mc_ctx *ctx)
{
    int c;

    if (!in_call(ctx)) {
        return;
    }
    for (c = ctx->hal.serial_getc(ctx->hal.user); c != -1;
         c = ctx->hal.serial_getc(ctx->hal.user)) {
        uint8_t byte = (uint8_t)c;

        udp_data(ctx, &byte, 1);
    }
}

static void dx_sr8_flush(struct mc_ctx *ctx)
{
    if (ctx->env.ctrl_panel) {
        ctx->panel_activity = 2;
    }
    udp_data(ctx, ctx->rx, ctx->rx_len);
    ctx->rx_len = 0;
}

static void dx_sr8_serial(struct mc_ctx *ctx)
{
    int c;

    if (!in_call(ctx)) {
        return;
    }
    for (c = ctx->hal.serial_getc(ctx->hal.user); c != -1;
         c = ctx->hal.serial_getc(ctx->hal.user)) {
        if (ctx->env.ctrl_panel) {
            window_push(ctx, (uint8_t)c);
            if (window_is(ctx, SWDS_PTT_ON)) {
                ctx->ptt_state = 1;
                ctx->hal.speaker_mute(ctx->hal.user, true);
                if (ctx->env.debug_level != 0) {
                    logf_(ctx, "CP-> PTT on, speaker muted");
                }
            }
            if (window_is(ctx, SWDS_PTT_OFF)) {
                ctx->ptt_state = 0;
                ctx->hal.speaker_mute(ctx->hal.user, false);
                if (ctx->env.debug_level != 0) {
                    logf_(ctx, "CP-> PTT off, speaker unmuted");
                }
            }
        }
        ctx->ms_since_rx = 0;
        if (ctx->rx_len >= PIPE_FLUSH_LEN) {
            logf_(ctx, "COM0 receive buffer full");
        } else {
            ctx->rx[ctx->rx_len++] = (uint8_t)c;
        }
        if (ctx->rx_len > PIPE_FLUSH_LEN - 1) {
            dx_sr8_flush(ctx);
            return;
        }
    }
    if (ctx->rx_len > PIPE_FLUSH_LEN - 1 ||
        (ctx->rx_len != 0 && ctx->ms_since_rx >= PIPE_FLUSH_GAP_MS)) {
        dx_sr8_flush(ctx);
    }
}

static void e880_serial(struct mc_ctx *ctx)
{
    int c;

    if (!in_call(ctx)) {
        return;
    }
    for (c = ctx->hal.serial_getc(ctx->hal.user); c != -1;
         c = ctx->hal.serial_getc(ctx->hal.user)) {
        if (ctx->env.debug_level > 2) {
            logf_(ctx, "COM0 in %02x", (unsigned)c);
        }
        if (c == 0xfe) { /* start of message: the FE itself is not stored */
            ctx->rx_len = 0;
            continue;
        }
        if (c == 0xfd) {
            size_t body_len = 0;

            ctx->rx[ctx->rx_len++] = 0xfd;
            while (ctx->rx[body_len] != 0xfd) {
                ++body_len;
            }
            ctx->rx_len = 0;
            if (ctx->env.ctrl_panel) {
                ctx->panel_activity = 2;
                if (ctx->rx[0] == ICOM_COMM_TEST[0] && ctx->rx[1] == ICOM_COMM_TEST[1]) {
                    /* Link test frame FE 01 40 FD from the panel rig: pass every 1000th. */
                    if (++ctx->comm_test <= COMM_TEST_PERIOD - 1) {
                        return;
                    }
                    ctx->comm_test = 0;
                    ctx->hal.udp_send(ctx->hal.user, MC_UDP_TYPE_DATA, true, ICOM_COMM_TEST,
                                      sizeof ICOM_COMM_TEST);
                    if (ctx->env.debug_level > 2) {
                        logf_(ctx, "COM0 to network: link test");
                    }
                    return;
                }
            }
            ctx->hal.udp_send(ctx->hal.user, MC_UDP_TYPE_DATA, true, ctx->rx, body_len);
            return;
        }
        if (ctx->rx_len >= PIPE_FLUSH_LEN) {
            logf_(ctx, "COM0 receive buffer full");
        } else {
            ctx->rx[ctx->rx_len++] = (uint8_t)c;
        }
    }
}

void mc_serial_poll(struct mc_ctx *ctx)
{
    switch (ctx->mode) {
    case MC_MODE_YAESU_TWIN:
        yaesu_serial(ctx);
        break;
    case MC_MODE_TRANSPARENT:
        transparent_serial(ctx);
        break;
    case MC_MODE_DX_SR8:
        dx_sr8_serial(ctx);
        break;
    case MC_MODE_ID_E880:
        e880_serial(ctx);
        break;
    case MC_MODE_K3_TWIN:
        k3_serial(ctx);
        break;
    }
}

/* ------------------------------------------------------------------------------------ */
/* UDP receive                                                                          */
/* ------------------------------------------------------------------------------------ */

/* Radio-unit side effect of any radio data from the panel. */
static void unit_traffic_seen(struct mc_ctx *ctx)
{
    ctx->activity = ACTIVITY_TICKS;
    led_clear_error(ctx);
}

/* Parses the datagram into msg[0] = type, msg[1..] = payload. Returns the message length including
 * the type byte (0 when the message was dropped or consumed by the generic dispatcher). */
static size_t udp_prepare_message(struct mc_ctx *ctx, const uint8_t *datagram, size_t len,
                                  uint8_t *msg)
{
    size_t n = len;

    if (!in_call(ctx)) {
        return 0;
    }
    if (n > UDP_MAX_DATAGRAM) {
        logf_(ctx, "datagram too long (limit %d, got %d)", UDP_MAX_DATAGRAM, (int)len);
        return 0;
    }
    memcpy(msg, datagram, n);
    if (ctx->hal.udp_dispatch(ctx->hal.user, msg, &n) != MC_UDP_NOT_CONSUMED) {
        return 0;
    }
    return n;
}

/* Same, returning the payload length (0 when there is no payload byte). */
static size_t udp_prepare(struct mc_ctx *ctx, const uint8_t *datagram, size_t len, uint8_t *msg)
{
    size_t n = udp_prepare_message(ctx, datagram, len, msg);

    return n == 0 ? 0 : n - 1; /* payload starts at msg + 1 */
}

static void cat_udp_rx(struct mc_ctx *ctx, const uint8_t *datagram, size_t len, bool k3)
{
    uint8_t msg[MC_LINE_CAP + 2];
    size_t n;

    if (ctx->env.peer_fallback && ctx->hal.fallback_udp != NULL) {
        ctx->hal.fallback_udp(ctx->hal.user, datagram, len);
        return;
    }
    memset(msg, 0, sizeof msg);
    n = udp_prepare_message(ctx, datagram, len, msg);
    if (n == 0) {
        return;
    }
    /* A datagram that holds only the type byte still counts as traffic and runs the translator. */
    n -= 1;
    if (!ctx->env.ctrl_panel) {
        unit_traffic_seen(ctx);
    }
    n = k3 ? mc_k3_translate(ctx, true, msg + 1, n) : mc_yaesu_translate(ctx, true, msg + 1, n);
    if (n != 0) {
        ser_write(ctx, msg + 1, n);
    }
}

static void transparent_udp_rx(struct mc_ctx *ctx, const uint8_t *datagram, size_t len)
{
    uint8_t msg[MC_LINE_CAP + 2];
    size_t n;

    memset(msg, 0, sizeof msg);
    n = udp_prepare_message(ctx, datagram, len, msg);
    if (n == 0) {
        return;
    }
    n -= 1; /* a datagram with only the type byte still runs the handler */
    if (ctx->env.ctrl_panel) {
        ser_write_bracket(ctx, msg + 1, n);
        return;
    }
    led_clear_error(ctx); /* no activity timer here, only the LED */
    ser_put(ctx, msg + 1, n); /* no direction bracket on the radio unit */
}

static void dx_sr8_udp_rx(struct mc_ctx *ctx, const uint8_t *datagram, size_t len)
{
    uint8_t msg[MC_LINE_CAP + 2];
    size_t n;
    size_t i;

    memset(msg, 0, sizeof msg);
    n = udp_prepare_message(ctx, datagram, len, msg);
    if (n == 0) {
        return;
    }
    n -= 1; /* a datagram with only the type byte still runs the handler */
    if (ctx->env.ctrl_panel) {
        ser_write_bracket(ctx, msg + 1, n);
        return;
    }
    unit_traffic_seen(ctx);
    for (i = 0; i < n; ++i) {
        window_push(ctx, msg[1 + i]);
        if (window_is(ctx, SWDS_PTT_ON)) {
            ctx->ptt_state = 1;
            if (ctx->env.debug_level != 0) {
                logf_(ctx, "R-> PTT on");
            }
        }
        if (window_is(ctx, SWDS_PTT_OFF)) {
            ctx->ptt_state = 0;
            if (ctx->env.debug_level != 0) {
                logf_(ctx, "R-> PTT off");
            }
        }
    }
    ser_put(ctx, msg + 1, n); /* no direction bracket on the radio unit */
}

static void e880_udp_rx(struct mc_ctx *ctx, const uint8_t *datagram, size_t len)
{
    uint8_t msg[MC_LINE_CAP + 2];
    size_t n;
    size_t i;
    const uint8_t *p;

    memset(msg, 0, sizeof msg);
    n = udp_prepare(ctx, datagram, len, msg);
    if (n == 0) {
        return;
    }
    p = msg + 1; /* FE body FD */
    if (p[0] != 0xfe) {
        logf_(ctx, "network message of unknown type %02xh", (unsigned)p[0]);
        return;
    }
    ctx->hal.serial_tx_enable(ctx->hal.user, true);
    ctx->hal.serial_putc(ctx->hal.user, 0xfe);
    if (!ctx->env.ctrl_panel) {
        unit_traffic_seen(ctx);
        if (n > 1 && p[1] == 0) {
            if (n > 2 && p[2] == 3) {
                ctx->ptt_state = 1;
            } else if (n > 2 && p[2] == 2) {
                ctx->ptt_state = 0;
            }
        }
    }
    for (i = 1; i < n && p[i] != 0xfd; ++i) {
        ctx->hal.serial_putc(ctx->hal.user, p[i]);
    }
    ctx->hal.serial_putc(ctx->hal.user, 0xfd);
    ctx->hal.serial_tx_enable(ctx->hal.user, false);
}

void mc_udp_rx(struct mc_ctx *ctx, const uint8_t *datagram, size_t len)
{
    switch (ctx->mode) {
    case MC_MODE_YAESU_TWIN:
        cat_udp_rx(ctx, datagram, len, false);
        break;
    case MC_MODE_TRANSPARENT:
        transparent_udp_rx(ctx, datagram, len);
        break;
    case MC_MODE_DX_SR8:
        dx_sr8_udp_rx(ctx, datagram, len);
        break;
    case MC_MODE_ID_E880:
        e880_udp_rx(ctx, datagram, len);
        break;
    case MC_MODE_K3_TWIN:
        cat_udp_rx(ctx, datagram, len, true);
        break;
    }
}

/* ------------------------------------------------------------------------------------ */
/* Periodic handlers (~100 ms)                                                          */
/* ------------------------------------------------------------------------------------ */

static void panel_place_call(struct mc_ctx *ctx, const char *why)
{
    logf_(ctx, "%s", why);
    ctx->hal.sip_call(ctx->hal.user);
}

/* Shared tail of the "any other call state" branch: calling/ringing/... while the panel
 * wants a call. The session state is forced to ERROR before it dials. */
static void panel_redial_other(struct mc_ctx *ctx, int call, uint8_t holdoff_ticks)
{
    logf_(ctx, "CP-> radio wanted on, calling again (call state %d)", call);
    ctx->hal.set_call_state(ctx->hal.user, MC_CALL_ERROR);
    ctx->hal.sip_call(ctx->hal.user);
    ctx->holdoff = holdoff_ticks;
}

static void power_info_if_changed(struct mc_ctx *ctx)
{
    uint8_t now = ctx->env.local_power_on ? 1u : 0u;

    if (ctx->last_power_sent != now) {
        ctx->last_power_sent = now;
        ctx->hal.sip_send_data(ctx->hal.user, now != 0 ? "ONOFF1" : "ONOFF0");
        if (ctx->env.debug_level != 0) {
            logf_(ctx, "sending power %d by SIP", (int)now);
        }
    }
}

static void panel_hangup(struct mc_ctx *ctx)
{
    ctx->want_call = false;
    logf_(ctx, "CP-> off requested, hanging up");
    ctx->hal.sip_hangup(ctx->hal.user);
    ctx->holdoff = HOLDOFF_HANGUP_TICKS;
}

/* Panel call control of modes 11, 12 and 13. */
static void panel_basic(struct mc_ctx *ctx, int call)
{
    const bool m11 = ctx->mode == MC_MODE_TRANSPARENT;
    const bool m13 = ctx->mode == MC_MODE_ID_E880;

    if (m11 && (call == MC_CALL_IDLE || call == MC_CALL_ERROR)) {
        key_pin(ctx, false);
    }
    if (ctx->holdoff != 0 && !ctx->hal.power_event(ctx->hal.user)) {
        --ctx->holdoff;
    }
    switch (call) {
    case MC_CALL_IDLE:
        ctx->in_call_seen = false;
        if (ctx->holdoff == 0 && (ctx->hal.power_event(ctx->hal.user) || ctx->want_call) &&
            !ctx->env.call_inhibit) {
            if (!m11 || ctx->env.keep_radio_on) {
                ctx->want_call = true;
            }
            panel_place_call(ctx, "CP-> radio wanted on, calling from idle");
            ctx->holdoff = HOLDOFF_PANEL_TICKS;
        }
        led_idle(ctx);
        return;
    case MC_CALL_IN_CALL:
        if (!ctx->in_call_seen) {
            ctx->in_call_seen = true;
            if (m11) {
                ctx->want_call = true;
            }
            logf_(ctx, "CP-> link up, audio quality %d", (int)ctx->env.audio_quality);
            ctx->hal.audio_set_coding(ctx->hal.user, ctx->env.audio_quality);
        }
        if (m13) {
            if (ctx->holdoff != 0 || !ctx->hal.power_event(ctx->hal.user)) {
                power_info_if_changed(ctx);
            } else {
                panel_hangup(ctx);
            }
        } else if (ctx->holdoff == 0 && ctx->hal.power_event(ctx->hal.user)) {
            panel_hangup(ctx);
        }
        led_connected(ctx);
        return;
    case MC_CALL_ERROR:
        ctx->in_call_seen = false;
        if (!m11 && in_pin(ctx, MC_IN_KEY_READBACK)) {
            logf_(ctx, "CP-> panel off, call error");
        }
        if (ctx->holdoff == 0 && (ctx->hal.power_event(ctx->hal.user) || ctx->want_call) &&
            !ctx->env.call_inhibit) {
            panel_place_call(ctx, "CP-> radio wanted on, calling again after an error");
            ctx->holdoff = HOLDOFF_PANEL_TICKS;
        }
        led_error(ctx);
        return;
    default:
        if (ctx->holdoff != 0) {
            return;
        }
        if (!ctx->hal.power_event(ctx->hal.user) && !ctx->want_call) {
            return;
        }
        if (ctx->env.call_inhibit) {
            return;
        }
        panel_redial_other(ctx, call, HOLDOFF_PANEL_TICKS);
        return;
    }
}

static bool answer_call(struct mc_ctx *ctx)
{
    logf_(ctx, "R-> incoming call, answering");
    if (!ctx->hal.sip_answer(ctx->hal.user)) {
        return false;
    }
    logf_(ctx, "R-> link up, radio on, audio quality %d",
          (int)ctx->env.negotiated_coding);
    ctx->hal.audio_set_coding(ctx->hal.user, ctx->env.negotiated_coding);
    return true;
}

/* Radio unit call control of modes 11, 12 and 13. */
static void unit_basic(struct mc_ctx *ctx, int call)
{
    const bool sense = in_pin(ctx, MC_IN_SENSE);

    switch (ctx->mode) {
    case MC_MODE_TRANSPARENT:
        switch (call) {
        case MC_CALL_IDLE:
            if (ctx->radio_flag) {
                ctx->activity = 0;
                ctx->radio_flag = false;
            }
            led_idle(ctx);
            break;
        case MC_CALL_IN_CALL:
            ctx->radio_flag = true;
            led_connected(ctx);
            break;
        case MC_CALL_RINGING:
            if (answer_call(ctx)) {
                ctx->radio_flag = false;
                led_idle(ctx);
            }
            break;
        case MC_CALL_ERROR:
            ctx->radio_flag = false;
            led_error(ctx);
            break;
        default:
            break;
        }
        break;
    case MC_MODE_DX_SR8:
        switch (call) {
        case MC_CALL_IDLE:
            if (ctx->radio_flag) {
                if (sense && !ctx->env.leave_radio_on) {
                    logf_(ctx, "R-> no call, radio off");
                    key_pin(ctx, true);
                } else {
                    key_pin(ctx, false);
                    ctx->radio_flag = false;
                    ctx->activity = 0;
                }
            }
            led_idle(ctx);
            break;
        case MC_CALL_IN_CALL:
            if (!ctx->radio_flag && sense) {
                logf_(ctx, "R-> radio power is on");
                key_pin(ctx, false);
                ctx->radio_flag = true;
            }
            led_connected(ctx);
            break;
        case MC_CALL_RINGING:
            if (answer_call(ctx)) {
                key_pin(ctx, !(sense && ctx->env.leave_radio_on));   /* a radio left on needs no key press */
                ctx->radio_flag = false;
                led_idle(ctx);
            }
            break;
        case MC_CALL_ERROR:
            if (ctx->radio_flag) {
                if (sense && !ctx->env.leave_radio_on) {
                    logf_(ctx, "R-> call error, radio off");
                    key_pin(ctx, true);
                } else {
                    key_pin(ctx, false);
                    ctx->radio_flag = false;
                }
            }
            led_error(ctx);
            break;
        default:
            break;
        }
        break;
    default: /* MC_MODE_ID_E880 */
        switch (call) {
        case MC_CALL_IDLE:
            if (ctx->radio_flag) {
                ctx->activity = 0;
                ctx->radio_flag = false;
            }
            if (sense) {
                logf_(ctx, "R-> no call, radio off");
            }
            key_pin(ctx, false);
            led_idle(ctx);
            break;
        case MC_CALL_IN_CALL:
            if (sense) {
                ser_put(ctx, ICOM_KEEPALIVE, sizeof ICOM_KEEPALIVE);
                ctx->radio_flag = true;
            }
            led_connected(ctx);
            break;
        case MC_CALL_RINGING:
            if (answer_call(ctx)) {
                key_pin(ctx, true);
                ctx->radio_flag = false;
                led_idle(ctx);
            }
            break;
        case MC_CALL_ERROR:
            if (sense) {
                logf_(ctx, "R-> call error, radio off");
            }
            key_pin(ctx, false);
            ctx->radio_flag = false;
            led_error(ctx);
            break;
        default:
            break;
        }
        break;
    }
}

/* Common prologue: returns false when the link is not usable. */
static bool periodic_gate(struct mc_ctx *ctx, int *call)
{
    *call = call_state(ctx);
    if (!ctx->hal.link_ready(ctx->hal.user)) {
        return false;
    }
    led_status(ctx);
    return true;
}

static void forced_error_blink(struct mc_ctx *ctx)
{
    ctx->led_error_shown = true;
    led_call(ctx, MC_LED_ERROR);
}

/* One init-table step. Returns true when the table is exhausted. */
static bool init_step(struct mc_ctx *ctx, const struct mc_init_cmd *table, uint8_t model_bits,
                      const char *start_msg)
{
    const struct mc_init_cmd *entry = &table[ctx->init_index];

    if (entry->text == NULL) {
        return true;
    }
    if (ctx->init_index == 0) {
        logf_(ctx, "%s", start_msg);
    }
    if ((model_bits & entry->mask) != 0) {
        ser_write_str(ctx, entry->text);
    }
    ++ctx->init_index;
    return false;
}

static void yaesu_periodic(struct mc_ctx *ctx)
{
    int call;

    if (ctx->env.peer_fallback && ctx->hal.fallback_periodic != NULL) {
        ctx->hal.fallback_periodic(ctx->hal.user);
        return;
    }
    if (!periodic_gate(ctx, &call)) {
        return;
    }
    if (ctx->init_holdoff != 0) {
        --ctx->init_holdoff;
    }
    ctx->hal.power_sense_report(ctx->hal.user, call);

    if (!ctx->env.ctrl_panel) {
        switch (call) {
        case MC_CALL_IDLE:
            if (ctx->radio_flag) {
                ctx->activity = 0;
                unit_ps_off(ctx);
                ctx->radio_flag = false;
                ctx->radio_alive = false;
            }
            led_idle(ctx);
            unit_power_line_off(ctx);
            return;
        case MC_CALL_IN_CALL:
            ctx->radio_flag = true;
            led_connected(ctx);
            radio_power(ctx, true);
            if (!ctx->radio_alive) {
                ser_write_str(ctx, CAT_PS_ON);
                if (ctx->env.leave_radio_on) {
                    ser_write_str(ctx, CAT_PS_POLL);   /* a radio that is on already need not answer PS1; */
                }
                ctx->init_index = 0;
                ctx->init_done = false;
                ctx->init_holdoff = INIT_HOLDOFF_UNIT_TICKS;
                return;
            }
            if (in_pin(ctx, MC_IN_BUSY) || ctx->init_holdoff != 0) {
                ctx->init_index = 0;
                ctx->init_done = false;
                return;
            }
            if (init_step(ctx, yaesu_slave_init, ctx->local_model, "mode 10: slave init started")) {
                if (!ctx->init_done) {
                    logf_(ctx, "mode 10: slave init done");
                    udp_data(ctx, (const uint8_t *)CAT_PS_ON, strlen(CAT_PS_ON));
                }
                ctx->init_done = true;
            }
            return;
        case MC_CALL_RINGING:
            if (answer_call(ctx)) {
                ctx->radio_flag = false;
                led_idle(ctx);
                radio_power(ctx, true);
                ctx->radio_alive = false;
            }
            return;
        case MC_CALL_ERROR:
            if (ctx->radio_flag) {
                unit_ps_off(ctx);
                ctx->radio_alive = false;
            }
            ctx->radio_flag = false;
            led_error(ctx);
            unit_power_line_off(ctx);
            return;
        default:
            return;
        }
    }

    if (ctx->holdoff != 0 && !ctx->hal.power_event(ctx->hal.user)) {
        --ctx->holdoff;
    }
    if (!ctx->radio_alive && ctx->hal.tone_playing(ctx->hal.user)) {
        ctx->hal.tone_stop(ctx->hal.user);
    }
    if (call == MC_CALL_ERROR) {
        ctx->in_call_seen = false;
        if (ctx->holdoff == 0 && (ctx->radio_alive || ctx->hal.power_event(ctx->hal.user)) &&
            !ctx->env.call_inhibit) {
            panel_place_call(ctx, "CP-> radio wanted on, calling again after an error");
            ctx->holdoff = HOLDOFF_CAT_TICKS;
        }
        forced_error_blink(ctx);
        return;
    }
    if (call == MC_CALL_IDLE) {
        if (ctx->in_call_seen) {
            ctx->radio_alive = false;
        }
        ctx->in_call_seen = false;
        if (ctx->holdoff == 0 && (ctx->radio_alive || ctx->hal.power_event(ctx->hal.user)) &&
            !ctx->env.call_inhibit) {
            panel_place_call(ctx, "CP-> radio wanted on, calling from idle");
            ctx->holdoff = HOLDOFF_CAT_TICKS;
        }
        led_idle(ctx);
        return;
    }
    if (call != MC_CALL_IN_CALL) {
        if (ctx->holdoff != 0) {
            return;
        }
        if (!ctx->radio_alive && !ctx->hal.power_event(ctx->hal.user)) {
            return;
        }
        if (ctx->env.call_inhibit) {
            return;
        }
        panel_redial_other(ctx, call, HOLDOFF_CAT_TICKS);
        return;
    }
    if (ctx->in_call_seen) {
        if (ctx->holdoff == 0 && (!ctx->radio_alive || ctx->hal.power_event(ctx->hal.user))) {
            ctx->hal.sip_hangup(ctx->hal.user);
            ctx->holdoff = HOLDOFF_HANGUP_TICKS;
        }
    } else {
        ctx->in_call_seen = true;
        logf_(ctx, "CP-> link up, audio quality %d", (int)ctx->env.audio_quality);
        ctx->hal.audio_set_coding(ctx->hal.user, ctx->env.audio_quality);
        ctx->init_done = false;
        ctx->init_holdoff = INIT_HOLDOFF_YAESU_TICKS;
        ctx->init_index = 0;
        ctx->holdoff = HOLDOFF_HANGUP_TICKS;
    }
    led_connected(ctx);
    if (in_pin(ctx, MC_IN_BUSY) || ctx->init_holdoff != 0) {
        ctx->init_index = 0;
        ctx->init_done = false;
        return;
    }
    if (init_step(ctx, yaesu_master_init, ctx->local_model, "mode 10: master init started") &&
        !ctx->init_done) {
        logf_(ctx, "mode 10: master init done");
        ctx->init_done = true;
    }
}

static void k3_periodic(struct mc_ctx *ctx)
{
    int call;

    if (ctx->env.ctrl_panel) {
        key_pin(ctx, true);
    }
    if (ctx->env.peer_fallback && ctx->hal.fallback_periodic != NULL) {
        ctx->hal.fallback_periodic(ctx->hal.user);
        return;
    }
    if (!periodic_gate(ctx, &call)) {
        return;
    }
    if (ctx->init_holdoff != 0) {
        --ctx->init_holdoff;
    }
    ctx->hal.power_sense_report(ctx->hal.user, call);
    const uint8_t k3_bits = ctx->k3_local ? 1u : 0u;

    if (!ctx->env.ctrl_panel) {
        switch (call) {
        case MC_CALL_IDLE:
            if (ctx->radio_flag) {
                unit_ps_off(ctx);
                ctx->radio_alive = false;
                ctx->activity = 0;
            }
            ctx->radio_flag = false;
            led_idle(ctx);
            unit_power_line_off(ctx);
            break;
        case MC_CALL_IN_CALL:
            ctx->radio_flag = true;
            led_connected(ctx);
            radio_power(ctx, true);
            if (!ctx->radio_alive) {
                ctx->init_index = 0;
                ctx->init_done = false;
            } else if (in_pin(ctx, MC_IN_BUSY)) {
                ctx->init_index = 0;
                ctx->init_done = false;
            } else if (init_step(ctx, k3_slave_init, k3_bits, "mode 14: slave init started")) {
                if (!ctx->init_done) {
                    logf_(ctx, "mode 14: slave init done");
                    udp_data(ctx, (const uint8_t *)CAT_PS_ON, strlen(CAT_PS_ON));
                }
                ctx->init_done = true;
            }
            break;
        case MC_CALL_RINGING:
            if (answer_call(ctx)) {
                ctx->radio_flag = false;
                led_idle(ctx);
                radio_power(ctx, true);
                ctx->radio_alive = false;
            }
            break;
        case MC_CALL_ERROR:
            if (ctx->radio_flag) {
                unit_ps_off(ctx);
                ctx->radio_alive = false;
            }
            ctx->radio_flag = false;
            led_error(ctx);
            unit_power_line_off(ctx);
            break;
        default:
            break;
        }
        return;
    }

    if (ctx->holdoff != 0 && !ctx->hal.power_event(ctx->hal.user)) {
        --ctx->holdoff;
    }
    if (!ctx->radio_alive && ctx->hal.tone_playing(ctx->hal.user)) {
        ctx->hal.tone_stop(ctx->hal.user);
    }
    if (call == MC_CALL_ERROR) {
        ctx->in_call_seen = false;
        if (ctx->holdoff == 0 && (ctx->radio_alive || ctx->hal.power_event(ctx->hal.user)) &&
            !ctx->env.call_inhibit) {
            panel_place_call(ctx, "CP-> radio wanted on, calling again after an error");
            ctx->holdoff = HOLDOFF_CAT_TICKS;
        }
        forced_error_blink(ctx);
        return;
    }
    if (call == MC_CALL_IDLE) {
        if (ctx->in_call_seen) {
            ctx->radio_alive = false;
        }
        ctx->in_call_seen = false;
        if (ctx->holdoff == 0 && (ctx->radio_alive || ctx->hal.power_event(ctx->hal.user)) &&
            !ctx->env.call_inhibit) {
            panel_place_call(ctx, "CP-> radio wanted on, calling from idle");
            ctx->holdoff = HOLDOFF_CAT_TICKS;
        }
        led_idle(ctx);
        return;
    }
    if (call != MC_CALL_IN_CALL) {
        if (ctx->holdoff == 0 &&
            (ctx->radio_alive || ctx->hal.power_event(ctx->hal.user)) && !ctx->env.call_inhibit) {
            panel_redial_other(ctx, call, HOLDOFF_CAT_TICKS);
        }
        return;
    }
    if (ctx->in_call_seen) {
        if (ctx->holdoff == 0 && (!ctx->radio_alive || ctx->hal.power_event(ctx->hal.user))) {
            ctx->hal.sip_hangup(ctx->hal.user);
            ctx->holdoff = HOLDOFF_HANGUP_TICKS;
        }
    } else {
        ctx->in_call_seen = true;
        logf_(ctx, "CP-> link up, audio quality %d", (int)ctx->env.audio_quality);
        ctx->hal.audio_set_coding(ctx->hal.user, ctx->env.audio_quality);
        ctx->init_holdoff = INIT_HOLDOFF_K3_TICKS;
        ctx->init_index = 0;
        ctx->init_done = false;
        ctx->holdoff = HOLDOFF_HANGUP_TICKS;
    }
    led_connected(ctx);
    if (in_pin(ctx, MC_IN_BUSY) || ctx->init_holdoff != 0) {
        ctx->init_index = 0;
        ctx->init_done = false;
        return;
    }
    if (!init_step(ctx, k3_master_init, k3_bits, "mode 14: master init started")) {
        if (!ctx->init_done) {
            return;
        }
    } else {
        if (!ctx->init_done) {
            logf_(ctx, "mode 14: master init done");
        }
        ctx->init_done = true;
    }
    if (ctx->env.keyer_speed_sync && --ctx->keyer_poll == 0) {
        udp_data(ctx, (const uint8_t *)CAT_KS_POLL, strlen(CAT_KS_POLL));
        ctx->keyer_poll = KS_POLL_TICKS;
    }
}

void mc_periodic(struct mc_ctx *ctx)
{
    int call;

    switch (ctx->mode) {
    case MC_MODE_YAESU_TWIN:
        yaesu_periodic(ctx);
        break;
    case MC_MODE_K3_TWIN:
        k3_periodic(ctx);
        break;
    case MC_MODE_TRANSPARENT:
    case MC_MODE_DX_SR8:
    case MC_MODE_ID_E880:
        if (!periodic_gate(ctx, &call)) {
            break;
        }
        if (ctx->mode != MC_MODE_TRANSPARENT) {
            ctx->hal.power_sense_report(ctx->hal.user, call);
        }
        if (ctx->env.ctrl_panel) {
            panel_basic(ctx, call);
        } else {
            unit_basic(ctx, call);
        }
        break;
    }
}
