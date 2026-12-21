/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web/web_text.h"
#include "radio/program_modes.h"
#include "util/fmt.h"


struct web_opt {
    const char *value;
    const char *caption;
};

static const char *const LABELS[SETTING_COUNT] = {
    [SETTING_UNIT_ID] = "Unit name (shown in the banner)",
    [SETTING_DHCP] = "DHCP",
    [SETTING_IP] = "IP address",
    [SETTING_NETMASK] = "Netmask",
    [SETTING_GATEWAY] = "Gateway",
    [SETTING_DNSSERVER] = "DNS server",
    [SETTING_ETH_T] = "Ethernet link mode",
    [SETTING_IP_INTERFACE] = "IP interface",
    [SETTING_WEBUSR1] = "Web user (primary)",
    [SETTING_WEBPWD1] = "Web password (primary)",
    [SETTING_WEBUSR2] = "Web user (guest)",
    [SETTING_WEBPWD2] = "Web password (guest)",
    [SETTING_MODE] = "Program mode",
    [SETTING_CTRL_PANEL] = "Control panel",
    [SETTING_SIP_PASSWORD] = "SIP password",
    [SETTING_SIP_CONTACT] = "Radio unit address (SIP contact)",
    [SETTING_AUTO_CONNECT] = "Auto connect",
    [SETTING_AUDIO_Q] = "Audio quality",
    [SETTING_AUDIO_DUAL_RX] = "Dual Rx audio",
    [SETTING_AUDIO_SWAP_CH] = "Swap audio left/right channels",
    [SETTING_DACDIGVOL16] = "Codec output gain",
    [SETTING_INPPGA] = "Codec input gain",
    [SETTING_HIGH_FILTER] = "Codec input high-pass filter (Hz)",
    [SETTING_INPPREAMP] = "Codec input preamp",
    [SETTING_INP_ATTENUATION] = "Codec input attenuation",
    [SETTING_UART2_BAUD_RATE] = "COM0 baud rate",
    [SETTING_UART2_DATA_BITS] = "COM0 data bits",
    [SETTING_UART2_STOP_BITS] = "COM0 stop bits",
    [SETTING_UART2_PARITY] = "COM0 parity",
    [SETTING_UART2_TIMEOUT] = "COM0 character timeout (mode 3)",
    [SETTING_COM0_USB] = "Use USB COM port as COM0",
    [SETTING_UART0_MODE] = "COM1 mode",
    [SETTING_UART0_BAUD_RATE] = "COM1 baud rate",
    [SETTING_UART0_DATA_BITS] = "COM1 data bits",
    [SETTING_UART0_STOP_BITS] = "COM1 stop bits",
    [SETTING_UART0_PARITY] = "COM1 parity",
    [SETTING_UART0_RTS_CTS] = "COM1 RTS/CTS",
    [SETTING_UART0_TERMINATOR] = "COM1 terminator (hex)",
    [SETTING_COM1_USB] = "Use USB COM port as COM1",
    [SETTING_COM2_MODE] = "COM2 mode",
    [SETTING_COM2_BAUD_RATE] = "COM2 baud rate",
    [SETTING_COM2_DATA_BITS] = "COM2 data bits",
    [SETTING_COM2_STOP_BITS] = "COM2 stop bits",
    [SETTING_COM2_PARITY] = "COM2 parity",
    [SETTING_COM2_TERMINATOR] = "COM2 terminator (hex)",
    [SETTING_COM2_USB] = "Use USB COM port as COM2",
    [SETTING_COM3_MODE] = "COM3 mode (extra USB port, USB-COMFSK)",
    [SETTING_CMD_PORT] = "UDP command port",
    [SETTING_AUDIO_PORT] = "UDP audio port",
    [SETTING_SIP_PORT] = "SIP port",
    [SETTING_HTTP_PORT] = "Web server port",
    [SETTING_TELNET_PORT] = "Telnet server port",
    [SETTING_JITTER_BUF_SIZE] = "Receive jitter buffer size",
    [SETTING_JITTER_DELAY] = "Receive jitter delay",
    [SETTING_AUDIO_PACKET_SIZE] = "Audio packet size (ms)",
    [SETTING_RTP_TX_MODE] = "RTP Tx mode",
    [SETTING_DIS_AT] = "Disable audio tones",
    [SETTING_AUDIO_TONE_DB] = "Audio tone level, -dB (0-70)",
    [SETTING_IP_IDENTIFICATION] = "IP identification in Morse",
    [SETTING_FULL_DUPLEX] = "Full duplex",
    [SETTING_PTT_OFF_MUTE_DELAY] = "PTT-off mute delay",
    [SETTING_TYPE_OF_SERVICE] = "IP type of service (decimal)",
    [SETTING_YAESU_POWER_ON_OFF] = "Yaesu power on/off",
    [SETTING_ANTENNA_SWITCH_PORT] = "UDP antenna-switch port",
    [SETTING_CMD_PORT_MIN_DATA_SIZE] = "UDP command minimum data size",
    [SETTING_COMMON_NETWORK] = "Use common network settings",
    [SETTING_CHECK_INTERVAL] = "DDNS check interval (minutes)",
    [SETTING_HOST_SELECT] = "DDNS service",
    [SETTING_HOST_NAME_OWN] = "DDNS host name",
    [SETTING_USERNAME] = "DDNS username",
    [SETTING_PASSWD] = "DDNS password",
    [SETTING_ENABLE] = "Keyer enabled",
    [SETTING_SPEED_WPM] = "Speed, WPM (0 or 10-40)",
    [SETTING_IAMBIC] = "Iambic mode",
    [SETTING_PADDLE_REVERSE] = "Paddle reverse",
    [SETTING_WEIGHT] = "Dah length, tenths of a dit (25-40, 30 = 1:3)",
    [SETTING_SIDE_TONE_HZ] = "Sidetone, Hz (0 or 300-1500)",
    [SETTING_SIDE_TONE_DB] = "Sidetone level, -dB (0-50)",
    [SETTING_LF_DELAY_MS] = "Lead-in delay, ms (0-500)",
    [SETTING_KEY_DELAY_MS] = "Key delay, ms (0-250)",
    [SETTING_K_PTT_AS_PTT] = "Keyer operates PTT",
    [SETTING_KEYER_PTT_TAIL_DELAY] = "PTT tail delay, ms (0-999)",
    [SETTING_SPEED_POT_MIN] = "Speed pot minimum, WPM (5-99)",
    [SETTING_SPEED_POT_MAX] = "Speed pot maximum, WPM (5-99)",
    [SETTING_IN0_MODE] = "IN0 mode",
    [SETTING_OUT0_MODE_RADIO] = "OUT0 mode",
    [SETTING_OUT0_MODE_PANEL] = "OUT0 mode",
    [SETTING_OUT0_ON_OFF] = "OUT0 on/off",
    [SETTING_OUT1_MODE_RADIO] = "OUT1 mode",
    [SETTING_OUT1_MODE_PANEL] = "OUT1 mode",
    [SETTING_OUT1_ON_OFF] = "OUT1 on/off",
    [SETTING_OUT2_MODE_RADIO] = "OUT2 mode",
    [SETTING_OUT2_MODE_PANEL] = "OUT2 mode",
    [SETTING_OUT2_ON_OFF] = "OUT2 on/off",
    [SETTING_USB_RTS_AS_PTT] = "USB RTS as PTT",
    [SETTING_USB_DTR_AS_CW] = "USB DTR as CW",
    [SETTING_PING_ENABLE] = "Ping watchdog",
    [SETTING_PING_IP_ADDR] = "IP address to ping",
    [SETTING_PING_INTERVAL] = "Ping interval (s)",
    [SETTING_PING_START_DELAY] = "Ping startup delay (s)",
    [SETTING_PING_FAIL_COUNT_REBOOT] = "Failed pings before restart",
    [SETTING_WIFI_SSID1] = "1: Network SSID",
    [SETTING_WIFI_PSK1] = "1: Passphrase (PSK)",
    [SETTING_WIFI_SSID2] = "2: Network SSID",
    [SETTING_WIFI_PSK2] = "2: Passphrase (PSK)",
    [SETTING_WIFI_SSID3] = "3: Network SSID",
    [SETTING_WIFI_PSK3] = "3: Passphrase (PSK)",
    [SETTING_WIFI_SSID4] = "4: Network SSID",
    [SETTING_WIFI_PSK4] = "4: Passphrase (PSK)",
    [SETTING_WIFI_SSID5] = "5: Network SSID",
    [SETTING_WIFI_PSK5] = "5: Passphrase (PSK)",
    [SETTING_WIFI_SSID6] = "6: Network SSID",
    [SETTING_WIFI_PSK6] = "6: Passphrase (PSK)",
    [SETTING_WIFI_SSID7] = "7: Network SSID",
    [SETTING_WIFI_PSK7] = "7: Passphrase (PSK)",
    [SETTING_WIFI_SSID8] = "8: Network SSID",
    [SETTING_WIFI_PSK8] = "8: Passphrase (PSK)",
};

static const struct web_opt OPT_YESNO[] = {
    {"0", "No"},
    {"1", "Yes"},
};

static const struct web_opt OPT_USB_MAP[] = {
    {"0", "Disabled"},
    {"2", "COM 0"},
    {"3", "COM 1"},
    {"1", "COM 2"},
};

static const struct web_opt OPT_ETH[] = {
    {"0", "Auto"},
    {"5", "Auto, prefer 10 Mbit"},
    {"1", "10 Mbit half duplex"},
    {"2", "10 Mbit full duplex"},
    {"3", "100 Mbit half duplex"},
    {"4", "100 Mbit full duplex"},
};

static const struct web_opt OPT_IP_IFACE[] = {
    {"0", "Auto, prefer Ethernet"},
    {"1", "Ethernet"},
};

static const struct web_opt OPT_AUDIO_Q[] = {
    {"0", "0 - alaw 8 kHz"},
    {"1", "1 - Linear 12 bits 8 kHz"},
    {"2", "2 - Linear 16 bits 8 kHz"},
    {"3", "3 - alaw 12 kHz"},
    {"4", "4 - Linear 12 bits 12 kHz"},
    {"5", "5 - Linear 16 bits 12 kHz"},
    {"6", "6 - alaw 16 kHz"},
    {"7", "7 - Linear 12 bits 16 kHz"},
    {"8", "8 - Linear 16 bits 16 kHz"},
    {"9", "9 - alaw 24 kHz"},
    {"10", "10 - Linear 12 bits 24 kHz"},
    {"11", "11 - Linear 16 bits 24 kHz"},
    {"12", "12 - IMA ADPCM 4 bits 8 kHz"},
    {"13", "13 - IMA ADPCM 4 bits 16 kHz"},
};

static const struct web_opt OPT_COM3[] = {
    {"0", "Off"},
    {"8", "Mode 8: WinKeyer"},
    {"10", "Mode 10: Baudot RTTY"},
};

static const char *const OPT_BAUD[] = {
    "200", "300", "600", "1200", "2400", "4800",
    "9600", "19200", "38400", "48000", "57600", "64000",
};

static const char *const OPT_DATA_BITS[] = {"5", "6", "7", "8"};
static const char *const OPT_STOP_BITS[] = {"1", "2"};

static const struct web_opt OPT_PARITY[] = {
    {"0", "0 - None"},
    {"1", "1 - Odd"},
    {"2", "2 - Even"},
    {"3", "3 - Always 1 (mark)"},
    {"4", "4 - Always 0 (space)"},
};

static const struct web_opt OPT_RTP_TX[] = {
    {"0", "Normal"},
    {"1", "Continuous"},
    {"2", "Squelch"},
};

static const char *const OPT_PKT_MS[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "20", "40",
};

static const struct web_opt OPT_CHECK_INTERVAL[] = {
    {"0", "Off"}, {"10", "10"}, {"20", "20"}, {"30", "30"}, {"40", "40"},
    {"50", "50"}, {"60", "60"}, {"180", "180"}, {"600", "600"}, {"1440", "1440"},
};

static const struct web_opt OPT_DDNS_HOST[] = {
    {"0", "members.dyndns.org"},
    {"1", "Custom"},
};

static const struct web_opt OPT_IAMBIC[] = {
    {"0", "Squeeze keyer, old style"},
    {"1", "Iambic A"},
    {"2", "Iambic B"},
    {"3", "Iambic B with automatic character space"},
};

static const struct web_opt OPT_IN0[] = {
    {"0", "I/O"},
    {"1", "Keyer"},
    {"2", "PTT"},
};

static const struct web_opt OPT_HPF[] = {
    {"0", "82"}, {"1", "102"}, {"2", "131"}, {"3", "163"},
    {"4", "204"}, {"5", "261"}, {"6", "327"}, {"7", "408"},
};

static const struct web_opt OPT_PING[] = {
    {"0", "No"},
    {"1", "On, test only"},
    {"2", "On, restart on failure"},
};

static const struct web_opt OPT_OUT0_PANEL[] = {
    {"3", "Connect"},
    {"1", "Keyer"},
};

static const struct web_opt OPT_OUT12_PANEL[] = {
    {"0", "I/O"},
    {"1", "Keyer"},
};

static const struct web_opt OPT_OUT_RADIO[] = {
    {"0", "I/O"},
    {"1", "Keyer"},
    {"2", "PTT"},
    {"3", "Connect"},
    {"4", "On/Off"},
    {"5", "Keyer PTT"},
    {"6", "Baudot RTTY 45 baud"},
    {"7", "Baudot RTTY 45 baud, inverted"},
};

static const struct web_opt OPT_COM2_MINI_PANEL[] = {
    {"0", "Off"},
    {"8", "Mode 8: WinKeyer"},
};

static const struct web_opt OPT_COM2_FULL[] = {
    {"0", "Off"},
    {"9", "Parallel to COM0"},
    {"1", "Mode 1: one character at a time (not recommended)"},
    {"2", "Mode 2: Icom CI-V"},
    {"3", "Mode 3: character timeout"},
    {"4", "Mode 4: Kenwood, Yaesu, Elecraft"},
    {"5", "Mode 5: user-defined terminator"},
    {"8", "Mode 8: WinKeyer"},
};

static const struct web_opt OPT_UART0_PANEL[] = {
    {"0", "Off"},
    {"1", "Mode 1: one character at a time (not recommended)"},
    {"2", "Mode 2: Icom CI-V"},
    {"3", "Mode 3: character timeout"},
    {"4", "Mode 4: Kenwood, Yaesu, Elecraft"},
    {"5", "Mode 5: user-defined terminator"},
    {"6", "Mode 6: CAT to COM2, local"},
    {"7", "Mode 7: CAT to COM2, remote"},
    {"8", "Mode 8: WinKeyer"},
};

static const struct web_opt OPT_UART0_RADIO[] = {
    {"0", "Off"},
    {"1", "Mode 1: one character at a time (not recommended)"},
    {"2", "Mode 2: Icom CI-V"},
    {"3", "Mode 3: character timeout"},
    {"4", "Mode 4: Kenwood, Yaesu, Elecraft"},
    {"5", "Mode 5: user-defined terminator"},
    {"6", "Mode 6: CAT to COM2, local"},
    {"7", "Mode 7: CAT to COM2, local and remote"},
    {"11", "Mode 11: CAT info from COM2, local and remote"},
};

static bool emit_pair(const char *val, const char *cap,
                      char *value, size_t value_cap, char *caption, size_t caption_cap)
{
    if (value == NULL || caption == NULL || value_cap == 0 || caption_cap == 0) {
        return false;
    }
    (void)fmt_snprintf(value, value_cap, "%s", val);
    (void)fmt_snprintf(caption, caption_cap, "%s", cap);
    return true;
}

static bool emit_table(const struct web_opt *tab, size_t count, size_t index,
                       char *value, size_t value_cap, char *caption, size_t caption_cap)
{
    if (index >= count) {
        return false;
    }
    return emit_pair(tab[index].value, tab[index].caption, value, value_cap, caption, caption_cap);
}

static bool emit_same(const char *const *tab, size_t count, size_t index,
                      char *value, size_t value_cap, char *caption, size_t caption_cap)
{
    if (index >= count) {
        return false;
    }
    return emit_pair(tab[index], tab[index], value, value_cap, caption, caption_cap);
}

const char *web_text_label(enum settings_id id)
{
    if ((unsigned)id >= (unsigned)SETTING_COUNT) {
        return NULL;
    }
    return LABELS[id];
}

bool web_text_option(const struct web_text_params *p, enum settings_id id, size_t index,
                     char *value, size_t value_cap, char *caption, size_t caption_cap)
{
    const struct web_text_params defaults = {false, false, 0};
    const struct web_text_params *cfg = p != NULL ? p : &defaults;

    switch (id) {
    case SETTING_DHCP:
    case SETTING_CTRL_PANEL:
    case SETTING_AUTO_CONNECT:
    case SETTING_AUDIO_SWAP_CH:
    case SETTING_INPPREAMP:
    case SETTING_INP_ATTENUATION:
    case SETTING_COM0_USB:
    case SETTING_UART0_RTS_CTS:
    case SETTING_COM1_USB:
    case SETTING_COM2_USB:
    case SETTING_DIS_AT:
    case SETTING_IP_IDENTIFICATION:
    case SETTING_FULL_DUPLEX:
    case SETTING_YAESU_POWER_ON_OFF:
    case SETTING_COMMON_NETWORK:
    case SETTING_ENABLE:
    case SETTING_PADDLE_REVERSE:
    case SETTING_K_PTT_AS_PTT:
        return emit_table(OPT_YESNO, sizeof OPT_YESNO / sizeof OPT_YESNO[0], index, value, value_cap, caption, caption_cap);

    case SETTING_USB_RTS_AS_PTT:
    case SETTING_USB_DTR_AS_CW:
        return emit_table(OPT_USB_MAP, sizeof OPT_USB_MAP / sizeof OPT_USB_MAP[0], index, value, value_cap, caption, caption_cap);

    case SETTING_ETH_T:
        return emit_table(OPT_ETH, sizeof OPT_ETH / sizeof OPT_ETH[0], index, value, value_cap, caption, caption_cap);

    case SETTING_IP_INTERFACE:
        return emit_table(OPT_IP_IFACE, sizeof OPT_IP_IFACE / sizeof OPT_IP_IFACE[0], index, value, value_cap, caption, caption_cap);

    case SETTING_AUDIO_Q:
        return emit_table(OPT_AUDIO_Q, sizeof OPT_AUDIO_Q / sizeof OPT_AUDIO_Q[0], index, value, value_cap, caption, caption_cap);

    case SETTING_AUDIO_DUAL_RX:
        return emit_table(OPT_YESNO, (cfg->product_id & 4u) != 0 ? 2u : 1u, index, value, value_cap, caption, caption_cap);

    case SETTING_COM3_MODE:
        return emit_table(OPT_COM3, sizeof OPT_COM3 / sizeof OPT_COM3[0], index, value, value_cap, caption, caption_cap);

    case SETTING_UART2_BAUD_RATE:
    case SETTING_UART0_BAUD_RATE:
    case SETTING_COM2_BAUD_RATE:
        return emit_same(OPT_BAUD, sizeof OPT_BAUD / sizeof OPT_BAUD[0], index, value, value_cap, caption, caption_cap);

    case SETTING_UART2_DATA_BITS:
    case SETTING_UART0_DATA_BITS:
    case SETTING_COM2_DATA_BITS:
        return emit_same(OPT_DATA_BITS, sizeof OPT_DATA_BITS / sizeof OPT_DATA_BITS[0], index, value, value_cap, caption, caption_cap);

    case SETTING_UART2_STOP_BITS:
    case SETTING_UART0_STOP_BITS:
    case SETTING_COM2_STOP_BITS:
        return emit_same(OPT_STOP_BITS, sizeof OPT_STOP_BITS / sizeof OPT_STOP_BITS[0], index, value, value_cap, caption, caption_cap);

    case SETTING_UART2_PARITY:
    case SETTING_UART0_PARITY:
    case SETTING_COM2_PARITY:
        return emit_table(OPT_PARITY, sizeof OPT_PARITY / sizeof OPT_PARITY[0], index, value, value_cap, caption, caption_cap);

    case SETTING_RTP_TX_MODE:
        return emit_table(OPT_RTP_TX, cfg->is_panel ? 2u : 3u, index, value, value_cap, caption, caption_cap);

    case SETTING_JITTER_BUF_SIZE: {
        char buf[8];
        if (index >= 15u) {
            return false;
        }
        (void)fmt_snprintf(buf, sizeof buf, "%u", (unsigned)(index + 2u));
        return emit_pair(buf, buf, value, value_cap, caption, caption_cap);
    }

    case SETTING_JITTER_DELAY: {
        char buf[8];
        if (index >= 16u) {
            return false;
        }
        (void)fmt_snprintf(buf, sizeof buf, "%u", (unsigned)(index + 1u));
        return emit_pair(buf, buf, value, value_cap, caption, caption_cap);
    }

    case SETTING_AUDIO_PACKET_SIZE:
        return emit_same(OPT_PKT_MS, sizeof OPT_PKT_MS / sizeof OPT_PKT_MS[0], index, value, value_cap, caption, caption_cap);

    case SETTING_CHECK_INTERVAL:
        return emit_table(OPT_CHECK_INTERVAL, sizeof OPT_CHECK_INTERVAL / sizeof OPT_CHECK_INTERVAL[0],
                          index, value, value_cap, caption, caption_cap);

    case SETTING_HOST_SELECT:
        return emit_table(OPT_DDNS_HOST, sizeof OPT_DDNS_HOST / sizeof OPT_DDNS_HOST[0], index, value, value_cap, caption, caption_cap);

    case SETTING_IAMBIC:
        return emit_table(OPT_IAMBIC, sizeof OPT_IAMBIC / sizeof OPT_IAMBIC[0], index, value, value_cap, caption, caption_cap);

    case SETTING_IN0_MODE:
        return emit_table(OPT_IN0, sizeof OPT_IN0 / sizeof OPT_IN0[0], index, value, value_cap, caption, caption_cap);

    case SETTING_HIGH_FILTER:
        return emit_table(OPT_HPF, sizeof OPT_HPF / sizeof OPT_HPF[0], index, value, value_cap, caption, caption_cap);

    case SETTING_PING_ENABLE:
        return emit_table(OPT_PING, sizeof OPT_PING / sizeof OPT_PING[0], index, value, value_cap, caption, caption_cap);

    case SETTING_OUT0_MODE_PANEL:
        return emit_table(OPT_OUT0_PANEL, cfg->mini_variant ? 1u : 2u, index, value, value_cap, caption, caption_cap);

    case SETTING_OUT1_MODE_PANEL:
    case SETTING_OUT2_MODE_PANEL:
        return emit_table(OPT_OUT12_PANEL, cfg->mini_variant ? 1u : 2u, index, value, value_cap, caption, caption_cap);

    case SETTING_OUT0_MODE_RADIO:
    case SETTING_OUT1_MODE_RADIO:
    case SETTING_OUT2_MODE_RADIO:
        return emit_table(OPT_OUT_RADIO,
                          cfg->mini_variant ? 1u : sizeof OPT_OUT_RADIO / sizeof OPT_OUT_RADIO[0],
                          index, value, value_cap, caption, caption_cap);

    case SETTING_COM2_MODE:
        if (cfg->mini_variant) {
            return emit_table(OPT_COM2_MINI_PANEL, cfg->is_panel ? 2u : 1u, index, value, value_cap, caption, caption_cap);
        }
        return emit_table(OPT_COM2_FULL, cfg->is_panel ? 8u : 7u, index, value, value_cap, caption, caption_cap);

    case SETTING_UART0_MODE:
        if (cfg->is_panel) {
            if (cfg->mini_variant && index >= 2u) {
                ++index;
            }
            return emit_table(OPT_UART0_PANEL, sizeof OPT_UART0_PANEL / sizeof OPT_UART0_PANEL[0],
                              index, value, value_cap, caption, caption_cap);
        }
        return emit_table(OPT_UART0_RADIO, sizeof OPT_UART0_RADIO / sizeof OPT_UART0_RADIO[0],
                          index, value, value_cap, caption, caption_cap);

    case SETTING_MODE: {
        char val[8];
        if ((cfg->product_id & 1u) == 0 && index >= 6u) {
            ++index;
        }
        if (index >= PROGRAM_MODE_COUNT) {
            return false;
        }
        (void)fmt_snprintf(val, sizeof val, "%u", (unsigned)index);
        return emit_pair(val, program_mode_name((uint8_t)index), value, value_cap, caption, caption_cap);
    }

    default:
        return false;
    }
}
