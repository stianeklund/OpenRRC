/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "radio/program_modes.h"

#include <stddef.h>

#include "radio/modes_d.h"

static const char *const NAMES[PROGRAM_MODE_COUNT] = {
    "0 - Transparent serial",
    "1 - Icom CI-V",
    "2 - Icom IC-7100, IC-706, IC-703",
    "3 - Yaesu FT-8x7, FT-1000 series",
    "4 - Yaesu, Kenwood or Elecraft CAT",
    "5 - Kenwood TS-480, TM-D710, TM-V71",
    "6 - Aurora",
    "7 - Icom IC-R2500, IC-2725",
    "8 - Kenwood TS-2000, TM-D700",
    "9 - Icom IC-E2820",
    "10 - Yaesu FT-450/950/2000/5000/9000 twin",
    "11 - Transparent serial, 2- or 4-wire",
    "12 - Alinco DX-SR8",
    "13 - Icom ID-E880",
    "14 - Elecraft K3 twin",
    "15 - Yaesu FT-857, FT-8900",
    "16 - Yaesu FT-100",
    "17 - Yaesu FTM-350",
    "18 - Kenwood TS-590 twin",
    "19 - IC-8100",
    "20 - Kenwood CAT controller",
};

_Static_assert(MODES_D_CTRL == PROGRAM_MODE_COUNT - 1, "the last name is the OpenRRC mode");

const char *program_mode_name(uint8_t mode)
{
    return mode < PROGRAM_MODE_COUNT ? NAMES[mode] : NULL;
}
