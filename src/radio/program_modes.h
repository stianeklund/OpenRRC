/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Names of the program modes, as the console menu, the boot banner and the web pages list them. */
#ifndef RRC_RADIO_PROGRAM_MODES_H
#define RRC_RADIO_PROGRAM_MODES_H

#include <stdint.h>

/* Modes 0..19 are those of v2.95; mode 20 is OpenRRC's own (modes_d.h MODES_D_CTRL). */
enum { PROGRAM_MODE_COUNT = 21 };

/* "<number> - <radio>" for `mode` below PROGRAM_MODE_COUNT, otherwise NULL. */
const char *program_mode_name(uint8_t mode);

#endif
