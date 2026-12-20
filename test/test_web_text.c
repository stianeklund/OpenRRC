/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Setup row captions and drop-down option tables. */
#include "web/web_text.h"

#include <stddef.h>
#include <string.h>

#include "test.h"

static size_t count_options(const struct web_text_params *p, enum settings_id id)
{
    char val[32], cap[64];
    size_t n = 0;

    while (web_text_option(p, id, n, val, sizeof val, cap, sizeof cap)) {
        CHECK(val[0] != '\0');
        CHECK(cap[0] != '\0');
        CHECK(strlen(cap) < sizeof cap - 1u);   /* not cut at the 64-byte buffer of the settings page */
        ++n;
        CHECK(n < 64u);
    }
    return n;
}

static void test_every_setting_has_a_label(void)
{
    for (unsigned i = 0; i < SETTING_COUNT; ++i) {
        const char *lbl = web_text_label((enum settings_id)i);
        CHECK(lbl != NULL);
        CHECK(lbl[0] != '\0');
    }
    CHECK(web_text_label(SETTING_COUNT) == NULL);
    CHECK_EQ_STR("DDNS check interval (minutes)", web_text_label(SETTING_CHECK_INTERVAL));
    CHECK_EQ_STR("DHCP", web_text_label(SETTING_DHCP));
    CHECK_EQ_STR("Program mode", web_text_label(SETTING_MODE));
    CHECK_EQ_STR("Speed, WPM (0 or 10-40)", web_text_label(SETTING_SPEED_WPM));
    CHECK_EQ_STR("Radio unit address (SIP contact)", web_text_label(SETTING_SIP_CONTACT));
}

static void test_text_fields_return_no_options(void)
{
    const struct web_text_params p = {false, false, 0};
    char val[32], cap[64];

    CHECK(!web_text_option(&p, SETTING_UNIT_ID, 0, val, sizeof val, cap, sizeof cap));
    CHECK(!web_text_option(&p, SETTING_IP, 0, val, sizeof val, cap, sizeof cap));
    CHECK(!web_text_option(&p, SETTING_OUT0_ON_OFF, 0, val, sizeof val, cap, sizeof cap));
    CHECK(!web_text_option(&p, SETTING_WIFI_SSID1, 0, val, sizeof val, cap, sizeof cap));
}

static void test_product_id_gates_aurora_and_dual_rx(void)
{
    const struct web_text_params base = {false, false, 0};
    const struct web_text_params aurora = {false, false, 1};
    const struct web_text_params dual = {false, false, 4};
    char val[32], cap[64];

    /* SETTING_MODE skips "6 - Aurora" when product_id bit 0 is 0. */
    CHECK_EQ_INT(20, (int)count_options(&base, SETTING_MODE));   /* 0..19 without Aurora, and OpenRRC mode 20 */
    CHECK(web_text_option(&base, SETTING_MODE, 6, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("7", val);
    CHECK_EQ_STR("7 - Icom IC-R2500, IC-2725", cap);

    CHECK_EQ_INT(21, (int)count_options(&aurora, SETTING_MODE));
    CHECK(web_text_option(&aurora, SETTING_MODE, 6, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("6", val);
    CHECK_EQ_STR("6 - Aurora", cap);

    /* SETTING_AUDIO_DUAL_RX shows "Yes" only when product_id bit 2 is set. */
    CHECK_EQ_INT(1, (int)count_options(&base, SETTING_AUDIO_DUAL_RX));
    CHECK_EQ_INT(2, (int)count_options(&dual, SETTING_AUDIO_DUAL_RX));
    CHECK(web_text_option(&dual, SETTING_AUDIO_DUAL_RX, 1, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("1", val);
    CHECK_EQ_STR("Yes", cap);
}

static void test_role_and_mini_variant_gates(void)
{
    const struct web_text_params radio = {false, false, 0};
    const struct web_text_params panel = {true, false, 0};
    const struct web_text_params mini_panel = {true, true, 0};
    const struct web_text_params mini_radio = {false, true, 0};
    char val[32], cap[64];

    CHECK_EQ_INT(3, (int)count_options(&radio, SETTING_RTP_TX_MODE));
    CHECK_EQ_INT(2, (int)count_options(&panel, SETTING_RTP_TX_MODE));

    CHECK_EQ_INT(8, (int)count_options(&radio, SETTING_OUT0_MODE_RADIO));
    CHECK_EQ_INT(1, (int)count_options(&mini_radio, SETTING_OUT0_MODE_RADIO));
    CHECK_EQ_INT(2, (int)count_options(&panel, SETTING_OUT0_MODE_PANEL));
    CHECK_EQ_INT(1, (int)count_options(&mini_panel, SETTING_OUT0_MODE_PANEL));
    CHECK_EQ_INT(2, (int)count_options(&panel, SETTING_OUT1_MODE_PANEL));
    CHECK_EQ_INT(1, (int)count_options(&mini_panel, SETTING_OUT2_MODE_PANEL));

    CHECK_EQ_INT(7, (int)count_options(&radio, SETTING_COM2_MODE));
    CHECK_EQ_INT(8, (int)count_options(&panel, SETTING_COM2_MODE));
    CHECK_EQ_INT(2, (int)count_options(&mini_panel, SETTING_COM2_MODE));
    CHECK_EQ_INT(1, (int)count_options(&mini_radio, SETTING_COM2_MODE));

    /* uart0Mode on mini panel skips index 2 ("Mode 2: Icom CI-V"). */
    CHECK_EQ_INT(9, (int)count_options(&panel, SETTING_UART0_MODE));
    CHECK_EQ_INT(8, (int)count_options(&mini_panel, SETTING_UART0_MODE));
    CHECK(web_text_option(&mini_panel, SETTING_UART0_MODE, 2, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("3", val);
    CHECK_EQ_STR("Mode 3: character timeout", cap);

    CHECK_EQ_INT(9, (int)count_options(&radio, SETTING_UART0_MODE));
    CHECK(web_text_option(&radio, SETTING_UART0_MODE, 8, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("11", val);
    CHECK_EQ_STR("Mode 11: CAT info from COM2, local and remote", cap);
    CHECK(web_text_option(&panel, SETTING_COM2_MODE, 1, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("9", val);
    CHECK_EQ_STR("Parallel to COM0", cap);
}

static void test_numeric_and_enum_ranges(void)
{
    const struct web_text_params p = {false, false, 0};
    char val[32], cap[64];

    CHECK_EQ_INT(14, (int)count_options(&p, SETTING_AUDIO_Q));
    CHECK(web_text_option(&p, SETTING_AUDIO_Q, 13, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("13", val);
    CHECK_EQ_STR("13 - IMA ADPCM 4 bits 16 kHz", cap);

    CHECK_EQ_INT(12, (int)count_options(&p, SETTING_UART2_BAUD_RATE));
    CHECK_EQ_INT(4, (int)count_options(&p, SETTING_UART2_DATA_BITS));
    CHECK_EQ_INT(2, (int)count_options(&p, SETTING_UART2_STOP_BITS));
    CHECK_EQ_INT(5, (int)count_options(&p, SETTING_UART2_PARITY));
    CHECK(web_text_option(&p, SETTING_UART2_PARITY, 3, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("3", val);
    CHECK_EQ_STR("3 - Always 1 (mark)", cap);
    CHECK(web_text_option(&p, SETTING_PING_ENABLE, 2, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("2", val);
    CHECK_EQ_STR("On, restart on failure", cap);
    CHECK_EQ_INT(15, (int)count_options(&p, SETTING_JITTER_BUF_SIZE));
    CHECK(web_text_option(&p, SETTING_JITTER_BUF_SIZE, 0, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("2", val);
    CHECK_EQ_INT(16, (int)count_options(&p, SETTING_JITTER_DELAY));
    CHECK(web_text_option(&p, SETTING_JITTER_DELAY, 0, val, sizeof val, cap, sizeof cap));
    CHECK_EQ_STR("1", val);
    CHECK_EQ_INT(12, (int)count_options(&p, SETTING_AUDIO_PACKET_SIZE));
    CHECK_EQ_INT(10, (int)count_options(&p, SETTING_CHECK_INTERVAL));
    CHECK_EQ_INT(8, (int)count_options(&p, SETTING_HIGH_FILTER));
    CHECK_EQ_INT(4, (int)count_options(&p, SETTING_USB_RTS_AS_PTT));
    CHECK_EQ_INT(3, (int)count_options(&p, SETTING_COM3_MODE));
}

int main(void)
{
    RUN(test_every_setting_has_a_label);
    RUN(test_text_fields_return_no_options);
    RUN(test_product_id_gates_aurora_and_dual_rx);
    RUN(test_role_and_mini_variant_gates);
    RUN(test_numeric_and_enum_ranges);
    return test_report("web_text");
}
