/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Keyer glue of the composition root: the Kenwood paddle keyer, the WinKeyer host protocol and the baudot (FSK) output, with
 * their millisecond and second scheduler tasks and the entries they put into the radio control and radio mode tables. */
#include "app/app_internal.h"

#include "io/adc.h"

/* baudot */
static void baudot_set_pin(void *ctx, unsigned out, bool high)
{
    struct app *a = ctx;
    static const enum radioctrl_pin pins[BAUDOT_OUT_COUNT] = {RC_PIN_OUT0, RC_PIN_OUT1, RC_PIN_OUT2};

    if (out < BAUDOT_OUT_COUNT)
        a->hw->gpio.write(a->hw->gpio.ctx, pins[out], high);
}

void app_baudot_tick_1ms(void *ctx) { baudot_tick(&((struct app *)ctx)->baudot); }

/* ---- Kenwood keyer ---- */

enum { KEYER_TONE_VOICE = 0 };   /* the keyer's sidetone and Morse player use tone voice 0 */

/* The 12 bytes as linked (.data): in force until app_keyer_apply_settings copies the settings block. */
static const struct cw_keyer_config KEYER_DATA_DEFAULTS = {
    .enable = false, .speed_wpm = 0, .iambic = CWK_IAMBIC_MODE_A, .paddle_reverse = false, .weight = 30,
    .sidetone_hz = 800, .sidetone_db = 20, .sidetone_key_input = true, .sidetone_paddle = true,
    .lf_delay_ms = 0, .key_delay_ms = 50,
};

static void cwk_send_ack(void *c, const uint8_t *msg, size_t len)
{
    (void)radioctrl_send(&((struct app *)c)->radio.rc, msg, len, RC_HDR_RAW, RC_MSG_KEYER_ASCII);
}

static void cwk_send_event(void *c, const struct cwk_event *event)
{
    uint8_t wire[CWK_EVENT_WIRE_LEN];

    cwk_event_encode(event, wire);
    radioctrl_send_timed(&((struct app *)c)->radio.rc, wire);
}

static void cwk_output(void *c, unsigned out, bool level)
{
    static const enum radioctrl_pin pins[CWK_OUTPUT_COUNT] = {RC_PIN_OUT0, RC_PIN_OUT1, RC_PIN_OUT2};
    const struct app *a = c;

    if (out < CWK_OUTPUT_COUNT)
        a->hw->gpio.write(a->hw->gpio.ctx, pins[out], level);
}

static void cwk_ptt(void *c, bool on) { radio_modes_ptt(&((struct app *)c)->radio, on, true); }

static void cwk_tone_start(void *c, uint16_t hz, uint8_t db, uint16_t duration_ms)
{
    const struct app *a = c;
    const struct audio_control_hal *h = &a->hw->audio.control;
    const struct audio_tone_note note = {hz, db, duration_ms};

    if (h->tone_start != NULL)
        h->tone_start(h->ctx, KEYER_TONE_VOICE, &note, 1);
}

static void cwk_paddle(void *c, bool active);

static void cwk_tone_release(void *c, uint16_t ms)
{
    const struct app *a = c;
    const struct audio_control_hal *h = &a->hw->audio.control;

    if (h->tone_release != NULL)
        h->tone_release(h->ctx, KEYER_TONE_VOICE, ms);
}

/* These settings are read at the point of use, so a change applies at once; the keyer's copy of the 12 byte block is not touched. */
static void keyer_refresh_live_settings(struct app *a)
{
    struct cw_keyer_config *cfg = &a->keyer.cfg;

    cfg->control_panel = control_panel(a);
    cfg->ptt_as_ptt = num8(a, SETTING_K_PTT_AS_PTT) != 0;
    cfg->ptt_tail_ms = num16(a, SETTING_KEYER_PTT_TAIL_DELAY);
    cfg->speed_pot_min = num8(a, SETTING_SPEED_POT_MIN);
    cfg->speed_pot_max = num8(a, SETTING_SPEED_POT_MAX);
    cfg->in0_mode = num8(a, SETTING_IN0_MODE);
    cfg->out_mode[0] = num8(a, SETTING_OUT0_MODE_RADIO);
    cfg->out_mode[1] = num8(a, SETTING_OUT1_MODE_RADIO);
    cfg->out_mode[2] = num8(a, SETTING_OUT2_MODE_RADIO);
    cfg->ip_morse = num8(a, SETTING_IP_IDENTIFICATION) != 0;
    cfg->audio_tone_db = num8(a, SETTING_AUDIO_TONE_DB);
    cfg->debug_level = a->debug_level;
    /* Deviation from v2.95: per-source local sidetone switches (OpenRRC options), applied live. */
    cfg->sidetone_key_input = (a->options.sidetone_sources & OPENRRC_SIDETONE_KEY_INPUT) != 0;
    cfg->sidetone_paddle = (a->options.sidetone_sources & OPENRRC_SIDETONE_PADDLE) != 0;
    /* Deviation from v2.95, which reads the sidetone with the rest of the keyer block at boot only: once the boot has
     * applied the block, a new sidetone pitch or level takes effect at the next element, without a restart. Setting the
     * pitch to 0 stops the local sidetone, and with it the blanking of the radio's audio while sending. */
    if (a->keyer_block_applied) {
        cfg->sidetone_hz = num16(a, SETTING_SIDE_TONE_HZ);
        cfg->sidetone_db = num8(a, SETTING_SIDE_TONE_DB);
    }
}

static void keyer_sample_inputs(struct app *a)
{
    struct cw_keyer_inputs *in = &a->keyer.in;

    in->paddle_tip_closed = a->ext.level[EXT_IO_IN2] == 0;
    in->paddle_ring_closed = a->ext.level[EXT_IO_IN1] == 0;
    in->straight_key_closed = a->ext.level[EXT_IO_IN0] == 0;
    in->usb_dtr_cw = a->hw->radio.usb_cw(a->hw->radio.ctx);
    in->speed_pot = (uint16_t)adc_read(&a->hw->adc, ADC_CHANNEL_CW_POT);
    in->k3_mini_strap = a->keyer_pin;
}

void app_keyer_tick_1ms(void *ctx)
{
    struct app *a = ctx;

    keyer_refresh_live_settings(a);
    keyer_sample_inputs(a);
    /* The paddle keyer and the WinKeyer engine feed one event queue at the radio, so they stamp their events with one clock:
     * with two, switching between them would play events late or out of order. */
    a->keyer.cp_tick = a->winkeyer.now_ms;
    cw_keyer_tick_1ms(&a->keyer);
}

/* ---- WinKeyer ---- */

enum { WINKEYER_COM_FIRST = 1, WINKEYER_COM_LAST = 3 };

static void wk_serial_write(void *c, unsigned port, const uint8_t *data, size_t len)
{
    app_com_forward(c, port, data, len);
}

static bool wk_port_is_winkeyer(void *c, unsigned port)
{
    const struct app *a = c;

    return port >= WINKEYER_COM_FIRST && port <= WINKEYER_COM_LAST && a->com_function[port - 1].mode == COM_FUNCTION_WINKEYER;
}

static unsigned wk_speed(void *c) { return cw_keyer_speed_wpm(&((struct app *)c)->keyer); }

static void wk_key_event(void *c, const struct winkeyer_key_event *e)
{
    const struct cwk_event event = {e->timestamp_ms, e->key_down ? 1u : 0u, e->key_param, e->dit_ms, e->sequence};

    cwk_send_event(c, &event);
}

static void wk_sidetone(void *c, uint16_t hz, uint8_t volume, uint16_t duration_ms) { cwk_tone_start(c, hz, volume, duration_ms); }

enum { WK_SIDETONE_FADE_MS = 5 };   /* the tone voice's own ramp */
static void wk_sidetone_stop(void *c) { cwk_tone_release(c, WK_SIDETONE_FADE_MS); }

/* The engine reads the keyer's 12 byte block as it stands. */
static void winkeyer_refresh_config(struct app *a)
{
    struct winkeyer_config *cfg = &a->winkeyer.config;
    const struct cw_keyer_config *kc = &a->keyer.cfg;

    cfg->control_panel = control_panel(a);
    cfg->keyer_enabled = kc->enable;
    cfg->dah_ratio_x10 = kc->weight;
    cfg->sidetone_hz = kc->sidetone_hz;
    cfg->sidetone_volume = kc->sidetone_db;
    /* Deviation from v2.95: WinKeyer local sidetone switch (OpenRRC options), applied live. */
    cfg->sidetone_on = (a->options.sidetone_sources & OPENRRC_SIDETONE_WINKEYER) != 0;
    cfg->key_param = (uint8_t)kc->key_delay_ms;
    cfg->debug = a->winkeyer_debug;
}

static void wk_line_out(struct app *a)
{
    const struct platform_system_hal *sys = &a->hw->system;

    a->winkeyer_line[a->winkeyer_line_len] = '\0';
    a->winkeyer_line_len = 0;
    if (sys->trace_line != NULL)
        sys->trace_line(sys->ctx, a->winkeyer_line);
    else if (sys->print != NULL)
        sys->print(sys->ctx, a->winkeyer_line);
}

/* The engine prints as it goes (one fragment per element): its text is gathered into lines and each line goes to the
 * droppable trace sink, so a busy console (a full Telnet send buffer, a slow UART) loses lines instead of stalling the
 * main loop, and with it the keying. Without that sink the lines are printed. */
static void wk_print(void *c, const char *text)
{
    struct app *a = c;

    for (; *text != '\0'; ++text) {
        if (a->winkeyer_line_len >= APP_WINKEYER_LINE_MAX - 2u) {   /* room for the line end and the terminator */
            a->winkeyer_line[a->winkeyer_line_len++] = '\n';
            wk_line_out(a);
        }
        a->winkeyer_line[a->winkeyer_line_len++] = *text;
        if (*text == '\n')
            wk_line_out(a);
    }
}

/* The paddle keyer calls it from its own tick, before the engine's. */
static void cwk_paddle(void *c, bool active)
{
    struct app *a = c;

    winkeyer_refresh_config(a);
    winkeyer_paddle(&a->winkeyer, active);
}

void app_winkeyer_tick_1ms(void *ctx)
{
    struct app *a = ctx;

    winkeyer_refresh_config(a);
    winkeyer_tick_ms(&a->winkeyer);
}

void app_winkeyer_tick_1s(void *ctx) { winkeyer_tick_second(&((struct app *)ctx)->winkeyer); }

void app_winkeyer_take_rx(struct app *a, unsigned port, int byte)
{
    const uint8_t b = (uint8_t)byte;

    if (com_debug_get_trace(&a->com_debug, port))   /* the port's own trace switch decides, not the debug level; one line per byte */
        app_com_trace(a, port, 'R', &b, 1);
    winkeyer_rx_byte(&a->winkeyer, b);
}

void app_keyer_apply_settings(struct app *a)
{
    struct cw_keyer_config cfg;

    keyer_refresh_live_settings(a);
    cfg = a->keyer.cfg;
    cfg.enable = num8(a, SETTING_ENABLE) != 0;
    cfg.speed_wpm = num8(a, SETTING_SPEED_WPM);
    cfg.iambic = num8(a, SETTING_IAMBIC);
    cfg.paddle_reverse = num8(a, SETTING_PADDLE_REVERSE) != 0;
    cfg.weight = num8(a, SETTING_WEIGHT);
    cfg.sidetone_hz = num16(a, SETTING_SIDE_TONE_HZ);
    cfg.sidetone_db = num8(a, SETTING_SIDE_TONE_DB);
    cfg.lf_delay_ms = num16(a, SETTING_LF_DELAY_MS);
    cfg.key_delay_ms = num16(a, SETTING_KEY_DELAY_MS);
    cw_keyer_set_config(&a->keyer, &cfg);
    a->keyer_block_applied = true;
}

/* app_init: the WinKeyer engine and the paddle keyer. */
void app_keyer_bind(struct app *a)
{
    winkeyer_init(&a->winkeyer, &(const struct winkeyer_config){.dah_ratio_x10 = WINKEYER_DEFAULT_DAH_RATIO_X10,
        .sidetone_hz = WINKEYER_DEFAULT_SIDETONE_HZ, .sidetone_volume = WINKEYER_DEFAULT_SIDETONE_VOLUME,
        .sidetone_on = true, .key_param = WINKEYER_DEFAULT_KEY_PARAM}, &(const struct winkeyer_hal){.ctx = a, .serial_write = wk_serial_write,
        .port_is_winkeyer = wk_port_is_winkeyer, .speed_wpm = wk_speed, .call_active = wk_call_active,
        .key_event = wk_key_event, .sidetone = wk_sidetone, .sidetone_stop = wk_sidetone_stop,
        .print = wk_print});
    cw_keyer_init(&a->keyer, &KEYER_DATA_DEFAULTS, &(const struct cw_keyer_hal){
        .ctx = a, .send_ack = cwk_send_ack, .send_key_event = cwk_send_event, .output_set = cwk_output,
        .keyer_ptt = cwk_ptt, .sidetone_start = cwk_tone_start, .sidetone_release = cwk_tone_release, .paddle_hook = cwk_paddle, .log = app_log_hook});

}

/* boot_services: the baudot output, after USB init. */
void app_keyer_boot_baudot(struct app *a)
{
    struct baudot_hal bh = {a, baudot_set_pin, app_log_hook};

    baudot_init(&a->baudot, &bh);
    a->baudot.debug_level = a->debug_level;
    a->baudot.out_mode[0] = num8(a, SETTING_OUT0_MODE_RADIO);
    a->baudot.out_mode[1] = num8(a, SETTING_OUT1_MODE_RADIO);
    a->baudot.out_mode[2] = num8(a, SETTING_OUT2_MODE_RADIO);
}

/* The keyer entries of the radio control and radio mode HAL tables; boot_radio fills the rest. */
static void rc_keyer_ascii(void *c, const uint8_t *m, size_t n) { (void)cw_keyer_ascii_rx(&((struct app *)c)->keyer, m, n); }
static void rc_keyer_timed(void *c, const uint8_t e[8], bool b) { (void)cw_keyer_event_rx(&((struct app *)c)->keyer, e, CWK_EVENT_WIRE_LEN, b); }
static void rc_fsk(void *c, uint8_t x) { (void)baudot_enqueue(&((struct app *)c)->baudot, x); }
static void rm_wpm(void *c, uint8_t w) { cw_keyer_set_remote_wpm(&((struct app *)c)->keyer, w); }

void app_keyer_radio_hal(struct radioctrl_hal *rc, struct radio_modes_hal *rm)
{
    rc->keyer_ascii = rc_keyer_ascii;
    rc->keyer_timed_event = rc_keyer_timed;
    rc->fsk_push = rc_fsk;
    rm->keyer_speed_set = rm_wpm;
}
