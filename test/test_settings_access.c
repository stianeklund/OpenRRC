/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings accessors for the fields that are not in the setup table, and the offset enums. */
#include <stdint.h>
#include <string.h>

#include "settings/settings.h"
#include "test.h"

static void test_offset_enum_matches_table(void)
{
    for (unsigned i = 0; i < SETTING_COUNT; ++i)
        CHECK(settings_field((enum settings_id)i) != NULL);
    CHECK_EQ_INT(settings_field(SETTING_MODE)->offset, SETTING_OFFSET_MODE);
    CHECK_EQ_INT(settings_field(SETTING_ENABLE)->offset, SETTING_OFFSET_ENABLE);
    CHECK_EQ_INT(settings_field(SETTING_UART0_TERMINATOR)->offset, SETTING_OFFSET_UART0_TERMINATOR);
    CHECK_EQ_INT(settings_field(SETTING_OUT2_MODE_PANEL)->offset, SETTING_OFFSET_OUT2_MODE_PANEL);
    CHECK_EQ_INT(settings_field(SETTING_WIFI_SSID1)->offset, SETTING_OFFSET_WIFI_SSID1);
    CHECK_EQ_INT(settings_field(SETTING_PING_ENABLE)->offset, SETTING_OFFSET_PING_ENABLE);
    CHECK_EQ_INT(settings_field(SETTING_DHCP)->offset, settings_off_dhcp);
    CHECK_EQ_INT(settings_field(SETTING_CTRL_PANEL)->offset, settings_off_device_type);
    CHECK_EQ_INT(settings_field(SETTING_COMMON_NETWORK)->offset, settings_off_common_enable);
    /* the three host strings are 33 bytes apart from the next field */
    CHECK_EQ_INT(settings_off_extern_host + SETTINGS_HOST_MAX + 1, settings_field(SETTING_DNSSERVER)->offset);
    CHECK_EQ_INT(settings_off_sip_own_host + SETTINGS_HOST_MAX + 1, settings_field(SETTING_SIP_CONTACT)->offset);
}

static void test_device_role(void)
{
    struct settings s;

    memset(&s, 0, sizeof s);
    CHECK(!settings_is_control_panel(&s));
    CHECK_EQ_INT(SETTINGS_DEVICE_ROLE_RADIO, settings_device_role(&s));
    for (unsigned v = 1; v < 256; ++v) {
        s.raw[settings_off_device_type] = (uint8_t)v;
        CHECK(settings_is_control_panel(&s));
        CHECK_EQ_INT(SETTINGS_DEVICE_ROLE_CONTROL, settings_device_role(&s));
    }
    s.raw[settings_off_device_type] = 0;
    CHECK(!settings_is_control_panel(&s));
}

static void test_identity_values(void)
{
    struct settings s;
    static const uint8_t mac[6] = {1, 2, 3, 4, 5, 6};

    memset(&s, 0, sizeof s);
    s.raw[settings_off_serial] = 0x78;
    s.raw[settings_off_serial + 1] = 0x56;
    s.raw[settings_off_serial + 2] = 0x34;
    s.raw[settings_off_serial + 3] = 0x92;
    s.raw[settings_off_product_id] = 0x04;
    s.raw[settings_off_product_id + 3] = 0x81;
    memcpy(&s.raw[settings_off_mac], mac, 6);
    CHECK(settings_get_serial(&s) == 0x92345678u);
    CHECK(settings_get_product_id(&s) == 0x81000004u);
    CHECK(settings_mac(&s) == &s.raw[settings_off_mac]);
    CHECK(memcmp(settings_mac(&s), mac, 6) == 0);

    CHECK(!settings_usb_serial_fixed(&s));
    settings_set_usb_serial_fixed(&s, true);
    CHECK_EQ_INT(1, s.raw[settings_off_usb_serial]);
    CHECK(settings_usb_serial_fixed(&s));
    s.raw[settings_off_usb_serial] = 0x80;
    CHECK(settings_usb_serial_fixed(&s));
    settings_set_usb_serial_fixed(&s, false);
    CHECK_EQ_INT(0, s.raw[settings_off_usb_serial]);
}

static void test_sip_strings(void)
{
    struct settings s;

    memset(&s, 0, sizeof s);
    memcpy(&s.raw[settings_off_sip_user], "1258", 5);
    memcpy(&s.raw[settings_off_sip_marker], "x5atd", 6);
    memcpy(&s.raw[settings_off_sip_realm], "realm", 6);
    memcpy(&s.raw[settings_off_sip_caller_user], "caller", 7);
    memcpy(&s.raw[settings_off_sip_own_host], "host", 5);
    s.raw[settings_off_stun_server] = 's';
    CHECK_EQ_STR("1258", settings_sip_user(&s));
    CHECK_EQ_STR("x5atd", settings_sip_digest_secret(&s));
    CHECK_EQ_STR("realm", settings_sip_realm(&s));
    CHECK_EQ_STR("caller", settings_sip_caller_user(&s));
    CHECK((const uint8_t *)settings_sip_user(&s) == &s.raw[settings_off_sip_user]);

    settings_clear_sip_boot_names(&s);
    CHECK_EQ_INT(0, s.raw[settings_off_sip_own_host]);
    CHECK_EQ_INT(0, s.raw[settings_off_sip_caller_user]);
    CHECK_EQ_INT('o', s.raw[settings_off_sip_own_host + 1]);        /* only the first byte is cleared */
    CHECK_EQ_INT('a', s.raw[settings_off_sip_caller_user + 1]);
    CHECK_EQ_INT('s', s.raw[settings_off_stun_server]);             /* neighbours untouched */
    CHECK_EQ_STR("1258", settings_sip_user(&s));
}

static void test_host_strings(void)
{
    struct settings s;
    char out[SETTINGS_HOST_MAX + 1];
    char longest[SETTINGS_HOST_MAX + 2];

    memset(&s, 0xaa, sizeof s);
    settings_get_extern_host(&s, out);              /* 32 bytes copied as they are, the 33rd is the terminator */
    CHECK_EQ_INT(SETTINGS_HOST_MAX, strlen(out));
    CHECK_EQ_INT(0xaa, (uint8_t)out[SETTINGS_HOST_MAX - 1]);
    settings_get_stun_server(&s, out);
    CHECK_EQ_INT(SETTINGS_HOST_MAX, strlen(out));

    /* the set writes the text and its NUL only: older bytes after the NUL stay (the image is saved and checksummed) */
    memset(&s, 0, sizeof s);
    memset(&s.raw[settings_off_extern_host], 'x', SETTINGS_HOST_MAX + 1);
    CHECK(settings_set_extern_host(&s, "10.0.0.1"));
    CHECK(memcmp(&s.raw[settings_off_extern_host], "10.0.0.1\0xxxxxxxxxxxxxxxxxxxxxxxxx", SETTINGS_HOST_MAX + 1) == 0);
    settings_get_extern_host(&s, out);
    CHECK_EQ_STR("10.0.0.1", out);
    CHECK_EQ_INT(0, s.raw[settings_off_stun_server]);   /* the neighbour at +0x26 is not touched */

    memset(longest, 'h', SETTINGS_HOST_MAX);
    longest[SETTINGS_HOST_MAX] = '\0';
    CHECK(settings_set_extern_host(&s, longest));        /* 32 characters fit with their NUL in the 33 bytes */
    settings_get_extern_host(&s, out);
    CHECK_EQ_STR(longest, out);
    CHECK_EQ_INT(0, s.raw[settings_off_extern_host + SETTINGS_HOST_MAX]);

    memset(longest, 'g', SETTINGS_HOST_MAX + 1);
    longest[SETTINGS_HOST_MAX + 1] = '\0';
    CHECK(!settings_set_extern_host(&s, longest));       /* 33 characters: refused, nothing written */
    settings_get_extern_host(&s, out);
    CHECK(out[0] == 'h');
    CHECK_EQ_INT(0, s.raw[settings_off_extern_host + SETTINGS_HOST_MAX]);

    /* truncating store: cut at 32, zero padded, terminated */
    memset(&s, 0x77, sizeof s);
    settings_store_extern_host_truncated(&s, "1.2.3.4");
    CHECK(memcmp(&s.raw[settings_off_extern_host], "1.2.3.4\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", SETTINGS_HOST_MAX + 1) == 0);
    CHECK_EQ_INT(0x77, s.raw[settings_off_extern_host + SETTINGS_HOST_MAX + 1]);
    CHECK_EQ_INT(0x77, s.raw[settings_off_extern_host - 1]);
    memset(longest, 'q', SETTINGS_HOST_MAX + 1);
    longest[SETTINGS_HOST_MAX + 1] = '\0';
    settings_store_extern_host_truncated(&s, longest);
    CHECK_EQ_INT('q', s.raw[settings_off_extern_host + SETTINGS_HOST_MAX - 1]);
    CHECK_EQ_INT(0, s.raw[settings_off_extern_host + SETTINGS_HOST_MAX]);

    memset(&s, 0, sizeof s);
    CHECK(!settings_stun_server_configured(&s));
    s.raw[settings_off_stun_server] = 's';
    s.raw[settings_off_stun_server + 1] = 't';
    CHECK(settings_stun_server_configured(&s));
    settings_get_stun_server(&s, out);
    CHECK(out[0] == 's' && out[1] == 't' && out[2] == '\0');
    settings_clear_stun_server(&s);
    CHECK(!settings_stun_server_configured(&s));
    CHECK_EQ_INT('t', s.raw[settings_off_stun_server + 1]);   /* first byte only */
}

static void test_small_bytes(void)
{
    struct settings s;

    memset(&s, 0, sizeof s);
    s.raw[settings_off_sntp_server] = 192;
    s.raw[settings_off_sntp_server + 3] = 7;
    s.raw[settings_off_sntp_zone] = 0xfb;
    s.raw[settings_off_default_spk_volume] = 0x21;
    s.raw[settings_off_default_mic_volume] = 0x43;
    CHECK(settings_sntp_server(&s) == &s.raw[settings_off_sntp_server]);
    CHECK_EQ_INT(7, settings_sntp_server(&s)[3]);
    CHECK_EQ_INT(-5, settings_sntp_zone_hours(&s));
    CHECK_EQ_INT(0x21, settings_default_spk_volume(&s));
    CHECK_EQ_INT(0x43, settings_default_mic_volume(&s));

    CHECK_EQ_INT(0, settings_get_use_cw_pot(&s));
    settings_set_use_cw_pot(&s, 7);
    CHECK_EQ_INT(7, s.raw[settings_off_common_flag2]);
    CHECK_EQ_INT(7, settings_get_use_cw_pot(&s));

    CHECK(!settings_report_when_inactive(&s));
    settings_set_report_when_inactive(&s, true);
    CHECK_EQ_INT(1, s.raw[settings_off_report_when_inactive]);
    s.raw[settings_off_report_when_inactive] = 9;
    CHECK(settings_report_when_inactive(&s));
    settings_set_report_when_inactive(&s, false);
    CHECK_EQ_INT(0, s.raw[settings_off_report_when_inactive]);
}

/* The typed access the console now uses for the COM1 and keyer bytes returns the raw byte for every value and writes one byte. */
static void test_typed_byte_fields_match_raw(void)
{
    static const enum settings_id ids[] = {SETTING_UART0_MODE,  SETTING_UART0_RTS_CTS, SETTING_UART0_TERMINATOR, SETTING_COM2_MODE,
                                           SETTING_ETH_T,       SETTING_ENABLE,        SETTING_OUT2_MODE_RADIO,  SETTING_AUDIO_DUAL_RX,
                                           SETTING_COMMON_NETWORK};
    struct settings s;

    for (unsigned i = 0; i < sizeof ids / sizeof ids[0]; ++i) {
        const size_t off = settings_field(ids[i])->offset;

        for (unsigned v = 0; v < 256; ++v) {
            memset(&s, 0x5a, sizeof s);
            s.raw[off] = (uint8_t)v;
            CHECK_EQ_INT(v, settings_get_number(&s, ids[i]));
            settings_set_number(&s, ids[i], v ^ 0xffu);
            CHECK_EQ_INT(v ^ 0xffu, s.raw[off]);
            CHECK_EQ_INT(0x5a, s.raw[off - 1]);
            CHECK_EQ_INT(0x5a, s.raw[off + 1]);
        }
    }
}

int main(void)
{
    RUN(test_offset_enum_matches_table);
    RUN(test_device_role);
    RUN(test_identity_values);
    RUN(test_sip_strings);
    RUN(test_host_strings);
    RUN(test_small_bytes);
    RUN(test_typed_byte_fields_match_raw);
    return test_report("settings_access");
}
