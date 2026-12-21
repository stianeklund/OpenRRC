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

struct web_section {
    uint8_t page;                  /* enum web_page_id */
    const char *title;
    bool ddns_servers;             /* also holds the OpenRRC DDNS server rows (radio unit) */
    const enum settings_id *ids;
    size_t count;
};

/* Heading of a page. */
const char *web_layout_page_title(unsigned page);

/* Sections in display order; the sections of one page are contiguous and keep their order. */
size_t web_layout_section_count(void);
const struct web_section *web_layout_section(size_t index);

#endif
