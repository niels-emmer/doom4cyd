#!/bin/sh
# Build the firmware in a Docker container volume (never on a macOS bind mount: Docker Desktop
# truncates files written in parallel there). Artifacts land in firmware/build/.
#
#   scripts/fw-build.sh            build firmware
#   IMAGE=... scripts/fw-build.sh  use another espressif/idf tag
set -eu

cd "$(dirname "$0")/.."

VOLUME=doom4cyd-firmware-build
IMAGE=${IMAGE:-espressif/idf:release-v6.2}

docker volume inspect "$VOLUME" >/dev/null 2>&1 || docker volume create "$VOLUME" >/dev/null
mkdir -p firmware/build
rm -f firmware/build/doom4cyd.bin firmware/build/bootloader.bin firmware/build/partition-table.bin

docker run --rm \
  -e IDF_CCACHE_ENABLE=0 \
  -e IDF_CONFIGDEP_ENABLE=0 \
  -e IDF_GIT_SAFE_DIR=/opt/esp/idf \
  -v "$PWD/firmware:/src:ro" \
  -v "$VOLUME:/project" \
  -v "$PWD/firmware/build:/out" \
  -w /project \
  "$IMAGE" \
  bash -lc '
    set -e
    # Replace sources, keep the build cache and the managed components across runs.
    find /project -mindepth 1 -maxdepth 1 \
      ! -name build ! -name managed_components ! -name dependencies.lock \
      -exec rm -rf {} +
    cp -a /src/. /project/
    # sdkconfig is regenerated from sdkconfig.defaults every build; a persisted one silently
    # ignores changes to the defaults.
    rm -f /project/sdkconfig /project/sdkconfig.old
    idf.py build
    cp build/doom4cyd.bin build/bootloader/bootloader.bin build/partition_table/partition-table.bin /out/
  '

docker run --rm -v "$PWD/firmware/build:/out" alpine:3 \
  chown -R "$(id -u):$(id -g)" /out >/dev/null

ls -l firmware/build/doom4cyd.bin firmware/build/bootloader.bin firmware/build/partition-table.bin
