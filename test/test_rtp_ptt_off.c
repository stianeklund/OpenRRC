/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PTT release on RTP timeout. */
#include "radio/rtp_ptt_off.h"

#include <stdio.h>
#include <string.h>

#include "test.h"

static struct {
    int cancels, clears, pulses, logs;
    uint8_t bracket[16];
    size_t bracket_len;
    uint8_t raw[32];
    size_t raw_len;
    int p326, p130; /* -1 untouched */
    char log[80];
} f;

static void h_cancel(void *c) { (void)c; ++f.cancels; }
static void h_clear(void *c) { (void)c; ++f.clears; }
static void h_bracket(void *c, const uint8_t *d, size_t n)
{
    (void)c;
    memcpy(f.bracket, d, n);
    f.bracket_len = n;
}
static void h_byte(void *c, uint8_t b)
{
    (void)c;
    f.raw[f.raw_len++] = b;
}
static void h_pin(void *c, enum rtp_ptt_off_pin p, bool v)
{
    (void)c;
    if (p == RTP_PTT_OFF_PIN_P326)
        f.p326 = v;
    else
        f.p130 = v;
}
static void h_pulse(void *c) { (void)c; ++f.pulses; }
static void h_log(void *c, uint8_t tag, const char *l)
{
    (void)tag;
    (void)c;
    ++f.logs;
    snprintf(f.log, sizeof f.log, "%s", l);
}

static const struct rtp_ptt_off_hal HAL = {NULL, h_cancel, h_clear, h_bracket, h_byte, h_pin, h_pulse, h_log};

static void run(uint8_t mode)
{
    struct rtp_ptt_off_config cfg = {false, mode, 38400, 0x22, true, NULL};
    memset(&f, 0, sizeof f);
    f.p326 = f.p130 = -1;
    rtp_ptt_off(&cfg, &HAL);
}

static void test_common_part(void)
{
    run(0);
    CHECK_EQ_INT(1, f.cancels);
    CHECK_EQ_INT(1, f.clears);
    CHECK_EQ_STR("ptt off: rtp timeout", f.log);
    CHECK_EQ_INT(0, f.p326);
    CHECK_EQ_INT(-1, f.p130);
    CHECK_EQ_INT(0, f.raw_len + f.bracket_len);
}

static void test_panel_does_nothing(void)
{
    struct rtp_ptt_off_config cfg = {true, 4, 9600, 0, false, NULL};
    memset(&f, 0, sizeof f);
    f.p326 = -1;
    rtp_ptt_off(&cfg, &HAL);
    CHECK_EQ_INT(0, f.logs);
    CHECK_EQ_INT(0, f.cancels);
    CHECK_EQ_INT(-1, f.p326);
}

static void test_per_mode(void)
{
    run(2);
    static const uint8_t head[4] = {0xfe, 0x11, 0x22, 0xfd};
    CHECK(f.bracket_len == 4 && memcmp(f.bracket, head, 4) == 0);
    CHECK_EQ_INT(-1, f.p326); /* the head frame replaces the pin write */
    struct rtp_ptt_off_config cfg = {false, 2, 19200, 0x00, false, NULL};
    memset(&f, 0, sizeof f);
    rtp_ptt_off(&cfg, &HAL);
    CHECK_EQ_INT(0x00, f.bracket[1]);
    CHECK_EQ_INT(0x00, f.bracket[2]);

    run(6);
    CHECK_EQ_INT(0, f.p326);
    CHECK_EQ_INT(0, f.p130);

    run(7);
    static const uint8_t ic2725[5] = {0xfe, 0x08, 0x08, 0x08, 0xfd};
    CHECK(f.raw_len == 5 && memcmp(f.raw, ic2725, 5) == 0);
    CHECK_EQ_INT(-1, f.p326);
    cfg = (struct rtp_ptt_off_config){false, 7, 38400, 0, false, NULL};
    memset(&f, 0, sizeof f);
    f.p326 = -1;
    rtp_ptt_off(&cfg, &HAL);
    CHECK_EQ_INT(0, f.raw_len);
    CHECK_EQ_INT(0, f.p326); /* other variant: plain pin */

    run(9);
    CHECK_EQ_INT(1, f.pulses);
    CHECK_EQ_INT(0, f.p326);
    run(13);
    CHECK_EQ_INT(1, f.pulses);
    CHECK_EQ_INT(0, f.p326);

    run(11);
    CHECK_EQ_INT(1, f.p326); /* E&M: output is inverted */

    run(12);
    CHECK_EQ_INT(18, f.raw_len);
    CHECK(memcmp(f.raw, "SWDS000000000100\r\n", 18) == 0);
    CHECK_EQ_INT(-1, f.p326);

    for (uint8_t m = 0; m < 20; ++m) {
        if (m == 2 || m == 6 || m == 7 || m == 9 || m == 11 || m == 12 || m == 13)
            continue;
        run(m);
        CHECK_EQ_INT(0, f.p326);
        CHECK_EQ_INT(0, f.pulses);
        CHECK_EQ_INT(-1, f.p130);
    }
}

int main(void)
{
    RUN(test_common_part);
    RUN(test_panel_does_nothing);
    RUN(test_per_mode);
    return test_report("rtp_ptt_off");
}
