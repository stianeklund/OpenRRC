/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Composition root. */
#include "app/app_main.h"
#include "app/app_internal.h"

#include <string.h>

#include "app/app_stun.h"
#include "io/adc.h"
#include "io/cw_pot.h"
#include "app/network_report.h"
#include "system/system_info.h"
#include "net/net_info.h"
#include "radio/modes_d.h"
#include "radio/program_modes.h"
#include "settings/settings_spi_flash.h"
#include "util/firmware_version.h"
#include "util/fmt.h"

enum {
    FACTORY_PROGRAM_MODE = 4,        /* argument of the defaults routine on the reset path */
    FACTORY_LED_PATTERN = 0x5555,
    SUPPLY_EXTERNAL_MIN = APP_SUPPLY_EXTERNAL_MIN,
    SNTP_INTERVAL_MIN = 30,          /* minutes */
    SNTP_PERIOD_S = 6 * 3600,        /* six hours: keeps the clock within a few seconds; fits sntp's 16-bit period */
    PROFILE_STORE_NONE = 0xff,
    SILDET_BOOT_THRESHOLD_DB = 90    /* silence detector threshold main() passes to audio_sildet_set */
};

const char *app_program_mode_name(uint8_t mode, char scratch[16])
{
    const char *name = program_mode_name(mode);

    if (name == NULL) {
        (void)fmt_snprintf(scratch, 16, "unknown (%u)", (unsigned)mode);
        return scratch;
    }
    return name;
}

void app_log(const struct app *a, uint8_t tag, const char *text)
{
    char line[LOG_LINE_PREFIX + 96];

    if (a->hw->system.log == NULL || !log_line_wanted(a->debug_level, LOG_TAG_LEVEL(tag)))
        return;
    (void)log_line_format(line, sizeof line, a->uptime_ms, LOG_TAG_SUB(tag), LOG_TAG_LEVEL(tag), text);
    a->hw->system.log(a->hw->system.ctx, line);
}

void app_log_hook(void *app, uint8_t tag, const char *text) { app_log(app, tag, text); }


/* OpenRRC diagnostic (not in v2.95): where the previous run was, and the abort that ended it, if any. */
static void report_reset_trace(const struct app *a)
{
    uint16_t where = 0;
    uint32_t kind = 0, pc = 0;
    char line[80];

    if (a->hw->system.reset_trace == NULL || !a->hw->system.reset_trace(a->hw->system.ctx, &where, &kind, &pc))
        return;
    if (kind != 0)
        (void)fmt_snprintf(line, sizeof line, "reset trace: last step %04x, abort %lu at %08lx", (unsigned)where,
                       (unsigned long)kind, (unsigned long)pc);
    else
        (void)fmt_snprintf(line, sizeof line, "reset trace: last step %04x", (unsigned)where);
    say(a, kind != 0 ? SYS_ERROR : SYS_INFO, line);
}

/* Every main-loop step and scheduler task passes here first: the platform records the step (reset trace), and the step
 * times are measured from it (loop_timing.h). */
static void trace_hook(void *c, uint16_t where)
{
    struct app *a = c;

    loop_timing_mark(&a->loop, where, *(const volatile uint32_t *)&a->uptime_ms, where == APP_TRACE_RTP_SEND);
    if (a->hw->system.trace != NULL)
        a->hw->system.trace(a->hw->system.ctx, where);
}

static void trace(struct app *a, uint16_t where) { trace_hook(a, where); }

static void sayf2(const struct app *a, uint8_t tag, const char *fmt, unsigned long v1, unsigned long v2)
{
    char line[96];

    (void)fmt_snprintf(line, sizeof line, fmt, v1, v2);
    say(a, tag, line);
}

/* ---- scheduler tasks ---- */



static void run_service(void *ctx)
{
    const struct app_service_slot *s = ctx;

    switch (s->service) {
    case APP_SERVICE_STUN:
        app_sip_stun_tick(s->app);
        break;
    case APP_SERVICE_SNTP:
        app_sntp_tick(&s->app->sntp);
        break;
    case APP_SERVICE_PING:
        app_ping_tick(&s->app->ping);
        break;
    case APP_SERVICE_DIAG: {
        const struct audio_sildet *sd = &s->app->mixer.sildet;
        if (s->app->mixer.sw.debug_levels) {
            char line[64];

            (void)fmt_snprintf(line, sizeof line, "X0=%08lx  Y0=%08lx  L=%08lx  A=%08lx  S=%u",
                           (unsigned long)(uint32_t)sd->x_prev, (unsigned long)(uint32_t)sd->y,
                           (unsigned long)(uint32_t)sd->level, (unsigned long)(uint32_t)sd->abs_y,
                           sd->silent ? 1u : 0u);
            say(s->app, LOG_TAG(LOG_AUDIO, LOG_INFO), line);   /* switched on by the console */
        }
        break;
    }
    default:
        s->app->hw->services.run(s->app->hw->services.ctx, s->service);
        break;
    }
}

static void task_status_led(void *ctx) { status_led_tick_100ms(&((struct app *)ctx)->led); }

static void task_session_poll(void *ctx)
{
    struct app *a = ctx;

    if (a->sip.register_ticks == 1 && (a->sip.state == SIP_STATE_IDLE || a->sip.state == SIP_STATE_ERROR)) {
        (void)a->hw->net.local_address(a->hw->net.ctx, a->local_ip);
        memcpy(a->sip.cfg.id.ip, a->local_ip, 4);
    }
    sip_session_poll_tick(&a->sip);
}

static void task_mode_periodic(void *ctx)
{
    struct app *a = ctx;

    if (!a->hw_test_mode && a->radio.rc.mode.periodic != NULL)
        a->radio.rc.mode.periodic(&a->radio.rc);
}

static void task_rtp_hold(void *ctx) { rtp_hold_tick(&((struct app *)ctx)->rtp); }

static void task_radio_10ms(void *ctx) { radioctrl_tick_10ms(&((struct app *)ctx)->radio.rc); }

static void task_tone(void *ctx) { audio_control_tone_tick(&((struct app *)ctx)->audio); }

static void task_countdown(void *ctx)
{
    struct app *a = ctx;

    if (a->web_toggle_wait_s != 0)
        --a->web_toggle_wait_s;
}

static void task_watchdog(void *ctx)
{
    const struct app *a = ctx;

    a->hw->system.watchdog_feed(a->hw->system.ctx);
}

static void task_radio_1s(void *ctx) { radioctrl_tick_1s(&((struct app *)ctx)->radio.rc); }

static void task_radio_open(void *ctx) { radioctrl_open(&((struct app *)ctx)->radio.rc); }

static void task_uptime(void *ctx) { ++((struct app *)ctx)->uptime_s; }

/* The failure tone the RTP timeout task plays when the SIP command timeout runs out: mode 1, tone 7, 1490 ms, 3 plays. */
enum { SIP_TIMEOUT_TONE_MODE = 1, SIP_TIMEOUT_TONE = 7, SIP_TIMEOUT_TONE_MS = 1490, SIP_TIMEOUT_TONE_PLAYS = 3 };

/* RTP timeout task, in this order: the SIP command timeout, the RTP watchdog
 * (armed with 30 s by the 200 OK, reloaded with 60 s by every accepted frame, cleared by rtp_disable), then the 3 s activity
 * counter. A watchdog hang-up disables RTP, which also clears the activity counter. */
static void task_rtp_timeout(void *ctx)
{
    struct app *a = ctx;

    if (sip_session_second_tick(&a->sip))
        audio_control_tone_play(&a->audio, SIP_TIMEOUT_TONE_MODE, SIP_TIMEOUT_TONE, SIP_TIMEOUT_TONE_MS, SIP_TIMEOUT_TONE_PLAYS);
    if (a->rtp.rx_timeout != 0 && --a->rtp.rx_timeout == 0) {
        sip_session_rtp_timeout(&a->sip);
        radio_modes_note_sip_error(&a->radio);
    }
    if (a->rtp.rx_activity != 0 && --a->rtp.rx_activity == 0) {
        if (a->sip.state == SIP_STATE_IN_CALL) {
            status_led_set(&a->led, STATUS_LED_AUDIO, STATUS_LED_PATTERN_ON);
            radio_modes_rtp_timeout(&a->radio);
            cw_keyer_abort(&a->keyer);
        } else {
            status_led_set(&a->led, STATUS_LED_AUDIO, STATUS_LED_PATTERN_OFF);
        }
    }
}

/* 1 s slot 10: first second with the link up starts the listeners; a down link re-arms it. */
static void task_link_start(void *ctx)
{
    struct app *a = ctx;
    const bool up = a->hw->net.link_up(a->hw->net.ctx);

    if (a->link_started) {
        if (!up)
            a->link_started = false;
    } else if (up) {
        a->link_started = true;
        a->hw->services.run(a->hw->services.ctx, APP_SERVICE_LINK_UP);
        app_sip_stun_start(a);
    }
}

static void task_net_1s(void *ctx);

static void wire_scheduler(struct app *a)
{
    struct scheduler *s = &a->sched;
    unsigned i;

    for (i = 0; i < APP_SERVICE_COUNT; ++i) {
        a->service[i].app = a;
        a->service[i].service = (enum app_service)i;
    }
    scheduler_set_ms_task(s, 0, app_keyer_tick_1ms, a);
    scheduler_set_ms_task(s, 1, app_winkeyer_tick_1ms, a);
    scheduler_set_ms_task(s, 2, app_baudot_tick_1ms, a);
    scheduler_set_ms_task(s, 3, run_service, &a->service[APP_SERVICE_USB_SOF]);

    scheduler_set_step(s, SCHEDULER_GROUP_10MS, 0, run_service, &a->service[APP_SERVICE_CONSOLE]);
    scheduler_set_step(s, SCHEDULER_GROUP_10MS, 2, task_radio_10ms, a);
    scheduler_set_step(s, SCHEDULER_GROUP_10MS, 3, task_tone, a);
    scheduler_set_step(s, SCHEDULER_GROUP_10MS, 4, run_service, &a->service[APP_SERVICE_SIP_AUDIO_NOTICE]);
    scheduler_set_step(s, SCHEDULER_GROUP_10MS, 5, run_service, &a->service[APP_SERVICE_TELNET_10MS]);

    scheduler_set_step(s, SCHEDULER_GROUP_100MS, 0, task_status_led, a);
    scheduler_set_step(s, SCHEDULER_GROUP_100MS, 1, run_service, &a->service[APP_SERVICE_NET_100MS]);
    scheduler_set_step(s, SCHEDULER_GROUP_100MS, 2, task_session_poll, a);
    scheduler_set_step(s, SCHEDULER_GROUP_100MS, 3, task_mode_periodic, a);
    scheduler_set_step(s, SCHEDULER_GROUP_100MS, 4, run_service, &a->service[APP_SERVICE_DNS]);
    scheduler_set_step(s, SCHEDULER_GROUP_100MS, 5, run_service, &a->service[APP_SERVICE_STUN]);
    scheduler_set_step(s, SCHEDULER_GROUP_100MS, 6, task_rtp_hold, a);
    scheduler_set_step(s, SCHEDULER_GROUP_100MS, 7, run_service, &a->service[APP_SERVICE_TCP_100MS]);
    scheduler_set_step(s, SCHEDULER_GROUP_100MS, 8, run_service, &a->service[APP_SERVICE_USB_100MS]);

    scheduler_set_step(s, SCHEDULER_GROUP_1S, 0, task_countdown, a);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 1, task_watchdog, a);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 2, task_net_1s, a);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 3, run_service, &a->service[APP_SERVICE_SNTP]);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 4, run_service, &a->service[APP_SERVICE_DIAG]);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 5, task_radio_1s, a);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 6, task_rtp_timeout, a);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 7, task_radio_open, a);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 8, run_service, &a->service[APP_SERVICE_FLASH_UPDATE]);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 9, task_uptime, a);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 10, task_link_start, a);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 11, run_service, &a->service[APP_SERVICE_DYNDNS]);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 12, run_service, &a->service[APP_SERVICE_PING]);
    scheduler_set_step(s, SCHEDULER_GROUP_1S, 13, app_winkeyer_tick_1s, a);
    scheduler_set_minute_task(s, run_service, &a->service[APP_SERVICE_MINUTE]);
}

/* ---- module HAL thunks: everything ends in the platform interface ---- */

/* uart_hal */
static const struct uart_hal *uart_hw(const struct app *a, enum uart_id id) { return &a->hw->uart[id]; }

/* status_led_hal, spi_flash_hal, adc_hal, eth_hal, audio hals: handed to the module unchanged. */

/* ext_io */
static uint8_t ext_port2_byte1(void *c) { const struct app *a = c; return a->hw->ext_io.read_port2_byte1(a->hw->ext_io.ctx); }
static uint8_t ext_port2_byte0(void *c) { const struct app *a = c; return a->hw->ext_io.read_port2_byte0(a->hw->ext_io.ctx); }
static void ext_set_polarity(void *c, unsigned n, bool r) { const struct app *a = c; a->hw->ext_io.set_polarity(a->hw->ext_io.ctx, n, r); }
static void ext_clear(void *c, unsigned n) { const struct app *a = c; a->hw->ext_io.clear_int(a->hw->ext_io.ctx, n); }
static void ext_edge(void *c, unsigned n, bool r) { const struct app *a = c; a->hw->ext_io.configure_edge(a->hw->ext_io.ctx, n, r); }
static bool ext_install(void *c, unsigned n) { const struct app *a = c; return a->hw->ext_io.install(a->hw->ext_io.ctx, n); }
static void ext_irq(void *c, unsigned n, bool e) { const struct app *a = c; a->hw->ext_io.irq_enable(a->hw->ext_io.ctx, n, e); }

static void ext_send(void *c, const uint8_t data[3])
{
    struct app *a = c;

    (void)radioctrl_send(&a->radio.rc, data, 3, RC_HDR_NONE, RC_MSG_OUTPUTS);
}

/* rtp */
static bool rtp_open(void *c, uint16_t port, uint8_t tos)
{
    const struct app *a = c;

    return a->hw->net.udp_open(a->hw->net.ctx, PLATFORM_SOCKET_RTP, port, tos);
}

static void rtp_close(void *c)
{
    const struct app *a = c;

    a->hw->net.udp_close(a->hw->net.ctx, PLATFORM_SOCKET_RTP);
}

static void rtp_send_udp(void *c, const uint8_t ip[4], uint16_t port, const uint8_t *d, size_t n)
{
    const struct app *a = c;

    (void)a->hw->net.udp_send(a->hw->net.ctx, PLATFORM_SOCKET_RTP, ip, port, d, n);
}

static void rtp_audio_lock(void *c, bool locked)
{
    const struct app *a = c;

    if (a->hw->audio.irq_mask != NULL)
        a->hw->audio.irq_mask(a->hw->audio.ctx, locked);
}

/* uptime_ms is counted by the TIMER2 interrupt: read it once, as a volatile word. */
static uint32_t rtp_now_ms(void *c)
{
    return *(const volatile uint32_t *)&((const struct app *)c)->uptime_ms;
}

static void rtp_remote_ptt(void *c, enum rtp_rx_ptt state)
{
    struct app *a = c;

    if (state == RTP_RX_PTT_RELEASE)
        radioctrl_ptt_delay_arm(&a->radio.rc);
    else    /* the level itself: 1, or 2 for the alternative flag */
        radio_modes_ptt(&a->radio, state == RTP_RX_PTT_ON_ALT ? 2U : 1U, false);
}

static void rtp_link_ok(void *c)
{
    struct app *a = c;

    status_led_set(&a->led, STATUS_LED_AUDIO, STATUS_LED_PATTERN_OFF);
}


static void rtp_ptt_clear(void *c)
{
    struct app *a = c;

    /* The radio first: it needs to know that it was transmitting. */
    radio_modes_call_ended(&a->radio);
    cw_keyer_abort(&a->keyer);
}

/* radioctrl_hal */
static enum platform_socket rc_socket(enum radioctrl_sock s)
{
    return s == RC_SOCK_SWITCH ? PLATFORM_SOCKET_ANTENNA_SWITCH : PLATFORM_SOCKET_RADIO;
}

static bool rc_net_up(void *c) { const struct app *a = c; return a->hw->net.link_up(a->hw->net.ctx); }

static bool rc_udp_open(void *c, enum radioctrl_sock s, uint16_t port)
{
    const struct app *a = c;

    return a->hw->net.udp_open(a->hw->net.ctx, rc_socket(s), port, 0);
}

static bool rc_udp_send(void *c, enum radioctrl_sock s, const uint8_t ip[4], uint16_t port, const uint8_t *d,
                        size_t n)
{
    const struct app *a = c;

    return a->hw->net.udp_send(a->hw->net.ctx, rc_socket(s), ip, port, d, n);
}

static void rc_gpio_write(void *c, enum radioctrl_pin p, bool v) { const struct app *a = c; a->hw->gpio.write(a->hw->gpio.ctx, p, v); }
static bool rc_gpio_read(void *c, enum radioctrl_pin p) { const struct app *a = c; return a->hw->gpio.read(a->hw->gpio.ctx, p); }

static void rc_mute_seq(void *c, const uint8_t *d, size_t n) { radio_modes_mute_sequence(&((struct app *)c)->radio, d, n); }
static void rc_speaker(void *c, bool m) { const struct app *a = c; a->hw->audio.speaker_mute(a->hw->audio.ctx, m); }
static void rc_resolve(void *c, const char *n) { const struct app *a = c; a->hw->net.dns_request(a->hw->net.ctx, n); }
static bool rc_resolved(void *c, uint8_t ip[4]) { const struct app *a = c; return a->hw->net.dns_result(a->hw->net.ctx, ip); }
static void rc_reset(void *c, uint32_t d, uint8_t r) { const struct app *a = c; a->hw->system.reset_after(a->hw->system.ctx, d, r); }
static void rc_ptt(void *c, bool on, bool k) { radio_modes_ptt(&((struct app *)c)->radio, on, k); }
static bool rc_mute_take(void *c, const uint8_t **d, size_t *n) { const struct app *a = c; return a->hw->radio.mute_sequence_take(a->hw->radio.ctx, d, n); }

static void rc_send_ext(void *c)
{
    struct app *a = c;

    (void)ext_io_send_inputs(&a->ext, cw_keyer_enabled(&a->keyer), num8(a, SETTING_MODE),
                             num8(a, SETTING_IN0_MODE));
}

static void rc_reset_ext(void *c) { ext_io_reset_queues(&((struct app *)c)->ext); }
static void rc_queue_ext(void *c) { ext_io_queue_manually(&((struct app *)c)->ext); }
static void rc_mute_clear(void *c) { const struct app *a = c; a->hw->radio.mute_sequence_clear(a->hw->radio.ctx); }
static void rc_cfg_outputs(void *c) { const struct app *a = c; a->hw->gpio.configure_radio_outputs(a->hw->gpio.ctx); }
static void rc_status_led(void *c, uint16_t p) { status_led_set(&((struct app *)c)->led, STATUS_LED_CALL, p); }

/* radio_modes_hal */
static bool rm_ready(void *c) { return app_stun_complete(&((const struct app *)c)->stun); }

void app_apply_audio_quality(struct app *a, int quality)
{
    a->audio_quality = (uint8_t)quality;
    (void)audio_coding_select(&a->coding, quality);
}

static void rm_audio(void *c, int q) { app_apply_audio_quality(c, q); }
/* Mode 20 "RRM" command: a mute in RAM on top of the saved audio stream option. Either one keeps the stream off. */
static uint8_t rm_rtp_mute(void *c, int request)
{
    struct app *a = c;
    if (request >= 0)
        a->rtp_mute_override = request != 0;
    a->rtp_env.audio_off = a->options.audio_off || a->rtp_mute_override;
    return (uint8_t)((a->rtp_mute_override ? 1u : 0u) | (a->rtp_env.audio_off ? 2u : 0u));
}
static void rm_led(void *c, unsigned i, uint16_t p) { status_led_set(&((struct app *)c)->led, i, p); }
/* The radio modes run before the ext_io module is initialised, so the contact is read through the platform hal. */
static bool in0_pin_high(const struct app *a)
{
    return a->hw->ext_io.read_port2_byte1 != NULL &&
           (a->hw->ext_io.read_port2_byte1(a->hw->ext_io.ctx) & EXT_IO_FIO2PIN1_IN0) != 0;
}

static bool rm_pin_read(void *c, enum radio_modes_pin p)
{
    const struct app *a = c;

    if (p == RADIO_MODES_PIN_IN0)
        return in0_pin_high(a);
    return a->hw->gpio.read_extra(a->hw->gpio.ctx, p);
}

static void rm_pin_write(void *c, enum radio_modes_pin p, bool v) { const struct app *a = c; a->hw->gpio.write_extra(a->hw->gpio.ctx, p, v); }
static void rm_txd(void *c, bool on) { const struct app *a = c; a->hw->serial.com0_txd_function(a->hw->serial.ctx, on); }
static bool rm_ptt_input(void *c)
{
    const struct app *a = c;

    return radioctrl_ptt_request(a->hw->gpio.read(a->hw->gpio.ctx, RC_PIN_SENSE_P325), num8(a, SETTING_IN0_MODE),
                                 in0_pin_high(a), a->hw->radio.ptt_input(a->hw->radio.ctx));
}
static bool rm_fsk_active(void *c) { const struct app *a = c; return a->hw->radio.fsk_active(a->hw->radio.ctx); }
static bool rm_usb_ptt(void *c) { const struct app *a = c; return a->hw->radio.ptt_input(a->hw->radio.ctx); }
static void rm_pulse(void *c, const uint8_t *s, size_t n, uint8_t e) { const struct app *a = c; a->hw->radio.pulse_play(a->hw->radio.ctx, s, n, e); }
static void rm_pulse_ptt(void *c, bool on) { const struct app *a = c; a->hw->radio.pulse_ptt_frame(a->hw->radio.ctx, on); }
static void rm_capture(void *c) { const struct app *a = c; a->hw->radio.pulse_capture_init(a->hw->radio.ctx); }
static bool rm_tone_playing(void *c) { return audio_control_tone_active(&((struct app *)c)->audio); }
static void rm_tone_stop(void *c) { audio_control_tone_stop(&((struct app *)c)->audio, false); }

static void pulse_print(void *c, const char *text) { say(c, LOG_TAG(LOG_RADIO, LOG_INFO), text); }

/* Settings the radio modes read where they use them ("keep radio on" is the auto-connect byte; the keyer speed sync needs a panel and the K3 strap). */
static void refresh_radio_env(struct app *a)
{
    a->radio.env.keep_radio_on = num8(a, SETTING_AUTO_CONNECT) != 0;
    a->radio.env.keyer_speed_sync = control_panel(a) && a->keyer_pin;
    /* Read live: the PTT delay takes the hold (audio packet size x jitter start, which SDP can change; with the OpenRRC
     * adaptive delay the highest target) each time it arms; out0..2 on/off are read on every pass. */
    a->radio.rc.cfg.ptt_delay_ms = (uint16_t)(num8(a, SETTING_AUDIO_PACKET_SIZE) * rtp_ptt_hold_packets(&a->rtp));
    a->radio.rc.cfg.out_onoff[0] = num8(a, SETTING_OUT0_ON_OFF) != 0;
    a->radio.rc.cfg.out_onoff[1] = num8(a, SETTING_OUT1_ON_OFF) != 0;
    a->radio.rc.cfg.out_onoff[2] = num8(a, SETTING_OUT2_ON_OFF) != 0;
}

static void apply_debug_flags(struct app *a)
{
    const struct platform_radio_hal *r = &a->hw->radio;

    a->radio.env.com0_dump = com_debug_get_trace(&a->com_debug, 0);
    a->radio.env.sip_debug = a->debug2;
    a->radio.env.slow_poll = a->mode10_debug;
    a->rtp_env.log_packets = a->debug2;
    if (r->pulse_trace != NULL)
        r->pulse_trace(r->ctx, a->icom_mic_debug, pulse_print, a);
}

bool app_debug_flag_get(const struct app *a, enum app_debug_flag flag)
{
    switch (flag) {
    case APP_DEBUG_DEBUG2: return a->debug2;
    case APP_DEBUG_ICOM_MIC: return a->icom_mic_debug;
    case APP_DEBUG_MODE10: return a->mode10_debug;
    case APP_DEBUG_WINKEYER: return a->winkeyer_debug;
    }
    return false;
}

void app_debug_flag_set(struct app *a, enum app_debug_flag flag, bool on)
{
    switch (flag) {
    case APP_DEBUG_DEBUG2: a->debug2 = on; break;
    case APP_DEBUG_ICOM_MIC: a->icom_mic_debug = on; break;
    case APP_DEBUG_MODE10: a->mode10_debug = on; break;
    case APP_DEBUG_WINKEYER: a->winkeyer_debug = on; break;
    }
    apply_debug_flags(a);
}

uint8_t app_ts590_pass_get(const struct app *a)
{
    return a->options.ts590_pass;
}

void app_ts590_pass_set(struct app *a, uint8_t bits)
{
    a->options.ts590_pass = bits & MODES_D_TS590_OPTION_MASK;
    a->radio.env.ts590_pass = a->options.ts590_pass;
}

bool app_audio_off_get(const struct app *a)
{
    return a->options.audio_off;
}

void app_audio_off_set(struct app *a, bool off)
{
    a->options.audio_off = off;
    a->rtp_env.audio_off = off || a->rtp_mute_override;
}

bool app_leave_radio_on_offered(const struct app *a)
{
    return !a->radio.rc.cfg.control_panel && radio_modes_can_leave_on(a->radio.rc.cfg.mode);
}

bool app_leave_radio_on_get(const struct app *a)
{
    return a->options.leave_radio_on;
}

void app_leave_radio_on_set(struct app *a, bool leave)
{
    a->options.leave_radio_on = leave;
    a->radio.env.leave_radio_on = leave;
}

uint8_t app_sidetone_sources_get(const struct app *a)
{
    return (uint8_t)(a->options.sidetone_sources & OPENRRC_SIDETONE_ALL);
}

void app_sidetone_sources_set(struct app *a, uint8_t bits)
{
    a->options.sidetone_sources = (uint8_t)(bits & OPENRRC_SIDETONE_ALL);
}

bool app_options_save(struct app *a)
{
    struct settings_flash_hal flash;

    settings_spi_flash_hal(&flash, &a->flash);
    return openrrc_options_save(&a->options, &flash);
}

uint8_t app_rx_playout_get(const struct app *a)
{
    return (uint8_t)((a->options.smooth_playout ? APP_RX_SMOOTH : 0) | (a->options.concealment ? APP_RX_CONCEAL : 0) |
                     (a->options.adaptive_delay ? APP_RX_ADAPT : 0));
}

void app_rx_playout_set(struct app *a, uint8_t bits)
{
    a->options.smooth_playout = (bits & APP_RX_SMOOTH) != 0;
    a->options.concealment = (bits & APP_RX_CONCEAL) != 0;
    a->options.adaptive_delay = (bits & APP_RX_ADAPT) != 0;
    app_rtp_options_apply(a);
}

void app_rtp_options_apply(struct app *a)
{
    rtp_set_smooth_playout(&a->rtp, a->options.smooth_playout);
    rtp_set_concealment(&a->rtp, a->options.concealment);
    rtp_set_adaptive_delay(&a->rtp, a->options.adaptive_delay);
}

bool app_options_read_stored(struct app *a, struct openrrc_options *out)
{
    struct settings_flash_hal flash;

    settings_spi_flash_hal(&flash, &a->flash);
    return openrrc_options_load(out, &flash);
}

void app_debug_com_trace_set(struct app *a, unsigned port, bool on)
{
    com_debug_set_trace(&a->com_debug, port, on, num8(a, SETTING_MODE));
    apply_debug_flags(a);
}

void app_suspend_call(struct app *a)
{
    a->radio.env.inhibit_connect = true;
    a->radio.env.call_inhibit = true;
    if (a->sip.state == SIP_STATE_IN_CALL)
        sip_session_command(&a->sip, SIP_CMD_HANGUP, NULL);
}

void app_resume_call(struct app *a)
{
    a->radio.env.inhibit_connect = false;
    a->radio.env.call_inhibit = false;
}

/* discovery */
static bool disc_broadcast(void *c, const uint8_t *d, size_t n, uint16_t port)
{
    const struct app *a = c;

    return a->hw->net.udp_broadcast(a->hw->net.ctx, PLATFORM_SOCKET_DISCOVERY, d, n, port);
}

static bool disc_store(void *c, const struct discovery_settings *ds)
{
    struct app *a = c;

    settings_set_ipv4(&a->settings, SETTING_IP, ds->ip);
    settings_set_ipv4(&a->settings, SETTING_NETMASK, ds->netmask);
    settings_set_ipv4(&a->settings, SETTING_GATEWAY, ds->gateway);
    settings_set_ipv4(&a->settings, SETTING_DNSSERVER, ds->dns);
    settings_set_number(&a->settings, SETTING_DHCP, ds->dhcp);
    settings_seal(&a->settings, false);
    return a->hw->store.settings_save(a->hw->store.ctx, &a->settings);
}

static void disc_reboot(void *c, uint32_t ms, uint8_t reason) { rc_reset(c, ms, reason); }

/* cw_pot */
static uint32_t cwp_read(void *c)
{
    struct app *a = c;

    a->hw->system.idle(a->hw->system.ctx);
    return adc_read(&a->hw->adc, ADC_CHANNEL_CW_POT);
}

static uint8_t cwp_profile(void *c, bool *valid) { const struct app *a = c; return a->hw->services.stored_profile(a->hw->services.ctx, valid); }
static uint32_t cwp_ticks(void *c) { return ((const struct app *)c)->timers.sip_nonce_secret; }
static void cwp_reset_ticks(void *c) { ((struct app *)c)->timers.sip_nonce_secret = 0; }
static void cwp_leds(void *c, uint8_t p) { const struct app *a = c; a->hw->services.profile_leds(a->hw->services.ctx, p); }
static void cwp_hold(void *c, bool h) { status_led_freeze(&((struct app *)c)->led, h); }
static void cwp_clear_led(void *c, unsigned slot) { status_led_set(&((struct app *)c)->led, slot, 0); }
static void cwp_feed(void *c) { task_watchdog(c); }
static void cwp_store(void *c, uint8_t p) { const struct app *a = c; a->hw->services.store_profile(a->hw->services.ctx, p); }
static void cwp_reset(void *c, int ms, unsigned reason) { rc_reset(c, (uint32_t)ms, (uint8_t)reason); }

/* ---- init ---- */

void app_init(struct app *a, const struct platform_hal *hw)
{
    memset(a, 0, sizeof *a);
    a->hw = hw;
    openrrc_options_defaults(&a->options);   /* until boot reads the record */
    scheduler_init(&a->sched);
    a->sched.trace = trace_hook;
    a->sched.trace_ctx = a;
    wire_scheduler(a);
    uart_port_init(&a->uart[UART_ID_0], UART_ID_0, uart_hw(a, UART_ID_0), a->uart_rings.com1_rx, a->uart_rings.com1_tx);
    uart_port_init(&a->uart[UART_ID_2], UART_ID_2, uart_hw(a, UART_ID_2), a->uart_rings.com0_rx, a->uart_rings.com0_tx);
    uart_port_init(&a->uart[UART_ID_3], UART_ID_3, uart_hw(a, UART_ID_3), a->uart_rings.com2_rx, a->uart_rings.com2_tx);
    spi_flash_construct(&a->flash, &hw->flash);
    app_stun_init(&a->stun, &hw->net, &hw->system, &a->timers.sip_nonce_secret, 0);
    app_udp_test_init(&a->udp_test, &hw->net, &hw->system);
    app_sntp_init(&a->sntp, &hw->net, &hw->system);
    app_ping_init(&a->ping, &hw->net, &hw->system, &a->timers.sip_nonce_secret);
    a->stun.log = a->udp_test.log = a->sntp.log = a->ping.log = app_log_hook;
    a->stun.log_ctx = a->udp_test.log_ctx = a->sntp.log_ctx = a->ping.log_ctx = a;
    app_serial_bind(a);
    app_keyer_bind(a);
}

/* ---- boot ---- */

static void apply_debug_level(struct app *a)
{
    for (unsigned i = 0; i < UART_ID_COUNT; ++i)
        a->uart[i].debug_level = a->debug_level;
    a->ext.debug_level = a->debug_level;
    a->baudot.debug_level = a->debug_level;
    a->stun.client.debug_level = a->debug_level;
    a->radio.rc.cfg.debug_level = a->debug_level;
    a->audio.settings.debug_level = a->debug_level;
}

void app_set_debug_level(struct app *a, uint8_t level)
{
    a->debug_level = level;
    a->audio.settings.debug_level = level;
    apply_debug_level(a);
}

/* main() step 2: clocks, pins, ADC, hardware revision, timers, console UART, flash, LEDs. */
static void boot_board(struct app *a)
{
    const struct platform_system_hal *sys = &a->hw->system;

    sys->clocks_init(sys->ctx);
    sys->pins_init(sys->ctx, PLATFORM_PINS_RESET_DEFAULTS, 0);
    adc_init(&a->hw->adc);
    a->keyer_pin = sys->keyer_pin_sample(sys->ctx);
    while (!adc_channel5_done(&a->hw->adc))
        sys->idle(sys->ctx);
    a->hw_rev = (uint8_t)adc_hardware_revision(adc_read(&a->hw->adc, ADC_CHANNEL_HW_REV));
    sys->pins_init(sys->ctx, PLATFORM_PINS_BOARD_SPECIFIC, a->hw_rev);
    sys->rtc_start(sys->ctx);
    (void)sys->tick_timer_start(sys->ctx);
    app_serial_open_uart(a, UART_ID_0, APP_COM_BAUD_CONSOLE, 8, 1, 0);
    if (!spi_flash_start(&a->flash))
        say(a, LOG_TAG(LOG_FLASH, LOG_ERROR), "serial flash init failed");
    sys->board_output_init(sys->ctx, a->hw_rev);
    sys->console_attach(sys->ctx);
    sys->io_expander_init(sys->ctx);
    status_led_init(&a->led, &a->hw->led);
}

/* Factory reset: P1.28 low at boot. Returns true when the unit was reset to defaults. */
static bool boot_factory_reset(struct app *a)
{
    const struct platform_system_hal *sys = &a->hw->system;
    uint32_t last_step = 0;

    if (!sys->factory_reset_pin_low(sys->ctx))
        return false;     /* no re-arm: the 5 s window of the first start keeps running */
    sys->watchdog_start(sys->ctx, APP_WATCHDOG_RESET_HOLD_MS);
    a->timers.sip_nonce_secret = 0;
    while (sys->factory_reset_pin_low(sys->ctx) && a->timers.sip_nonce_secret <= APP_FACTORY_RESET_ARM_MS - 1)
        sys->idle(sys->ctx);
    if (a->timers.sip_nonce_secret <= APP_FACTORY_RESET_ARM_MS - 1) {
        sys->watchdog_start(sys->ctx, APP_WATCHDOG_BOOT_MS);
        return false;
    }
    say(a, LOG_TAG(LOG_SYS, LOG_WARN), "factory reset: all settings set to defaults");
    a->hw->store.factory_reset(a->hw->store.ctx, control_panel(a) ? 1 : 0, FACTORY_PROGRAM_MODE);
    status_led_set(&a->led, STATUS_LED_ALL, FACTORY_LED_PATTERN);
    while (sys->factory_reset_pin_low(sys->ctx) || a->timers.sip_nonce_secret <= APP_FACTORY_RESET_DONE_MS - 1) {
        const uint32_t step = a->timers.sip_nonce_secret / APP_LED_STEP_MS;

        sys->idle(sys->ctx);
        if (step != last_step) {
            last_step = step;
            status_led_tick_100ms(&a->led);
        }
    }
    status_led_set(&a->led, STATUS_LED_ALL, STATUS_LED_PATTERN_OFF);
    a->hw->services.run(a->hw->services.ctx, APP_SERVICE_USB_INIT);
    sys->reset_after(sys->ctx, APP_FACTORY_RESET_RESTART_MS, PLATFORM_RESET_FACTORY_DEFAULTS);
    return true;
}

/* OpenRRC options record (not in v2.95): read at boot; a missing record keeps the v2.95 behaviour. */
static void boot_options(struct app *a)
{
    struct settings_flash_hal flash;

    settings_spi_flash_hal(&flash, &a->flash);
    (void)openrrc_options_load(&a->options, &flash);
    a->options.ts590_pass &= MODES_D_TS590_OPTION_MASK;
    a->options.sidetone_sources &= OPENRRC_SIDETONE_ALL;
    a->radio.env.ts590_pass = a->options.ts590_pass;
    a->radio.env.leave_radio_on = a->options.leave_radio_on;
    a->rtp_env.audio_off = a->options.audio_off;
    if (a->options.audio_off)
        say(a, LOG_TAG(LOG_AUDIO, LOG_INFO), "audio stream off (OpenRRC option)");
    if (a->options.ts590_pass != 0) {
        char line[64];
        (void)fmt_snprintf(line, sizeof line, "mode 20 cat options %02X", (unsigned)a->options.ts590_pass);
        say(a, LOG_TAG(LOG_RADIO, LOG_INFO), line);
    }
}

/* main() steps 6-7: load the settings, derive the runtime copies. */
static void boot_settings(struct app *a)
{
    a->settings_valid = a->hw->store.settings_load(a->hw->store.ctx, &a->settings);
    if (!a->settings_valid)
        say(a, SYS_ERROR, "settings load failed");
    if (control_panel(a) && a->keyer_pin)
        settings_apply_mini_variant(&a->settings);
    a->uart[UART_ID_2].usb_flag = num8(a, SETTING_COM0_USB) != 0;
    a->uart[UART_ID_0].usb_flag = num8(a, SETTING_COM1_USB) != 0;
    a->uart[UART_ID_3].usb_flag = num8(a, SETTING_COM2_USB) != 0;
    for (unsigned i = 0; i < UART_ID_COUNT; ++i)
        a->uart[i].control_panel = control_panel(a);
    a->sip_own_host[0] = '\0';
    settings_clear_sip_boot_names(&a->settings);
    boot_options(a);
}

/* Each line of `text` through the log sink, which ends every line itself. */
static void say_lines(const struct app *a, const char *text)
{
    char line[96];

    while (*text != '\0') {
        const char *end = strchr(text, '\n');
        const size_t len = end != NULL ? (size_t)(end - text) : strlen(text);
        const size_t n = len < sizeof line - 1 ? len : sizeof line - 1;

        memcpy(line, text, n);
        line[n] = '\0';
        say(a, SYS_INFO, line);
        text += len + (end != NULL ? 1u : 0u);
    }
}

/* main() step 11: the system report, then RSID is cleared and the boot lines follow. The report shows the reset source taken
 * before the clear (the "Reset source" row shows 4 [3] after a watchdog reset). */
static void boot_system_report(struct app *a, uint32_t reset_src)
{
    struct system_info_data d;
    char report[512];

    if (a->hw->system.system_info == NULL)
        return;
    a->hw->system.system_info(a->hw->system.ctx, &d);
    d.reset_source = reset_src;
    d.uptime_seconds = a->uptime_s;
    if (system_info_console_report(&d, report, sizeof report) > 0)
        say_lines(a, report);
}

static void boot_banner(struct app *a)
{
    char line[96];
    char scratch[16];
    const uint32_t reset_src = a->hw->system.reset_source_take(a->hw->system.ctx);

    boot_system_report(a, reset_src);
    (void)fmt_snprintf(line, sizeof line, "%s, hw device %u, cw pot %u, debug level %u",
                       control_panel(a) ? "control" : "radio", a->hw->system.hw_device_strap(a->hw->system.ctx) ? 1u : 0u,
                       (unsigned)adc_read(&a->hw->adc, ADC_CHANNEL_CW_POT), (unsigned)a->debug_level);
    say(a, SYS_INFO, line);
    (void)fmt_snprintf(line, sizeof line, "mode %s, pid %lu", app_program_mode_name(num8(a, SETTING_MODE), scratch),
                       (unsigned long)settings_get_product_id(&a->settings));
    say(a, SYS_INFO, line);
    if (a->flash.read_only)
        say(a, LOG_TAG(LOG_FLASH, LOG_INFO), "serial flash read-only");
    report_reset_trace(a);
}

static void boot_radio(struct app *a)
{
    struct radioctrl_config cfg;
    struct radioctrl_hal rc;
    struct radio_modes_hal rm;
    struct radio_modes_settings set;

    memset(&cfg, 0, sizeof cfg);
    cfg.control_panel = control_panel(a);
    cfg.mode = num8(a, SETTING_MODE);
    cfg.cmd_port = num16(a, SETTING_CMD_PORT);
    cfg.antenna_switch_port = num16(a, SETTING_ANTENNA_SWITCH_PORT);
    cfg.min_data_size = num16(a, SETTING_CMD_PORT_MIN_DATA_SIZE);
    cfg.out_mode[0] = num8(a, SETTING_OUT0_MODE_RADIO);
    cfg.out_mode[1] = num8(a, SETTING_OUT1_MODE_RADIO);
    cfg.out_mode[2] = num8(a, SETTING_OUT2_MODE_RADIO);
    cfg.out_onoff[0] = num8(a, SETTING_OUT0_ON_OFF) != 0;
    cfg.out_onoff[1] = num8(a, SETTING_OUT1_ON_OFF) != 0;
    cfg.out_onoff[2] = num8(a, SETTING_OUT2_ON_OFF) != 0;
    cfg.in0_mode = num8(a, SETTING_IN0_MODE);
    cfg.auto_connect = num8(a, SETTING_AUTO_CONNECT) != 0;
    cfg.full_duplex = num8(a, SETTING_FULL_DUPLEX) != 0;
    cfg.ptt_off_mute_delay = num8(a, SETTING_PTT_OFF_MUTE_DELAY);
    cfg.debug_level = a->debug_level;
    cfg.com2_mode = num8(a, SETTING_COM2_MODE);
    cfg.ptt_delay_ms = (uint16_t)(num8(a, SETTING_AUDIO_PACKET_SIZE) * rtp_ptt_hold_packets(&a->rtp));
    cfg.com1_forward = a->com_function[0].mode != 0;
    cfg.com2_function = a->com_function[1].mode;
    cfg.board_rev = a->hw_rev;
    (void)fmt_snprintf(cfg.sip_contact, sizeof cfg.sip_contact, "%s", settings_get_string(&a->settings, SETTING_SIP_CONTACT));

    memset(&rc, 0, sizeof rc);
    rc.ctx = a;
    rc.network_up = rc_net_up;
    rc.udp_open = rc_udp_open;
    rc.udp_send = rc_udp_send;
    rc.gpio_write = rc_gpio_write;
    rc.gpio_read = rc_gpio_read;
    rc.mute_sequence = rc_mute_seq;
    rc.speaker_mute = rc_speaker;
    rc.resolve_name = rc_resolve;
    rc.resolve_result = rc_resolved;
    rc.request_reset = rc_reset;
    rc.ptt_set = rc_ptt;
    rc.mute_sequence_take = rc_mute_take;
    rc.send_ext_inputs = rc_send_ext;
    rc.reset_ext_inputs = rc_reset_ext;
    rc.queue_ext_inputs = rc_queue_ext;
    rc.mute_sequence_clear = rc_mute_clear;
    rc.configure_outputs = rc_cfg_outputs;
    rc.status_led = rc_status_led;
    rc.log = app_log_hook;

    memset(&rm, 0, sizeof rm);
    rm.ctx = a;
    rm.system_ready = rm_ready;
    rm.audio_set_coding = rm_audio;
    rm.rtp_mute = rm_rtp_mute;
    rm.led_set = rm_led;
    rm.pin_read = rm_pin_read;
    rm.pin_write = rm_pin_write;
    rm.com0_txd_enable = rm_txd;
    rm.ptt_input = rm_ptt_input;
    rm.fsk_active = rm_fsk_active;
    rm.usb_ptt = rm_usb_ptt;
    rm.pulse_play = rm_pulse;
    rm.pulse_ptt_frame = rm_pulse_ptt;
    rm.pulse_capture_init = rm_capture;
    rm.tone_playing = rm_tone_playing;
    rm.tone_stop = rm_tone_stop;
    app_serial_radio_hal(&rc, &rm);
    app_keyer_radio_hal(&rc, &rm);
    app_sip_radio_hal(&rc, &rm);

    set.com0_baud = num16(a, SETTING_UART2_BAUD_RATE);
    set.com2_baud = num16(a, SETTING_COM2_BAUD_RATE);
    set.char_timeout_ms = num8(a, SETTING_UART2_TIMEOUT);
    set.audio_quality = num8(a, SETTING_AUDIO_Q);
    set.yaesu_power_onoff = num8(a, SETTING_YAESU_POWER_ON_OFF) != 0;
    set.com1_mode = a->com_function[0].mode;

    radio_modes_init(&a->radio, &cfg, &rc, &rm, &set);
    a->radio.env.ts590_pass = a->options.ts590_pass;   /* the init cleared the environment */
    radio_modes_select(&a->radio);
}

static void boot_rtp(struct app *a)
{
    struct rtp_hal hal = {a, rtp_open, rtp_close, rtp_send_udp, rtp_remote_ptt, rtp_link_ok, app_log_hook, rtp_ptt_clear,
                          rtp_audio_lock, rtp_now_ms};

    a->rtp_env.control_panel = control_panel(a);
    a->rtp_env.mode = num8(a, SETTING_MODE);
    a->rtp_env.tx_mode = (enum rtp_tx_mode)num8(a, SETTING_RTP_TX_MODE);
    rtp_init(&a->rtp, &hal, &a->rtp_env);
    app_rtp_options_apply(a);
    (void)rtp_set_jitter_depth(&a->rtp, num8(a, SETTING_JITTER_BUF_SIZE));
    (void)rtp_set_jitter_start(&a->rtp, num8(a, SETTING_JITTER_DELAY));
    rtp_set_tos(&a->rtp, num8(a, SETTING_TYPE_OF_SERVICE));
}

static void boot_audio(struct app *a)
{
    struct audio_coding_hal coding_hal = {&a->audio, audio_control_coding_set_rate, audio_control_coding_apply_highpass,
                                          audio_control_coding_current_rate, app_log_hook, a};
    struct audio_control_settings cs;

    memset(&cs, 0, sizeof cs);
    cs.control_panel = control_panel(a);
    cs.disable_tones = num8(a, SETTING_DIS_AT) != 0;
    cs.tone_db = num8(a, SETTING_AUDIO_TONE_DB);
    cs.debug_level = a->debug_level;
    cs.board_revision = a->hw_rev;
    cs.high_filter = num8(a, SETTING_HIGH_FILTER);
    cs.default_spk_volume = settings_default_spk_volume(&a->settings);
    cs.default_mic_volume = settings_default_mic_volume(&a->settings);

    audio_coding_init(&a->coding, &coding_hal);
    audio_mixer_init(&a->mixer, &a->hw->audio.mixer, &a->rtp, &a->coding);
    i2s_audio_init(&a->i2s, &a->hw->audio.i2s, &a->mixer);
    audio_control_init(&a->audio, &a->hw->audio.control, &cs, &a->mixer.sw, &a->i2s);
    a->mixer.sw.control_panel = control_panel(a);
    a->mixer.sw.channel_swap = num8(a, SETTING_AUDIO_SWAP_CH) != 0;

    audio_control_codec_detect(&a->audio, num8(a, SETTING_HIGH_FILTER));
    audio_coding_set_packet_ms(&a->coding, num8(a, SETTING_AUDIO_PACKET_SIZE));
    audio_sildet_set(&a->mixer.sildet, num8(a, SETTING_RTP_TX_MODE) == 2, SILDET_BOOT_THRESHOLD_DB);
    sayf2(a, LOG_TAG(LOG_AUDIO, LOG_DEBUG), "silence detector %lu, %lu dB", num8(a, SETTING_RTP_TX_MODE) == 2 ? 1ul : 0ul,
          SILDET_BOOT_THRESHOLD_DB);
    (void)audio_control_set_path_state(&a->audio, 8, 1);
    app_apply_audio_quality(a, num8(a, SETTING_AUDIO_Q));
    a->mixer.sw.stereo = num8(a, SETTING_AUDIO_DUAL_RX) != 0;
}

/* Ethernet diagnostics always go to the console (there is no debug flag). */
static void eth_console(void *ctx, const struct eth_event *ev)
{
    char line[64];

    eth_event_text(ev, line, sizeof line);
    say(ctx, NET_INFO, line);
}

/* One attempt, with the PHY reset pulse and the clock check. Takes about 0.2 s, at worst about 1.5 s. */
static bool start_ethernet(struct app *a)
{
    const struct platform_net_params *p = &a->net_params;
    const struct platform_net_hal *net = &a->hw->net;

    if (eth_phy_init(&a->eth, &a->hw->eth, p->mac, (enum eth_mode)p->eth_mode, a->hw_rev) != ETH_OK) {
        say(a, NET_ERROR, "ethernet phy init failed");
        return false;
    }
    eth_phy_set_event_sink(&a->eth, eth_console, a);
    if (!net->ref_clock_running(net->ctx)) {
        a->eth.start_status = ETH_ERR_NO_CLOCK;
        say(a, NET_ERROR, "ethernet reference clock not running");
        return false;
    }
    const enum eth_status started = eth_start(&a->eth);
    if (started != ETH_OK) {
        /* OpenRRC diagnostic (v2.95 stays silent here): status 1 invalid, 2 MDIO/PHY reset timeout, 3 no PHY, 4 no ref clock;
         * mdio 0x1rr = read of MII register rr timed out, 0x2rr = write. */
        sayf2(a, NET_ERROR, "ethernet start failed: status %lu, mdio 0x%03lx", (unsigned long)started,
              (unsigned long)a->eth.mdio_fail);
        return false;
    }
    a->eth_running = true;
    net->netif_configure(net->ctx, p);
    return true;
}

/* 1 s slot 2. Deviation: v2.95 starts Ethernet once, and a failed start leaves the unit without it until a restart. A call (over
 * Wi-Fi) postpones the attempt, which blocks the main loop. The watchdog was fed in slot 1. */
static void task_net_1s(void *ctx)
{
    struct app *a = ctx;

    if (a->eth_retry_wait_s != 0 && a->sip.state != SIP_STATE_IN_CALL && --a->eth_retry_wait_s == 0) {
        if (start_ethernet(a)) {
            say(a, NET_INFO, "ethernet started on a later attempt");
        } else {
            a->eth_retry_interval_s = a->eth_retry_interval_s > APP_ETH_RETRY_MAX_S / 2
                                          ? (uint8_t)APP_ETH_RETRY_MAX_S
                                          : (uint8_t)(a->eth_retry_interval_s * 2);
            a->eth_retry_wait_s = a->eth_retry_interval_s;
        }
    }
    run_service(&a->service[APP_SERVICE_NET_1S]);
}

/* main() step 19: network start. */
static void boot_network(struct app *a)
{
    struct platform_net_params *p = &a->net_params;
    const struct platform_net_hal *net = &a->hw->net;
    const unsigned supply = adc_supply_value(adc_read(&a->hw->adc, ADC_CHANNEL_SUPPLY));

    memcpy(p->mac, settings_mac(&a->settings), 6);
    settings_get_ipv4(&a->settings, SETTING_IP, p->ip);
    settings_get_ipv4(&a->settings, SETTING_NETMASK, p->netmask);
    settings_get_ipv4(&a->settings, SETTING_GATEWAY, p->gateway);
    settings_get_ipv4(&a->settings, SETTING_DNSSERVER, p->dns);
    p->dhcp = num8(a, SETTING_DHCP) != 0;
    p->eth_mode = num8(a, SETTING_ETH_T);
    p->ip_interface = num8(a, SETTING_IP_INTERFACE);

    net->stack_init(net->ctx, p);
    if (net->wifi_start != NULL)
        (void)net->wifi_start(net->ctx);   /* before the supply check: runs on USB power too */
    if (!net_info_power_allows_ethernet(supply)) {
        say(a, NET_INFO, "usb power: ethernet off");
        return;
    }
    if (!start_ethernet(a)) {
        a->eth_retry_interval_s = APP_ETH_RETRY_FIRST_S;
        a->eth_retry_wait_s = APP_ETH_RETRY_FIRST_S;
    }
}

static void boot_discovery(struct app *a)
{
    struct discovery_settings ds;
    const struct discovery_hal hal = {a, disc_broadcast, disc_store, disc_reboot};

    memset(&ds, 0, sizeof ds);
    ds.serial = settings_get_serial(&a->settings);
    memcpy(ds.ip, a->net_params.ip, 4);
    memcpy(ds.netmask, a->net_params.netmask, 4);
    memcpy(ds.gateway, a->net_params.gateway, 4);
    memcpy(ds.dns, a->net_params.dns, 4);
    ds.dhcp = a->net_params.dhcp ? 1 : 0;
    ds.web_port = num16(a, SETTING_HTTP_PORT);
    ds.control_panel = control_panel(a);
    discovery_init(&a->discovery, &ds, FIRMWARE_VERSION_TEXT, &hal);
    (void)a->hw->net.udp_open(a->hw->net.ctx, PLATFORM_SOCKET_DISCOVERY, DISCOVERY_PORT, 0);
}

static void boot_services(struct app *a)
{
    const struct platform_services_hal *sv = &a->hw->services;
    struct ext_io_hal eh = {a, ext_port2_byte1, ext_port2_byte0, ext_set_polarity, ext_clear,
                            ext_edge, ext_install, ext_irq, ext_send, app_log_hook};
    const uint8_t mode = num8(a, SETTING_MODE);
    uint8_t server[4];

    ext_io_init(&a->ext, &eh);
    a->ext.debug_level = a->debug_level;
    (void)ext_io_enable_line(&a->ext, EXT_IO_IN1, mode);
    (void)ext_io_enable_line(&a->ext, EXT_IO_IN2, mode);
    if (control_panel(a)) {
        (void)ext_io_enable_line(&a->ext, EXT_IO_IN0, mode);
        if (mode != 0 && mode != 11)
            app_keyer_apply_settings(a);
    }

    boot_audio(a);
    boot_network(a);
    memcpy(server, settings_sntp_server(&a->settings), 4);
    app_sntp_configure(&a->sntp, server, settings_sntp_zone_hours(&a->settings), SNTP_INTERVAL_MIN, SNTP_PERIOD_S);
    app_sip_boot(a);
    if (num8(a, SETTING_PING_ENABLE) != 0) {
        uint8_t ip[4];

        settings_get_ipv4(&a->settings, SETTING_PING_IP_ADDR, ip);
        app_ping_start(&a->ping, ip, num16(a, SETTING_PING_INTERVAL), num16(a, SETTING_PING_START_DELAY),
                       num8(a, SETTING_PING_FAIL_COUNT_REBOOT), num8(a, SETTING_PING_ENABLE));
    }
    sv->run(sv->ctx, APP_SERVICE_USB_INIT);
    app_keyer_boot_baudot(a);
    sv->usb_cdc_register_ports(sv->ctx);
    settings_clear_stun_server(&a->settings);
    boot_discovery(a);
}

static void boot_cw_pot(struct app *a)
{
    const struct cw_pot_hal hal = {a, cwp_read, cwp_profile, cwp_ticks, cwp_reset_ticks, cwp_leds, cwp_hold,
                                   cwp_clear_led, cwp_feed, cwp_store, cwp_reset, app_log_hook};

    (void)cw_pot_select_profile(&hal, control_panel(a), settings_get_use_cw_pot(&a->settings) != 0);
}

enum app_boot_result app_boot(struct app *a)
{
    const struct platform_system_hal *sys = &a->hw->system;

    sys->watchdog_start(sys->ctx, APP_WATCHDOG_BOOT_MS);
    boot_board(a);
    if (a->hw_rev == 0)
        say(a, SYS_ERROR, "unknown hardware revision");
    status_led_set(&a->led, STATUS_LED_STATUS,
                   adc_supply_value(adc_read(&a->hw->adc, ADC_CHANNEL_SUPPLY)) >= SUPPLY_EXTERNAL_MIN
                       ? APP_LED_EXTERNAL_POWER
                       : APP_LED_USB_POWER);
    status_led_set(&a->led, STATUS_LED_AUDIO, STATUS_LED_PATTERN_OFF);
    boot_settings(a);
    if (boot_factory_reset(a))
        return APP_BOOT_FACTORY_RESET_DONE;
    sys->console_attach(sys->ctx);
    apply_debug_level(a);
    app_serial_boot_functions(a);
    boot_banner(a);
    a->radio_data_port = num16(a, SETTING_CMD_PORT);
    a->rtp_audio_port = num16(a, SETTING_AUDIO_PORT);
    a->sip_local_port = num16(a, SETTING_SIP_PORT);
    app_serial_boot_uarts(a);
    boot_rtp(a);
    boot_radio(a);
    boot_services(a);
    boot_cw_pot(a);
    return APP_BOOT_OK;
}

/* ---- loop ---- */

/* The network state, printed on every link-up. Kept out of line: inlined, its report buffer would sit in app_poll's
 * frame on every main-loop pass instead of only during the print. */
__attribute__((noinline)) static void report_network(const struct app *a)
{
    char report[NETWORK_REPORT_MAX];

    if (a->hw->system.log != NULL && network_report_format(a, report, sizeof report))
        say_lines(a, report);
}

/* One pass of the main-loop step. */
void app_poll(struct app *a)
{
    const struct platform_hal *hw = a->hw;
    const bool up = hw->net.link_up(hw->net.ctx);

    if (up) {
        if (!a->link_up_seen) {
            a->link_up_seen = true;
            if (hw->net.local_address(hw->net.ctx, a->local_ip)) {
                memcpy(a->sip.cfg.id.ip, a->local_ip, 4);
                memcpy(a->discovery.settings.ip, a->local_ip, 4);
                if (hw->net.lease != NULL) {
                    struct platform_net_lease lease;
                    if (hw->net.lease(hw->net.ctx, &lease)) {
                        memcpy(a->discovery.settings.netmask, lease.netmask, 4);
                        memcpy(a->discovery.settings.gateway, lease.gateway, 4);
                        memcpy(a->discovery.settings.dns, lease.dns, 4);
                    }
                }
            }
            hw->services.run(hw->services.ctx, APP_SERVICE_LINK_EDGE);
            hw->services.run(hw->services.ctx, APP_SERVICE_MINUTE);
            report_network(a);
            if (num8(a, SETTING_IP_IDENTIFICATION) != 0) {
                char dotted[16];

                (void)fmt_snprintf(dotted, sizeof dotted, "%u.%u.%u.%u", a->local_ip[0], a->local_ip[1],
                               a->local_ip[2], a->local_ip[3]);
                cw_keyer_play_text(&a->keyer, dotted);
            }
        }
    } else {
        a->link_up_seen = false;
    }
    if (!a->hw_test_mode) {
        trace(a, APP_TRACE_RADIO_POLL);
        refresh_radio_env(a);
        if (a->radio.rc.mode.poll != NULL)
            a->radio.rc.mode.poll(&a->radio.rc);
        radioctrl_update_outputs(&a->radio.rc);
        app_serial_poll(a);
        trace(a, APP_TRACE_KEYER_POLL);
        hw->services.run(hw->services.ctx, APP_SERVICE_KEYER_POLL);
    }
    trace(a, APP_TRACE_NET_POLL);
    hw->net.poll(hw->net.ctx);
    a->rtp_env.call_active = a->sip.state == SIP_STATE_IN_CALL;
    call_history_note(&a->calls, a->rtp_env.call_active, a->sip.last_end, a->uptime_s);
    /* rtp_send's inputs: the PTT byte, the alternative-PTT flag, the silence flag
     * and, for its keep-alive log line, the debug level. */
    a->rtp_env.ptt_state = a->radio.rc.mute_flag;
    a->rtp_env.alt_ptt = hw->radio.fsk_active != NULL && hw->radio.fsk_active(hw->radio.ctx);
    a->rtp_env.rx_silent = a->mixer.sildet.silent;
    a->rtp_env.log_ptt = a->debug_level != 0;
    a->rtp_env.tx_inhibit = cw_keyer_rx_hold(&a->keyer);
    a->rtp_env.audio_off = a->options.audio_off || a->rtp_mute_override;
    trace(a, APP_TRACE_RTP_SEND);
    rtp_send(&a->rtp);
    scheduler_service(&a->sched);
    trace(a, APP_TRACE_USB_POLL);
    hw->services.run(hw->services.ctx, APP_SERVICE_USB_POLL);
    trace(a, APP_TRACE_WEB_POLL);
    hw->services.run(hw->services.ctx, APP_SERVICE_WEB_POLL);
}

void app_tick_1ms(struct app *a)
{
    /* TIMER2 interrupt: character timers of UART0 (COM1) and UART3 (COM2). */
    ++a->uptime_ms;
    timers_tick_1ms(&a->timers, &a->uart[UART_ID_0], &a->uart[UART_ID_3]);
    radio_modes_tick_1ms(&a->radio);
    scheduler_signal_tick(&a->sched);
}

void app_udp_rx(struct app *a, enum platform_socket socket, const uint8_t src_ip[4], uint16_t src_port,
                const uint8_t *data, size_t len)
{
    switch (socket) {
    case PLATFORM_SOCKET_SIP:
        app_sip_receive(a, src_ip, src_port, data, len);
        break;
    case PLATFORM_SOCKET_RTP:
        (void)rtp_receive(&a->rtp, src_ip, src_port, data, len);
        break;
    case PLATFORM_SOCKET_RADIO:
        radio_modes_udp_rx(&a->radio, data, len, src_ip, src_port);
        break;
    case PLATFORM_SOCKET_ANTENNA_SWITCH:
        radioctrl_switch_receive(&a->radio.rc, data, len, src_ip, src_port);
        break;
    case PLATFORM_SOCKET_DISCOVERY:
        (void)discovery_receive(&a->discovery, data, len, src_port);
        break;
    case PLATFORM_SOCKET_STUN:
        app_stun_receive(&a->stun, data, len);
        break;
    case PLATFORM_SOCKET_UDP_TEST_RECEIVE:
        app_udp_test_receive(&a->udp_test, data, len, src_port);
        break;
    case PLATFORM_SOCKET_SNTP:
        app_sntp_receive(&a->sntp, src_ip, data, len);
        break;
    case PLATFORM_SOCKET_PING:
        app_ping_receive(&a->ping, src_ip, data, len);
        break;
    case PLATFORM_SOCKET_UDP_TEST_SEND:
        break;
    case PLATFORM_SOCKET_COUNT:
        break;
    }
}

void app_uart_isr(struct app *a, enum uart_id id, uint8_t iir)
{
    if ((unsigned)id < UART_ID_COUNT)
        uart_port_isr(&a->uart[id], iir);
}

void app_run(struct app *a)
{
    if (app_boot(a) != APP_BOOT_OK)
        return;
    for (;;) {
        app_poll(a);
        app_poll(a);
    }
}
