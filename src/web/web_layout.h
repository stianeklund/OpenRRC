/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Which web page and section show each setting. The web UI groups settings by purpose (Connection, Audio, Network, ...); the
 * "setup page" in the settings table (struct settings_field.page) is the v2.95 grouping that the console and help still use. */
#ifndef RRC_WEB_LAYOUT_H
#define RRC_WEB_LAYOUT_H

#include <stdbool.h>
#include <stddef.h>

#include "settings/settings.h"

enum web_page_id {
    WEB_PAGE_NETWORK = 0,
    WEB_PAGE_RADIO = 1,
    WEB_PAGE_SERIAL = 2,
    WEB_PAGE_AUDIO = 3,
    WEB_PAGE_DDNS = 4,
    WEB_PAGE_KEYER = 5,
    WEB_PAGE_IO = 6,
    WEB_PAGE_LOGINS = 7,
    WEB_PAGE_WIFI = 8,
    WEB_PAGE_COUNT = 9
};

/* A short text under a section (web_pages.c writes it; some apply to one role only). It replaces the old help frame. */
enum web_note {
    WEB_NOTE_NONE = 0,
    WEB_NOTE_PING,            /* ping watchdog startup delay */
    WEB_NOTE_BAUD,            /* typical radio baud rates, folded */
    WEB_NOTE_DDNS_SERVICE,    /* what the check interval and the server fields do */
    WEB_NOTE_DDNS_ACCOUNT,    /* plain HTTP, the DuckDNS login; the script of the provider list */
    WEB_NOTE_OUTPUTS,         /* the ON/OFF buttons */
    WEB_NOTE_WIFI,            /* scan link, IP interface */
    WEB_NOTE_COUNT
};

struct web_section {
    uint8_t page;                  /* enum web_page_id */
    const char *title;
    bool ddns_servers;             /* also holds the OpenRRC DDNS server rows (radio unit) */
    bool fold;                     /* rarely used text fields: drawn closed (<details>) while all of them are empty */
    uint8_t note;                  /* enum web_note */
    const enum settings_id *ids;
    size_t count;
};

/* Heading of a page. */
const char *web_layout_page_title(unsigned page);

/* Sections in display order; the sections of one page are contiguous and keep their order. */
size_t web_layout_section_count(void);
const struct web_section *web_layout_section(size_t index);

#endif
