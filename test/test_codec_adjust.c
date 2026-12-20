/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "audio/codec_adjust.h"
#include "fw_webmisc_vectors.h"
#include "test.h"

struct wire {
    struct { unsigned reg; unsigned data; } w[128];
    size_t n;
};

static void hal_write(void *ctx, uint8_t b0, uint8_t b1)
{
    struct wire *w = ctx;
    if (w->n < 128) {
        w->w[w->n].reg = b0 >> 1;
        w->w[w->n].data = (unsigned)((b0 & 1u) << 8) | b1;
        w->n++;
    }
}

static void setup(struct codec_adjust *c, struct wire *w)
{
    memset(w, 0, sizeof *w);
    struct codec_adjust_hal hal = {w, hal_write};
    codec_adjust_init_state(c, &hal);
}

struct expect { unsigned reg, data; };

static void check_sequence(const struct wire *w, const struct expect *e, size_t n, const char *what)
{
    if (w->n != n) {
        fprintf(stderr, "%s: expected %zu writes, got %zu\n", what, n, w->n);
        ++test_failures;
    }
    for (size_t i = 0; i < n && i < w->n; ++i) {
        if (w->w[i].reg != e[i].reg || w->w[i].data != e[i].data) {
            fprintf(stderr, "%s: write %zu expected r%u=%03x, got r%u=%03x\n", what, i, e[i].reg, e[i].data,
                    w->w[i].reg, w->w[i].data);
            ++test_failures;
        }
    }
}

static void test_shadow_and_bit_ops(void)
{
    struct codec_adjust c;
    struct wire w;
    setup(&c, &w);
    CHECK_EQ_INT(0x140, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 6));
    CHECK_EQ_INT(0xffff, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 57));
    CHECK_EQ_INT(0x000, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 61));
    CHECK_EQ_INT(0xffff, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 62));
    codec_adjust_set_bits(&c, AUDIO_CODEC_WM8510, 4, 0x06); /* 0x50 | 6 */
    CHECK_EQ_INT(0x56, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 4));
    codec_adjust_clear_bits(&c, AUDIO_CODEC_WM8510, 4, 0x10);
    CHECK_EQ_INT(0x46, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 4));
    CHECK_EQ_INT(2, (int)w.n);
    CHECK_EQ_INT(4, w.w[1].reg);
    CHECK_EQ_INT(0x46, w.w[1].data);
    codec_adjust_write(&c, AUDIO_CODEC_WM8510, 99, 1); /* out of range: nothing sent */
    CHECK_EQ_INT(2, (int)w.n);
    /* data bit 8 travels in the low bit of the address byte */
    codec_adjust_write(&c, AUDIO_CODEC_WM8985, 7, 0x1a5);
    CHECK_EQ_INT(7, w.w[2].reg);
    CHECK_EQ_INT(0x1a5, w.w[2].data);
}

static void test_rate_programming(void)
{
    struct codec_adjust c;
    struct wire w;
    const struct { unsigned hz, clock, div; } rows[] = {
        {16000, 0xa0, 6}, {24000, 0x80, 4}, {12000, 0xc0, 8}, {8000, 0xe0, 10}, {44100, 0xe0, 10}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; ++i) {
        setup(&c, &w);
        codec_adjust_set_rate(&c, AUDIO_CODEC_WM8510, (uint16_t)rows[i].hz);
        CHECK_EQ_INT(2, (int)w.n);
        CHECK_EQ_INT(6, w.w[0].reg);
        CHECK_EQ_INT(1u | 0x100u | rows[i].clock, w.w[0].data); /* master flag is set at power-up */
        CHECK_EQ_INT(7, w.w[1].reg);
        CHECK_EQ_INT(rows[i].div, w.w[1].data);
        CHECK_EQ_INT(rows[i].hz, c.wm8510.rate_hz);
        CHECK_EQ_INT(rows[i].hz / 1000, c.wm8510.rate_khz);
    }
}

static struct codec_adjust_init_params params(void)
{
    struct codec_adjust_init_params p = {0};
    p.master = true;
    p.hw_rev = 4;
    p.program_mode = 2;
    p.is_panel = false;
    p.dac_gain = 200;
    p.input_pga = 20;
    return p;
}

/* Expected register sequence of the codec init (radio, hw 4, no boost). */
static void test_wm8510_init_sequence(void)
{
    struct codec_adjust c;
    struct wire w;
    setup(&c, &w);
    struct codec_adjust_init_params p = params();
    p.input_attenuation = 1;
    codec_adjust_init(&c, AUDIO_CODEC_WM8510, &p);
    static const struct expect e[] = {
        {0, 0x001}, {10, 0x040}, {54, 0x0ff}, {1, 0x05f}, {2, 0x015}, {3, 0x0ec}, {44, 0x004}, {47, 0x000},
        {7, 0x00a}, {4, 0x070}, {50, 0x001}, {6, 0x1e1}, {7, 0x00a}, {36, 0x00a}, {37, 0x03b}, {38, 0x009},
        {39, 0x066}, {49, 0x004 | 0x100}, {1, 0x05f | 0x020}, {2, 0x015 | 0x001}, {3, 0x0ec | 0x001},
        {14, 0x100 | 0x1b8}, {56, 0x001}, {10, 0x000}, {54, 0x0bf}, {11, 200}, {45, 0x80 | 20}};
    /* reg 49 starts at 0x002 and reg 1 / 2 / 3 hold their earlier writes; recompute the or-ed values */
    struct expect fixed[sizeof e / sizeof e[0]];
    memcpy(fixed, e, sizeof e);
    fixed[17].data = 0x002 | 0x004;
    fixed[18].data = 0x05f | 0x020;
    fixed[19].data = 0x015 | 0x001;
    fixed[20].data = 0x0ec | 0x001;
    fixed[21].data = 0x1b8 | 0x100;
    check_sequence(&w, fixed, sizeof e / sizeof e[0], "wm8510 init");
}

static void test_wm8510_init_variants(void)
{
    struct codec_adjust c;
    struct wire w;
    struct codec_adjust_init_params p = params();

    setup(&c, &w); /* swap, boosted radio (attenuation off), high DAC gain */
    p.swap_lr = true;
    p.input_attenuation = 0;
    p.dac_gain = 262;
    codec_adjust_init(&c, AUDIO_CODEC_WM8510, &p);
    CHECK_EQ_INT(47, w.w[7].reg);
    CHECK_EQ_INT(0x100, w.w[7].data);
    CHECK_EQ_INT(4, w.w[9].reg);
    CHECK_EQ_INT(0x76, w.w[9].data);
    CHECK_EQ_INT(11, w.w[w.n - 2].reg);
    CHECK_EQ_INT(255, w.w[w.n - 2].data);
    CHECK_EQ_INT(49, w.w[w.n - 3].reg); /* boost bit set, never cleared by init */
    CHECK_EQ_INT(0x002 | 0x004 | 0x008, w.w[w.n - 3].data);

    setup(&c, &w); /* old hardware always boosts; mode 11 disables it on new hardware */
    p = params();
    p.hw_rev = 3;
    codec_adjust_init(&c, AUDIO_CODEC_WM8510, &p);
    CHECK_EQ_INT(0x100, w.w[7].data);
    setup(&c, &w);
    p.hw_rev = 4;
    p.program_mode = 11;
    p.input_attenuation = 0;
    codec_adjust_init(&c, AUDIO_CODEC_WM8510, &p);
    CHECK_EQ_INT(0x000, w.w[7].data);
    setup(&c, &w);
    p = params();
    p.is_panel = true;
    p.input_preamp = true;
    codec_adjust_init(&c, AUDIO_CODEC_WM8510, &p);
    CHECK_EQ_INT(0x100, w.w[7].data);
}

static void test_wm8985_init_sequence(void)
{
    struct codec_adjust c;
    struct wire w;
    setup(&c, &w);
    struct codec_adjust_init_params p = params();
    p.input_attenuation = 1;
    p.is_panel = true;
    codec_adjust_init(&c, AUDIO_CODEC_WM8985, &p);
    static const struct expect e[] = {
        {0, 0x001}, {10, 0x040}, {52, 0x140}, {53, 0x140}, {54, 0x1ff}, {55, 0x1ff}, {1, 0x01b}, {2, 0x015},
        {3, 0x06f}, {44, 0x022}, {47, 0x000}, {48, 0x000}, {15, 0x1f3}, {16, 0x1f3}, {7, 0x08a}, {4, 0x070},
        {50, 0x01d}, {51, 0x01d}, {6, 0x1e1}, {7, 0x00a}, {36, 0x00a}, {37, 0x03b}, {38, 0x009}, {39, 0x066},
        {1, 0x03b}, {14, 0x1b8 | 0x100}, {56, 0}, {57, 0}, {10, 0x000}, {54, 0x1bf}, {55, 0x1bf}, {11, 0x100 | 200},
        {12, 0x100 | 200}, {45, 0x180 | 20}, {46, 0x180 | 20}};
    struct expect fixed[sizeof e / sizeof e[0]];
    memcpy(fixed, e, sizeof e);
    fixed[14].data = 0x080 | 0x00a; /* reg 7 shadow starts at 0x080 */
    fixed[24].data = 0x01b | 0x020;
    fixed[25].data = 0x100 | 0x1b8;
    check_sequence(&w, fixed, sizeof e / sizeof e[0], "wm8985 init");

    setup(&c, &w); /* radio unit: different power registers */
    p.is_panel = false;
    codec_adjust_init(&c, AUDIO_CODEC_WM8985, &p);
    CHECK_EQ_INT(0x3f, w.w[7].data);
    CHECK_EQ_INT(0x25, w.w[8].data);
}

/* Revision 5 (Control panel, WM8510) boosts the input stage only with inppreamp set; revision 3 always boosts,
 * also on the WM8985 where registers 47 and 48 carry it. */
static void test_input_boost_at_revision_5(void)
{
    struct codec_adjust c;
    struct wire w;
    struct codec_adjust_init_params p = params();

    p.hw_rev = 5;
    p.is_panel = true;
    p.input_preamp = false;
    setup(&c, &w);
    codec_adjust_init(&c, AUDIO_CODEC_WM8510, &p);
    CHECK_EQ_INT(47, w.w[7].reg);
    CHECK_EQ_INT(0x000, w.w[7].data);
    p.input_preamp = true;
    setup(&c, &w);
    codec_adjust_init(&c, AUDIO_CODEC_WM8510, &p);
    CHECK_EQ_INT(0x100, w.w[7].data);

    p.input_preamp = false;
    setup(&c, &w);
    codec_adjust_init(&c, AUDIO_CODEC_WM8985, &p);
    CHECK_EQ_INT(47, w.w[10].reg);
    CHECK_EQ_INT(0x000, w.w[10].data);
    CHECK_EQ_INT(48, w.w[11].reg);
    CHECK_EQ_INT(0x000, w.w[11].data);
    p.hw_rev = 3;
    setup(&c, &w);
    codec_adjust_init(&c, AUDIO_CODEC_WM8985, &p);
    CHECK_EQ_INT(0x100, w.w[10].data);
    CHECK_EQ_INT(0x100, w.w[11].data);
}

static void test_power_down_bypass_mute_highpass(void)
{
    struct codec_adjust c;
    struct wire w;
    setup(&c, &w);
    codec_adjust_power_down(&c, AUDIO_CODEC_WM8510);
    static const struct expect pd1[] = {{10, 0x40}, {54, 0x79}, {3, 0}, {2, 0}, {1, 0}};
    check_sequence(&w, pd1, 5, "wm8510 power down");

    setup(&c, &w);
    codec_adjust_set_bits(&c, AUDIO_CODEC_WM8985, 52, 0x40);
    codec_adjust_set_bits(&c, AUDIO_CODEC_WM8985, 55, 0x40);
    w.n = 0;
    codec_adjust_power_down(&c, AUDIO_CODEC_WM8985);
    static const struct expect pd2[] = {{10, 0x40}, {52, 0x39}, {53, 0x39}, {54, 0x39}, {55, 0x39}, {3, 0}, {2, 0}, {1, 0}};
    check_sequence(&w, pd2, 8, "wm8985 power down");

    setup(&c, &w);
    codec_adjust_bypass(&c, AUDIO_CODEC_WM8510, true);
    /* reg 50 shadow resets to 0x002: clearing bit 0 changes nothing, setting bit 1 keeps 0x002 */
    CHECK_EQ_INT(0x002, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 50));
    codec_adjust_bypass(&c, AUDIO_CODEC_WM8510, false);
    CHECK_EQ_INT(0x001, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 50));
    setup(&c, &w);
    codec_adjust_bypass(&c, AUDIO_CODEC_WM8985, true);
    CHECK_EQ_INT(0x002, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 50));
    CHECK_EQ_INT(0x002, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 51));
    CHECK_EQ_INT(0x180, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 43));
    CHECK_EQ_INT(6, (int)w.n);

    setup(&c, &w);
    codec_adjust_output_mute(&c, AUDIO_CODEC_WM8510, true);
    CHECK_EQ_INT(0x040, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 56));
    codec_adjust_output_mute(&c, AUDIO_CODEC_WM8510, false);
    CHECK_EQ_INT(0, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 56));
    codec_adjust_output_mute(&c, AUDIO_CODEC_WM8985, false);
    CHECK_EQ_INT(0x6f, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 3) & 0x6f);
    codec_adjust_output_mute(&c, AUDIO_CODEC_WM8985, true);
    CHECK_EQ_INT(0, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 3) & 0x6f);

    setup(&c, &w);
    codec_adjust_set_highpass(&c, AUDIO_CODEC_WM8510, 5);
    CHECK_EQ_INT(0x100 | 0x50, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 14));
    codec_adjust_set_highpass(&c, AUDIO_CODEC_WM8985, 0x0d); /* only 3 bits */
    CHECK_EQ_INT(0x100 | 0x50, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 14));
}

static void test_dac_dialog_wm8510(void)
{
    struct codec_adjust c;
    struct wire w;
    setup(&c, &w);
    struct codec_adjust_init_params p = params();
    struct codec_adjust_dialog d;
    char out[CODEC_ADJUST_TEXT_MAX];
    codec_adjust_dialog_begin(&c, &d, CODEC_DIALOG_DAC_GAIN, AUDIO_CODEC_WM8510, &p, out, sizeof out);
    CHECK_EQ_STR("DAC digital gain: + raises, - lowers, ESC cancels:\n \r 0", out); /* starts at 0, not the setting */
    CHECK_EQ_INT(0, d.value);
    codec_adjust_dialog_key(&c, &d, '-', out, sizeof out); /* floor at 0 */
    CHECK_EQ_STR("\r 0", out);
    codec_adjust_dialog_key(&c, &d, '+', out, sizeof out);
    CHECK_EQ_STR("\r 1", out);
    CHECK_EQ_INT(1, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 11));
    codec_adjust_dialog_key(&c, &d, 'x', out, sizeof out); /* any other key redraws */
    CHECK_EQ_STR("\r 1", out);
    for (int i = 0; i < 400; ++i)
        codec_adjust_dialog_key(&c, &d, '+', out, sizeof out);
    CHECK_EQ_INT(CODEC_ADJUST_DAC_MAX, d.value);
    CHECK_EQ_INT(255, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 11)); /* 262 - 7 */
    CHECK(codec_adjust_read(&c, AUDIO_CODEC_WM8510, 49) & 8);
    codec_adjust_dialog_key(&c, &d, '-', out, sizeof out);
    CHECK_EQ_INT(261, d.value);
    for (int i = 0; i < 6; ++i)
        codec_adjust_dialog_key(&c, &d, '-', out, sizeof out);
    CHECK_EQ_INT(255, d.value);
    CHECK_EQ_INT(255, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 11));
    CHECK_EQ_INT(0, codec_adjust_read(&c, AUDIO_CODEC_WM8510, 49) & 8); /* dialog clears the boost bit */
    const size_t before = w.n;
    codec_adjust_dialog_key(&c, &d, CODEC_ADJUST_KEY_ESC, out, sizeof out);
    CHECK(d.done);
    CHECK_EQ_STR("", out);
    CHECK_EQ_INT((int)before, (int)w.n); /* ESC writes nothing: the last value stays programmed */
    codec_adjust_dialog_key(&c, &d, '+', out, sizeof out);
    CHECK_EQ_INT(255, d.value);
}

static void test_dialog_texts_match_reference(void)
{
    struct codec_adjust c;
    struct wire w;
    setup(&c, &w);
    struct codec_adjust_init_params p = params();
    struct codec_adjust_dialog d;
    char out[CODEC_ADJUST_TEXT_MAX], want[CODEC_ADJUST_TEXT_MAX];
    codec_adjust_dialog_begin(&c, &d, CODEC_DIALOG_DAC_GAIN, AUDIO_CODEC_WM8510, &p, out, sizeof out);
    snprintf(want, sizeof want, "DAC digital gain: + raises, - lowers, ESC cancels:\n " FW_WEB_DIALOG_VALUE_WM8510, 0);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(want, out);
    codec_adjust_dialog_begin(&c, &d, CODEC_DIALOG_INPUT_PGA, AUDIO_CODEC_WM8985, &p, out, sizeof out);
    snprintf(want, sizeof want, "Input PGA gain: + raises, - lowers, ESC cancels:\n " FW_WEB_DIALOG_VALUE_WM8985, 20);   /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR(want, out);
}

static void test_pga_dialog_wm8985(void)
{
    struct codec_adjust c;
    struct wire w;
    setup(&c, &w);
    struct codec_adjust_init_params p = params();
    p.input_pga = 60;
    struct codec_adjust_dialog d;
    char out[CODEC_ADJUST_TEXT_MAX];
    codec_adjust_dialog_begin(&c, &d, CODEC_DIALOG_INPUT_PGA, AUDIO_CODEC_WM8985, &p, out, sizeof out);
    CHECK_EQ_STR("Input PGA gain: + raises, - lowers, ESC cancels:\n \r60  ", out); /* starts at the setting */
    CHECK_EQ_INT(0x180 | 60, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 45));
    CHECK_EQ_INT(0x180 | 60, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 46));
    for (int i = 0; i < 10; ++i)
        codec_adjust_dialog_key(&c, &d, '+', out, sizeof out);
    CHECK_EQ_INT(CODEC_ADJUST_PGA_MAX, d.value);
    CHECK_EQ_STR("\r63  ", out);
    CHECK_EQ_INT(0x180 | 63, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 46));

    codec_adjust_dialog_begin(&c, &d, CODEC_DIALOG_DAC_GAIN, AUDIO_CODEC_WM8985, &p, out, sizeof out);
    CHECK_EQ_INT(200, d.value);
    CHECK_EQ_INT(0x100 | 200, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 11));
    for (int i = 0; i < 70; ++i)
        codec_adjust_dialog_key(&c, &d, '+', out, sizeof out);
    CHECK_EQ_INT(262, d.value);
    CHECK_EQ_INT(0x100 | 255, codec_adjust_read(&c, AUDIO_CODEC_WM8985, 12));
}

int main(void)
{
    RUN(test_shadow_and_bit_ops);
    RUN(test_rate_programming);
    RUN(test_wm8510_init_sequence);
    RUN(test_wm8510_init_variants);
    RUN(test_wm8985_init_sequence);
    RUN(test_input_boost_at_revision_5);
    RUN(test_power_down_bypass_mute_highpass);
    RUN(test_dac_dialog_wm8510);
    RUN(test_pga_dialog_wm8985);
    RUN(test_dialog_texts_match_reference);
    return test_report("codec_adjust");
}
