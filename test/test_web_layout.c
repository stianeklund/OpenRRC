/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The web UI's section table: every setting is on exactly one page, in one section. */
#include "web/web_layout.h"

#include <stdio.h>
#include <string.h>

#include "test.h"

static void test_every_setting_is_in_exactly_one_section(void)
{
    unsigned seen[SETTING_COUNT];
    memset(seen, 0, sizeof seen);
    for (size_t i = 0; i < web_layout_section_count(); ++i) {
        const struct web_section *sec = web_layout_section(i);
        CHECK(sec->page < WEB_PAGE_COUNT);
        CHECK(sec->count > 0u);
        for (size_t k = 0; k < sec->count; ++k) {
            CHECK((unsigned)sec->ids[k] < SETTING_COUNT);
            ++seen[sec->ids[k]];
        }
    }
    for (unsigned id = 0; id < SETTING_COUNT; ++id) {
        if (seen[id] != 1u) {
            fprintf(stderr, "setting %u (%s) is in %u sections\n", id, settings_field((enum settings_id)id)->key, seen[id]);
            ++test_failures;
        }
    }
}

/* The sections of a page are contiguous, and every page has a heading and at least one section. */
static void test_pages_are_contiguous_and_titled(void)
{
    unsigned last = 0;
    bool used[WEB_PAGE_COUNT] = {false};
    for (size_t i = 0; i < web_layout_section_count(); ++i) {
        const struct web_section *sec = web_layout_section(i);
        if (i > 0 && sec->page != last) {
            CHECK(!used[sec->page]);
        }
        used[sec->page] = true;
        last = sec->page;
    }
    for (unsigned p = 0; p < WEB_PAGE_COUNT; ++p) {
        CHECK(used[p]);
        CHECK(web_layout_page_title(p)[0] != '\0');
    }
    CHECK_EQ_STR("Settings", web_layout_page_title(WEB_PAGE_COUNT));
    CHECK(web_layout_section(web_layout_section_count()) == NULL);
}

/* Port numbers are network settings: the UDP antenna-switch port is on the Network page, next to the other ports. */
static void test_antenna_switch_port_is_on_the_network_page(void)
{
    for (size_t i = 0; i < web_layout_section_count(); ++i) {
        const struct web_section *sec = web_layout_section(i);
        for (size_t k = 0; k < sec->count; ++k) {
            if (sec->ids[k] == SETTING_ANTENNA_SWITCH_PORT) {
                CHECK_EQ_INT(WEB_PAGE_NETWORK, sec->page);
                return;
            }
        }
    }
    CHECK(false);
}

int main(void)
{
    RUN(test_every_setting_is_in_exactly_one_section);
    RUN(test_pages_are_contiguous_and_titled);
    RUN(test_antenna_switch_port_is_on_the_network_page);
    return test_report("web_layout");
}
