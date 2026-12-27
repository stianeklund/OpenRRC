/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Composition root tests: a fake platform records every call the app makes into the hardware, boots,
 * runs scheduler ticks and the order of the init calls is checked. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "app/app_main.h"
#include "../src/sip/sip_digest.h"
#include "test.h"

enum { LOG_MAX = 512, TAG_MAX = 40 };

struct fake {
    char log[LOG_MAX][TAG_MAX];
    unsigned n;
    unsigned svc[APP_SERVICE_COUNT];
    unsigned watchdog_feeds;
    bool panel;
    bool reset_pin_low;
    unsigned idle_calls;
    unsigned release_after_idle;
    bool link_up;
    bool phy_present;        /* MII ID registers answer as a KSZ8081RNA */
    uint32_t mii_reg;
    unsigned ref_checks;
    uint32_t raw_supply;
    uint32_t raw_hw_rev;    /* ADC channel 5; 0 = the default revision 4 reading */
    bool cts_p209, cts_p428;
    struct app *app;
    uint8_t udp_open_log[PLATFORM_SOCKET_COUNT];
    unsigned led_drives;
    unsigned link_reports;      /* "mac     :" blocks printed through system.log */
    unsigned sip_sent;
    uint8_t program_mode;       /* stored program mode override, 0 = the defaults' mode */
    uint8_t com2_mode;          /* stored COM2 mode override, 0 = the defaults' value */
    uint8_t in0_mode;           /* stored "IN0 mode" override, 0 = the defaults' value */
    uint8_t fio2pin1;           /* FIO2PIN1: bit 2 = IN0 contact (high = open) */
    bool sense_p325;            /* P3.25 level read through the radio gpio hal */
    char trace_lines[256];      /* COMx trace lines printed through system.log since the last clear */
    char mode_line[64];         /* last "Program mode:" banner line printed through system.log */
    char trace_line[80];        /* "reset trace:" banner line */
    uint16_t traced[8];         /* last trace points the loop recorded */
    unsigned trace_count;
    char reset_line[48];        /* "reset" line of the boot system report */
    int report_first;           /* log order: the system report's "product" line before the "HW-device" line */
    unsigned log_lines;
    uint8_t stored_volume[2];   /* settings image bytes 0x1c (speaker) and 0x1d (microphone) */
    bool keyer_on;              /* stored keyer block: enable, 20 wpm, OUT0 = key line */
    uint8_t pin_writes[RC_PIN_COUNT];
    bool pin_level[RC_PIN_COUNT];
    unsigned pin_lows[RC_PIN_COUNT]; /* times the pin was written low */
    unsigned tone_starts;       /* audio_control_hal.tone_start calls (voice 0) */
    unsigned tone_releases;
    uint16_t tone_hz;
    bool pulse_trace_on;
    char last_sip[1024];        /* last datagram sent on the SIP socket */
    char diag_line[80];
    char timeout_lines[160];    /* "... timeout, state error" lines, '|' separated */
    bool fsk;                   /* radio hal fsk_active */
    bool poll_ticks;            /* n_poll also runs one 1 ms tick (time passes while a wait runs the main loop) */
    unsigned polls;
    const char *nested_sip;     /* n_poll delivers this SIP datagram once, from 10.0.0.66 */
    unsigned tx_at_poll;        /* n_poll delivers a CAT "TX;" datagram from 10.0.0.9 at this poll count; 0 = never */
    bool dns_done;
    uint8_t key_events[64][9];  /* timed key event datagrams sent on the radio control socket (type byte + 8 bytes) */
    unsigned key_event_count;
};

static void note(struct fake *f, const char *fmt, unsigned v)
{
    if (f->n < LOG_MAX)
        (void)snprintf(f->log[f->n++], TAG_MAX, fmt, v);
}

/* ---- system ---- */
static void s_wdt(void *c, uint32_t ms) { note(c, "wdt:%u", ms); }
static void s_feed(void *c) { ((struct fake *)c)->watchdog_feeds++; }
static void s_reset(void *c, uint32_t d, uint8_t r) { note(c, "reset_after:%u", d * 10u + r); }
static void s_clocks(void *c) { note(c, "clocks%.0u", 0); }
static void s_pins(void *c, enum platform_pin_stage st, uint8_t rev) { (void)rev; note(c, "pins:%u", (unsigned)st); }
static bool s_keyer(void *c) { note(c, "keyer_pin%.0u", 0); return false; }
static bool s_rst_pin(void *c) { return ((struct fake *)c)->reset_pin_low; }
static bool s_strap(void *c) { (void)c; return false; }
static void s_rtc(void *c) { note(c, "rtc%.0u", 0); }
static bool s_timer(void *c) { note(c, "tick_timer%.0u", 0); return true; }
static uint32_t s_rsid(void *c) { (void)c; return 0xf; }
static void s_sysinfo(void *c, struct system_info_data *out)
{
    (void)c;
    memset(out, 0, sizeof *out);
    out->hw_revision = 8;
    out->sw_major = 2;
    out->sw_minor = 95;
    out->compiler = "4.6.2";
    out->build_stamp = "May  4 2019 08:32:26";
    out->reset_source = 0;   /* live RSID after the clear: the banner must show the value taken before it */
    out->wdt_mode = 3;
}
static void s_board(void *c, uint8_t rev) { (void)rev; note(c, "board_output%.0u", 0); }
static void s_ioexp(void *c) { note(c, "io_expander%.0u", 0); }
static void s_console(void *c) { note(c, "console%.0u", 0); }
static void s_log(void *c, const char *line)
{
    struct fake *f = c;

    ++f->log_lines;
    /* app_log lines: "[ssss.mmm] sub    level  text"; the checks below look at the text. COM traces have no prefix. */
    if (line[0] == '[' && strlen(line) >= LOG_LINE_PREFIX && line[10] == ']' && line[11] == ' ')
        line += LOG_LINE_PREFIX;
    if (strcmp(line, "unknown hardware revision") == 0)
        note(c, "hw_version_error%.0u", 0);
    if (strstr(line, " timeout, state error") != NULL) {
        (void)strncat(f->timeout_lines, line, sizeof f->timeout_lines - strlen(f->timeout_lines) - 2);
        (void)strcat(f->timeout_lines, "|");
    }
    if (strncmp(line, "product      ", 13) == 0 && f->report_first == 0)
        f->report_first = 1;
    if (strstr(line, ", hw device ") != NULL && f->report_first == 0)
        f->report_first = -1;
    if (strncmp(line, "reset        ", 13) == 0)
        (void)snprintf(f->reset_line, sizeof f->reset_line, "%s", line);
    if (strncmp(line, "reset trace: ", 13) == 0)
        (void)snprintf(f->trace_line, sizeof f->trace_line, "%s", line);
    if (strncmp(line, "mode ", 5) == 0)
        (void)snprintf(f->mode_line, sizeof f->mode_line, "%s", line);
    if (strncmp(line, "X0=", 3) == 0)
        (void)snprintf(f->diag_line, sizeof f->diag_line, "%s", line);
    if (strncmp(line, "COM", 3) == 0 || strncmp(line, "[", 1) == 0)
        (void)strncat(f->trace_lines, line, sizeof f->trace_lines - strlen(f->trace_lines) - 1);
    if (strcmp(line, "ip      : 10.0.0.7") == 0)
        ++f->link_reports;
}

static void s_idle(void *c)
{
    struct fake *f = c;

    ++f->idle_calls;
    if (f->reset_pin_low && f->idle_calls >= f->release_after_idle)
        f->reset_pin_low = false;
    app_tick_1ms(f->app);
}

/* ---- store ---- */
static bool st_load(void *c, struct settings *out)
{
    struct fake *f = c;
    struct settings_default_params p = {f->panel ? SETTINGS_UNIT_PANEL : SETTINGS_UNIT_RADIO, 4, 4, false};

    note(f, "settings_load%.0u", 0);
    memset(out, 0, sizeof *out);
    settings_set_defaults(out, &p);
    if (f->program_mode != 0)
        out->raw[0x142] = f->program_mode;
    if (f->com2_mode != 0)
        out->raw[0x273] = f->com2_mode;
    if (f->in0_mode != 0)
        out->raw[0x284] = f->in0_mode;
    if (f->keyer_on) {
        out->raw[0x246] = 1;     /* enable */
        out->raw[0x247] = 20;    /* speed wpm */
        out->raw[0x287] = 1;     /* OUT0 mode: keyer */
    }
    out->raw[settings_off_default_spk_volume] = f->stored_volume[0];
    out->raw[settings_off_default_mic_volume] = f->stored_volume[1];
    settings_seal(out, true);
    return true;
}
static bool st_save(void *c, const struct settings *s) { (void)c; (void)s; return true; }
static void st_factory(void *c, uint8_t dev, uint8_t mode) { note(c, "factory_reset:%u", dev * 100u + mode); }

/* ---- serial ---- */
static void se_program(void *c, enum uart_id id, const struct uart_open_plan *p) { (void)p; note(c, "uart_program:%u", (unsigned)id); }
static void se_txd(void *c, bool on) { (void)c; (void)on; }
static void se_nop(void *c) { (void)c; }

static uint8_t u_lsr(void *c) { (void)c; return 0; }
static uint8_t u_rbr(void *c) { (void)c; return 0; }
static void u_thr(void *c, uint8_t b) { (void)c; (void)b; }
static void u_ier(void *c, uint8_t b) { (void)c; (void)b; }

/* ---- flash, adc ---- */
static bool fl_bus(void *c) { note(c, "flash_bus%.0u", 0); return true; }
static void fl_sel(void *c, bool a) { (void)c; (void)a; }
static void fl_xchg(void *c, uint8_t *b, size_t n) { (void)c; memset(b, 0, n); }

static void ad_or(void *c, uint32_t b) { (void)c; (void)b; }
static uint32_t ad_dr(void *c, unsigned ch)
{
    const struct fake *f = c;
    const uint32_t raw_rev = f->raw_hw_rev != 0 ? f->raw_hw_rev : 0x100u;   /* default: revision 4 */
    uint32_t raw = ch == ADC_CHANNEL_HW_REV ? raw_rev : ch == ADC_CHANNEL_SUPPLY ? f->raw_supply : 0u;

    return raw << ADC_DR_RESULT_SHIFT;
}
static uint32_t ad_stat(void *c) { (void)c; return ADC_STAT_DONE5; }

/* ---- ext io, led ---- */
static uint8_t x_p2(void *c) { return ((struct fake *)c)->fio2pin1; }
static void x_setpol(void *c, unsigned n, bool r) { (void)c; (void)n; (void)r; }
static void x_clear(void *c, unsigned n) { (void)c; (void)n; }
static bool x_install(void *c, unsigned n) { (void)c; (void)n; return true; }
static void x_irq(void *c, unsigned n, bool e) { (void)c; (void)n; (void)e; }
static void led_drive(void *c, enum status_led_channel ch, bool on) { (void)ch; (void)on; ((struct fake *)c)->led_drives++; }

/* ---- net ---- */
static void n_stack(void *c, const struct platform_net_params *p) { (void)p; note(c, "stack_init%.0u", 0); }
static bool n_ref(void *c) { ++((struct fake *)c)->ref_checks; return true; }
static bool n_wifi(void *c) { note(c, "wifi_start%.0u", 0); return false; }
static void n_conf(void *c, const struct platform_net_params *p) { (void)p; note(c, "netif_configure%.0u", 0); }
static bool n_up(void *c) { return ((struct fake *)c)->link_up; }
static bool n_addr(void *c, uint8_t ip[4]) { (void)c; ip[0] = 10; ip[1] = 0; ip[2] = 0; ip[3] = 7; return true; }
static void cat_tx_from_caller(struct app *a)
{
    static const uint8_t peer[4] = {10, 0, 0, 9};
    static const uint8_t tx[] = {0, 'T', 'X', ';'};

    app_udp_rx(a, PLATFORM_SOCKET_RADIO, peer, 13002, tx, sizeof tx);
}
static void n_poll(void *c)
{
    struct fake *f = c;

    ++f->polls;
    if (f->poll_ticks)
        app_tick_1ms(f->app);
    if (f->nested_sip != NULL) {
        static const uint8_t other[4] = {10, 0, 0, 66};
        const char *m = f->nested_sip;

        f->nested_sip = NULL;
        app_udp_rx(f->app, PLATFORM_SOCKET_SIP, other, 13000, (const uint8_t *)m, strlen(m));
    }
    if (f->tx_at_poll != 0 && f->polls == f->tx_at_poll)
        cat_tx_from_caller(f->app);
}
static bool n_dns_idle(void *c) { return ((struct fake *)c)->dns_done; }
static bool n_dns_lookup(void *c, const char *h, uint8_t ip[4]) { (void)c; (void)h; (void)ip; return false; }
static bool n_open(void *c, enum platform_socket s, uint16_t port, uint8_t tos)
{
    (void)tos; (void)port;
    note(c, "udp_open:%u", (unsigned)s);
    return true;
}
static void n_close(void *c, enum platform_socket s) { (void)c; (void)s; }
static bool n_send(void *c, enum platform_socket s, const uint8_t ip[4], uint16_t port, const uint8_t *d, size_t n)
{
    (void)ip; (void)port; (void)d; (void)n;
    if (s == PLATFORM_SOCKET_RADIO && n == 9 && d[0] == RC_MSG_TIMED_A) {
        struct fake *f = c;

        if (f->key_event_count < sizeof f->key_events / sizeof f->key_events[0])
            memcpy(f->key_events[f->key_event_count++], d, 9);
    }
    if (s == PLATFORM_SOCKET_SIP) {
        struct fake *f = c;

        f->sip_sent++;
        (void)snprintf(f->last_sip, sizeof f->last_sip, "%.*s", (int)n, (const char *)d);
    }
    return true;
}
static bool n_bcast(void *c, enum platform_socket s, const uint8_t *d, size_t n, uint16_t p) { (void)c; (void)s; (void)d; (void)n; (void)p; return true; }
static void n_dnsreq(void *c, const char *h) { (void)c; (void)h; }
static bool n_dnsres(void *c, uint8_t ip[4]) { (void)c; (void)ip; return false; }

/* ---- ethernet: registers read as zero, so the PHY start-up finds no PHY unless phy_present is set ---- */
static uint32_t e_rd(void *c, enum eth_reg r)
{
    const struct fake *f = c;

    if (r != ETH_REG_MRDD || !f->phy_present)
        return 0;
    return f->mii_reg == 2 ? 0x0022u : f->mii_reg == 3 ? 0x1560u : 0u;
}
static void e_wr(void *c, enum eth_reg r, uint32_t v)
{
    if (r == ETH_REG_MADR)
        ((struct fake *)c)->mii_reg = v;
}
static uint32_t e_m32(void *c, uint32_t a) { (void)c; (void)a; return 0; }
static void e_w32(void *c, uint32_t a, uint32_t v) { (void)c; (void)a; (void)v; }
static void e_mr(void *c, uint32_t a, uint8_t *d, size_t n) { (void)c; (void)a; memset(d, 0, n); }
static void e_mw(void *c, uint32_t a, const uint8_t *d, size_t n) { (void)c; (void)a; (void)d; (void)n; }
static bool e_clk(void *c) { (void)c; return true; }
static void e_rst_led(void *c, bool on) { (void)c; (void)on; }
static void e_loops(void *c, uint32_t n) { (void)c; (void)n; }

/* ---- gpio, audio, radio ---- */
static void g_write(void *c, enum radioctrl_pin p, bool v)
{
    struct fake *f = c;

    if ((unsigned)p < RC_PIN_COUNT) {
        ++f->pin_writes[p];
        f->pin_level[p] = v;
        f->pin_lows[p] += v ? 0u : 1u;
    }
}
static bool g_read(void *c, enum radioctrl_pin p) { return p == RC_PIN_SENSE_P325 && ((struct fake *)c)->sense_p325; }
static bool g_rdx(void *c, enum radio_modes_pin p)
{
    const struct fake *f = c;
    return (p == RADIO_MODES_PIN_P209 && f->cts_p209) || (p == RADIO_MODES_PIN_P428 && f->cts_p428);
}
static void g_wrx(void *c, enum radio_modes_pin p, bool v) { (void)c; (void)p; (void)v; }

static void a_log(void *c, uint8_t tag, const char *t) {
    (void)tag; (void)c; (void)t; }
static void a_codec(void *c, enum audio_codec_type t) { note(c, "codec_init:%u", (unsigned)t); }
static void a_codec_pd(void *c, enum audio_codec_type t) { (void)c; (void)t; }
static void a_rate(void *c, enum audio_codec_type t, uint16_t hz) { (void)c; (void)t; (void)hz; }
static void a_hp(void *c, enum audio_codec_type t, uint8_t v) { (void)c; (void)t; (void)v; }
static void a_bypass(void *c, enum audio_codec_type t, bool on) { (void)c; (void)t; (void)on; }
static void a_tone(void *c, unsigned v, const struct audio_tone_note *n, unsigned k)
{
    struct fake *f = c;

    (void)k;
    if (v == 0) {
        ++f->tone_starts;
        f->tone_hz = n->freq_hz;
    }
}
static void a_tone_release(void *c, unsigned v, uint16_t ms) { (void)ms; if (v == 0) ++((struct fake *)c)->tone_releases; }
static void a_tone_stop(void *c, unsigned v) { (void)c; (void)v; }
static bool a_tone_playing(void *c, unsigned v) { (void)c; (void)v; return false; }
static int32_t m_play(void *c) { (void)c; return 0; }
static void m_rec(void *c, int32_t s) { (void)c; (void)s; }
static void m_tones(void *c, struct audio_tone_mix *o) { (void)c; memset(o, 0, sizeof *o); }
static bool i_pending(void *c) { (void)c; return false; }
static uint32_t i_read(void *c) { (void)c; return 0; }
static void i_write(void *c, uint32_t w) { (void)c; (void)w; }
static void i_end(void *c) { (void)c; }
static bool i_step(void *c, enum i2s_hw_step s) { (void)c; (void)s; return true; }
static void sp_mute(void *c, bool m) { (void)c; (void)m; }

static void sv_run(void *c, enum app_service s)
{
    struct fake *f = c;

    f->svc[s]++;
    if (s == APP_SERVICE_USB_INIT)
        note(f, "usb_init%.0u", 0);
}
static void sv_cdc(void *c) { note(c, "usb_cdc%.0u", 0); }
static uint8_t sv_stored(void *c, bool *valid) { (void)c; *valid = true; return 0; }
static void sv_store(void *c, uint8_t p) { (void)c; (void)p; }
static void sv_leds(void *c, uint8_t p) { (void)c; (void)p; }

static bool r_ptt(void *c) { (void)c; return false; }
static bool r_fsk(void *c) { return ((struct fake *)c)->fsk; }
static void r_pulse(void *c, const uint8_t *s, size_t n, uint8_t e) { (void)c; (void)s; (void)n; (void)e; }
static void r_pulse_ptt(void *c, bool on) { (void)c; (void)on; }
static void r_pulse_trace(void *c, bool on, void (*print)(void *, const char *), void *pc)
{
    (void)print; (void)pc;
    ((struct fake *)c)->pulse_trace_on = on;
}
static bool r_take(void *c, const uint8_t **d, size_t *n) { (void)c; (void)d; (void)n; return false; }
static void r_take_clear(void *c) { (void)c; }

static void build_hal(struct platform_hal *h, struct fake *f)
{
    memset(h, 0, sizeof *h);
    h->system = (struct platform_system_hal){f, s_wdt, s_feed, s_reset, s_clocks, s_pins, s_keyer, s_rst_pin, s_strap,
                                             s_rtc, s_timer, s_rsid, s_board, s_ioexp, s_idle, s_console, s_log, NULL, NULL, NULL, s_sysinfo, NULL, NULL, NULL};
    h->store = (struct platform_store_hal){f, st_load, st_save, NULL, st_factory, NULL, NULL};
    h->serial = (struct platform_serial_hal){f, se_program, se_txd, se_nop, se_nop, se_nop};
    for (unsigned i = 0; i < UART_ID_COUNT; ++i)
        h->uart[i] = (struct uart_hal){f, u_lsr, u_rbr, u_thr, u_ier, u_ier, NULL, NULL, NULL, NULL, NULL};
    h->flash = (struct spi_flash_hal){f, fl_bus, fl_sel, fl_xchg, NULL, NULL};
    h->adc = (struct adc_hal){f, ad_or, ad_or, ad_or, ad_or, ad_dr, ad_stat};
    h->ext_io = (struct ext_io_hal){f, x_p2, x_p2, x_setpol, x_clear, x_setpol, x_install, x_irq, NULL, NULL};
    h->ext_io.configure_edge = (void (*)(void *, unsigned, bool))x_setpol;
    h->led = (struct status_led_hal){f, led_drive};
    h->eth = (struct eth_hal){f, e_rd, e_wr, e_m32, e_w32, e_mr, e_mw, e_clk, e_rst_led, e_loops};
    h->net = (struct platform_net_hal){f, n_stack, n_ref, n_conf, n_up, n_addr, n_poll, n_open, n_close, n_send,
                                       n_bcast, n_dnsreq, n_dnsres, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
                                       n_wifi};
    h->gpio = (struct platform_gpio_hal){f, g_write, g_read, g_rdx, g_wrx, se_nop, NULL};
    h->audio.ctx = f;
    h->audio.control = (struct audio_control_hal){f, a_log, a_codec, a_codec_pd, a_rate, a_hp, a_bypass, a_tone,
                                                  a_tone_stop, a_tone_playing, a_tone_release};
    h->audio.mixer = (struct audio_mixer_hal){f, m_play, m_rec, m_tones, a_log};
    h->audio.i2s = (struct i2s_audio_hal){f, i_pending, i_read, i_write, i_end, i_step};
    h->audio.speaker_mute = sp_mute;
    h->services = (struct platform_services_hal){f, sv_run, sv_cdc, sv_stored, sv_store, sv_leds};
    h->radio = (struct platform_radio_hal){f, r_ptt, r_fsk, r_ptt, r_pulse, r_pulse_ptt, se_nop, r_pulse_trace, r_take,
                                           r_take_clear};
}

static struct app app_instance;
static struct platform_hal hal_instance;

static void start(struct fake *f, bool panel)
{
    memset(f, 0, sizeof *f);
    f->panel = panel;
    f->raw_supply = 100;   /* USB power: the Ethernet start is skipped */
    f->app = &app_instance;
    build_hal(&hal_instance, f);
    app_init(&app_instance, &hal_instance);
}

static int find_from(const struct fake *f, unsigned from, const char *tag)
{
    for (unsigned i = from; i < f->n; ++i)
        if (strcmp(f->log[i], tag) == 0)
            return (int)i;
    return -1;
}

/* Every tag must appear, each after the previous one. */
static void expect_order(const struct fake *f, const char *const *tags, unsigned count)
{
    unsigned pos = 0;

    for (unsigned i = 0; i < count; ++i) {
        const int at = find_from(f, pos, tags[i]);

        if (at < 0) {
            ++test_failures;
            fprintf(stderr, "%s:%d: init call \"%s\" missing or out of order\n", __FILE__, __LINE__, tags[i]);
            return;
        }
        pos = (unsigned)at + 1;
    }
}

static void boot_order_radio_and_panel(void)
{
    static const char *const radio_order[] = {
        "wdt:5000", "clocks", "pins:0", "keyer_pin", "pins:1", "rtc", "tick_timer", "uart_program:0", "flash_bus",
        "board_output", "console", "io_expander", "settings_load", "console", "uart_program:2", "uart_program:3",
        "stack_init", "wifi_start", "udp_open:0", "usb_init", "usb_cdc", "udp_open:4"};
    struct fake f;

    for (int panel = 0; panel < 2; ++panel) {
        start(&f, panel != 0);
        CHECK_EQ_INT(APP_BOOT_OK, app_boot(&app_instance));
        if (panel == 0)
            expect_order(&f, radio_order, sizeof radio_order / sizeof radio_order[0]);
        CHECK_EQ_INT(4, app_instance.hw_rev);
        CHECK_EQ_INT(panel, app_instance.radio.rc.cfg.control_panel);
    }
}

/* Board revision branches of the boot on early boards: revision 0 (ADC reading above 1020) prints "hardware version error" and
 * keeps booting; revisions <= 3 do not open UART3 (COM2); COM1 CTS is P2.9 up to revision 2 and P4.28 from 3. */
static void boot_branches_of_early_boards(void)
{
    static const struct {
        uint32_t raw;
        uint8_t rev;
        bool error_line, com2_opened, cts_on_p209;
    } cases[] = {
        {1021, 0, true, false, true}, {0x60, 2, false, false, true}, {0xa0, 3, false, false, false},
        {0xf0, 4, false, true, false}, {0x120, 5, false, true, false}, {0x1c0, 8, false, true, false},
    };
    struct fake f;

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        start(&f, false);
        f.raw_hw_rev = cases[i].raw;
        CHECK_EQ_INT(APP_BOOT_OK, app_boot(&app_instance));
        CHECK_EQ_INT(cases[i].rev, app_instance.hw_rev);
        CHECK_EQ_INT(cases[i].error_line, find_from(&f, 0, "hw_version_error") >= 0);
        CHECK_EQ_INT(cases[i].com2_opened, find_from(&f, 0, "uart_program:3") >= 0);
        const struct com_poll_hal *cp = app_instance.com_pollers.hal;
        f.cts_p209 = true;
        f.cts_p428 = false;
        CHECK_EQ_INT(cases[i].cts_on_p209, cp->cts_input(app_instance.com_pollers.ctx));
        f.cts_p209 = false;
        f.cts_p428 = true;
        CHECK_EQ_INT(!cases[i].cts_on_p209, cp->cts_input(app_instance.com_pollers.ctx));
    }
}

/* The IDLE volumes are read from the settings image
 * (offsets 0x1c / 0x1d) every time; the application used to hand the audio module zeros. */
static void audio_default_volumes_come_from_the_settings_image(void)
{
    struct fake f;

    start(&f, true);
    f.stored_volume[0] = 5;
    f.stored_volume[1] = 2;
    (void)app_boot(&app_instance);
    CHECK_EQ_INT(5, app_instance.audio.settings.default_spk_volume);
    (void)audio_control_set_path_state(&app_instance.audio, AUDIO_PATH_IDLE, 0);
    CHECK_EQ_INT(2, app_instance.audio.mic_index);
}

static void controller_rtp_mute_does_not_change_options(void)
{
    struct fake f;
    start(&f, true);
    f.program_mode = 20;
    CHECK_EQ_INT(APP_BOOT_OK, app_boot(&app_instance));
    struct modes_d_hal *h = &app_instance.radio.m.d.hal;
    CHECK(h->rtp_mute != NULL);
    CHECK_EQ_INT(0, h->rtp_mute(h->ctx, -1));
    CHECK_EQ_INT(3, h->rtp_mute(h->ctx, 1));
    CHECK(app_instance.rtp_env.audio_off);
    CHECK(!app_audio_off_get(&app_instance));
    app_audio_off_set(&app_instance, true);
    CHECK_EQ_INT(2, h->rtp_mute(h->ctx, 0));
    CHECK(app_instance.rtp_env.audio_off);
    app_audio_off_set(&app_instance, false);
    CHECK(!app_instance.rtp_env.audio_off);
    CHECK_EQ_INT(0, h->rtp_mute(h->ctx, -1));
    (void)h->rtp_mute(h->ctx, 1);
    app_audio_off_set(&app_instance, false);
    CHECK(app_instance.rtp_env.audio_off);
    start(&f, true);
    CHECK(!app_instance.rtp_mute_override);
}

static void boot_leds_and_banner_state(void)
{
    struct fake f;

    start(&f, false);
    (void)app_boot(&app_instance);
    CHECK_EQ_INT(APP_LED_USB_POWER, status_led_get(&app_instance.led, STATUS_LED_STATUS));
    CHECK_EQ_INT(0, status_led_get(&app_instance.led, STATUS_LED_AUDIO));
    CHECK_EQ_INT(0, app_instance.sip_own_host[0]);
    CHECK(app_instance.settings_valid);
    CHECK_EQ_INT(0, app_instance.settings.raw[0x23]);
}

/* The boot line names the program mode; mode 19 has its name too (the v2.95 banner printed "Unknown(19)": the console is internal). */
static void banner_program_mode_text(void)
{
    struct fake f;

    start(&f, false);
    f.program_mode = 18;
    (void)app_boot(&app_instance);
    CHECK_EQ_STR("mode 18 - Kenwood TS-590 twin, pid 0", f.mode_line);
    start(&f, false);
    f.program_mode = 19;
    (void)app_boot(&app_instance);
    CHECK_EQ_STR("mode 19 - IC-8100, pid 0", f.mode_line);
}

/* A bench boot log on COM1: the banner opens with the system report, whose "Reset source" is RSID as it was before
 * the boot cleared it (4 after a watchdog reset), then come the HW-device lines. */
static void banner_opens_with_system_report(void)
{
    struct fake f;

    start(&f, false);
    (void)app_boot(&app_instance);
    CHECK_EQ_STR("reset        source f, watchdog mode 3", f.reset_line);
    CHECK_EQ_INT(1, f.report_first);
}

/* OpenRRC reset trace: the banner reports what the previous run left; the loop records its steps. */
static bool s_reset_trace(void *c, uint16_t *where, uint32_t *kind, uint32_t *pc)
{
    (void)c;
    *where = 0x0403;
    *kind = 4;
    *pc = 0x00012348;
    return true;
}
static void s_trace(void *c, uint16_t where)
{
    struct fake *f = c;
    f->traced[f->trace_count++ % 8] = where;
}

static void banner_reports_the_reset_trace(void)
{
    struct fake f;

    start(&f, false);
    hal_instance.system.reset_trace = s_reset_trace;
    hal_instance.system.trace = s_trace;
    app_instance.sched.trace = s_trace;
    app_instance.sched.trace_ctx = &f;
    (void)app_boot(&app_instance);
    CHECK_EQ_STR("reset trace: last step 0403, abort 4 at 00012348", f.trace_line);
    f.trace_count = 0;
    app_poll(&app_instance);
    CHECK(f.trace_count >= 3);
    bool net = false, usb = false;
    for (unsigned i = 0; i < f.trace_count && i < 8; ++i) {
        net |= f.traced[i] == APP_TRACE_NET_POLL;
        usb |= f.traced[i] == APP_TRACE_USB_POLL;
    }
    CHECK(net && usb);
}

/* OpenRRC loop timing: each trace point closes the step before it. The fake platform hook lets 7 ms pass in the network
 * poll; the scheduler's tasks pass through the same timing. */
static void s_trace_slow_net(void *c, uint16_t where)
{
    (void)c;
    if (where == APP_TRACE_NET_POLL)
        app_instance.uptime_ms += 7;
    else if (where == APP_TRACE_USB_POLL)
        app_instance.uptime_ms += 1;
}

static void loop_timing_names_the_slow_step(void)
{
    struct fake f;

    start(&f, false);
    (void)app_boot(&app_instance);
    hal_instance.system.trace = s_trace_slow_net;
    app_instance.uptime_ms = 5000;
    loop_timing_reset(&app_instance.loop);
    app_poll(&app_instance);
    app_poll(&app_instance);
    CHECK_EQ_INT(7, app_instance.loop.step_max_ms);
    CHECK_EQ_INT(APP_TRACE_NET_POLL, app_instance.loop.step_max_where);
    CHECK_EQ_INT(8, app_instance.loop.pop_gap_max_ms);   /* a whole pass: the 7 ms step and 1 ms in USB */
    CHECK(app_instance.sched.trace_ctx == &app_instance);
}

/* Without the hook the banner has no trace line. */
static void banner_without_reset_trace(void)
{
    struct fake f;

    start(&f, false);
    (void)app_boot(&app_instance);
    CHECK_EQ_STR("", f.trace_line);
}

/* Receive source of one UART: bytes the line status/receive data fakes hand out. */
struct rx_line {
    uint8_t data[8];
    unsigned len, pos;
    unsigned thr_bytes;
    unsigned usb_kicks;
};
static uint8_t rxl_lsr(void *c) { const struct rx_line *l = c; return l->pos < l->len ? 1 : 0; }
static uint8_t rxl_rbr(void *c) { struct rx_line *l = c; return l->pos < l->len ? l->data[l->pos++] : 0; }
static void rxl_thr(void *c, uint8_t b) { (void)b; ++((struct rx_line *)c)->thr_bytes; }
static void rxl_kick(void *c) { ++((struct rx_line *)c)->usb_kicks; }

static void attach_rx_line(struct uart_port *p, struct rx_line *l, const char *text)
{
    memset(l, 0, sizeof *l);
    l->len = (unsigned)strlen(text);
    memcpy(l->data, text, l->len);
    p->hal.ctx = l;
    p->hal.read_lsr = rxl_lsr;
    p->hal.read_rbr = rxl_rbr;
    p->hal.write_thr = rxl_thr;
    uart_port_isr(p, 0x04);                 /* receive data available: the ISR moves the bytes into the ring */
}

/* With COM2 mode 9 the COM0 read helper takes
 * UART3 bytes first and falls back to UART2; every other COM2 mode reads UART2 only. */
static void com0_read_serves_com2_in_mirror_mode(void)
{
    struct fake f;
    struct rx_line rx2, rx3;

    start(&f, false);
    f.com2_mode = 9;
    (void)app_boot(&app_instance);
    attach_rx_line(&app_instance.uart[UART_ID_2], &rx2, "ab");
    attach_rx_line(&app_instance.uart[UART_ID_3], &rx3, "XY");
    CHECK_EQ_INT('X', app_instance.radio.hal.com0_read(&app_instance));
    CHECK_EQ_INT('Y', app_instance.radio.hal.com0_read(&app_instance));
    CHECK_EQ_INT('a', app_instance.radio.hal.com0_read(&app_instance));
    CHECK_EQ_INT('b', app_instance.radio.hal.com0_read(&app_instance));
    CHECK_EQ_INT(-1, app_instance.radio.hal.com0_read(&app_instance));

    start(&f, false);
    f.com2_mode = 4;
    (void)app_boot(&app_instance);
    attach_rx_line(&app_instance.uart[UART_ID_2], &rx2, "ab");
    attach_rx_line(&app_instance.uart[UART_ID_3], &rx3, "XY");
    CHECK_EQ_INT('a', app_instance.radio.hal.com0_read(&app_instance));
}

static void radio_cat_writes_go_to_com2_in_mirror_mode(void)
{
    struct fake f;
    struct rx_line rx2, rx3;

    start(&f, false);
    f.com2_mode = 9;
    (void)app_boot(&app_instance);
    attach_rx_line(&app_instance.uart[UART_ID_2], &rx2, "");
    attach_rx_line(&app_instance.uart[UART_ID_3], &rx3, "");
    app_instance.radio.rc.hal.radio_tx_byte(&app_instance, 'F');
    CHECK(app_instance.uart[UART_ID_2].tx_count + rx2.thr_bytes == 1);
    CHECK(app_instance.uart[UART_ID_3].tx_count + rx3.thr_bytes == 1);

    start(&f, false);
    f.com2_mode = 4;
    (void)app_boot(&app_instance);
    attach_rx_line(&app_instance.uart[UART_ID_2], &rx2, "");
    attach_rx_line(&app_instance.uart[UART_ID_3], &rx3, "");
    app_instance.radio.rc.hal.radio_tx_byte(&app_instance, 'F');
    CHECK(app_instance.uart[UART_ID_2].tx_count + rx2.thr_bytes == 1);
    CHECK(app_instance.uart[UART_ID_3].tx_count + rx3.thr_bytes == 0);
}

/* A radio CAT write is bracketed: on a control panel whose COM0 is a USB comport the USB transmit kick is
 * held during the write and given once at the end; with COM2 mode 9 the mirrored COM2 is held first. The bracket is
 * pure software, so it must work without any platform hook (the LPC2387 port had none and would have jumped to 0). */
static void usb_link_for(struct uart_port *p, struct rx_line *l)
{
    attach_rx_line(p, l, "");
    p->hal.usb_kick = rxl_kick;
    p->control_panel = true;
    p->usb_flag = true;
}

static void radio_write_holds_the_usb_kick(void)
{
    struct fake f;
    struct rx_line rx2, rx3;

    start(&f, false);
    f.com2_mode = 9;
    (void)app_boot(&app_instance);
    usb_link_for(&app_instance.uart[UART_ID_2], &rx2);
    usb_link_for(&app_instance.uart[UART_ID_3], &rx3);
    app_instance.radio.rc.hal.radio_tx_begin(&app_instance);
    CHECK(app_instance.uart[UART_ID_2].usb_hold);
    CHECK(app_instance.uart[UART_ID_3].usb_hold);
    for (int i = 0; i < 3; ++i)
        app_instance.radio.rc.hal.radio_tx_byte(&app_instance, (uint8_t)('A' + i));
    CHECK_EQ_INT(0, rx2.usb_kicks);
    CHECK_EQ_INT(0, rx3.usb_kicks);
    app_instance.radio.rc.hal.radio_tx_end(&app_instance);
    CHECK_EQ_INT(1, rx2.usb_kicks);
    CHECK_EQ_INT(1, rx3.usb_kicks);
    CHECK(!app_instance.uart[UART_ID_2].usb_hold);
    CHECK(!app_instance.uart[UART_ID_3].usb_hold);
    CHECK_EQ_INT(3, app_instance.uart[UART_ID_2].tx_count);

    start(&f, false);
    f.com2_mode = 4;                     /* COM2 is not a mirror: only COM0 is bracketed */
    (void)app_boot(&app_instance);
    usb_link_for(&app_instance.uart[UART_ID_2], &rx2);
    usb_link_for(&app_instance.uart[UART_ID_3], &rx3);
    app_instance.radio.rc.hal.radio_tx_begin(&app_instance);
    CHECK(app_instance.uart[UART_ID_2].usb_hold);
    CHECK(!app_instance.uart[UART_ID_3].usb_hold);
    app_instance.radio.rc.hal.radio_tx_end(&app_instance);
    CHECK_EQ_INT(1, rx2.usb_kicks);
    CHECK_EQ_INT(0, rx3.usb_kicks);
}

/* Without a USB link the bracket does nothing (hardware UART): no hold, no kick, and no platform call. */
static void radio_write_bracket_is_inert_on_hardware_uarts(void)
{
    struct fake f;
    struct rx_line rx2;

    start(&f, false);
    (void)app_boot(&app_instance);
    attach_rx_line(&app_instance.uart[UART_ID_2], &rx2, "");
    app_instance.uart[UART_ID_2].hal.usb_kick = rxl_kick;
    app_instance.radio.rc.hal.radio_tx_begin(&app_instance);
    CHECK(!app_instance.uart[UART_ID_2].usb_hold);
    app_instance.radio.rc.hal.radio_tx_end(&app_instance);
    CHECK_EQ_INT(0, rx2.usb_kicks);
}

/* The PTT request of the local radio side is assembled from the sense line, the IN0 contact and the "IN0 mode"
 * setting; the radio modes receive it through the app. */
static void ptt_request_follows_the_in0_mode_setting(void)
{
    struct fake f;

    start(&f, true);
    f.fio2pin1 = 0x04;                                      /* contact open */
    (void)app_boot(&app_instance);
    CHECK(!app_instance.radio.hal.ptt_input(&app_instance));
    f.sense_p325 = true;
    CHECK(app_instance.radio.hal.ptt_input(&app_instance));

    start(&f, true);
    f.in0_mode = 2;                                         /* PTT */
    f.fio2pin1 = 0x04;
    (void)app_boot(&app_instance);
    CHECK(!app_instance.radio.hal.ptt_input(&app_instance));
    f.fio2pin1 = 0;                                         /* contact closed */
    CHECK(app_instance.radio.hal.ptt_input(&app_instance));

    start(&f, true);
    f.in0_mode = 1;                                         /* Keyer: the contact is not a PTT input */
    (void)app_boot(&app_instance);
    CHECK(!app_instance.radio.hal.ptt_input(&app_instance));
}

static void external_power_led_pattern(void)
{
    struct fake f;

    start(&f, false);
    f.raw_supply = 900;
    (void)app_boot(&app_instance);
    CHECK_EQ_INT(APP_LED_EXTERNAL_POWER, status_led_get(&app_instance.led, STATUS_LED_STATUS));
}

static void scheduler_ticks(void)
{
    struct fake f;
    enum { TICKS = 2100 };

    start(&f, false);
    (void)app_boot(&app_instance);
    app_instance.sntp.client.pending_s = 5;       /* the 1 s slots 3 (SNTP) and 12 (ping) are served by the app itself */
    app_instance.ping.client.mode = PING_COUNT;
    app_instance.ping.client.countdown_s = 100;
    app_instance.ping.client.interval_s = 100;
    app_instance.ping.client.awaiting = false;
    for (unsigned i = 0; i < TICKS; ++i) {
        app_tick_1ms(&app_instance);
        app_poll(&app_instance);
    }
    CHECK_EQ_INT(TICKS, f.svc[APP_SERVICE_USB_SOF]);
    CHECK(f.svc[APP_SERVICE_CONSOLE] >= TICKS / 10 - 1 && f.svc[APP_SERVICE_CONSOLE] <= TICKS / 10);
    CHECK(f.svc[APP_SERVICE_DNS] >= TICKS / 100 - 1 && f.svc[APP_SERVICE_DNS] <= TICKS / 100);   /* groups lag the tick by one pass */
    CHECK_EQ_INT(3, app_instance.sntp.client.pending_s);
    CHECK_EQ_INT(98, app_instance.ping.client.countdown_s);
    CHECK_EQ_INT(2, f.watchdog_feeds);
    CHECK_EQ_INT(2, app_instance.uptime_s);
    CHECK_EQ_INT(TICKS, f.svc[APP_SERVICE_USB_POLL]);
    CHECK(f.led_drives > 0);
}

static void run_ms(unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        app_tick_1ms(&app_instance);
        app_poll(&app_instance);
    }
}

/* Ethernet that does not start at boot is tried again after 5, 10, 20, 40, 60, 60 ... s until it runs. */
static void failed_ethernet_start_is_retried(void)
{
    struct fake f;

    start(&f, false);                              /* USB power: off on purpose, no retry */
    (void)app_boot(&app_instance);
    run_ms(6100);
    CHECK_EQ_INT(0, f.ref_checks);
    CHECK_EQ_INT(0, app_instance.eth_retry_wait_s);

    start(&f, false);
    f.raw_supply = 900;
    (void)app_boot(&app_instance);
    CHECK(!app_instance.eth_running);
    CHECK_EQ_INT(ETH_ERR_NO_PHY, app_instance.eth.start_status);
    CHECK_EQ_INT(1, f.ref_checks);
    run_ms(4900);
    CHECK_EQ_INT(1, f.ref_checks);
    run_ms(200);
    CHECK_EQ_INT(2, f.ref_checks);
    CHECK_EQ_INT(10, app_instance.eth_retry_wait_s);
    static const uint8_t next_s[] = {20, 40, 60, 60};
    for (size_t i = 0; i < sizeof next_s; ++i) {
        app_instance.eth_retry_wait_s = 1;
        run_ms(1000);
        CHECK_EQ_INT(3 + i, f.ref_checks);
        CHECK_EQ_INT(next_s[i], app_instance.eth_retry_wait_s);
    }

    f.phy_present = true;
    app_instance.eth_retry_wait_s = 1;
    app_instance.sip.state = SIP_STATE_IN_CALL;    /* a call postpones the attempt */
    run_ms(2000);
    CHECK(!app_instance.eth_running);
    CHECK(find_from(&f, 0, "netif_configure") < 0);
    app_instance.sip.state = SIP_STATE_IDLE;
    run_ms(1000);
    CHECK(app_instance.eth_running);
    const int at = find_from(&f, 0, "netif_configure");
    CHECK(at >= 0);
    CHECK_EQ_INT(0, app_instance.eth_retry_wait_s);
    const unsigned checks = f.ref_checks;
    run_ms(3000);
    CHECK_EQ_INT(checks, f.ref_checks);
    CHECK(find_from(&f, (unsigned)at + 1, "netif_configure") < 0);
}

/* The keyer block is applied only at boot of a control panel in a mode other than 0 and 11; every other unit keeps the .data defaults. */
static void keyer_block_is_applied_only_on_a_panel_in_a_keyer_mode(void)
{
    struct fake f;

    start(&f, false);
    CHECK_EQ_INT(800, app_instance.keyer.cfg.sidetone_hz);   /* defaults before any boot */
    CHECK_EQ_INT(50, app_instance.keyer.cfg.key_delay_ms);
    CHECK_EQ_INT(CWK_IAMBIC_MODE_A, app_instance.keyer.cfg.iambic);

    f.keyer_on = true;
    (void)app_boot(&app_instance);
    CHECK(!cw_keyer_enabled(&app_instance.keyer));      /* a radio never applies the block */

    start(&f, true);
    f.keyer_on = true;
    f.program_mode = 11;
    (void)app_boot(&app_instance);
    CHECK(!cw_keyer_enabled(&app_instance.keyer));

    start(&f, true);
    f.keyer_on = true;
    (void)app_boot(&app_instance);
    CHECK(cw_keyer_enabled(&app_instance.keyer));
    CHECK_EQ_INT(20, app_instance.keyer.cfg.speed_wpm);
    CHECK_EQ_INT(1, app_instance.keyer.cfg.out_mode[0]);
}

/* The fields read at the point of use follow the settings; the 12 byte block does not. */
static void keyer_live_settings_follow_without_flushing_the_block(void)
{
    struct fake f;

    start(&f, true);
    f.keyer_on = true;
    (void)app_boot(&app_instance);
    app_instance.settings.raw[0x2a4] = 1;      /* kPttAsPtt */
    app_instance.settings.raw[0x2aa] = 0x2c;   /* keyerPttTailDelay 300 ms */
    app_instance.settings.raw[0x2ab] = 0x01;
    app_instance.settings.raw[0x246] = 0;      /* block: only applied at boot */
    app_instance.settings.raw[0x247] = 33;
    run_ms(1);
    CHECK(app_instance.keyer.cfg.ptt_as_ptt);
    CHECK_EQ_INT(300, app_instance.keyer.cfg.ptt_tail_ms);
    CHECK(app_instance.keyer.cfg.control_panel);
    CHECK(cw_keyer_enabled(&app_instance.keyer));
    CHECK_EQ_INT(20, app_instance.keyer.cfg.speed_wpm);
}

/* Paddle contact -> key line (OUT0 in keyer mode) and sidetone, driven by the 1 ms scheduler slot. */
static void keyer_paddle_keys_the_output_and_sidetone(void)
{
    struct fake f;

    start(&f, true);
    f.keyer_on = true;
    (void)app_boot(&app_instance);
    app_instance.ext.level[EXT_IO_IN2] = 0;          /* tip closed */
    run_ms(5);
    CHECK(f.pin_level[RC_PIN_OUT0]);
    CHECK(f.pin_writes[RC_PIN_OUT0] > 0);
    CHECK(f.tone_starts > 0);
    CHECK_EQ_INT(800, f.tone_hz);
    app_instance.ext.level[EXT_IO_IN2] = 1;
    run_ms(400);
    CHECK(!f.pin_level[RC_PIN_OUT0]);
    CHECK(f.tone_releases > 0);
}

/* A new sidetone pitch or level applies without a restart, to the paddle keyer and the WinKeyer engine; pitch 0 stops the
 * local sidetone. Before the boot has applied the keyer block (a mode that keeps the built-in values) the settings are not read. */
static void sidetone_settings_apply_at_once(void)
{
    struct fake f;

    start(&f, true);
    f.keyer_on = true;
    (void)app_boot(&app_instance);
    CHECK(app_instance.keyer_block_applied);
    settings_set_number(&app_instance.settings, SETTING_SIDE_TONE_HZ, 550);
    settings_set_number(&app_instance.settings, SETTING_SIDE_TONE_DB, 10);
    run_ms(1);
    CHECK_EQ_INT(550, app_instance.keyer.cfg.sidetone_hz);
    CHECK_EQ_INT(10, app_instance.keyer.cfg.sidetone_db);
    app_instance.ext.level[EXT_IO_IN2] = 0;          /* tip closed */
    run_ms(5);
    CHECK_EQ_INT(550, f.tone_hz);
    CHECK_EQ_INT(550, app_instance.winkeyer.config.sidetone_hz);
    CHECK_EQ_INT(10, app_instance.winkeyer.config.sidetone_volume);
    app_instance.ext.level[EXT_IO_IN2] = 1;
    run_ms(400);

    settings_set_number(&app_instance.settings, SETTING_SIDE_TONE_HZ, 0);
    run_ms(1);
    const unsigned starts = f.tone_starts;
    app_instance.ext.level[EXT_IO_IN2] = 0;
    run_ms(5);
    CHECK(f.pin_level[RC_PIN_OUT0]);                 /* still keys */
    CHECK_EQ_INT(starts, f.tone_starts);             /* without a local tone */
    app_instance.ext.level[EXT_IO_IN2] = 1;
    run_ms(400);

    app_instance.keyer_block_applied = false;        /* built-in values in force */
    app_instance.keyer.cfg.sidetone_hz = 800;
    run_ms(1);
    CHECK_EQ_INT(800, app_instance.keyer.cfg.sidetone_hz);
}

/* OpenRRC per-source sidetone switches apply live on the next 1 ms tick without blocking keying. */
static void sidetone_sources_gate_each_source_live(void)
{
    struct fake f;

    start(&f, true);
    f.keyer_on = true;
    (void)app_boot(&app_instance);
    settings_set_number(&app_instance.settings, SETTING_IN0_MODE, CWK_IN0_STRAIGHT_KEY);
    CHECK_EQ_INT(OPENRRC_SIDETONE_ALL, app_sidetone_sources_get(&app_instance));

    /* Paddle off, key input on: paddle keys without tone; IN0 straight key still plays tone. */
    app_sidetone_sources_set(&app_instance, OPENRRC_SIDETONE_KEY_INPUT | OPENRRC_SIDETONE_WINKEYER);
    unsigned starts = f.tone_starts;
    app_instance.ext.level[EXT_IO_IN2] = 0;          /* paddle tip closed */
    run_ms(5);
    CHECK(f.pin_level[RC_PIN_OUT0]);
    CHECK_EQ_INT(starts, f.tone_starts);
    app_instance.ext.level[EXT_IO_IN2] = 1;
    run_ms(300);

    app_instance.ext.level[EXT_IO_IN0] = 0;          /* straight key closed */
    run_ms(5);
    CHECK(f.pin_level[RC_PIN_OUT0]);
    CHECK_EQ_INT(starts + 1, f.tone_starts);
    app_instance.ext.level[EXT_IO_IN0] = 1;
    run_ms(300);

    /* Key input off, paddle on: IN0 straight key keys without tone; paddle plays tone again. */
    app_sidetone_sources_set(&app_instance, OPENRRC_SIDETONE_PADDLE | OPENRRC_SIDETONE_WINKEYER);
    starts = f.tone_starts;
    app_instance.ext.level[EXT_IO_IN0] = 0;
    run_ms(5);
    CHECK(f.pin_level[RC_PIN_OUT0]);
    CHECK_EQ_INT(starts, f.tone_starts);
    app_instance.ext.level[EXT_IO_IN0] = 1;
    run_ms(300);

    app_instance.ext.level[EXT_IO_IN2] = 0;
    run_ms(5);
    CHECK(f.pin_level[RC_PIN_OUT0]);
    CHECK_EQ_INT(starts + 1, f.tone_starts);
    app_instance.ext.level[EXT_IO_IN2] = 1;
    run_ms(300);

    /* WinKeyer switch follows live on the next tick. */
    CHECK(app_instance.winkeyer.config.sidetone_on);
    app_sidetone_sources_set(&app_instance, OPENRRC_SIDETONE_KEY_INPUT | OPENRRC_SIDETONE_PADDLE);
    run_ms(1);
    CHECK(!app_instance.winkeyer.config.sidetone_on);
    app_sidetone_sources_set(&app_instance, OPENRRC_SIDETONE_WINKEYER);
    run_ms(1);
    CHECK(app_instance.winkeyer.config.sidetone_on);
}

/* Types 8 / 5 / 10 reach the keyer, the K3 speed command sets its remote speed, and a replayed key holds the audio transmit. */
static void keyer_radio_site_receive_paths(void)
{
    struct fake f;
    const uint8_t ascii[CWK_ASCII_MSG_LEN] = {8, CWK_ASCII_CHAR, 1, 30, 50, 20, 'E'};
    const uint8_t timed[CWK_EVENT_WIRE_LEN] = {0, 0, 0, 0, 1, 50, 60, 0};

    start(&f, false);
    (void)app_boot(&app_instance);
    app_instance.radio.rc.hal.keyer_ascii(&app_instance, ascii, sizeof ascii);
    CHECK_EQ_INT(1, app_instance.keyer.ascii_count);
    app_instance.radio.rc.hal.keyer_timed_event(&app_instance, timed, true);
    CHECK_EQ_INT(1, app_instance.keyer.event_count);
    CHECK(app_instance.keyer.event_flag);
    app_instance.radio.hal.keyer_speed_set(&app_instance, 22);
    CHECK_EQ_INT(22, app_instance.keyer.remote_wpm);

    app_instance.keyer.rx_hold = 3;
    app_poll(&app_instance);
    CHECK(app_instance.rtp_env.tx_inhibit);
    app_instance.keyer.rx_hold = 0;
    app_poll(&app_instance);
    CHECK(!app_instance.rtp_env.tx_inhibit);
}

/* RTTY text from the control panel (type 9) is keyed on the OUT lines whose mode is 6 / 7 by the 1 ms baudot slot. */
static void fsk_codes_are_keyed_on_the_out_lines(void)
{
    struct fake f;

    start(&f, false);
    (void)app_boot(&app_instance);
    app_instance.radio.rc.cfg.out_mode[1] = BAUDOT_OUT_MODE_FOLLOW;   /* the output refresh of the main loop leaves modes 6 / 7 alone */
    app_instance.baudot.out_mode[1] = BAUDOT_OUT_MODE_FOLLOW;
    app_instance.radio.rc.hal.fsk_push(&app_instance, 0x15);
    CHECK_EQ_INT(1, app_instance.baudot.count);
    run_ms(3);
    CHECK_EQ_INT(0, app_instance.baudot.count);                 /* dequeued: start bit sent */
    CHECK(!f.pin_level[RC_PIN_OUT1]);                           /* space */
    run_ms(BAUDOT_BIT_TICKS);
    CHECK(f.pin_level[RC_PIN_OUT1]);                            /* bit 0 of 0x15 is 1: mark */
}

/* A host program on a COM port in function 8 reaches the WinKeyer parser through the poll loop, and the answer goes back to
 * that port only; the engine follows the keyer block and ticks once per ms on a keyer-enabled panel. */
static void winkeyer_serves_the_com_ports_in_function_8(void)
{
    struct fake f;
    struct rx_line rx3;

    start(&f, true);
    f.keyer_on = true;
    f.com2_mode = 8;
    (void)app_boot(&app_instance);
    CHECK_EQ_INT(0, app_instance.uart[UART_ID_3].tx_count);
    attach_rx_line(&app_instance.uart[UART_ID_3], &rx3, "\x15");   /* 15h: status request */
    app_poll(&app_instance);
    CHECK_EQ_INT(1, app_instance.uart[UART_ID_3].tx_count);          /* 0xC0 */
    CHECK_EQ_INT(0, app_instance.uart[UART_ID_0].tx_count);
    run_ms(10);
    CHECK(app_instance.winkeyer.config.keyer_enabled);
    CHECK(app_instance.winkeyer.config.control_panel);
    CHECK_EQ_INT(app_instance.keyer.cfg.weight, app_instance.winkeyer.config.dah_ratio_x10);
    CHECK_EQ_INT(app_instance.keyer.cfg.sidetone_hz, app_instance.winkeyer.config.sidetone_hz);
    CHECK_EQ_INT(10, app_instance.winkeyer.now_ms);
}

static char g_trace_sink[256];
static void s_trace_line(void *c, const char *line)
{
    (void)c;
    (void)strncat(g_trace_sink, line, sizeof g_trace_sink - strlen(g_trace_sink) - 1);
}

/* The COMx trace switches (debug menu 2..5) print one line per forwarded or received frame: replies as COMn-TX, host bytes as COMn-RX. */
static void com_trace_lines_follow_the_switches(void)
{
    struct fake f;
    struct rx_line rx3;

    start(&f, true);
    f.keyer_on = true;
    f.com2_mode = 8;
    (void)app_boot(&app_instance);
    attach_rx_line(&app_instance.uart[UART_ID_3], &rx3, "\x15");
    app_poll(&app_instance);
    CHECK_EQ_STR("", f.trace_lines);                                 /* switches off, debug level 0 */
    app_debug_com_trace_set(&app_instance, 2, true);
    attach_rx_line(&app_instance.uart[UART_ID_3], &rx3, "\x15");
    app_poll(&app_instance);
    CHECK_EQ_STR("COM2-RX: 15 [1]\nCOM2-TX: c0 [1]\n", f.trace_lines);
    f.trace_lines[0] = '\0';
    app_debug_com_trace_set(&app_instance, 2, false);
    app_debug_com_trace_set(&app_instance, 1, true);
    attach_rx_line(&app_instance.uart[UART_ID_3], &rx3, "\x15");
    app_poll(&app_instance);
    CHECK_EQ_STR("", f.trace_lines);                                 /* COM2 is no longer traced */
    app_set_debug_level(&app_instance, 3);
    attach_rx_line(&app_instance.uart[UART_ID_3], &rx3, "\x15");
    app_poll(&app_instance);
    CHECK(strstr(f.trace_lines, "COM2-TX: c0 [1]\n") != NULL);      /* debug level 3 traces every port */

    /* a platform with the droppable trace sink gets the lines there, not in the log */
    f.trace_lines[0] = '\0';
    g_trace_sink[0] = '\0';
    hal_instance.system.trace_line = s_trace_line;
    app_debug_com_trace_set(&app_instance, 2, true);
    attach_rx_line(&app_instance.uart[UART_ID_3], &rx3, "\x15");
    app_poll(&app_instance);
    CHECK_EQ_STR("", f.trace_lines);
    CHECK(strstr(g_trace_sink, "COM2-RX: 15 [1]\n") != NULL);
    CHECK(strstr(g_trace_sink, "COM2-TX: c0 [1]\n") != NULL);
    hal_instance.system.trace_line = NULL;
}

/* A paddle contact flushes the WinKeyer buffer and tells the host (0xC6). */
static void paddle_hook_reaches_the_winkeyer(void)
{
    struct fake f;

    start(&f, true);
    f.keyer_on = true;
    f.com2_mode = 8;
    (void)app_boot(&app_instance);
    app_instance.ext.level[EXT_IO_IN2] = 0;
    run_ms(3);
    CHECK(app_instance.winkeyer.paddle_lock);
    CHECK(app_instance.uart[UART_ID_3].tx_count >= 1);
}

/* A host program on a WinKeyer COM port: the bytes it sends are read by the receive interrupt, the replies the app
 * queues are taken by the transmit interrupt (the line is always ready). */
struct host_line {
    uint8_t in[64];
    unsigned len, pos;
    uint8_t out[2048];
    unsigned out_len;
};
static uint8_t hl_lsr(void *c) { const struct host_line *l = c; return (uint8_t)((l->pos < l->len ? 0x01u : 0u) | 0x20u); }
static uint8_t hl_rbr(void *c) { struct host_line *l = c; return l->pos < l->len ? l->in[l->pos++] : 0; }
static void hl_thr(void *c, uint8_t b)
{
    struct host_line *l = c;

    if (l->out_len < sizeof l->out)
        l->out[l->out_len++] = b;
}

static void host_attach(struct uart_port *p, struct host_line *l)
{
    memset(l, 0, sizeof *l);
    p->hal.ctx = l;
    p->hal.read_lsr = hl_lsr;
    p->hal.read_rbr = hl_rbr;
    p->hal.write_thr = hl_thr;
    uart_port_isr(p, 0x02);                          /* drop what was queued before the host was listening */
    l->out_len = 0;
}

/* Send bytes from the host and let the main loop take them (one byte per pass, no time passes), then collect the replies. */
static void host_send(struct uart_port *p, struct host_line *l, const uint8_t *d, size_t n)
{
    memcpy(l->in, d, n);
    l->len = (unsigned)n;
    l->pos = 0;
    uart_port_isr(p, 0x04);
    for (size_t i = 0; i < n; ++i)
        app_poll(&app_instance);
    CHECK_EQ_INT(0, p->rx_count);
    uart_port_isr(p, 0x02);
}

#define HOST_SEND(p, l, ...)                                     \
    do {                                                         \
        const uint8_t bytes_[] = {__VA_ARGS__};                  \
        host_send((p), (l), bytes_, sizeof bytes_);              \
    } while (0)

/* Run `ms` 1 ms ticks with the main loop, the transmit interrupt taking the replies. */
static void host_run_ms(struct uart_port *p, unsigned ms)
{
    for (unsigned i = 0; i < ms; ++i) {
        app_tick_1ms(&app_instance);
        app_poll(&app_instance);
        uart_port_isr(p, 0x02);
    }
}

static unsigned count_out(const struct host_line *l, const char *cmd)
{
    const size_t len = strlen(cmd);
    unsigned n = 0;

    for (size_t i = 0; i + len <= l->out_len; ++i)
        n += memcmp(l->out + i, cmd, len) == 0;
    return n;
}

static void sip_from_caller(const char *method, unsigned cseq)
{
    static const uint8_t src[4] = {10, 0, 0, 9};
    static const char body[] = "v=0\r\no=- 0 0 IN IP4 10.0.0.9\r\ns=Microbit 1258\r\nc=IN IP4 10.0.0.9\r\nt=0 0\r\n"
                               "m=audio 13001 RTP/AVP 8\r\n";
    const bool invite = strcmp(method, "INVITE") == 0;
    static char msg[640];
    const int n = snprintf(msg, sizeof msg,
                 "%s sip:1258@10.0.0.7 SIP/2.0\r\nVia: SIP/2.0/UDP 10.0.0.9:13000;branch=z9hG4bK-0000000%u\r\n"
                 "From: \"1258\"<sip:u@10.0.0.9>;tag=00000001\r\nTo: <sip:1258@10.0.0.7>\r\nCall-ID: 1@10.0.0.9\r\n"
                 "CSeq: %u %s\r\nUser-Agent: RRC1258-aabbccddeeff Mode=20\r\n%sContent-Length: %u\r\n\r\n%s",
                 method, cseq, cseq, method, invite ? "Content-Type: application/sdp\r\n" : "",
                 invite ? (unsigned)strlen(body) : 0u, invite ? body : "");

    app_udp_rx(&app_instance, PLATFORM_SOCKET_SIP, src, 13000, (const uint8_t *)msg, (size_t)n);
}

/* Offset of the first `cmd` written to the radio at or after `from`, or -1. */
static int find_out(const struct host_line *l, unsigned from, const char *cmd)
{
    const size_t len = strlen(cmd);

    for (size_t i = from; i + len <= l->out_len; ++i)
        if (memcmp(l->out + i, cmd, len) == 0)
            return (int)i;
    return -1;
}

/* Mode 20 radio unit: a re-INVITE of the caller of the call in progress (it calls again after a lost link) releases PTT, also
 * a CAT "TX;" of the controller, but does not switch the radio off and on. The BYE of the new call switches it off. */
static void mode20_reinvite_does_not_switch_the_radio_off(void)
{
    static const uint8_t peer[4] = {10, 0, 0, 9};
    struct fake f;
    struct host_line radio;
    uint8_t frame[20] = {0x80, 8};

    start(&f, false);
    f.program_mode = 20;
    (void)app_boot(&app_instance);
    f.link_up = true;
    app_instance.settings.raw[settings_off_sip_marker] = '\0';   /* no digest password: calls are accepted */
    host_attach(&app_instance.uart[UART_ID_2], &radio);
    run_ms(3000);
    sip_from_caller("INVITE", 1);
    run_ms(300);                                        /* the periodic handler answers */
    CHECK_EQ_INT(SIP_STATE_IN_CALL, app_instance.sip.state);
    CHECK(count_out(&radio, "PS1;") > 0);
    memcpy(radio.in, "PS1;", 4);                        /* the radio answers */
    radio.len = 4;
    radio.pos = 0;
    uart_port_isr(&app_instance.uart[UART_ID_2], 0x04);
    run_ms(300);
    CHECK(app_instance.radio.m.d.radio_on);
    CHECK(f.pin_level[RC_PIN_POWER_P130]);
    frame[13] = 0x02;                                   /* PTT held */
    app_udp_rx(&app_instance, PLATFORM_SOCKET_RTP, peer, 13001, frame, sizeof frame);
    app_poll(&app_instance);
    CHECK_EQ_INT(1, app_instance.radio.rc.mute_flag);
    CHECK(f.pin_level[RC_PIN_RADIO_PTT]);

    radio.out_len = 0;
    cat_tx_from_caller(&app_instance);                  /* the controller keys by CAT */
    CHECK_EQ_INT(1, count_out(&radio, "TX;"));
    f.pin_lows[RC_PIN_POWER_P130] = 0;
    f.poll_ticks = true;                                /* time passes during the settle wait */
    f.polls = 0;
    f.tx_at_poll = 300;                                 /* a late TX; after the first RX;: refused, there is no call */
    sip_from_caller("INVITE", 2);
    CHECK(f.polls >= f.tx_at_poll);
    f.tx_at_poll = 0;
    f.poll_ticks = false;
    cat_tx_from_caller(&app_instance);                  /* ringing: refused too */
    CHECK_EQ_INT(SIP_STATE_RINGING, app_instance.sip.state);
    CHECK(!app_instance.radio.m.d.radio_on);            /* the handler saw the wait without a call */
    CHECK(!app_instance.radio.env.call_restart);
    CHECK(!f.pin_level[RC_PIN_RADIO_PTT]);
    CHECK_EQ_INT(0, app_instance.radio.rc.mute_flag);
    run_ms(300);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, app_instance.sip.state);
    CHECK_EQ_INT(0, count_out(&radio, "PS0;"));
    CHECK_EQ_INT(1, count_out(&radio, "TX;"));              /* only the one sent in the old call */
    CHECK(find_out(&radio, 0, "TX;") >= 0);
    CHECK(find_out(&radio, (unsigned)find_out(&radio, 0, "TX;"), ";RX;") > 0);
    CHECK(radio.out_len < sizeof radio.out);            /* nothing was cut off */
    CHECK(count_out(&radio, "PS1;") > 0);
    CHECK_EQ_INT(0, f.pin_lows[RC_PIN_POWER_P130]);
    CHECK(f.pin_level[RC_PIN_POWER_P130]);

    radio.out_len = 0;
    sip_from_caller("BYE", 3);
    run_ms(300);
    CHECK_EQ_INT(SIP_STATE_IDLE, app_instance.sip.state);
    CHECK_EQ_INT(2, count_out(&radio, "PS0;"));
    CHECK_EQ_INT(0, count_out(&radio, "RX;"));
    CHECK(!f.pin_level[RC_PIN_POWER_P130]);
}

static uint32_t key_event_time(const struct fake *f, unsigned i)
{
    const uint8_t *e = f->key_events[i];

    return (uint32_t)e[1] | (uint32_t)e[2] << 8 | (uint32_t)e[3] << 16 | (uint32_t)e[4] << 24;
}

/* A keyer-enabled panel in a call to the radio, COM2 in function 8. */
static void winkeyer_panel_in_a_call(struct fake *f)
{
    const struct sip_peer radio = {{10, 0, 0, 9}, 13000};
    struct sip_msg ok;

    start(f, true);
    f->keyer_on = true;
    f->com2_mode = 8;
    f->link_up = true;
    (void)app_boot(&app_instance);
    run_ms(1100);                                    /* the 1 s task opens the radio control socket */
    sip_session_command(&app_instance.sip, SIP_CMD_CALL, "1258@10.0.0.9");
    memset(&ok, 0, sizeof ok);
    ok.method = SIP_METHOD_RESPONSE;
    ok.status = 200;
    ok.cseq_method = SIP_METHOD_INVITE;
    ok.sdp.audio_port = 13001;
    sip_session_receive(&app_instance.sip, &ok, &radio);
    f->key_event_count = 0;
}

/* Text a host sends on COM2 in function 8 goes through the main loop to the WinKeyer engine, and the radio unit gets one timed
 * key event datagram per key edge: type 5, little-endian timestamp, key state, key delay byte, dit length, sequence. The host's
 * weighting shapes the elements until the host closes the interface; then neutral keying returns. */
static void winkeyer_text_from_a_com_port_keys_the_radio(void)
{
    struct fake f;
    struct host_line host;
    struct uart_port *com2 = &app_instance.uart[UART_ID_3];
    uint32_t t0;

    winkeyer_panel_in_a_call(&f);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, app_instance.sip.state);
    host_attach(com2, &host);
    HOST_SEND(com2, &host, 0x00, 0x02);              /* host open */
    CHECK_EQ_INT(1, host.out_len);
    CHECK_EQ_INT(23, host.out[0]);                   /* WK2 revision 23 */
    HOST_SEND(com2, &host, 0x02, 20, 0x17, 50, 0x03, 60);   /* 20 wpm, ratio 1:3, weighting 60 */
    CHECK_EQ_INT(1, host.out_len);                   /* none of these reply */
    t0 = app_instance.winkeyer.now_ms;
    HOST_SEND(com2, &host, 'I', 'E');
    host_run_ms(com2, 1 + 600);
    /* dit 1200 / 20 = 60 ms; weighting 60 makes a dit 60 * 60 / 50 = 72 ms and takes the extra 12 ms from the space after
     * it: I = 72 on, 48 off, 72 on, 180 - 12 = 168 letter space; E = 72 on, 168 */
    CHECK_EQ_INT(6, f.key_event_count);
    for (unsigned i = 0; i < f.key_event_count && i < 6; ++i) {
        CHECK_EQ_INT(RC_MSG_TIMED_A, f.key_events[i][0]);
        CHECK_EQ_INT(i % 2 == 0 ? 1 : 0, f.key_events[i][5]);
        CHECK_EQ_INT(50, f.key_events[i][6]);                    /* the keyer block's key delay, 50 ms by default */
        CHECK_EQ_INT(60, f.key_events[i][7]);
        CHECK_EQ_INT(i + 1, f.key_events[i][8]);
    }
    CHECK_EQ_INT(t0 + 1, key_event_time(&f, 0));                 /* starts on the next tick */
    CHECK_EQ_INT(t0 + 1 + 72, key_event_time(&f, 1));
    CHECK_EQ_INT(t0 + 1 + 120, key_event_time(&f, 2));           /* 72 + 48 */
    CHECK_EQ_INT(t0 + 1 + 192, key_event_time(&f, 3));
    CHECK_EQ_INT(t0 + 1 + 360, key_event_time(&f, 4));           /* 192 + 168 */
    CHECK_EQ_INT(t0 + 1 + 432, key_event_time(&f, 5));
    CHECK_EQ_INT(3, host.out_len);                               /* busy, then idle once the letter gap after E is over */
    CHECK_EQ_INT(0xC4, host.out[1]);
    CHECK_EQ_INT(0xC0, host.out[2]);

    HOST_SEND(com2, &host, 0x00, 0x03);              /* host close: neutral keying again */
    CHECK_EQ_INT(3, host.out_len);
    CHECK_EQ_INT(50, app_instance.winkeyer.keying.weight);
    t0 = app_instance.winkeyer.now_ms;
    HOST_SEND(com2, &host, 'E');
    host_run_ms(com2, 1 + 60 + 180);
    CHECK_EQ_INT(8, f.key_event_count);
    CHECK_EQ_INT(t0 + 1, key_event_time(&f, 6));
    CHECK_EQ_INT(t0 + 1 + 60, key_event_time(&f, 7));            /* 60 ms dit, no weighting */
    CHECK_EQ_INT(8, f.key_events[7][8]);
    CHECK_EQ_INT(5, host.out_len);                               /* busy and idle again */
    CHECK_EQ_INT(0xC4, host.out[3]);
    CHECK_EQ_INT(0xC0, host.out[4]);
}

/* Tune from a host on a COM port: 0Bh 01h sends a key-down to the radio at once and repeats it, 0Bh 00h a key-up. */
static void winkeyer_tune_keys_the_radio(void)
{
    struct fake f;
    struct host_line host;
    struct uart_port *com2 = &app_instance.uart[UART_ID_3];

    winkeyer_panel_in_a_call(&f);
    host_attach(com2, &host);
    HOST_SEND(com2, &host, 0x00, 0x02);              /* host open */
    host_run_ms(com2, 5);
    f.key_event_count = 0;
    HOST_SEND(com2, &host, 0x0B, 0x01);
    host_run_ms(com2, 1);
    CHECK_EQ_INT(1, f.key_event_count);
    CHECK_EQ_INT(1, f.key_events[0][5]);
    host_run_ms(com2, 600);
    CHECK_EQ_INT(3, f.key_event_count);              /* repeated at 250 and 500 ms */
    HOST_SEND(com2, &host, 0x0B, 0x00);
    host_run_ms(com2, 1);
    CHECK_EQ_INT(4, f.key_event_count);
    CHECK_EQ_INT(0, f.key_events[3][5]);
}

/* The engine's replies go back on the COM port the host uses: echo test, status request and the speed pot byte. */
static void winkeyer_replies_reach_the_host_port(void)
{
    struct fake f;
    struct host_line host;
    struct uart_port *com2 = &app_instance.uart[UART_ID_3];

    winkeyer_panel_in_a_call(&f);
    host_attach(com2, &host);
    HOST_SEND(com2, &host, 0x00, 0x04, 0x55, 0x00, 0x02, 0x15);   /* echo test 55h, host open, status */
    CHECK_EQ_INT(3, host.out_len);
    CHECK_EQ_INT(0x55, host.out[0]);
    CHECK_EQ_INT(23, host.out[1]);
    CHECK_EQ_INT(0xC0, host.out[2]);
    CHECK_EQ_INT(0, app_instance.uart[UART_ID_0].tx_count);         /* COM1 is not in function 8 */
}

/* WinKeyer debug text goes out a whole line at a time on the droppable trace sink, the per-element fragments gathered into
 * their line: a busy console drops lines instead of stalling the main loop, and with it the keying. */
static void winkeyer_debug_lines_go_to_the_trace_sink(void)
{
    struct fake f;
    struct host_line host;
    struct uart_port *com2 = &app_instance.uart[UART_ID_3];

    winkeyer_panel_in_a_call(&f);
    host_attach(com2, &host);
    g_trace_sink[0] = '\0';
    hal_instance.system.trace_line = s_trace_line;
    app_debug_flag_set(&app_instance, APP_DEBUG_WINKEYER, true);
    host_run_ms(com2, 1);                                        /* the engine reads the switch on its tick */
    HOST_SEND(com2, &host, 0x02, 20, 'A');
    host_run_ms(com2, 1 + 300);
    CHECK(strstr(g_trace_sink, "winkeyer: queued 41\n") != NULL);
    CHECK(strstr(g_trace_sink, "winkeyer: 'A' is .-\n") != NULL);
    CHECK(strstr(g_trace_sink, "\n.-\n") != NULL);              /* the element fragments, one line */
    CHECK_EQ_INT(0, app_instance.winkeyer_line_len);
    hal_instance.system.trace_line = NULL;
    app_debug_flag_set(&app_instance, APP_DEBUG_WINKEYER, false);
}

/* The debug menu switches reach the modules that read them; every one starts off. */
static void debug_flags_reach_their_readers(void)
{
    struct fake f;

    start(&f, false);
    (void)app_boot(&app_instance);
    CHECK(!app_instance.radio.env.sip_debug && !app_instance.radio.env.slow_poll && !app_instance.radio.env.com0_dump);
    app_debug_flag_set(&app_instance, APP_DEBUG_DEBUG2, true);
    CHECK(app_instance.radio.env.sip_debug);
    CHECK(app_instance.rtp_env.log_packets);
    app_debug_flag_set(&app_instance, APP_DEBUG_MODE10, true);
    CHECK(app_instance.radio.env.slow_poll);
    app_debug_com_trace_set(&app_instance, 0, true);
    CHECK(app_instance.radio.env.com0_dump);
    app_debug_com_trace_set(&app_instance, 2, true);
    CHECK(!app_instance.radio.env.com0_dump == false);
    app_debug_flag_set(&app_instance, APP_DEBUG_ICOM_MIC, true);
    CHECK(f.pulse_trace_on);
    app_debug_flag_set(&app_instance, APP_DEBUG_ICOM_MIC, false);
    CHECK(!f.pulse_trace_on);
    app_debug_flag_set(&app_instance, APP_DEBUG_DEBUG2, false);
    CHECK(!app_instance.radio.env.sip_debug);
    CHECK(!app_instance.rtp_env.log_packets);
}

/* The HTTP upload entry hangs up an active call and sets the flag all radio modes read as "inhibit". */
static void upload_entry_inhibits_calls(void)
{
    struct fake f;

    start(&f, false);
    (void)app_boot(&app_instance);
    app_suspend_call(&app_instance);                             /* no call: a new one is still kept out */
    CHECK(app_instance.radio.env.call_inhibit);
    CHECK(app_instance.radio.env.inhibit_connect);
    app_resume_call(&app_instance);
    CHECK(!app_instance.radio.env.call_inhibit);
    CHECK(!app_instance.radio.env.inhibit_connect);
    app_instance.sip.state = SIP_STATE_IN_CALL;
    app_suspend_call(&app_instance);
    CHECK(app_instance.radio.env.call_inhibit);
    CHECK(app_instance.radio.env.inhibit_connect);
    CHECK(app_instance.sip.state != SIP_STATE_IN_CALL);
}

/* The external-input report asks the keyer's enable byte, not the K3 strap. */
static void ext_inputs_follow_the_keyer_enable_byte(void)
{
    struct fake f;

    start(&f, true);
    f.keyer_on = true;
    (void)app_boot(&app_instance);
    f.fio2pin1 = 0;
    ext_io_queue_manually(&app_instance.ext);
    app_instance.radio.rc.hal.send_ext_inputs(&app_instance);
    CHECK_EQ_INT(0xff, app_instance.ext.report[EXT_IO_IN1]);   /* keyer on: the IN1 queue is discarded */
    CHECK_EQ_INT(0xff, app_instance.ext.report[EXT_IO_IN2]);

    app_instance.keyer.cfg.enable = false;
    ext_io_queue_manually(&app_instance.ext);
    app_instance.radio.rc.hal.send_ext_inputs(&app_instance);
    CHECK_EQ_INT(0, app_instance.ext.report[EXT_IO_IN1]);
}

static void link_edge_runs_once(void)
{
    struct fake f;

    start(&f, false);
    (void)app_boot(&app_instance);
    app_poll(&app_instance);
    CHECK_EQ_INT(0, f.svc[APP_SERVICE_LINK_EDGE]);
    f.link_up = true;
    app_poll(&app_instance);
    app_poll(&app_instance);
    CHECK_EQ_INT(1, f.svc[APP_SERVICE_LINK_EDGE]);
    CHECK_EQ_INT(1, f.svc[APP_SERVICE_MINUTE]);
    CHECK_EQ_INT(1, f.link_reports);                    /* the network state is printed once per link-up */
    f.link_up = false;
    app_poll(&app_instance);
    f.link_up = true;
    app_poll(&app_instance);
    CHECK_EQ_INT(2, f.svc[APP_SERVICE_LINK_EDGE]);
}

static void link_start_slot_waits_for_link(void)
{
    struct fake f;

    start(&f, false);
    (void)app_boot(&app_instance);
    for (unsigned i = 0; i < 2000; ++i) {
        app_tick_1ms(&app_instance);
        app_poll(&app_instance);
    }
    CHECK_EQ_INT(0, f.svc[APP_SERVICE_LINK_UP]);
    f.link_up = true;
    for (unsigned i = 0; i < 2000; ++i) {
        app_tick_1ms(&app_instance);
        app_poll(&app_instance);
    }
    CHECK_EQ_INT(1, f.svc[APP_SERVICE_LINK_UP]);
}

/* With the STUN server empty (main() clears it at boot) the first link-up marks the service finished, so the radio
 * mode state machines are released; before that they wait. */
static void stun_gate_opens_on_first_link_up(void)
{
    struct fake f;

    start(&f, false);
    (void)app_boot(&app_instance);
    CHECK(!app_stun_complete(&app_instance.stun));
    for (unsigned i = 0; i < 2000; ++i) {
        app_tick_1ms(&app_instance);
        app_poll(&app_instance);
    }
    CHECK(!app_stun_complete(&app_instance.stun));
    f.link_up = true;
    for (unsigned i = 0; i < 2000; ++i) {
        app_tick_1ms(&app_instance);
        app_poll(&app_instance);
    }
    CHECK(app_stun_complete(&app_instance.stun));
}

static void factory_reset_sequence(void)
{
    static const char *const order[] = {"wdt:5000", "wdt:60000", "factory_reset:4", "usb_init", "reset_after:10003"};
    struct fake f;

    start(&f, false);
    f.reset_pin_low = true;
    f.release_after_idle = 21000;
    CHECK_EQ_INT(APP_BOOT_FACTORY_RESET_DONE, app_boot(&app_instance));
    expect_order(&f, order, sizeof order / sizeof order[0]);
    CHECK(find_from(&f, 0, "stack_init") < 0);
}

static void early_release_keeps_booting(void)
{
    struct fake f;

    start(&f, false);
    f.reset_pin_low = true;
    f.release_after_idle = 5000;
    CHECK_EQ_INT(APP_BOOT_OK, app_boot(&app_instance));
    CHECK(find_from(&f, 0, "factory_reset:4") < 0);
    CHECK(find_from(&f, 0, "stack_init") >= 0);
}

static void udp_rx_routes(void)
{
    struct fake f;
    const uint8_t ip[4] = {10, 0, 0, 9};
    const uint8_t garbage[3] = {1, 2, 3};

    start(&f, false);
    (void)app_boot(&app_instance);
    app_udp_rx(&app_instance, PLATFORM_SOCKET_SIP, ip, 5060, (const uint8_t *)"nonsense", 8);
    app_udp_rx(&app_instance, PLATFORM_SOCKET_RTP, ip, 13001, garbage, sizeof garbage);
    app_udp_rx(&app_instance, PLATFORM_SOCKET_RADIO, ip, 13002, garbage, sizeof garbage);
    app_udp_rx(&app_instance, PLATFORM_SOCKET_ANTENNA_SWITCH, ip, 1, garbage, sizeof garbage);
    app_udp_rx(&app_instance, PLATFORM_SOCKET_DISCOVERY, ip, 12999, garbage, sizeof garbage);
    CHECK(true);
}

/* "Keep radio on" is the auto-connect byte; the K3 keyer-speed follow needs a panel with the strap set. */
static void radio_env_follows_the_settings(void)
{
    struct fake f;

    start(&f, true);
    (void)app_boot(&app_instance);
    settings_set_number(&app_instance.settings, SETTING_AUTO_CONNECT, 1);
    app_instance.keyer_pin = true;
    app_poll(&app_instance);
    CHECK(app_instance.radio.env.keep_radio_on);
    CHECK(app_instance.radio.env.keyer_speed_sync);
    settings_set_number(&app_instance.settings, SETTING_AUTO_CONNECT, 0);
    app_instance.keyer_pin = false;
    app_poll(&app_instance);
    CHECK(!app_instance.radio.env.keep_radio_on);
    CHECK(!app_instance.radio.env.keyer_speed_sync);
}

static void send_invite(const char *user_agent, const char *sdp_extra)
{
    static const uint8_t src[4] = {10, 0, 0, 9};
    char body[160];
    char msg[640];

    (void)snprintf(body, sizeof body, "v=0\r\no=- 0 0 IN IP4 10.0.0.9\r\ns=Microbit 1258\r\nc=IN IP4 10.0.0.9\r\nt=0 0\r\n"
                   "m=audio 13001 RTP/AVP 8\r\nm=data 13002 UDP\r\n%s", sdp_extra);
    (void)snprintf(msg, sizeof msg,
                   "INVITE sip:1258@10.0.0.7 SIP/2.0\r\nVia: SIP/2.0/UDP 10.0.0.9:13000;branch=z9hG4bK-00000001\r\n"
                   "From: \"1258\"<sip:u@10.0.0.9>;tag=00000001\r\nTo: <sip:1258@10.0.0.7>\r\nCall-ID: 1@10.0.0.9\r\n"
                   "CSeq: 1 INVITE\r\nUser-Agent: %s\r\nContent-Type: application/sdp\r\nContent-Length: %u\r\n\r\n%s",
                   user_agent, (unsigned)strlen(body), body);
    app_udp_rx(&app_instance, PLATFORM_SOCKET_SIP, src, 13000, (const uint8_t *)msg, strlen(msg));
}

/* The "RRM" mute belongs to the call it was sent in: the next call, from any caller, starts without it. */
static void controller_rtp_mute_ends_with_the_call(void)
{
    static const char *const callers[] = {"RRC1258-aabbccddeeff Mode=20", "RRC1258-aabbccddee00 Mode=20"};
    struct fake f;

    start(&f, false);
    f.program_mode = 20;
    (void)app_boot(&app_instance);
    app_instance.settings.raw[settings_off_sip_marker] = '\0';   /* no digest password: calls are accepted */
    struct modes_d_hal *h = &app_instance.radio.m.d.hal;

    send_invite(callers[0], "");
    sip_session_command(&app_instance.sip, SIP_CMD_ANSWER, NULL);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, app_instance.sip.state);
    CHECK_EQ_INT(3, h->rtp_mute(h->ctx, 1));

    /* another caller during the call is refused and does not release the mute */
    send_invite(callers[1], "");
    CHECK_EQ_INT(SIP_STATE_IN_CALL, app_instance.sip.state);
    CHECK_EQ_INT(3, h->rtp_mute(h->ctx, -1));

    for (unsigned i = 0; i < 2; ++i) {
        const bool saved_off = i == 1;
        sip_session_command(&app_instance.sip, SIP_CMD_HANGUP, NULL);
        CHECK_EQ_INT(SIP_STATE_IDLE, app_instance.sip.state);
        app_audio_off_set(&app_instance, saved_off);
        send_invite(callers[1], "");
        sip_session_command(&app_instance.sip, SIP_CMD_ANSWER, NULL);
        CHECK_EQ_INT(SIP_STATE_IN_CALL, app_instance.sip.state);
        CHECK(app_instance.rtp_env.audio_off == saved_off);      /* at once, not at the next poll */
        CHECK_EQ_INT(saved_off ? 2 : 0, h->rtp_mute(h->ctx, -1));
        (void)h->rtp_mute(h->ctx, 1);
    }

    /* a restart of the call by the same caller is a new call too */
    app_audio_off_set(&app_instance, false);
    f.poll_ticks = true;
    send_invite(callers[1], "");
    sip_session_command(&app_instance.sip, SIP_CMD_ANSWER, NULL);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, app_instance.sip.state);
    CHECK_EQ_INT(0, h->rtp_mute(h->ctx, -1));
}

/* An INVITE loads the configured audio and its quality; the RRC-Nano / "Microbit 1274" / PC
 * client cases take 40 ms packets, coding 0 and mono; a=ptime below 20 is ignored. */
static void sip_peer_decides_the_negotiated_audio(void)
{
    struct fake f;
    const uint8_t configured_quality = 3;

    start(&f, false);
    (void)app_boot(&app_instance);
    app_instance.settings.raw[settings_off_sip_marker] = '\0';   /* no digest password: calls are accepted */
    settings_set_number(&app_instance.settings, SETTING_AUDIO_Q, configured_quality);
    send_invite("RRC1258-aabbccddeeff Mode=4", "a=ptime:10\r\n");
    CHECK_EQ_INT(configured_quality, app_instance.radio.env.negotiated_quality);
    CHECK_EQ_INT(configured_quality, app_instance.audio_quality);
    CHECK(app_instance.coding.packet_ms != 10);                       /* below 20: not a PC client */

    start(&f, false);
    (void)app_boot(&app_instance);
    app_instance.settings.raw[settings_off_sip_marker] = '\0';   /* no digest password: calls are accepted */
    send_invite("Microbit 1274", "");
    CHECK_EQ_INT(0, app_instance.radio.env.negotiated_quality);
    CHECK_EQ_INT(0x28, app_instance.coding.packet_ms);
    CHECK(!app_instance.mixer.sw.stereo);

    start(&f, false);
    (void)app_boot(&app_instance);
    app_instance.settings.raw[settings_off_sip_marker] = '\0';   /* no digest password: calls are accepted */
    send_invite("SomePhone", "a=ptime:30\r\n");
    CHECK_EQ_INT(0, app_instance.radio.env.negotiated_quality);
    CHECK_EQ_INT(30, app_instance.coding.packet_ms);
}

/* The SIP Via and the SDP media lines carry the ports copied at boot, and a successful STUN test replaces them; editing the
 * settings later changes nothing. */
static void sip_and_sdp_advertise_the_stun_ports(void)
{
    struct fake f;

    start(&f, false);
    (void)app_boot(&app_instance);
    strcpy(app_instance.sip_own_host, "sip.example"); /* allow unauthenticated INVITE to ring */
    CHECK_EQ_INT(settings_get_number(&app_instance.settings, SETTING_AUDIO_PORT), app_instance.rtp_audio_port);
    settings_set_number(&app_instance.settings, SETTING_AUDIO_PORT, 14001);   /* after boot: no effect */
    send_invite("RRC1258-aabbccddeeff Mode=4", "");
    sip_session_command(&app_instance.sip, SIP_CMD_ANSWER, NULL);
    CHECK(strstr(f.last_sip, "m=audio 13001 RTP/AVP 8") != NULL);
    CHECK(strstr(f.last_sip, "m=data 13002 UDP") != NULL);
    CHECK(strstr(f.last_sip, "Contact: <sip:") != NULL && strstr(f.last_sip, ":13000>") != NULL);

    app_instance.stun.endpoints.audio_port = 40001;
    app_instance.stun.endpoints.cmd_port = 40002;
    app_instance.stun.endpoints.sip_port = 40000;
    run_ms(120);                                                  /* the 100 ms STUN slot (step 5) publishes them */
    CHECK_EQ_INT(40000, app_instance.sip_local_port);
    sip_session_command(&app_instance.sip, SIP_CMD_HANGUP, NULL);
    send_invite("RRC1258-aabbccddeeff Mode=4", "");
    sip_session_command(&app_instance.sip, SIP_CMD_ANSWER, NULL);
    CHECK(strstr(f.last_sip, "m=audio 40001 RTP/AVP 8") != NULL);
    CHECK(strstr(f.last_sip, "m=data 40002 UDP") != NULL);
    CHECK(strstr(f.last_sip, ":40000>") != NULL);          /* the 200 OK Contact carries the mapped SIP port */
}

/* An INVITE from `src`; with `nonce` it carries the credentials of the password "x5atdsecret". */
static void send_auth_invite(const uint8_t src[4], const char *nonce)
{
    char auth[256] = "";
    char inv[900];

    if (nonce != NULL) {
        char response[MD5_HEX_LEN + 1];

        sip_digest_response(response, "INVITE", "realm", nonce, "sip:10.0.0.2", "user", "x5atdsecret");
        (void)snprintf(auth, sizeof auth, "Authorization: Digest username=\"user\",realm=\"realm\",nonce=\"%s\",uri=\"sip:10.0.0.2\","
                       "response=\"%s\"\r\n", nonce, response);
    }
    (void)snprintf(inv, sizeof inv,
        "INVITE sip:10.0.0.2 SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.20.30.40:13000;branch=z9hG4bK-1\r\n"
        "From: \"1258\"<sip:10.20.30.40>;tag=1\r\n"
        "To: <sip:203.0.113.5>\r\n"
        "Call-ID: 1@10.20.30.40\r\n"
        "CSeq: 1 INVITE\r\n"
        "%s"
        "User-Agent: RRC1258-aabbccddeeff Mode=4\r\n"
        "Content-Type: application/sdp\r\n"
        "Content-Length: 43\r\n\r\n"
        "m=audio 40010 RTP/AVP 8\r\nm=data 40020 UDP\r\n", auth);
    app_udp_rx(&app_instance, PLATFORM_SOCKET_SIP, src, 13000, (const uint8_t *)inv, strlen(inv));
}

static void sip_auth_peer_and_extern_host(void)
{
    struct fake f;

    start(&f, false);
    CHECK_EQ_INT(APP_BOOT_OK, app_boot(&app_instance));
    settings_set_string(&app_instance.settings, SETTING_SIP_PASSWORD, "secret");
    CHECK_EQ_STR("x5atdsecret", app_instance.sip.cfg.digest_password);
    CHECK_EQ_STR("", app_instance.sip.cfg.id.user);

    static const uint8_t peer[4] = {10, 20, 30, 40};
    static const uint8_t other[4] = {10, 20, 30, 41};
    char nonce[MD5_HEX_LEN + 1] = "";

    /* Without credentials: a challenge, and nothing learned from the message. */
    send_auth_invite(peer, NULL);
    CHECK(strncmp(f.last_sip, "SIP/2.0 401", 11) == 0);
    CHECK(!app_instance.radio.rc.peer_known);
    CHECK_EQ_INT(0, app_instance.radio.rc.tx_port);
    CHECK_EQ_STR("", (const char *)&app_instance.settings.raw[0x0f3]);
    const char *n = strstr(f.last_sip, "nonce=\"");
    CHECK(n != NULL);
    if (n == NULL)
        return;
    memcpy(nonce, n + 7, MD5_HEX_LEN);

    /* A nonce is good for the address it was sent to only, and for a short time. */
    send_auth_invite(other, nonce);
    CHECK(strncmp(f.last_sip, "SIP/2.0 401", 11) == 0);
    const uint32_t now = app_instance.uptime_ms;
    app_instance.uptime_ms = now + 3u * 65536u;
    send_auth_invite(peer, nonce);
    CHECK(strncmp(f.last_sip, "SIP/2.0 401", 11) == 0);
    CHECK_EQ_INT(SIP_STATE_IDLE, app_instance.sip.state);
    app_instance.uptime_ms = now + 65536u;                        /* the next window: still accepted */

    send_auth_invite(peer, nonce);
    CHECK(strncmp(f.last_sip, "SIP/2.0 180", 11) == 0);
    CHECK_EQ_INT(0, memcmp(app_instance.radio.rc.peer_ip, peer, 4));
    CHECK_EQ_INT(40020, app_instance.radio.rc.tx_port);
    CHECK_EQ_STR("203.0.113.5", (const char *)&app_instance.settings.raw[0x0f3]);
}

static void program_mode_names(void)
{
    char scratch[16];

    CHECK_EQ_STR("0 - Transparent serial", app_program_mode_name(0, scratch));
    CHECK_EQ_STR("19 - IC-8100", app_program_mode_name(19, scratch));
    CHECK_EQ_STR("20 - Kenwood CAT controller", app_program_mode_name(20, scratch));   /* OpenRRC mode */
    CHECK_EQ_STR("unknown (21)", app_program_mode_name(21, scratch));
    CHECK_EQ_STR("10 - Yaesu FT-450/950/2000/5000/9000 twin", app_program_mode_name(10, scratch));
    CHECK_EQ_STR("unknown (255)", app_program_mode_name(255, scratch));   /* fits the 16-byte scratch */
}

/* One RTP watchdog: the 200 OK arms 30 s, every accepted frame reloads 60 s, and the
 * call is hung up only when the frames stop. */
static void rtp_watchdog_keeps_a_live_call_and_ends_a_dead_one(void)
{
    struct fake f;
    static const uint8_t peer[4] = {10, 0, 0, 9};
    const struct sip_peer src = {{10, 0, 0, 9}, 13000};
    uint8_t frame[20] = {0x80, 8};
    struct sip_msg ok;

    start(&f, true);
    (void)app_boot(&app_instance);
    sip_session_command(&app_instance.sip, SIP_CMD_CALL, "1258@10.0.0.9");
    CHECK_EQ_INT(SIP_STATE_CALLING, app_instance.sip.state);
    memset(&ok, 0, sizeof ok);
    ok.method = SIP_METHOD_RESPONSE;
    ok.status = 200;
    ok.cseq_method = SIP_METHOD_INVITE;
    ok.sdp.audio_port = 13001;
    sip_session_receive(&app_instance.sip, &ok, &src);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, app_instance.sip.state);
    CHECK_EQ_INT(30, rtp_activity_counter(&app_instance.rtp));

    for (unsigned s = 0; s < 45; ++s) {
        app_udp_rx(&app_instance, PLATFORM_SOCKET_RTP, peer, 13001, frame, sizeof frame);
        run_ms(1000);
    }
    CHECK_EQ_INT(SIP_STATE_IN_CALL, app_instance.sip.state);
    CHECK_EQ_STR("", f.timeout_lines);

    run_ms(61000);
    CHECK_EQ_INT(SIP_STATE_IDLE, app_instance.sip.state);
    CHECK_EQ_INT(0, rtp_activity_counter(&app_instance.rtp));
    CHECK_EQ_STR("sip: RTP timeout, state error|", f.timeout_lines);
}

/* An unanswered SIP command ends in state 6 with "sip: SIP timeout, state error". */
static void sip_command_timeout_is_logged(void)
{
    struct fake f;

    start(&f, true);
    (void)app_boot(&app_instance);
    sip_session_command(&app_instance.sip, SIP_CMD_CALL, "1258@10.0.0.9");
    run_ms(1000u * SIP_TX_TIMEOUT_TICKS + 1000u);
    CHECK_EQ_INT(SIP_STATE_ERROR, app_instance.sip.state);
    CHECK_EQ_STR("sip: SIP timeout, state error|", f.timeout_lines);
}

/* rtp_send reads the PTT byte itself (not the transmit shadow), the alternative-PTT flag, the silence flag and the debug
 * byte for its log line. rtp_disable clears the PTT byte and its shadow. */
static void rtp_reads_the_radio_state_it_needs(void)
{
    struct fake f;

    start(&f, true);
    (void)app_boot(&app_instance);
    app_instance.radio.rc.mute_flag = 2;
    app_instance.radio.rc.tx_flag = false;
    f.fsk = true;
    app_instance.mixer.sildet.silent = true;
    app_set_debug_level(&app_instance, 1);
    app_poll(&app_instance);
    CHECK_EQ_INT(2, app_instance.rtp_env.ptt_state);
    CHECK(app_instance.rtp_env.alt_ptt);
    CHECK(app_instance.rtp_env.rx_silent);
    CHECK(app_instance.rtp_env.log_ptt);

    app_instance.radio.rc.tx_flag = true;
    app_instance.sip.hal.rtp_disable(app_instance.sip.hal.ctx);
    CHECK_EQ_INT(0, app_instance.radio.rc.mute_flag);
    CHECK(!app_instance.radio.rc.tx_flag);
    f.fsk = false;
    app_instance.mixer.sildet.silent = false;
    app_set_debug_level(&app_instance, 0);
    app_poll(&app_instance);
    CHECK_EQ_INT(0, app_instance.rtp_env.ptt_state);
    CHECK(!app_instance.rtp_env.alt_ptt);
    CHECK(!app_instance.rtp_env.rx_silent);
    CHECK(!app_instance.rtp_env.log_ptt);
}

/* The keyer still has the PTT and a queue when the call ends: OUT1 (Keyer-PTT) and the radio PTT are released, and the next
 * call can transmit. */
static void call_end_releases_the_keyer_ptt(void)
{
    struct fake f;
    const uint8_t key_down[8] = {0xa0, 0x0f, 0, 0, 1, 10, 60, 0};      /* tick 4000 */
    const uint8_t later[8] = {0xe8, 0x13, 0, 0, 0, 10, 60, 1};         /* tick 5096 */

    start(&f, false);
    f.program_mode = 9;
    (void)app_boot(&app_instance);
    settings_set_number(&app_instance.settings, SETTING_OUT1_MODE_RADIO, CWK_OUT_KEYER_PTT);
    settings_set_number(&app_instance.settings, SETTING_K_PTT_AS_PTT, 1);
    app_instance.radio.rc.cfg.out_mode[1] = CWK_OUT_KEYER_PTT;     /* read at boot */
    app_instance.sip.state = SIP_STATE_IN_CALL;
    run_ms(5);
    CHECK(cw_keyer_event_rx(&app_instance.keyer, key_down, sizeof key_down, false));
    CHECK(cw_keyer_event_rx(&app_instance.keyer, later, sizeof later, false));
    run_ms(20);
    CHECK(app_instance.keyer.ptt_on);
    CHECK(app_instance.radio.rc.ptt_by_keyer);
    CHECK(f.pin_level[RC_PIN_OUT1]);

    sip_session_command(&app_instance.sip, SIP_CMD_HANGUP, NULL);
    CHECK(!f.pin_level[RC_PIN_OUT1]);
    CHECK(!app_instance.radio.rc.ptt_by_keyer);
    CHECK_EQ_INT(0, app_instance.radio.rc.mute_flag);
    run_ms(2000);
    CHECK(!f.pin_level[RC_PIN_OUT1]);
}

/* The RTP receive callback on a radio unit in a mode other than 0 and 11: frame flag bit 2 is remote PTT level 2,
 * bit 1 level 1. */
static void remote_alternative_ptt_is_level_2(void)
{
    struct fake f;
    static const uint8_t peer[4] = {10, 0, 0, 9};
    uint8_t frame[20] = {0x80, 8};

    start(&f, false);
    f.program_mode = 16;
    (void)app_boot(&app_instance);
    app_instance.sip.state = SIP_STATE_IN_CALL;
    CHECK(rtp_enable(&app_instance.rtp, peer, 13001, peer, 13001));
    app_poll(&app_instance);
    frame[13] = 0x04;
    app_udp_rx(&app_instance, PLATFORM_SOCKET_RTP, peer, 13001, frame, sizeof frame);
    CHECK_EQ_INT(2, app_instance.radio.rc.mute_flag);
    frame[13] = 0x02;
    frame[3] = 1;      /* the next packet */
    app_udp_rx(&app_instance, PLATFORM_SOCKET_RTP, peer, 13001, frame, sizeof frame);
    CHECK_EQ_INT(1, app_instance.radio.rc.mute_flag);
}

/* The TIMER2 interrupt ticks the character timers of UART0 (COM1) and UART3 (COM2). In USB mode the bytes
 * that arrive arm the timer; reaching 0 sets the idle flag the mode-3 poller waits for. */
static void usb_com1_character_timer_runs(void)
{
    struct fake f;
    struct uart_port *com1 = &app_instance.uart[UART_ID_0];
    static const uint8_t byte = 'x';

    start(&f, true);
    (void)app_boot(&app_instance);
    com1->control_panel = true;
    com1->usb_flag = true;
    com1->char_timeout_ms = 3;
    com1->idle_flag = false;
    uart_port_usb_rx_push(com1, &byte, 1);
    CHECK_EQ_INT(3, com1->char_timer_ms);
    for (unsigned i = 0; i < 3; ++i)
        app_tick_1ms(&app_instance);
    CHECK_EQ_INT(0, com1->char_timer_ms);
    CHECK(com1->idle_flag);
}

/* A received datagram never waits for DNS: not for "Extern IP/Host" and not for the host names it carries. */
static void sip_datagram_never_waits_for_dns(void)
{
    struct fake f;
    static char msg[640];
    static const uint8_t src[4] = {10, 0, 0, 9};
    static const char body[] = "v=0\r\no=- 0 0 IN IP4 10.0.0.9\r\ns=Microbit 1258\r\nc=IN IP4 10.0.0.9\r\nt=0 0\r\n"
                               "m=audio 13001 RTP/AVP 8\r\n";
    int n;

    start(&f, false);
    hal_instance.net.dns_idle = n_dns_idle;
    hal_instance.net.dns_lookup = n_dns_lookup;
    (void)app_boot(&app_instance);
    f.link_up = true;
    memcpy(&app_instance.settings.raw[0x0f3], "ext.example", sizeof "ext.example");   /* "Extern IP/Host" */
    n = snprintf(msg, sizeof msg,
                 "INVITE sip:1258@10.0.0.7 SIP/2.0\r\nVia: SIP/2.0/UDP via.example:13000;branch=z9hG4bK-00000001\r\n"
                 "From: \"1258\"<sip:u@from.example>;tag=00000001\r\nTo: <sip:1258@to.example>\r\nCall-ID: 1@10.0.0.9\r\n"
                 "CSeq: 1 INVITE\r\nUser-Agent: RRC1258-aabbccddeeff Mode=4\r\nContent-Type: application/sdp\r\n"
                 "Content-Length: %u\r\n\r\n%s", (unsigned)strlen(body), body);
    f.sip_sent = 0;
    f.polls = 0;
    app_udp_rx(&app_instance, PLATFORM_SOCKET_SIP, src, 13000, (const uint8_t *)msg, (size_t)n);
    CHECK_EQ_INT(0, f.polls);
    CHECK(f.sip_sent > 0);
    CHECK(strncmp(f.last_sip, "SIP/2.0 ", 8) == 0);
}

/* A re-INVITE from the caller of the call in progress drops the call and runs the main loop until the radio
 * settle counter (50 x 10 ms) is 0, then rings again. A SIP datagram that arrives during that wait is dropped
 * (deviation: v2.95 would process it nested, here it would overwrite the message being handled). */
static void same_caller_reinvite_runs_the_settle_wait(void)
{
    struct fake f;
    static const uint8_t src[4] = {10, 0, 0, 9};
    static char inv[640];
    static char other[640];
    int n;

    start(&f, false);
    (void)app_boot(&app_instance);
    app_instance.settings.raw[settings_off_sip_marker] = '\0';   /* no digest password: calls are accepted */
    n = snprintf(inv, sizeof inv,
                 "INVITE sip:1258@10.0.0.7 SIP/2.0\r\nVia: SIP/2.0/UDP 10.0.0.9:13000;branch=z9hG4bK-00000001\r\n"
                 "From: \"1258\"<sip:u@10.0.0.9>;tag=00000001\r\nTo: <sip:1258@10.0.0.7>\r\nCall-ID: 1@10.0.0.9\r\n"
                 "CSeq: 1 INVITE\r\nUser-Agent: RRC1258-aabbccddeeff Mode=4\r\nContent-Length: 0\r\n\r\n");
    (void)snprintf(other, sizeof other, "%s", inv);
    other[strlen("INVITE sip:1258@10.0.0.7 SIP/2.0\r\nVia: SIP/2.0/UDP 10.0.0.")] = '6';
    app_udp_rx(&app_instance, PLATFORM_SOCKET_SIP, src, 13000, (const uint8_t *)inv, (size_t)n);
    CHECK_EQ_INT(SIP_STATE_RINGING, app_instance.sip.state);
    sip_session_command(&app_instance.sip, SIP_CMD_ANSWER, NULL);
    CHECK_EQ_INT(SIP_STATE_IN_CALL, app_instance.sip.state);

    f.poll_ticks = true;
    f.polls = 0;
    f.nested_sip = other;
    f.sip_sent = 0;
    app_udp_rx(&app_instance, PLATFORM_SOCKET_SIP, src, 13000, (const uint8_t *)inv, (size_t)n);
    CHECK(f.polls >= 500);                              /* 50 ticks of 10 ms */
    CHECK(f.nested_sip == NULL);
    CHECK_EQ_INT(1, f.sip_sent);                        /* only the 180 of the re-INVITE; nothing for the nested one */
    CHECK(strncmp(f.last_sip, "SIP/2.0 180", 11) == 0);
    CHECK_EQ_INT(SIP_STATE_RINGING, app_instance.sip.state);
    CHECK(radioctrl_settle_done(&app_instance.radio.rc));
}

/* On a mode 10/14 radio a peer announcement stores the COM2 mode (live settings) and reconfigures COM2
 * with that mode and the COM2 terminator; mode 2 with an RRC-Nano stores it only. */
static void peer_announcement_sets_the_com2_function(void)
{
    struct fake f;

    start(&f, false);
    f.program_mode = 10;
    (void)app_boot(&app_instance);
    settings_set_number(&app_instance.settings, SETTING_COM2_MODE, 0);
    settings_set_number(&app_instance.settings, SETTING_COM2_TERMINATOR, 0x3b);
    radio_modes_peer_announce(&app_instance.radio, false, 5);      /* any peer mode but 4: function 9 */
    CHECK_EQ_INT(9, settings_get_number(&app_instance.settings, SETTING_COM2_MODE));
    CHECK_EQ_INT(9, app_instance.com_function[1].mode);
    CHECK_EQ_INT(0x3b, app_instance.com_function[1].terminator);
    radio_modes_peer_announce(&app_instance.radio, false, 4);      /* peer mode 4 (Yaesu): function 4 */
    CHECK_EQ_INT(4, settings_get_number(&app_instance.settings, SETTING_COM2_MODE));
    CHECK_EQ_INT(4, app_instance.com_function[1].mode);
}

/* The remote-PTT release hold is computed from audioPacketSize x the live jitter start each time it arms, and
 * the out0..2 on/off settings are read on every main-loop pass: both follow changes after boot. */
static void ptt_hold_and_out_on_off_are_read_live(void)
{
    struct fake f;

    start(&f, false);
    f.program_mode = 16;
    (void)app_boot(&app_instance);
    settings_set_number(&app_instance.settings, SETTING_AUDIO_PACKET_SIZE, 40);
    (void)rtp_set_jitter_depth(&app_instance.rtp, 8);
    (void)rtp_set_jitter_start(&app_instance.rtp, 5);      /* SDP a=jitterdelay after boot */
    settings_set_number(&app_instance.settings, SETTING_OUT0_ON_OFF, 1);
    app_poll(&app_instance);
    radioctrl_ptt_delay_cancel(&app_instance.radio.rc);
    radioctrl_ptt_delay_arm(&app_instance.radio.rc);
    CHECK_EQ_INT(40 * 5 / 10 + 1, app_instance.radio.rc.ptt_off_ticks);
    CHECK(app_instance.radio.rc.cfg.out_onoff[0]);

    /* OpenRRC adaptive delay: the hold covers the highest target (buffer size - 1), so a raised target keeps the tail. */
    rtp_set_adaptive_delay(&app_instance.rtp, true);
    app_poll(&app_instance);
    radioctrl_ptt_delay_cancel(&app_instance.radio.rc);
    radioctrl_ptt_delay_arm(&app_instance.radio.rc);
    CHECK_EQ_INT(40 * 7 / 10 + 1, app_instance.radio.rc.ptt_off_ticks);
}

/* In program mode 15 the COM0 trace switch also sets the console blocking flag of
 * UART0 (tracing on: the console stops waiting on a full ring). */
static void com0_trace_switch_sets_console_blocking_in_mode_15(void)
{
    struct fake f;

    start(&f, false);
    f.program_mode = 15;
    (void)app_boot(&app_instance);
    app_instance.uart[UART_ID_0].console_blocking = true;
    com_debug_set_trace(&app_instance.com_debug, 0, true, 15);
    CHECK(!app_instance.uart[UART_ID_0].console_blocking);
    com_debug_set_trace(&app_instance.com_debug, 0, false, 15);
    CHECK(app_instance.uart[UART_ID_0].console_blocking);
}

static void diag_service_logs_sildet_when_enabled(void)
{
    struct fake f;

    start(&f, false);
    (void)app_boot(&app_instance);
    app_instance.mixer.sildet.x_prev = 0x11223344;
    app_instance.mixer.sildet.y = 0x55667788;
    app_instance.mixer.sildet.level = 0x01020304;
    app_instance.mixer.sildet.abs_y = 0x05060708;
    app_instance.mixer.sildet.silent = true;

    for (unsigned i = 0; i < 1000; ++i) {
        app_tick_1ms(&app_instance);
        app_poll(&app_instance);
    }
    CHECK_EQ_STR("", f.diag_line);

    app_instance.mixer.sw.debug_levels = true;
    for (unsigned i = 0; i < 1000; ++i) {
        app_tick_1ms(&app_instance);
        app_poll(&app_instance);
    }
    CHECK_EQ_STR("X0=11223344  Y0=55667788  L=01020304  A=05060708  S=1", f.diag_line);
}

int main(void)
{
    RUN(boot_order_radio_and_panel);
    RUN(boot_leds_and_banner_state);
    RUN(boot_branches_of_early_boards);
    RUN(banner_reports_the_reset_trace);
    RUN(loop_timing_names_the_slow_step);
    RUN(banner_without_reset_trace);
    RUN(banner_program_mode_text);
    RUN(banner_opens_with_system_report);
    RUN(ptt_request_follows_the_in0_mode_setting);
    RUN(com0_read_serves_com2_in_mirror_mode);
    RUN(radio_cat_writes_go_to_com2_in_mirror_mode);
    RUN(radio_write_holds_the_usb_kick);
    RUN(radio_write_bracket_is_inert_on_hardware_uarts);
    RUN(audio_default_volumes_come_from_the_settings_image);
    RUN(controller_rtp_mute_does_not_change_options);
    RUN(controller_rtp_mute_ends_with_the_call);
    RUN(external_power_led_pattern);
    RUN(scheduler_ticks);
    RUN(failed_ethernet_start_is_retried);
    RUN(keyer_block_is_applied_only_on_a_panel_in_a_keyer_mode);
    RUN(keyer_live_settings_follow_without_flushing_the_block);
    RUN(keyer_paddle_keys_the_output_and_sidetone);
    RUN(sidetone_settings_apply_at_once);
    RUN(sidetone_sources_gate_each_source_live);
    RUN(keyer_radio_site_receive_paths);
    RUN(ext_inputs_follow_the_keyer_enable_byte);
    RUN(fsk_codes_are_keyed_on_the_out_lines);
    RUN(upload_entry_inhibits_calls);
    RUN(debug_flags_reach_their_readers);
    RUN(sip_peer_decides_the_negotiated_audio);
    RUN(radio_env_follows_the_settings);
    RUN(sip_and_sdp_advertise_the_stun_ports);
    RUN(winkeyer_serves_the_com_ports_in_function_8);
    RUN(com_trace_lines_follow_the_switches);
    RUN(paddle_hook_reaches_the_winkeyer);
    RUN(winkeyer_text_from_a_com_port_keys_the_radio);
    RUN(winkeyer_replies_reach_the_host_port);
    RUN(winkeyer_tune_keys_the_radio);
    RUN(winkeyer_debug_lines_go_to_the_trace_sink);
    RUN(link_edge_runs_once);
    RUN(link_start_slot_waits_for_link);
    RUN(stun_gate_opens_on_first_link_up);
    RUN(factory_reset_sequence);
    RUN(early_release_keeps_booting);
    RUN(udp_rx_routes);
    RUN(sip_auth_peer_and_extern_host);
    RUN(program_mode_names);
    RUN(diag_service_logs_sildet_when_enabled);
    RUN(rtp_watchdog_keeps_a_live_call_and_ends_a_dead_one);
    RUN(sip_command_timeout_is_logged);
    RUN(rtp_reads_the_radio_state_it_needs);
    RUN(remote_alternative_ptt_is_level_2);
    RUN(call_end_releases_the_keyer_ptt);
    RUN(usb_com1_character_timer_runs);
    RUN(sip_datagram_never_waits_for_dns);
    RUN(same_caller_reinvite_runs_the_settle_wait);
    RUN(mode20_reinvite_does_not_switch_the_radio_off);
    RUN(peer_announcement_sets_the_com2_function);
    RUN(ptt_hold_and_out_on_off_are_read_live);
    RUN(com0_trace_switch_sets_console_blocking_in_mode_15);
    return test_report("app_main");
}
