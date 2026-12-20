/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tests for adpcm.c: optional compatibility table vectors, hand-derived vectors, round trips. */
#include <math.h>

#include "audio/adpcm.h"
#include "fw_adpcm_vectors.h"
#include "test.h"

static void test_tables_match_reference(void)
{
    CHECK_EQ_INT(FW_ADPCM_STEP_COUNT, ADPCM_STEP_COUNT);
    for (unsigned i = 0; i < ADPCM_STEP_COUNT; ++i) {
        CHECK_EQ_INT(FW_ADPCM_STEP[i], adpcm_step(i));
    }
    CHECK_EQ_INT(0, adpcm_step(ADPCM_STEP_COUNT));
    CHECK_EQ_INT(0, FW_ADPCM_STEP_PAD);
    for (unsigned i = 0; i < ADPCM_ADJUST_COUNT; ++i) {
        CHECK_EQ_INT(FW_ADPCM_INDEX_ADJUST[i], adpcm_index_adjust(i));
    }
}

static void test_init_and_set_state(void)
{
    struct adpcm_state s = {55, 1234};
    adpcm_init(&s);
    CHECK_EQ_INT(0, s.index);
    CHECK_EQ_INT(0, s.predictor);
    adpcm_set_state(&s, 40, -1000);
    CHECK_EQ_INT(40, s.index);
    CHECK_EQ_INT(-1000, s.predictor);
    adpcm_set_state(&s, 89, 5);
    CHECK_EQ_INT(88, s.index);
    adpcm_set_state(&s, 200, 5);
    CHECK_EQ_INT(88, s.index);
}

static void test_encode_hand_vectors(void)
{
    struct adpcm_state s;
    adpcm_init(&s);
    /* step 7: diff 100 >= 7 -> bits 4,2,1; delta = 0 + 7 + 3 + 1 = 11; index 0 + 8 */
    CHECK_EQ_INT(7, adpcm_encode(&s, 100));
    CHECK_EQ_INT(11, s.predictor);
    CHECK_EQ_INT(8, s.index);
    /* diff 0 is positive and codes to 0: delta = step >> 3 */
    adpcm_init(&s);
    CHECK_EQ_INT(0, adpcm_encode(&s, 0));
    CHECK_EQ_INT(0, s.predictor);
    CHECK_EQ_INT(0, s.index);
    /* negative: sign bit, magnitude coded as for +100 */
    adpcm_init(&s);
    CHECK_EQ_INT(15, adpcm_encode(&s, -100));
    CHECK_EQ_INT(-11, s.predictor);
    /* index floors at 0 */
    adpcm_init(&s);
    CHECK_EQ_INT(1, adpcm_encode(&s, 2));
    CHECK_EQ_INT(0, s.index);
}

static void test_decode_hand_vectors(void)
{
    struct adpcm_state s;
    adpcm_init(&s);
    CHECK_EQ_INT(11, adpcm_decode(&s, 7));
    CHECK_EQ_INT(8, s.index);
    /* high bits of the code are ignored */
    adpcm_init(&s);
    CHECK_EQ_INT(11, adpcm_decode(&s, 0xf7));
    /* saturation at both ends, index ceiling 88 */
    adpcm_set_state(&s, 88, 30000);
    CHECK_EQ_INT(32767, adpcm_decode(&s, 7));
    CHECK_EQ_INT(88, s.index);
    adpcm_set_state(&s, 88, -30000);
    CHECK_EQ_INT(-32768, adpcm_decode(&s, 15));
}

static void test_encoder_tracks_decoder(void)
{
    struct adpcm_state enc, dec;
    unsigned seed = 12345u;
    adpcm_init(&enc);
    adpcm_init(&dec);
    for (int n = 0; n < 20000; ++n) {
        int16_t x;
        if (n % 997 < 40) {
            x = (n & 1) ? 32767 : -32768;   /* full-scale steps drive saturation */
        } else {
            seed = seed * 1103515245u + 12345u;
            x = (int16_t)((int)((seed >> 16) % 6000u) - 3000);
        }
        uint8_t code = adpcm_encode(&enc, x);
        CHECK(code < 16);
        CHECK_EQ_INT(enc.predictor, adpcm_decode(&dec, code));
        CHECK_EQ_INT(enc.index, dec.index);
        if (test_failures) {
            return;
        }
    }
}

static void test_sine_round_trip(void)
{
    static const double pi = 3.14159265358979323846;
    struct adpcm_state enc, dec;
    double sig = 0, err = 0;
    adpcm_init(&enc);
    adpcm_init(&dec);
    for (int n = 0; n < 8000; ++n) {
        double v = 12000.0 * sin(2.0 * pi * 440.0 * n / 8000.0);
        int16_t x = (int16_t)v;
        int16_t y = adpcm_decode(&dec, adpcm_encode(&enc, x));
        if (n >= 200) {
            sig += (double)x * x;
            err += (double)(x - y) * (x - y);
        }
    }
    CHECK(err * 100.0 < sig);   /* better than 20 dB SNR */
}

int main(void)
{
    RUN(test_tables_match_reference);
    RUN(test_init_and_set_state);
    RUN(test_encode_hand_vectors);
    RUN(test_decode_hand_vectors);
    RUN(test_encoder_tracks_decoder);
    RUN(test_sine_round_trip);
    return test_report("adpcm");
}
