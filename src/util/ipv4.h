/* SPDX-License-Identifier: GPL-3.0-or-later */
/* IPv4 address text to bytes. */
#ifndef RRC_UTIL_IPV4_H
#define RRC_UTIL_IPV4_H

#include <stdbool.h>
#include <stdint.h>

/* Strict dotted decimal "a.b.c.d": four groups of 1 to 3 digits, each 0..255, separated by single dots, nothing before
 * or after. Writes `ip` only on success; on failure it is untouched. */
bool ipv4_parse(const char *text, uint8_t ip[4]);

/* Loose dotted address, as the settings and the DynDNS reply parser read it: four numbers, each starting with a digit,
 * with any run of non-digits between them (dots, spaces, commas, ...). Whatever follows the fourth number is not looked
 * at. A number is accepted only when its value is 0..255; a longer digit string saturates and is refused, it never wraps
 * around to a small value.
 * Each number is stored in `out[i]` as soon as it is read, so after a failure the groups before the bad one are already
 * written and the rest is untouched (settings_parse relies on this and keeps the partly read address). A caller that
 * wants all or nothing parses into a scratch array and copies it on success. */
bool ipv4_parse_loose(const char *text, uint8_t out[4]);

#endif
