/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Serial-console setup editor and viewer (console "sys" menu keys 1 and 2).
 *
 * One pass over a fixed list of prompts. Each prompt prints "\n<label> : <current text>"; in edit
 * mode the line can then be changed (printable characters up to the field width, backspace, CR or ESC
 * ends the line, ESC does NOT cancel) and the text is converted back into the field. In view mode
 * only the lines are printed (the image is still written back with the same values, which also applies
 * the input-gain clamp). The prompts cover fields the web setup pages do not (identity, STUN server,
 * Wi-Fi networks, SIP realm, DDNS names). */
#ifndef RRC_APP_SETUP_EDITOR_H
#define RRC_APP_SETUP_EDITOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "settings/settings.h"

struct setup_editor_io {
    void *ctx;
    void (*put)(void *ctx, uint8_t c);   /* console output; LF is expanded to CR LF by the editor's printf */
    int (*get)(void *ctx);               /* blocking read; a negative value ends the line like ESC */
};

struct setup_editor_options {
    bool edit;                 /* false: view only */
    /* Identity-changed flag: lets the identity items (serial, MAC, product ID) be edited although
     * their checksums are valid. */
    bool identity_unlocked;
};

/* Runs every prompt in order. `s` is changed in place; nothing is sealed or saved here. */
void setup_editor_run(struct settings *s, const struct setup_editor_options *opt, const struct setup_editor_io *io);

/* Prompt table for tests: label, image offset and capacity (characters + NUL) of every plain row. */
struct setup_editor_row_info {
    const char *label;
    uint16_t offset;
    uint8_t max_chars;
};
size_t setup_editor_row_count(void);
bool setup_editor_row_info(size_t index, struct setup_editor_row_info *out);

#endif
