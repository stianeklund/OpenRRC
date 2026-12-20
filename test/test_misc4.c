/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/util/crc.h"
#include "../src/io/adc.h"
#include "../src/io/cw_pot.h"
#include "../src/io/usb_ptt.h"
#include "../src/keyer/baudot.h"
#include "../src/system/firmware_update.h"
#include "test.h"

static void test_crc(void)
{
    const uint8_t s[] = "123456789";
    CHECK_EQ_INT(0x31c3, crc16_xmodem(s, 9));
    CHECK_EQ_INT(0x2dfd2d88u, crc32_raw(s, 9));
    CHECK_EQ_INT(crc32_raw(s, 9), crc32_update(crc32_update(0, s, 4), s + 4, 5));
}
static void test_adc_pot(void)
{
    CHECK_EQ_INT(1, adc_hardware_revision(49));
    CHECK_EQ_INT(2, adc_hardware_revision(50));
    CHECK_EQ_INT(4, adc_hardware_revision(270));   /* revision 5 band: 271..306 */
    CHECK_EQ_INT(5, adc_hardware_revision(271));
    CHECK_EQ_INT(5, adc_hardware_revision(306));
    CHECK_EQ_INT(6, adc_hardware_revision(307));
    CHECK_EQ_INT(8, adc_hardware_revision(1020));
    CHECK_EQ_INT(0, adc_hardware_revision(1021));
    /* Supply sense: 4 mV steps at the pin, 825 at full scale; the same as the scaled form 20625 / 25575 for every reading. */
    CHECK_EQ_INT(0, adc_supply_value(0));
    CHECK_EQ_INT(825, adc_supply_value(ADC_MAX_RAW));
    for (uint32_t raw = 0; raw <= ADC_MAX_RAW; ++raw)
        CHECK_EQ_INT((int)(raw * 20625u / 25575u), (int)adc_supply_value(raw));
    CHECK_EQ_INT(5, cw_pot_classify(170, 255));
    CHECK_EQ_INT(255, cw_pot_classify(171, 255));
    CHECK_EQ_INT(4, cw_pot_classify(570, 255));
    CHECK_EQ_INT(3, cw_pot_classify(600, 255));
    CHECK_EQ_INT(2, cw_pot_classify(950, 255));
    CHECK_EQ_INT(1, cw_pot_classify(985, 255));
    CHECK_EQ_INT(0, cw_pot_classify(1016, 255));
}
static void test_cw_pot_leds_follow_the_board_revision(void)
{
    struct cw_pot_pin_write w[CW_POT_LED_PINS];

    cw_pot_led_pin_writes(5, 1, w);          /* all three lit on an early board: X high on P4.28, Z on P1.19 */
    CHECK_EQ_INT(4, w[0].port); CHECK_EQ_INT(28, w[0].bit); CHECK(w[0].level);
    CHECK_EQ_INT(1, w[1].port); CHECK_EQ_INT(25, w[1].bit); CHECK(w[1].level);
    CHECK_EQ_INT(1, w[2].port); CHECK_EQ_INT(19, w[2].bit); CHECK(w[2].level);
    cw_pot_led_pin_writes(5, 8, w);          /* later board: X is active low on P0.28, Z on P0.22 */
    CHECK_EQ_INT(0, w[0].port); CHECK(!w[0].level);
    CHECK_EQ_INT(0, w[2].port); CHECK_EQ_INT(22, w[2].bit);
    cw_pot_led_pin_writes(9, 8, w);          /* no such profile: everything off */
    CHECK(w[0].level); CHECK(!w[1].level); CHECK(!w[2].level);
}
static void test_usb(void)
{
    struct usb_ptt u;
    usb_ptt_init(&u, NULL, NULL);
    u.ptt_source = USB_PORT_COM2; u.cw_source = USB_PORT_COM0;
    usb_ptt_port_lines(&u, USB_PORT_COM2, true, true);
    CHECK_EQ_INT(1, usb_ptt_get(&u));
    CHECK_EQ_INT(0, usb_ptt_get_shadow(&u));
    CHECK_EQ_INT(0, usb_cw_get(&u));
    usb_ptt_port_lines(&u, USB_PORT_COM0, true, false);
    CHECK_EQ_INT(1, usb_cw_get(&u));
    usb_ptt_fsk_rts(&u, true);
    CHECK_EQ_INT(1, usb_ptt_get_shadow(&u));
}
struct out { unsigned count; bool level; };
static void pin(void *ctx, unsigned out, bool high)
{
    struct out *o = ctx; (void)out; ++o->count; o->level = high;
}
static void test_baudot(void)
{
    struct out out = {0};
    struct baudot b = {0}; b.out_mode[0] = 6;
    const struct baudot_hal h = {&out, pin, NULL};
    baudot_init(&b, &h);
    CHECK(out.level);
    CHECK_EQ_INT(1, baudot_enqueue(&b, 1));
    baudot_tick(&b); CHECK(!out.level);
    for (int i = 0; i < 22; ++i) baudot_tick(&b);
    CHECK(out.level);
    for (int i = 0; i < 22; ++i) baudot_tick(&b);
    CHECK(!out.level);
    for (int i = 0; i < 32; ++i) CHECK_EQ_INT(i, baudot_enqueue(&b, (int16_t)i));
    CHECK_EQ_INT(-1, baudot_enqueue(&b, 7));
}
static void test_vectors(void)
{
    uint8_t b[32] = {1,0,0,0,2};
    firmware_update_patch_vectors(b);
    uint32_t sum = 0;
    for (unsigned i = 0; i < 32; i += 4)
        sum += (uint32_t)b[i] | (uint32_t)b[i+1] << 8 | (uint32_t)b[i+2] << 16 | (uint32_t)b[i+3] << 24;
    CHECK_EQ_INT(0, sum);
}
int main(void)
{
    RUN(test_crc); RUN(test_adc_pot); RUN(test_cw_pot_leds_follow_the_board_revision); RUN(test_usb); RUN(test_baudot); RUN(test_vectors);
    return test_report("misc4");
}
