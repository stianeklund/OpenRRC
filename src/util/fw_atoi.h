/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef FW_ATOI_H
#define FW_ATOI_H

#include <stdint.h>

/* Decimal text to int32, the parsing rule of numeric text fields.
 * Skips leading white space, accepts one optional sign, reads decimal digits and stops at the first other character.
 * No digits give 0. A value outside the int range saturates at INT32_MAX / INT32_MIN instead of wrapping, so the result
 * does not depend on the host C library. */
int32_t fw_atoi(const char *text);

#endif
