/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "serial_loader.h"

/* ---- text output (no libc formatting in the bootloader) ---- */

static void put_str(const struct serial_loader_io *io, const char *s)
{
    while (*s)
        io->put(io->ctx, (uint8_t)*s++);
}

static void put_dec(const struct serial_loader_io *io, uint32_t v)
{
    char digits[10];
    unsigned n = 0;
    do {
        digits[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0);
    while (n > 0)
        io->put(io->ctx, (uint8_t)digits[--n]);
}

static void put_hex(const struct serial_loader_io *io, uint32_t v)
{
    static const char hex[] = "0123456789abcdef";
    put_str(io, "0x");
    for (int shift = 28; shift >= 0; shift -= 4)
        io->put(io->ctx, (uint8_t)hex[(v >> shift) & 0xfu]);
}

static const char *verdict_text(enum loader_result r)
{
    switch (r) {
    case LOADER_OK: return "OK";
    case LOADER_FLASH_UNKNOWN: return "unknown flash id";
    case LOADER_FLASH_TIMEOUT: return "flash stayed busy";
    case LOADER_VERIFY_FAILED: return "flash verify failed";
    case LOADER_TOO_LARGE: return "file too large";
    case LOADER_TRANSFER_FAILED: return "transfer failed";
    case LOADER_NO_DATA: return "no data";
    case LOADER_WRONG_TYPE: return "wrong type";
    case LOADER_LENGTH: return "length exceeds transfer";
    case LOADER_CRC_MISMATCH: return "crc mismatch";
    }
    return "?";
}

static const char *transfer_text(enum xm_rx_status s)
{
    switch (s) {
    case XM_RX_RUNNING: return "not started";
    case XM_RX_DONE: return "complete";
    case XM_RX_CANCELLED_LOCAL: return "cancelled";
    case XM_RX_CANCELLED_REMOTE: return "cancelled by sender";
    case XM_RX_TIMEOUT: return "timeout";
    case XM_RX_ABORT_SEQUENCE: return "block sequence lost";
    case XM_RX_ABORT_ERRORS: return "too many errors";
    case XM_RX_ABORT_SINK: return "flash write refused";
    }
    return "?";
}

static const char *install_text(enum app_install_result r)
{
    switch (r) {
    case APP_INSTALL_OK: return "OK";
    case APP_INSTALL_STAGING_INVALID: return "staging invalid";
    case APP_INSTALL_TOO_LARGE: return "image too large";
    case APP_INSTALL_BAD_HEAD: return "invalid app header";
    case APP_INSTALL_IAP_PREPARE: return "iap prepare failed";
    case APP_INSTALL_IAP_ERASE: return "iap erase failed";
    case APP_INSTALL_IAP_COPY: return "iap copy failed";
    case APP_INSTALL_IAP_COMPARE: return "iap compare failed";
    case APP_INSTALL_VERIFY_CRC: return "flash crc mismatch";
    case APP_INSTALL_RETIRE_FAILED: return "staging retire failed";
    }
    return "?";
}

static void put_result(const struct serial_loader_io *io, const struct serial_loader_result *r)
{
    if (r->verdict.result == LOADER_OK) {
        put_str(io, "\r\n** Loader: OK, ");
        put_dec(io, r->verdict.a);
        put_str(io, " bytes, crc ");
        put_hex(io, r->verdict.b);
        put_str(io, "; staged **\r\n");
        return;
    }
    put_str(io, "\r\n** Loader: failed: ");
    put_str(io, verdict_text(r->verdict.result));
    put_str(io, " ");
    put_hex(io, r->verdict.a);
    put_str(io, " ");
    put_hex(io, r->verdict.b);
    put_str(io, " (xmodem: ");
    put_str(io, transfer_text(r->transfer));
    put_str(io, ") **\r\n");
}

static void send_out(const struct serial_loader_io *io, const struct xm_rx_out *out)
{
    for (uint8_t i = 0; i < out->len; ++i)
        io->put(io->ctx, out->bytes[i]);
}

/* ---- flow ---- */

void serial_loader_banner(const struct serial_loader_io *io, uint32_t version, bool app_valid)
{
    put_str(io, "\r\n** OpenRRC bootloader ");
    put_dec(io, (version >> 8) & 0xffu);
    put_str(io, ".");
    put_dec(io, version & 0xffu);
    put_str(io, " **\r\n");
    if (!app_valid)
        put_str(io, "** No valid application at 0x3000 **\r\n");
}

bool serial_loader_wait_for_key(const struct serial_loader_io *io, uint32_t window_ms)
{
    put_str(io, "** Press capital x for xmodem loader **\r\n");
    const uint32_t start = io->now_ms(io->ctx);
    while (io->now_ms(io->ctx) - start < window_ms) {
        if (io->get(io->ctx) == SERIAL_LOADER_KEY)
            return true;
    }
    return false;
}

struct serial_loader_result serial_loader_run(const struct serial_loader_io *io, struct spi_flash *flash)
{
    /* Nothing printed from here until the receiver's first 'C' may contain a capital C, ACK or NAK: senders react to them. */
    put_str(io, "** erasing staging 0x180000-0x1fffff **\r\n");
    struct loader_staging st;
    struct serial_loader_result r = {loader_staging_begin(&st, flash), XM_RX_RUNNING};
    if (r.verdict.result != LOADER_OK) {
        r.verdict = loader_staging_finish(&st, false, 0);
        put_result(io, &r);
        return r;
    }
    put_str(io, "** xmodem-crc or xmodem-1k: send the file now, esc cancels **\r\n");

    struct xm_rx rx;
    struct xm_rx_out out;
    const struct xm_rx_sink sink = {&st, loader_staging_block};
    xm_rx_start(&rx, &sink, io->now_ms(io->ctx), &out);
    send_out(io, &out);
    while (rx.status == XM_RX_RUNNING) {
        const int byte = io->get(io->ctx);
        const uint32_t now = io->now_ms(io->ctx);
        if (byte >= 0)
            xm_rx_byte(&rx, (uint8_t)byte, now, &out);
        else
            xm_rx_tick(&rx, now, &out);
        send_out(io, &out);
    }
    r.transfer = rx.status;
    r.verdict = loader_staging_finish(&st, rx.status == XM_RX_DONE, xm_rx_received(&rx));
    put_result(io, &r);
    return r;
}

bool serial_loader_confirm_install(const struct serial_loader_io *io, uint32_t window_ms)
{
    put_str(io, "** Press capital Y within 10 s to install **\r\n");
    const uint32_t start = io->now_ms(io->ctx);
    while (io->now_ms(io->ctx) - start < window_ms) {
        if (io->get(io->ctx) == SERIAL_LOADER_CONFIRM_KEY)
            return true;
    }
    put_str(io, "** Install skipped; image stays staged **\r\n");
    return false;
}

void serial_loader_install_start(const struct serial_loader_io *io, const char *reason)
{
    put_str(io, "** Installing (");
    put_str(io, reason);
    put_str(io, ") **\r\n");
}

void serial_loader_install_result(const struct serial_loader_io *io, const struct app_install_verdict *v)
{
    if (v->result == APP_INSTALL_OK) {
        put_str(io, "** Install: OK, ");
        put_dec(io, v->a);
        put_str(io, " bytes, crc ");
        put_hex(io, v->b);
        put_str(io, " **\r\n");
        return;
    }
    put_str(io, "** Install: failed: ");
    put_str(io, install_text(v->result));
    put_str(io, " ");
    put_hex(io, v->a);
    put_str(io, " ");
    put_hex(io, v->b);
    put_str(io, " **\r\n");
}
