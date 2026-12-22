/* SPDX-License-Identifier: GPL-3.0-or-later */
/* End-to-end test of the HID command channel on the LPC2387 port: a Setup Manager session (64-byte reports through the fake USB
 * controller, the real USB glue port_usb.c, usb_cdc, port_hid.c and hid_cmd) against the real settings store and firmware staging
 * over a RAM-backed serial flash. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app/app_main.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_hid.h"
#include "port/lpc2387/port_store.h"
#include "port/lpc2387/port_system.h"
#include "port/lpc2387/port_usb.h"
#include "port/lpc2387/port_vic.h"
#include "settings/settings_platform_store.h"
#include "app/staging_adapters.h"
#include "system/staging_flash.h"
#include "test.h"
#include "util/crc.h"

#include "port_fake/fake_usb_chip.h"

/* ---- RAM-backed 25-series serial flash (the model of test_staging_flash without the command log) ---- */

enum { FLASH_BYTES = 0x200000 };

static struct flash_chip {
    uint8_t mem[FLASH_BYTES];
    uint8_t status;
    bool wel, ewsr;
    uint32_t read_ptr;
    int txn;
    unsigned erase64;
} flash_chip;

static uint32_t addr_of(const uint8_t *b) { return ((uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]) % FLASH_BYTES; }

static void m_select(void *ctx, bool on)
{
    (void)ctx;
    if (on)
        flash_chip.txn = 0;
}

static void m_exchange(void *ctx, uint8_t *buf, size_t len)
{
    (void)ctx;
    if (flash_chip.txn++ > 0) {
        for (size_t i = 0; i < len; ++i)
            buf[i] = flash_chip.mem[flash_chip.read_ptr++ % FLASH_BYTES];
        return;
    }
    switch (buf[0]) {
    case SPI_FLASH_CMD_RDSR: buf[1] = flash_chip.status; break;
    case SPI_FLASH_CMD_WREN: flash_chip.wel = true; break;
    case SPI_FLASH_CMD_WRDI: flash_chip.wel = false; break;
    case SPI_FLASH_CMD_EWSR: flash_chip.ewsr = true; break;
    case SPI_FLASH_CMD_WRSR:
        if (flash_chip.ewsr)
            flash_chip.status = buf[1];
        flash_chip.ewsr = false;
        break;
    case SPI_FLASH_CMD_READ: flash_chip.read_ptr = addr_of(buf); break;
    case SPI_FLASH_CMD_PROGRAM_BYTE:
        if (flash_chip.wel && flash_chip.status == 0)
            flash_chip.mem[addr_of(buf)] &= buf[4];
        flash_chip.wel = false;
        break;
    case SPI_FLASH_CMD_SECTOR_ERASE_4K:
        if (flash_chip.wel && flash_chip.status == 0)
            memset(&flash_chip.mem[addr_of(buf) & ~0xfffu], 0xff, 0x1000);
        flash_chip.wel = false;
        break;
    case SPI_FLASH_CMD_BLOCK_ERASE_64K:
        if (flash_chip.wel && flash_chip.status == 0) {
            memset(&flash_chip.mem[addr_of(buf) & ~0xffffu], 0xff, 0x10000);
            ++flash_chip.erase64;
        }
        flash_chip.wel = false;
        break;
    default: break;
    }
}

/* ---- port units the glue calls ---- */

static struct app app_mem;
static struct platform_hal hal_mem;
static struct firmware_update update;
static struct fw_staging staging;
static struct settings_platform_store store;
static uint32_t boot_magic, boot_version;
static unsigned reset_calls, reset_delay, reset_reason, factory_calls, watchdog_kicks;
static uint8_t factory_type, factory_mode;
static bool link_is_up;
static bool terminal_redirected;
static bool in_interrupt;                 /* port_in_interrupt(): the code under test runs as an interrupt handler */
static int (*terminal_read)(void *);
static void (*terminal_write)(void *, const uint8_t *, size_t);

struct settings_platform_store *port_store_instance(void) { return &store; }

void port_staging_fill_hid(struct hid_cmd_hal *hal) { fw_staging_fill_hid(&staging, hal); }

void port_staging_bootloader_words(uint32_t *magic, uint32_t *version)
{
    *magic = boot_magic;
    *version = boot_version;
}

void port_console_redirect(int (*read_key)(void *ctx), void (*write)(void *ctx, const uint8_t *data, size_t len),
                           size_t (*room)(void *ctx), void *ctx)
{
    (void)ctx;
    (void)room;
    terminal_read = read_key;
    terminal_write = write;
    terminal_redirected = read_key != NULL;
}

void port_console_print_serial(const char *text) { (void)text; }
size_t port_console_serial_room(void) { return SIZE_MAX; }
void port_console_log(const char *text) { (void)text; }

bool port_in_interrupt(void) { return in_interrupt; }

/* Inside an interrupt handler no other interrupt runs and the 1 ms counter stands still, so a wait that keeps feeding the
 * watchdog there never ends on the unit. Stop the test instead of hanging it. */
enum { INTERRUPT_FEED_LIMIT = 100000 };

static void sys_watchdog_feed(void *ctx)
{
    (void)ctx;
    ++watchdog_kicks;
    if (in_interrupt && watchdog_kicks > INTERRUPT_FEED_LIMIT) {
        fprintf(stderr, "%s:%d: endless wait inside an interrupt handler (watchdog fed %u times)\n", __FILE__, __LINE__,
                watchdog_kicks);
        exit(1);
    }
}

static void sys_reset_after(void *ctx, uint32_t delay_ms, uint8_t reason)
{
    (void)ctx;
    ++reset_calls;
    reset_delay = delay_ms;
    reset_reason = reason;
}

static void store_factory_reset(void *ctx, uint8_t device_type, uint8_t program_mode)
{
    (void)ctx;
    ++factory_calls;
    factory_type = device_type;
    factory_mode = program_mode;
}

static bool net_link_up(void *ctx) { (void)ctx; return link_is_up; }
static bool use_live_netinfo;
static uint8_t live_ip[4];
static struct platform_net_lease live_lease;

static bool net_local_address(void *ctx, uint8_t ip[4])
{
    (void)ctx;
    if (!use_live_netinfo)
        return false;
    memcpy(ip, live_ip, 4);
    return true;
}

static bool net_lease(void *ctx, struct platform_net_lease *out)
{
    (void)ctx;
    if (!use_live_netinfo)
        return false;
    *out = live_lease;
    return true;
}

static uint8_t fw_hw_rev(void *ctx) { (void)ctx; return 5; }
static void fw_boot_words(void *ctx, uint32_t *magic, uint32_t *version)
{
    (void)ctx;
    port_staging_bootloader_words(magic, version);
}

static void sample_board(void *ctx, struct settings_platform *out)
{
    (void)ctx;
    out->hw_rev = 5;
    out->mini_variant = false;
    out->unit_select_high = true;
}

/* ---- harness: the Setup Manager side ---- */

enum { EP_OUT_PHYS = 2, EP_IN_PHYS = 3, REPORT = 64 };

static size_t tx_taken;
static unsigned nak_count;

static void run_isr(void)
{
    CHECK(usb_isr != NULL);
    if (usb_isr != NULL)
        usb_isr();
}

static void fresh(void)
{
    const struct spi_flash_hal flash_hal = {NULL, NULL, m_select, m_exchange, NULL, NULL};
    const struct fw_staging_hal staging_hal = {NULL, fw_hw_rev, fw_boot_words, sys_watchdog_feed, NULL};
    const struct settings_default_params defaults = {SETTINGS_UNIT_RADIO, 4, 5, false};

    memset(&chip, 0, sizeof chip);
    memset(&flash_chip, 0, sizeof flash_chip);
    memset(flash_chip.mem, 0xff, sizeof flash_chip.mem);
    flash_chip.status = SPI_FLASH_PROTECT_ALL;
    memset(&app_mem, 0, sizeof app_mem);
    memset(&hal_mem, 0, sizeof hal_mem);
    memset(&update, 0, sizeof update);
    usb_isr = NULL;
    tx_taken = 0;
    nak_count = 0;
    reset_calls = reset_reason = reset_delay = factory_calls = watchdog_kicks = 0;
    boot_magic = boot_version = 0;
    link_is_up = false;
    terminal_redirected = false;
    in_interrupt = false;
    terminal_read = NULL;
    terminal_write = NULL;

    spi_flash_construct(&app_mem.flash, &flash_hal);
    app_mem.hw = &hal_mem;
    app_mem.hw_rev = 5;
    hal_mem.system.watchdog_feed = sys_watchdog_feed;
    hal_mem.system.reset_after = sys_reset_after;
    hal_mem.store.factory_reset = store_factory_reset;
    hal_mem.net.link_up = net_link_up;
    hal_mem.net.local_address = net_local_address;
    hal_mem.net.lease = net_lease;
    use_live_netinfo = false;
    settings_set_defaults(&app_mem.settings, &defaults);
    {   /* a recognisable identity */
        const uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x56, 0x78};
        memcpy(&app_mem.settings.raw[settings_off_mac], mac, sizeof mac);
        app_mem.settings.raw[settings_off_serial] = 0x34;
        app_mem.settings.raw[settings_off_serial + 1] = 0x12;
    }
    settings_seal(&app_mem.settings, true);
    settings_platform_store_init(&store, &app_mem.flash, NULL, sample_board);
    CHECK(settings_platform_store_save(&store, &app_mem.settings, true, true));

    fw_staging_init(&staging, &app_mem.flash, &update, &staging_hal, false);
    port_usb_setup(&app_mem);
    port_hid_setup(&app_mem);
    CHECK(port_usb_start());
}

static void in_complete(unsigned phys)
{
    chip.ep_status[phys] = 0;
    chip.ep_int_st |= 1u << phys;
    chip.dev_int_st |= DEVINT_EP_SLOW;
    run_isr();
}

/* The host writes one OUT report. While the previous one is still held in the endpoint buffer the controller answers NAK: the host retries,
 * and the unit's main loop (port_hid_poll) gets its turn in between, as on the chip. */
static void host_write(const uint8_t report[REPORT])
{
    for (unsigned tries = 0; chip.rx[EP_OUT_PHYS].valid; ++tries) {
        CHECK(tries < 100);
        if (tries >= 100)
            return;
        ++nak_count;
        port_hid_poll();
    }
    chip.rx[EP_OUT_PHYS].valid = true;
    chip.rx[EP_OUT_PHYS].len = REPORT;
    memcpy(chip.rx[EP_OUT_PHYS].data, report, REPORT);
    chip.ep_status[EP_OUT_PHYS] = 0;
    chip.ep_int_st |= 1u << EP_OUT_PHYS;
    chip.dev_int_st |= DEVINT_EP_SLOW;
    run_isr();
}

static void host_command(uint8_t op, uint32_t length, const uint8_t *payload, size_t payload_len)
{
    uint8_t report[REPORT] = {0x55, 0xaa, op, (uint8_t)~op, (uint8_t)length, (uint8_t)(length >> 8), (uint8_t)(length >> 16),
                              (uint8_t)(length >> 24)};
    if (payload_len > REPORT - 8)
        payload_len = REPORT - 8;
    if (payload != NULL)
        memcpy(report + 8, payload, payload_len);
    host_write(report);
}

/* Reads the next IN report (waiting for the unit's main loop), then collects it: the IN completion interrupt follows. */
static bool host_read(uint8_t report[REPORT])
{
    for (unsigned tries = 0; tries < 100; ++tries) {
        port_hid_poll();
        if (tx_taken < chip.tx_count) {
            const struct tx_packet *p = &chip.tx[tx_taken++];
            CHECK_EQ_INT(EP_IN_PHYS, p->phys);
            CHECK_EQ_INT(REPORT, p->len);
            memcpy(report, p->data, REPORT);
            in_complete(EP_IN_PHYS);
            return true;
        }
    }
    return false;
}

static bool host_silent(void)
{
    for (unsigned i = 0; i < 4; ++i)
        port_hid_poll();
    return tx_taken == chip.tx_count;
}

/* Bulk reply as the host reads it: header, then ceil(len / 64) reports (the host's `length -= 64` loop). Returns the logical length. */
static size_t host_read_bulk(uint8_t *out, size_t cap, uint8_t header[REPORT])
{
    uint8_t report[REPORT];
    size_t length, got = 0;

    CHECK(host_read(header));
    length = (size_t)header[1] | (size_t)header[2] << 8;
    for (size_t left = length; left > 0 && header[0] == 0x06; left = left > REPORT ? left - REPORT : 0) {
        CHECK(host_read(report));
        if (got + REPORT <= cap)
            memcpy(out + got, report, REPORT);
        got += REPORT;
    }
    CHECK(host_silent());
    return length;
}

static uint8_t reply_type(void)
{
    uint8_t report[REPORT] = {0};
    CHECK(host_read(report));
    return report[0];
}

/* ---- synthetic firmware image for staging tests (header, CRC-32 over the payload) ---- */

static size_t make_image(uint8_t *out, size_t payload_len, uint8_t kind, bool corrupt_crc)
{
    uint32_t len = (uint32_t)payload_len + 16;
    uint32_t crc;

    for (size_t i = 0; i < payload_len; ++i)
        out[16 + i] = (uint8_t)(((i * 131 + 17) ^ (i >> 8)) & 0xff);
    crc = crc32_raw(out + 16, payload_len) ^ (corrupt_crc ? 1u : 0u);
    memset(out, 0, 16);
    out[0] = (uint8_t)(len >> 24); out[1] = (uint8_t)(len >> 16); out[2] = (uint8_t)(len >> 8); out[3] = (uint8_t)len;
    out[4] = (uint8_t)(crc >> 24); out[5] = (uint8_t)(crc >> 16); out[6] = (uint8_t)(crc >> 8); out[7] = (uint8_t)crc;
    out[8] = 0x5c; out[9] = 0xcd; out[10] = 0x12; out[11] = 0x34;
    out[12] = kind;
    return len;
}

/* Host side of a firmware upload or a settings write: command report with the first 56 bytes, then raw 64-byte reports, last one zero padded. */
static void host_upload(uint8_t op, const uint8_t *data, size_t len)
{
    uint8_t report[REPORT];
    size_t off = len < REPORT - 8 ? len : REPORT - 8;

    host_command(op, (uint32_t)len, data, off);
    while (off < len) {
        const size_t n = len - off < REPORT ? len - off : REPORT;
        memset(report, 0, sizeof report);
        memcpy(report, data + off, n);
        host_write(report);
        off += n;
    }
}

/* ---- tests ---- */

static void test_version_and_hardware_revision(void)
{
    uint8_t report[REPORT];

    fresh();
    host_command(2, 0, NULL, 0);
    CHECK(host_read(report));
    CHECK_EQ_INT(0x06, report[0]);
    CHECK_EQ_STR("000.000.003.001|P=U", (const char *)report + 1);
    CHECK(host_silent());

    boot_magic = FW_IMAGE_BOOT_MAGIC;
    boot_version = 0x0107;
    app_mem.eth_running = true;
    host_command(2, 0, NULL, 0);
    CHECK(host_read(report));
    CHECK_EQ_STR("001.007.003.001|P=N", (const char *)report + 1);

    host_command(5, 0, NULL, 0);
    CHECK(host_read(report));
    CHECK_EQ_INT(0x06, report[0]);
    CHECK_EQ_STR("005\t\t004", (const char *)report + 1);
}

static void test_settings_read_streams_the_live_image(void)
{
    uint8_t header[REPORT], data[0x500];

    fresh();
    host_command(3, 0, NULL, 0);
    CHECK_EQ_INT(HID_CMD_SETTINGS_LEN, host_read_bulk(data, sizeof data, header));
    CHECK_EQ_INT(0x06, header[0]);
    CHECK_EQ_INT(2, header[5]);   /* settings layout version 2.95 in bytes 3..6 (not the firmware version 3.1) */
    CHECK_EQ_INT(95, header[6]);
    CHECK(memcmp(data, app_mem.settings.raw, HID_CMD_SETTINGS_LEN) == 0);
}

static void patch_crc(uint8_t *image)
{
    const uint16_t crc = crc16_xmodem(image, SETTINGS_CRC_OFFSET);

    image[SETTINGS_CRC_OFFSET] = (uint8_t)crc;
    image[SETTINGS_CRC_OFFSET + 1] = (uint8_t)(crc >> 8);
}

static void test_settings_write_is_flow_controlled_saved_and_resets(void)
{
    uint8_t image[HID_CMD_SETTINGS_LEN], saved[HID_CMD_SETTINGS_LEN];
    uint32_t primary, backup;

    fresh();
    memcpy(image, app_mem.settings.raw, sizeof image);
    image[settings_off_sip_user] = '7';   /* an ordinary setting */
    patch_crc(image);
    host_upload(4, image, sizeof image);
    CHECK(nak_count > 0);                 /* the next report was refused until the unit had consumed the previous one */
    CHECK_EQ_INT(0x06, reply_type());
    CHECK(host_silent());
    CHECK_EQ_INT('7', app_mem.settings.raw[settings_off_sip_user]);
    CHECK_EQ_INT(1, reset_calls);
    CHECK_EQ_INT(500, reset_delay);
    CHECK_EQ_INT(HID_RESET_SETTINGS_SAVED, reset_reason);
    settings_store_profile_addresses(0, &primary, &backup);
    spi_flash_read(&app_mem.flash, primary, saved, sizeof saved);
    CHECK_EQ_INT('7', saved[settings_off_sip_user]);
    CHECK_EQ_INT(crc16_xmodem(saved, SETTINGS_CRC_OFFSET), saved[SETTINGS_CRC_OFFSET] | saved[SETTINGS_CRC_OFFSET + 1] << 8);
    CHECK_EQ_INT(SETTINGS_VERSION_MAJOR, saved[2]);   /* version stamp of the save from the HID path */
    CHECK_EQ_INT(SETTINGS_VERSION_MINOR, saved[3]);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, flash_chip.status);
}

static void test_settings_write_with_new_identity_also_writes_the_backup(void)
{
    uint8_t image[HID_CMD_SETTINGS_LEN], saved[HID_CMD_SETTINGS_LEN];
    uint32_t primary, backup;

    fresh();
    memcpy(image, app_mem.settings.raw, sizeof image);
    image[settings_off_serial] = 0x99;    /* serial changed: the identity flag makes the save write the backup record too */
    patch_crc(image);
    host_upload(4, image, sizeof image);
    CHECK_EQ_INT(0x06, reply_type());
    settings_store_profile_addresses(0, &primary, &backup);
    spi_flash_read(&app_mem.flash, backup, saved, sizeof saved);
    CHECK_EQ_INT(0x99, saved[settings_off_serial]);
}

static void test_settings_write_with_bad_crc_is_refused(void)
{
    uint8_t image[HID_CMD_SETTINGS_LEN];
    uint8_t before[HID_CMD_SETTINGS_LEN];

    fresh();
    memcpy(before, app_mem.settings.raw, sizeof before);
    memcpy(image, app_mem.settings.raw, sizeof image);
    image[settings_off_sip_user] = '9';
    image[SETTINGS_CRC_OFFSET] ^= 0x55;
    host_upload(4, image, sizeof image);
    CHECK_EQ_INT(0x0f, reply_type());
    CHECK(memcmp(before, app_mem.settings.raw, sizeof before) == 0);   /* deviation: the live image is not overwritten */
    CHECK_EQ_INT(HID_RESET_SETTINGS_BAD_CRC, reset_reason);
}

static uint8_t image_buf[0x2000];

static void test_firmware_upload_stages_validates_and_arms(void)
{
    const size_t len = make_image(image_buf, 600, 0x23, false);

    fresh();
    host_upload(1, image_buf, len);
    CHECK(nak_count > 0);
    CHECK_EQ_INT(0x06, reply_type());
    CHECK(host_silent());
    CHECK_EQ_INT(FW_STAGING_BLOCKS, flash_chip.erase64);   /* the first report erased all eight blocks; no stall, no second erase */
    CHECK(memcmp(flash_chip.mem + FW_IMAGE_STAGING_BASE, image_buf, len) == 0);
    CHECK_EQ_INT(FW_UPDATE_APPLICATION, update.action);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, flash_chip.status);
    CHECK(watchdog_kicks >= FW_STAGING_BLOCKS);
}

static void test_corrupt_firmware_is_refused_and_its_header_erased(void)
{
    const size_t len = make_image(image_buf, 600, 0x23, true);
    static const uint8_t erased[16] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

    fresh();
    host_upload(1, image_buf, len);
    CHECK_EQ_INT(0x0f, reply_type());
    CHECK_EQ_INT(FW_UPDATE_NONE, update.action);
    CHECK(memcmp(flash_chip.mem + FW_IMAGE_STAGING_BASE, erased, 16) == 0);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, flash_chip.status);
}

static void test_bootloader_upload_is_refused_on_the_port(void)
{
    const size_t len = make_image(image_buf, 600, 0x24, false);

    fresh();
    host_upload(1, image_buf, len);
    CHECK_EQ_INT(0x0f, reply_type());
    CHECK_EQ_INT(FW_UPDATE_NONE, update.action);
    CHECK_EQ_INT(0xff, flash_chip.mem[FW_IMAGE_STAGING_BASE]);
}

static void test_stalled_upload_times_out_with_nak_and_closes_the_window(void)
{
    const size_t len = make_image(image_buf, 600, 0x23, false);
    uint8_t report[REPORT];

    fresh();
    host_command(1, (uint32_t)len, image_buf, 56);   /* the host stops after the first report */
    CHECK(host_silent());
    for (unsigned i = 0; i < HID_CMD_UPLOAD_TIMEOUT_TICKS - 1; ++i)
        port_hid_tick_100ms();
    CHECK(host_silent());
    port_hid_tick_100ms();
    CHECK(host_read(report));
    CHECK_EQ_INT(0x0f, report[0]);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, flash_chip.status);
    CHECK_EQ_INT(FW_UPDATE_NONE, update.action);
}

static void test_wifi_scan_answers_at_once_that_there_is_no_radio(void)
{
    uint8_t report[REPORT], header[REPORT], data[REPORT];

    fresh();
    uint8_t index = 0;
    host_command(13, 0, &index, 1);
    CHECK(host_read(report));
    CHECK_EQ_INT(0x11, report[0]);
    index = 40;
    host_command(13, 0, &index, 1);
    CHECK(host_read(report));
    CHECK_EQ_INT(0x10, report[0]);
    (void)header;
    (void)data;
}

static void test_netinfo_text(void)
{
    uint8_t header[REPORT], data[REPORT * 4];
    size_t len;

    fresh();
    host_command(6, 0, NULL, 0);
    len = host_read_bulk(data, sizeof data, header);
    CHECK_EQ_STR(">>> NETWORK DISCONNECTED! <<<\r\n", (const char *)data);
    CHECK_EQ_INT(strlen(">>> NETWORK DISCONNECTED! <<<\r\n"), len);

    link_is_up = true;
    app_mem.local_ip[0] = 10;
    app_mem.local_ip[3] = 5;
    host_command(6, 0, NULL, 0);
    len = host_read_bulk(data, sizeof data, header);
    CHECK(strstr((const char *)data, "MAC       : 02:00:00:00:56:78\r\n") != NULL);
    CHECK(strstr((const char *)data, "IP address: 10.0.0.5\r\n") != NULL);
    CHECK_EQ_INT(strlen((const char *)data), len);

    use_live_netinfo = true;
    memcpy(live_ip, (const uint8_t[]){172, 16, 42, 99}, 4);
    memcpy(live_lease.netmask, (const uint8_t[]){255, 255, 0, 0}, 4);
    memcpy(live_lease.gateway, (const uint8_t[]){172, 16, 0, 1}, 4);
    memcpy(live_lease.dns, (const uint8_t[]){172, 16, 0, 53}, 4);
    live_lease.dns_leased = true;
    host_command(6, 0, NULL, 0);
    len = host_read_bulk(data, sizeof data, header);
    CHECK(strstr((const char *)data, "IP address: 172.16.42.99\r\n") != NULL);
    CHECK(strstr((const char *)data, "Netmask   : 255.255.0.0\r\n") != NULL);
    CHECK(strstr((const char *)data, "Gateway   : 172.16.0.1\r\n") != NULL);
    CHECK(strstr((const char *)data, "DNS       : 172.16.0.53\r\n") != NULL);
    CHECK_EQ_INT(strlen((const char *)data), len);
}

static void test_profile_table_and_selection(void)
{
    uint8_t header[REPORT], data[REPORT * 3], report[REPORT];
    uint8_t arg;

    fresh();
    host_command(11, 0, NULL, 0);
    CHECK_EQ_INT(HID_CMD_PROFILE_TABLE_LEN, host_read_bulk(data, sizeof data, header));
    CHECK_EQ_INT(0xff, data[0]);   /* never written: erased flash */

    arg = 6;
    host_command(12, 0, &arg, 1);
    CHECK_EQ_INT(0x0f, reply_type());
    CHECK_EQ_INT(0, reset_calls);
    arg = 0;
    host_command(12, 0, &arg, 1);
    CHECK(host_read(report));
    CHECK_EQ_INT(0x06, report[0]);
    CHECK_EQ_INT(HID_RESET_PROFILE, reset_reason);
}

static void test_factory_defaults_use_the_live_identity_bytes(void)
{
    fresh();
    app_mem.settings.raw[settings_off_device_type] = 1;
    CHECK(settings_platform_store_save(&store, &app_mem.settings, true, false));   /* the profile 0 select reloads the image from flash first */
    host_command(10, 0, NULL, 0);
    CHECK_EQ_INT(0x06, reply_type());
    CHECK_EQ_INT(1, factory_calls);
    CHECK_EQ_INT(1, factory_type);
    CHECK_EQ_INT(app_mem.settings.raw[0x142], factory_mode);
    CHECK_EQ_INT(HID_RESET_DEFAULTS, reset_reason);
}

static void test_wrong_sized_report_does_not_wedge_the_endpoint(void)
{
    uint8_t report[REPORT];

    fresh();
    chip.rx[EP_OUT_PHYS].valid = true;
    chip.rx[EP_OUT_PHYS].len = 63;
    memset(chip.rx[EP_OUT_PHYS].data, 0, 63);
    chip.ep_int_st |= 1u << EP_OUT_PHYS;
    chip.dev_int_st |= DEVINT_EP_SLOW;
    run_isr();
    CHECK(!chip.rx[EP_OUT_PHYS].valid);   /* dropped and re-armed at once */
    host_command(2, 0, NULL, 0);
    CHECK(host_read(report));
    CHECK_EQ_INT(0x06, report[0]);
}

static void test_terminal_passthrough(void)
{
    uint8_t report[REPORT], arg = 1;
    static const uint8_t text[] = "menu\r\n";

    fresh();
    host_command(9, 0, NULL, 0);
    CHECK_EQ_INT(0x0f, reply_type());   /* terminal not active */
    host_command(7, 0, &arg, 1);
    CHECK_EQ_INT(0x06, reply_type());
    CHECK(terminal_redirected);
    arg = 'x';
    host_command(8, 0, &arg, 1);
    CHECK_EQ_INT(0x06, reply_type());
    CHECK_EQ_INT('x', terminal_read(NULL));
    CHECK_EQ_INT(-1, terminal_read(NULL));
    terminal_write(NULL, text, sizeof text - 1);
    host_command(9, 0, NULL, 0);
    CHECK(host_read(report));
    CHECK_EQ_INT(0x06, report[0]);
    CHECK_EQ_STR("menu\r\n", (const char *)report + 1);
    arg = 2;
    host_command(7, 0, &arg, 1);
    CHECK_EQ_INT(0x06, reply_type());
    CHECK(!terminal_redirected);
}

/* Console output from an interrupt handler (the "RX AC" line of the I2S tick) while the terminal ring is full: the host's polls
 * arrive through the USB interrupt and cannot drain the ring, and the 1 ms counter stands still. The line is dropped at once: a wait
 * there cannot end (the port used to spin while feeding the watchdog). */
static void test_terminal_output_from_an_interrupt_with_a_full_ring_is_dropped(void)
{
    uint8_t report[REPORT], arg = 1;
    uint8_t fill[HID_CMD_TERMINAL_OUT_SLOTS - 1];
    static const uint8_t line[] = "\nRX AC:8\n";

    fresh();
    host_command(7, 0, &arg, 1);
    CHECK_EQ_INT(0x06, reply_type());
    CHECK(terminal_redirected);
    for (size_t i = 0; i < sizeof fill; ++i)
        fill[i] = (uint8_t)('a' + i % 26);
    terminal_write(NULL, fill, sizeof fill);   /* the ring holds 255 bytes: now full */

    const unsigned kicks = watchdog_kicks;
    in_interrupt = true;
    terminal_write(NULL, line, sizeof line - 1);
    in_interrupt = false;
    CHECK_EQ_INT(kicks, watchdog_kicks);      /* no wait at all */

    /* The queued text is intact and the dropped line left nothing behind. */
    host_command(9, 0, NULL, 0);
    CHECK(host_read(report));
    CHECK_EQ_INT(0x06, report[0]);
    CHECK(memcmp(report + 1, fill, HID_CMD_TERMINAL_POLL_MAX) == 0);
}

/* A recorded Setup Manager session: connect check (version, hardware revision), read the settings, change one and write them back, read again. */
static void test_recorded_setup_manager_session(void)
{
    uint8_t report[REPORT], header[REPORT], data[0x500], image[HID_CMD_SETTINGS_LEN];

    fresh();
    host_command(2, 0, NULL, 0);
    CHECK(host_read(report));
    CHECK_EQ_STR("000.000.003.001|P=U", (const char *)report + 1);
    host_command(5, 0, NULL, 0);
    CHECK(host_read(report));
    CHECK_EQ_STR("005\t\t004", (const char *)report + 1);
    host_command(3, 0, NULL, 0);
    CHECK_EQ_INT(HID_CMD_SETTINGS_LEN, host_read_bulk(data, sizeof data, header));
    memcpy(image, data, sizeof image);
    image[settings_off_sip_user] = '4';
    patch_crc(image);
    host_upload(4, image, sizeof image);
    CHECK_EQ_INT(0x06, reply_type());
    host_command(3, 0, NULL, 0);
    CHECK_EQ_INT(HID_CMD_SETTINGS_LEN, host_read_bulk(data, sizeof data, header));
    CHECK_EQ_INT('4', data[settings_off_sip_user]);
    host_command(2, 0, NULL, 0);
    CHECK(host_read(report));
    CHECK_EQ_STR("000.000.003.001|P=U", (const char *)report + 1);
}

int main(void)
{
    RUN(test_version_and_hardware_revision);
    RUN(test_settings_read_streams_the_live_image);
    RUN(test_settings_write_is_flow_controlled_saved_and_resets);
    RUN(test_settings_write_with_new_identity_also_writes_the_backup);
    RUN(test_settings_write_with_bad_crc_is_refused);
    RUN(test_firmware_upload_stages_validates_and_arms);
    RUN(test_corrupt_firmware_is_refused_and_its_header_erased);
    RUN(test_bootloader_upload_is_refused_on_the_port);
    RUN(test_stalled_upload_times_out_with_nak_and_closes_the_window);
    RUN(test_wifi_scan_answers_at_once_that_there_is_no_radio);
    RUN(test_netinfo_text);
    RUN(test_profile_table_and_selection);
    RUN(test_factory_defaults_use_the_live_identity_bytes);
    RUN(test_wrong_sized_report_does_not_wedge_the_endpoint);
    RUN(test_terminal_passthrough);
    RUN(test_terminal_output_from_an_interrupt_with_a_full_ring_is_dropped);
    RUN(test_recorded_setup_manager_session);
    return test_report("port_hid");
}
