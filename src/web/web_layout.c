// SPDX-License-Identifier: GPL-3.0-or-later
/* Section table of the web UI: see web_layout.h. Every setting appears in exactly one section (test_web_layout). */
#include "web/web_layout.h"


/* Each page reads top to bottom in setup order: what the unit is and how it connects first, tuning last. */
static const enum settings_id NET_IF[] = {SETTING_COMMON_NETWORK, SETTING_IP_INTERFACE, SETTING_ETH_T};
static const enum settings_id NET_ADDR[] = {SETTING_DHCP, SETTING_IP, SETTING_NETMASK, SETTING_GATEWAY, SETTING_DNSSERVER};
/* SIP, audio, command: the order of the System status page. */
static const enum settings_id NET_PORTS[] = {SETTING_SIP_PORT, SETTING_AUDIO_PORT, SETTING_CMD_PORT, SETTING_HTTP_PORT, SETTING_TELNET_PORT, SETTING_ANTENNA_SWITCH_PORT};
static const enum settings_id NET_PING[] = {SETTING_PING_ENABLE, SETTING_PING_IP_ADDR, SETTING_PING_INTERVAL, SETTING_PING_START_DELAY, SETTING_PING_FAIL_COUNT_REBOOT};
static const enum settings_id NET_ADV[] = {SETTING_TYPE_OF_SERVICE, SETTING_CMD_PORT_MIN_DATA_SIZE};
static const enum settings_id RADIO_UNIT[] = {SETTING_UNIT_ID, SETTING_MODE, SETTING_CTRL_PANEL, SETTING_YAESU_POWER_ON_OFF};
static const enum settings_id RADIO_LINK[] = {SETTING_SIP_CONTACT, SETTING_SIP_PASSWORD, SETTING_AUTO_CONNECT};
static const enum settings_id COM0[] = {SETTING_UART2_BAUD_RATE, SETTING_UART2_DATA_BITS, SETTING_UART2_STOP_BITS, SETTING_UART2_PARITY, SETTING_UART2_TIMEOUT, SETTING_COM0_USB};
static const enum settings_id COM1[] = {SETTING_UART0_MODE, SETTING_UART0_BAUD_RATE, SETTING_UART0_DATA_BITS, SETTING_UART0_STOP_BITS, SETTING_UART0_PARITY, SETTING_UART0_RTS_CTS, SETTING_UART0_TERMINATOR, SETTING_COM1_USB};
static const enum settings_id COM2[] = {SETTING_COM2_MODE, SETTING_COM2_BAUD_RATE, SETTING_COM2_DATA_BITS, SETTING_COM2_STOP_BITS, SETTING_COM2_PARITY, SETTING_COM2_TERMINATOR, SETTING_COM2_USB};
static const enum settings_id COM3_USB[] = {SETTING_COM3_MODE, SETTING_USB_RTS_AS_PTT, SETTING_USB_DTR_AS_CW};
static const enum settings_id AUDIO_FMT[] = {SETTING_AUDIO_Q, SETTING_AUDIO_DUAL_RX, SETTING_AUDIO_SWAP_CH, SETTING_FULL_DUPLEX, SETTING_PTT_OFF_MUTE_DELAY};
/* Input chain first (gain, preamp or attenuation, high-pass filter), then the output. */
static const enum settings_id AUDIO_CODEC[] = {SETTING_INPPGA, SETTING_INPPREAMP, SETTING_INP_ATTENUATION, SETTING_HIGH_FILTER, SETTING_DACDIGVOL16};
/* The IP announcement in Morse plays at the audio tone level (cw_keyer.c), so it sits with the tones. */
static const enum settings_id AUDIO_TONES[] = {SETTING_DIS_AT, SETTING_AUDIO_TONE_DB, SETTING_IP_IDENTIFICATION};
static const enum settings_id AUDIO_RTP[] = {SETTING_AUDIO_PACKET_SIZE, SETTING_JITTER_BUF_SIZE, SETTING_JITTER_DELAY, SETTING_RTP_TX_MODE};
/* The check interval is the DDNS on/off switch, so it comes first. */
static const enum settings_id DDNS_SERVICE[] = {SETTING_CHECK_INTERVAL, SETTING_HOST_SELECT};
static const enum settings_id DDNS_ACCOUNT[] = {SETTING_HOST_NAME_OWN, SETTING_USERNAME, SETTING_PASSWD};
static const enum settings_id KEY_KEYING[] = {SETTING_ENABLE, SETTING_SPEED_WPM, SETTING_IAMBIC, SETTING_PADDLE_REVERSE, SETTING_WEIGHT};
static const enum settings_id KEY_SIDETONE[] = {SETTING_SIDE_TONE_HZ, SETTING_SIDE_TONE_DB};
static const enum settings_id KEY_PTT[] = {SETTING_K_PTT_AS_PTT, SETTING_KEYER_PTT_TAIL_DELAY};
static const enum settings_id KEY_TIMING[] = {SETTING_LF_DELAY_MS, SETTING_KEY_DELAY_MS, SETTING_SPEED_POT_MIN, SETTING_SPEED_POT_MAX};
static const enum settings_id IO_IN[] = {SETTING_IN0_MODE};
static const enum settings_id IO_OUT[] = {SETTING_OUT0_MODE_RADIO, SETTING_OUT0_MODE_PANEL, SETTING_OUT0_ON_OFF, SETTING_OUT1_MODE_RADIO, SETTING_OUT1_MODE_PANEL, SETTING_OUT1_ON_OFF, SETTING_OUT2_MODE_RADIO, SETTING_OUT2_MODE_PANEL, SETTING_OUT2_ON_OFF};
static const enum settings_id WIFI_MAIN[] = {SETTING_WIFI_SSID1, SETTING_WIFI_PSK1, SETTING_WIFI_SSID2, SETTING_WIFI_PSK2};
static const enum settings_id WIFI_MORE[] = {SETTING_WIFI_SSID3, SETTING_WIFI_PSK3, SETTING_WIFI_SSID4, SETTING_WIFI_PSK4, SETTING_WIFI_SSID5, SETTING_WIFI_PSK5, SETTING_WIFI_SSID6, SETTING_WIFI_PSK6, SETTING_WIFI_SSID7, SETTING_WIFI_PSK7, SETTING_WIFI_SSID8, SETTING_WIFI_PSK8};
static const enum settings_id LOGIN_PRIMARY[] = {SETTING_WEBUSR1, SETTING_WEBPWD1};
static const enum settings_id LOGIN_GUEST[] = {SETTING_WEBUSR2, SETTING_WEBPWD2};

#define SECTION(n, page, title, ddns, fold, note) {page, title, ddns, fold, note, n, sizeof n / sizeof n[0]}
#define PLAIN(n, page, title) SECTION(n, page, title, false, false, WEB_NOTE_NONE)
static const struct web_section SECTIONS[] = {
    PLAIN(NET_IF, WEB_PAGE_NETWORK, "Interface and sharing"),
    PLAIN(NET_ADDR, WEB_PAGE_NETWORK, "Addressing"),
    PLAIN(NET_PORTS, WEB_PAGE_NETWORK, "Ports"),
    SECTION(NET_PING, WEB_PAGE_NETWORK, "Connection monitoring (ping watchdog)", false, false, WEB_NOTE_PING),
    PLAIN(NET_ADV, WEB_PAGE_NETWORK, "Advanced"),
    PLAIN(RADIO_UNIT, WEB_PAGE_RADIO, "Unit and program mode"),
    PLAIN(RADIO_LINK, WEB_PAGE_RADIO, "Link to the other unit"),
    SECTION(COM0, WEB_PAGE_SERIAL, "COM0", false, false, WEB_NOTE_BAUD),
    PLAIN(COM1, WEB_PAGE_SERIAL, "COM1"),
    PLAIN(COM2, WEB_PAGE_SERIAL, "COM2"),
    PLAIN(COM3_USB, WEB_PAGE_SERIAL, "COM3 and USB control lines"),
    PLAIN(AUDIO_FMT, WEB_PAGE_AUDIO, "Quality and routing"),
    PLAIN(AUDIO_CODEC, WEB_PAGE_AUDIO, "Codec levels"),
    PLAIN(AUDIO_TONES, WEB_PAGE_AUDIO, "Tones"),
    PLAIN(AUDIO_RTP, WEB_PAGE_AUDIO, "Transport tuning"),
    SECTION(DDNS_SERVICE, WEB_PAGE_DDNS, "Service", true, false, WEB_NOTE_DDNS_SERVICE),
    SECTION(DDNS_ACCOUNT, WEB_PAGE_DDNS, "Host name and login", false, false, WEB_NOTE_DDNS_ACCOUNT),
    PLAIN(KEY_KEYING, WEB_PAGE_KEYER, "Keying"),
    PLAIN(KEY_SIDETONE, WEB_PAGE_KEYER, "Sidetone"),
    PLAIN(KEY_PTT, WEB_PAGE_KEYER, "Keyer PTT"),
    PLAIN(KEY_TIMING, WEB_PAGE_KEYER, "Timing and speed pot"),
    PLAIN(IO_IN, WEB_PAGE_IO, "Input"),
    SECTION(IO_OUT, WEB_PAGE_IO, "Outputs", false, false, WEB_NOTE_OUTPUTS),
    SECTION(WIFI_MAIN, WEB_PAGE_WIFI, "Networks", false, false, WEB_NOTE_WIFI),
    SECTION(WIFI_MORE, WEB_PAGE_WIFI, "More networks (slots 3 to 8)", false, true, WEB_NOTE_NONE),
    PLAIN(LOGIN_PRIMARY, WEB_PAGE_LOGINS, "Primary account"),
    PLAIN(LOGIN_GUEST, WEB_PAGE_LOGINS, "Guest account"),
};

/* Page headings in OpenRRC's own words. */
static const char *const PAGE_TITLES[WEB_PAGE_COUNT] = {
    "Network", "Radio", "Serial ports", "Audio", "Dynamic DNS", "Keyer", "Physical I/O", "Web logins", "Wi-Fi"
};

const char *web_layout_page_title(unsigned page) { return page < WEB_PAGE_COUNT ? PAGE_TITLES[page] : "Settings"; }

size_t web_layout_section_count(void) { return sizeof SECTIONS / sizeof SECTIONS[0]; }

const struct web_section *web_layout_section(size_t index) { return index < sizeof SECTIONS / sizeof SECTIONS[0] ? &SECTIONS[index] : NULL; }
