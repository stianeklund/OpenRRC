/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "audio/codec_adjust.h"
#include "util/fmt.h"

#include <string.h>

/* Power-up values of the shadow registers (the parts' reset values). */
static const uint16_t WM8510_RESET[CODEC_WM8510_REG_COUNT] = {
    0x000, 0x000, 0x000, 0x000, 0x050, 0x000, 0x140, 0x000, 0x000, 0x000, 0x000, 0x0ff, 0x000, 0x000, 0x100,
    0x0ff, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x032, 0x000, 0x000, 0x000, 0x000, 0x000,
    0x000, 0x000, 0x038, 0x00b, 0x032, 0x000, 0x008, 0x00c, 0x093, 0x0e9, 0x000, 0x000, 0x000, 0x000, 0x003,
    0x010, 0x000, 0x100, 0x000, 0x002, 0x000, 0x000, 0x000, 0x000, 0x039, 0x000, 0x000};
static const uint16_t WM8985_RESET[CODEC_WM8985_REG_COUNT] = {
    0x000, 0x000, 0x000, 0x000, 0x050, 0x000, 0x140, 0x080, 0x000, 0x000, 0x000, 0x0ff, 0x0ff, 0x000, 0x100,
    0x0ff, 0x0ff, 0x000, 0x12c, 0x02c, 0x02c, 0x02c, 0x02c, 0x008, 0x032, 0x000, 0x000, 0x000, 0x000, 0x000,
    0x000, 0x000, 0x038, 0x00b, 0x032, 0x000, 0x008, 0x00c, 0x093, 0x0e9, 0x000, 0x000, 0x000, 0x000, 0x003,
    0x010, 0x010, 0x100, 0x100, 0x002, 0x001, 0x001, 0x039, 0x039, 0x039, 0x039, 0x001, 0x001, 0x000, 0x000,
    0x000, 0x000};

static struct codec_adjust_chip *chip_of(struct codec_adjust *c, enum audio_codec_type type)
{
    return type == AUDIO_CODEC_WM8985 ? &c->wm8985 : &c->wm8510;
}

static unsigned reg_count(enum audio_codec_type type)
{
    return type == AUDIO_CODEC_WM8985 ? CODEC_WM8985_REG_COUNT : CODEC_WM8510_REG_COUNT;
}

void codec_adjust_init_state(struct codec_adjust *c, const struct codec_adjust_hal *hal)
{
    memset(c, 0, sizeof(*c));
    c->hal = *hal;
    memcpy(c->wm8510.shadow, WM8510_RESET, sizeof(WM8510_RESET));
    memcpy(c->wm8985.shadow, WM8985_RESET, sizeof(WM8985_RESET));
    c->wm8510.rate_hz = c->wm8985.rate_hz = 8000;
    c->wm8510.rate_khz = c->wm8985.rate_khz = 8;
    c->wm8510.master = c->wm8985.master = true;
}

uint16_t codec_adjust_read(const struct codec_adjust *c, enum audio_codec_type type, unsigned reg)
{
    if (reg >= reg_count(type))
        return 0xffff;
    return (type == AUDIO_CODEC_WM8985 ? c->wm8985.shadow : c->wm8510.shadow)[reg];
}

static void send(struct codec_adjust *c, unsigned reg, uint16_t value)
{
    /* The data's upper bit is ORed straight into the address byte; values above 0x1ff
     * would therefore change the register number. Callers only pass 9-bit values. */
    c->hal.write(c->hal.ctx, (uint8_t)((reg << 1) | (unsigned)(value >> 8)), (uint8_t)value);
}

void codec_adjust_write(struct codec_adjust *c, enum audio_codec_type type, unsigned reg, uint16_t value)
{
    if (reg >= reg_count(type))
        return;
    chip_of(c, type)->shadow[reg] = value;
    send(c, reg, value);
}

void codec_adjust_set_bits(struct codec_adjust *c, enum audio_codec_type type, unsigned reg, uint16_t mask)
{
    if (reg >= reg_count(type))
        return;
    codec_adjust_write(c, type, reg, (uint16_t)(chip_of(c, type)->shadow[reg] | mask));
}

void codec_adjust_clear_bits(struct codec_adjust *c, enum audio_codec_type type, unsigned reg, uint16_t mask)
{
    if (reg >= reg_count(type))
        return;
    codec_adjust_write(c, type, reg, (uint16_t)(chip_of(c, type)->shadow[reg] & (uint16_t)~mask));
}

void codec_adjust_set_rate(struct codec_adjust *c, enum audio_codec_type type, uint16_t hz)
{
    unsigned clock_bits;
    unsigned divider;
    switch (hz) {
    case 16000: clock_bits = 0xa0; divider = 6; break;
    case 24000: clock_bits = 0x80; divider = 4; break;
    case 12000: clock_bits = 0xc0; divider = 8; break;
    default: clock_bits = 0xe0; divider = 10; break;
    }
    struct codec_adjust_chip *chip = chip_of(c, type);
    codec_adjust_write(c, type, 6, (uint16_t)((chip->master ? 1u : 0u) | 0x100u | clock_bits));
    codec_adjust_write(c, type, 7, (uint16_t)divider);
    chip->rate_hz = hz;
    chip->rate_khz = (uint16_t)(hz / 1000u);
}

static bool input_stage_boosted(const struct codec_adjust_init_params *p)
{
    if (p->hw_rev < 4)
        return true;
    if (p->program_mode == 11)
        return false;
    if (p->is_panel)
        return p->input_preamp;
    return p->input_attenuation < 1; /* 1 - x, with x >= 2 counted as 0 */
}

void codec_adjust_apply_dac_gain(struct codec_adjust *c, enum audio_codec_type type, uint16_t value)
{
    if (type == AUDIO_CODEC_WM8985) {
        const uint16_t v = value >= 0x100 ? (uint16_t)(value - 7u) : value;
        codec_adjust_write(c, type, 11, (uint16_t)(v | 0x100u));
        codec_adjust_write(c, type, 12, (uint16_t)(v | 0x100u));
        return;
    }
    if (value >= 0x100) {
        codec_adjust_set_bits(c, type, 49, 8);
        codec_adjust_write(c, type, 11, (uint16_t)(value - 7u));
    } else {
        codec_adjust_clear_bits(c, type, 49, 8);
        codec_adjust_write(c, type, 11, value);
    }
}

void codec_adjust_apply_input_pga(struct codec_adjust *c, enum audio_codec_type type, uint8_t value)
{
    if (type == AUDIO_CODEC_WM8985) {
        codec_adjust_write(c, type, 45, (uint16_t)(value | 0x180u));
        codec_adjust_write(c, type, 46, (uint16_t)(value | 0x180u));
        return;
    }
    codec_adjust_write(c, type, 45, (uint16_t)(value | 0x80u));
}

static void init_wm8510(struct codec_adjust *c, const struct codec_adjust_init_params *p)
{
    const enum audio_codec_type t = AUDIO_CODEC_WM8510;
    c->wm8510.master = p->master;
    codec_adjust_set_bits(c, t, 0, 1);
    codec_adjust_set_bits(c, t, 10, 0x40);
    codec_adjust_set_bits(c, t, 54, 0xff);
    codec_adjust_write(c, t, 1, 0x5f);
    codec_adjust_set_bits(c, t, 2, 0x15);
    codec_adjust_set_bits(c, t, 3, 0xec);
    codec_adjust_write(c, t, 44, 4);
    codec_adjust_write(c, t, 47, input_stage_boosted(p) ? 0x100 : 0);
    codec_adjust_set_bits(c, t, 7, 10);
    codec_adjust_set_bits(c, t, 4, p->swap_lr ? 0x76 : 0x70);
    codec_adjust_write(c, t, 50, 1);
    codec_adjust_set_rate(c, t, c->wm8510.rate_hz);
    codec_adjust_write(c, t, 36, 10);
    codec_adjust_write(c, t, 37, 0x3b);
    codec_adjust_write(c, t, 38, 9);
    codec_adjust_write(c, t, 39, 0x66);
    codec_adjust_set_bits(c, t, 49, 4);
    codec_adjust_set_bits(c, t, 1, 0x20);
    codec_adjust_set_bits(c, t, 2, 1);
    codec_adjust_set_bits(c, t, 3, 1);
    codec_adjust_set_bits(c, t, 14, 0x1b8);
    codec_adjust_set_bits(c, t, 56, 1);
    codec_adjust_clear_bits(c, t, 10, 0x40);
    codec_adjust_clear_bits(c, t, 54, 0x40);
    /* Unlike the console dialog, init never clears the boost bit again. */
    if (p->dac_gain >= 0x100) {
        codec_adjust_set_bits(c, t, 49, 8);
        codec_adjust_write(c, t, 11, (uint16_t)(p->dac_gain - 7u));
    } else {
        codec_adjust_write(c, t, 11, p->dac_gain);
    }
    codec_adjust_apply_input_pga(c, t, p->input_pga);
}

static void init_wm8985(struct codec_adjust *c, const struct codec_adjust_init_params *p)
{
    const enum audio_codec_type t = AUDIO_CODEC_WM8985;
    c->wm8985.master = p->master;
    codec_adjust_set_bits(c, t, 0, 1);
    codec_adjust_set_bits(c, t, 10, 0x40);
    codec_adjust_write(c, t, 52, 0x140);
    codec_adjust_write(c, t, 53, 0x140);
    codec_adjust_write(c, t, 54, 0x1ff);
    codec_adjust_write(c, t, 55, 0x1ff);
    codec_adjust_write(c, t, 1, 0x1b);
    codec_adjust_write(c, t, 2, p->is_panel ? 0x15 : 0x3f);
    codec_adjust_write(c, t, 3, p->is_panel ? 0x6f : 0x25);
    codec_adjust_write(c, t, 44, 0x22);
    const uint16_t boost = input_stage_boosted(p) ? 0x100 : 0;
    codec_adjust_write(c, t, 47, boost);
    codec_adjust_write(c, t, 48, boost);
    codec_adjust_write(c, t, 15, 0x1f3);
    codec_adjust_write(c, t, 16, 0x1f3);
    codec_adjust_set_bits(c, t, 7, 10);
    codec_adjust_set_bits(c, t, 4, p->swap_lr ? 0x76 : 0x70);
    codec_adjust_write(c, t, 50, 0x1d);
    codec_adjust_write(c, t, 51, 0x1d);
    codec_adjust_set_rate(c, t, c->wm8985.rate_hz);
    codec_adjust_write(c, t, 36, 10);
    codec_adjust_write(c, t, 37, 0x3b);
    codec_adjust_write(c, t, 38, 9);
    codec_adjust_write(c, t, 39, 0x66);
    codec_adjust_set_bits(c, t, 1, 0x20);
    codec_adjust_set_bits(c, t, 14, 0x1b8);
    codec_adjust_write(c, t, 56, 0);
    codec_adjust_write(c, t, 57, 0);
    codec_adjust_clear_bits(c, t, 10, 0x40);
    codec_adjust_clear_bits(c, t, 54, 0x40);
    codec_adjust_clear_bits(c, t, 55, 0x40);
    codec_adjust_apply_dac_gain(c, t, p->dac_gain);
    codec_adjust_apply_input_pga(c, t, p->input_pga);
}

void codec_adjust_init(struct codec_adjust *c, enum audio_codec_type type, const struct codec_adjust_init_params *params)
{
    if (type == AUDIO_CODEC_WM8985)
        init_wm8985(c, params);
    else if (type == AUDIO_CODEC_WM8510)
        init_wm8510(c, params);
}

void codec_adjust_power_down(struct codec_adjust *c, enum audio_codec_type type)
{
    if (type == AUDIO_CODEC_WM8985) {
        codec_adjust_set_bits(c, type, 10, 0x40);
        for (unsigned reg = 52; reg <= 55; ++reg)
            codec_adjust_clear_bits(c, type, reg, 0x40);
    } else {
        codec_adjust_set_bits(c, type, 10, 0x40);
        codec_adjust_set_bits(c, type, 54, 0x40);
    }
    codec_adjust_write(c, type, 3, 0);
    codec_adjust_write(c, type, 2, 0);
    codec_adjust_write(c, type, 1, 0);
}

void codec_adjust_bypass(struct codec_adjust *c, enum audio_codec_type type, bool on)
{
    if (type == AUDIO_CODEC_WM8985) {
        if (!on) {
            codec_adjust_set_bits(c, type, 50, 1);
            codec_adjust_set_bits(c, type, 51, 1);
            codec_adjust_clear_bits(c, type, 50, 2);
            codec_adjust_clear_bits(c, type, 51, 2);
            codec_adjust_clear_bits(c, type, 43, 0x80);
            codec_adjust_clear_bits(c, type, 43, 0x100);
        } else {
            codec_adjust_clear_bits(c, type, 50, 1);
            codec_adjust_clear_bits(c, type, 51, 1);
            codec_adjust_set_bits(c, type, 50, 2);
            codec_adjust_set_bits(c, type, 51, 2);
            codec_adjust_set_bits(c, type, 43, 0x80);
            codec_adjust_set_bits(c, type, 43, 0x100);
        }
        return;
    }
    if (!on) {
        codec_adjust_set_bits(c, type, 50, 1);
        codec_adjust_clear_bits(c, type, 50, 2);
    } else {
        codec_adjust_clear_bits(c, type, 50, 1);
        codec_adjust_set_bits(c, type, 50, 2);
    }
}

void codec_adjust_output_mute(struct codec_adjust *c, enum audio_codec_type type, bool on)
{
    if (type == AUDIO_CODEC_WM8985) {
        if (!on)
            codec_adjust_set_bits(c, type, 3, 0x6f);
        else
            codec_adjust_clear_bits(c, type, 3, 0x6f);
        return;
    }
    if (on)
        codec_adjust_set_bits(c, type, 56, 0x40);
    else
        codec_adjust_clear_bits(c, type, 56, 0x40);
}

void codec_adjust_set_highpass(struct codec_adjust *c, enum audio_codec_type type, uint8_t code)
{
    const uint16_t old = chip_of(c, type)->shadow[14];
    codec_adjust_write(c, type, 14, (uint16_t)((old & ~0x70u) | ((unsigned)(code & 7u) << 4)));
}

/* ---- dialogs --------------------------------------------------------------------------------- */

static void apply_dialog_value(struct codec_adjust *c, const struct codec_adjust_dialog *d)
{
    if (d->kind == CODEC_DIALOG_DAC_GAIN)
        codec_adjust_apply_dac_gain(c, d->type, d->value);
    else
        codec_adjust_apply_input_pga(c, d->type, (uint8_t)d->value);
}

static void render_value(const struct codec_adjust_dialog *d, char *out, size_t cap)
{
    fmt_snprintf(out, cap, d->type == AUDIO_CODEC_WM8985 ? "\r%d  " : "\r %d", (int)d->value);
}

void codec_adjust_dialog_begin(struct codec_adjust *c, struct codec_adjust_dialog *d, enum codec_adjust_dialog_kind kind,
                               enum audio_codec_type type, const struct codec_adjust_init_params *settings,
                               char *out, size_t cap)
{
    d->kind = kind;
    d->type = type;
    d->done = false;
    d->value = 0;
    if (type == AUDIO_CODEC_WM8985)
        d->value = kind == CODEC_DIALOG_DAC_GAIN ? settings->dac_gain : settings->input_pga;
    apply_dialog_value(c, d);
    const char *prompt = kind == CODEC_DIALOG_DAC_GAIN
                             ? "DAC digital gain: + raises, - lowers, ESC cancels:\n "
                             : "Input PGA gain: + raises, - lowers, ESC cancels:\n ";
    int n = fmt_snprintf(out, cap, "%s", prompt);
    if (n > 0 && (size_t)n < cap)
        render_value(d, out + n, cap - (size_t)n);
}

void codec_adjust_dialog_key(struct codec_adjust *c, struct codec_adjust_dialog *d, int key, char *out, size_t cap)
{
    const unsigned max = d->kind == CODEC_DIALOG_DAC_GAIN ? CODEC_ADJUST_DAC_MAX : CODEC_ADJUST_PGA_MAX;
    if (cap > 0)
        out[0] = '\0';
    if (d->done)
        return;
    if (key == '+' && d->value < max)
        d->value++;
    else if (key == '-' && d->value != 0)
        d->value--;
    if (key == CODEC_ADJUST_KEY_ESC) {
        d->done = true;
        return;
    }
    apply_dialog_value(c, d);
    render_value(d, out, cap);
}
