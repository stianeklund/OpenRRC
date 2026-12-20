/* SPDX-License-Identifier: GPL-3.0-or-later */
/* OpenRRC firmware version: what Setup Manager (HID op 2), the discovery reply, the web pages and the system report show.
 *
 * Deliberate deviation: the vendor firmware reports its release, 2.95. OpenRRC reports its own, 3.0. Setup Manager parses
 * this as numbers and enables features from it (profiles >= 2.44, multi-profile setup >= 2.75, Wi-Fi tab >= 2.57), so it
 * must stay above 2.75, and each part must be 255 or less.
 *
 * This is not the settings layout version (SETTINGS_VERSION_MAJOR/MINOR in settings/settings.h). That one stays 2.95: it is
 * stamped into the settings image, the settings files and the HID settings header, and the vendor migration keys on it. */
#ifndef RRC_UTIL_FIRMWARE_VERSION_H
#define RRC_UTIL_FIRMWARE_VERSION_H

enum {
    FIRMWARE_VERSION_MAJOR = 3,
    FIRMWARE_VERSION_MINOR = 0
};

#define FIRMWARE_VERSION_TEXT "3.0"

#endif
