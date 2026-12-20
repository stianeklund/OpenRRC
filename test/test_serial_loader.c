/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Console flow of the serial loader with a scripted terminal and a reactive XMODEM sender
 * on one side and the fake flash chip on the other. */
#include "test.h"
#include "fake_flash_chip.h"
#include "bootloader/serial_loader.h"
#include "util/crc.h"

enum { LOG_MAX = 1 << 20 };

/* What the unit transmitted, and a sender that answers it. */
static struct term {
    uint32_t now;
    char log[LOG_MAX];
    size_t nlog;
    uint8_t queue[4096];
    size_t head, tail;
    /* sender */
    bool sender;              /* answers 'C'/ACK/NAK with blocks of `file` */
    const uint8_t *file;
    uint32_t file_len;
    uint32_t block;           /* 128 or 1024 */
    uint32_t next;            /* offset of the block in flight */
    uint8_t number;
    bool started, eot_sent;
    bool cancel_after_first;  /* answer the first ACK with CAN CAN */
    size_t first_c;           /* log position of the first 'C' the receiver sent */
} term;

static void enqueue(uint8_t b) { term.queue[term.tail++ % sizeof term.queue] = b; }

static void send_block(void)
{
    if (term.next >= term.file_len) {
        enqueue(XM_EOT);
        term.eot_sent = true;
        return;
    }
    static uint8_t data[1024];
    memset(data, 0x1a, term.block);
    uint32_t n = term.file_len - term.next < term.block ? term.file_len - term.next : term.block;
    memcpy(data, term.file + term.next, n);
    enqueue(term.block == 1024 ? XM_STX : XM_SOH);
    enqueue(term.number);
    enqueue((uint8_t)(255 - term.number));
    for (uint32_t i = 0; i < term.block; ++i)
        enqueue(data[i]);
    uint16_t crc = crc16_xmodem(data, term.block);
    enqueue((uint8_t)(crc >> 8));
    enqueue((uint8_t)crc);
}

static void t_put(void *ctx, uint8_t b)
{
    (void)ctx;
    if (term.nlog < LOG_MAX - 1)
        term.log[term.nlog++] = (char)b;
    if (!term.sender || term.eot_sent)
        return;
    if (b == XM_CRC_REQUEST && !term.started) {
        term.first_c = term.nlog - 1;
        term.started = true;
        term.number = 1;
        term.next = 0;
        send_block();
    } else if (b == XM_ACK && term.started) {
        if (term.cancel_after_first) {
            enqueue(XM_CAN);
            enqueue(XM_CAN);
            term.eot_sent = true;
            return;
        }
        term.next += term.block;
        term.number = (uint8_t)(term.number + 1);
        send_block();
    } else if (b == XM_NAK && term.started) {
        send_block();
    }
}

static int t_get(void *ctx)
{
    (void)ctx;
    term.now += 1;
    if (term.head == term.tail)
        return -1;
    return term.queue[term.head++ % sizeof term.queue];
}

static uint32_t t_now(void *ctx)
{
    (void)ctx;
    return term.now;
}

static const struct serial_loader_io io = {NULL, t_put, t_get, t_now};
static struct spi_flash flash;
static uint8_t file[400000];

static void reset_all(uint16_t id)
{
    memset(&term, 0, sizeof term);
    term.now = 5;
    chip_reset();
    chip.id = id;
    memset(chip.mem, 0x33, LOADER_STAGING_BASE);
    spi_flash_construct(&flash, &chip_hal);
    flash.max_polls = 100;
}

static bool logged(const char *text)
{
    term.log[term.nlog] = '\0';
    return strstr(term.log, text) != NULL;
}

static uint32_t make_file(uint32_t payload_len, uint8_t type)
{
    uint32_t total = payload_len + 16;
    for (uint32_t i = 0; i < payload_len; ++i)
        file[16 + i] = (uint8_t)(i * 31u + 7u);
    uint32_t crc = crc32_update(0, &file[16], payload_len);
    const uint32_t w[3] = {total, crc, 0};
    for (unsigned k = 0; k < 3; ++k)
        for (unsigned b = 0; b < 4; ++b)
            file[k * 4 + b] = (uint8_t)(w[k] >> (24 - 8 * b));
    file[12] = type;
    file[13] = file[14] = file[15] = 0;
    return total;
}

static bool settings_untouched(void)
{
    for (uint32_t i = 0; i < LOADER_STAGING_BASE; ++i)
        if (chip.mem[i] != 0x33)
            return false;
    return true;
}

static void banner_shows_version_and_missing_app(void)
{
    reset_all(SPI_FLASH_ID_SST25VF016B);
    serial_loader_banner(&io, 0x0200, true);
    CHECK(logged("bootloader 2.0"));
    CHECK(!logged("No valid application"));
    reset_all(SPI_FLASH_ID_SST25VF016B);
    serial_loader_banner(&io, 0x010e, false);
    CHECK(logged("bootloader 1.14"));
    CHECK(logged("No valid application"));
}

static void window_takes_capital_x_only(void)
{
    reset_all(SPI_FLASH_ID_SST25VF016B);
    enqueue('x');
    enqueue('a');
    enqueue('X');
    CHECK(serial_loader_wait_for_key(&io, 3000));
    CHECK(logged("Press capital x"));
    CHECK(term.now < 100);
}

static void window_times_out(void)
{
    reset_all(SPI_FLASH_ID_SST25VF016B);
    enqueue('x');
    uint32_t t0 = term.now;
    CHECK(!serial_loader_wait_for_key(&io, 3000));
    CHECK(term.now - t0 >= 3000);
    CHECK(term.now - t0 < 3100);
}

static void window_survives_clock_wrap(void)
{
    reset_all(SPI_FLASH_ID_SST25VF016B);
    term.now = 0xffffff00u;
    CHECK(!serial_loader_wait_for_key(&io, 1000));
    CHECK(term.now > 0x200 && term.now < 0x400);
}

static void transfer(uint32_t block, uint16_t id, uint32_t payload)
{
    reset_all(id);
    term.sender = true;
    term.block = block;
    term.file = file;
    term.file_len = make_file(payload, 0x23);
    struct serial_loader_result r = serial_loader_run(&io, &flash);
    CHECK_EQ_INT(XM_RX_DONE, r.transfer);
    CHECK_EQ_INT(LOADER_OK, r.verdict.result);
    CHECK_EQ_INT(term.file_len, r.verdict.a);
    CHECK(memcmp(&chip.mem[LOADER_STAGING_BASE], file, term.file_len) == 0);
    CHECK(logged("OK"));
    CHECK(logged("; staged **"));
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
    CHECK(settings_untouched());
}

static void complete_transfer_128(void) { transfer(128, SPI_FLASH_ID_SST25VF016B, 20000); }
static void complete_transfer_1k(void) { transfer(1024, SPI_FLASH_ID_SPANSION, 361240); }

/* No capital C between the start of the run and the receiver's own first 'C': senders start on the first one they see. */
static void prompt_has_no_capital_c(void)
{
    reset_all(SPI_FLASH_ID_SST25VF016B);
    term.sender = true;
    term.block = 128;
    term.file = file;
    term.file_len = make_file(100, 0x23);
    serial_loader_run(&io, &flash);
    /* The first 'C' the sender sees must be the receiver's own, right after the complete prompt line, not a letter inside text. */
    static const char prompt_end[] = "esc cancels **\r\n";
    const size_t n = sizeof prompt_end - 1;
    CHECK(term.first_c >= n);
    CHECK(term.first_c >= n && memcmp(&term.log[term.first_c - n], prompt_end, n) == 0);
    for (size_t i = 0; i < term.first_c; ++i)
        if (term.log[i] == XM_ACK || term.log[i] == XM_NAK) {
            CHECK_EQ_INT(-1, (long long)i);
            break;
        }
}

static void rejected_file_is_reported(void)
{
    reset_all(SPI_FLASH_ID_SST25VF016B);
    term.sender = true;
    term.block = 128;
    term.file = file;
    term.file_len = make_file(5000, 0x24);
    struct serial_loader_result r = serial_loader_run(&io, &flash);
    CHECK_EQ_INT(XM_RX_DONE, r.transfer);
    CHECK_EQ_INT(LOADER_WRONG_TYPE, r.verdict.result);
    CHECK(logged("wrong type"));
    CHECK_EQ_INT(0xff, chip.mem[LOADER_STAGING_BASE]);
    CHECK(settings_untouched());
}

static void sender_cancel_is_reported(void)
{
    reset_all(SPI_FLASH_ID_SST25VF016B);
    term.sender = true;
    term.cancel_after_first = true;
    term.block = 128;
    term.file = file;
    term.file_len = make_file(5000, 0x23);
    struct serial_loader_result r = serial_loader_run(&io, &flash);
    CHECK_EQ_INT(XM_RX_CANCELLED_REMOTE, r.transfer);
    CHECK_EQ_INT(LOADER_TRANSFER_FAILED, r.verdict.result);
    CHECK(logged("cancelled by sender"));
    CHECK_EQ_INT(0xff, chip.mem[LOADER_STAGING_BASE]);
}

static void escape_leaves_the_loader(void)
{
    reset_all(SPI_FLASH_ID_SST25VF016B);
    enqueue(XM_ESC);
    struct serial_loader_result r = serial_loader_run(&io, &flash);
    CHECK_EQ_INT(XM_RX_CANCELLED_LOCAL, r.transfer);
    CHECK_EQ_INT(LOADER_TRANSFER_FAILED, r.verdict.result);
    CHECK(logged("cancelled"));
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
}

static void no_sender_times_out(void)
{
    reset_all(SPI_FLASH_ID_SST25VF016B);
    struct serial_loader_result r = serial_loader_run(&io, &flash);
    CHECK_EQ_INT(XM_RX_TIMEOUT, r.transfer);
    CHECK(logged("timeout"));
    CHECK(term.now >= XM_START_INTERVAL_MS * XM_START_TRIES);
}

static void unknown_flash_is_refused_before_xmodem(void)
{
    reset_all(0x1234);
    struct serial_loader_result r = serial_loader_run(&io, &flash);
    CHECK_EQ_INT(LOADER_FLASH_UNKNOWN, r.verdict.result);
    CHECK_EQ_INT(XM_RX_RUNNING, r.transfer);
    CHECK(logged("unknown flash"));
    CHECK(logged("1234"));
    CHECK(!logged("send the file"));
    CHECK_EQ_INT(0, chip.erases);
}

static void confirm_install_takes_capital_y_only(void)
{
    reset_all(SPI_FLASH_ID_SST25VF016B);
    enqueue('y');
    enqueue('n');
    enqueue('Y');
    CHECK(serial_loader_confirm_install(&io, SERIAL_LOADER_CONFIRM_MS));
    CHECK(logged("Press capital Y"));
    CHECK(!logged("skipped"));

    reset_all(SPI_FLASH_ID_SST25VF016B);
    enqueue('y');
    uint32_t t0 = term.now;
    CHECK(!serial_loader_confirm_install(&io, 1000));
    CHECK(term.now - t0 >= 1000);
    CHECK(logged("Install skipped"));
}

static void install_messages_format_ok_and_error(void)
{
    reset_all(SPI_FLASH_ID_SST25VF016B);
    serial_loader_install_start(&io, "armed update");
    const struct app_install_verdict ok = {APP_INSTALL_OK, 4096, 0x12345678u};
    serial_loader_install_result(&io, &ok);
    CHECK(logged("Installing (armed update)"));
    CHECK(logged("Install: OK, 4096 bytes, crc 0x12345678"));

    reset_all(SPI_FLASH_ID_SST25VF016B);
    const struct app_install_verdict err = {APP_INSTALL_IAP_COPY, 0x3000u, 8u};
    serial_loader_install_result(&io, &err);
    CHECK(logged("Install: failed: iap copy failed 0x00003000 0x00000008"));
}

int main(void)
{
    RUN(banner_shows_version_and_missing_app);
    RUN(window_takes_capital_x_only);
    RUN(window_times_out);
    RUN(window_survives_clock_wrap);
    RUN(complete_transfer_128);
    RUN(complete_transfer_1k);
    RUN(prompt_has_no_capital_c);
    RUN(rejected_file_is_reported);
    RUN(sender_cancel_is_reported);
    RUN(escape_leaves_the_loader);
    RUN(no_sender_times_out);
    RUN(unknown_flash_is_refused_before_xmodem);
    RUN(confirm_install_takes_capital_y_only);
    RUN(install_messages_format_ok_and_error);
    return test_report("serial_loader");
}
