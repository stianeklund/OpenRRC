/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <string.h>

#include "settings/openrrc_backup.h"
#include "test.h"

static uint8_t file[SETTINGS_FILE_SIZE + OPENRRC_BACKUP_MAX + 64];
static struct settings plain;

static struct openrrc_options some_options(void)
{
    struct openrrc_options o;
    openrrc_options_defaults(&o);
    o.ts590_pass = 5;
    o.audio_off = true;
    o.smooth_playout = false;
    o.adaptive_delay = true;
    o.sidetone_sources = OPENRRC_SIDETONE_PADDLE;
    o.leave_radio_on = true;
    return o;
}

static size_t full_file(const struct ddns_slots *slots)
{
    const struct openrrc_options o = some_options();
    memset(&plain, 0x5a, sizeof plain);
    CHECK_EQ_INT(SETTINGS_FILE_SIZE, settings_file_build(file, sizeof file, &plain));
    const size_t n = openrrc_backup_build(&file[SETTINGS_FILE_SIZE], OPENRRC_BACKUP_MAX, &o, slots);
    CHECK(n > 0);
    return SETTINGS_FILE_SIZE + n;
}

static enum openrrc_backup_status split(size_t len, struct settings_file_input *in, struct openrrc_backup *b)
{
    *in = (struct settings_file_input){.data = file, .stored = len, .received = (uint32_t)len};
    return openrrc_backup_split(in, b);
}

static struct ddns_slots some_slots(void)
{
    struct ddns_slots d = {{'O', 'D', 'N', 'S', DDNS_SLOTS_VERSION, DDNS_SLOTS_COUNT}};
    memcpy(&d.rec[DDNS_SLOTS_HEADER + 68], "a.duckdns.org", 13);   /* host name of slot 0 */
    return d;
}

static void test_round_trip(void)
{
    const struct ddns_slots d = some_slots();
    const struct openrrc_options want = some_options();
    struct settings_file_input in;
    struct openrrc_backup b;

    CHECK_EQ_STR("a.duckdns.org", ddns_slots_host(&d, 0));
    const size_t n = full_file(&d);
    CHECK_EQ_INT(OPENRRC_BACKUP_OK, split(n, &in, &b));
    CHECK_EQ_INT(SETTINGS_FILE_SIZE, in.stored);
    CHECK_EQ_INT(SETTINGS_FILE_SIZE, in.received);
    CHECK(b.has_options && b.slots != NULL);
    CHECK_EQ_INT(0, memcmp(b.slots, d.rec, DDNS_SLOTS_RECORD - 2));
    CHECK_EQ_INT(want.ts590_pass, b.options.ts590_pass);
    CHECK(b.options.audio_off && !b.options.smooth_playout && !b.options.concealment && b.options.adaptive_delay);
    CHECK_EQ_INT(OPENRRC_SIDETONE_PADDLE, b.options.sidetone_sources);
    CHECK(b.options.leave_radio_on);

    CHECK_EQ_INT(OPENRRC_BACKUP_OK, split(full_file(NULL), &in, &b));   /* control unit */
    CHECK(b.has_options && b.slots == NULL);
}

static void test_plain_file_has_no_part(void)
{
    struct settings_file_input in;
    struct openrrc_backup b;
    (void)full_file(NULL);
    CHECK_EQ_INT(OPENRRC_BACKUP_NONE, split(SETTINGS_FILE_SIZE, &in, &b));
    CHECK_EQ_INT(SETTINGS_FILE_SIZE, in.stored);
    CHECK_EQ_INT(OPENRRC_BACKUP_NONE, split(5, &in, &b));
    CHECK_EQ_INT(OPENRRC_BACKUP_NONE, split(0, &in, &b));
    memset(&file[8], 0xff, 4);                                          /* absurd image length */
    CHECK_EQ_INT(OPENRRC_BACKUP_NONE, split(sizeof file, &in, &b));
}

/* Every cut and every changed byte of the part is noticed; none is taken as a whole backup. */
static void test_damage_is_found(void)
{
    const struct ddns_slots d = some_slots();
    struct settings_file_input in;
    struct openrrc_backup b;
    const size_t n = full_file(&d);

    for (size_t cut = SETTINGS_FILE_SIZE + 4; cut < n; ++cut)
        CHECK_EQ_INT(OPENRRC_BACKUP_DAMAGED, split(cut, &in, &b));
    CHECK_EQ_INT(OPENRRC_BACKUP_DAMAGED, split(n + 1, &in, &b));
    for (size_t i = SETTINGS_FILE_SIZE; i < n; ++i) {
        file[i] ^= 0x40;
        CHECK(split(n, &in, &b) != OPENRRC_BACKUP_OK);
        CHECK(!b.has_options && b.slots == NULL);
        file[i] ^= 0x40;
    }
    in = (struct settings_file_input){.data = file, .stored = n, .received = (uint32_t)n + 5000};   /* more came than was kept */
    CHECK_EQ_INT(OPENRRC_BACKUP_DAMAGED, openrrc_backup_split(&in, &b));
    CHECK_EQ_INT(OPENRRC_BACKUP_OK, split(n, &in, &b));
}

static void reseal(size_t n)
{
    const uint32_t crc = settings_crc32(&file[SETTINGS_FILE_SIZE], n - SETTINGS_FILE_SIZE - 4);
    for (unsigned i = 0; i < 4; ++i)
        file[n - 4 + i] = (uint8_t)(crc >> (8 * i));
}

static void test_other_versions(void)
{
    struct settings_file_input in;
    struct openrrc_backup b;
    size_t n = full_file(NULL);

    file[SETTINGS_FILE_SIZE + 8] = 77;                                  /* an unknown record is skipped */
    reseal(n);
    CHECK_EQ_INT(OPENRRC_BACKUP_OK, split(n, &in, &b));
    CHECK(!b.has_options && b.slots == NULL);
    file[SETTINGS_FILE_SIZE + 9] = 0xff;                                /* a record longer than the part */
    reseal(n);
    CHECK_EQ_INT(OPENRRC_BACKUP_DAMAGED, split(n, &in, &b));
    n = full_file(NULL);
    file[SETTINGS_FILE_SIZE + 4] = 2;
    CHECK_EQ_INT(OPENRRC_BACKUP_TOO_NEW, split(n, &in, &b));
}

static void test_small_buffer(void)
{
    const struct openrrc_options o = some_options();
    CHECK_EQ_INT(0, openrrc_backup_build(file, 20, &o, NULL));
}

int main(void)
{
    RUN(test_round_trip);
    RUN(test_plain_file_has_no_part);
    RUN(test_damage_is_found);
    RUN(test_other_versions);
    RUN(test_small_buffer);
    return test_report("openrrc_backup");
}
