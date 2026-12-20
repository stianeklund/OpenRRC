/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Codec register file and the console adjust dialogs of the RRC-1258 (WM8510 and WM8985).
 *
 * Both codecs take 16-bit control words: 7 bits of register number and 9 bits of data. The module keeps
 * a shadow of every register (the parts are write-only) so that set-bits / clear-bits work, and sends
 * the two control bytes through a HAL callback. No hardware access, no globals. */
#ifndef RRC_AUDIO_CODEC_ADJUST_H
#define RRC_AUDIO_CODEC_ADJUST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "audio/audio_control.h"

enum {
    CODEC_WM8510_REG_COUNT = 57,
    CODEC_WM8985_REG_COUNT = 62,
    CODEC_ADJUST_DAC_MAX = 262,     /* console dialog: 0 .. 262 */
    CODEC_ADJUST_PGA_MAX = 63,
    CODEC_ADJUST_TEXT_MAX = 128,
    CODEC_ADJUST_KEY_ESC = 0x1b
};

struct codec_adjust_hal {
    void *ctx;
    /* Sends one control word: byte0 = (reg << 1) | (data >> 8), byte1 = data & 0xff. */
    void (*write)(void *ctx, uint8_t byte0, uint8_t byte1);
};

/* Inputs of the full register initialization (settings and board data it reads). */
struct codec_adjust_init_params {
    bool master;               /* stored for the rate programming */
    bool swap_lr;              /* 0x76 instead of 0x70 into the interface register */
    uint8_t hw_rev;            /* hardware revision */
    uint8_t program_mode;      /* setting "mode" (11 selects the line input path) */
    bool is_panel;             /* setting "CtrlPanel" */
    bool input_preamp;         /* setting "inppreamp" (panel units) */
    uint8_t input_attenuation; /* setting "inpAttenuation" (radio units) */
    uint16_t dac_gain;         /* setting "dacdigvol16" */
    uint8_t input_pga;         /* setting "inppga" */
};

struct codec_adjust_chip {
    uint16_t shadow[CODEC_WM8985_REG_COUNT];
    uint16_t rate_hz;          /* last programmed rate */
    uint16_t rate_khz;
    bool master;
};

struct codec_adjust {
    struct codec_adjust_hal hal;
    struct codec_adjust_chip wm8510;
    struct codec_adjust_chip wm8985;
};

/* Shadows and rates at their power-up values. */
void codec_adjust_init_state(struct codec_adjust *c, const struct codec_adjust_hal *hal);

/* 0xffff when the register number is out of range. */
uint16_t codec_adjust_read(const struct codec_adjust *c, enum audio_codec_type type, unsigned reg);
void codec_adjust_write(struct codec_adjust *c, enum audio_codec_type type, unsigned reg, uint16_t value);
void codec_adjust_set_bits(struct codec_adjust *c, enum audio_codec_type type, unsigned reg, uint16_t mask);
void codec_adjust_clear_bits(struct codec_adjust *c, enum audio_codec_type type, unsigned reg, uint16_t mask);

/* Clock registers for a sample rate: 16000, 24000 and 12000 Hz have their own
 * settings, every other value programs the 8 kHz one. */
void codec_adjust_set_rate(struct codec_adjust *c, enum audio_codec_type type, uint16_t hz);
/* Full register initialisation. With `params->master` the flag is stored first, then the register sequence runs. */
void codec_adjust_init(struct codec_adjust *c, enum audio_codec_type type, const struct codec_adjust_init_params *params);
/* Power-down sequence. */
void codec_adjust_power_down(struct codec_adjust *c, enum audio_codec_type type);
/* `on` routes the input around the DAC. */
void codec_adjust_bypass(struct codec_adjust *c, enum audio_codec_type type, bool on);
/* `on` mutes the output. */
void codec_adjust_output_mute(struct codec_adjust *c, enum audio_codec_type type, bool on);
/* Input high-pass code 0..7 into bits 6:4 of register 14. */
void codec_adjust_set_highpass(struct codec_adjust *c, enum audio_codec_type type, uint8_t code);
/* Programs the output gain and input gain registers (the inner steps of the dialogs, also the tail of init). */
void codec_adjust_apply_dac_gain(struct codec_adjust *c, enum audio_codec_type type, uint16_t value);
void codec_adjust_apply_input_pga(struct codec_adjust *c, enum audio_codec_type type, uint8_t value);

/* ---- console dialogs ------------------------------------------------------------------------ */

enum codec_adjust_dialog_kind { CODEC_DIALOG_DAC_GAIN, CODEC_DIALOG_INPUT_PGA };

struct codec_adjust_dialog {
    enum codec_adjust_dialog_kind kind;
    enum audio_codec_type type;
    uint16_t value;
    bool done;
};

/* Starts a dialog. Text for the console (prompt plus the first value) goes to `out`. The start value
 * is 0 for the WM8510 routines and the stored setting for the WM8985 routines. */
void codec_adjust_dialog_begin(struct codec_adjust *c, struct codec_adjust_dialog *d, enum codec_adjust_dialog_kind kind,
                               enum audio_codec_type type, const struct codec_adjust_init_params *settings,
                               char *out, size_t cap);
/* One console key. '+' and '-' step the value, ESC ends the dialog (the last value stays programmed),
 * any other key redraws. Redraw text goes to `out` (empty when the dialog is done). */
void codec_adjust_dialog_key(struct codec_adjust *c, struct codec_adjust_dialog *d, int key, char *out, size_t cap);

#endif
