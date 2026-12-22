/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for program modes 10..14 wire behavior and calibration tables. */
#include "../src/radio/modes_c.h"
#include "test.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

enum { EV_CAP = 8192, IN_CAP = 1024 };

struct fake {
    /* scripted inputs */
    uint8_t in[IN_CAP];
    size_t in_len, in_pos;
    int call;
    bool answer_ok;
    bool link;
    bool pe_queue[16];
    int pe_n, pe_pos;
    bool sense, busy, key_rb;
    bool tone;
    int dispatch_type_consumed; /* when nonzero, dispatch consumes messages whose type != 0 */
    /* recorded outputs */
    uint8_t ser[IN_CAP];
    size_t ser_len;
    char ev[EV_CAP];
    bool key, rpower;
    int led_call;
    int led_status;
    int mirrored;
    char log[EV_CAP];
};

static void ev(struct fake *f, const char *fmt, ...)
{
    size_t n = strlen(f->ev);
    va_list ap;

    va_start(ap, fmt);
    (void)vsnprintf(f->ev + n, EV_CAP - n, fmt, ap);
    va_end(ap);
}

static void hex(struct fake *f, const char *tag, const uint8_t *d, size_t n)
{
    size_t i;

    ev(f, "%s[", tag);
    for (i = 0; i < n; ++i) {
        if (d[i] >= 0x20 && d[i] < 0x7f) {
            ev(f, "%c", d[i]);
        } else {
            ev(f, "\\x%02x", d[i]);
        }
    }
    ev(f, "]");
}

static int h_getc(void *u)
{
    struct fake *f = u;

    return f->in_pos < f->in_len ? f->in[f->in_pos++] : -1;
}
static void h_putc(void *u, uint8_t b)
{
    struct fake *f = u;

    f->ser[f->ser_len++] = b;
}
static void h_txen(void *u, bool on)
{
    ev(u, on ? "<" : ">");
}
static void h_udp(void *u, uint8_t type, bool framed, const uint8_t *d, size_t n)
{
    struct fake *f = u;

    ev(f, "UDP%u%s", type, framed ? "F" : "");
    hex(f, "", d, n);
}
static int h_dispatch(void *u, uint8_t *m, size_t *n)
{
    struct fake *f = u;

    (void)n;
    return (f->dispatch_type_consumed && m[0] != 0) ? MC_UDP_CONSUMED : MC_UDP_NOT_CONSUMED;
}
static void h_ant(void *u, const uint8_t *d, size_t n)
{
    hex(u, "ANT", d, n);
}
static void h_mirror(void *u, int port, const uint8_t *d, size_t n)
{
    ev(u, "MIR%d", port);
    hex(u, "", d, n);
    ++((struct fake *)u)->mirrored;
}
static int h_call(void *u)
{
    return ((struct fake *)u)->call;
}
static void h_setcall(void *u, int s)
{
    ev(u, "SETCALL%d;", s);
    ((struct fake *)u)->call = s;
}
static void h_sipcall(void *u)
{
    ev(u, "SIPCALL;");
}
static void h_hangup(void *u)
{
    ev(u, "HANGUP;");
}
static bool h_answer(void *u)
{
    ev(u, "ANSWER;");
    return ((struct fake *)u)->answer_ok;
}
static void h_sipdata(void *u, const char *b)
{
    ev(u, "INFO(%s);", b);
}
static bool h_link(void *u)
{
    return ((struct fake *)u)->link;
}
static bool h_pe(void *u)
{
    struct fake *f = u;

    return f->pe_pos < f->pe_n ? f->pe_queue[f->pe_pos++] : false;
}
static void h_disc(void *u)
{
    ev(u, "DISC;");
}
static void h_led(void *u, int led, uint16_t p)
{
    struct fake *f = u;

    if (led == MC_LED_CALL) {
        f->led_call = p;
    } else {
        f->led_status = p;
    }
}
static void h_coding(void *u, int c)
{
    ev(u, "CODING%d;", c);
}
static bool h_tone(void *u)
{
    return ((struct fake *)u)->tone;
}
static void h_tonestop(void *u)
{
    ev(u, "TONESTOP;");
}
static bool h_pin(void *u, enum mc_in_pin p)
{
    struct fake *f = u;

    return p == MC_IN_SENSE ? f->sense : p == MC_IN_BUSY ? f->busy : f->key_rb;
}
static void h_pinw(void *u, enum mc_out_pin p, bool l)
{
    struct fake *f = u;

    if (p == MC_OUT_KEY) {
        f->key = l;
        ev(f, "KEY%d;", l);
    } else {
        f->rpower = l;
        ev(f, "PWR%d;", l);
    }
}
static void h_mute(void *u, bool m)
{
    ev(u, "MUTE%d;", m);
}
static void h_micptt(void *u, bool on)
{
    ev(u, "MICPTT%d;", on);
}
static void h_micinit(void *u)
{
    ev(u, "MICINIT;");
}
static void h_pdir(void *u)
{
    ev(u, "PDIR;");
}
static void h_psr(void *u, int c)
{
    (void)u;
    (void)c;
}
static void h_ks(void *u, uint8_t w)
{
    ev(u, "KS%u;", w);
}
static void h_log(void *u, uint8_t tag, const char *t)
{
    (void)tag;
    struct fake *f = u;
    size_t n = strlen(f->log);

    (void)snprintf(f->log + n, EV_CAP - n, "%s|", t);
}
static void h_fbs(void *u)
{
    ev(u, "FBSER;");
}
static void h_fbp(void *u)
{
    ev(u, "FBPER;");
}
static void h_fbu(void *u, const uint8_t *d, size_t n)
{
    (void)d;
    (void)n;
    ev(u, "FBUDP;");
}

static void setup(struct fake *f, struct mc_ctx *c, enum mc_mode mode, bool panel)
{
    struct mc_hal hal = {
        .user = f, .serial_getc = h_getc, .serial_putc = h_putc, .serial_tx_enable = h_txen,
        .udp_send = h_udp, .udp_dispatch = h_dispatch, .antenna_switch_send = h_ant,
        .mirror_serial = h_mirror, .call_state = h_call, .set_call_state = h_setcall,
        .sip_call = h_sipcall, .sip_hangup = h_hangup, .sip_answer = h_answer,
        .sip_send_data = h_sipdata, .link_ready = h_link, .power_event = h_pe,
        .note_remote_disconnect = h_disc, .set_led = h_led, .audio_set_coding = h_coding,
        .tone_playing = h_tone, .tone_stop = h_tonestop, .pin_read = h_pin, .pin_write = h_pinw,
        .speaker_mute = h_mute, .mic_ptt_frame = h_micptt, .mic_capture_init = h_micinit,
        .radio_power_dir_init = h_pdir, .power_sense_report = h_psr, .keyer_speed_set = h_ks,
        .fallback_serial = h_fbs, .fallback_periodic = h_fbp, .fallback_udp = h_fbu,
        .log = h_log,
    };
    struct mc_env env = {0};

    memset(f, 0, sizeof *f);
    f->link = true;
    f->answer_ok = true;
    env.ctrl_panel = panel;
    env.audio_quality = 7;
    env.negotiated_coding = 3;
    env.jitter_delay_ms = 40;
    CHECK(mc_init(c, mode, &hal, &env));
}

static void feed(struct fake *f, const char *s)
{
    f->in_len = strlen(s);
    memcpy(f->in, s, f->in_len);
    f->in_pos = 0;
}

static void ms(struct mc_ctx *c, unsigned n)
{
    while (n--) {
        mc_tick_ms(c);
    }
}

static size_t xlate(struct mc_ctx *c, bool udp, const char *in, char *out)
{
    uint8_t buf[MC_LINE_CAP] = {0};
    size_t n = strlen(in);
    size_t r;

    memcpy(buf, in, n);
    r = mc_yaesu_translate(c, udp, buf, n);
    memcpy(out, buf, r);
    out[r] = '\0';
    return r;
}

/* ---------------------------------------------------------------------------------- */

/* ---- helpers for the tests -------------------------------------------------------- */

static bool has(const char *hay, const char *needle)
{
    return strstr(hay, needle) != NULL;
}

static void periodic_n(struct mc_ctx *c, int n)
{
    while (n-- > 0) {
        mc_periodic(c);
    }
}

static void ser_expect(struct fake *f, const char *text)
{
    CHECK_EQ_INT((long long)strlen(text), (long long)f->ser_len);
    CHECK(f->ser_len == strlen(text) && memcmp(f->ser, text, f->ser_len) == 0);
}

/* ---- init / start ----------------------------------------------------------------- */

static void test_init_start(void)
{
    struct fake f;
    struct mc_ctx c;
    struct mc_hal hal;
    struct mc_env env = {0};

    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    memset(&hal, 0, sizeof hal);
    CHECK(!mc_init(&c, (enum mc_mode)9, &hal, &env));
    CHECK(!mc_init(&c, (enum mc_mode)15, &hal, &env));
    CHECK(!mc_init(NULL, MC_MODE_YAESU_TWIN, &hal, &env));
    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    CHECK_EQ_INT(MC_YAESU_FT2000, c.local_model);
    CHECK_EQ_INT(MC_YAESU_FT2000, c.remote_model);
    CHECK_EQ_INT(0x80, c.vf_level[0]);
    CHECK_EQ_INT(0xffff, c.rg_last[1]);
    CHECK_EQ_INT(1000, c.comm_test);

    setup(&f, &c, MC_MODE_TRANSPARENT, true);
    mc_start(&c);
    CHECK_EQ_STR("KEY1;", f.ev);
    setup(&f, &c, MC_MODE_ID_E880, false);
    mc_start(&c);
    CHECK_EQ_STR("MICINIT;PDIR;", f.ev);
    setup(&f, &c, MC_MODE_ID_E880, true);
    mc_start(&c);
    CHECK_EQ_STR("MICINIT;", f.ev);
    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    mc_start(&c);
    CHECK_EQ_STR("", f.ev);
}

/* ---- Yaesu translator ------------------------------------------------------------- */

static void test_yaesu_id(void)
{
    struct fake f;
    struct mc_ctx c;
    char out[MC_LINE_CAP];
    static const struct {
        const char *id;
        int model;
    } cases[] = {{"ID0100;", MC_YAESU_FT9000}, {"ID0199;", MC_YAESU_FT9000},
                 {"ID0300;", MC_YAESU_FT950},  {"ID0349;", MC_YAESU_FT950},
                 {"ID0350;", MC_YAESU_FT5000}, {"ID0399;", MC_YAESU_FT5000},
                 {"ID0240;", MC_YAESU_FT450},  {"ID0249;", MC_YAESU_FT450},
                 {"ID0250;", MC_YAESU_FT450},  {"ID0251;", MC_YAESU_FT2000},
                 {"ID0400;", MC_YAESU_FT2000}, {"ID0099;", MC_YAESU_FT2000},
                 {"ID0310;", MC_YAESU_FT950},  {"ID0120;", MC_YAESU_FT9000},
                 {"ID0362;", MC_YAESU_FT5000}, {"ID0244;", MC_YAESU_FT450}};
    size_t i;

    for (i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        for (int panel = 0; panel < 2; ++panel) {
            setup(&f, &c, MC_MODE_YAESU_TWIN, panel != 0);
            c.local_model = c.remote_model = 0;
            CHECK_EQ_INT(7, xlate(&c, false, cases[i].id, out)); /* serial: forwarded */
            CHECK_EQ_INT(cases[i].model, c.local_model);
            CHECK_EQ_INT(0, c.remote_model);
            CHECK_EQ_INT(0, xlate(&c, true, cases[i].id, out)); /* udp: absorbed */
            CHECK_EQ_INT(cases[i].model, c.remote_model);
        }
    }
}

static void test_yaesu_panel(void)
{
    struct fake f;
    struct mc_ctx c;
    char out[MC_LINE_CAP];

    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    CHECK_EQ_INT(12, xlate(&c, false, "FA014250000;", out));
    CHECK_EQ_STR("FA014250000;", out);
    CHECK_EQ_INT(1, c.band[0]); /* digits "01" */
    CHECK_EQ_INT(12, xlate(&c, false, "FB021000000;", out));
    CHECK_EQ_INT(2, c.band[1]);

    /* IF: becomes FA + clarifier restore string; offset sign selects RU/RD */
    CHECK_EQ_INT(21, xlate(&c, false, "IF00114250000+0123000000;", out));
    CHECK_EQ_STR("FA14250000;RC;RU0123;", out);
    CHECK_EQ_INT(22, xlate(&c, false, "FA014250000;", out));
    CHECK_EQ_STR("FA014250000;RC;RU0123;", out);
    xlate(&c, false, "IF00114250000-0050000000;", out);
    CHECK_EQ_STR("FA14250000;RC;RD0050;", out);
    xlate(&c, false, "IF00114250000+0000000000;", out);
    CHECK_EQ_STR("FA14250000;RC;", out);
    xlate(&c, false, "FA014250000;", out);
    CHECK_EQ_STR("FA014250000;", out); /* clear string is not appended */

    /* 50 ms echo hold after a TS toggle swallows FA/FB/IF/RT */
    c.hold_ms = 10;
    CHECK_EQ_INT(0, xlate(&c, false, "FA014250000;", out));
    CHECK_EQ_INT(0, xlate(&c, false, "FB014250000;", out));
    CHECK_EQ_INT(0, xlate(&c, false, "IF00114250000+0000000000;", out));
    CHECK_EQ_INT(0, xlate(&c, false, "RT1;", out));
    c.hold_ms = 0;
    CHECK_EQ_INT(4, xlate(&c, false, "RT1;", out));

    /* FT: shifted unless the far end is an FT-450 */
    c.remote_model = MC_YAESU_FT2000;
    xlate(&c, false, "FT0;", out);
    CHECK_EQ_STR("FT2;", out);
    c.remote_model = MC_YAESU_FT450;
    xlate(&c, false, "FT0;", out);
    CHECK_EQ_STR("FT0;", out);

    xlate(&c, false, "GT06;", out);
    CHECK_EQ_STR("GT04;", out);
    xlate(&c, false, "GT04;", out);
    CHECK_EQ_STR("GT04;", out);
    xlate(&c, false, "GT03;", out);
    CHECK_EQ_STR("GT03;", out);

    /* MS remap FT-9000 -> FT-5000 only */
    c.local_model = MC_YAESU_FT9000;
    c.remote_model = MC_YAESU_FT5000;
    {
        static const char *const in[] = {"MS0;", "MS1;", "MS2;", "MS3;", "MS4;", "MS5;"};
        static const char *const want[] = {"MS2;", "MS1;", "MS4;", "MS3;", "MS0;", "MS5;"};

        for (size_t i = 0; i < 6; ++i) {
            xlate(&c, false, in[i], out);
            CHECK_EQ_STR(want[i], out);
        }
    }
    xlate(&c, false, "CA0200;", out);
    CHECK_EQ_STR("CA0100;", out);
    xlate(&c, false, "CA0050;", out);
    CHECK_EQ_STR("CA0050;", out);
    xlate(&c, false, "SF01;", out);
    CHECK_EQ_STR("SF00;", out);
    xlate(&c, false, "SF00;", out);
    CHECK_EQ_STR("SF00;", out);
    c.remote_model = MC_YAESU_FT2000;
    xlate(&c, false, "MS0;", out);
    CHECK_EQ_STR("MS0;", out);

    /* PC/PL/VG: FT-950 scale 0..100 to 0..255 */
    c.local_model = MC_YAESU_FT950;
    xlate(&c, false, "PC100;", out);
    CHECK_EQ_STR("PC255;", out);
    xlate(&c, false, "PL050;", out);
    CHECK_EQ_STR("PL127;", out);
    xlate(&c, false, "VG001;", out);
    CHECK_EQ_STR("VG002;", out);
    c.remote_model = MC_YAESU_FT950;
    xlate(&c, false, "PC100;", out);
    CHECK_EQ_STR("PC100;", out);

    /* RF */
    {
        static const char *const in[] = {"RF03;", "RF04;", "RF06;", "RF07;", "RF08;", "RF09;"};
        static const char *const want[] = {"RF03;", "RF00;", "RF00;", "RF04;", "RF05;", "RF00;"};

        for (size_t i = 0; i < 6; ++i) {
            xlate(&c, false, in[i], out);
            CHECK_EQ_STR(want[i], out);
        }
    }
    CHECK_EQ_INT(4, xlate(&c, false, "RO00;", out));
    CHECK_EQ_STR("RO0;", out);

    /* dropped command families */
    CHECK_EQ_INT(0, xlate(&c, false, "RM0123;", out));
    CHECK_EQ_INT(0, xlate(&c, true, "TX1;", out));
    CHECK_EQ_INT(0, xlate(&c, false, "SM0123;", out));
    CHECK_EQ_INT(0, xlate(&c, false, "?;", out));
    CHECK_EQ_INT(4, xlate(&c, false, "MD2;", out));
}

static void test_yaesu_panel_ps_rg(void)
{
    struct fake f;
    struct mc_ctx c;
    char out[MC_LINE_CAP];

    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    /* PS from the rig is forwarded at most once per 10 s */
    CHECK_EQ_INT(4, xlate(&c, false, "PS1;", out));
    CHECK_EQ_INT(0, xlate(&c, false, "PS1;", out));
    ms(&c, 9999);
    CHECK_EQ_INT(0, xlate(&c, false, "PS1;", out));
    ms(&c, 1);
    CHECK_EQ_INT(4, xlate(&c, false, "PS1;", out));
    /* PS from the radio unit is never passed on; PS1 restarts the init sequence */
    c.init_index = 40;
    c.init_done = true;
    CHECK_EQ_INT(0, xlate(&c, true, "PS0;", out));
    CHECK_EQ_INT(40, c.init_index);
    CHECK_EQ_INT(0, xlate(&c, true, "PS1;", out));
    CHECK_EQ_INT(0, c.init_index);
    CHECK(!c.init_done);

    /* RG from the unit: only after init, then blocked for 500 ms, echo suppressed */
    c.init_done = false;
    CHECK_EQ_INT(0, xlate(&c, true, "RG0123;", out));
    c.init_done = true;
    CHECK_EQ_INT(7, xlate(&c, true, "RG0123;", out));
    CHECK_EQ_STR("RG0123;", out);
    CHECK_EQ_INT(123, c.rg_cur[0]);
    CHECK_EQ_INT(0, xlate(&c, true, "RG0100;", out)); /* inside the 500 ms block */
    CHECK_EQ_INT(0, xlate(&c, false, "RG0123;", out)); /* echo of our own set: suppressed */
    CHECK_EQ_INT(0xffff, c.rg_cur[0]);
    CHECK_EQ_INT(123, c.rg_prev[0]);
    CHECK_EQ_INT(0, c.rg_block_ms[0]);
    CHECK_EQ_INT(0, xlate(&c, false, "RG0123;", out)); /* late echo: ack-old */
    CHECK_EQ_INT(0xffff, c.rg_prev[0]);
    /* a real knob turn: the first change of a burst is eaten, the next ones pass */
    CHECK_EQ_INT(0, xlate(&c, false, "RG0050;", out));
    CHECK_EQ_INT(500, c.rg_skip_ms[0]);
    CHECK_EQ_INT(7, xlate(&c, false, "RG0051;", out));
    CHECK_EQ_INT(0, xlate(&c, false, "RG1051;", out)); /* other receiver has its own state */
    CHECK_EQ_INT(500, c.rg_skip_ms[1]);
}

static void test_yaesu_unit(void)
{
    struct fake f;
    struct mc_ctx c;
    char out[MC_LINE_CAP];

    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    /* radio replies are mostly swallowed, panel traffic passes */
    CHECK_EQ_INT(0, xlate(&c, false, "FA014250000;", out));
    CHECK_EQ_INT(1, c.band[0]);
    CHECK_EQ_INT(12, xlate(&c, true, "FA014250000;", out));
    CHECK_EQ_INT(0, xlate(&c, false, "PS1;", out));
    CHECK_EQ_INT(0, xlate(&c, true, "PS1;", out));
    xlate(&c, false, "MS1;", out);
    CHECK_EQ_INT('1', c.meter_select);
    xlate(&c, false, "FR0;", out);
    CHECK_EQ_STR("FR0;", c.fr_string);
    c.rg_last[0] = 7;
    xlate(&c, true, "RG1100;", out);
    CHECK_EQ_INT(0xffff, c.rg_last[1]);
    CHECK_EQ_INT(7, c.rg_last[0]);

    /* TX2 -> TX1 in both directions */
    CHECK_EQ_INT(4, xlate(&c, false, "TX2;", out));
    CHECK_EQ_STR("TX1;", out);
    CHECK_EQ_INT(4, xlate(&c, true, "TX0;", out));
    CHECK_EQ_STR("TX0;", out);

    /* meter replies become RG commands via the Hamlib S-meter calibration curve, once per change */
    c.local_model = MC_YAESU_FT950;
    c.remote_model = MC_YAESU_FT2000;
    c.rg_last[0] = 0xffff;
    CHECK_EQ_INT(7, xlate(&c, false, "RM0000;", out));
    CHECK_EQ_STR("RG0255;", out);
    CHECK_EQ_INT(0, xlate(&c, false, "RM0000;", out)); /* unchanged: nothing */
    CHECK_EQ_INT(7, xlate(&c, false, "RM0128;", out));
    CHECK_EQ_STR("RG0136;", out);                      /* NewCAT curve: S9 is at 130 -> 134, 128 -> 136 */
    CHECK_EQ_INT(7, xlate(&c, false, "RM0130;", out));
    CHECK_EQ_STR("RG0134;", out);                      /* S9 (0 dB of -54..+60 dB) */
    CHECK_EQ_INT(7, xlate(&c, false, "RM0255;", out));
    CHECK_EQ_STR("RG0000;", out);                      /* S9+60 -> minimum RF gain */
    c.remote_model = MC_YAESU_FT450;
    CHECK_EQ_INT(7, xlate(&c, false, "RM0010;", out));
    CHECK_EQ_STR("RG0255;", out);                      /* FT-450 S0 anchor at 10 */
    CHECK_EQ_INT(7, xlate(&c, false, "RM0125;", out));
    CHECK_EQ_STR("RG0128;", out);                      /* FT-450 S9 midpoint at 125 */
    CHECK_EQ_INT(7, xlate(&c, false, "RM0128;", out));
    CHECK_EQ_STR("RG0124;", out);
    CHECK_EQ_INT(7, xlate(&c, false, "RM0240;", out));
    CHECK_EQ_STR("RG0000;", out);                      /* FT-450 +60 anchor at 240 */
    c.remote_model = MC_YAESU_FT950;
    CHECK_EQ_INT(7, xlate(&c, false, "RM0200;", out));
    CHECK_EQ_STR("RG0060;", out);

    /* Monotonicity across 0..255 for both curves */
    static const uint8_t models[] = {MC_YAESU_FT450, MC_YAESU_FT2000};
    for (size_t mi = 0; mi < sizeof models / sizeof models[0]; ++mi) {
        uint8_t prev = 255;
        c.remote_model = models[mi];
        c.rg_last[0] = 0xffff;
        for (unsigned m = 0; m <= 255; ++m) {
            char cmd[12];
            snprintf(cmd, sizeof cmd, "RM0%03u;", m);
            size_t len = xlate(&c, false, cmd, out);
            if (len > 0) {
                uint8_t rg = (uint8_t)atoi(out + 3);
                CHECK(rg <= prev);
                prev = rg;
            }
        }
        CHECK_EQ_INT(0, prev);
    }
}

static void test_yaesu_unit_special(void)
{
    struct fake f;
    struct mc_ctx c;
    char out[MC_LINE_CAP];

    setup(&f, &c, MC_MODE_YAESU_TWIN, false);

    /* FT-9000 meter format RMppvvv: P2 = 0 -> RG0, otherwise RG1 */
    c.local_model = MC_YAESU_FT9000;
    c.remote_model = MC_YAESU_FT2000;
    CHECK_EQ_INT(7, xlate(&c, false, "RM00128;", out));
    CHECK_EQ_STR("RG0136;", out);
    CHECK_EQ_INT(7, xlate(&c, false, "RM01128;", out));
    CHECK_EQ_STR("RG1136;", out);
    c.remote_model = MC_YAESU_FT450;
    CHECK_EQ_INT(7, xlate(&c, false, "RM01128;", out));
    CHECK_EQ_STR("RG1124;", out);
    c.local_model = MC_YAESU_FT950;
    c.remote_model = MC_YAESU_FT2000;
    CHECK_EQ_INT(7, xlate(&c, false, "SM1128;", out));
    CHECK_EQ_STR("RG1136;", out);
    CHECK_EQ_INT(0, xlate(&c, false, "SM1128;", out));

    /* AN rx ant rxant: P3 (s[4]) decides whether the second command follows */
    c.local_model = MC_YAESU_FT950;
    CHECK_EQ_INT(5, xlate(&c, true, "AN011;", out));
    CHECK_EQ_STR("AN01;", out);
    c.local_model = MC_YAESU_FT2000;
    c.an_last[0] = c.an_last[1] = 0;
    CHECK_EQ_INT(10, xlate(&c, true, "AN011;", out));
    CHECK_EQ_STR("AN01;AN05;", out);
    CHECK_EQ_INT(5, xlate(&c, true, "AN011;", out)); /* P3 unchanged since last time */
    CHECK_EQ_INT(10, xlate(&c, true, "AN111;", out));
    CHECK_EQ_STR("AN11;AN15;", out);
    CHECK_EQ_INT(10, xlate(&c, true, "AN010;", out)); /* P3 changed for receiver 0 */
    c.local_model = MC_YAESU_FT5000;
    c.remote_model = MC_YAESU_FT5000;
    CHECK_EQ_INT(10, xlate(&c, true, "AN011;", out)); /* P3 == '1' */
    CHECK_EQ_STR("AN01;AN05;", out);
    CHECK_EQ_INT(5, xlate(&c, true, "AN010;", out));
    c.remote_model = MC_YAESU_FT2000; /* FT-2000 far end: duplicated for receiver 1 */
    CHECK_EQ_INT(20, xlate(&c, true, "AN011;", out));
    CHECK_EQ_STR("AN01;AN05;AN11;AN15;", out);
    CHECK_EQ_INT(10, xlate(&c, true, "AN020;", out));
    CHECK_EQ_STR("AN02;AN12;", out);
    CHECK_EQ_INT(0, xlate(&c, false, "AN011;", out)); /* reply from the radio: swallowed */

    /* VS on an FT-950 appends the remembered FR */
    c.local_model = MC_YAESU_FT950;
    xlate(&c, false, "FR0;", out);
    CHECK_EQ_INT(8, xlate(&c, true, "VS0;", out));
    CHECK_EQ_STR("VS0;FR0;", out);
    c.local_model = MC_YAESU_FT450;
    CHECK_EQ_INT(4, xlate(&c, true, "VS0;", out));
    CHECK_EQ_INT(4, xlate(&c, true, "MD2;", out));
    CHECK_EQ_INT(0, xlate(&c, false, "MD2;", out));

    /* VF: absolute level -> relative steps */
    CHECK_EQ_INT(0, xlate(&c, false, "VF11128;", out)); /* radio report: stored, swallowed */
    CHECK_EQ_INT(128, c.vf_level[1]);
    CHECK(c.vf_known[1]);
    xlate(&c, true, "VF11200;", out);
    /* diff 72, band 0 -> span 41, half 20: (20+720)/41 = 18 steps = 9 + 9 */
    CHECK_EQ_STR("VF11+9;VF11+9;VF1;", out);
    xlate(&c, true, "VF11100;", out);
    /* diff 28: (20+280)/41 = 7 steps, negative */
    CHECK_EQ_STR("VF11-7;VF1;", out);
    c.band[1] = 12; /* 10..17: span 0x55 half 0x2a */
    xlate(&c, true, "VF11200;", out);
    /* diff 72: (42+720)/85 = 8 */
    CHECK_EQ_STR("VF11+8;VF1;", out);
    c.band[1] = 20; /* >= 0x12: span 0x7f half 0x3f */
    xlate(&c, true, "VF11200;", out);
    /* diff 72: (63+720)/127 = 6 */
    CHECK_EQ_STR("VF11+6;VF1;", out);
    xlate(&c, true, "VF10000;", out);
    CHECK_EQ_STR("VF10+0;VF1;", out);
    xlate(&c, true, "VF12000;", out);
    CHECK_EQ_STR("VF12+0;VF1;", out);
    xlate(&c, true, "VF13000;", out);
    CHECK_EQ_STR("VF1;", out);
    xlate(&c, false, "VF10000;", out); /* P2=0 from radio: level unknown again */
    CHECK(!c.vf_known[1]);
    xlate(&c, true, "VF11128;", out);
    CHECK_EQ_STR("VF11+0;VF1;", out); /* first command resets the radio side, no steps */
}

/* ---- K3 translator ----------------------------------------------------------------- */

/* A line longer than the copy that is parsed: cut and terminated (found by the address sanitizer when it is not). */
static void test_long_lines_are_terminated(void)
{
    struct mc_ctx c;

    memset(&c, 0, sizeof c);
    for (size_t n = 18; n <= 50; ++n) {
        uint8_t buf[MC_LINE_CAP] = {0};
        memset(buf, '1', n);
        memcpy(buf, "ID", 2);
        (void)mc_yaesu_translate(&c, true, buf, n);
        memset(buf, '1', n);
        memcpy(buf, "ID", 2);
        CHECK_EQ_INT(0, (int)mc_k3_translate(&c, true, buf, n));   /* no K3 identification */
    }
}

static void test_k3(void)
{
    struct fake f;
    struct mc_ctx c;
    uint8_t buf[MC_LINE_CAP];

    setup(&f, &c, MC_MODE_K3_TWIN, true);
    c.k3_local = c.k3_remote = false;
    memcpy(buf, "ID017;", 6);
    CHECK_EQ_INT(6, mc_k3_translate(&c, false, buf, 6));
    CHECK(c.k3_local);
    CHECK(!c.k3_remote);
    memcpy(buf, "ID017;", 6);
    CHECK_EQ_INT(0, mc_k3_translate(&c, true, buf, 6));
    CHECK(c.k3_remote);
    memcpy(buf, "ID022;", 6);
    CHECK_EQ_INT(6, mc_k3_translate(&c, false, buf, 6)); /* other model: pass, flags kept */
    CHECK_EQ_INT(0, mc_k3_translate(&c, true, buf, 6));

    /* panel: PS limited to one per 10 s; PS1 from the unit restarts the master init */
    memcpy(buf, "PS1;", 4);
    CHECK_EQ_INT(4, mc_k3_translate(&c, false, buf, 4));
    CHECK_EQ_INT(0, mc_k3_translate(&c, false, buf, 4));
    c.init_index = 2;
    c.init_done = true;
    CHECK_EQ_INT(0, mc_k3_translate(&c, true, buf, 4));
    CHECK_EQ_INT(0, c.init_index);
    CHECK(!c.init_done);
    /* KS digits go to the keyer when the sync flag is on and are not forwarded */
    memcpy(buf, "KS020;", 6);
    CHECK_EQ_INT(6, mc_k3_translate(&c, false, buf, 6));
    c.env.keyer_speed_sync = true;
    CHECK_EQ_INT(0, mc_k3_translate(&c, false, buf, 6));
    CHECK_EQ_STR("KS20;", f.ev);
    memcpy(buf, "KS;", 3);
    CHECK_EQ_INT(0, mc_k3_translate(&c, false, buf, 3)); /* any KS is eaten when synced */
    /* radio unit: PS dropped both ways */
    setup(&f, &c, MC_MODE_K3_TWIN, false);
    memcpy(buf, "PS1;", 4);
    CHECK_EQ_INT(0, mc_k3_translate(&c, false, buf, 4));
    CHECK_EQ_INT(0, mc_k3_translate(&c, true, buf, 4));
    memcpy(buf, "FA00014250000;", 14);
    CHECK_EQ_INT(14, mc_k3_translate(&c, true, buf, 14));
}

/* ---- mode 10 / 14 serial ---------------------------------------------------------- */

static void clear(struct fake *f)
{
    f->ev[0] = '\0';
    f->log[0] = '\0';
    f->ser_len = 0;
}

static void test_mode10_serial_unit(void)
{
    struct fake f;
    struct mc_ctx c;

    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    f.call = MC_CALL_IN_CALL;
    c.radio_alive = true;
    /* poll text depends on the local model */
    ms(&c, 100);
    mc_serial_poll(&c);
    ser_expect(&f, "RM0;SM1;");
    CHECK_EQ_INT(0, c.ms_since_poll);
    ms(&c, 99);
    clear(&f);
    mc_serial_poll(&c);
    ser_expect(&f, "");
    ms(&c, 1);
    c.local_model = MC_YAESU_FT9000;
    mc_serial_poll(&c);
    ser_expect(&f, "RM00;RM01;");
    clear(&f);
    c.local_model = MC_YAESU_FT450;
    ms(&c, 100);
    mc_serial_poll(&c);
    ser_expect(&f, "RM0;");
    clear(&f);
    c.local_model = MC_YAESU_FT950;
    ms(&c, 100);
    mc_serial_poll(&c);
    ser_expect(&f, "RM0;"); /* receiving */
    clear(&f);
    c.ptt_state = 1;
    {
        static const struct {
            char sel;
            const char *text;
        } sel[] = {{'0', "RM3;"}, {'1', "RM4;"}, {'3', "RM6;"}, {'2', "RM0;"}};

        for (size_t i = 0; i < 4; ++i) {
            c.meter_select = sel[i].sel;
            ms(&c, 100);
            mc_serial_poll(&c);
            ser_expect(&f, sel[i].text);
            clear(&f);
        }
    }
    /* no poll while the radio is silent or outside a call */
    c.radio_alive = false;
    ms(&c, 100);
    mc_serial_poll(&c);
    ser_expect(&f, "");
    c.radio_alive = true;
    f.call = MC_CALL_IDLE;
    ms(&c, 100);
    mc_serial_poll(&c);
    ser_expect(&f, "");

    /* rx timeout: 5 s, or 12 s in slow mode */
    f.call = MC_CALL_IN_CALL;
    c.ms_since_rx = 0;
    ms(&c, 5000);
    mc_serial_poll(&c);
    CHECK(c.radio_alive);
    ms(&c, 1);
    mc_serial_poll(&c);
    CHECK(!c.radio_alive);
    c.radio_alive = true;
    c.env.slow_poll = true;
    c.ms_since_rx = 0;
    ms(&c, 12000);
    mc_serial_poll(&c);
    CHECK(c.radio_alive);
    ms(&c, 1);
    mc_serial_poll(&c);
    CHECK(!c.radio_alive);
}

static void test_mode10_serial_frames(void)
{
    struct fake f;
    struct mc_ctx c;

    /* radio unit: antenna switch sees the raw frame, ID is forwarded, PS is not */
    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    f.call = MC_CALL_IN_CALL;
    feed(&f, "ID0300;");
    mc_serial_poll(&c);
    CHECK_EQ_STR("ANT[ID0300;]UDP0[ID0300;]", f.ev);
    CHECK_EQ_INT(MC_YAESU_FT950, c.local_model);
    CHECK(c.radio_alive);
    CHECK_EQ_INT(0, c.rx_len);
    clear(&f);
    feed(&f, "PS0;");
    mc_serial_poll(&c);
    CHECK_EQ_STR("ANT[PS0;]", f.ev);
    CHECK(!c.radio_alive);
    feed(&f, "PS1;");
    mc_serial_poll(&c);
    CHECK(c.radio_alive);
    /* non printable bytes are dropped, one frame per call */
    clear(&f);
    feed(&f, "I\r\nD0\x01" "300;ID0300;");
    mc_serial_poll(&c);
    CHECK_EQ_STR("ANT[ID0300;]UDP0[ID0300;]", f.ev);
    clear(&f);
    mc_serial_poll(&c);
    CHECK_EQ_STR("ANT[ID0300;]UDP0[ID0300;]", f.ev);
    /* not in a call: nothing is sent, frame is still consumed */
    clear(&f);
    f.call = MC_CALL_IDLE;
    feed(&f, "ID0300;");
    mc_serial_poll(&c);
    CHECK_EQ_STR("ANT[ID0300;]", f.ev);

    /* panel: translated frame goes out, activity flag set, no antenna switch */
    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    f.call = MC_CALL_IN_CALL;
    feed(&f, "FA014250000;");
    mc_serial_poll(&c);
    CHECK_EQ_STR("UDP0[FA014250000;]", f.ev);
    CHECK_EQ_INT(2, c.panel_activity);
    clear(&f);
    feed(&f, "TS0;"); /* dropped by the panel filter */
    mc_serial_poll(&c);
    CHECK_EQ_STR("", f.ev);

    /* COM1 mirroring when COM2 mode is 9 */
    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    f.call = MC_CALL_IN_CALL;
    c.env.com2_mode = 9;
    c.env.com1_mode = 6;
    feed(&f, "MD2;");
    mc_serial_poll(&c);
    CHECK_EQ_STR("MIR1[MD2;]UDP0[MD2;]", f.ev);
    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    f.call = MC_CALL_IN_CALL;
    c.env.com2_mode = 9;
    c.env.com1_mode = 7;
    feed(&f, "MD2;");
    mc_serial_poll(&c);
    CHECK_EQ_STR("MIR1[MD2;]UDP3[MD2;]ANT[MD2;]", f.ev);

    /* over-long line is reset */
    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    {
        char junk[300];

        memset(junk, 'A', sizeof junk - 1);
        junk[sizeof junk - 1] = '\0';
        feed(&f, junk);
        f.in_len = 0xf9 + 3;
        mc_serial_poll(&c);
        CHECK(has(f.log, "COM0 receive buffer full"));
        CHECK(c.rx_len <= 0xf9);
    }

    /* FT-950 panel: TS follows PTT, then 50 ms echo hold */
    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    c.local_model = MC_YAESU_FT950;
    c.ptt_state = 1;
    mc_serial_poll(&c);
    ser_expect(&f, "TS1;");
    CHECK_EQ_INT(50, c.hold_ms);
    clear(&f);
    mc_serial_poll(&c);
    ser_expect(&f, "");
    c.ptt_state = 0;
    mc_serial_poll(&c);
    ser_expect(&f, "TS0;");
    clear(&f);
    c.env.keyer_ptt = true;
    mc_serial_poll(&c);
    ser_expect(&f, "TS1;");

    /* fallback to the mode 4 handler */
    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    c.env.peer_fallback = true;
    mc_serial_poll(&c);
    mc_periodic(&c);
    mc_udp_rx(&c, (const uint8_t *)"\0x", 2);
    CHECK_EQ_STR("FBSER;FBPER;FBUDP;", f.ev);
}

static void test_mode14_serial(void)
{
    struct fake f;
    struct mc_ctx c;

    setup(&f, &c, MC_MODE_K3_TWIN, true);
    f.call = MC_CALL_IDLE;
    ms(&c, 499);
    mc_serial_poll(&c);
    ser_expect(&f, "");
    ms(&c, 1);
    mc_serial_poll(&c);
    ser_expect(&f, "PS;");
    /* radio unit polls only in a call */
    setup(&f, &c, MC_MODE_K3_TWIN, false);
    ms(&c, 500);
    mc_serial_poll(&c);
    ser_expect(&f, "");
    f.call = MC_CALL_IN_CALL;
    ms(&c, 500);
    mc_serial_poll(&c);
    ser_expect(&f, "PS;");

    /* alive tracking: PS0; kills, a longer frame revives, short ones do not */
    c.radio_alive = true;
    feed(&f, "PS0;");
    mc_serial_poll(&c);
    CHECK(!c.radio_alive);
    feed(&f, "KS;");
    mc_serial_poll(&c);
    CHECK(!c.radio_alive);
    feed(&f, "FA00014250000;");
    clear(&f);
    mc_serial_poll(&c);
    CHECK(c.radio_alive);
    CHECK_EQ_STR("ANT[FA00014250000;]", f.ev); /* unit: not a local command, not forwarded */
    clear(&f);
    feed(&f, "KS020;");
    mc_serial_poll(&c);
    CHECK_EQ_STR("UDP0[KS020;]", f.ev); /* local command */
    clear(&f);
    feed(&f, "ID017;");
    mc_serial_poll(&c);
    CHECK_EQ_STR("ANT[ID017;]", f.ev); /* K3 id kept locally, not a local command */
    CHECK_EQ_INT(0, c.rx_len);
    /* frames shorter than two bytes are dropped */
    clear(&f);
    feed(&f, ";");
    mc_serial_poll(&c);
    CHECK_EQ_STR("", f.ev);
    /* timeout is 3 s */
    c.radio_alive = true;
    c.ms_since_rx = 0;
    ms(&c, 3000);
    mc_serial_poll(&c);
    CHECK(c.radio_alive);
    ms(&c, 1);
    mc_serial_poll(&c);
    CHECK(!c.radio_alive);

    /* panel forwards PS and local commands only */
    setup(&f, &c, MC_MODE_K3_TWIN, true);
    f.call = MC_CALL_IN_CALL;
    feed(&f, "FA00014250000;");
    mc_serial_poll(&c);
    CHECK_EQ_STR("", f.ev);
    feed(&f, "PS1;");
    mc_serial_poll(&c);
    CHECK_EQ_STR("UDP0[PS1;]", f.ev);
    CHECK_EQ_INT(2, c.panel_activity);
    clear(&f);
    c.env.com2_mode = 6;
    c.env.com1_mode = 6;
    feed(&f, "FA00014250000;");
    mc_serial_poll(&c);
    CHECK_EQ_STR("MIR1[FA00014250000;]MIR2[FA00014250000;]", f.ev);
    clear(&f);
    feed(&f, "KS020;"); /* local command: not mirrored */
    mc_serial_poll(&c);
    CHECK_EQ_STR("UDP0[KS020;]", f.ev);
}

static void test_cat_udp_rx(void)
{
    struct fake f;
    struct mc_ctx c;
    static const uint8_t dg[] = {0x00, 'M', 'D', '2', ';'};
    static const uint8_t ctl[] = {0x01, 0xff, 0xff, 0xff};
    static const uint8_t id[] = {0x00, 'I', 'D', '0', '3', '0', '0', ';'};
    uint8_t big[0xfe];

    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    f.call = MC_CALL_IN_CALL;
    f.dispatch_type_consumed = 1;
    c.led_error_shown = true;
    mc_udp_rx(&c, dg, sizeof dg);
    ser_expect(&f, "MD2;");
    CHECK_EQ_STR("<>", f.ev);
    CHECK_EQ_INT(180, c.activity);
    CHECK(!c.led_error_shown);
    CHECK_EQ_INT(MC_LED_SOLID, f.led_call);
    clear(&f);
    mc_udp_rx(&c, ctl, sizeof ctl);
    CHECK_EQ_STR("", f.ev);
    mc_udp_rx(&c, id, sizeof id); /* ID absorbed: sets the remote model */
    CHECK_EQ_STR("", f.ev);
    CHECK_EQ_INT(MC_YAESU_FT950, c.remote_model);
    memset(big, 'A', sizeof big);
    big[0] = 0;
    mc_udp_rx(&c, big, 0xfd); /* > 0xfc: dropped */
    CHECK(has(f.log, "datagram too long"));
    CHECK_EQ_INT(0, (int)f.ser_len);
    f.call = MC_CALL_IDLE;
    mc_udp_rx(&c, dg, sizeof dg);
    CHECK_EQ_INT(0, (int)f.ser_len);

    /* a datagram with only the type byte still counts as traffic from the panel (the
     * activity timer is set and the error blink cleared before the payload is looked at) and writes nothing */
    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    f.call = MC_CALL_IN_CALL;
    f.dispatch_type_consumed = 1;
    c.led_error_shown = true;
    mc_udp_rx(&c, (const uint8_t *)"\0", 1);
    CHECK_EQ_INT(180, c.activity);
    CHECK(!c.led_error_shown);
    CHECK_EQ_INT(0, (int)f.ser_len);

    /* K3 radio unit: PS from the panel is dropped, other frames written */
    setup(&f, &c, MC_MODE_K3_TWIN, false);
    f.call = MC_CALL_IN_CALL;
    mc_udp_rx(&c, (const uint8_t *)"\0PS1;", 5);
    CHECK_EQ_INT(0, (int)f.ser_len);
    mc_udp_rx(&c, (const uint8_t *)"\0FA;", 4);
    ser_expect(&f, "FA;");
}

/* ---- mode 11 ---------------------------------------------------------------------- */

static void test_mode11_pipe(void)
{
    struct fake f;
    struct mc_ctx c;
    static const uint8_t dg[] = {0x00, 'x', 'y'};

    setup(&f, &c, MC_MODE_TRANSPARENT, false);
    feed(&f, "AB");
    mc_serial_poll(&c); /* not in a call: bytes stay in the UART buffer */
    CHECK_EQ_INT(0, f.in_pos == 0 ? 0 : 1);
    CHECK_EQ_STR("", f.ev);
    f.call = MC_CALL_IN_CALL;
    mc_serial_poll(&c); /* one datagram per byte */
    CHECK_EQ_STR("UDP0[A]UDP0[B]", f.ev);

    clear(&f);
    c.led_error_shown = true;
    mc_udp_rx(&c, dg, sizeof dg); /* radio unit: raw bytes, no direction bracket */
    CHECK_EQ_STR("", f.ev);
    ser_expect(&f, "xy");
    CHECK(!c.led_error_shown);
    CHECK_EQ_INT(0, c.activity); /* mode 11 does not load the activity timer */

    setup(&f, &c, MC_MODE_TRANSPARENT, true);
    f.call = MC_CALL_IN_CALL;
    mc_udp_rx(&c, dg, sizeof dg);
    CHECK_EQ_STR("<>", f.ev);
    ser_expect(&f, "xy");
}

/* A datagram that holds only the type byte is not dropped by modes 11 and 12. */
static void test_pipe_modes_type_only_datagram(void)
{
    struct fake f;
    struct mc_ctx c;
    static const uint8_t dg[] = {0x00};

    setup(&f, &c, MC_MODE_TRANSPARENT, true);
    f.call = MC_CALL_IN_CALL;
    mc_udp_rx(&c, dg, sizeof dg);
    CHECK_EQ_STR("<>", f.ev); /* the panel pulses the direction bracket without bytes */

    setup(&f, &c, MC_MODE_DX_SR8, true);
    f.call = MC_CALL_IN_CALL;
    mc_udp_rx(&c, dg, sizeof dg);
    CHECK_EQ_STR("<>", f.ev);

    setup(&f, &c, MC_MODE_DX_SR8, false);
    f.call = MC_CALL_IN_CALL;
    c.led_error_shown = true;
    mc_udp_rx(&c, dg, sizeof dg);
    CHECK_EQ_INT(180, c.activity); /* the radio unit still counts it as traffic from the panel */
    CHECK(!c.led_error_shown);

    setup(&f, &c, MC_MODE_TRANSPARENT, false);
    f.call = MC_CALL_IN_CALL;
    c.led_error_shown = true;
    mc_udp_rx(&c, dg, sizeof dg);
    CHECK(!c.led_error_shown);
}

static void test_mode11_eom(void)
{
    struct fake f;
    struct mc_ctx c;

    setup(&f, &c, MC_MODE_TRANSPARENT, false);
    f.call = MC_CALL_IN_CALL;
    c.env.debug_level = 1;
    mc_sip_data(&c, "EOM1");
    CHECK_EQ_STR("KEY0;", f.ev); /* active low */
    CHECK_EQ_INT(1, c.ptt_out);
    CHECK_EQ_INT(0, c.ptt_state); /* a9b5 untouched in mode 11 */
    clear(&f);
    mc_sip_data(&c, "EOM0"); /* delayed by jitter/10 + 1 = 5 ticks */
    CHECK_EQ_STR("", f.ev);
    mc_tick_10ms(&c);
    mc_tick_10ms(&c);
    mc_tick_10ms(&c);
    mc_tick_10ms(&c);
    CHECK_EQ_STR("", f.ev);
    mc_tick_10ms(&c);
    CHECK_EQ_STR("KEY1;", f.ev);
    CHECK_EQ_INT(0, c.ptt_out);
    /* a new EOM1 cancels a pending delayed off */
    clear(&f);
    mc_sip_data(&c, "EOM1");
    mc_sip_data(&c, "EOM0");
    mc_sip_data(&c, "EOM1");
    clear(&f);
    for (int i = 0; i < 10; ++i) {
        mc_tick_10ms(&c);
    }
    CHECK_EQ_STR("", f.ev);

    /* E lead on P3.25 is reported while in a call */
    clear(&f);
    f.sense = true;
    mc_tick_10ms(&c);
    CHECK_EQ_STR("INFO(EOM1);", f.ev);
    CHECK_EQ_INT(2, c.ptt_state);      /* the sense bit P3.25 & 2, not 1 */
    clear(&f);
    mc_tick_10ms(&c);
    CHECK_EQ_STR("", f.ev);
    f.sense = false;
    mc_tick_10ms(&c);
    CHECK_EQ_STR("INFO(EOM0);", f.ev);
    f.sense = true;
    f.call = MC_CALL_IDLE;
    clear(&f);
    mc_tick_10ms(&c);
    CHECK_EQ_STR("", f.ev);

    /* other SIP data: only the remote-disconnect handling (panel) */
    setup(&f, &c, MC_MODE_TRANSPARENT, true);
    f.call = MC_CALL_IN_CALL;
    mc_sip_data(&c, "RemoteDisconnect");
    CHECK_EQ_STR("DISC;", f.ev);
    clear(&f);
    mc_sip_data(&c, "8VOn");
    CHECK_EQ_STR("", f.ev);
}

static void test_mode11_periodic(void)
{
    struct fake f;
    struct mc_ctx c;

    /* panel: idle, idle output forced inactive, call attempt needs the hold-off to run out */
    setup(&f, &c, MC_MODE_TRANSPARENT, true);
    f.call = MC_CALL_IDLE;
    c.env.keep_radio_on = true;
    periodic_n(&c, 30);
    CHECK(!has(f.ev, "SIPCALL"));
    CHECK_EQ_INT(0, c.holdoff);
    f.pe_queue[0] = true; /* power request pending */
    f.pe_n = 1;
    mc_periodic(&c);
    CHECK(has(f.ev, "SIPCALL;"));
    CHECK(has(f.log, "CP-> radio wanted on, calling from idle"));
    CHECK(c.want_call);
    CHECK_EQ_INT(30, c.holdoff);
    CHECK_EQ_INT(MC_LED_OFF, f.led_call);
    CHECK_EQ_INT(MC_LED_SOLID, f.led_status);

    /* in call: first tick sets the coding, a power event hangs up */
    clear(&f);
    f.call = MC_CALL_IN_CALL;
    c.holdoff = 0;
    mc_periodic(&c);
    CHECK_EQ_STR("CODING7;", f.ev);
    CHECK_EQ_INT(MC_LED_SOLID, f.led_call);
    f.pe_pos = 0;
    f.pe_n = 2;
    f.pe_queue[0] = f.pe_queue[1] = true;
    clear(&f);
    mc_periodic(&c);
    CHECK(has(f.ev, "HANGUP;"));
    CHECK(!c.want_call);
    CHECK_EQ_INT(5, c.holdoff);

    /* calling/ringing states with a pending request: session is forced to ERROR first */
    clear(&f);
    f.call = MC_CALL_RINGING;
    c.holdoff = 0;
    c.want_call = true;
    mc_periodic(&c);
    CHECK_EQ_STR("SETCALL6;SIPCALL;", f.ev);
    CHECK_EQ_INT(30, c.holdoff);

    /* error state blinks once */
    clear(&f);
    f.call = MC_CALL_ERROR;
    c.holdoff = 1;
    mc_periodic(&c);
    CHECK_EQ_INT(MC_LED_ERROR, f.led_call);
    CHECK(c.led_error_shown);

    /* link not ready: nothing at all */
    clear(&f);
    f.link = false;
    f.call = MC_CALL_IDLE;
    f.led_call = 1234;
    mc_periodic(&c);
    CHECK_EQ_STR("", f.ev);
    CHECK_EQ_INT(1234, f.led_call);

    /* radio unit */
    setup(&f, &c, MC_MODE_TRANSPARENT, false);
    f.call = MC_CALL_RINGING;
    mc_periodic(&c);
    CHECK_EQ_STR("ANSWER;CODING3;", f.ev);
    CHECK_EQ_INT(MC_LED_OFF, f.led_call);
    clear(&f);
    f.answer_ok = false;
    mc_periodic(&c);
    CHECK_EQ_STR("ANSWER;", f.ev);
    f.call = MC_CALL_IN_CALL;
    mc_periodic(&c);
    CHECK(c.radio_flag);
    CHECK_EQ_INT(MC_LED_SOLID, f.led_call);
    f.call = MC_CALL_IDLE;
    c.activity = 5;
    mc_periodic(&c);
    CHECK(!c.radio_flag);
    CHECK_EQ_INT(0, c.activity);
}

/* ---- mode 12 ---------------------------------------------------------------------- */

static void test_mode12(void)
{
    struct fake f;
    struct mc_ctx c;
    uint8_t dg[1 + MC_WINDOW + 4];

    /* serial: bytes are batched until 6 ms of silence */
    setup(&f, &c, MC_MODE_DX_SR8, true);
    f.call = MC_CALL_IN_CALL;
    feed(&f, "ab");
    mc_serial_poll(&c);
    CHECK_EQ_STR("", f.ev);
    ms(&c, 5);
    mc_serial_poll(&c);
    CHECK_EQ_STR("", f.ev);
    ms(&c, 1);
    mc_serial_poll(&c);
    CHECK_EQ_STR("UDP0[ab]", f.ev);
    CHECK_EQ_INT(0, c.rx_len);
    CHECK_EQ_INT(2, c.panel_activity);

    /* panel watches the stream for the PTT strings (18 byte sliding window) */
    clear(&f);
    feed(&f, "junkSWDS000100000100\r\n");
    mc_serial_poll(&c);
    CHECK_EQ_INT(1, c.ptt_state);
    CHECK(has(f.ev, "MUTE1;"));
    CHECK(has(f.log, "") && f.log[0] == '\0'); /* no debug text at level 0 */
    clear(&f);
    feed(&f, "SWDS000000000100\r\n");
    mc_serial_poll(&c);
    CHECK_EQ_INT(0, c.ptt_state);
    CHECK(has(f.ev, "MUTE0;"));

    /* a full buffer is flushed at once */
    setup(&f, &c, MC_MODE_DX_SR8, false);
    f.call = MC_CALL_IN_CALL;
    {
        static char big[300];

        memset(big, 'z', sizeof big - 1);
        feed(&f, big);
        f.in_len = 0xfa;
        mc_serial_poll(&c);
        CHECK(has(f.ev, "UDP0[zzzz"));
        CHECK_EQ_INT(0, c.rx_len);
    }

    /* radio unit: PTT strings from the panel set the PTT flag and are written unbracketed */
    setup(&f, &c, MC_MODE_DX_SR8, false);
    f.call = MC_CALL_IN_CALL;
    dg[0] = 0;
    memcpy(dg + 1, "SWDS000100000100\r\n", MC_WINDOW);
    mc_udp_rx(&c, dg, 1 + MC_WINDOW);
    CHECK_EQ_INT(1, c.ptt_state);
    CHECK_EQ_INT(MC_WINDOW, (int)f.ser_len);
    CHECK_EQ_STR("", f.ev);
    CHECK_EQ_INT(180, c.activity);
    memcpy(dg + 1, "SWDS000000000100\r\n", MC_WINDOW);
    mc_udp_rx(&c, dg, 1 + MC_WINDOW);
    CHECK_EQ_INT(0, c.ptt_state);
    /* split across datagrams: still detected */
    memcpy(dg + 1, "SWDS0001", 8);
    mc_udp_rx(&c, dg, 9);
    memcpy(dg + 1, "00000100\r\n", 10);
    mc_udp_rx(&c, dg, 11);
    CHECK_EQ_INT(1, c.ptt_state);

    /* panel: bracketed write */
    setup(&f, &c, MC_MODE_DX_SR8, true);
    f.call = MC_CALL_IN_CALL;
    mc_udp_rx(&c, (const uint8_t *)"\0hi", 3);
    CHECK_EQ_STR("<>", f.ev);
    ser_expect(&f, "hi");
    CHECK_EQ_INT(0, c.ptt_state);

    /* 8V from the radio side is mirrored on the panel; the unit ignores it */
    mc_sip_data(&c, "8VOn");
    CHECK(f.key);
    mc_sip_data(&c, "8VOff");
    CHECK(!f.key);
    setup(&f, &c, MC_MODE_DX_SR8, false);
    f.call = MC_CALL_IN_CALL;
    mc_sip_data(&c, "8VOn");
    CHECK_EQ_STR("", f.ev);
    CHECK_EQ_INT(180, c.activity);

    /* PTT entry: SWDS strings, keyer is ignored */
    clear(&f);
    mc_ptt(&c, 1, true);
    CHECK_EQ_INT(0, (int)f.ser_len);
    mc_ptt(&c, 1, false);
    CHECK_EQ_INT(MC_WINDOW, (int)f.ser_len);
    CHECK(memcmp(f.ser, "SWDS000100000100\r\n", MC_WINDOW) == 0);
    mc_ptt(&c, 1, false); /* no change: nothing */
    CHECK_EQ_INT(MC_WINDOW, (int)f.ser_len);
    mc_ptt(&c, 0, false);
    CHECK_EQ_INT(2 * MC_WINDOW, (int)f.ser_len);
    CHECK(memcmp(f.ser + MC_WINDOW, "SWDS000000000100\r\n", MC_WINDOW) == 0);
}

static void test_mode12_periodic(void)
{
    struct fake f;
    struct mc_ctx c;

    /* unit: P3.26 is the power key, P3.25 senses the radio */
    setup(&f, &c, MC_MODE_DX_SR8, false);
    f.call = MC_CALL_RINGING;
    mc_periodic(&c);
    CHECK_EQ_STR("ANSWER;CODING3;KEY1;", f.ev);
    clear(&f);
    f.call = MC_CALL_IN_CALL;
    mc_periodic(&c);
    CHECK_EQ_STR("", f.ev); /* radio not on yet */
    f.sense = true;
    mc_periodic(&c);
    CHECK_EQ_STR("KEY0;", f.ev);
    CHECK(c.radio_flag);
    CHECK(has(f.log, "R-> radio power is on"));
    clear(&f);
    f.call = MC_CALL_IDLE; /* hang up while the radio is still on: key until it drops */
    mc_periodic(&c);
    CHECK_EQ_STR("KEY1;", f.ev);
    CHECK(c.radio_flag);
    f.sense = false;
    clear(&f);
    mc_periodic(&c);
    CHECK_EQ_STR("KEY0;", f.ev);
    CHECK(!c.radio_flag);
    /* states 1, 4, 5 do nothing */
    clear(&f);
    f.call = 4;
    f.led_call = 77;
    mc_periodic(&c);
    CHECK_EQ_STR("", f.ev);
    CHECK_EQ_INT(77, f.led_call);

    /* panel: error log needs P3.26 read back high */
    setup(&f, &c, MC_MODE_DX_SR8, true);
    f.call = MC_CALL_ERROR;
    f.key_rb = true;
    mc_periodic(&c);
    CHECK(has(f.log, "CP-> panel off, call error"));
    CHECK_EQ_INT(MC_LED_ERROR, f.led_call);
    c.holdoff = 0;
    c.want_call = true;
    clear(&f);
    mc_periodic(&c);
    CHECK_EQ_STR("SIPCALL;", f.ev);
}

/* ---- mode 13 ---------------------------------------------------------------------- */

static void test_mode13(void)
{
    struct fake f;
    struct mc_ctx c;
    static const uint8_t ptt_on[] = {0x00, 0xfe, 0x00, 0x03, 0xfd};
    static const uint8_t ptt_off[] = {0x00, 0xfe, 0x00, 0x02, 0xfd};
    static const uint8_t plain[] = {0x00, 0xfe, 0x58, 0x34, 0xfd};
    static const uint8_t bad[] = {0x00, 0x58, 0xfd};

    /* serial framing: FE restarts, FD ends; one frame per call */
    setup(&f, &c, MC_MODE_ID_E880, false);
    f.call = MC_CALL_IN_CALL;
    feed(&f, "\xff\xfe\x58\x34\xfd\xfe\x01\xfd");
    mc_serial_poll(&c);
    CHECK_EQ_STR("UDP0F[X4]", f.ev);
    clear(&f);
    mc_serial_poll(&c);
    CHECK_EQ_STR("UDP0F[\\x01]", f.ev);
    /* the unit forwards the link test frame every time */
    clear(&f);
    feed(&f, "\xfe\x01\x40\xfd");
    mc_serial_poll(&c);
    CHECK_EQ_STR("UDP0F[\\x01@]", f.ev);
    /* garbage before FE is part of the frame only if no FE came */
    clear(&f);
    feed(&f, "\x12\x13\xfd");
    mc_serial_poll(&c);
    CHECK_EQ_STR("UDP0F[\\x12\\x13]", f.ev);
    /* not in a call: nothing read */
    clear(&f);
    f.call = MC_CALL_IDLE;
    feed(&f, "\xfe\x01\xfd");
    mc_serial_poll(&c);
    CHECK_EQ_INT(0, (int)f.in_pos);

    /* panel: the 1000-frame comm test throttle */
    setup(&f, &c, MC_MODE_ID_E880, true);
    f.call = MC_CALL_IN_CALL;
    feed(&f, "\xfe\x01\x40\xfd");
    mc_serial_poll(&c);
    CHECK_EQ_STR("UDP0F[\\x01@]", f.ev); /* first one passes (counter starts at 1000) */
    CHECK_EQ_INT(0, c.comm_test);
    CHECK_EQ_INT(2, c.panel_activity);
    clear(&f);
    for (int i = 0; i < 999; ++i) {
        feed(&f, "\xfe\x01\x40\xfd");
        mc_serial_poll(&c);
    }
    CHECK_EQ_STR("", f.ev);
    feed(&f, "\xfe\x01\x40\xfd");
    mc_serial_poll(&c);
    CHECK_EQ_STR("UDP0F[\\x01@]", f.ev);
    clear(&f);
    feed(&f, "\xfe\x01\x41\xfd"); /* other frames always pass */
    mc_serial_poll(&c);
    CHECK_EQ_STR("UDP0F[\\x01A]", f.ev);

    /* udp: unit watches for PTT frames FE 00 03 / FE 00 02 */
    setup(&f, &c, MC_MODE_ID_E880, false);
    f.call = MC_CALL_IN_CALL;
    mc_udp_rx(&c, ptt_on, sizeof ptt_on);
    CHECK_EQ_INT(1, c.ptt_state);
    CHECK_EQ_INT(4, (int)f.ser_len);
    CHECK(memcmp(f.ser, "\xfe\x00\x03\xfd", 4) == 0);
    CHECK_EQ_STR("<>", f.ev);
    CHECK_EQ_INT(180, c.activity);
    clear(&f);
    mc_udp_rx(&c, ptt_off, sizeof ptt_off);
    CHECK_EQ_INT(0, c.ptt_state);
    clear(&f);
    mc_udp_rx(&c, plain, sizeof plain);
    CHECK(memcmp(f.ser, "\xfe\x58\x34\xfd", 4) == 0);
    clear(&f);
    mc_udp_rx(&c, bad, sizeof bad);
    CHECK(has(f.log, "network message of unknown type"));
    CHECK_EQ_INT(0, (int)f.ser_len);
    setup(&f, &c, MC_MODE_ID_E880, true);
    f.call = MC_CALL_IN_CALL;
    mc_udp_rx(&c, ptt_on, sizeof ptt_on);
    CHECK_EQ_INT(0, c.ptt_state); /* panel does not track PTT */
    CHECK_EQ_INT(4, (int)f.ser_len);

    /* SIP: unit power line, PTT through the mic frame */
    setup(&f, &c, MC_MODE_ID_E880, false);
    f.call = MC_CALL_IN_CALL;
    mc_sip_data(&c, "ONOFF1");
    CHECK_EQ_STR("PWR1;", f.ev);
    mc_sip_data(&c, "ONOFF0");
    CHECK_EQ_STR("PWR1;PWR0;", f.ev);
    clear(&f);
    mc_sip_data(&c, "8VOn");
    CHECK_EQ_STR("MICPTT1;KEY1;", f.ev);
    clear(&f);
    mc_sip_data(&c, "8VOff"); /* delayed: 40 ms jitter -> 5 ticks */
    CHECK_EQ_STR("", f.ev);
    for (int i = 0; i < 5; ++i) {
        mc_tick_10ms(&c);
    }
    CHECK_EQ_STR("MICPTT0;KEY0;", f.ev);
    setup(&f, &c, MC_MODE_ID_E880, true);
    mc_sip_data(&c, "ONOFF1");
    CHECK_EQ_STR("", f.ev); /* the panel ignores it */
}

static void test_mode13_periodic(void)
{
    struct fake f;
    struct mc_ctx c;

    /* panel: tell the radio unit when the local rig powers up/down */
    setup(&f, &c, MC_MODE_ID_E880, true);
    f.call = MC_CALL_IN_CALL;
    c.holdoff = 0;
    c.env.local_power_on = true;
    f.pe_n = 1; /* power_event reads false (queue holds false) */
    mc_periodic(&c);
    CHECK(has(f.ev, "CODING7;"));
    CHECK(has(f.ev, "INFO(ONOFF1);"));
    clear(&f);
    mc_periodic(&c);
    CHECK_EQ_STR("", f.ev); /* unchanged */
    c.env.local_power_on = false;
    mc_periodic(&c);
    CHECK_EQ_STR("INFO(ONOFF0);", f.ev);
    clear(&f);
    f.pe_n = 1;
    f.pe_pos = 0;
    f.pe_queue[0] = true; /* power request with holdoff 0: hang up */
    c.holdoff = 0;
    mc_periodic(&c);
    CHECK_EQ_STR("HANGUP;", f.ev);

    /* unit: keep-alive frame while the radio is on and a call is up */
    setup(&f, &c, MC_MODE_ID_E880, false);
    f.call = MC_CALL_IN_CALL;
    mc_periodic(&c);
    CHECK_EQ_INT(0, (int)f.ser_len);
    f.sense = true;
    mc_periodic(&c);
    CHECK_EQ_INT(4, (int)f.ser_len);
    CHECK(memcmp(f.ser, "\xfe\x01\x40\xfd", 4) == 0);
    CHECK(c.radio_flag);
    clear(&f);
    f.call = MC_CALL_RINGING;
    mc_periodic(&c);
    CHECK_EQ_STR("ANSWER;CODING3;KEY1;", f.ev);
    clear(&f);
    f.call = MC_CALL_IDLE;
    mc_periodic(&c);
    CHECK_EQ_STR("KEY0;", f.ev);
}

/* ---- mode 10 / 14 periodic ---------------------------------------------------------- */

static int count_str(const char *hay, const char *needle)
{
    int n = 0;

    for (const char *p = strstr(hay, needle); p != NULL; p = strstr(p + 1, needle)) {
        ++n;
    }
    return n;
}

static void test_mode10_periodic_panel(void)
{
    struct fake f;
    struct mc_ctx c;

    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    f.call = MC_CALL_IDLE;
    c.radio_alive = true;
    periodic_n(&c, 29);
    CHECK(!has(f.ev, "SIPCALL"));
    mc_periodic(&c); /* hold-off of 30 ticks has run out */
    CHECK_EQ_INT(1, count_str(f.ev, "SIPCALL;"));
    CHECK(has(f.log, "CP-> radio wanted on, calling from idle"));
    CHECK_EQ_INT(55, c.holdoff);

    /* tone is stopped once the radio is gone */
    clear(&f);
    c.radio_alive = false;
    f.tone = true;
    mc_periodic(&c);
    CHECK(has(f.ev, "TONESTOP;"));

    /* in call: coding, then the master init after the hold-off */
    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    f.call = MC_CALL_IN_CALL;
    c.radio_alive = true;
    mc_periodic(&c);
    CHECK_EQ_STR("CODING7;", f.ev);
    CHECK_EQ_INT(25, c.init_holdoff);
    CHECK_EQ_INT(5, c.holdoff);
    periodic_n(&c, 24);
    CHECK_EQ_INT(0, (int)f.ser_len);
    mc_periodic(&c);
    ser_expect(&f, "AI0;AI0;AI0;");
    CHECK(has(f.log, "mode 10: master init started"));
    clear(&f);
    periodic_n(&c, 200);
    CHECK(c.init_done);
    CHECK(has(f.log, "mode 10: master init done"));
    CHECK_EQ_INT(1, count_str(f.log, "master init done"));
    /* FT-2000 (mask 4) gets 60 of the table's 94 commands in total, 59 sent after the first */
    CHECK_EQ_INT(59, count_str(f.ev, "<"));
    /* PS1 from the unit restarts the sequence; a busy P1.25 holds it back */
    clear(&f);
    f.busy = true;
    periodic_n(&c, 3);
    CHECK_EQ_INT(0, c.init_index);
    CHECK(!c.init_done);
    CHECK_EQ_INT(0, (int)f.ser_len);

    /* hang up when the radio is no longer alive */
    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    f.call = MC_CALL_IN_CALL;
    c.radio_alive = true;
    mc_periodic(&c);
    c.radio_alive = false;
    clear(&f);
    periodic_n(&c, 4);
    CHECK(!has(f.ev, "HANGUP"));
    mc_periodic(&c); /* hold-off of 5 ticks has run out */
    CHECK(has(f.ev, "HANGUP;"));

    /* error state */
    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    f.call = MC_CALL_ERROR;
    mc_periodic(&c);
    CHECK_EQ_INT(MC_LED_ERROR, f.led_call);

    /* remote disconnect: PS0 twice and flags */
    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    f.call = MC_CALL_IN_CALL;
    c.radio_alive = true;
    mc_sip_data(&c, "RemoteDisconnect");
    ser_expect(&f, "PS0;PS0;");
    CHECK(!c.radio_alive);
    CHECK(has(f.ev, "DISC;"));
    CHECK(has(f.log, "CP-> radio unit asks to hang up"));
    clear(&f);
    f.call = MC_CALL_IDLE;
    mc_sip_data(&c, "RemoteDisconnect"); /* only inside a call */
    CHECK_EQ_STR("", f.ev);
    mc_sip_data(&c, "8VOn");
    CHECK(f.key);
    mc_sip_data(&c, "8VOff");
    CHECK(!f.key);
}

/* OpenRRC option "leave radio on": modes 10 and 14 send no PS0; and keep the power line, mode 12 does not press the key. */
static void test_leave_radio_on(void)
{
    struct fake f;
    struct mc_ctx c;

    for (int i = 0; i < 4; ++i) {
        const uint8_t end = i % 2 == 0 ? MC_CALL_IDLE : MC_CALL_ERROR;

        setup(&f, &c, i < 2 ? MC_MODE_YAESU_TWIN : MC_MODE_K3_TWIN, false);
        c.env.leave_radio_on = true;
        f.call = end;
        mc_periodic(&c);
        CHECK(!f.rpower);                  /* no call since the restart: the line is not raised */
        f.call = MC_CALL_IN_CALL;
        mc_periodic(&c);
        CHECK(f.rpower);
        c.radio_alive = true;
        clear(&f);
        f.call = end;
        mc_periodic(&c);
        ser_expect(&f, "");
        CHECK(f.rpower);
        CHECK(!c.radio_alive);
        CHECK(!c.radio_flag);
    }
    /* a radio that stayed on is asked for its state: it need not answer PS1; */
    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    c.env.leave_radio_on = true;
    f.call = MC_CALL_IN_CALL;
    mc_periodic(&c);
    ser_expect(&f, "PS1;PS;");

    for (int i = 0; i < 2; ++i) {
        setup(&f, &c, MC_MODE_DX_SR8, false);
        c.env.leave_radio_on = true;
        f.sense = true;
        f.call = MC_CALL_IN_CALL;
        mc_periodic(&c);
        CHECK(c.radio_flag);
        f.call = i == 0 ? MC_CALL_IDLE : MC_CALL_ERROR;
        mc_periodic(&c);
        CHECK(!f.key);
        CHECK(!c.radio_flag);
        f.call = MC_CALL_RINGING;          /* the radio is on: the answer does not press the key */
        mc_periodic(&c);
        CHECK(!f.key);
        f.sense = false;                   /* the radio is off: it does */
        mc_periodic(&c);
        CHECK(f.key);
    }
}

static void test_mode10_periodic_unit(void)
{
    struct fake f;
    struct mc_ctx c;

    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    f.call = MC_CALL_IN_CALL;
    mc_periodic(&c); /* radio not answering: power it and ask */
    CHECK(f.rpower);
    ser_expect(&f, "PS1;");
    CHECK_EQ_INT(5, c.init_holdoff);
    clear(&f);
    c.radio_alive = true;
    periodic_n(&c, 4);
    CHECK_EQ_INT(0, (int)f.ser_len);
    mc_periodic(&c);
    ser_expect(&f, "ID;");
    clear(&f);
    periodic_n(&c, 6);
    ser_expect(&f, "AN0;RG0255;RG1255;VF0;");
    CHECK(!c.init_done);
    mc_periodic(&c);
    CHECK(c.init_done);
    CHECK(has(f.ev, "UDP0[PS1;]"));
    CHECK(has(f.log, "mode 10: slave init done"));
    clear(&f);
    periodic_n(&c, 5); /* done: stays quiet */
    CHECK_EQ_INT(0, (int)f.ser_len);
    CHECK(!has(f.ev, "UDP"));
    /* radio goes silent again: PS1 + restart */
    c.radio_alive = false;
    mc_periodic(&c);
    ser_expect(&f, "PS1;");
    CHECK(!c.init_done);
    /* hang up: PS0 twice, power line off */
    clear(&f);
    f.call = MC_CALL_IDLE;
    c.radio_alive = true;
    c.activity = 9;
    mc_periodic(&c);
    ser_expect(&f, "PS0;PS0;");
    CHECK(!f.rpower);
    CHECK_EQ_INT(0, c.activity);
    CHECK(!c.radio_alive);
    clear(&f);
    mc_periodic(&c); /* second idle tick: flag already cleared */
    ser_expect(&f, "");
    /* answer */
    f.call = MC_CALL_RINGING;
    mc_periodic(&c);
    CHECK(has(f.ev, "ANSWER;CODING3;"));
    CHECK(f.rpower);
    /* error */
    clear(&f);
    f.call = MC_CALL_ERROR;
    c.radio_flag = true;
    mc_periodic(&c);
    ser_expect(&f, "PS0;PS0;");
    CHECK_EQ_INT(MC_LED_ERROR, f.led_call);
    CHECK(!f.rpower);
    /* P1.25 busy holds the init back */
    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    f.call = MC_CALL_IN_CALL;
    c.radio_alive = true;
    f.busy = true;
    c.init_index = 3;
    periodic_n(&c, 2);
    CHECK_EQ_INT(0, c.init_index);
    CHECK_EQ_INT(0, (int)f.ser_len);
    /* 8V commands from the panel drive PTT, FSK variant included */
    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    mc_sip_data(&c, "8VOn");
    CHECK(f.key);
    CHECK_EQ_INT(1, c.ptt_state);
    mc_sip_data(&c, "8VOnFSK");
    CHECK_EQ_INT(2, c.ptt_state);
    CHECK(f.key);
    mc_sip_data(&c, "8VOff");
    CHECK(f.key); /* delayed */
    for (int i = 0; i < 5; ++i) {
        mc_tick_10ms(&c);
    }
    CHECK(!f.key);
    CHECK_EQ_INT(0, c.ptt_state);
}

static void test_mode14_periodic(void)
{
    struct fake f;
    struct mc_ctx c;

    /* panel: P3.26 held high, call control like mode 10 */
    setup(&f, &c, MC_MODE_K3_TWIN, true);
    f.call = MC_CALL_IN_CALL;
    c.radio_alive = true;
    c.env.keyer_speed_sync = true;
    mc_periodic(&c);
    CHECK(f.key);
    CHECK(has(f.ev, "CODING7;"));
    CHECK_EQ_INT(20, c.init_holdoff);
    periodic_n(&c, 19);
    CHECK_EQ_INT(0, (int)f.ser_len);
    mc_periodic(&c);
    ser_expect(&f, "RRT;");
    periodic_n(&c, 2);
    ser_expect(&f, "RRT;RRT;ID;");
    CHECK(!c.init_done);
    clear(&f);
    mc_periodic(&c);
    CHECK(c.init_done);
    CHECK(has(f.log, "mode 14: master init done"));
    /* KS poll goes out every 100 ticks once the init is done */
    clear(&f);
    periodic_n(&c, 98);
    CHECK_EQ_INT(0, count_str(f.ev, "UDP0[KS;]"));
    mc_periodic(&c);
    CHECK_EQ_INT(1, count_str(f.ev, "UDP0[KS;]"));
    clear(&f);
    periodic_n(&c, 100);
    CHECK_EQ_INT(1, count_str(f.ev, "UDP0[KS;]"));

    /* panel idle: the call is placed when the radio answers a poll */
    setup(&f, &c, MC_MODE_K3_TWIN, true);
    f.call = MC_CALL_IDLE;
    c.radio_alive = true;
    periodic_n(&c, 29);
    CHECK(!has(f.ev, "SIPCALL"));
    mc_periodic(&c);
    CHECK(has(f.ev, "SIPCALL;"));
    CHECK_EQ_INT(55, c.holdoff);
    CHECK(c.radio_alive);

    /* unit */
    setup(&f, &c, MC_MODE_K3_TWIN, false);
    f.call = MC_CALL_IN_CALL;
    mc_periodic(&c); /* no PS1 here: the K3 is polled with PS; elsewhere */
    CHECK_EQ_INT(0, (int)f.ser_len);
    CHECK(f.rpower);
    c.radio_alive = true;
    mc_periodic(&c);
    ser_expect(&f, "RRR;");
    periodic_n(&c, 2);
    ser_expect(&f, "RRR;RRR;ID;");
    CHECK(!c.init_done);
    clear(&f);
    mc_periodic(&c);
    CHECK(has(f.ev, "UDP0[PS1;]"));
    CHECK(c.init_done);
    CHECK(has(f.log, "mode 14: slave init done"));
    clear(&f);
    f.call = MC_CALL_IDLE;
    mc_periodic(&c);
    ser_expect(&f, "PS0;PS0;");
    CHECK(!f.rpower);
    CHECK(!c.radio_alive);
    /* K3 id keeps the init commands: a non K3 local radio would skip them */
    setup(&f, &c, MC_MODE_K3_TWIN, false);
    c.k3_local = false;
    f.call = MC_CALL_IN_CALL;
    c.radio_alive = true;
    periodic_n(&c, 5);
    CHECK_EQ_INT(0, (int)f.ser_len);
    CHECK(has(f.ev, "UDP0[PS1;]"));
    /* remote disconnect */
    setup(&f, &c, MC_MODE_K3_TWIN, true);
    f.call = MC_CALL_IN_CALL;
    c.radio_alive = true;
    mc_sip_data(&c, "RemoteDisconnect");
    ser_expect(&f, "PS0;PS0;");
    CHECK(!c.radio_alive);
    clear(&f);
    mc_sip_data(&c, "8VOn"); /* no 8V mirror on the K3 panel */
    CHECK_EQ_STR("", f.ev);
}

/* ---- PTT --------------------------------------------------------------------------- */

static void test_ptt(void)
{
    struct fake f;
    struct mc_ctx c;

    /* panel never keys */
    setup(&f, &c, MC_MODE_YAESU_TWIN, true);
    mc_ptt(&c, 1, false);
    CHECK_EQ_STR("", f.ev);
    /* radio unit: RTP and keyer sources exclude each other */
    setup(&f, &c, MC_MODE_YAESU_TWIN, false);
    mc_ptt(&c, 1, true);
    CHECK_EQ_STR("KEY1;", f.ev);
    CHECK(has(f.log, "R-> PTT 1 (keyer)"));
    mc_ptt(&c, 0, false); /* keyer owns it: RTP off is ignored */
    CHECK_EQ_INT(1, c.ptt_state);
    mc_ptt(&c, 0, true);
    CHECK_EQ_INT(0, c.ptt_state);
    clear(&f);
    mc_ptt(&c, 1, false);
    CHECK(has(f.log, "(rtp)"));
    mc_ptt(&c, 1, true); /* RTP owns it: keyer ignored */
    CHECK_EQ_INT(1, c.ptt_src_rtp);
    CHECK_EQ_INT(0, c.ptt_src_keyer);
    /* mode 13: mic frame as well */
    setup(&f, &c, MC_MODE_ID_E880, false);
    mc_ptt(&c, 1, false);
    CHECK_EQ_STR("MICPTT1;KEY1;", f.ev);
    /* mode 11: active low output, keyer path updates the state only */
    setup(&f, &c, MC_MODE_TRANSPARENT, false);
    mc_ptt(&c, 1, true);
    CHECK_EQ_STR("", f.ev);
    CHECK_EQ_INT(1, c.ptt_out);
    mc_ptt(&c, 1, false);
    CHECK_EQ_STR("KEY0;", f.ev);
}

int main(void)
{
    RUN(test_init_start);
    RUN(test_yaesu_id);
    RUN(test_yaesu_panel);
    RUN(test_yaesu_panel_ps_rg);
    RUN(test_yaesu_unit);
    RUN(test_yaesu_unit_special);
    RUN(test_k3);
    RUN(test_long_lines_are_terminated);
    RUN(test_mode10_serial_unit);
    RUN(test_mode10_serial_frames);
    RUN(test_mode14_serial);
    RUN(test_cat_udp_rx);
    RUN(test_mode11_pipe);
    RUN(test_pipe_modes_type_only_datagram);
    RUN(test_mode11_eom);
    RUN(test_mode11_periodic);
    RUN(test_mode12);
    RUN(test_mode12_periodic);
    RUN(test_mode13);
    RUN(test_mode13_periodic);
    RUN(test_mode10_periodic_panel);
    RUN(test_mode10_periodic_unit);
    RUN(test_leave_radio_on);
    RUN(test_mode14_periodic);
    RUN(test_ptt);
    return test_report("modes_c");
}
