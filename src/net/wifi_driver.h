/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RRC_WIFI_DRIVER_H
#define RRC_WIFI_DRIVER_H
#include "wifi.h"
#include "wifi_spi.h"

enum {
    WIFI_PAYLOAD_MAX = 1556,
    WIFI_FRAME_MAX = 1600,
    WIFI_SCAN_ENTRY_LEN = 35,
    WIFI_SCAN_ENTRIES_OFFSET = 8,
    WIFI_JOIN_LEN = 72,
    WIFI_SCAN_REQUEST_LEN = 36
};

/* Module header byte 1 (response kind) values the driver interprets. */
enum { WIFI_KIND_BOOT_READY = 0x89, WIFI_KIND_RESULT = 0x95, WIFI_KIND_EVENT_A1 = 0xa1, WIFI_KIND_EVENT_9C = 0x9c };
/* Control command ids (request header byte 1). */
enum {
    WIFI_CMD_QUERY = 0x00,
    WIFI_CMD_INIT = 0x10,
    WIFI_CMD_SCAN = 0x11,
    WIFI_CMD_JOIN = 0x12,
    WIFI_CMD_START = 0x18,
    WIFI_CMD_SET_PARAM = 0x2d
};
/* Query ids carried in a WIFI_CMD_QUERY payload. */
enum { WIFI_QUERY_PROBE = 0x08, WIFI_QUERY_LINK = 0x07, WIFI_QUERY_FIRMWARE = 0x0d, WIFI_QUERY_MAC = 0x0f };
/* Status byte returned by WIFI_OP_READ_STATUS. */
enum { WIFI_STATUS_TX_BUSY = 0x01, WIFI_STATUS_RESPONSE_READY = 0x08 };
enum { WIFI_SECURITY_OPEN = 0, WIFI_SECURITY_WPA = 1, WIFI_SECURITY_WPA2 = 2, WIFI_SECURITY_WEP = 3 };

enum wifi_module_state { WIFI_MODULE_ABSENT = 0, WIFI_MODULE_IDLE = 1, WIFI_MODULE_CONNECTED = 2 };

/* Module code image supplied by the caller (never stored in this repository). The loader
 * segments are written while the module CPU is held, then it is released and `main` follows. */
struct wifi_fw_segment {
    uint32_t address;
    const uint8_t *data;
    uint16_t length;
};
struct wifi_firmware {
    const struct wifi_fw_segment *loader;
    size_t loader_count;
    struct wifi_fw_segment main;
};

struct wifi_response {
    uint8_t kind;    /* header byte 1 */
    uint8_t status;  /* header byte 2 */
    uint8_t tag;     /* header byte 5 */
    uint8_t klass;   /* header byte 14 */
    uint16_t length; /* payload bytes valid in payload[] */
    uint8_t payload[WIFI_PAYLOAD_MAX];
};

struct wifi_driver {
    const struct wifi_hal *hal;
    const struct wifi_firmware *firmware;
    bool try_resident;
    struct wifi_periodic timer;
    enum wifi_module_state state;
    uint8_t joined_slot;
    bool link_up;
    bool scan_valid;
    uint8_t status_byte;
    struct wifi_response response;
    /* WIFI_PAYLOAD_MAX bytes for the last scan result, supplied by the caller after setup. NULL: scans fail (-1). Kept out of the struct
     * so the boot bring-up can hold the driver on the stack. */
    uint8_t *scan_buf;
};

/* try_resident: skip firmware download when the module answers a probe after reset. It is set on board revisions <= 6
 * and the driver then logs whether the module was already running or needs its firmware loaded, through hal->log. */
void wifi_driver_setup(struct wifi_driver *drv, const struct wifi_hal *hal,
                       const struct wifi_firmware *firmware, bool try_resident);
/* Reset, optional resident check, firmware load and start sequence. True when ready. */
bool wifi_driver_start(struct wifi_driver *drv);
/* -1 failure/absent, 0 connected with a valid earlier scan, 1 scanned now. */
int wifi_driver_scan(struct wifi_driver *drv);
/* Returns the raw result count; 0 when index is out of range or no valid scan. */
uint32_t wifi_driver_scan_entry(const struct wifi_driver *drv, size_t index, struct wifi_scan_entry *out);
/* Scan, pick the first configured network in scan order, join. True when joined. */
bool wifi_driver_connect(struct wifi_driver *drv, const struct wifi_config slots[WIFI_SLOTS]);
/* Netif bring-up: fetch the MAC, then try to connect. False if the MAC query could not be sent. */
bool wifi_driver_netif_up(struct wifi_driver *drv, const struct wifi_config slots[WIFI_SLOTS], uint8_t mac[6]);
/* Call from the network poll loop; acts every WIFI_PERIOD_CALLS calls. */
void wifi_driver_periodic(struct wifi_driver *drv, const struct wifi_config slots[WIFI_SLOTS]);
/* Sends one Ethernet frame (no pad bytes). WIFI_ERR_BUSY when the module cannot take it. */
int wifi_driver_send_frame(struct wifi_driver *drv, const uint8_t *frame, size_t len);
/* Fetches one response when ready; 1 when a frame was delivered through hal->rx_frame, else 0 or error. */
int wifi_driver_poll_rx(struct wifi_driver *drv);
const char *wifi_driver_status_text(const struct wifi_driver *drv, const struct wifi_config slots[WIFI_SLOTS]);
#endif
