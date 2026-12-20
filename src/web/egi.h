/* SPDX-License-Identifier: GPL-3.0-or-later */
/* EGI template engine of the web server: `$name` substitution in page text.
 * It serves the page bodies and the left menu, with the single variable "loginBtn".
 *
 * Unknown names are copied back as `$name`, so the engine is the identity
 * on every text that does not name a known variable. */
#ifndef RRC_NET_EGI_H
#define RRC_NET_EGI_H

#include <stdbool.h>

#include "web/html_sink.h"

enum {
    EGI_NAME_MAX = 16     /* longer names are cut here; the rest of the word is plain text */
};

enum egi_names {
    EGI_NAMES_LOWER,      /* a-z 0-9: page bodies. "$loginBtn" is not a name there ("login" is) */
    EGI_NAMES_MIXED       /* a-z A-Z 0-9: the left menu */
};

struct egi_env {
    /* True when the unit has a web account with user and password set: the login button exists. */
    bool login_available;
};

/* Appends `text` with its variables expanded. Overflow of the sink is sticky (html_sink). */
void egi_expand(struct html_sink *out, const char *text, enum egi_names names, const struct egi_env *env);

#endif
