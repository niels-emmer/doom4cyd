# Development

Everything needed to build, flash, debug and release doom4cyd. Architecture and the "why" of each
part live in [ARCHITECTURE.md](ARCHITECTURE.md) and [DECISIONS.md](DECISIONS.md).

## Prerequisites

- **Docker** with the `espressif/idf:release-v6.2` image (`docker pull espressif/idf:release-v6.2`,
  ~8 GB). The firmware is always built in a **container volume**, never on a bind mount: Docker
  Desktop on macOS truncates files written in parallel to bind mounts.
- **python3** (host) — the WAD packer, tests and bench scripts only use the standard library.
- `pyserial` for the console/screenshot scripts — present in the pipx venv of esptool on this
  machine: `~/.local/pipx/venvs/esptool/bin/python scripts/console.py`. Install it anywhere else
  with `pip install pyserial`.
- `cc` (clang on macOS, gcc on Linux) for the C decoder test.
- **esptool** on the host (`~/.local/bin/esptool`) — Docker cannot see `/dev/cu.usbserial-*`.
  Note: invoke the wrapper itself, not `python3 ~/.local/bin/esptool.py` (that runs the host python
  without the esptool package).

## Firmware

```sh
scripts/fw-build.sh          # build in the IDF container volume -> firmware/build/*.bin
scripts/fwflash.sh           # flash bootloader + partition table + app (default serial port)
scripts/fwflash.sh /dev/cu.usbserial-XXXX firmware/build/wad.bin   # also flash the WAD image at 0xB0000
```

`fw-build.sh` copies `firmware/` into the named volume `doom4cyd-firmware-build` (keeping
`build/` and `managed_components/` between runs), deletes `sdkconfig` so `sdkconfig.defaults`
wins, runs `idf.py build`, and copies `doom4cyd.bin`, `bootloader.bin`, `partition-table.bin` to
`firmware/build/`. A warm incremental build takes ~20 s.

Flash offsets must match `firmware/partitions.csv`: bootloader `0x1000`, partition table
`0x8000`, app `0x10000`, WAD `0xB0000`. The saves partition (`0x3F8000`) is never touched by
`fwflash.sh`.

If the build fails with `app partition is too small`, the app outgrew 640 KB — trim code or move
the WAD start (the packer enforces the partition size it is given).

### Serial console

The CH340 on this board is quirky (see the field guide): the RX path only delivers bytes while
**both DTR and RTS are asserted**, opening the port resets the board, and to reset without landing
in ROM download mode IO0 (DTR) must be deasserted while EN (RTS) pulses.

```sh
~/.local/pipx/venvs/esptool/bin/python scripts/console.py 6      # reset (normal boot) + capture 6 s
~/.local/pipx/venvs/esptool/bin/python scripts/screenshot.py docs/img/e1m1.png
```

`console.py` prints the boot log and app logs (115200 baud). A healthy boot ends with
`R_InitBuffer:` then `fps=…` every 5 seconds. The debug hooks are listed in ARCHITECTURE.md:
`?` prints status, `p` dumps a frame, and the letters `w a s d q e f space m t` act as keys.

`screenshot.py` resets, sends optional keys, asks for a frame (`p`), decodes the base64 dump and
writes a 320×240 PNG exactly as the panel shows it (4/3 upscale into the 320×213 window; the
palette comes from the dump's LUT). Keys are tokens: `use fire menu map wait`, or single letters.

### Touch calibration

First boot (no valid `tcal` blob in NVS) or holding **BOOT** at power-on runs the wizard: four
crosshairs in glass coordinates (20,20), (300,20), (300,220), (20,220). Each tap is the median of
five raw samples, then the wizard validates that every tap maps back within 40 px. To force it:

```sh
# hold BOOT while the board resets, e.g. press-and-hold, then reset with a console script
```

A board that ran other firmware (older partition layout) may hold NVS bytes from it; the
`CAL2` magic rejects those, so the wizard appears once.

## WAD image

```sh
docker build -t doom4cyd-gbawadutil tools/gbawadutil          # once (Qt6 in Ubuntu 24.04)
python3 tools/wadpack/wadpack.py --docker-image doom4cyd-gbawadutil --out firmware/build/wad.bin
```

On Linux with Qt6 installed you can build the tool natively instead:
`tools/gbawadutil/build.sh`, then `--gbawadutil tools/gbawadutil/GbaWadUtil/GbaWadUtil`.

The packer prints a size report and fails if the image does not fit `--max-bytes` (default
3,440,640 = 0x348000). Useful flags for experiments: `--drop-maps E1M9`, `--no-adpcm`,
`--keep-music`, `--any-wad` (skip the shareware hash check — tests only).

Expected output today (image 3,418,184 bytes, spare 22,456):

```
saved: demos -44,026, music -314,521, sfx -376,088, shareware prune -54,944, stubbed screens -110,721
```

## Host tests

```sh
scripts/test.sh
```

- `tests/test_wadpack.py` — python `unittest` on the packer: ADPCM round-trip, resampler, SFX
  encoding, the cut rules on a synthetic WAD, WAD read/write, and (when `firmware/build/wad.bin`
  exists) the real image: size, all nine maps, expected lumps, ADPCM headers, no music bank.
- `tests/adpcm_decode_test.c` — the firmware's `port/adpcm.h` decoder against vectors produced by
  the packer's encoder (`tests/gen_adpcm_vectors.py`); compiled with the host `cc` by `test.sh`.

## Board-side checklist after a change

1. `scripts/fw-build.sh` (0 errors), `scripts/test.sh` (all pass).
2. Flash, reset, read the console: no `I_Error`, `fps=` lines appear.
3. `scripts/screenshot.py` the title; navigate with keys to E1M1; check the frame looks right.
4. Touch path: user play-test (calibration wizard if the magic changed), overlay layout, USE/FIRE.
5. Save: menu → SAVE GAME → slot shows "GAME SAVED.", reset, LOAD GAME shows the slot label.
6. Audio: `?` status → `audio: dac_writes` grows at ~43/s, `sfx_started` grows when firing,
   `voices_active` ≥ 1, `peak` non-zero. Acoustic check needs a speaker on `SPEAK`.

## CI (`.github/workflows/ci.yml`)

Two jobs: `host-tests` (ubuntu-latest, `scripts/test.sh`) and `firmware` (container
`espressif/idf:release-v6.2`): apt-install Qt6, build GbaWadUtil natively, `idf.py build`, run the
packer with the native binary, run the unit tests again (the image test now sees `wad.bin`), and
assert the flasher artefacts: manifest offsets (4096 / 32768 / 65536 / 720896), sizes fit their
partitions, partition-table labels `nvs factory wad saves`, and `docs/flasher/bin/wad.bin` is
byte-identical to the freshly packed image (the packer is deterministic across Docker and CI).

## Release runbook

1. Bump the version in `docs/flasher/manifest.json` (`version`), `docs/flasher/index.html`
   (`v0.1.0` badge, hero meta, title/og tags) and the README if it names a version.
2. From a clean `main`: `scripts/fw-build.sh`;
   `python3 tools/wadpack/wadpack.py --docker-image doom4cyd-gbawadutil --out firmware/build/wad.bin`.
3. Copy the four artefacts into the flasher:
   `cp firmware/build/{bootloader.bin,partition-table.bin,doom4cyd.bin,wad.bin} docs/flasher/bin/`.
4. Verify locally: `python3 -m http.server -d docs/flasher 8000` → `http://localhost:8000/`
   (button live), `manifest.json` and every `bin/` file return 200, `scripts/test.sh` passes.
5. Commit, push to `main` (the Pages workflow deploys `docs/flasher/` again), verify the live URLs:
   `curl -sI https://niels-emmer.github.io/doom4cyd/{index.html,manifest.json,bin/wad.bin,…}` → 200.
6. Tag `vX.Y.Z` and push the tag; create the GitHub release with the four bins attached.

## Gotchas worth remembering

- Using one SPI device with the same CS pin as another steals the GPIO-matrix routing; keep display
  (SPI2) and touch (SPI3) apart.
- The panel ignores `MADCTL`; never "fix" orientation with `esp_lcd_panel_mirror` — it is done in
  the scaler (`display.c`) and in the glass-coordinate helpers (`ui.c`).
- All direct-drawn UI must go through the glass-coordinate helpers (`ui_fill_glass`, `row_span`);
  `display_fill_rect` writes panel columns directly.
- Do not prune lumps on a guess: entering NEW GAME crashed on a missing `M_EPI2` once. Add a
  screenshot step before dropping anything.
- `SaveSRAM`/`LoadSRAM` in the vendored `gba_functions.h` were no-ops upstream; keep them wired to
  `port/sram.c` or saves silently stop persisting (the engine still shows "GAME SAVED.").
- The DAC continuous write length must be 4-byte aligned (anything else plays at half speed or
  deadlocks, without an error).
- `CONFIG_ESP_TASK_WDT_INIT=n`: the Doom task never blocks, so the core-1 idle task never runs.
  Don't re-enable the task watchdog without feeding it.
- `scripts/test.sh` skips the WAD-image test when `firmware/build/wad.bin` is absent (that is why
  CI runs the unit tests twice: before and after packing).
