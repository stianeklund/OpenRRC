/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RRC_WIFI_TYPES_H
#define RRC_WIFI_TYPES_H
/* Wi-Fi data types shared by the network code (net/wifi.h) and the USB HID command channel (usb/hid_cmd.h). */
#include <stdint.h>

enum { WIFI_SLOTS = 8, WIFI_SSID_CAP = 33, WIFI_SCAN_MAX = 15, WIFI_PERIOD_CALLS = 30 };
struct wifi_config { char ssid[WIFI_SSID_CAP]; char psk[WIFI_SSID_CAP]; };
struct wifi_scan_entry { char ssid[WIFI_SSID_CAP]; uint8_t security, rssi_magnitude, channel; };

#endif
