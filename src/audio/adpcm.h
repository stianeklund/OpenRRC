/* SPDX-License-Identifier: GPL-3.0-or-later */
/* IMA ADPCM codec of the RRC-1258.
 * 16-bit samples in, 4-bit codes out and back. Bit-exact with v2.95. */
#ifndef RRC_ADPCM_H
#define RRC_ADPCM_H

#include <stdint.h>

enum { ADPCM_INDEX_MAX = 88, ADPCM_STEP_COUNT = 89, ADPCM_ADJUST_COUNT = 16 };

/* One state per channel and direction. */
struct adpcm_state {
    uint8_t index;       /* 0..ADPCM_INDEX_MAX */
    int32_t predictor;   /* -32768..32767 */
};

/* index = 0, predictor = 0 */
void adpcm_init(struct adpcm_state *s);

/* Load the header values of a packet. The index is clamped to 0..88 (v2.95
 * does not check it and would read outside its step table). */
void adpcm_set_state(struct adpcm_state *s, uint8_t index, int16_t predictor);

/* Encode one sample to a 4-bit code (0..15) and advance the state. */
uint8_t adpcm_encode(struct adpcm_state *s, int16_t sample);

/* Decode one code (only the low 4 bits are used), advance the state, return the sample. */
int16_t adpcm_decode(struct adpcm_state *s, uint8_t code);

/* Table access for tests. */
uint16_t adpcm_step(unsigned index);
int8_t adpcm_index_adjust(unsigned code);

#endif
