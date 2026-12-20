/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Serial-flash staging of uploaded firmware (src/system/staging_flash.c) over a RAM-backed 25-series chip model that logs every
 * command. The HTTP path is checked against optional compatibility flash-sequence vectors; the HID path reuses the same component. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "web/http_server.h"
#include "app/staging_adapters.h"
#include "system/staging_flash.h"
#include "test.h"
#include "util/crc.h"
#include "fw_staging_vectors.h"

enum { FLASH_BYTES = 0x200000, MAX_LOG = 64 };

static struct chip {
    uint8_t mem[FLASH_BYTES];
    uint8_t status;
    bool wel, ewsr;
    uint32_t read_ptr;
    int txn;
    unsigned busy_polls;    /* RDSR answers busy this many times after a write */
    bool stuck_busy;
    char log[MAX_LOG][40];
    int log_len;
    /* the run of consecutive programs being collected */
    uint32_t run_first, run_last, run_count, run_hash;
    bool run_open;
    unsigned kicks;
} chip;

static void flush_run(void)
{
    if (!chip.run_open)
        return;
    chip.run_open = false;
    snprintf(chip.log[chip.log_len++], sizeof chip.log[0], "P %06x %06x %u %08x", (unsigned)chip.run_first,
             (unsigned)chip.run_last, (unsigned)chip.run_count, (unsigned)chip.run_hash);
}

static void log_line(const char *fmt, unsigned v)
{
    flush_run();
    if (chip.log_len < MAX_LOG)
        snprintf(chip.log[chip.log_len++], sizeof chip.log[0], fmt, v);
}

static void log_text(const char *text)
{
    flush_run();
    if (chip.log_len < MAX_LOG)
        snprintf(chip.log[chip.log_len++], sizeof chip.log[0], "%s", text);
}

static uint32_t addr_of(const uint8_t *b) { return ((uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]) % FLASH_BYTES; }

static void m_select(void *ctx, bool on)
{
    (void)ctx;
    if (on)
        chip.txn = 0;
}

static void m_exchange(void *ctx, uint8_t *buf, size_t len)
{
    (void)ctx;
    if (chip.txn++ > 0) {   /* data phase of a read */
        for (size_t i = 0; i < len; ++i)
            buf[i] = chip.mem[chip.read_ptr++ % FLASH_BYTES];
        return;
    }
    switch (buf[0]) {
    case SPI_FLASH_CMD_RDSR:
        buf[1] = chip.status;
        if (chip.stuck_busy || chip.busy_polls > 0) {
            buf[1] |= SPI_FLASH_STATUS_BUSY;
            if (chip.busy_polls > 0)
                --chip.busy_polls;
        }
        break;
    case SPI_FLASH_CMD_WREN: chip.wel = true; break;
    case SPI_FLASH_CMD_WRDI:
        chip.wel = false;
        log_text("W");
        break;
    case SPI_FLASH_CMD_EWSR: chip.ewsr = true; break;
    case SPI_FLASH_CMD_WRSR:
        if (chip.ewsr) {
            chip.status = buf[1];
            log_line("S %02x", buf[1]);
        }
        chip.ewsr = false;
        break;
    case SPI_FLASH_CMD_READ: chip.read_ptr = addr_of(buf); break;
    case SPI_FLASH_CMD_PROGRAM_BYTE: {
        uint32_t a = addr_of(buf);
        if (chip.wel && chip.status == 0) {
            chip.mem[a] &= buf[4];
            if (chip.run_open && a == chip.run_last + 1) {
                chip.run_last = a;
            } else {
                flush_run();
                chip.run_open = true;
                chip.run_first = chip.run_last = a;
                chip.run_count = 0;
                chip.run_hash = 2166136261u;
            }
            ++chip.run_count;
            chip.run_hash = (chip.run_hash ^ buf[4]) * 16777619u;
            chip.busy_polls = 1;
        }
        chip.wel = false;
        break;
    }
    case SPI_FLASH_CMD_SECTOR_ERASE_4K:
        if (chip.wel && chip.status == 0) {
            memset(&chip.mem[addr_of(buf) & ~0xfffu], 0xff, 0x1000);
            log_line("E4 %06x", addr_of(buf) & ~0xfffu);
        }
        chip.wel = false;
        break;
    case SPI_FLASH_CMD_BLOCK_ERASE_64K:
        if (chip.wel && chip.status == 0) {
            memset(&chip.mem[addr_of(buf) & ~0xffffu], 0xff, 0x10000);
            log_line("E64 %06x", addr_of(buf) & ~0xffffu);
        }
        chip.wel = false;
        break;
    default: break;
    }
}

static struct spi_flash flash;
static struct firmware_update update;
static struct fw_staging staging;
static uint8_t hw_rev;
static uint32_t boot_magic, boot_version;

static uint8_t hal_hw(void *ctx) { (void)ctx; return hw_rev; }
static void hal_boot(void *ctx, uint32_t *magic, uint32_t *version)
{
    (void)ctx;
    *magic = boot_magic;
    *version = boot_version;
}
static void hal_kick(void *ctx) { (void)ctx; ++chip.kicks; }

static void setup(bool allow_bootloader)
{
    struct spi_flash_hal hal = {NULL, NULL, m_select, m_exchange, NULL, NULL};
    struct fw_staging_hal sh = {NULL, hal_hw, hal_boot, hal_kick, NULL};

    memset(&chip, 0, sizeof chip);
    memset(chip.mem, 0xff, sizeof chip.mem);
    chip.status = SPI_FLASH_PROTECT_ALL;
    spi_flash_construct(&flash, &hal);
    memset(&update, 0, sizeof update);
    hw_rev = 5;
    boot_magic = boot_version = 0;
    fw_staging_init(&staging, &flash, &update, &sh, allow_bootloader);
}

/* Same image as the one the vectors were generated with. */
static size_t make_image(uint8_t *out, size_t payload_len, uint8_t kind, bool corrupt_crc)
{
    uint32_t len = (uint32_t)payload_len + 16;
    for (size_t i = 0; i < payload_len; ++i)
        out[16 + i] = (uint8_t)(((i * 131 + 17) ^ (i >> 8)) & 0xff);
    uint32_t crc = crc32_raw(out + 16, payload_len) ^ (corrupt_crc ? 1u : 0u);
    memset(out, 0, 16);
    out[0] = (uint8_t)(len >> 24); out[1] = (uint8_t)(len >> 16); out[2] = (uint8_t)(len >> 8); out[3] = (uint8_t)len;
    out[4] = (uint8_t)(crc >> 24); out[5] = (uint8_t)(crc >> 16); out[6] = (uint8_t)(crc >> 8); out[7] = (uint8_t)crc;
    out[8] = 0x5c; out[9] = 0xcd; out[10] = 0x12; out[11] = 0x34;
    out[12] = kind;
    return len;
}

static void feed(struct http_server *s, struct http_conn *c, const void *data, size_t len)
{
    http_server_on_recv(s, c, data, len);
}

/* The browser's request: header block, multipart head, body, closing boundary; split into two TCP segments. */
static void post_flash(struct http_server *s, const char *part, const uint8_t *image, size_t len)
{
    static const char tail[] = "\r\n--bndry0123456789--\r\n";
    char head[512];
    struct http_conn *c = http_server_on_accept(s, 1);
    int n = snprintf(head, sizeof head,
                     "POST /flash HTTP/1.0\r\nHost: 10.0.0.1\r\nContent-Type: multipart/form-data; boundary=bndry0123456789\r\n"
                     "Content-Length: %u\r\n\r\n--bndry0123456789\r\n"
                     "Content-Disposition: form-data; name=\"%s\"; filename=\"x.bin\"\r\nContent-Type: application/octet-stream\r\n\r\n",
                     (unsigned)(len + sizeof tail + 120), part);
    feed(s, c, head, (size_t)n);
    feed(s, c, image, len / 2);
    feed(s, c, image + len / 2, len - len / 2);
    feed(s, c, tail, sizeof tail - 1);
    http_server_on_close(s, c);
}

static struct fake_net {
    char sent[2048];
    size_t sent_len;
} net;

static int net_write(void *ctx, int pcb, const uint8_t *data, size_t len)
{
    (void)ctx; (void)pcb;
    if (net.sent_len + len < sizeof net.sent) {
        memcpy(net.sent + net.sent_len, data, len);
        net.sent_len += len;
        net.sent[net.sent_len] = '\0';
    }
    return 0;
}
static void net_output(void *ctx, int pcb) { (void)ctx; (void)pcb; }
static int net_close(void *ctx, int pcb) { (void)ctx; (void)pcb; return 0; }

static void make_http(struct http_server *s, struct http_hal *hal, struct http_accounts *acc)
{
    static const struct http_get_entry get[] = {{"/", false}};
    static const struct http_post_entry post[] = {{"/settings"}};

    memset(hal, 0, sizeof *hal);
    memset(acc, 0, sizeof *acc);
    memset(&net, 0, sizeof net);
    hal->tcp_write = net_write;
    hal->tcp_output = net_output;
    hal->tcp_close = net_close;
    fw_staging_fill_http(&staging, hal);
    http_server_init(s, hal, acc, get, 1, post, 1);
}

static void expect_trace(const char *const *want, const uint8_t *image, size_t len)
{
    int i = 0;
    bool image_run = false;
    flush_run();
    for (; want[i] != NULL; ++i) {
        CHECK(i < chip.log_len);
        if (i >= chip.log_len)
            continue;
        if (!image_run && want[i][0] == 'P') {
            image_run = true;
            /* The command order is unchanged, but OpenRRC writes the image, not the multipart delimiter. */
            uint32_t hash = 2166136261u;
            for (size_t j = 0; j < len; ++j)
                hash = (hash ^ image[j]) * 16777619u;
            char run[40];
            snprintf(run, sizeof run, "P %06x %06x %u %08x", (unsigned)FW_IMAGE_STAGING_BASE,
                     (unsigned)(FW_IMAGE_STAGING_BASE + len - 1), (unsigned)len, (unsigned)hash);
            CHECK_EQ_STR(run, chip.log[i]);
        } else {
            CHECK_EQ_STR(want[i], chip.log[i]);
        }
    }
    CHECK_EQ_INT(i, chip.log_len);
}

static uint8_t image_buf[0x2000];

static void test_application_upload_flash_command_order(void)
{
    static struct http_server s;
    struct http_hal hal;
    struct http_accounts acc;
    size_t len;

    setup(false);
    make_http(&s, &hal, &acc);
    len = make_image(image_buf, 0x1234, 0x23, false);
    CHECK_EQ_INT(FWT_APPLICATION_OK_LENGTH, len);
    post_flash(&s, "FIRMWARE", image_buf, len);
    expect_trace(fwt_application_ok, image_buf, len);
    CHECK_EQ_INT(FWT_APPLICATION_OK_ACTION, update.action);
    CHECK_EQ_INT(FWT_APPLICATION_OK_COUNTDOWN, update.countdown);
    CHECK(strstr(net.sent, "Firmware file OK, flashing!\r\n") != NULL);
    CHECK(memcmp(chip.mem + FW_IMAGE_STAGING_BASE, image_buf, len) == 0);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
}

static void test_corrupt_upload_erases_the_header(void)
{
    static struct http_server s;
    struct http_hal hal;
    struct http_accounts acc;
    size_t len;
    static const uint8_t erased[16] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                       0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

    setup(false);
    make_http(&s, &hal, &acc);
    len = make_image(image_buf, 0x1234, 0x23, true);
    CHECK_EQ_INT(FWT_APPLICATION_BAD_CRC_LENGTH, len);
    post_flash(&s, "FIRMWARE", image_buf, len);
    expect_trace(fwt_application_bad_crc, image_buf, len);
    CHECK_EQ_INT(FWT_APPLICATION_BAD_CRC_ACTION, update.action);
    CHECK_EQ_INT(FWT_APPLICATION_BAD_CRC_COUNTDOWN, update.countdown);
    CHECK(strstr(net.sent, "Checksum error: header CRC") != NULL);
    CHECK(memcmp(chip.mem + FW_IMAGE_STAGING_BASE, erased, 16) == 0);
    CHECK_EQ_INT(image_buf[0x1100], chip.mem[FW_IMAGE_STAGING_BASE + 0x1100]);   /* only the first 4 KiB sector is erased */
}

/* With allow_bootloader the order is that of v2.95 (action 2, countdown 3); without it the port refuses and erases the header. */
static void test_bootloader_upload_armed_only_when_allowed(void)
{
    static struct http_server s;
    struct http_hal hal;
    struct http_accounts acc;
    size_t len;

    setup(true);
    make_http(&s, &hal, &acc);
    len = make_image(image_buf, 0x1234, 0x24, false);
    post_flash(&s, "BOOTWARE", image_buf, len);
    expect_trace(fwt_bootloader_ok, image_buf, len);
    CHECK_EQ_INT(FWT_BOOTLOADER_OK_ACTION, update.action);
    CHECK_EQ_INT(FWT_BOOTLOADER_OK_COUNTDOWN, update.countdown);
    CHECK(strstr(net.sent, "Bootloader file OK, flashing!\r\n") != NULL);

    setup(false);
    make_http(&s, &hal, &acc);
    post_flash(&s, "BOOTWARE", image_buf, len);
    CHECK_EQ_INT(FW_UPDATE_NONE, update.action);
    CHECK_EQ_INT(0, update.countdown);
    CHECK(strstr(net.sent, "This firmware cannot install bootloader updates.") != NULL);
    CHECK_EQ_INT(0xff, chip.mem[FW_IMAGE_STAGING_BASE]);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
}

static void test_nothing_below_the_staging_window_is_touched(void)
{
    static struct http_server s;
    struct http_hal hal;
    struct http_accounts acc;
    size_t len;
    static uint8_t before[0x180000];

    setup(false);
    for (size_t i = 0; i < sizeof before; ++i)
        chip.mem[i] = (uint8_t)(i * 7 + 1);
    memcpy(before, chip.mem, sizeof before);
    make_http(&s, &hal, &acc);
    len = make_image(image_buf, 0x1234, 0x23, false);
    post_flash(&s, "FIRMWARE", image_buf, len);
    CHECK(memcmp(before, chip.mem, sizeof before) == 0);
}

static void test_cut_off_upload_keeps_the_partial_staging_and_protects_again(void)
{
    static struct http_server s;
    struct http_hal hal;
    struct http_accounts acc;
    struct http_conn *c;
    size_t len;

    setup(false);
    make_http(&s, &hal, &acc);
    len = make_image(image_buf, 0x1234, 0x23, false);
    c = http_server_on_accept(&s, 1);
    {
        static const char head[] = "POST /flash HTTP/1.0\r\nContent-Type: multipart/form-data; boundary=B\r\n\r\n--B\r\n"
                                   "Content-Disposition: form-data; name=\"FIRMWARE\"\r\n\r\n";
        feed(&s, c, head, sizeof head - 1);
    }
    feed(&s, c, image_buf, 100);
    http_server_on_close(&s, c);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
    CHECK_EQ_INT(image_buf[5], chip.mem[FW_IMAGE_STAGING_BASE + 5]);   /* closing a cut-off upload does not erase the header */
    CHECK_EQ_INT(FW_UPDATE_NONE, update.action);
    (void)len;
}

static void test_watchdog_is_fed_during_erase_and_every_500_bytes(void)
{
    static uint8_t block[1200];

    setup(false);
    fw_staging_begin(&staging);
    CHECK_EQ_INT(FW_STAGING_BLOCKS, chip.kicks);
    fw_staging_write(&staging, 0, block, sizeof block);
    CHECK_EQ_INT(FW_STAGING_BLOCKS + 2, chip.kicks);
}

static void test_flash_timeout_fails_the_upload_without_arming(void)
{
    static uint8_t block[64];

    setup(false);
    chip.stuck_busy = true;
    flash.max_polls = 3;
    fw_staging_begin(&staging);
    CHECK(staging.failed);
    CHECK(!fw_staging_validate(&staging, 100, false));
    CHECK_EQ_INT(FW_UPDATE_NONE, update.action);
    fw_staging_write(&staging, 0, block, sizeof block);
    CHECK_EQ_INT(0, (int)staging.written);   /* no programming on a failed chip */
    chip.stuck_busy = false;
    fw_staging_begin(&staging);              /* the next upload starts clean */
    CHECK(!staging.failed);
}

static void test_write_stays_inside_the_window(void)
{
    static uint8_t block[16];

    setup(false);
    fw_staging_write(&staging, FW_IMAGE_STAGING_SIZE - 8, block, 16);
    CHECK(staging.failed);
    CHECK_EQ_INT(0, chip.log_len);
}

/* ---- HID path ---- */

static bool hid_send(void *ctx, const uint8_t report[HID_CMD_REPORT_LEN])
{
    (void)ctx;
    (void)report;
    return true;
}

static void test_hid_firmware_upload_arms_and_stages(void)
{
    static struct hid_cmd hid;
    struct hid_cmd_hal hal;
    uint8_t rep[HID_CMD_REPORT_LEN];
    size_t len, first, off;

    setup(false);
    memset(&hal, 0, sizeof hal);
    hal.send_report = hid_send;
    fw_staging_fill_hid(&staging, &hal);
    hid_cmd_init(&hid, &hal);
    len = make_image(image_buf, 600, 0x23, false);
    first = len < HID_CMD_FIRST_PAYLOAD ? len : HID_CMD_FIRST_PAYLOAD;
    memset(rep, 0, sizeof rep);
    rep[0] = HID_CMD_MAGIC0; rep[1] = HID_CMD_MAGIC1; rep[2] = HID_CMD_FIRMWARE_UPLOAD; rep[3] = (uint8_t)~HID_CMD_FIRMWARE_UPLOAD;
    rep[4] = (uint8_t)len; rep[5] = (uint8_t)(len >> 8);
    memcpy(rep + HID_CMD_HEADER_LEN, image_buf, first);
    hid_cmd_on_out_report(&hid, rep);
    hid_cmd_poll(&hid);
    for (off = first; off < len; off += HID_CMD_REPORT_LEN) {
        size_t n = len - off < HID_CMD_REPORT_LEN ? len - off : HID_CMD_REPORT_LEN;
        memset(rep, 0, sizeof rep);
        memcpy(rep, image_buf + off, n);
        hid_cmd_on_out_report(&hid, rep);
        hid_cmd_poll(&hid);
    }
    CHECK(memcmp(chip.mem + FW_IMAGE_STAGING_BASE, image_buf, len) == 0);
    CHECK_EQ_INT(FW_UPDATE_APPLICATION, update.action);
    CHECK_EQ_INT(4, update.countdown);
    CHECK_EQ_STR("S 00", chip.log[0]);
    CHECK_EQ_STR("E64 180000", chip.log[1]);
    flush_run();
    CHECK_EQ_STR("W", chip.log[chip.log_len - 2]);
    CHECK_EQ_STR("S 1c", chip.log[chip.log_len - 1]);
}

/* A corrupt image is refused on the HID path with the header erase of v2.95; a bootloader image is not armed on the port. */
static void test_hid_refusals_erase_the_header(void)
{
    static struct hid_cmd hid;
    struct hid_cmd_hal hal;
    uint8_t rep[HID_CMD_REPORT_LEN];
    size_t len;

    setup(false);
    memset(&hal, 0, sizeof hal);
    hal.send_report = hid_send;
    fw_staging_fill_hid(&staging, &hal);
    hid_cmd_init(&hid, &hal);
    len = make_image(image_buf, 20, 0x24, false);   /* bootloader type, refused by the port */
    memset(rep, 0, sizeof rep);
    rep[0] = HID_CMD_MAGIC0; rep[1] = HID_CMD_MAGIC1; rep[2] = HID_CMD_FIRMWARE_UPLOAD; rep[3] = (uint8_t)~HID_CMD_FIRMWARE_UPLOAD;
    rep[4] = (uint8_t)len;
    memcpy(rep + HID_CMD_HEADER_LEN, image_buf, len);
    hid_cmd_on_out_report(&hid, rep);
    hid_cmd_poll(&hid);
    CHECK_EQ_INT(FW_UPDATE_NONE, update.action);
    CHECK_EQ_INT(0xff, chip.mem[FW_IMAGE_STAGING_BASE]);
    CHECK_EQ_INT(0xff, chip.mem[FW_IMAGE_STAGING_BASE + 12]);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
}

int main(void)
{
    RUN(test_application_upload_flash_command_order);
    RUN(test_corrupt_upload_erases_the_header);
    RUN(test_bootloader_upload_armed_only_when_allowed);
    RUN(test_nothing_below_the_staging_window_is_touched);
    RUN(test_cut_off_upload_keeps_the_partial_staging_and_protects_again);
    RUN(test_watchdog_is_fed_during_erase_and_every_500_bytes);
    RUN(test_flash_timeout_fails_the_upload_without_arming);
    RUN(test_write_stays_inside_the_window);
    RUN(test_hid_firmware_upload_arms_and_stages);
    RUN(test_hid_refusals_erase_the_header);
    return test_report("staging_flash");
}
