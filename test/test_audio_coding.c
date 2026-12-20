/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/audio/audio_coding.h"
#include "../src/sip/sip_msg.h"
#include "test.h"

static int rate_calls, hp_calls;
static uint16_t last_rate;
static void set_rate(void *c, uint16_t hz) { (void)c; ++rate_calls; last_rate = hz; }
static void hp(void *c) { (void)c; ++hp_calls; }

static void init(struct audio_coding *a)
{
    struct audio_coding_hal hal = {NULL, set_rate, hp, NULL, NULL, NULL};
    audio_coding_init(a, &hal);
    rate_calls = hp_calls = 0;
}

static void rates_follow_quality_groups(void)
{
    struct audio_coding a;
    init(&a);
    int expect[12] = {8000, 8000, 8000, 12000, 12000, 12000, 16000, 16000, 16000, 24000, 24000, 24000};
    for (int q = 0; q < 12; ++q) {
        CHECK_EQ_INT(q + 100, audio_coding_select(&a, q));
        CHECK_EQ_INT(expect[q], a.sample_rate_hz);
        CHECK_EQ_INT(expect[q] / 1000, a.rate_khz);
    }
    CHECK_EQ_INT(24000, last_rate);
    CHECK_EQ_INT(4, rate_calls);   /* reprogrammed only when the rate changes */
    CHECK_EQ_INT(12, hp_calls);
}

static char logged[256];
static void log_line(void *c, uint8_t tag, const char *line)
{
    (void)tag;
    (void)c;
    strncat(logged, line, sizeof logged - strlen(logged) - 2);
    strcat(logged, "|");
}

/* Lines of the coding routine; "108 (16 KHz)" is the boot line of a radio unit (Audio quality 8). */
static void selection_prints_the_firmware_lines(void)
{
    struct audio_coding a;
    struct audio_coding_hal hal = {NULL, set_rate, hp, NULL, log_line, NULL};
    audio_coding_init(&a, &hal);
    logged[0] = '\0';
    CHECK_EQ_INT(108, audio_coding_select(&a, 8));
    CHECK_EQ_INT(0, audio_coding_select(&a, 255));
    CHECK_EQ_STR("audio: coding 108, 16 kHz|audio: unknown audio coding, not changed|", logged);   /* OpenRRC wording, not v2.95 */
}

/* The rtpmap advertised for a quality must use the rate the selection programs. */
static void agrees_with_sdp_rtpmap_table(void)
{
    for (int q = 0; q < 12; ++q) {
        const char *map = sip_rtpmap_for_quality((uint8_t)q);
        char want[16];
        snprintf(want, sizeof want, "/%u", audio_coding_rate(q + 100));
        CHECK(strstr(map, want) != NULL);
    }
}

static void unknown_coding_changes_nothing(void)
{
    struct audio_coding a;
    init(&a);
    audio_coding_select(&a, 3);
    CHECK_EQ_INT(0, audio_coding_select(&a, 50));
    CHECK(a.unknown_coding_seen);
    CHECK_EQ_INT(103, a.coding);
    CHECK_EQ_INT(12000, a.sample_rate_hz);
}

static void packet_size_clamps(void)
{
    struct audio_coding a;
    init(&a);
    audio_coding_set_packet_ms(&a, 20);
    CHECK_EQ_INT(20, a.packet_ms);
    audio_coding_set_packet_ms(&a, 0);
    CHECK_EQ_INT(40, a.packet_ms);
    audio_coding_set_packet_ms(&a, 41);
    CHECK_EQ_INT(40, a.packet_ms);
}

static void coding_names_match_table(void)
{
    CHECK_EQ_STR("0 - alaw 8 kHz", audio_coding_name(100));
    CHECK_EQ_STR("8 - Linear 16 bits 16 kHz", audio_coding_name(108));
    CHECK_EQ_STR("12 - IMA ADPCM 4 bits 8 kHz", audio_coding_name(112));
    CHECK_EQ_STR("13 - IMA ADPCM 4 bits 16 kHz", audio_coding_name(113));
    CHECK(audio_coding_name(0) == NULL);
    CHECK(audio_coding_name(8) == NULL);
    CHECK(audio_coding_name(99) == NULL);
    CHECK(audio_coding_name(114) == NULL);
}

int main(void)
{
    RUN(rates_follow_quality_groups);
    RUN(agrees_with_sdp_rtpmap_table);
    RUN(unknown_coding_changes_nothing);
    RUN(packet_size_clamps);
    RUN(selection_prints_the_firmware_lines);
    RUN(coding_names_match_table);
    return test_report("audio_coding");
}
