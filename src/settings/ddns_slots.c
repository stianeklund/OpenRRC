/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "settings/ddns_slots.h"

#include <string.h>

#include "settings/settings_table.h"
#include "util/crc.h"

/* The five texts of a slot, 32 characters + NUL each, follow the 2-byte check interval in the order of the settings image. */
enum {
    TEXT_SIZE = 33,
    SLOT_SERVER = 2,
    SLOT_CHECK = SLOT_SERVER + TEXT_SIZE,
    SLOT_HOST = SLOT_CHECK + TEXT_SIZE,
    SLOT_USER = SLOT_HOST + TEXT_SIZE,
    SLOT_PASSWORD = SLOT_USER + TEXT_SIZE,
    SLOT_PROVIDER = SLOT_PASSWORD + TEXT_SIZE
};
_Static_assert((int)settings_off_ddns_server == (int)SETTING_OFFSET_CHECK_INTERVAL + SLOT_SERVER &&
                   (int)settings_off_ddns_check == (int)SETTING_OFFSET_CHECK_INTERVAL + SLOT_CHECK &&
                   (int)SETTING_OFFSET_HOST_NAME_OWN == (int)SETTING_OFFSET_CHECK_INTERVAL + SLOT_HOST &&
                   (int)SETTING_OFFSET_USERNAME == (int)SETTING_OFFSET_CHECK_INTERVAL + SLOT_USER &&
                   (int)SETTING_OFFSET_PASSWD == (int)SETTING_OFFSET_CHECK_INTERVAL + SLOT_PASSWORD &&
                   SLOT_PROVIDER + 1 == DDNS_SLOT_SIZE,
               "the DDNS fields are one block of the settings image");

static const uint8_t k_head[DDNS_SLOTS_HEADER] = {'O', 'D', 'N', 'S', DDNS_SLOTS_VERSION, DDNS_SLOTS_COUNT};
static const uint32_t k_copies[2] = {DDNS_SLOTS_FLASH_A, DDNS_SLOTS_FLASH_B};

static uint8_t *slot_at(struct ddns_slots *d, unsigned slot) { return &d->rec[DDNS_SLOTS_HEADER + slot * DDNS_SLOT_SIZE]; }

static void clear(struct ddns_slots *d)
{
    memset(d, 0, sizeof *d);
    memcpy(d->rec, k_head, sizeof k_head);
}

enum { BODY = DDNS_SLOTS_RECORD - 2 };

void ddns_slots_seal(uint8_t *rec)
{
    const uint16_t crc = crc16_xmodem(rec, BODY);

    rec[BODY] = (uint8_t)(crc & 0xffu);
    rec[BODY + 1] = (uint8_t)(crc >> 8);
}

bool ddns_slots_check(const uint8_t *rec, size_t len)
{
    return len == DDNS_SLOTS_RECORD && memcmp(rec, k_head, sizeof k_head) == 0 &&
           crc16_xmodem(rec, BODY) == (uint16_t)(rec[BODY] | (rec[BODY + 1] << 8));
}

bool ddns_slots_load(struct ddns_slots *d, const struct settings_flash_hal *flash)
{
    for (unsigned i = 0; i < 2; ++i) {
        if (!flash->read(flash->ctx, k_copies[i], d->rec, sizeof d->rec)) {
            clear(d);
            return false;
        }
        if (ddns_slots_check(d->rec, sizeof d->rec))
            return true;
    }
    clear(d);
    return true;
}

/* One copy at a time: a power loss leaves the other one whole. */
static bool store(struct ddns_slots *d, const struct settings_flash_hal *flash)
{
    bool ok = true;

    ddns_slots_seal(d->rec);
    if (flash->set_write_protect != NULL)
        flash->set_write_protect(flash->ctx, false);
    for (unsigned i = 0; ok && i < 2; ++i) {
        ok = flash->erase_sector(flash->ctx, k_copies[i]) && flash->program(flash->ctx, k_copies[i], d->rec, sizeof d->rec);
        /* read back: the user relies on this copy when the live account is replaced */
        for (unsigned at = 0; ok && at < sizeof d->rec; at += 64) {
            uint8_t back[64];
            const size_t n = sizeof d->rec - at < sizeof back ? sizeof d->rec - at : sizeof back;
            ok = flash->read(flash->ctx, k_copies[i] + at, back, n) && memcmp(back, &d->rec[at], n) == 0;
        }
    }
    if (flash->set_write_protect != NULL)
        flash->set_write_protect(flash->ctx, true);
    return ok;
}

/* The live account as a slot. Bytes after the end of a text are zeroed, so that equal accounts are equal bytes. */
static void take_live(uint8_t slot[DDNS_SLOT_SIZE], const struct settings *live)
{
    memcpy(slot, &live->raw[SETTING_OFFSET_CHECK_INTERVAL], SLOT_PROVIDER);
    slot[SLOT_PROVIDER] = live->raw[SETTING_OFFSET_HOST_SELECT];
    for (unsigned at = SLOT_SERVER; at < SLOT_PROVIDER; at += TEXT_SIZE) {
        unsigned n = 0;
        while (n < TEXT_SIZE - 1 && slot[at + n] != 0)
            ++n;
        memset(&slot[at + n], 0, TEXT_SIZE - n);
    }
}

const char *ddns_slots_host(const struct ddns_slots *d, unsigned slot)
{
    return slot < DDNS_SLOTS_COUNT ? (const char *)&d->rec[DDNS_SLOTS_HEADER + slot * DDNS_SLOT_SIZE + SLOT_HOST] : "";
}

int ddns_slots_current(const struct ddns_slots *d, const struct settings *live)
{
    uint8_t now[DDNS_SLOT_SIZE];

    take_live(now, live);
    for (unsigned i = 0; i < DDNS_SLOTS_COUNT; ++i)
        if (ddns_slots_host(d, i)[0] != '\0' && memcmp(&d->rec[DDNS_SLOTS_HEADER + i * DDNS_SLOT_SIZE], now, sizeof now) == 0)
            return (int)i;
    return -1;
}

/* The slot for this account: the one with the same host name and update server, else a free one, else -1. */
static int slot_for(struct ddns_slots *d, const uint8_t now[DDNS_SLOT_SIZE])
{
    int free_slot = -1;

    for (unsigned i = DDNS_SLOTS_COUNT; i-- > 0;) {
        const uint8_t *s = slot_at(d, i);
        if (s[SLOT_HOST] == 0)
            free_slot = (int)i;
        else if (memcmp(&s[SLOT_HOST], &now[SLOT_HOST], TEXT_SIZE) == 0 && memcmp(&s[SLOT_SERVER], &now[SLOT_SERVER], TEXT_SIZE) == 0)
            return (int)i;
    }
    return free_slot;
}

static enum ddns_slots_status keep_in(struct ddns_slots *d, const struct settings_flash_hal *flash,
                                      const uint8_t now[DDNS_SLOT_SIZE], int slot)
{
    if (slot < 0)
        return DDNS_SLOTS_FULL;
    if (memcmp(slot_at(d, (unsigned)slot), now, DDNS_SLOT_SIZE) == 0)
        return DDNS_SLOTS_OK;   /* no sector erase for a copy that is there */
    memcpy(slot_at(d, (unsigned)slot), now, DDNS_SLOT_SIZE);
    return store(d, flash) ? DDNS_SLOTS_OK : DDNS_SLOTS_FLASH_ERROR;
}

enum ddns_slots_status ddns_slots_keep(const struct settings_flash_hal *flash, const struct settings *live)
{
    struct ddns_slots d;
    uint8_t now[DDNS_SLOT_SIZE];

    take_live(now, live);
    if (now[SLOT_HOST] == 0)
        return DDNS_SLOTS_NO_HOST;
    if (!ddns_slots_load(&d, flash))
        return DDNS_SLOTS_FLASH_ERROR;
    return keep_in(&d, flash, now, slot_for(&d, now));
}

enum ddns_slots_status ddns_slots_use(const struct settings_flash_hal *flash, struct settings *live, unsigned slot)
{
    struct ddns_slots d;
    uint8_t now[DDNS_SLOT_SIZE];

    if (!ddns_slots_load(&d, flash))
        return DDNS_SLOTS_FLASH_ERROR;
    if (ddns_slots_host(&d, slot)[0] == '\0')
        return DDNS_SLOTS_BAD_SLOT;
    take_live(now, live);
    const int own = slot_for(&d, now);
    if (now[SLOT_HOST] != 0 && own != (int)slot) {
        const enum ddns_slots_status st = keep_in(&d, flash, now, own);
        if (st != DDNS_SLOTS_OK)
            return st;
    }
    const uint8_t *s = slot_at(&d, slot);
    memcpy(&live->raw[SETTING_OFFSET_CHECK_INTERVAL], s, SLOT_PROVIDER);
    live->raw[SETTING_OFFSET_HOST_SELECT] = s[SLOT_PROVIDER];
    return DDNS_SLOTS_OK;
}

/* No servers, host name or account, provider Custom. */
static void empty_live(struct settings *live)
{
    memset(&live->raw[SETTING_OFFSET_CHECK_INTERVAL + SLOT_SERVER], 0, SLOT_PROVIDER - SLOT_SERVER);
    live->raw[SETTING_OFFSET_HOST_SELECT] = 1;
}

enum ddns_slots_status ddns_slots_add(const struct settings_flash_hal *flash, struct settings *live)
{
    struct ddns_slots d;
    uint8_t now[DDNS_SLOT_SIZE];

    take_live(now, live);
    if (now[SLOT_HOST] != 0) {
        if (!ddns_slots_load(&d, flash))
            return DDNS_SLOTS_FLASH_ERROR;
        const int own = slot_for(&d, now);
        unsigned left = 0;
        for (unsigned i = 0; i < DDNS_SLOTS_COUNT; ++i)
            left += (int)i != own && ddns_slots_host(&d, i)[0] == '\0';
        const enum ddns_slots_status st = left == 0 ? DDNS_SLOTS_FULL : keep_in(&d, flash, now, own);
        if (st != DDNS_SLOTS_OK)
            return st;
    }
    empty_live(live);
    return DDNS_SLOTS_OK;
}

enum ddns_slots_status ddns_slots_remove(const struct settings_flash_hal *flash, struct settings *live)
{
    struct ddns_slots d;
    uint8_t now[DDNS_SLOT_SIZE];

    if (!ddns_slots_load(&d, flash))
        return DDNS_SLOTS_FLASH_ERROR;
    take_live(now, live);
    const int own = slot_for(&d, now);
    if (own >= 0 && ddns_slots_host(&d, (unsigned)own)[0] != '\0') {
        memset(slot_at(&d, (unsigned)own), 0, DDNS_SLOT_SIZE);
        if (!store(&d, flash))
            return DDNS_SLOTS_FLASH_ERROR;
    }
    empty_live(live);
    return DDNS_SLOTS_OK;
}

bool ddns_slots_restore(const struct settings_flash_hal *flash, const uint8_t *rec)
{
    struct ddns_slots d;

    memcpy(d.rec, rec, sizeof d.rec);
    /* the file comes from outside: every text ends inside its field */
    for (unsigned i = 0; i < DDNS_SLOTS_COUNT; ++i)
        for (unsigned at = SLOT_SERVER; at < SLOT_PROVIDER; at += TEXT_SIZE)
            slot_at(&d, i)[at + TEXT_SIZE - 1] = 0;
    return store(&d, flash);
}

bool ddns_slots_erase(const struct settings_flash_hal *flash)
{
    bool ok = true;

    if (flash->set_write_protect != NULL)
        flash->set_write_protect(flash->ctx, false);
    for (unsigned i = 0; i < 2; ++i) {
        uint8_t first = 0;
        if (!flash->read(flash->ctx, k_copies[i], &first, 1) || first != 0xff)
            ok = flash->erase_sector(flash->ctx, k_copies[i]) && ok;
    }
    if (flash->set_write_protect != NULL)
        flash->set_write_protect(flash->ctx, true);
    return ok;
}
