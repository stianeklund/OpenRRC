/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "wifi_driver.h"
#include <string.h>

#include "util/fmt.h"

enum {
    MEM_CONTROL_ADDRESS = 0x22000004u,
    QUERY_TAG = 0x44,
    CLASS_DATA = 2,
    CLASS_CONTROL = 4,
    LENGTH_MASK = 0xfff,
    RESET_LOW_MS = 30,
    LOAD_SETTLE_MS = 100,
    SET_PARAM_VALUE = 0x15,
    TIMEOUT_STEP_MS = 1000,
    TIMEOUT_SCAN_JOIN_MS = 12000,
    TIMEOUT_MAC_MS = 6000,
    TIMEOUT_LINK_MS = 3000,
    STATUS_FAILED_POLL_MS = 1000
};

struct command_desc {
    uint8_t id, header_length, klass, aux_at_4, padded_length;
};
static const struct command_desc DESC_QUERY = {WIFI_CMD_QUERY, 2, CLASS_DATA, QUERY_TAG, 4};
static const struct command_desc DESC_START = {WIFI_CMD_START, 2, CLASS_CONTROL, 0, 4};
static const struct command_desc DESC_SET_PARAM = {WIFI_CMD_SET_PARAM, 4, CLASS_CONTROL, 0, 4};
static const struct command_desc DESC_INIT = {WIFI_CMD_INIT, 0, CLASS_CONTROL, 0, 0};
static const struct command_desc DESC_SCAN = {WIFI_CMD_SCAN, WIFI_SCAN_REQUEST_LEN, CLASS_CONTROL, 0,
                                              WIFI_SCAN_REQUEST_LEN};
static const struct command_desc DESC_JOIN = {WIFI_CMD_JOIN, WIFI_JOIN_LEN, CLASS_CONTROL, 0, WIFI_JOIN_LEN};

static uint32_t elapsed(const struct wifi_driver *drv, uint32_t t0)
{
    return drv->hal->now_ms(drv->hal->ctx) - t0;
}

static int send_command(struct wifi_driver *drv, const struct command_desc *desc, const uint8_t *payload,
                        size_t payload_len)
{
    uint8_t header[WIFI_HEADER_LEN] = {0};
    uint8_t body[WIFI_JOIN_LEN] = {0};
    header[0] = desc->header_length;
    header[1] = desc->id;
    header[4] = desc->aux_at_4;
    header[14] = desc->klass;
    if (payload_len > desc->padded_length) return WIFI_ERR_ARG;
    int rc = wifi_spi_write_block(drv->hal, WIFI_CHANNEL_CONTROL, header, sizeof header);
    if (rc != WIFI_OK || desc->padded_length == 0) return rc;
    if (payload_len) memcpy(body, payload, payload_len);
    return wifi_spi_write_block(drv->hal, WIFI_CHANNEL_CONTROL, body, desc->padded_length);
}

static int send_query(struct wifi_driver *drv, uint8_t query)
{
    const uint8_t payload[2] = {query, 0};
    return send_command(drv, &DESC_QUERY, payload, sizeof payload);
}

static uint8_t poll_status(struct wifi_driver *drv)
{
    uint32_t t0 = drv->hal->now_ms(drv->hal->ctx);
    uint8_t status = 0xff; /* an unresponsive module reads as every bit set */
    do {
        uint8_t byte = 0;
        if (wifi_spi_read_status(drv->hal, &byte) == WIFI_OK) {
            status = byte;
            break;
        }
    } while (elapsed(drv, t0) <= STATUS_FAILED_POLL_MS);
    drv->status_byte = status;
    return status;
}

/* True once the module reports a response. A timeout is not fatal to callers. */
static bool wait_response(struct wifi_driver *drv, uint32_t timeout_ms)
{
    uint32_t t0 = drv->hal->now_ms(drv->hal->ctx);
    while (elapsed(drv, t0) <= timeout_ms) {
        if (poll_status(drv) & WIFI_STATUS_RESPONSE_READY) return true;
        drv->hal->yield(drv->hal->ctx);
    }
    return false;
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

/* Returns the frame length for a received Ethernet frame, 0 for any other response, or an error. */
static int read_response(struct wifi_driver *drv)
{
    struct wifi_response *r = &drv->response;
    uint8_t header[WIFI_HEADER_LEN];
    memset(r->payload, 0, WIFI_HEADER_LEN);
    r->kind = r->status = r->tag = r->klass = 0;
    r->length = 0;
    int rc = wifi_spi_read_block(drv->hal, header, sizeof header);
    if (rc != WIFI_OK) return rc;
    r->kind = header[1];
    r->status = header[2];
    r->tag = header[5];
    r->klass = header[14];

    size_t length = 0;
    if (r->klass == CLASS_DATA) {
        length = le16(header) & LENGTH_MASK;
    } else if (r->kind == WIFI_KIND_RESULT || r->kind == WIFI_KIND_EVENT_A1) {
        if (r->status == 0) {
            length = header[0];
            if (length == 0xff) length = le16(&header[8]);
        }
    } else if (r->kind == WIFI_KIND_EVENT_9C) {
        length = header[0];
    }
    if (length) {
        if (wifi_spi_pad4(length) > WIFI_PAYLOAD_MAX) return WIFI_ERR_PROTOCOL;
        rc = wifi_spi_read_block(drv->hal, r->payload, wifi_spi_pad4(length));
        if (rc != WIFI_OK) return rc;
        r->length = (uint16_t)length;
    }
    if (r->klass == CLASS_DATA && r->tag != QUERY_TAG) return (int)length;
    return 0;
}

static void collect_response(struct wifi_driver *drv, uint32_t timeout_ms)
{
    (void)wait_response(drv, timeout_ms);
    (void)read_response(drv);
}

static void say(const struct wifi_driver *drv, const char *text)
{
    if (drv->hal->log != NULL) drv->hal->log(drv->hal->ctx, LOG_TAG(LOG_NET, LOG_INFO), text);
}

/* "wifi: module firmware %s": the version text starts at payload byte 2 of the query reply. */
static void say_firmware_version(const struct wifi_driver *drv)
{
    const struct wifi_response *r = &drv->response;
    char line[64];
    int n = 0;
    if (r->length > 2) {
        const char *text = (const char *)&r->payload[2];
        while (n < (int)r->length - 2 && n < 40 && text[n] != '\0') ++n;
    }
    (void)fmt_snprintf(line, sizeof line, "wifi: module firmware %.*s\n", n, n > 0 ? (const char *)&r->payload[2] : "");
    say(drv, line);
}

static void power_cycle(const struct wifi_hal *hal)
{
    hal->reset_line(hal->ctx, true);
    hal->delay_ms(hal->ctx, RESET_LOW_MS);
    hal->reset_line(hal->ctx, false);
}

static int load_firmware(struct wifi_driver *drv)
{
    const struct wifi_firmware *fw = drv->firmware;
    const uint8_t hold[4] = {1, 0, 0, 0};
    const uint8_t release[4] = {0, 0, 0, 0};
    uint8_t header[WIFI_HEADER_LEN];
    if (!fw || (!fw->loader && fw->loader_count) || !fw->main.data) return WIFI_ERR_ARG;
    int rc = wifi_spi_write_mem(drv->hal, MEM_CONTROL_ADDRESS, hold, sizeof hold);
    for (size_t i = 0; rc == WIFI_OK && i < fw->loader_count; ++i)
        rc = wifi_spi_write_mem(drv->hal, fw->loader[i].address, fw->loader[i].data, fw->loader[i].length);
    if (rc == WIFI_OK) rc = wifi_spi_write_mem(drv->hal, MEM_CONTROL_ADDRESS, release, sizeof release);
    if (rc != WIFI_OK) return rc;
    drv->hal->delay_ms(drv->hal->ctx, LOAD_SETTLE_MS);
    rc = wifi_spi_read_block(drv->hal, header, sizeof header);
    if (rc != WIFI_OK) return rc;
    if (header[1] != WIFI_KIND_BOOT_READY) return WIFI_ERR_PROTOCOL;
    return wifi_spi_write_mem(drv->hal, fw->main.address, fw->main.data, fw->main.length);
}

void wifi_driver_setup(struct wifi_driver *drv, const struct wifi_hal *hal,
                       const struct wifi_firmware *firmware, bool try_resident)
{
    memset(drv, 0, sizeof *drv);
    drv->hal = hal;
    drv->firmware = firmware;
    drv->try_resident = try_resident;
}

bool wifi_driver_start(struct wifi_driver *drv)
{
    const uint8_t set_param[4] = {SET_PARAM_VALUE, 0, 0, 0};
    const uint8_t start_param[4] = {0, 0, 0, 0};
    power_cycle(drv->hal);
    if (drv->try_resident) {
        if (send_query(drv, WIFI_QUERY_PROBE) == WIFI_OK) {
            say(drv, "wifi: module already running\n");
            collect_response(drv, TIMEOUT_STEP_MS);
            drv->state = WIFI_MODULE_IDLE;
            return true;
        }
        say(drv, "wifi: module not running, loading its firmware\n");
    }
    if (wifi_spi_ping(drv->hal) != WIFI_OK) return false;
    if (load_firmware(drv) != WIFI_OK) return false;
    if (send_command(drv, &DESC_START, start_param, sizeof start_param) != WIFI_OK) return false;
    if (!wait_response(drv, TIMEOUT_STEP_MS)) {
        (void)read_response(drv);
        (void)send_command(drv, &DESC_SET_PARAM, set_param, sizeof set_param);
        return false;
    }
    (void)read_response(drv);
    (void)send_command(drv, &DESC_SET_PARAM, set_param, sizeof set_param);
    collect_response(drv, TIMEOUT_STEP_MS);
    if (send_command(drv, &DESC_INIT, NULL, 0) != WIFI_OK) return false;
    collect_response(drv, TIMEOUT_STEP_MS);
    if (send_query(drv, WIFI_QUERY_FIRMWARE) != WIFI_OK) return false;
    collect_response(drv, TIMEOUT_STEP_MS);
    say_firmware_version(drv);
    drv->state = WIFI_MODULE_IDLE;
    return true;
}

int wifi_driver_scan(struct wifi_driver *drv)
{
    const uint8_t request[WIFI_SCAN_REQUEST_LEN] = {0};
    if (drv->state == WIFI_MODULE_ABSENT || drv->scan_buf == NULL) return -1;
    if (drv->state == WIFI_MODULE_CONNECTED) return drv->scan_valid ? 0 : -1;
    drv->scan_valid = false;
    if (send_command(drv, &DESC_SCAN, request, sizeof request) != WIFI_OK) return -1;
    memset(drv->scan_buf, 0, WIFI_PAYLOAD_MAX);
    (void)wait_response(drv, TIMEOUT_SCAN_JOIN_MS);
    if (read_response(drv) < 0) return -1;
    if (drv->response.kind == WIFI_KIND_RESULT) {
        if (drv->response.status != 0) return -1;
        memcpy(drv->scan_buf, drv->response.payload, drv->response.length);
    }
    drv->scan_valid = true;
    return 1;
}

uint32_t wifi_driver_scan_entry(const struct wifi_driver *drv, size_t index, struct wifi_scan_entry *out)
{
    const uint8_t *b = drv->scan_buf;
    if (b == NULL) return 0;
    uint32_t count = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 24;
    if (!drv->scan_valid || index >= count || index >= WIFI_SCAN_MAX) return 0;
    const uint8_t *e = b + WIFI_SCAN_ENTRIES_OFFSET + index * WIFI_SCAN_ENTRY_LEN;
    out->channel = e[0];
    out->security = e[1];
    out->rssi_magnitude = e[2];
    memcpy(out->ssid, e + 3, WIFI_SSID_CAP - 1);
    out->ssid[WIFI_SSID_CAP - 1] = '\0';
    return count;
}

/* Copies up to cap bytes of a C string; the destination is pre-zeroed and may stay unterminated. */
static void copy_string(uint8_t *dst, const char *src, size_t cap)
{
    size_t n = 0;
    while (n < cap && src[n]) ++n;
    memcpy(dst, src, n);
}

bool wifi_driver_connect(struct wifi_driver *drv, const struct wifi_config slots[WIFI_SLOTS])
{
    struct wifi_scan_entry entries[WIFI_SCAN_MAX];
    struct wifi_match match;
    uint8_t join[WIFI_JOIN_LEN] = {0};
    size_t count = 0;
    (void)wifi_driver_scan(drv);
    while (count < WIFI_SCAN_MAX && wifi_driver_scan_entry(drv, count, &entries[count])) ++count;
    if (!wifi_select_network(entries, count, slots, &match)) return false;

    drv->joined_slot = (uint8_t)match.slot_index;
    join[0] = 1;
    join[1] = entries[match.scan_index].security;
    join[3] = 2;
    copy_string(&join[4], slots[match.slot_index].psk, 32);
    copy_string(&join[36], entries[match.scan_index].ssid, 32);
    if (send_command(drv, &DESC_JOIN, join, sizeof join) != WIFI_OK) return false;
    (void)wait_response(drv, TIMEOUT_SCAN_JOIN_MS);
    if (read_response(drv) < 0 || drv->response.status != 0) return false;
    drv->state = WIFI_MODULE_CONNECTED;
    drv->link_up = true;
    return true;
}

bool wifi_driver_netif_up(struct wifi_driver *drv, const struct wifi_config slots[WIFI_SLOTS], uint8_t mac[6])
{
    bool have_mac = false;
    memset(mac, 0, 6);
    if (send_query(drv, WIFI_QUERY_MAC) != WIFI_OK) return false;
    (void)wait_response(drv, TIMEOUT_MAC_MS);
    if (read_response(drv) == 0 && drv->response.length >= 8) {
        memcpy(mac, &drv->response.payload[2], 6);
        have_mac = true;
    }
    (void)wifi_driver_connect(drv, slots);
    return have_mac;
}

static void check_link(struct wifi_driver *drv)
{
    if (send_query(drv, WIFI_QUERY_LINK) != WIFI_OK) return;
    (void)wait_response(drv, TIMEOUT_LINK_MS);
    if (read_response(drv) < 0) return;
    if (le16(&drv->response.payload[2]) == 0) {
        drv->link_up = false;
        (void)wifi_driver_start(drv);
    }
}

void wifi_driver_periodic(struct wifi_driver *drv, const struct wifi_config slots[WIFI_SLOTS])
{
    switch (wifi_periodic_step(&drv->timer, (unsigned int)drv->state)) {
    case WIFI_ACTION_JOIN: (void)wifi_driver_connect(drv, slots); break;
    case WIFI_ACTION_CHECK_LINK: check_link(drv); break;
    case WIFI_ACTION_NONE: break;
    }
}

int wifi_driver_send_frame(struct wifi_driver *drv, const uint8_t *frame, size_t len)
{
    uint8_t header[WIFI_HEADER_LEN] = {0};
    uint8_t body[WIFI_FRAME_MAX + 4] = {0};
    if (!frame || len == 0 || len > WIFI_FRAME_MAX) return WIFI_ERR_ARG;
    if (poll_status(drv) & WIFI_STATUS_TX_BUSY) return WIFI_ERR_BUSY;
    header[0] = (uint8_t)(len & 0xffu);
    header[1] = (uint8_t)((len >> 8) & 0x7fu);
    header[14] = CLASS_DATA;
    int rc = wifi_spi_write_block(drv->hal, WIFI_CHANNEL_FRAME, header, sizeof header);
    if (rc != WIFI_OK) return rc;
    memcpy(body, frame, len);
    return wifi_spi_write_block(drv->hal, WIFI_CHANNEL_FRAME, body, wifi_spi_pad4(len));
}

int wifi_driver_poll_rx(struct wifi_driver *drv)
{
    if (!drv->link_up) return 0;
    if (!(poll_status(drv) & WIFI_STATUS_RESPONSE_READY)) return 0;
    int len = read_response(drv);
    if (len <= 0) return len;
    drv->hal->rx_frame(drv->hal->ctx, drv->response.payload, (size_t)len);
    return 1;
}

const char *wifi_driver_status_text(const struct wifi_driver *drv, const struct wifi_config slots[WIFI_SLOTS])
{
    if (drv->state == WIFI_MODULE_ABSENT) return "no module found";
    if (drv->state != WIFI_MODULE_CONNECTED) return "not connected";
    return slots[drv->joined_slot].ssid;
}
