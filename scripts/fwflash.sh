#!/bin/sh
# Flash the built firmware + packed WAD image on the host (Docker on macOS cannot see /dev/cu.*).
#
#   scripts/fwflash.sh [port] [wad.bin]
#
# Offsets must match firmware/partitions.csv: bootloader 0x1000, partition table 0x8000,
# app 0x10000, wad partition 0xb0000. The saves partition is left alone.
set -eu

cd "$(dirname "$0")/.."

PORT=${1:-/dev/cu.usbserial-2014310}
WAD=${2:-}
FLASH_SIZE=4MB
EXTRA=""
if [ -n "$WAD" ]; then
  EXTRA="0xB0000 $WAD"
fi

# shellcheck disable=SC2086
"$HOME/.local/bin/esptool" --chip esp32 -p "$PORT" -b 460800 \
  --before default-reset --after hard-reset \
  write-flash --flash-mode dio --flash-freq 40m --flash-size "$FLASH_SIZE" \
  0x1000 firmware/build/bootloader.bin \
  0x8000 firmware/build/partition-table.bin \
  0x10000 firmware/build/doom4cyd.bin \
  $EXTRA
