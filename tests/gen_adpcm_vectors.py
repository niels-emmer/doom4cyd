#!/usr/bin/env python3
"""Write ADPCM test vectors for tests/adpcm_decode_test.c (the C-side decoder check).

Each record: i16 predictor, u8 step_index, u8 pad, u32 nsamples, nibble bytes,
nsamples expected signed 8-bit samples (from the Python decoder).
"""
import math
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools", "wadpack"))
import wadpack as W  # noqa: E402


def main(path):
    signals = [
        [0] * 32,
        [int(100 * math.sin(i * 0.09)) for i in range(500)],
        [int(60 * math.sin(i * 0.31) + 40 * math.sin(i * 0.05)) for i in range(300)],
        [127, -128] * 40,
        [0, 1, 2, 3, 4, 5, -1, -2, -3, 100, -100, 127, -128],
    ]
    out = bytearray()
    for sig in signals:
        predictor, step_index, nibbles = W.adpcm_encode(sig)
        decoded = W.adpcm_decode(predictor, step_index, nibbles, len(sig))
        out += struct.pack("<hBB I", predictor, step_index, 0, len(sig))
        out += nibbles
        out += bytes(d & 0xFF for d in decoded)
    with open(path, "wb") as f:
        f.write(out)
    print(f"wrote {path} ({len(out)} bytes, {len(signals)} vectors)")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "tests", "adpcm_vectors.bin"))
