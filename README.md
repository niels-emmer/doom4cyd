# doom4cyd

**Doom (shareware, Episode 1) running natively on the Sunton ESP32-2432S028R "Cheap Yellow Display"** —
touch controls on the resistive screen, sound effects through the board's speaker amp, eight save
slots, and a one-click browser flasher.

[![CI](https://github.com/niels-emmer/doom4cyd/actions/workflows/ci.yml/badge.svg)](https://github.com/niels-emmer/doom4cyd/actions/workflows/ci.yml)

**Flash it:** <https://niels-emmer.github.io/doom4cyd/> (Chrome or Edge on a desktop, USB data cable,
original micro-USB CYD with an ILI9341 panel).

![The CYD running E1M1](docs/img/e1m1.png)

## What you get

| | |
|---|---|
| **Engine** | Real Doom: GBADoom, a Game Boy Advance port of PrBoom, reading shareware `DOOM1.WAD` v1.9 |
| **Maps** | All nine Episode 1 maps, including E1M8 and the secret E1M9 |
| **Screen** | 240×160 rendered, 4/3 nearest-neighbour upscale to 320×213 on the 320×240 panel, ~22–28 fps |
| **Controls** | Semi-transparent touch overlay: virtual stick, USE, RUN (toggle), STRAFE (toggle), FIRE, MENU and MAP corners; BOOT button opens the menu |
| **Calibration** | First-boot wizard (four taps) because resistive ranges differ per board; stored in NVS; hold BOOT at power-on to redo it |
| **Sound** | The original DMX sound effects (IMA ADPCM, 11 kHz), 8-voice mixer, ESP32 DAC2 (GPIO26) → 8002A amp |
| **Saving** | Eight save slots and the engine's settings in a 32 KB flash partition; saves survive power-off and re-flashes that leave the partition alone (uncheck *Erase device*) |
| **Engine features** | Title screen, episode + skill select, menu, automap, status bar, cheats, save/load |
| **Not included** | Music, demo playback, help/credits screens — cut to fit 4 MB of flash (the shareware WAD alone is 4.2 MB) |
| **Network** | None. No WiFi, no Bluetooth, no telemetry |

## Hardware

- Sunton **ESP32-2432S028R** — ESP32-WROOM-32, 4 MB flash, **no PSRAM**, ILI9341 320×240 SPI display,
  XPT2046 resistive touch, SC8002B/FM8002A speaker amplifier on DAC2 (GPIO26), CH340 USB-serial.
- The **original micro-USB board** with the **ILI9341** panel. CYD2USB clones with ST7789 or ILI9342
  panels are not supported (they show a white screen: wrong panel driver, not a dead board).
- A **speaker** on the board's 2-pin `SPEAK` connector (both pins are bridge outputs — never connect
  either to ground). Many units ship without one fitted.
- 5 V over USB. A weak port can brown out on a full-screen flush; a powered hub or 2 A supply fixes it.

## Controls

The overlay is drawn over the game by the display layer:

```
+------------------------------+------+
| MENU                         |  MAP |
+------------------------+-----+------+
|                        |    USE    |   hold: open doors, push switches, select
|   virtual stick        +-----------+
|   up/down = walk       |    RUN    |   toggle: always run
|   left/right = turn    +-----------+
|   (or strafe)          |   STRAFE  |   toggle: stick left/right strafes
|                        +-----------+
|                        |   FIRE    |   hold: shoot (also goes back a menu)
+------------------------+-----------+
```

- **MENU** (top-left) / **MAP** (top-right): Doom menu / automap.
- **BOOT** button: same as MENU; held at power-on it starts the touch calibration wizard.
- The engine's own mapping lives in `firmware/components/doom/engine/g_game.c` (`KEYD_*`): the stick
  emits the arrow keys, USE is `KEYD_A`, FIRE is `KEYD_B`, STRAFE emits `KEYD_L/R`, RUN drives the
  engine's `alwaysRun` setting.

## Flash it

1. Open <https://niels-emmer.github.io/doom4cyd/> in desktop **Chrome** or **Edge** (Web Serial).
2. Connect the board with a USB **data** cable, click **Install firmware**, pick the CH340 serial port.
   Leave **Erase device** checked on a board that ran other firmware — the partition layout changes,
   and erasing also wipes calibration and saves. On a board already running doom4cyd, uncheck it to
   keep both.
3. The board restarts to the title screen. On first boot it shows four crosshairs (top-left,
   top-right, bottom-right, bottom-left): tap each firmly. Then tap **USE** and start a new game.

The image carries bootloader, partition table, firmware and the packed WAD — 3.8 MB in one pass.
To flash the same thing by hand, see [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

## Build from source

Prerequisites: Docker (for the `espressif/idf:release-v6.2` image), `python3`, a C compiler for the
host tests, and about 9 GB of disk for the IDF image.

```sh
# 1. firmware (builds inside a Docker volume, artefacts land in firmware/build/)
scripts/fw-build.sh

# 2. the packed game data (GbaWadUtil runs in a Docker image built from tools/gbawadutil)
docker build -t doom4cyd-gbawadutil tools/gbawadutil
python3 tools/wadpack/wadpack.py --docker-image doom4cyd-gbawadutil --out firmware/build/wad.bin

# 3. flash firmware + WAD over USB (host-side esptool; Docker cannot see /dev/cu.*)
scripts/fwflash.sh /dev/cu.usbserial-XXXX firmware/build/wad.bin

# 4. host tests (no board needed)
scripts/test.sh
```

Bench tools: `scripts/console.py` (reset + capture the 115200 console), `scripts/screenshot.py`
(reset, optionally press keys, pull a frame over serial and write a PNG).

## Repository layout

```
firmware/
  partitions.csv            nvs 32K @0x9000 · app 640K @0x10000 · wad 3.375M @0xB0000 · saves 32K @0x3F8000
  sdkconfig.defaults        ESP32, 240 MHz, 4 MB, -O2, task watchdog off (the Doom task never blocks)
  main/                     entry point (calls doom_start)
  components/doom/
    engine/, include/       vendored GBADoom (GPL-2.0); local edits marked "doom4cyd:"
    port/                   the CYD platform layer
      display.c             ILI9341 SPI2 driver, scaler + mirror, RGB565 bands
      touch.c  calib.c      XPT2046 on SPI3, first-boot calibration wizard
      ui.c                  overlay drawing, stick/button hit-testing, key events
      i_audio.c             ADPCM 8-voice mixer -> dac_continuous DMA @22050 Hz
      wad.c  sram.c         WAD mmap partition; save partition with read-back verify
      doom_platform.c       the engine's e32 API, 35 Hz tics, serial '?' / 'p' debug hooks
      doom_app.c            boot sequence + the Doom task (24 KB static stack, core 1)
tools/
  gbawadutil/               vendored GbaWadUtil (GBADoom's WAD preprocessor, GPL-2.0) + Docker image
  wadpack/wadpack.py        DOOM1.WAD -> wad.bin: GbaWadUtil + the CYD cuts, fits-or-fails
scripts/                    build, flash, console, reset, screenshot, host tests
tests/                      python unit tests + C test of the firmware ADPCM decoder
docs/
  ARCHITECTURE.md           hardware map, boot flow, memory, WAD format, engine edits
  DEVELOPMENT.md            build/flash/bench/release runbook
  DECISIONS.md              why each non-obvious choice was made
  flasher/                  the static GitHub Pages site (one-click Web Serial installer)
  img/                      frames captured from the board
vendor/DOOM1.WAD            unmodified shareware v1.9 IWAD (sha256 1d7d43be…c771)
NOTICE                      third-party works and provenance
LICENSE                     GPL-2.0
```

## How it fits in 4 MB

| Region | Offset | Size | Content |
|---|---|---|---|
| bootloader + partition table | 0x1000 / 0x8000 | 28 KB | ESP-IDF bootloader, 4-entry table |
| nvs | 0x9000 | 16 KB | touch calibration, settings |
| factory (app) | 0x10000 | 640 KB | firmware, 507 KB used |
| wad | 0xB0000 | 3.375 MB | packed DOOM1.WAD, 3,418 KB used (22 KB spare) |
| saves | 0x3F8000 | 32 KB | 8 save slots + settings (4 KB shadow) |

The WAD is memory-mapped and read by pointer straight from flash — never copied to RAM. The packed
image keeps all nine maps, every sprite, texture and sound effect, and cuts: music (239 KB zeroed),
episode 2/3 intermission cards (55 KB), demos (44 KB), help/credits/intermission-map screens
(111 KB, replaced by a black patch), and re-encodes the SFX 8-bit → 4-bit IMA ADPCM (376 KB saved).
`tools/wadpack/wadpack.py` fails the build if the result does not fit.

## Credits and licence

- Doom engine © id Software (GPL-2.0 release), via [PrBoom](https://github.com/coelckers/prboom-plus)
  and [GBADoom](https://github.com/doomhack/GBADoom) (GPL-2.0). The vendored WAD preprocessor
  `GbaWadUtil` is GBADoom's too.
- `DOOM1.WAD` shareware v1.9 © id Software, under its shareware terms (see [NOTICE](NOTICE)).
- The CYD hardware facts follow the field guide written for the author's cyd4agents project; the
  "amplifier enable is GPIO4" measurement comes from the CYD-MP3-Player stage-0 results.
- The web flasher uses a vendored [esp-web-tools](https://github.com/esphome/esp-web-tools)
  (Apache-2.0) install button and nothing else — no CDN, no fonts, no analytics.
- This repository is **GPL-2.0** (inherited from the Doom source). See [LICENSE](LICENSE) and
  [NOTICE](NOTICE).
