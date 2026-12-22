/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The numbers the system report is made from. The platform gathers them (platform_hal.h `system_info`); the report
 * formatting lives in system/system_info.h. Plain data, no behaviour. */
#ifndef RRC_HAL_SYSTEM_INFO_DATA_H
#define RRC_HAL_SYSTEM_INFO_DATA_H

#include <stdbool.h>
#include <stdint.h>

struct system_info_data {
    bool mini_variant;            /* "K3/0 Mini" hardware variant */
    uint8_t hw_revision;          /* 0..8 */
    uint8_t sw_major, sw_minor;   /* firmware version (util/firmware_version.h): "3.1" is 3 and 1 */
    bool bootloader_magic_ok;     /* word at flash 0x20 equals 0xaabbccdd */
    uint32_t bootloader_word;     /* word at flash 0x24: version in the low 16 bits */
    const char *compiler;         /* e.g. a "4.6.2" style string */
    const char *build_stamp;      /* "<date> <time>" */
    /* OpenRRC deviation: the build ID ("<git hash>[-dirty]"), shown after "Build" so builds can be told apart. NULL or ""
     * omits it. */
    const char *openrrc_build;
    uint32_t rom_used, ram_used;  /* image sizes */
    uint32_t eth_ram_used, usb_ram_used, battery_ram_used;
    uint32_t reset_source;        /* RSID register */
    uint32_t wdt_mode;            /* WDMOD register */
    uint32_t last_wd_reset_code;  /* battery RAM word: reason of the last software reset */
    uint32_t uptime_seconds;
    uint32_t product_id;          /* "PID" */
    uint32_t serial;
    uint8_t mac[6];
    uint8_t ip[4], netmask[4], gateway[4], dns[4];
    bool link_up;
    const char *wifi_network;
    uint16_t web_port;
};

#endif
