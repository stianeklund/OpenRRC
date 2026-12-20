/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web/egi.h"

#include <string.h>

static bool is_name_char(char c, enum egi_names names)
{
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
        return true;
    }
    return names == EGI_NAMES_MIXED && c >= 'A' && c <= 'Z';
}

/* The only variable the engine expands. */
static void put_login_button(struct html_sink *out, const struct egi_env *env)
{
    if (!env->login_available) {
        return;
    }
    html_sink_put(out, "<hr size=\"1\">\r\n<form action=\"/login\" method=\"post\" target=\"_top\">"
                       "<input type=\"submit\" name=\"login\" value=\"Log in\"></form>");
}

void egi_expand(struct html_sink *out, const char *text, enum egi_names names, const struct egi_env *env)
{
    while (*text != '\0') {
        if (*text != '$') {
            html_sink_put_bytes(out, text, 1);
            ++text;
            continue;
        }
        ++text;
        char name[EGI_NAME_MAX + 1];
        size_t n = 0;
        while (n < EGI_NAME_MAX && is_name_char(text[n], names)) {
            name[n] = text[n];
            ++n;
        }
        name[n] = '\0';
        text += n;
        if (strcmp(name, "loginBtn") == 0) {
            put_login_button(out, env);
        } else {
            html_sink_put_bytes(out, "$", 1);
            html_sink_put(out, name);
        }
    }
}
