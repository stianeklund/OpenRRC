/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <string.h>

#include "settings/ddns_slots.h"
#include "settings/settings_table.h"
#include "test.h"

/* NOR flash from sector DDNS_SLOTS_FLASH_A on: erase sets 0xff, program clears bits. `fail_after` counts erases and programs down;
 * at 0 the flash stops taking changes, as at a power loss. */
enum { SECTORS = 3 };
static uint8_t mem[SECTORS * 0x1000];
static int fail_after, writes;
static bool read_fails;

static uint8_t *at(uint32_t addr) { return &mem[addr - DDNS_SLOTS_FLASH_A]; }
static bool alive(void)
{
    ++writes;
    return fail_after < 0 || fail_after-- > 0;
}
static bool f_read(void *c, uint32_t a, uint8_t *b, size_t n) { (void)c; memcpy(b, at(a), n); return !read_fails; }
static bool f_erase(void *c, uint32_t a) { (void)c; if (!alive()) return true; memset(at(a & ~0xfffu), 0xff, 0x1000); return true; }
static bool f_program(void *c, uint32_t a, const uint8_t *d, size_t n)
{
    (void)c;
    if (!alive()) return true;   /* only the read-back can tell */
    for (size_t i = 0; i < n; ++i) at(a)[i] &= d[i];
    return true;
}
static const struct settings_flash_hal hal = {NULL, f_read, f_erase, f_program, NULL};

static void blank(void)
{
    memset(mem, 0xff, sizeof mem);
    fail_after = -1;
    writes = 0;
    read_fails = false;
}

static void account(struct settings *s, const char *server, const char *host, const char *password)
{
    CHECK_EQ_INT(SETTINGS_OK, settings_set_ddns_name(s, SETTINGS_DDNS_SERVER, server));
    CHECK_EQ_INT(SETTINGS_OK, settings_set_ddns_name(s, SETTINGS_DDNS_CHECK, "checkip.example.com"));
    CHECK_EQ_INT(SETTINGS_OK, settings_set_checked(s, SETTING_HOST_NAME_OWN, host));
    CHECK_EQ_INT(SETTINGS_OK, settings_set_checked(s, SETTING_USERNAME, "user"));
    CHECK_EQ_INT(SETTINGS_OK, settings_set_checked(s, SETTING_PASSWD, password));
    settings_set_number(s, SETTING_CHECK_INTERVAL, 30);
    settings_set_number(s, SETTING_HOST_SELECT, 1);
}

/* The user's story: keep the working account, enter another one, go back, and get every byte of the settings back. */
static void test_try_another_provider_and_go_back(void)
{
    struct settings live, original;
    struct ddns_slots d;

    blank();
    memset(&live, 0x33, sizeof live);
    account(&live, "members.example.com", "old.example.com", "secret");
    original = live;
    CHECK_EQ_INT(DDNS_SLOTS_OK, ddns_slots_add(&hal, &live));
    CHECK_EQ_STR("", settings_get_string(&live, SETTING_HOST_NAME_OWN));
    CHECK_EQ_STR("", settings_get_string(&live, SETTING_PASSWD));
    CHECK_EQ_INT(30, (int)settings_get_number(&live, SETTING_CHECK_INTERVAL));

    account(&live, "www.duckdns.org", "new.duckdns.org", "01234567-89ab-cdef-0123-456789abcdef");
    CHECK_EQ_STR("0123456789abcdef0123456789abcdef", settings_get_string(&live, SETTING_PASSWD));
    const struct settings duck = live;
    CHECK(ddns_slots_load(&d, &hal));
    CHECK_EQ_INT(-1, ddns_slots_current(&d, &live));

    CHECK_EQ_INT(DDNS_SLOTS_OK, ddns_slots_use(&hal, &live, 0));    /* keeps the DuckDNS account by itself */
    CHECK_EQ_INT(0, memcmp(&live, &original, sizeof live));
    CHECK(ddns_slots_load(&d, &hal));
    CHECK_EQ_STR("old.example.com", ddns_slots_host(&d, 0));
    CHECK_EQ_STR("new.duckdns.org", ddns_slots_host(&d, 1));
    CHECK_EQ_STR("", ddns_slots_host(&d, 2));
    CHECK_EQ_STR("", ddns_slots_host(&d, 3));
    CHECK_EQ_INT(0, ddns_slots_current(&d, &live));

    writes = 0;
    CHECK_EQ_INT(DDNS_SLOTS_OK, ddns_slots_use(&hal, &live, 1));
    CHECK_EQ_INT(0, memcmp(&live, &duck, sizeof live));
    CHECK_EQ_INT(0, writes);                                        /* both accounts were stored already */
}

static void test_changed_account_updates_or_restores_its_slot(void)
{
    struct settings live;

    blank();
    memset(&live, 0, sizeof live);
    account(&live, "a.example.com", "one.example.com", "right");
    CHECK_EQ_INT(DDNS_SLOTS_OK, ddns_slots_keep(&hal, &live));
    account(&live, "a.example.com", "one.example.com", "wrong");
    CHECK_EQ_INT(DDNS_SLOTS_OK, ddns_slots_use(&hal, &live, 0));    /* its own older copy: go back to it */
    CHECK_EQ_STR("right", settings_get_string(&live, SETTING_PASSWD));
    account(&live, "a.example.com", "one.example.com", "newer");
    CHECK_EQ_INT(DDNS_SLOTS_OK, ddns_slots_keep(&hal, &live));      /* same account: no second slot */
    struct ddns_slots d;
    CHECK(ddns_slots_load(&d, &hal));
    CHECK_EQ_STR("", ddns_slots_host(&d, 1));
    CHECK_EQ_INT(0, ddns_slots_current(&d, &live));
}

static void test_refusals_change_nothing(void)
{
    struct settings live, before;

    blank();
    memset(&live, 0, sizeof live);
    CHECK_EQ_INT(DDNS_SLOTS_NO_HOST, ddns_slots_keep(&hal, &live));
    CHECK_EQ_INT(DDNS_SLOTS_BAD_SLOT, ddns_slots_use(&hal, &live, 0));
    CHECK_EQ_INT(DDNS_SLOTS_BAD_SLOT, ddns_slots_use(&hal, &live, DDNS_SLOTS_COUNT));
    static const char *const HOST[] = {"one.example.com", "two.example.com", "three.example.com", "four.example.com"};
    for (int i = 0; i < 3; ++i) {
        account(&live, "a.example.com", HOST[i], "pw");
        CHECK_EQ_INT(DDNS_SLOTS_OK, ddns_slots_keep(&hal, &live));
    }
    account(&live, "a.example.com", HOST[3], "pw");
    before = live;
    writes = 0;
    CHECK_EQ_INT(DDNS_SLOTS_FULL, ddns_slots_keep(&hal, &live));
    CHECK_EQ_INT(DDNS_SLOTS_FULL, ddns_slots_add(&hal, &live));
    CHECK_EQ_INT(DDNS_SLOTS_FULL, ddns_slots_use(&hal, &live, 0));  /* the live account would be lost */
    read_fails = true;
    CHECK_EQ_INT(DDNS_SLOTS_FLASH_ERROR, ddns_slots_use(&hal, &live, 0));
    CHECK_EQ_INT(DDNS_SLOTS_FLASH_ERROR, ddns_slots_remove(&hal, &live));
    CHECK_EQ_INT(DDNS_SLOTS_FLASH_ERROR, ddns_slots_add(&hal, &live));
    read_fails = false;
    CHECK_EQ_INT(0, writes);
    CHECK_EQ_INT(0, memcmp(&live, &before, sizeof live));
    CHECK_EQ_INT(DDNS_SLOTS_OK, ddns_slots_remove(&hal, &live));    /* never stored: only the live account goes */
    CHECK_EQ_INT(0, writes);
    CHECK_EQ_STR("", settings_get_string(&live, SETTING_HOST_NAME_OWN));
    CHECK_EQ_INT(DDNS_SLOTS_OK, ddns_slots_use(&hal, &live, 1));
    CHECK_EQ_INT(DDNS_SLOTS_FULL, ddns_slots_add(&hal, &live));     /* stored, but no slot left for another one */
    CHECK_EQ_INT(DDNS_SLOTS_OK, ddns_slots_remove(&hal, &live));    /* frees its slot */
    struct ddns_slots d;
    CHECK(ddns_slots_load(&d, &hal));
    CHECK_EQ_STR("one.example.com", ddns_slots_host(&d, 0));
    CHECK_EQ_STR("", ddns_slots_host(&d, 1));
    CHECK_EQ_STR("three.example.com", ddns_slots_host(&d, 2));
}

/* The flash stops at every step of a write: the stored account survives, and a failed switch leaves the live settings alone. */
static void test_a_lost_write_keeps_the_stored_accounts(void)
{
    for (int step = 0; step < 4; ++step) {
        struct settings live;
        struct ddns_slots d;

        blank();
        memset(&live, 0, sizeof live);
        account(&live, "a.example.com", "one.example.com", "pw");
        CHECK_EQ_INT(DDNS_SLOTS_OK, ddns_slots_keep(&hal, &live));
        account(&live, "b.example.com", "two.example.com", "pw");
        const struct settings before = live;
        fail_after = step;
        CHECK_EQ_INT(DDNS_SLOTS_FLASH_ERROR, ddns_slots_use(&hal, &live, 0));
        CHECK_EQ_INT(0, memcmp(&live, &before, sizeof live));
        CHECK(ddns_slots_load(&d, &hal));
        CHECK_EQ_STR("one.example.com", ddns_slots_host(&d, 0));
    }
}

static void test_erase(void)
{
    struct settings live;

    blank();
    CHECK(ddns_slots_erase(&hal));
    CHECK_EQ_INT(0, writes);                                        /* blank sectors stay alone */
    memset(&live, 0, sizeof live);
    account(&live, "a.example.com", "one.example.com", "pw");
    CHECK_EQ_INT(DDNS_SLOTS_OK, ddns_slots_keep(&hal, &live));
    CHECK(ddns_slots_erase(&hal));
    for (size_t i = 0; i < sizeof mem; ++i)
        if (mem[i] != 0xff) {
            CHECK(false);
            break;
        }
}

int main(void)
{
    RUN(test_try_another_provider_and_go_back);
    RUN(test_changed_account_updates_or_restores_its_slot);
    RUN(test_refusals_change_nothing);
    RUN(test_a_lost_write_keeps_the_stored_accounts);
    RUN(test_erase);
    return test_report("ddns_slots");
}
