/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "radio/program_modes.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static void test_names(void)
{
    CHECK_EQ_INT(21, PROGRAM_MODE_COUNT);
    CHECK_EQ_STR("0 - Transparent serial", program_mode_name(0));
    CHECK_EQ_STR("10 - Yaesu FT-450/950/2000/5000/9000 twin", program_mode_name(10));
    CHECK_EQ_STR("19 - IC-8100", program_mode_name(19));
    CHECK_EQ_STR("20 - Kenwood CAT controller", program_mode_name(20));
}

/* Every name starts with its own number, then " - ". */
static void test_names_carry_their_number(void)
{
    for (unsigned mode = 0; mode < PROGRAM_MODE_COUNT; ++mode) {
        const char *name = program_mode_name((uint8_t)mode);
        char *end;

        CHECK(name != NULL);
        if (name == NULL)
            continue;
        CHECK_EQ_INT((int)mode, (int)strtoul(name, &end, 10));
        CHECK(strncmp(end, " - ", 3) == 0);
    }
}

static void test_out_of_range_is_null(void)
{
    CHECK(program_mode_name(PROGRAM_MODE_COUNT) == NULL);
    CHECK(program_mode_name(255) == NULL);
}

int main(void)
{
    RUN(test_names);
    RUN(test_names_carry_their_number);
    RUN(test_out_of_range_is_null);
    return test_report("program_modes");
}
