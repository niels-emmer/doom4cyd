// Host test: the firmware's IMA ADPCM decoder (firmware/components/doom/port/adpcm.h) must
// reproduce the reference decode of the packer's encoder (tools/wadpack/wadpack.py).
//
//   cc -I firmware/components/doom/port tests/adpcm_decode_test.c -o adpcm_test
//   adpcm_test <vectors.bin>
//
// vectors.bin is written by tests/gen_adpcm_vectors.py; record layout:
//   i16 predictor, u8 step_index, u8 pad, u32 nsamples, nsamples/2 rounded up nibble bytes,
//   nsamples expected signed 8-bit samples.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "adpcm.h"

static int16_t rd16(const uint8_t *p)
{
    return (int16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s vectors.bin\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) {
        perror(argv[1]);
        return 2;
    }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)len);
    if (!buf || fread(buf, 1, (size_t)len, f) != (size_t)len) {
        fprintf(stderr, "read failed\n");
        return 2;
    }
    fclose(f);

    int records = 0;
    int failures = 0;
    size_t off = 0;
    while (off + 8 <= (size_t)len) {
        const int16_t predictor = rd16(buf + off);
        const uint8_t step_index = buf[off + 2];
        const uint32_t nsamples = rd32(buf + off + 4);
        const size_t nbytes = (nsamples > 1) ? ((nsamples - 1 + 1) / 2) : 0;
        const size_t need = 8 + nbytes + nsamples;
        if (off + need > (size_t)len) {
            fprintf(stderr, "truncated record at %zu\n", off);
            return 2;
        }
        const uint8_t *nibbles = buf + off + 8;
        const int8_t *expected = (const int8_t *)(buf + off + 8 + nbytes);

        adpcm_state_t st = {.predictor = predictor, .step_index = step_index > 88 ? 88 : step_index};
        int bad = 0;
        for (uint32_t i = 0; i < nsamples; i++) {
            int got;
            if (i == 0) {
                got = st.predictor >> 8;
            } else {
                const uint32_t k = i - 1;
                const uint8_t byte = nibbles[k >> 1];
                const uint8_t nib = (k & 1) ? (uint8_t)(byte >> 4) : (uint8_t)(byte & 0x0F);
                got = adpcm_decode_sample(&st, nib);
            }
            if (got != expected[i]) {
                if (bad < 3) {
                    fprintf(stderr, "record %d sample %u: got %d want %d\n", records, i, got,
                            expected[i]);
                }
                bad++;
            }
        }
        records++;
        failures += bad;
        off += need;
    }
    free(buf);
    if (records == 0 || failures != 0) {
        fprintf(stderr, "FAIL: %d records, %d mismatches\n", records, failures);
        return 1;
    }
    printf("OK: %d ADPCM vectors match the packer's decode\n", records);
    return 0;
}
