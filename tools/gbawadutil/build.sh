#!/bin/sh
# Build the vendored GbaWadUtil (GBADoom's WAD preprocessor).
# Output: tools/gbawadutil/GbaWadUtil/GbaWadUtil, next to its data/ directory.
set -eu
cd "$(dirname "$0")/tools/GbaWadUtil"
QMAKE=${QMAKE:-qmake6}
mkdir -p build && cd build
"$QMAKE" ../GbaWadUtil.pro
make -j"$(nproc 2>/dev/null || sysctl -n hw.ncpu)"
ls -l ../../../GbaWadUtil/GbaWadUtil
