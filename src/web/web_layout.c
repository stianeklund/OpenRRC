// SPDX-License-Identifier: GPL-3.0-or-later
/* Section table of the web UI: see web_layout.h. Every setting appears in exactly one section (test_web_layout). */
#include "web/web_layout.h"


static const enum settings_id SEC0[] = {SETTING_DHCP, SETTING_IP, SETTING_NETMASK, SETTING_GATEWAY, SETTING_DNSSERVER};
static const enum settings_id SEC1[] = {SETTING_CMD_PORT, SETTING_AUDIO_PORT, SETTING_SIP_PORT, SETTING_HTTP_PORT, SETTING_TELNET_PORT, SETTING_TYPE_OF_SERVICE, SETTING_CMD_PORT_MIN_DATA_SIZE, SETTING_ETH_T, SETTING_IP_INTERFACE, SETTING_COMMON_NETWORK, SETTING_ANTENNA_SWITCH_PORT};
static const enum settings_id SEC2[] = {SETTING_PING_ENABLE, SETTING_PING_IP_ADDR, SETTING_PING_INTERVAL, SETTING_PING_START_DELAY, SETTING_PING_FAIL_COUNT_REBOOT};
static const enum settings_id SEC3[] = {SETTING_UNIT_ID};
static const enum settings_id SEC4[] = {SETTING_MODE, SETTING_CTRL_PANEL, SETTING_AUTO_CONNECT};
static const enum settings_id SEC5[] = {SETTING_SIP_PASSWORD, SETTING_SIP_CONTACT};
static const enum settings_id SEC7[] = {SETTING_UART2_BAUD_RATE, SETTING_UART2_DATA_BITS, SETTING_UART2_STOP_BITS, SETTING_UART2_PARITY, SETTING_UART2_TIMEOUT, SETTING_COM0_USB};
static const enum settings_id SEC9[] = {SETTING_UART0_MODE, SETTING_UART0_BAUD_RATE, SETTING_UART0_DATA_BITS, SETTING_UART0_STOP_BITS, SETTING_UART0_PARITY, SETTING_UART0_RTS_CTS, SETTING_UART0_TERMINATOR, SETTING_COM1_USB};
static const enum settings_id SEC11[] = {SETTING_COM2_MODE, SETTING_COM2_BAUD_RATE, SETTING_COM2_DATA_BITS, SETTING_COM2_STOP_BITS, SETTING_COM2_PARITY, SETTING_COM2_TERMINATOR, SETTING_COM2_USB};
static const enum settings_id SEC13[] = {SETTING_COM3_MODE};
static const enum settings_id SEC14[] = {SETTING_USB_RTS_AS_PTT, SETTING_USB_DTR_AS_CW};
static const enum settings_id SEC15[] = {SETTING_AUDIO_Q};
static const enum settings_id SEC16[] = {SETTING_AUDIO_DUAL_RX, SETTING_AUDIO_SWAP_CH, SETTING_FULL_DUPLEX, SETTING_PTT_OFF_MUTE_DELAY};
static const enum settings_id SEC17[] = {SETTING_DACDIGVOL16, SETTING_INPPGA, SETTING_HIGH_FILTER, SETTING_INPPREAMP, SETTING_INP_ATTENUATION};
static const enum settings_id SEC18[] = {SETTING_DIS_AT, SETTING_AUDIO_TONE_DB};
static const enum settings_id SEC19[] = {SETTING_AUDIO_PACKET_SIZE, SETTING_JITTER_BUF_SIZE, SETTING_JITTER_DELAY, SETTING_RTP_TX_MODE};
static const enum settings_id SEC20[] = {SETTING_HOST_SELECT, SETTING_HOST_NAME_OWN, SETTING_USERNAME, SETTING_PASSWD};
static const enum settings_id SEC21[] = {SETTING_CHECK_INTERVAL};
static const enum settings_id SEC22[] = {SETTING_ENABLE, SETTING_SPEED_WPM, SETTING_IAMBIC, SETTING_PADDLE_REVERSE, SETTING_WEIGHT};
static const enum settings_id SEC23[] = {SETTING_SIDE_TONE_HZ, SETTING_SIDE_TONE_DB};
static const enum settings_id SEC24[] = {SETTING_K_PTT_AS_PTT, SETTING_KEYER_PTT_TAIL_DELAY};
static const enum settings_id SEC25[] = {SETTING_LF_DELAY_MS, SETTING_KEY_DELAY_MS, SETTING_SPEED_POT_MIN, SETTING_SPEED_POT_MAX};
static const enum settings_id SEC26[] = {SETTING_IN0_MODE};
static const enum settings_id SEC27[] = {SETTING_OUT0_MODE_RADIO, SETTING_OUT0_MODE_PANEL, SETTING_OUT0_ON_OFF, SETTING_OUT1_MODE_RADIO, SETTING_OUT1_MODE_PANEL, SETTING_OUT1_ON_OFF, SETTING_OUT2_MODE_RADIO, SETTING_OUT2_MODE_PANEL, SETTING_OUT2_ON_OFF};
static const enum settings_id SEC28[] = {SETTING_YAESU_POWER_ON_OFF, SETTING_IP_IDENTIFICATION};
static const enum settings_id SEC29[] = {SETTING_WIFI_SSID1, SETTING_WIFI_PSK1, SETTING_WIFI_SSID2, SETTING_WIFI_PSK2};
static const enum settings_id SEC30[] = {SETTING_WIFI_SSID3, SETTING_WIFI_PSK3, SETTING_WIFI_SSID4, SETTING_WIFI_PSK4, SETTING_WIFI_SSID5, SETTING_WIFI_PSK5, SETTING_WIFI_SSID6, SETTING_WIFI_PSK6, SETTING_WIFI_SSID7, SETTING_WIFI_PSK7, SETTING_WIFI_SSID8, SETTING_WIFI_PSK8};
static const enum settings_id SEC31[] = {SETTING_WEBUSR1, SETTING_WEBPWD1};
static const enum settings_id SEC32[] = {SETTING_WEBUSR2, SETTING_WEBPWD2};

#define SECTION(n, page, title, ddns) {page, title, ddns, n, sizeof n / sizeof n[0]}
static const struct web_section SECTIONS[] = {
    SECTION(SEC0, WEB_PAGE_NETWORK, "Addressing", false),
    SECTION(SEC1, WEB_PAGE_NETWORK, "Ports and protocol", false),
    SECTION(SEC2, WEB_PAGE_NETWORK, "Connection monitoring (ping watchdog)", false),
    SECTION(SEC3, WEB_PAGE_RADIO, "Identity", false),
    SECTION(SEC4, WEB_PAGE_RADIO, "Role", false),
    SECTION(SEC5, WEB_PAGE_RADIO, "SIP", false),
    SECTION(SEC28, WEB_PAGE_RADIO, "Transceiver", false),
    SECTION(SEC7, WEB_PAGE_SERIAL, "COM0", false),
    SECTION(SEC9, WEB_PAGE_SERIAL, "COM1", false),
    SECTION(SEC11, WEB_PAGE_SERIAL, "COM2", false),
    SECTION(SEC13, WEB_PAGE_SERIAL, "COM3", false),
    SECTION(SEC14, WEB_PAGE_SERIAL, "USB control lines", false),
    SECTION(SEC15, WEB_PAGE_AUDIO, "Quality", false),
    SECTION(SEC16, WEB_PAGE_AUDIO, "Routing", false),
    SECTION(SEC17, WEB_PAGE_AUDIO, "Codec levels", false),
    SECTION(SEC18, WEB_PAGE_AUDIO, "Tones", false),
    SECTION(SEC19, WEB_PAGE_AUDIO, "Transport tuning", false),
    SECTION(SEC20, WEB_PAGE_DDNS, "Service", true),
    SECTION(SEC21, WEB_PAGE_DDNS, "Timing", false),
    SECTION(SEC22, WEB_PAGE_KEYER, "Keying", false),
    SECTION(SEC23, WEB_PAGE_KEYER, "Sidetone", false),
    SECTION(SEC24, WEB_PAGE_KEYER, "Keyer PTT", false),
    SECTION(SEC25, WEB_PAGE_KEYER, "Timing and speed pot", false),
    SECTION(SEC26, WEB_PAGE_IO, "Input", false),
    SECTION(SEC27, WEB_PAGE_IO, "Outputs", false),
    SECTION(SEC29, WEB_PAGE_WIFI, "Networks", false),
    SECTION(SEC30, WEB_PAGE_WIFI, "Slots 3 to 8", false),
    SECTION(SEC31, WEB_PAGE_LOGINS, "Primary account", false),
    SECTION(SEC32, WEB_PAGE_LOGINS, "Guest account", false),
};

/* Page headings in OpenRRC's own words. */
static const char *const PAGE_TITLES[WEB_PAGE_COUNT] = {
    "Network", "Radio", "Serial ports", "Audio", "Dynamic DNS", "Keyer", "Physical I/O", "Web logins", "Wi-Fi"
};

const char *web_layout_page_title(unsigned page) { return page < WEB_PAGE_COUNT ? PAGE_TITLES[page] : "Settings"; }

size_t web_layout_section_count(void) { return sizeof SECTIONS / sizeof SECTIONS[0]; }

const struct web_section *web_layout_section(size_t index) { return index < sizeof SECTIONS / sizeof SECTIONS[0] ? &SECTIONS[index] : NULL; }
