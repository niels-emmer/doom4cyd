# Architecture

How doom4cyd is put together, what was measured on the board, and where the non-obvious parts
came from. Decisions and their reasons are in [DECISIONS.md](DECISIONS.md).

## Board map

Sunton ESP32-2432S028R (original micro-USB unit, ILI9341 panel, ESP32-WROOM-32 rev 3.1):

| Function | Pins | Notes |
|---|---|---|
| Display ILI9341 | SCK 14, MOSI 13, MISO 12, CS 15, DC 2 | **SPI2** (HSPI), 40 MHz, mode 0, no reset pin |
| Backlight | 21 | LEDC low-speed timer 0, 8-bit, 5 kHz, active high; 100 % on |
| Touch XPT2046 | CLK 25, MOSI 32, MISO 39, CS 33, IRQ 36 | **SPI3** (VSPI), 2 MHz — a separate bus from the display |
| Speaker amp (SC8002B) | 26 (DAC2) + **enable on 4** | amp shutdown is wired to the red LED net: drive LOW to enable |
| RGB LED | R 4, G 16, B 17 | common anode; GPIO4 doubles as the amp enable |
| BOOT button | 0 | active low; MENU button, and "hold at power-on" re-runs calibration |
| microSD | CS 18/19/23/5 | unused |

Two hard rules from the field guide hold here too: display and touch must stay on two separate SPI
buses (sharing one hangs display init), and the panel ignores `MADCTL` on this unit.

## Software structure

```
main/main.c            app_main -> doom_start()
components/doom/       one ESP-IDF component (engine + platform together)
  engine/, include/    GBADoom (upstream master) with "doom4cyd:" edits
  port/                platform layer, see below
```

Everything is in **one** component on purpose: the engine calls the platform (`I_Error`,
`I_FinishUpdate_e32`, …) and the platform calls the engine (`D_PostEvent`, `D_DoomMain`, …).
ESP-IDF links component archives left to right with no `--start-group`, so two components would
leave those circular symbols undefined. One archive, no cycle.

### Boot sequence (`port/doom_app.c`)

1. `display_init()` — SPI2 + ILI9341 (vendor init table), backlight 100 %.
2. `nvs_flash_init()`, `touch_init()`, `input_init()` (BOOT GPIO, UART RX ring for serial keys).
3. If BOOT is held now **or** no valid calibration: `calib_run_wizard()`.
4. `ui_init()` — installs the overlay row hook, loads the calibration.
5. `wad_init()` — `esp_partition_mmap` of the `wad` partition → `doom_iwad` pointer; must start "IWAD".
6. `sram_init()` — reads 4 KB of the `saves` partition into a RAM shadow.
7. Start the Doom task (24 KB static stack, priority 2, **core 1**), return from `app_main`.
8. Doom task: `Z_Init()` (zone = largest free heap block) → `I_PreInitGraphics()` → `InitGlobals()`
   → `D_DoomMain()` (never returns).

## Display pipeline (`port/display.c`)

- ILI9341 via `esp_lcd` + the managed `esp_lcd_ili9341` 2.1.0 component, configured as proven in the
  field guide: CYD/Adafruit vendor VCOM + gamma init table, `LCD_RGB_ELEMENT_ORDER_RGB`,
  `bits_per_pixel = 16`, `reset_gpio_num = -1`, inversion off, no swap, no mirror, gap 0.
  Without the vendor table this panel's blacks render mid-grey.
- The engine renders **240×160 in 8bpp** (GBA layout: 120×160 `uint16` words = two pixels per word).
  Our window is 320×213 at y=13 (4/3 upscale, 13 px black bands).
- `display_present(frame)` maps output x → source x with a table. The table includes the
  horizontal flip (`s_xmap[x] = ((319 - x) * 240) / 320`): the panel's scan is reversed and it
  ignores MADCTL, so the flip happens at pixel level in the scaler. The image the user sees is the
  frame buffer in normal reading order.
- Palette: one 256-entry RGB565 lookup table built from the engine's GBAPAL (GBA RGB15) upload,
  byteswapped because SPI is MSB-first and the panel wants little-endian pixels.
- Two static 16-row band buffers (10,240 bytes each) are filled on the CPU and pushed by
  `esp_lcd_panel_draw_bitmap`; a counting semaphore from `on_color_trans_done` keeps at most two
  bands in flight, so the CPU fills band N+1 while DMA sends band N.
- A per-row hook (`s_row_hook`) runs after conversion: `ui.c` draws the touch overlay through it.
  Direct UI drawing (`display_fill_rect`, the wizard) uses **panel columns**; `ui_fill_glass()`
  mirrors glass coordinates into them, and `row_span()` does the same for the overlay so that
  every piece of UI code works in one coordinate system: what the user sees, x=0 on the left.

## Touch and controls (`port/touch.c`, `calib.c`, `ui.c`)

- XPT2046 on SPI3 at 2 MHz. A read is gated by PENIRQ low, then `{0x90,X}` and `{0xD0,Y}`, 12-bit
  values right-aligned behind a dummy bit. No axis flip in the driver — the calibration is.
- Calibration (NVS namespace `doom4cyd`, key `tcal`, struct magic `CAL2`): the wizard shows four
  glass-coordinate targets (20,20) (300,20) (300,220) (20,220); each tap is the median of five raw
  samples. From the raw pairs it derives which raw axis is screen-x (axis swap), and the raw values
  at x=20/300 and y=20/220 (sign included). Every tap must map back within 40 px of its target or
  the wizard retries. A 4-byte magic bump invalidates old calibrations.
- `ui_poll()` runs once per tic from `I_ProcessKeyEvents`: maps raw → glass pixel, hit-tests the
  overlay layout, posts `ev_keydown`/`ev_keyup` through `D_PostEvent` for the changed keys only
  (edge layer, 8-bit mask). MENU and MAP are taps (down+up in one poll); RUN and STRAFE are
  toggles; USE and FIRE hold `KEYD_A`/`KEYD_B`; the stick quantises to the arrow keys with a 16 px
  dead zone, and in strafe mode its X axis emits `KEYD_L`/`KEYD_R` instead. RUN writes the engine's
  `_g->alwaysRun` (G_BuildTiccmd: `speed = key_use ^ alwaysRun`).
- Saves (`port/sram.c`): the 32 KB partition holds two copies of the 4 KB shadow (magic + sequence
  + CRC32 header each). A flush erases and writes only the inactive copy, verifies the read-back
  and flips to it, so a power loss mid-write keeps the previous good copy and an unchanged shadow
  costs no erase.
- The serial console doubles as a keyboard on the bench: `w a s d` move/turn, `q e` strafe, `f`
  fire, space use, `m` menu, `t` map. Keys are held 180 ms per byte.

## Audio (`port/i_audio.c`, `adpcm.h`)

- Hardware: ESP32 DAC channel 1 = **GPIO26** (DAC2) → SC8002B/FM8002A amplifier → `SPEAK` connector.
  The amplifier's shutdown pin is **GPIO4** (shared with the red LED net) and is muted unless
  driven LOW — `I_InitSound()` does that, so the red LED is lit while sound is enabled.
- Driver: `dac_continuous` DMA in continuous mode (the IDF 6 I2S driver no longer has a built-in-DAC
  mode), 22050 Hz, 6 × 1024-byte descriptors, 8-bit samples auto-aligned by the driver.
- Mixer: a task on core 0 fills 512-sample buffers and blocks in `dac_continuous_write`. A write
  length must be 4-byte aligned (a measured `dac_continuous` property). Each 11,025 Hz source
  sample is held for two output samples (zero-order upsample).
- SFX data: each `DS*` lump is packed by `wadpack.py` as IMA ADPCM 4-bit at 11025 Hz, header
  `u16 fmt=4, u16 rate, u32 nsamples, i16 init predictor, u8 step index, u8 pad`, nibbles low-first.
  `I_StartSound(id, channel, vol, sep)` looks up `DS` + uppercase `S_sfx[id].name` (cached), starts
  a voice on that channel with gain `2 × vol`; the mixer decodes on demand and sums up to 8 voices;
  `I_SoundIsPlaying` reports the voice state the engine's sound code polls.
- Music is not shipped; `I_PlaySong` etc. are no-ops.

## Memory (`Z_Init` and the numbers from the board)

- Static DRAM at link: engine globals, `s_screen` 38.4 KB (the 8bpp frame), `s_band` 20.5 KB,
  Doom task stack 24 KB, engine "VRAM spare" structs ~19 KB (compiled for the GBA's VRAM trick),
  display/touch driver state.
- Boot log: `free=186 KB, largest=110 KB` before `Z_Init`; zone takes the **largest contiguous
  block** (110 KB) instead of the GBA's 256 KB — `z_zone.c` asks
  `heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)` (the upstream shrink loop would run ~35,000
  times on ESP32).
- After `Z_Init`: 65 KB heap free, 51 KB largest block through the whole game.
- GBA-only tables that do not fit: `m_recip.c`'s 1 MB reciprocal table and its 32 KB shift table
  are not linked; `FixedReciprocal`/`FixedApproxDiv` use the 64-bit fixed-point divide instead.

## Engine edits (all marked `doom4cyd:` / "doom4cyd")

GBADoom upstream master is vendored with `tools/gbawadutil` from the same revision, so the lump
tables agree. Local edits:

| File | Edit | Why |
|---|---|---|
| `z_zone.c` | ESP32 zone sizing; per-allocation `lprintf` removed | heap is fragmented; the log flooded the console |
| `f_wipe.c` | `wipe_ScreenWipe` returns done immediately | the GBA melt scrolls the front buffer over itself; we have one screen buffer (back == front) and the screen went black |
| `include/m_fixed.h`, `r_hotpath.iwram.c` | reciprocal uses `FixedDiv` | 1 MB table does not fit flash |
| `include/doomtype.h` | `<stdbool.h>` | the sources use `bool` and relied on the GBA/desktop build to pull it in |
| `include/info.h` | `#include <assert.h>` | `static_assert` under `-std=gnu11` |
| `include/gba_functions.h` | `SaveSRAM`/`LoadSRAM` call `SramWrite`/`SramRead` | upstream's desktop build made them no-ops (saves silently did nothing) |
| `engine/sounds.c` | `<stdbool.h>` | `false`/`true` in the SFX table |
| `CMakeLists.txt` (component) | `-std=gnu11 -Wno-error` for the engine | 1990s C against gcc 14 with IDF's `-Werror` |

## WAD image format (`tools/wadpack/wadpack.py`)

1. `vendor/DOOM1.WAD` is checked against its known SHA-256 (override only with `--any-wad` for tests).
2. GbaWadUtil (no `-gus`, so no music bank) merges its engine tables (`GBASTATE`, `GBAMOBJ`,
   `GBATEXT`, …), precomputes map data, deduplicates texture columns (`COLPOOL`), resamples the
   `DS*` lumps to 13379 Hz and converts full-screen pictures to 240×160 raw pages.
3. The CYD cuts: `DEMO*` removed; `D_*` music names kept zero-length (so `S_ChangeMusic` lookups
   stay harmless); the episode 2/3 `WILV` level-name cards pruned (the shareware episode menu
   still draws `M_EPI2`/`M_EPI3`, so those pictures stay); `HELP1/2`, `CREDIT`, `WIMAP0`
   replaced by a 1.5 KB black patch; every `DS*` re-encoded as IMA ADPCM at 11025 Hz.
4. Result: 3,418,184 bytes, 22,456 spare in the 3,375 KB partition. The image is deterministic:
   a Docker build on macOS and a native Linux build were compared once by hand (same SHA-256), and
   CI now enforces that a fresh native build matches the `docs/flasher/bin/wad.bin` it ships.

The engine checks the image version at boot (`GBAVER` lump must be 15, matching its
`DOOM_IWAD_VERSION`).

## Debug hooks over the serial console (`port/doom_platform.c`)

| Input | Effect |
|---|---|
| `?` | one `status:` line (game state, map, frame counters, heap) and an `audio:` line (DAC writes, SFX started, active voices, mixer peak) |
| `p` | dump of the 240×160 frame + palette LUT as base64 lines (`SHOT` … `SHOTEND`); `scripts/screenshot.py` decodes it to a PNG |

`p` blocks the game loop for the duration of the dump (~4 s at 115200); the fps counter for that
window reflects it. The overlay is drawn in the display hook and is not part of the dump.

## Verification status (what was checked, on what)

- On the board: title screen, menu flow (episode + skill), E1M1 rendering, touch controls (user
  play-test), save → reboot → LOAD GAME shows the slot, calibration wizard twice (panel coords, then
  glass coords).
- Over serial: frame dumps for title, menu, E1M1, save slot screen, load screen; status lines for
  fps/heap/audio counters (SFX voices start, mixer peak non-zero, DAC writes continuous).
- Audio: the software path is proven by those counters; **this unit has no speaker fitted**, so it
  has not been verified acoustically yet. Plug an 8 Ω speaker into `SPEAK`.
- Host tests (`scripts/test.sh`): packer codec + cuts + WAD io, image invariants, the firmware
  ADPCM decoder against the packer's vectors.
