#pragma once

#include <stdint.h>

// IMA ADPCM decoder shared by the mixer (i_audio.c) and the host test
// (tests/adpcm_decode_test.c). The encoder lives in tools/wadpack/wadpack.py; the tables here
// are identical to STEP_TABLE / INDEX_TABLE there.
//
// A packed DS* lump holds:
//   u16 format = 4, u16 rate = 11025, u32 nsamples, i16 initial predictor, u8 step index,
//   u8 pad, then nibbles (low nibble first). Sample 0 is the initial predictor >> 8; sample k
//   (k >= 1) is nibble k-1.

static const int16_t ADPCM_STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024,
    3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493,
    10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086,
    29794, 32767,
};
static const int8_t ADPCM_INDEX[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

typedef struct {
    int32_t predictor; // 16-bit sample domain
    uint8_t step_index;
} adpcm_state_t;

// Decode one nibble, updating the state; returns the signed 8-bit sample.
static inline int adpcm_decode_sample(adpcm_state_t *st, uint8_t nibble)
{
    const int step = ADPCM_STEP[st->step_index];
    int diff = step >> 3;
    if (nibble & 4) {
        diff += step;
    }
    if (nibble & 2) {
        diff += step >> 1;
    }
    if (nibble & 1) {
        diff += step >> 2;
    }
    if (nibble & 8) {
        st->predictor -= diff;
    } else {
        st->predictor += diff;
    }
    if (st->predictor > 32767) {
        st->predictor = 32767;
    } else if (st->predictor < -32768) {
        st->predictor = -32768;
    }
    int idx = (int)st->step_index + ADPCM_INDEX[nibble & 7];
    if (idx < 0) {
        idx = 0;
    } else if (idx > 88) {
        idx = 88;
    }
    st->step_index = (uint8_t)idx;
    return (int)(st->predictor >> 8);
}
