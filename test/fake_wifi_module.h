/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Fake SPI Wi-Fi module for host tests: models the frame-level protocol the firmware uses,
 * not any real silicon. Each chip-select pulse is one frame. */
#ifndef RRC_FAKE_WIFI_MODULE_H
#define RRC_FAKE_WIFI_MODULE_H
#include "net/wifi_driver.h"
#include <string.h>

enum { FAKE_QUEUE = 16, FAKE_MEM_LOG = 16, FAKE_FRAMES = 8, FAKE_CHUNK = 1700 };
enum fake_phase { PH_IDLE, PH_OP, PH_LEN, PH_ADDR, PH_DATA_IN, PH_POLL, PH_DATA_OUT };

struct fake_net { uint8_t channel, security, rssi; char ssid[33]; };
struct fake_mem_write { uint32_t address; size_t length; uint8_t first; };
struct fake_chunk { uint8_t data[FAKE_CHUNK]; size_t length; };

struct fake_wifi {
    uint32_t now;
    bool cs_active;
    /* configuration knobs */
    bool alive, resident, reject, tx_busy;
    int nacks;
    uint32_t main_address;
    uint8_t mac[6];
    uint16_t link;
    struct fake_net nets[15];
    uint32_t net_count;
    uint8_t scan_status, join_status;
    char join_ssid[33], join_psk[33];
    /* observations */
    bool booted, held;
    uint32_t reset_ms;
    bool reset_on;
    uint32_t reset_started;
    struct fake_mem_write mem[FAKE_MEM_LOG];
    int mem_count;
    uint8_t last_join[WIFI_JOIN_LEN];
    int join_count, scan_count_seen, link_queries;
    uint8_t tx_frames[FAKE_FRAMES][WIFI_FRAME_MAX];
    size_t tx_lengths[FAKE_FRAMES];
    uint8_t tx_header[WIFI_HEADER_LEN];
    int tx_count;
    uint8_t cmd_ids[32];
    int cmd_count;
    uint8_t rx_seen[WIFI_FRAME_MAX];
    size_t rx_seen_len;
    int rx_calls;
    /* protocol state */
    enum fake_phase phase;
    uint8_t op, channel;
    size_t want, got_len;
    bool have_header, frame_header_done;
    uint8_t header[WIFI_HEADER_LEN];
    uint8_t ch2_header[WIFI_HEADER_LEN];
    uint32_t addr;
    struct fake_chunk queue[FAKE_QUEUE];
    int q_head, q_tail;
};

static void fake_enqueue(struct fake_wifi *f, uint8_t kind, uint8_t status, uint8_t tag, uint8_t klass,
                         const uint8_t *payload, size_t len)
{
    struct fake_chunk *h = &f->queue[f->q_tail++ % FAKE_QUEUE];
    memset(h, 0, sizeof *h);
    h->length = WIFI_HEADER_LEN;
    h->data[1] = kind;
    h->data[2] = status;
    h->data[5] = tag;
    h->data[14] = klass;
    if (klass == 2) {
        h->data[0] = (uint8_t)len;
        h->data[1] = (uint8_t)((len >> 8) & 0x0f);
    } else if (len >= 0xff) {
        h->data[0] = 0xff;
        h->data[8] = (uint8_t)len;
        h->data[9] = (uint8_t)(len >> 8);
    } else {
        h->data[0] = (uint8_t)len;
    }
    bool sends_payload = len && !(klass != 2 && kind == WIFI_KIND_RESULT && status != 0);
    if (sends_payload) {
        struct fake_chunk *p = &f->queue[f->q_tail++ % FAKE_QUEUE];
        memset(p, 0, sizeof *p);
        p->length = wifi_spi_pad4(len);
        memcpy(p->data, payload, len);
    }
}
static int fake_pending(const struct fake_wifi *f) { return f->q_tail - f->q_head; }

static void fake_query_reply(struct fake_wifi *f, uint8_t id)
{
    uint8_t p[40] = {id, 0};
    size_t n = 4;
    if (id == WIFI_QUERY_MAC) { memcpy(&p[2], f->mac, 6); n = 8; }
    else if (id == WIFI_QUERY_FIRMWARE) { memcpy(&p[2], "fw1.0", 6); n = 8; }
    else if (id == WIFI_QUERY_LINK) { p[2] = (uint8_t)f->link; p[3] = (uint8_t)(f->link >> 8); }
    fake_enqueue(f, 0, 0, 0x44, 2, p, n);
}

static void fake_scan_reply(struct fake_wifi *f)
{
    uint8_t p[WIFI_PAYLOAD_MAX] = {0};
    p[0] = (uint8_t)f->net_count;
    p[1] = (uint8_t)(f->net_count >> 8);
    for (uint32_t i = 0; i < f->net_count && i < 15; ++i) {
        uint8_t *e = &p[8 + i * 35];
        e[0] = f->nets[i].channel; e[1] = f->nets[i].security; e[2] = f->nets[i].rssi;
        const size_t n = strlen(f->nets[i].ssid);
        memcpy(e + 3, f->nets[i].ssid, n < 32 ? n : 32);
    }
    fake_enqueue(f, WIFI_KIND_RESULT, f->scan_status, 0x11, 4, p, 8 + 15 * 35);
}

static void fake_control(struct fake_wifi *f, const uint8_t *payload)
{
    uint8_t id = f->header[1];
    if (f->cmd_count < 32) f->cmd_ids[f->cmd_count++] = id;
    if (!f->booted) return;
    if (id == WIFI_CMD_QUERY) {
        if (payload[0] == WIFI_QUERY_LINK) ++f->link_queries;
        fake_query_reply(f, payload[0]);
    } else if (id == WIFI_CMD_SCAN) {
        ++f->scan_count_seen;
        fake_scan_reply(f);
    } else if (id == WIFI_CMD_JOIN) {
        memcpy(f->last_join, payload, WIFI_JOIN_LEN);
        ++f->join_count;
        bool ok = strncmp((const char *)&payload[4], f->join_psk, 32) == 0 &&
                  strncmp((const char *)&payload[36], f->join_ssid, 32) == 0 && payload[0] == 1 && payload[3] == 2;
        fake_enqueue(f, 0x91, ok ? f->join_status : 0x0c, 0, 4, NULL, 0);
    } else {
        fake_enqueue(f, 0x90, 0, 0, 4, NULL, 0);
    }
}

static void fake_data_in(struct fake_wifi *f, const uint8_t *data, size_t len)
{
    if (f->op == WIFI_OP_WRITE_MEM) {
        if (f->mem_count < FAKE_MEM_LOG)
            f->mem[f->mem_count++] = (struct fake_mem_write){f->addr, len, len ? data[0] : 0};
        if (f->addr == 0x22000004u && len == 4) {
            if (data[0] == 1) f->held = true;
            else if (f->held) {
                f->held = false;
                fake_enqueue(f, WIFI_KIND_BOOT_READY, 0, 0, 4, NULL, 0);
            }
        } else if (f->addr == f->main_address) {
            f->booted = true;
        }
    } else if (f->channel == WIFI_CHANNEL_CONTROL) {
        if (len == WIFI_HEADER_LEN && !f->have_header) {
            memcpy(f->header, data, WIFI_HEADER_LEN);
            if (f->header[0]) f->have_header = true;
            else fake_control(f, data);
        } else {
            f->have_header = false;
            fake_control(f, data);
        }
    } else if (f->channel == WIFI_CHANNEL_FRAME) {
        if (!f->frame_header_done) {
            memcpy(f->ch2_header, data, WIFI_HEADER_LEN);
            f->frame_header_done = true;
        } else {
            f->frame_header_done = false;
            if (f->tx_count < FAKE_FRAMES) {
                memcpy(f->tx_header, f->ch2_header, WIFI_HEADER_LEN);
                memcpy(f->tx_frames[f->tx_count], data, len);
                f->tx_lengths[f->tx_count++] = len;
            }
        }
    }
}

static void fake_frame(struct fake_wifi *f, const uint8_t *tx, uint8_t *rx, size_t len)
{
    if (rx) memset(rx, 0, len);
    switch (f->phase) {
    case PH_IDLE:
        if (len == 2 && tx[0] == WIFI_OP_PING) {
            if (f->alive && rx) rx[1] = WIFI_REPLY_ACK;
        } else if (len == 1) {
            f->op = tx[0];
            f->phase = PH_OP;
        }
        break;
    case PH_OP:
        f->phase = PH_IDLE;
        if (!f->alive) break;
        if (f->op == WIFI_OP_WRITE_BLOCK && tx[0] == WIFI_CHANNEL_CONTROL && !f->booted) break; /* no module code yet */
        if (f->reject) { rx[0] = WIFI_REPLY_REJECT; break; }
        if (f->nacks > 0) { --f->nacks; break; }
        rx[0] = WIFI_REPLY_ACK;
        f->channel = tx[0];
        f->phase = (f->op == WIFI_OP_READ_STATUS) ? PH_POLL : PH_LEN;
        break;
    case PH_LEN:
        f->want = (size_t)(tx[0] | (tx[1] << 8));
        if (f->op == WIFI_OP_WRITE_MEM) f->phase = PH_ADDR;
        else if (f->op == WIFI_OP_READ_BLOCK) f->phase = PH_POLL;
        else f->phase = f->want ? PH_DATA_IN : PH_IDLE;
        break;
    case PH_ADDR:
        f->addr = (uint32_t)tx[0] | (uint32_t)tx[1] << 8 | (uint32_t)tx[2] << 16 | (uint32_t)tx[3] << 24;
        f->phase = f->want ? PH_DATA_IN : PH_IDLE;
        break;
    case PH_DATA_IN:
        fake_data_in(f, tx, len);
        f->phase = PH_IDLE;
        break;
    case PH_POLL:
        if (f->op == WIFI_OP_READ_STATUS || fake_pending(f) > 0) {
            rx[0] = WIFI_REPLY_READY;
            f->phase = PH_DATA_OUT;
        }
        break;
    case PH_DATA_OUT:
        if (f->op == WIFI_OP_READ_STATUS) {
            uint8_t s = 0;
            if (fake_pending(f) > 0) s |= WIFI_STATUS_RESPONSE_READY;
            if (f->tx_busy) s |= WIFI_STATUS_TX_BUSY;
            rx[0] = s;
        } else {
            struct fake_chunk *c = &f->queue[f->q_head++ % FAKE_QUEUE];
            memcpy(rx, c->data, len < c->length ? len : c->length);
        }
        f->phase = PH_IDLE;
        break;
    }
}

static void fake_spi(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len)
{
    static const uint8_t zeros[WIFI_FRAME_MAX + 16] = {0};
    fake_frame(ctx, tx ? tx : zeros, rx, len);
}
static void fake_cs(void *ctx, bool on) { struct fake_wifi *f = ctx; f->cs_active = on; if (on) ++f->now; }
static void fake_reset(void *ctx, bool on)
{
    struct fake_wifi *f = ctx;
    if (on) { f->reset_started = f->now; f->reset_on = true; if (!f->resident) f->booted = false; f->phase = PH_IDLE; }
    else if (f->reset_on) { f->reset_ms = f->now - f->reset_started; f->reset_on = false; }
}
static void fake_lock(void *ctx, bool locked) { (void)ctx; (void)locked; }
static void fake_delay(void *ctx, uint32_t ms) { ((struct fake_wifi *)ctx)->now += ms; }
static uint32_t fake_now(void *ctx) { return ((struct fake_wifi *)ctx)->now; }
static void fake_yield(void *ctx) { ++((struct fake_wifi *)ctx)->now; }
static void fake_rx(void *ctx, const uint8_t *frame, size_t len)
{
    struct fake_wifi *f = ctx;
    ++f->rx_calls;
    f->rx_seen_len = len;
    memcpy(f->rx_seen, frame, len);
}

static struct wifi_hal fake_hal(struct fake_wifi *f)
{
    struct wifi_hal h = {f, fake_spi, fake_cs, fake_reset, fake_lock, fake_delay, fake_now, fake_yield, fake_rx, NULL};
    return h;
}
#endif
