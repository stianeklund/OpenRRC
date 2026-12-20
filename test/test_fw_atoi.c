/* SPDX-License-Identifier: GPL-3.0-or-later */
/* fw_atoi: decimal text to a 32-bit number, with the same result on every host. */
#include <stdint.h>

#include "util/fw_atoi.h"
#include "test.h"

static void test_plain_numbers_and_empty_input(void)
{
    CHECK_EQ_INT(0, fw_atoi(""));
    CHECK_EQ_INT(0, fw_atoi("abc"));
    CHECK_EQ_INT(0, fw_atoi("+"));
    CHECK_EQ_INT(5, fw_atoi("5 INVITE"));
    CHECK_EQ_INT(13001, fw_atoi("13001RTP"));
}

static void test_blanks_and_sign(void)
{
    CHECK_EQ_INT(41, fw_atoi(" \t\r\n\v\f41"));
    CHECK_EQ_INT(41, fw_atoi("+41"));
    CHECK_EQ_INT(-1, fw_atoi("-1"));
    CHECK_EQ_INT(0, fw_atoi("- 1"));
    CHECK_EQ_INT(0, fw_atoi("--1"));
}

static void test_values_outside_the_int_range_saturate(void)
{
    CHECK_EQ_INT(INT32_MAX, fw_atoi("2147483647"));
    CHECK_EQ_INT(INT32_MAX, fw_atoi("2147483648"));
    CHECK_EQ_INT(INT32_MAX, fw_atoi("4294967296"));
    CHECK_EQ_INT(INT32_MAX, fw_atoi("99999999999999999999999999"));
    CHECK_EQ_INT(INT32_MIN, fw_atoi("-2147483648"));
    CHECK_EQ_INT(INT32_MIN, fw_atoi("-4294967296"));
    CHECK_EQ_INT(INT32_MIN, fw_atoi("-99999999999999999999999999"));
}

int main(void)
{
    RUN(test_plain_numbers_and_empty_input);
    RUN(test_blanks_and_sign);
    RUN(test_values_outside_the_int_range_saturate);
    return test_report("fw_atoi");
}
