/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for hid_cmd.c with a fake HAL. Report bytes follow v2.95 (header
 * 55 aa op ~op, reply type 06/0f, bulk header "06 len16 00 00 02 5f").
 * One test drives the real firmware_image validator over the fake staging flash. */
#include <stdio.h>
#include <string.h>

#include "settings/settings.h"
#include "system/firmware_image.h"
#include "test.h"
#include "usb/hid_cmd.h"
#include "util/crc.h"

#define MAX_SENT 64
#define FLASH_SIZE HID_CMD_MAX_UPLOAD

struct rig {
    struct hid_cmd hid;
    uint8_t sent[MAX_SENT][64];
    int sent_count;
    uint8_t *flash;
    int begin_calls, end_calls, discard_calls, kicks;
    uint32_t last_write_end;
    bool validate_boot_result, validate_app_result;
    int validate_calls;
    bool validate_boot_arg[4];
    uint32_t validate_len[4];
    bool use_real_validator;
    uint8_t image[SETTINGS_IMAGE_SIZE];
    int identity_marks, saves;
    int selected_profile, select_calls;
    int defaults_calls;
    uint8_t defaults_type, defaults_mode;
    int resets;
    unsigned reset_delay, reset_reason;
    struct hid_cmd_version_info version;
    char netinfo[300];
    int scan_start_result;
    int scan_calls;
    struct wifi_scan_entry scan_entries[3];
    int scan_entry_count;
    int terminal_attached, terminal_detached;
    uint8_t profile_table[HID_CMD_PROFILE_TABLE_LEN];
};

static bool h_send(void *c, const uint8_t rep[64])
{
    struct rig *r = c;
    CHECK(r->sent_count < MAX_SENT);
    if (r->sent_count < MAX_SENT) {
        memcpy(r->sent[r->sent_count++], rep, 64);
    }
    return true;
}
static void h_begin(void *c)
{
    struct rig *r = c;
    ++r->begin_calls;
    memset(r->flash, 0xff, FLASH_SIZE);
}
static void h_write(void *c, uint32_t off, const uint8_t *d, size_t n)
{
    struct rig *r = c;
    CHECK(off + n <= FLASH_SIZE);
    memcpy(r->flash + off, d, n);
    r->last_write_end = off + (uint32_t)n;
}
static void h_end(void *c) { ++((struct rig *)c)->end_calls; }
static void h_read(void *c, uint32_t off, uint8_t *dst, size_t n)
{
    struct rig *r = c;
    CHECK(off + n <= FLASH_SIZE);
    memcpy(dst, r->flash + off, n);
}
static void h_discard(void *c) { ++((struct rig *)c)->discard_calls; }
static void h_profiles(void *c, uint8_t *dst, size_t n)
{
    struct rig *r = c;
    CHECK(n == sizeof r->profile_table);
    memcpy(dst, r->profile_table, n);
}
static void h_kick(void *c) { ++((struct rig *)c)->kicks; }

static void real_read(void *c, uint32_t off, uint8_t *dst, size_t n) { h_read(c, off, dst, n); }

static bool h_validate(void *c, uint32_t len, bool boot)
{
    struct rig *r = c;
    if (r->validate_calls < 4) {
        r->validate_boot_arg[r->validate_calls] = boot;
        r->validate_len[r->validate_calls] = len;
    }
    ++r->validate_calls;
    if (r->use_real_validator) {
        struct fw_image_env env = {r, real_read, NULL, 1, 0, 0};
        return fw_image_validate(&env, len, boot).verdict == FW_IMAGE_OK;
    }
    return boot ? r->validate_boot_result : r->validate_app_result;
}
static uint8_t *h_image(void *c) { return ((struct rig *)c)->image; }
static void h_mark(void *c) { ++((struct rig *)c)->identity_marks; }
static void h_save(void *c) { ++((struct rig *)c)->saves; }
static void h_select(void *c, uint8_t p)
{
    struct rig *r = c;
    ++r->select_calls;
    r->selected_profile = p;
}
static void h_defaults(void *c, uint8_t type, uint8_t mode)
{
    struct rig *r = c;
    ++r->defaults_calls;
    r->defaults_type = type;
    r->defaults_mode = mode;
}
static void h_reset(void *c, unsigned delay, unsigned reason)
{
    struct rig *r = c;
    ++r->resets;
    r->reset_delay = delay;
    r->reset_reason = reason;
}
static void h_version(void *c, struct hid_cmd_version_info *out) { *out = ((struct rig *)c)->version; }
static size_t h_netinfo(void *c, char *buf, size_t cap)
{
    struct rig *r = c;
    size_t n = strlen(r->netinfo);
    CHECK(n < cap);
    memcpy(buf, r->netinfo, n + 1);
    return n;
}
static int h_scan_start(void *c)
{
    struct rig *r = c;
    ++r->scan_calls;
    return r->scan_start_result;
}
static bool h_scan_entry(void *c, unsigned idx, struct wifi_scan_entry *out)
{
    struct rig *r = c;
    if ((int)idx >= r->scan_entry_count) {
        return false;
    }
    *out = r->scan_entries[idx];
    return true;
}
static void h_terminal(void *c, bool on)
{
    struct rig *r = c;
    if (on) {
        ++r->terminal_attached;
    } else {
        ++r->terminal_detached;
    }
}

static uint8_t flash_storage[FLASH_SIZE];

static void rig_init(struct rig *r)
{
    struct hid_cmd_hal hal = {r, h_send, h_begin, h_write, h_end, h_read, h_discard, h_profiles, h_kick,
                              h_validate, h_image, h_mark, h_save, h_select, h_defaults, h_reset,
                              h_version, h_netinfo, h_scan_start, h_scan_entry, h_terminal, NULL, NULL};
    memset(r, 0, sizeof *r);
    r->flash = flash_storage;
    memset(flash_storage, 0xff, sizeof flash_storage);
    hid_cmd_init(&r->hid, &hal);
}

static void feed(struct rig *r, const uint8_t rep[64])
{
    hid_cmd_on_out_report(&r->hid, rep);
    hid_cmd_poll(&r->hid);
}

/* Command report: 55 aa op ~op, u32 length, payload. */
static void command(struct rig *r, uint8_t op, uint32_t len, const uint8_t *payload, size_t plen)
{
    uint8_t rep[64] = {0x55, 0xaa, op, (uint8_t)~op, (uint8_t)len, (uint8_t)(len >> 8),
                       (uint8_t)(len >> 16), (uint8_t)(len >> 24)};
    if (payload != NULL) {
        memcpy(rep + 8, payload, plen < 56 ? plen : 56);
    }
    feed(r, rep);
}

static void simple(struct rig *r, uint8_t op) { command(r, op, 0, NULL, 0); }
static void with_byte(struct rig *r, uint8_t op, uint8_t b) { command(r, op, 0, &b, 1); }

static void expect_status(const struct rig *r, int idx, uint8_t type)
{
    static const uint8_t zero[63];
    CHECK(idx < r->sent_count);
    if (idx < r->sent_count) {
        CHECK_EQ_INT(type, r->sent[idx][0]);
        CHECK(memcmp(r->sent[idx] + 1, zero, 63) == 0);
    }
}

static void expect_text(const struct rig *r, int idx, uint8_t type, const char *text)
{
    uint8_t want[64] = {0};
    want[0] = type;
    memcpy(want + 1, text, strlen(text));
    CHECK(idx < r->sent_count);
    if (idx < r->sent_count) {
        CHECK(memcmp(r->sent[idx], want, 64) == 0);
    }
}

static void test_ignored_reports(void)
{
    struct rig r;
    uint8_t rep[64];
    rig_init(&r);

    memset(rep, 0xaa, sizeof rep);
    feed(&r, rep);                       /* no header, no command in progress */
    rep[0] = 0x55; rep[1] = 0xaa; rep[2] = 0x02; rep[3] = 0x02;   /* ~op mismatch */
    feed(&r, rep);
    rep[2] = 0x00; rep[3] = 0xff;        /* op 0 */
    feed(&r, rep);
    rep[2] = 0x55; rep[3] = 0xaa;        /* op 0x55: unknown */
    feed(&r, rep);
    rep[2] = 0x0e; rep[3] = 0xf1;        /* op 14 */
    feed(&r, rep);
    CHECK_EQ_INT(0, r.sent_count);
    CHECK_EQ_INT(0, r.hid.state);
    CHECK(!r.hid.pending);
}

static void test_pending_until_poll(void)
{
    struct rig r;
    uint8_t rep[64] = {0x55, 0xaa, 0x05, 0xfa};
    rig_init(&r);
    r.version.hardware_revision = 7;
    hid_cmd_on_out_report(&r.hid, rep);
    CHECK_EQ_INT(0, r.sent_count);
    hid_cmd_poll(&r.hid);
    CHECK_EQ_INT(1, r.sent_count);
    hid_cmd_poll(&r.hid);
    CHECK_EQ_INT(1, r.sent_count);
}

static void test_version_and_hardware(void)
{
    struct rig r;
    rig_init(&r);
    simple(&r, 2);
    expect_text(&r, 0, 6, "000.000.003.000|P=U");

    r.version.bootloader_marker = true;
    r.version.bootloader_word = 0x0107;
    r.version.eth_running = true;
    simple(&r, 2);
    expect_text(&r, 1, 6, "001.007.003.000|P=N");

    r.version.hardware_revision = 7;
    simple(&r, 5);
    expect_text(&r, 2, 6, "007\t\t006");
    r.version.hardware_revision = 0;
    simple(&r, 5);
    expect_text(&r, 3, 6, "000\t\t4294967295");
    CHECK_EQ_INT(0, r.hid.state);
}

static void test_settings_read(void)
{
    struct rig r;
    uint8_t got[1280];
    static const uint8_t header[7] = {0x06, 0xf1, 0x04, 0x00, 0x00, 0x02, 0x5f};

    rig_init(&r);
    for (size_t i = 0; i < sizeof r.image; ++i) {
        r.image[i] = (uint8_t)(i * 7 + 1);
    }
    simple(&r, 3);
    CHECK_EQ_INT(1, r.sent_count);
    CHECK(memcmp(r.sent[0], header, 7) == 0);
    for (int i = 7; i < 64; ++i) {
        CHECK_EQ_INT(0, r.sent[0][i]);
    }
    CHECK_EQ_INT(3, r.hid.state);
    CHECK_EQ_INT(10, r.hid.timeout);

    for (int i = 0; i < 20; ++i) {
        hid_cmd_on_in_complete(&r.hid);
        CHECK_EQ_INT(i + 2, r.sent_count);
        memcpy(got + i * 64, r.sent[i + 1], 64);
    }
    CHECK(memcmp(got, r.image, sizeof r.image) == 0);
    CHECK_EQ_INT(0, got[0x4f1]);
    CHECK_EQ_INT(0, got[1279]);
    CHECK_EQ_INT(3, r.hid.state);
    hid_cmd_on_in_complete(&r.hid);       /* nothing left: command ends, nothing is sent */
    CHECK_EQ_INT(21, r.sent_count);
    CHECK_EQ_INT(0, r.hid.state);
    CHECK_EQ_INT(0, r.hid.timeout);
    hid_cmd_on_in_complete(&r.hid);
    CHECK_EQ_INT(21, r.sent_count);
}

static void test_stream_timeout(void)
{
    struct rig r;
    rig_init(&r);
    simple(&r, 3);
    for (int i = 0; i < 9; ++i) {
        hid_cmd_tick_100ms(&r.hid);
    }
    CHECK_EQ_INT(3, r.hid.state);
    hid_cmd_tick_100ms(&r.hid);
    CHECK_EQ_INT(0, r.hid.state);
    CHECK_EQ_INT(1, r.sent_count);        /* no NAK: only a firmware upload times out loudly */
    hid_cmd_on_in_complete(&r.hid);
    CHECK_EQ_INT(1, r.sent_count);
}

static void test_busy_queue(void)
{
    struct rig r;
    rig_init(&r);
    simple(&r, 3);
    simple(&r, 3);                        /* queue busy: the header is not sent again */
    CHECK_EQ_INT(1, r.sent_count);
    CHECK_EQ_INT(3, r.hid.state);
    strcpy(r.netinfo, "x");
    simple(&r, 6);                        /* busy: silently ignored, state stays */
    CHECK_EQ_INT(1, r.sent_count);
    CHECK_EQ_INT(3, r.hid.state);
}

static void test_netinfo(void)
{
    struct rig r;
    rig_init(&r);
    strcpy(r.netinfo, "IP=1.2.3.4");
    simple(&r, 6);
    CHECK_EQ_INT(1, r.sent_count);
    CHECK_EQ_INT(6, r.sent[0][0]);
    CHECK_EQ_INT(10, r.sent[0][1]);
    CHECK_EQ_INT(0, r.sent[0][2]);
    CHECK_EQ_INT(6, r.hid.state);
    hid_cmd_on_in_complete(&r.hid);
    CHECK_EQ_INT(2, r.sent_count);
    CHECK(memcmp(r.sent[1], "IP=1.2.3.4", 11) == 0);   /* text and NUL, zero padded */
    CHECK_EQ_INT(0, r.sent[1][11]);
    hid_cmd_on_in_complete(&r.hid);
    CHECK_EQ_INT(0, r.hid.state);

    memset(r.netinfo, 'a', 200);
    r.netinfo[200] = '\0';
    simple(&r, 6);
    CHECK_EQ_INT(200, r.sent[2][1]);
    for (int i = 0; i < 4; ++i) {
        hid_cmd_on_in_complete(&r.hid);
    }
    CHECK_EQ_INT(2 + 1 + 4, r.sent_count);      /* 200 bytes = 4 packets */
    hid_cmd_on_in_complete(&r.hid);
    CHECK_EQ_INT(7, r.sent_count);
    CHECK_EQ_INT(0, r.hid.state);
    CHECK_EQ_INT('a', r.sent[6][7]);
    CHECK_EQ_INT(0, r.sent[6][8]);

    /* empty text: header with length 0, then the first completion ends the command */
    r.netinfo[0] = '\0';
    simple(&r, 6);
    CHECK_EQ_INT(0, r.sent[7][1]);
    hid_cmd_on_in_complete(&r.hid);
    CHECK_EQ_INT(8, r.sent_count);
    CHECK_EQ_INT(0, r.hid.state);
}

static void make_settings(uint8_t *image, uint8_t fill)
{
    memset(image, fill, SETTINGS_IMAGE_SIZE);
    uint16_t crc = crc16_xmodem(image, SETTINGS_CRC_OFFSET);
    image[SETTINGS_CRC_OFFSET] = (uint8_t)crc;
    image[SETTINGS_CRC_OFFSET + 1] = (uint8_t)(crc >> 8);
}

/* Sends `data` as header report (56 bytes) followed by raw 64-byte reports. */
static void upload(struct rig *r, uint8_t op, const uint8_t *data, size_t len)
{
    size_t off = len < 56 ? len : 56;
    command(r, op, (uint32_t)len, data, off);
    while (off < len) {
        uint8_t rep[64] = {0};
        size_t n = len - off < 64 ? len - off : 64;
        memcpy(rep, data + off, n);
        feed(r, rep);
        off += n;
    }
}

static void test_settings_write(void)
{
    struct rig r;
    uint8_t incoming[SETTINGS_IMAGE_SIZE];

    rig_init(&r);
    memset(r.image, 0x11, sizeof r.image);
    make_settings(incoming, 0x22);              /* serial, product id and MAC differ */
    upload(&r, 4, incoming, sizeof incoming);
    CHECK_EQ_INT(1, r.begin_calls);
    CHECK_EQ_INT(1, r.end_calls);
    CHECK_EQ_INT(1, r.sent_count);
    expect_status(&r, 0, 6);
    CHECK(memcmp(r.image, incoming, sizeof incoming) == 0);
    CHECK_EQ_INT(1, r.identity_marks);
    CHECK_EQ_INT(1, r.saves);
    CHECK_EQ_INT(1, r.resets);
    CHECK_EQ_INT(500, r.reset_delay);
    CHECK_EQ_INT(16, r.reset_reason);
    CHECK_EQ_INT(0, r.hid.state);
    CHECK_EQ_INT(0, r.hid.timeout);
    CHECK_EQ_INT(0, r.hid.write_pos);
    CHECK_EQ_INT(6, r.kicks);                   /* 1265 bytes: after byte 200, 400, ... 1200 */

    /* same identity: no mark */
    r.identity_marks = 0;
    upload(&r, 4, incoming, sizeof incoming);
    CHECK_EQ_INT(0, r.identity_marks);
    CHECK_EQ_INT(2, r.saves);

    /* single identity field differences */
    {
        uint8_t other[SETTINGS_IMAGE_SIZE];
        memcpy(other, incoming, sizeof other);
        other[settings_off_mac + 5] ^= 1;
        uint16_t crc = crc16_xmodem(other, SETTINGS_CRC_OFFSET);
        other[SETTINGS_CRC_OFFSET] = (uint8_t)crc;
        other[SETTINGS_CRC_OFFSET + 1] = (uint8_t)(crc >> 8);
        upload(&r, 4, other, sizeof other);
        CHECK_EQ_INT(1, r.identity_marks);
    }
}

static void test_settings_write_bad_crc(void)
{
    struct rig r;
    uint8_t incoming[SETTINGS_IMAGE_SIZE];

    rig_init(&r);
    memset(r.image, 0x11, sizeof r.image);
    make_settings(incoming, 0x22);
    incoming[100] ^= 0x40;
    upload(&r, 4, incoming, sizeof incoming);
    CHECK_EQ_INT(1, r.sent_count);
    expect_status(&r, 0, 0x0f);
    CHECK_EQ_INT(0, r.saves);
    CHECK_EQ_INT(1, r.resets);
    CHECK_EQ_INT(15, r.reset_reason);
    CHECK_EQ_INT(0x11, r.image[100]);           /* A: live image kept until the CRC passes */
    CHECK_EQ_INT(1, r.identity_marks);          /* the flag is set before the CRC test */
    CHECK_EQ_INT(1, r.end_calls);

    /* short upload: the tail is the erased 0xff and the CRC cannot match */
    rig_init(&r);
    upload(&r, 4, incoming, 100);
    expect_status(&r, 0, 0x0f);
    CHECK_EQ_INT(15, r.reset_reason);
}

static void test_firmware_upload_flow(void)
{
    struct rig r;
    uint8_t data[300];

    rig_init(&r);
    for (size_t i = 0; i < sizeof data; ++i) {
        data[i] = (uint8_t)(i + 3);
    }
    r.validate_boot_result = false;
    r.validate_app_result = true;
    upload(&r, 1, data, 150);       /* header report (56) + 2 raw reports (64 + 30) */
    CHECK_EQ_INT(1, r.begin_calls);
    CHECK_EQ_INT(1, r.end_calls);
    CHECK_EQ_INT(1, r.sent_count);
    expect_status(&r, 0, 6);
    CHECK(memcmp(r.flash, data, 150) == 0);
    CHECK_EQ_INT(0xff, r.flash[150]);
    CHECK_EQ_INT(2, r.validate_calls);
    CHECK(r.validate_boot_arg[0] && !r.validate_boot_arg[1]);   /* bootloader first, then application */
    CHECK_EQ_INT(150, r.validate_len[0]);
    CHECK_EQ_INT(0, r.discard_calls);
    CHECK_EQ_INT(0, r.hid.state);
    CHECK_EQ_INT(0, r.hid.received);

    /* bootloader image accepted at the first call */
    r.sent_count = 0;
    r.validate_calls = 0;
    r.validate_boot_result = true;
    upload(&r, 1, data, 20);
    CHECK_EQ_INT(1, r.validate_calls);
    expect_status(&r, 0, 6);

    /* both validators refuse: NAK and the staging header is erased */
    r.sent_count = 0;
    r.validate_boot_result = false;
    r.validate_app_result = false;
    upload(&r, 1, data, 20);
    expect_status(&r, 0, 0x0f);
    CHECK_EQ_INT(1, r.discard_calls);
    CHECK_EQ_INT(0, r.resets);
}

static void test_firmware_progress_and_timeout(void)
{
    struct rig r;
    uint8_t data[200];
    uint8_t rep[64] = {0};

    rig_init(&r);
    memset(data, 0x5a, sizeof data);
    command(&r, 1, 200, data, 56);
    CHECK_EQ_INT(1, r.hid.state);
    CHECK_EQ_INT(30, r.hid.timeout);
    CHECK_EQ_INT(144, r.hid.remaining);
    CHECK_EQ_INT(0, r.sent_count);
    feed(&r, rep);
    CHECK_EQ_INT(80, r.hid.remaining);
    CHECK_EQ_INT(120, r.last_write_end);
    for (int i = 0; i < 29; ++i) {
        hid_cmd_tick_100ms(&r.hid);
    }
    CHECK_EQ_INT(0, r.end_calls);
    feed(&r, rep);                               /* a report restarts the 3 s window */
    CHECK_EQ_INT(30, r.hid.timeout);
    for (int i = 0; i < 30; ++i) {
        hid_cmd_tick_100ms(&r.hid);
    }
    CHECK_EQ_INT(1, r.sent_count);
    expect_status(&r, 0, 0x0f);
    CHECK_EQ_INT(1, r.end_calls);                /* protection restored */
    CHECK_EQ_INT(0, r.hid.state);
    CHECK_EQ_INT(0, r.hid.received);
    CHECK_EQ_INT(0, r.validate_calls);
    feed(&r, rep);                               /* data after the timeout is ignored */
    CHECK_EQ_INT(1, r.begin_calls);
}

static void test_settings_upload_timeout_is_silent(void)
{
    struct rig r;
    uint8_t data[56] = {0};
    rig_init(&r);
    command(&r, 4, 1265, data, 56);
    for (int i = 0; i < 30; ++i) {
        hid_cmd_tick_100ms(&r.hid);
    }
    CHECK_EQ_INT(0, r.sent_count);
    CHECK_EQ_INT(1, r.end_calls);
    CHECK_EQ_INT(0, r.hid.state);
}

static void test_upload_too_long(void)
{
    struct rig r;
    rig_init(&r);
    command(&r, 1, 0x80001, NULL, 0);
    /* firmware: NAK at once, then the empty upload fails validation: a second NAK and the erase */
    CHECK_EQ_INT(2, r.sent_count);
    expect_status(&r, 0, 0x0f);
    expect_status(&r, 1, 0x0f);
    CHECK_EQ_INT(1, r.discard_calls);
    CHECK_EQ_INT(1, r.end_calls);
    CHECK_EQ_INT(0, r.hid.state);
    CHECK_EQ_INT(0, r.hid.remaining);

    /* exactly the staging size is allowed */
    rig_init(&r);
    command(&r, 1, 0x80000, NULL, 0);
    CHECK_EQ_INT(0, r.sent_count);
    CHECK_EQ_INT(1, r.hid.state);
    CHECK_EQ_INT(0x80000 - 56, r.hid.remaining);
}

static void test_upload_restart_header_rules(void)
{
    struct rig r;
    uint8_t data[56];
    memset(data, 1, sizeof data);
    rig_init(&r);
    command(&r, 1, 0x80000, data, 56);
    CHECK_EQ_INT(1, r.begin_calls);
    /* A second header while the first upload runs does not erase again. It
     * is refused when it could run past the staging area. */
    command(&r, 1, 0x80000, data, 56);
    CHECK_EQ_INT(1, r.begin_calls);
    CHECK_EQ_INT(0x0f, r.sent[0][0]);
}

static void test_upload_header_length_shorter_than_report(void)
{
    struct rig r;
    uint8_t data[56];
    memset(data, 0x77, sizeof data);
    rig_init(&r);
    r.validate_app_result = true;
    command(&r, 1, 10, data, 56);
    CHECK_EQ_INT(10, r.last_write_end);
    CHECK_EQ_INT(0x77, r.flash[9]);
    CHECK_EQ_INT(0xff, r.flash[10]);
    CHECK_EQ_INT(10, r.validate_len[0]);
    expect_status(&r, 0, 6);
}

static void build_image(uint8_t *out, size_t payload_len, uint8_t type)
{
    uint32_t total = (uint32_t)payload_len + 16;
    uint32_t crc;
    memset(out, 0, total);
    for (size_t i = 0; i < payload_len; ++i) {
        out[16 + i] = (uint8_t)(i * 5 + 9);
    }
    crc = crc32_raw(out + 16, payload_len);
    out[0] = (uint8_t)(total >> 24); out[1] = (uint8_t)(total >> 16);
    out[2] = (uint8_t)(total >> 8); out[3] = (uint8_t)total;
    out[4] = (uint8_t)(crc >> 24); out[5] = (uint8_t)(crc >> 16);
    out[6] = (uint8_t)(crc >> 8); out[7] = (uint8_t)crc;
    out[12] = type;
    out[13] = 0;
}

static void test_with_real_validator(void)
{
    struct rig r;
    static uint8_t img[1000];

    rig_init(&r);
    r.use_real_validator = true;
    build_image(img, 400, FW_IMAGE_TYPE_APPLICATION);
    upload(&r, 1, img, 416);
    expect_status(&r, 0, 6);
    CHECK_EQ_INT(2, r.validate_calls);          /* bootloader type test fails, application passes */
    CHECK_EQ_INT(0, r.discard_calls);

    rig_init(&r);
    r.use_real_validator = true;
    build_image(img, 400, FW_IMAGE_TYPE_BOOTLOADER);
    upload(&r, 1, img, 416);
    expect_status(&r, 0, 6);
    CHECK_EQ_INT(1, r.validate_calls);

    rig_init(&r);
    r.use_real_validator = true;
    build_image(img, 400, FW_IMAGE_TYPE_APPLICATION);
    img[100] ^= 1;                              /* CRC mismatch */
    upload(&r, 1, img, 416);
    expect_status(&r, 0, 0x0f);
    CHECK_EQ_INT(1, r.discard_calls);
}

static void test_terminal(void)
{
    struct rig r;
    rig_init(&r);

    with_byte(&r, 8, 'a');                       /* not in terminal mode */
    expect_status(&r, 0, 0x0f);
    simple(&r, 9);
    expect_status(&r, 1, 0x0f);
    with_byte(&r, 7, 3);                         /* bad argument */
    expect_status(&r, 2, 0x0f);
    CHECK_EQ_INT(0, r.terminal_attached);

    with_byte(&r, 7, 1);
    expect_status(&r, 3, 6);
    CHECK_EQ_INT(1, r.terminal_attached);
    CHECK_EQ_INT(36000, r.hid.terminal_ticks);

    /* host to console: one byte per command, a ring of 20 slots (19 usable) */
    CHECK_EQ_INT(-1, hid_cmd_terminal_getc(&r.hid));
    with_byte(&r, 8, 'h');
    with_byte(&r, 8, 'i');
    expect_status(&r, 4, 6);
    expect_status(&r, 5, 6);
    CHECK_EQ_INT('h', hid_cmd_terminal_getc(&r.hid));
    CHECK_EQ_INT('i', hid_cmd_terminal_getc(&r.hid));
    CHECK_EQ_INT(-1, hid_cmd_terminal_getc(&r.hid));
    for (int i = 0; i < 25; ++i) {
        with_byte(&r, 8, (uint8_t)('A' + i));
    }
    for (int i = 0; i < 19; ++i) {
        CHECK_EQ_INT('A' + i, hid_cmd_terminal_getc(&r.hid));
    }
    CHECK_EQ_INT(-1, hid_cmd_terminal_getc(&r.hid));

    /* console to host: reply is 06, up to 62 bytes, then a NUL */
    r.sent_count = 0;
    simple(&r, 9);
    CHECK_EQ_INT(6, r.sent[0][0]);
    CHECK_EQ_INT(0, r.sent[0][1]);
    for (int i = 0; i < 100; ++i) {
        CHECK(hid_cmd_terminal_putc(&r.hid, (uint8_t)(i + 1)));
    }
    simple(&r, 9);
    CHECK_EQ_INT(6, r.sent[1][0]);
    CHECK_EQ_INT(1, r.sent[1][1]);
    CHECK_EQ_INT(62, r.sent[1][62]);
    CHECK_EQ_INT(0, r.sent[1][63]);
    simple(&r, 9);
    CHECK_EQ_INT(63, r.sent[2][1]);
    CHECK_EQ_INT(100, r.sent[2][38]);
    CHECK_EQ_INT(0, r.sent[2][39]);
    simple(&r, 9);
    CHECK_EQ_INT(0, r.sent[3][1]);

    /* output ring: 256 slots, 255 usable */
    for (int i = 0; i < 255; ++i) {
        CHECK(hid_cmd_terminal_putc(&r.hid, 'x'));
    }
    CHECK(!hid_cmd_terminal_putc(&r.hid, 'y'));

    /* leave */
    with_byte(&r, 7, 2);
    CHECK_EQ_INT(1, r.terminal_detached);
    CHECK_EQ_INT(0, r.hid.terminal_ticks);
    with_byte(&r, 8, 'a');
    CHECK_EQ_INT(0x0f, r.sent[r.sent_count - 1][0]);
}

static void test_terminal_timeout(void)
{
    struct rig r;
    rig_init(&r);
    with_byte(&r, 7, 1);
    for (int i = 0; i < 35999; ++i) {
        hid_cmd_tick_100ms(&r.hid);
    }
    CHECK_EQ_INT(0, r.terminal_detached);
    with_byte(&r, 8, 'q');                       /* traffic restarts the hour */
    hid_cmd_tick_100ms(&r.hid);
    CHECK_EQ_INT(35999, r.hid.terminal_ticks);
    for (int i = 0; i < 35999; ++i) {
        hid_cmd_tick_100ms(&r.hid);
    }
    CHECK_EQ_INT(1, r.terminal_detached);
    CHECK_EQ_INT(0, r.hid.terminal_ticks);
}

static void test_factory_defaults_and_profiles(void)
{
    struct rig r;
    rig_init(&r);
    r.image[settings_off_device_type] = 1;
    r.image[0x142] = 18;
    simple(&r, 10);
    expect_status(&r, 0, 6);
    CHECK_EQ_INT(1, r.select_calls);
    CHECK_EQ_INT(0, r.selected_profile);
    CHECK_EQ_INT(1, r.defaults_calls);
    CHECK_EQ_INT(1, r.defaults_type);
    CHECK_EQ_INT(18, r.defaults_mode);
    CHECK_EQ_INT(500, r.reset_delay);
    CHECK_EQ_INT(13, r.reset_reason);

    r.select_calls = 0;
    r.resets = 0;
    with_byte(&r, 12, 6);
    expect_status(&r, 1, 0x0f);
    CHECK_EQ_INT(0, r.select_calls);
    CHECK_EQ_INT(0, r.resets);
    with_byte(&r, 12, 5);
    expect_status(&r, 2, 6);
    CHECK_EQ_INT(5, r.selected_profile);
    CHECK_EQ_INT(1, r.resets);
    CHECK_EQ_INT(14, r.reset_reason);
    with_byte(&r, 12, 0);
    CHECK_EQ_INT(0, r.selected_profile);
    CHECK_EQ_INT(2, r.select_calls);
}

static void test_profile_table(void)
{
    struct rig r;
    static const uint8_t header[7] = {0x06, 0x8c, 0x00, 0x00, 0x00, 0x02, 0x5f};
    rig_init(&r);
    for (size_t i = 0; i < sizeof r.profile_table; ++i) {
        r.profile_table[i] = (uint8_t)(0x80 + i);
    }
    simple(&r, 11);
    CHECK_EQ_INT(1, r.sent_count);
    CHECK(memcmp(r.sent[0], header, 7) == 0);
    CHECK_EQ_INT(11, r.hid.state);
    hid_cmd_on_in_complete(&r.hid);
    hid_cmd_on_in_complete(&r.hid);
    hid_cmd_on_in_complete(&r.hid);
    CHECK_EQ_INT(4, r.sent_count);
    CHECK(memcmp(r.sent[1], r.profile_table, 64) == 0);
    CHECK(memcmp(r.sent[2], r.profile_table + 64, 64) == 0);
    CHECK(memcmp(r.sent[3], r.profile_table + 128, 12) == 0);
    CHECK_EQ_INT(0, r.sent[3][12]);              /* the rest of the last packet is zero */
    hid_cmd_on_in_complete(&r.hid);
    CHECK_EQ_INT(4, r.sent_count);
    CHECK_EQ_INT(0, r.hid.state);
}

static void scan_entry(struct rig *r, int i, const char *ssid, uint8_t sec, uint8_t rssi, uint8_t ch)
{
    memset(&r->scan_entries[i], 0, sizeof r->scan_entries[i]);
    strcpy(r->scan_entries[i].ssid, ssid);
    r->scan_entries[i].security = sec;
    r->scan_entries[i].rssi_magnitude = rssi;
    r->scan_entries[i].channel = ch;
    r->scan_entry_count = i + 1;
}

static void test_wifi_scan(void)
{
    struct rig r;
    static const uint8_t header[7] = {0x06, 0x40, 0x00, 0x00, 0x00, 0x02, 0x5f};
    rig_init(&r);
    r.scan_start_result = 1;
    scan_entry(&r, 0, "Home", 2, 67, 6);
    scan_entry(&r, 1, "Cafe", 0, 80, 11);
    scan_entry(&r, 2, "Old", 3, 5, 1);

    with_byte(&r, 13, 0);
    CHECK_EQ_INT(1, r.scan_calls);
    CHECK(memcmp(r.sent[0], header, 7) == 0);
    CHECK_EQ_INT(13, r.hid.state);
    hid_cmd_on_in_complete(&r.hid);
    CHECK_EQ_INT(2, r.sent_count);
    CHECK(memcmp(r.sent[1], "Home\tWPA2\t-67dBm\t6\t", 20) == 0);   /* 19 characters and the NUL */
    CHECK_EQ_INT(0, r.sent[1][19]);
    hid_cmd_on_in_complete(&r.hid);
    CHECK_EQ_INT(0, r.hid.state);

    with_byte(&r, 13, 1);
    CHECK_EQ_INT(1, r.scan_calls);               /* only index 0 starts a scan */
    hid_cmd_on_in_complete(&r.hid);
    CHECK(memcmp(r.sent[3], "Cafe\tOpen\t-80dBm\t11\t", 21) == 0);
    hid_cmd_on_in_complete(&r.hid);
    with_byte(&r, 13, 2);
    hid_cmd_on_in_complete(&r.hid);
    CHECK(memcmp(r.sent[5], "Old\tWEP\t-5dBm\t1\t", 17) == 0);
    hid_cmd_on_in_complete(&r.hid);

    /* past the last network: ACK with length 0 */
    r.sent_count = 0;
    with_byte(&r, 13, 3);
    CHECK_EQ_INT(6, r.sent[0][0]);
    CHECK_EQ_INT(0, r.sent[0][1]);
    CHECK_EQ_INT(0, r.sent[0][2]);
    CHECK_EQ_INT(2, r.sent[0][5]);
    hid_cmd_on_in_complete(&r.hid);
    CHECK_EQ_INT(1, r.sent_count);
    CHECK_EQ_INT(0, r.hid.state);

    /* firmware table limit: index 15 is "no more" even when the HAL could answer */
    r.scan_entry_count = 3;
    with_byte(&r, 13, 15);
    CHECK_EQ_INT(0, r.sent[1][1]);

    /* index range and scan failure */
    with_byte(&r, 13, 32);
    CHECK_EQ_INT(0x10, r.sent[2][0]);
    CHECK_EQ_INT(0, r.sent[2][1]);
    with_byte(&r, 13, 255);
    CHECK_EQ_INT(0x10, r.sent[3][0]);
    r.scan_start_result = -1;
    with_byte(&r, 13, 0);
    CHECK_EQ_INT(0x11, r.sent[4][0]);
    CHECK_EQ_INT(2, r.sent[4][5]);
    CHECK_EQ_INT(0x5f, r.sent[4][6]);
    CHECK_EQ_INT(13, r.hid.state);
}

static char g_hid_log[256];
static void hid_log_cb(void *ctx, uint8_t tag, const char *line)
{
    (void)tag;
    (void)ctx;
    (void)strncat(g_hid_log, line, sizeof g_hid_log - strlen(g_hid_log) - 1);
    (void)strncat(g_hid_log, "\n", sizeof g_hid_log - strlen(g_hid_log) - 1);
}

static void test_console_debug_logs(void)
{
    struct rig r;
    rig_init(&r);
    g_hid_log[0] = '\0';
    r.hid.hal.log = hid_log_cb;
    with_byte(&r, 7, 1);
    with_byte(&r, 7, 2);
    with_byte(&r, 12, 3);
    CHECK(strstr(g_hid_log, "usb: terminal mode on\n") != NULL);
    CHECK(strstr(g_hid_log, "usb: terminal mode off\n") != NULL);
    CHECK(strstr(g_hid_log, "usb: profile 3 selected, restarting\n") != NULL);

    /* Netinfo while TX queue is busy logs "usb: network info not sent, send queue busy". */
    g_hid_log[0] = '\0';
    simple(&r, 3);
    strcpy(r.netinfo, "x");
    simple(&r, 6);
    CHECK(strstr(g_hid_log, "usb: network info not sent, send queue busy\n") != NULL);
}

int main(void)
{
    RUN(test_ignored_reports);
    RUN(test_pending_until_poll);
    RUN(test_version_and_hardware);
    RUN(test_settings_read);
    RUN(test_stream_timeout);
    RUN(test_busy_queue);
    RUN(test_netinfo);
    RUN(test_settings_write);
    RUN(test_settings_write_bad_crc);
    RUN(test_firmware_upload_flow);
    RUN(test_firmware_progress_and_timeout);
    RUN(test_settings_upload_timeout_is_silent);
    RUN(test_upload_too_long);
    RUN(test_upload_restart_header_rules);
    RUN(test_upload_header_length_shorter_than_report);
    RUN(test_with_real_validator);
    RUN(test_terminal);
    RUN(test_terminal_timeout);
    RUN(test_factory_defaults_and_profiles);
    RUN(test_profile_table);
    RUN(test_wifi_scan);
    RUN(test_console_debug_logs);
    return test_report("hid_cmd");
}
