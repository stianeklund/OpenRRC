/* SPDX-License-Identifier: GPL-3.0-or-later */
/* EGI template engine. */
#include "web/egi.h"

#include <string.h>

#include "test.h"

static void expand(const char *text, enum egi_names names, bool login, char *out, size_t cap)
{
    struct html_sink s;
    struct egi_env env = {login};
    html_sink_init(&s, out, cap);
    egi_expand(&s, text, names, &env);
    CHECK(!s.overflow);
}

static void test_plain_text_is_identity(void)
{
    char out[64];
    expand("<b>hello</b>\r\n", EGI_NAMES_LOWER, true, out, sizeof out);
    CHECK_EQ_STR("<b>hello</b>\r\n", out);
}

static void test_unknown_variable_is_copied_back(void)
{
    char out[64];
    expand("a $nothing b $ c $", EGI_NAMES_MIXED, true, out, sizeof out);
    CHECK_EQ_STR("a $nothing b $ c $", out);
}

static void test_login_button_only_in_mixed_engine(void)
{
    char out[256];
    expand("x$loginBtn\n", EGI_NAMES_MIXED, true, out, sizeof out);
    CHECK(strstr(out, "action=\"/login\"") != NULL);
    CHECK(strstr(out, "value=\"Log in\"") != NULL);
    CHECK(out[0] == 'x' && out[strlen(out) - 1] == '\n');
    /* Lower-case engine: the name stops at 'B', "login" is unknown, so the text comes back unchanged. */
    expand("x$loginBtn\n", EGI_NAMES_LOWER, true, out, sizeof out);
    CHECK_EQ_STR("x$loginBtn\n", out);
}

static void test_login_button_empty_without_accounts(void)
{
    char out[64];
    expand("a$loginBtn\nb", EGI_NAMES_MIXED, false, out, sizeof out);
    CHECK_EQ_STR("a\nb", out);
}

static void test_name_is_cut_at_sixteen_characters(void)
{
    char out[96];
    expand("$abcdefghijklmnopqrst", EGI_NAMES_LOWER, true, out, sizeof out);
    CHECK_EQ_STR("$abcdefghijklmnopqrst", out);
}

static void test_overflow_is_sticky_and_safe(void)
{
    char out[8];
    struct html_sink s;
    struct egi_env env = {true};
    html_sink_init(&s, out, sizeof out);
    egi_expand(&s, "0123456789 $loginBtn", EGI_NAMES_MIXED, &env);
    CHECK(s.overflow);
    CHECK(html_sink_finish(&s) == 0);
    CHECK(strlen(out) < sizeof out);
}

int main(void)
{
    RUN(test_plain_text_is_identity);
    RUN(test_unknown_variable_is_copied_back);
    RUN(test_login_button_only_in_mixed_engine);
    RUN(test_login_button_empty_without_accounts);
    RUN(test_name_is_cut_at_sixteen_characters);
    RUN(test_overflow_is_sticky_and_safe);
    return test_report("egi");
}
