# Decision log

Short records of why things are the way they are. Dates are 2026-12-25 (build day) unless noted.
Detailed mechanics: [ARCHITECTURE.md](ARCHITECTURE.md).

## D01 — C on ESP-IDF with the GBADoom engine; Rust ruled out by measurement

`neurodoom`, a pure-Rust `no_std` Doom engine, was inspected as the Rust option: its renderer alone
allocates ~640 KB of buffers (`screen` 64 K + `rgba` 256 K + `semantic` 64 K + `depth` 256 K) and it
loads all flats and composed wall textures into RAM. The chip has ~320 KB DRAM and no PSRAM. Fitting
Rust would mean rewriting the engine's memory model. GBADoom was written for a 256 KB machine and
already runs on this board, so the port uses C (ESP-IDF 6.2). The decision was put to the user with
the measurements.

## D02 — GBADoom upstream master, not the older CYD port snapshot

An existing CYD Doom port exists, but its engine snapshot predates the current `GbaWadUtil`. That
mismatch showed up immediately: the tool replaced `PLAYPAL` with GBA `GBAPAL` and turned full-screen
pictures into raw 240×160 pages, while the old engine read `PLAYPAL` and drew patches — "PLAYPAL not
found", then TITLEPIC drawn as garbage. Switched to the upstream master engine so that engine and
WAD preprocessor are the same revision (`DOOM_IWAD_VERSION 15`).

## D03 — Engine and platform in one IDF component

The engine calls the platform (`I_Error`, `I_FinishUpdate_e32`, …) and the platform calls the engine
(`D_PostEvent`, `D_DoomMain`, …). ESP-IDF links component archives left to right without
`--start-group`, so splitting them left `I_Error` and friends undefined. One component
(`firmware/components/doom`) compiles both; `main/` only calls `doom_start()`.

## D04 — Display: vendor init table, software mirror in the scaler

Per the CYD field guide: `esp_lcd_ili9341` 2.1.0 pinned, the CYD/Adafruit VCOM+gamma init table,
RGB element order, inversion off, no reset pin; MADCTL is inert on this unit, so the horizontal
flip is part of the 240→320 scaler's x-map. The scaler writes 16-row bands and overlaps CPU
conversion with DMA (`on_color_trans_done` → counting semaphore, max two bands in flight).

## D05 — The screen melt is disabled

The GBA melt scrolls the front buffer over itself. With one screen buffer (`I_GetBackBuffer() ==
I_GetFrontBuffer()`) that overwrote the freshly drawn page with shifted copies of itself and the
screen went black. `wipe_ScreenWipe` now returns "done" immediately; the next `D_Display` presents
the new page. Cost: no melt transition.

## D06 — Flash layout and all nine maps

`nvs` 16 KB @0x9000, app 640 KB @0x10000 (507 KB used), `wad` 3,375 KB @0xB0000 (3,418 KB used,
22 KB spare), `saves` 32 KB @0x3F8000. The WAD budget was derived from a real GbaWadUtil run
(4.3 MB without the music bank) and the cuts in D07. All nine E1 maps are in; dropping E1M6/E1M7/E1M9
was the agreed fallback but was not needed.

## D07 — WAD cuts

- Music (`D_*`, 314 KB): names kept zero-length so lookups stay harmless; no music in v1.
- GUSBANK (880 KB): only written with `-gus`; not needed without music.
- Episode 2/3 intermission `WILV` cards (55 KB) pruned; `M_EPI2`/`M_EPI3` are **kept** — the
  shareware episode menu still draws them (an early prune of those crashed NEW GAME).
- `DEMO1–3` removed (44 KB) — no demo playback.
- `HELP1/2`, `CREDIT`, `WIMAP0` stubbed to a 1.5 KB black patch (saves 111 KB).
- SFX re-encoded from 8-bit PCM @13379 Hz to IMA ADPCM 4-bit @11025 Hz: 640 KB → 264 KB.
- The packer fails if the image does not fit; a failed prune is not silently tolerated.

## D08 — One-click flasher with the packed WAD embedded; shareware WAD committed

User chose the one-click model: the Pages installer writes bootloader, partition table, app and
`wad.bin` in one pass. The unmodified shareware `DOOM1.WAD` (its SHA-256 pinned) lives in
`vendor/` so CI builds are reproducible without network; the packed image is a modified derivative,
which the README, NOTICE and FAQ state plainly.

## D09 — Touch is driven in glass coordinates

The panel scan is reversed; the engine frame needs no mirror once the scaler accounts for it, and
the glass shows the frame buffer in normal reading order. All UI drawn directly (wizard, overlay)
uses one coordinate system — what the user sees — mirrored into panel columns by `ui_fill_glass()`
and `row_span()`. One calibration convention (`CAL2`): x/y axis choice, direction and range are all
derived from four corner taps and validated (each tap must map within 40 px).

## D10 — Controls: stick + five buttons; RUN drives `alwaysRun`

`KEYD_A` is both "use" and "run" in the engine, and `use + strafe` is weapon cycling — so RUN is a
toggle that writes `_g->alwaysRun` instead of holding a key, and STRAFE is its own toggle that
switches the stick's X axis from turn to strafe. MENU/MAP are taps, BOOT also opens the menu (and
held at power-on reruns calibration).

## D11 — Audio: `dac_continuous`, 22050 Hz out, IMA ADPCM 11025 in, GPIO4 enables the amp

ESP-IDF 6's I2S driver has no built-in-DAC mode, so the continuous DAC-DMA driver feeds GPIO26 at
22050 Hz; the mixer decodes 11 kHz ADPCM and holds each sample for two output samples. Write length
is 4-byte aligned (the DMA silently half-rates or deadlocks otherwise). The amplifier's shutdown pin
is GPIO4 (red LED net) on this board family and must be driven LOW; the firmware does that at
`I_InitSound`. No Bluetooth: the BT stack does not fit beside Doom on this chip. No speaker is
fitted on the development unit, so acoustic output is unverified (software path proven by counters).

## D12 — Saves: 4 KB shadow in the `saves` partition, two-copy flush with CRC, `SaveSRAM` fix

Upstream's non-GBA `SaveSRAM`/`LoadSRAM` are no-ops; saves appeared to succeed ("GAME SAVED.") but
never persisted. `gba_functions.h` now routes them to `SramWrite`/`SramRead`. The partition holds
two copies of the shadow (magic + sequence + CRC32 in a 16-byte header): a flush erases and writes
only the inactive copy, reads it back and verifies it, then flips — so a power cut mid-write keeps
the previous copy, and writing an identical shadow (the engine saves settings on menu ticks) costs
no erase. On boot the newest copy with a valid CRC wins. Verified: save → reset → LOAD GAME shows
the slot label.

## D13 — No 1 MB reciprocal table

`m_recip.c` (1 MB table + 32 KB shift table, a GBA ROM trick) is not linked; `FixedReciprocal` and
`FixedApproxDiv` use the 64-bit fixed-point divide. App dropped from 1.54 MB to 466 KB.

## D14 — Serial debug hooks stay in the release firmware

`?` (status + audio counters) and `p` (frame dump) are tiny, read-only, and are the only way to
verify the board without a camera; they work over the same UART as the bench keyboard. They leak no
credentials (none exist).

## D15 — Host tests: python for the packer, a C vector test for the decoder

The packer's logic (cuts, ADPCM, WAD io) is tested in python; the firmware's C decoder is tested
against vectors the packer's encoder produced, so encoder and decoder can never drift apart. The
WAD-image test runs only when `firmware/build/wad.bin` exists (CI runs the tests again after
packing).

## D17 — Review fixes before the first release tag

A read-only review pass found, and this commit fixed: the audio task/engine task race on the
voice table (now behind a spinlock, and the sample count is clamped to the lump length); the overlay
stick now only accepts touches inside its drawn disc; RUN seeds from and writes `_g->alwaysRun` only
on toggle (no longer overwrites the engine's saved setting each poll); `display_fill_rect` waits
for in-flight DMA bands; calibration blobs with implausible spans or raw values are rejected;
`--drop-maps` validates names and warns that level exits are not rewired; the flasher FAQ no longer
claims saves survive an *Erase device* run. Front-end tests for the calibration and hit-test logic
remain a gap (those two are still board-verified only).

## D16 — Verification approach

Every milestone was checked on the board by the user or over serial: title frame, menu flow
(including the M_EPI2 crash), E1M1 frame, touch play-test, calibration wizard (twice: panel coords
then glass coords), save persistence, fps/heap/audio counters. Screenshots come from the frame dump
and are rendered without mirroring — the frame buffer is what the user sees.
