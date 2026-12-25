#!/bin/sh
# Host tests: no board, no Docker needed (the WAD image test skips itself until it is built).
set -eu
cd "$(dirname "$0")/.."

echo "== python unit tests"
python3 -m unittest discover -s tests -p 'test_*.py' -v

echo "== ADPCM decoder (firmware C) against the packer's vectors"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
python3 tests/gen_adpcm_vectors.py "$TMP/vec.bin" >/dev/null
cc -O1 -Wall -Wextra -I firmware/components/doom/port tests/adpcm_decode_test.c -o "$TMP/adpcm_test"
"$TMP/adpcm_test" "$TMP/vec.bin"

echo "ALL HOST TESTS PASSED"
