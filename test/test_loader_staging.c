/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Serial-flash staging of the bootloader loader, against the fake flash chip, and end to end with
 * the XMODEM receiver. */
#include "test.h"
#include "fake_flash_chip.h"
#include "bootloader/loader_staging.h"
#include "bootloader/xmodem_rx.h"
#include "util/crc.h"

static struct spi_flash flash;
static struct loader_staging st;
static uint8_t below_staging[LOADER_STAGING_BASE];   /* what the identity/settings/profile area held before the run */

static void fresh_chip(uint16_t id)
{
    chip_reset();
    chip.id = id;
    for (uint32_t i = 0; i < LOADER_STAGING_BASE; ++i)
        chip.mem[i] = (uint8_t)(i * 13u + 5u);
    for (uint32_t i = LOADER_STAGING_BASE; i < FLASH_BYTES; ++i)
        chip.mem[i] = 0x5a;   /* an old staged image */
    memcpy(below_staging, chip.mem, sizeof below_staging);
    spi_flash_construct(&flash, &chip_hal);
    flash.max_polls = 100;
}

static uint32_t not_erased(uint32_t from, uint32_t len)
{
    uint32_t n = 0;
    for (uint32_t i = from; i < from + len; ++i)
        n += chip.mem[i] != 0xff;
    return n;
}

static bool settings_untouched(void) { return memcmp(below_staging, chip.mem, sizeof below_staging) == 0; }

/* A container file: 16-byte big-endian header + payload. */
static uint8_t file[0x80000];

static uint32_t make_file(uint32_t payload_len, uint8_t type)
{
    uint32_t total = payload_len + LOADER_HEADER_SIZE;
    for (uint32_t i = 0; i < payload_len; ++i)
        file[LOADER_HEADER_SIZE + i] = (uint8_t)(i ^ (i >> 7));
    uint32_t crc = crc32_update(0, &file[LOADER_HEADER_SIZE], payload_len);
    const uint32_t words[3] = {total, crc, 1556951547u};
    for (unsigned w = 0; w < 3; ++w)
        for (unsigned b = 0; b < 4; ++b)
            file[w * 4 + b] = (uint8_t)(words[w] >> (24 - 8 * b));
    file[12] = type;
    file[13] = 0;
    file[14] = 0;
    file[15] = 0;
    return total;
}

/* Deliver `len` bytes of `file` in blocks of `block` bytes, padded with 0x1a like an XMODEM sender. */
static uint32_t deliver(uint32_t len, uint32_t block)
{
    static uint8_t buf[1024];
    uint32_t sent = 0;
    while (sent < len) {
        uint32_t n = len - sent < block ? len - sent : block;
        memset(buf, 0x1a, block);
        memcpy(buf, &file[sent], n);
        if (!loader_staging_block(&st, sent, buf, block))
            break;
        sent += block;
    }
    return sent;
}

static void begin_identifies_unprotects_and_erases(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    struct loader_verdict v = loader_staging_begin(&st, &flash);
    CHECK_EQ_INT(LOADER_OK, v.result);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_NONE, chip.status);
    CHECK_EQ_INT(8, chip.erases);
    CHECK_EQ_INT(0, not_erased(LOADER_STAGING_BASE, LOADER_STAGING_SIZE));
    CHECK(settings_untouched());
}

static void unknown_flash_touches_nothing(void)
{
    const uint16_t ids[] = {0x0000, 0xffff, 0xbf4a, 0xef14};
    for (unsigned i = 0; i < sizeof ids / sizeof ids[0]; ++i) {
        fresh_chip(ids[i]);
        struct loader_verdict v = loader_staging_begin(&st, &flash);
        CHECK_EQ_INT(LOADER_FLASH_UNKNOWN, v.result);
        CHECK_EQ_INT(ids[i], v.a);
        CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
        CHECK_EQ_INT(0, chip.erases);
        CHECK(!st.unprotected);
        v = loader_staging_finish(&st, false, 0);   /* the loader always calls finish: it must not erase either */
        CHECK_EQ_INT(LOADER_FLASH_UNKNOWN, v.result);
        CHECK_EQ_INT(0, chip.erases);
        CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
        CHECK_EQ_INT(0x5a, chip.mem[LOADER_STAGING_BASE]);
    }
}

/* The guard must not rely on the chip's own protection: a chip found unprotected is not erased either. */
static void unknown_unprotected_flash_touches_nothing(void)
{
    fresh_chip(0xef14);
    chip.status = SPI_FLASH_PROTECT_NONE;
    struct loader_verdict v = loader_staging_begin(&st, &flash);
    CHECK_EQ_INT(LOADER_FLASH_UNKNOWN, v.result);
    v = loader_staging_finish(&st, false, 0);
    CHECK_EQ_INT(LOADER_FLASH_UNKNOWN, v.result);
    CHECK_EQ_INT(0, chip.erases);
    CHECK_EQ_INT(0, chip.programs);
    CHECK_EQ_INT(0x5a, chip.mem[LOADER_STAGING_BASE]);
    CHECK(settings_untouched());
}

static void all_accepted_ids(void)
{
    const uint16_t ids[] = {SPI_FLASH_ID_SST25VF016B, SPI_FLASH_ID_SST25VF040B, SPI_FLASH_ID_SST25VF080B, SPI_FLASH_ID_SPANSION};
    for (unsigned i = 0; i < sizeof ids / sizeof ids[0]; ++i) {
        fresh_chip(ids[i]);
        CHECK_EQ_INT(LOADER_OK, loader_staging_begin(&st, &flash).result);
    }
}

static void busy_chip_times_out_and_is_protected_again(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    chip.busy_forever = true;
    struct loader_verdict v = loader_staging_begin(&st, &flash);
    CHECK_EQ_INT(LOADER_FLASH_TIMEOUT, v.result);
    CHECK_EQ_INT(LOADER_STAGING_BASE, v.a);
    chip.busy_forever = false;
    v = loader_staging_finish(&st, false, 0);
    CHECK_EQ_INT(LOADER_FLASH_TIMEOUT, v.result);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
    CHECK(settings_untouched());
}

static void good_file_is_accepted(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    uint32_t total = make_file(5000, LOADER_TYPE_APPLICATION);
    CHECK_EQ_INT(LOADER_OK, loader_staging_begin(&st, &flash).result);
    uint32_t received = deliver(total, 128);
    CHECK_EQ_INT(5120, received);
    struct loader_verdict v = loader_staging_finish(&st, true, received);
    CHECK_EQ_INT(LOADER_OK, v.result);
    CHECK_EQ_INT(total, v.a);
    CHECK(memcmp(&chip.mem[LOADER_STAGING_BASE], file, total) == 0);
    CHECK_EQ_INT(0x1a, chip.mem[LOADER_STAGING_BASE + total]);   /* the sender's padding stays, the header length bounds the image */
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
    CHECK(settings_untouched());
}

static void good_file_in_1k_blocks(void)
{
    fresh_chip(SPI_FLASH_ID_SPANSION);
    uint32_t total = make_file(361240, LOADER_TYPE_APPLICATION);   /* the size of the port image */
    CHECK_EQ_INT(LOADER_OK, loader_staging_begin(&st, &flash).result);
    uint32_t received = deliver(total, 1024);
    CHECK_EQ_INT(LOADER_OK, loader_staging_finish(&st, true, received).result);
    CHECK(settings_untouched());
}

static void rejected(enum loader_result expected, bool transfer_ok, uint32_t received)
{
    struct loader_verdict v = loader_staging_finish(&st, transfer_ok, received);
    CHECK_EQ_INT(expected, v.result);
    CHECK_EQ_INT(0, not_erased(LOADER_STAGING_BASE, SPI_FLASH_SECTOR_SIZE));   /* header sector erased after a rejection */
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
    CHECK(settings_untouched());
}

static void wrong_type_is_rejected(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    uint32_t total = make_file(1000, 0x24);   /* a bootloader file */
    loader_staging_begin(&st, &flash);
    uint32_t received = deliver(total, 128);
    struct loader_verdict v = loader_staging_finish(&st, true, received);
    CHECK_EQ_INT(LOADER_WRONG_TYPE, v.result);
    CHECK_EQ_INT(0x24, v.a);

    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    total = make_file(1000, LOADER_TYPE_APPLICATION);
    file[13] = 1;
    loader_staging_begin(&st, &flash);
    received = deliver(total, 128);
    rejected(LOADER_WRONG_TYPE, true, received);
}

static void crc_mismatch_is_rejected(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    uint32_t total = make_file(3000, LOADER_TYPE_APPLICATION);
    file[LOADER_HEADER_SIZE + 2999] ^= 0x01;
    loader_staging_begin(&st, &flash);
    rejected(LOADER_CRC_MISMATCH, true, deliver(total, 128));
}

static void header_longer_than_transfer_is_rejected(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    uint32_t total = make_file(3000, LOADER_TYPE_APPLICATION);
    loader_staging_begin(&st, &flash);
    uint32_t received = deliver(2048, 128);   /* the sender stopped early but sent EOT */
    struct loader_verdict v = loader_staging_finish(&st, true, received);
    CHECK_EQ_INT(LOADER_LENGTH, v.result);
    CHECK_EQ_INT(total, v.a);
    CHECK_EQ_INT(2048, v.b);
}

static void header_only_is_no_data(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    make_file(0, LOADER_TYPE_APPLICATION);
    loader_staging_begin(&st, &flash);
    rejected(LOADER_NO_DATA, true, deliver(16, 128));
}

static void nothing_received_is_no_data(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    loader_staging_begin(&st, &flash);
    rejected(LOADER_NO_DATA, true, 0);
}

static void failed_transfer_is_rejected(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    (void)make_file(3000, LOADER_TYPE_APPLICATION);
    loader_staging_begin(&st, &flash);
    rejected(LOADER_TRANSFER_FAILED, false, deliver(1024, 128));
}

static void too_large_is_refused_by_the_sink(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    loader_staging_begin(&st, &flash);
    memset(file, 0, 1024);
    CHECK(loader_staging_block(&st, LOADER_STAGING_SIZE - 1024, file, 1024));
    CHECK(!loader_staging_block(&st, LOADER_STAGING_SIZE, file, 128));
    CHECK(!loader_staging_block(&st, 0xfffffff0u, file, 128));   /* offset + len wraps */
    rejected(LOADER_TOO_LARGE, false, LOADER_STAGING_SIZE);
}

static void verify_failure_is_refused(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    uint32_t total = make_file(3000, LOADER_TYPE_APPLICATION);
    loader_staging_begin(&st, &flash);
    chip.stuck = true;
    chip.stuck_addr = LOADER_STAGING_BASE + 300;
    uint32_t received = deliver(total, 128);
    CHECK_EQ_INT(256, received);
    chip.stuck = false;
    struct loader_verdict v = loader_staging_finish(&st, false, received);
    CHECK_EQ_INT(LOADER_VERIFY_FAILED, v.result);
    CHECK_EQ_INT(LOADER_STAGING_BASE + 300, v.a);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
}

static void block_without_begin_is_refused(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    memset(&st, 0, sizeof st);
    st.flash = &flash;
    memset(file, 0, 128);
    CHECK(!loader_staging_block(&st, 0, file, 128));
    CHECK_EQ_INT(0, chip.programs);
}

/* Receiver and staging together, as the loader wires them. */
static void xmodem_end_to_end(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    uint32_t total = make_file(10000, LOADER_TYPE_APPLICATION);
    CHECK_EQ_INT(LOADER_OK, loader_staging_begin(&st, &flash).result);
    struct xm_rx rx;
    struct xm_rx_out out;
    struct xm_rx_sink sink = {&st, loader_staging_block};
    uint32_t now = 0;
    xm_rx_start(&rx, &sink, now, &out);
    static uint8_t frame[1029];
    uint8_t number = 1;
    for (uint32_t off = 0; off < total; off += 1024, ++number) {
        frame[0] = XM_STX;
        frame[1] = number;
        frame[2] = (uint8_t)(255 - number);
        memset(&frame[3], 0x1a, 1024);
        memcpy(&frame[3], &file[off], total - off < 1024 ? total - off : 1024);
        uint16_t crc = crc16_xmodem(&frame[3], 1024);
        frame[1027] = (uint8_t)(crc >> 8);
        frame[1028] = (uint8_t)crc;
        for (unsigned i = 0; i < sizeof frame; ++i)
            xm_rx_byte(&rx, frame[i], ++now, &out);
        CHECK_EQ_INT(XM_ACK, out.bytes[0]);
    }
    xm_rx_byte(&rx, XM_EOT, ++now, &out);
    CHECK_EQ_INT(XM_RX_DONE, rx.status);
    struct loader_verdict v = loader_staging_finish(&st, rx.status == XM_RX_DONE, xm_rx_received(&rx));
    CHECK_EQ_INT(LOADER_OK, v.result);
    CHECK(settings_untouched());
}

static void check_valid_and_invalid_staged(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    uint32_t total = make_file(4096, LOADER_TYPE_APPLICATION);
    memcpy(&chip.mem[LOADER_STAGING_BASE], file, total);
    uint32_t expected_crc = crc32_update(0, &file[LOADER_HEADER_SIZE], 4096);
    struct loader_verdict v = loader_staging_check(&flash);
    CHECK_EQ_INT(LOADER_OK, v.result);
    CHECK_EQ_INT(total, v.a);
    CHECK_EQ_INT(expected_crc, v.b);
    CHECK_EQ_INT(0, chip.erases);
    CHECK_EQ_INT(0, chip.programs);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);

    /* Unknown flash ID: refused without touching anything */
    chip.id = 0xef14;
    v = loader_staging_check(&flash);
    CHECK_EQ_INT(LOADER_FLASH_UNKNOWN, v.result);
    CHECK_EQ_INT(0xef14, v.a);
    CHECK_EQ_INT(0, chip.erases);

    /* Wrong type */
    chip.id = SPI_FLASH_ID_SST25VF016B;
    chip.mem[LOADER_STAGING_BASE + 12] = 0x24;
    v = loader_staging_check(&flash);
    CHECK_EQ_INT(LOADER_WRONG_TYPE, v.result);

    /* Header length larger than staging area */
    total = make_file(4096, LOADER_TYPE_APPLICATION);
    memcpy(&chip.mem[LOADER_STAGING_BASE], file, total);
    chip.mem[LOADER_STAGING_BASE] = 0x00;
    chip.mem[LOADER_STAGING_BASE + 1] = 0x09;
    chip.mem[LOADER_STAGING_BASE + 2] = 0x00;
    chip.mem[LOADER_STAGING_BASE + 3] = 0x00;
    v = loader_staging_check(&flash);
    CHECK_EQ_INT(LOADER_TOO_LARGE, v.result);
    CHECK_EQ_INT(0x90000, v.a);
    CHECK_EQ_INT(LOADER_STAGING_SIZE, v.b);

    /* CRC mismatch */
    total = make_file(4096, LOADER_TYPE_APPLICATION);
    memcpy(&chip.mem[LOADER_STAGING_BASE], file, total);
    chip.mem[LOADER_STAGING_BASE + LOADER_HEADER_SIZE + 5] ^= 1;
    v = loader_staging_check(&flash);
    CHECK_EQ_INT(LOADER_CRC_MISMATCH, v.result);
    CHECK_EQ_INT(0, chip.erases);
    CHECK(settings_untouched());
}

static void retire_erases_header_and_reprotects(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    uint32_t total = make_file(4096, LOADER_TYPE_APPLICATION);
    memcpy(&chip.mem[LOADER_STAGING_BASE], file, total);
    CHECK(spi_flash_init(&flash));
    struct loader_verdict v = loader_staging_retire(&flash);
    CHECK_EQ_INT(LOADER_OK, v.result);
    CHECK_EQ_INT(1, chip.erases);
    CHECK_EQ_INT(0, not_erased(LOADER_STAGING_BASE, 0x1000));
    CHECK(chip.mem[LOADER_STAGING_BASE + 0x1000] == file[0x1000]);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
    CHECK(settings_untouched());

    /* Write-protect refusal: nothing erased, chip stays protected */
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    memcpy(&chip.mem[LOADER_STAGING_BASE], file, total);
    chip.wp = true;
    CHECK(spi_flash_init(&flash));
    v = loader_staging_retire(&flash);
    CHECK_EQ_INT(LOADER_VERIFY_FAILED, v.result);
    CHECK_EQ_INT(0, chip.erases);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
    CHECK(memcmp(&chip.mem[LOADER_STAGING_BASE], file, 16) == 0);

    /* Standalone retire with unknown flash ID: nothing erased or changed */
    fresh_chip(0xef14);
    memcpy(&chip.mem[LOADER_STAGING_BASE], file, total);
    v = loader_staging_retire(&flash);
    CHECK_EQ_INT(LOADER_FLASH_UNKNOWN, v.result);
    CHECK_EQ_INT(0xef14, v.a);
    CHECK_EQ_INT(0, chip.erases);
    CHECK_EQ_INT(SPI_FLASH_PROTECT_ALL, chip.status);
    CHECK(memcmp(&chip.mem[LOADER_STAGING_BASE], file, 16) == 0);
}

static void staging_present_checks_header_only(void)
{
    fresh_chip(SPI_FLASH_ID_SST25VF016B);
    CHECK(!loader_staging_present(&flash));   /* blank / retired 0xff header */

    uint32_t total = make_file(4096, LOADER_TYPE_APPLICATION);
    memcpy(&chip.mem[LOADER_STAGING_BASE], file, total);
    CHECK(loader_staging_present(&flash));

    /* Wrong type */
    chip.mem[LOADER_STAGING_BASE + 12] = 0x24;
    CHECK(!loader_staging_present(&flash));

    /* Unknown flash ID */
    chip.mem[LOADER_STAGING_BASE + 12] = LOADER_TYPE_APPLICATION;
    chip.id = 0xef14;
    CHECK(!loader_staging_present(&flash));
    CHECK_EQ_INT(0, chip.erases);
    CHECK_EQ_INT(0, chip.programs);
}

int main(void)
{
    RUN(begin_identifies_unprotects_and_erases);
    RUN(unknown_flash_touches_nothing);
    RUN(unknown_unprotected_flash_touches_nothing);
    RUN(all_accepted_ids);
    RUN(busy_chip_times_out_and_is_protected_again);
    RUN(good_file_is_accepted);
    RUN(good_file_in_1k_blocks);
    RUN(wrong_type_is_rejected);
    RUN(crc_mismatch_is_rejected);
    RUN(header_longer_than_transfer_is_rejected);
    RUN(header_only_is_no_data);
    RUN(nothing_received_is_no_data);
    RUN(failed_transfer_is_rejected);
    RUN(too_large_is_refused_by_the_sink);
    RUN(verify_failure_is_refused);
    RUN(block_without_begin_is_refused);
    RUN(xmodem_end_to_end);
    RUN(check_valid_and_invalid_staged);
    RUN(retire_erases_header_and_reprotects);
    RUN(staging_present_checks_header_only);
    return test_report("loader_staging");
}
