#!/usr/bin/env python3
"""Pack the shareware DOOM1.WAD v1.9 into the doom4cyd WAD image.

The CYD has 4 MB of flash and no PSRAM. The WAD is never loaded into RAM: it is
memory-mapped from its own flash partition and GBADoom reads lumps by pointer.
That only works with GBADoom's pre-processed WAD layout, so the pipeline is:

    vendor/DOOM1.WAD
      -> GbaWadUtil (GBADoom's WAD preprocessor, tools/gbawadutil)
           merges engine tables, precomputes map fields, de-duplicates texture
           columns, resamples SFX to its mixer rate, drops unused lumps
      -> the cuts in this file (music, demos, big screens, SFX re-encode)
      -> firmware/build/wad.bin, flashed at the "wad" partition offset

Cuts and their reason (byte counts from the real v1.9 WAD):

  music (D_*)       314 K  kept as zero-length names so S_ChangeMusic lookups
                           stay harmless; no music data ships in v1
  GUSBANK           880 K  only written with -gus (music instruments); not used
  demos (DEMO1-3)    44 K  no demo playback on the CYD
  HELP2/CREDIT/WIMAP0  111 K  help/credits/intermission map, replaced by a 1.5 KB
                           all-black patch each (the engine still draws them)
  SFX (DS*)         640 K  -> IMA ADPCM 4-bit @ 11025 Hz, ~264 K. The engine's
                           own mixer (firmware/components/doom/port/i_audio.c) decodes this.

Anything that does not fit fails the pack loudly; never silently truncate.
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile

EXPECTED_SHA256 = "1d7d43be501e67d927e415e0b8f3e29c3bf33075e859721816f652a526cac771"
EXPECTED_SIZE = 4196020

# Partition "wad" in firmware/partitions.csv, in bytes (0x348000).
DEFAULT_MAX_BYTES = 0x348000

MAP_MARKERS = {f"E1M{i}" for i in range(1, 10)}
MAP_CHILDREN = {
    "THINGS", "LINEDEFS", "SIDEDEFS", "SEGS", "SSECTORS", "NODES", "SECTORS",
    "REJECT", "BLOCKMAP", "SECLINES",
}
STUB_LUMPS = ("HELP1", "HELP2", "CREDIT", "WIMAP0")

# Lumps GbaWadUtil drops that this engine still reads by name. Empty: the vendored
# GBADoom engine is the same revision as the vendored GbaWadUtil, so their lump tables agree.
RESTORE_LUMPS = ()

# GbaWadUtil keeps every lump the engine could ever read, including the intermission
# level-name cards for episodes 2 and 3. Shareware DOOM1 has only episode 1
# (WILV00..WILV08), so those cards are dead weight in the flash image. (The episode-menu
# pictures M_EPI2/M_EPI3 are NOT pruned: the shareware episode menu still draws them.)
import re as _re
PRUNE_RE = _re.compile(r"^WILV[12][0-9]$")
PRUNE_NAMES = set()

# SFX lump formats (first u16 of the 8-byte header).
SFX_GBAWADUTIL_PCM = 3   # signed 8-bit at 13379 Hz (GUSBANK_RATE)
SFX_DOOM4CYD_ADPCM = 4   # header(8) + i16 initial predictor, u8 step index, u8 pad, nibbles
SFX_DOOM4CYD_PCM8 = 5    # header(8) + signed 8-bit samples at header rate
SFX_RATE = 11025         # what the ESP32 mixer runs at

# IMA ADPCM tables (step index 0..88).
STEP_TABLE = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024,
    3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493,
    10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086,
    29794, 32767,
]
INDEX_TABLE = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]


# --------------------------------------------------------------------------- ADPCM


def adpcm_encode(samples):
    """Encode signed 8-bit samples with IMA ADPCM. Returns (predictor, step_index, nibbles)."""
    assert samples, "empty audio"
    predictor = samples[0] << 8
    index = 0
    nibbles = []
    for s in samples[1:]:
        target = s << 8
        step = STEP_TABLE[index]
        diff = target - predictor
        sign = 0
        if diff < 0:
            sign = 8
            diff = -diff
        code = 0
        delta = step >> 3
        if diff >= step:
            code |= 4
            diff -= step
            delta += step
        if diff >= (step >> 1):
            code |= 2
            diff -= step >> 1
            delta += step >> 1
        if diff >= (step >> 2):
            code |= 1
            delta += step >> 2
        predictor = predictor + delta if sign == 0 else predictor - delta
        if predictor > 32767:
            predictor = 32767
        elif predictor < -32768:
            predictor = -32768
        index += INDEX_TABLE[code]
        if index < 0:
            index = 0
        elif index > 88:
            index = 88
        nibbles.append(code | sign)
    return samples[0] << 8, 0, bytes(
        (nibbles[i] & 0xF) | ((nibbles[i + 1] & 0xF) << 4 if i + 1 < len(nibbles) else 0)
        for i in range(0, len(nibbles), 2)
    )


def adpcm_decode(predictor, index, data, nsamples):
    """Decode IMA ADPCM nibbles to signed 8-bit samples (exactly nsamples of them)."""
    out = [max(-128, min(127, predictor >> 8))]
    for byte in data:
        for nibble in (byte & 0xF, byte >> 4):
            if len(out) >= nsamples:
                return out
            step = STEP_TABLE[index]
            diff = step >> 3
            if nibble & 4:
                diff += step
            if nibble & 2:
                diff += step >> 1
            if nibble & 1:
                diff += step >> 2
            if nibble & 8:
                predictor -= diff
            else:
                predictor += diff
            if predictor > 32767:
                predictor = 32767
            elif predictor < -32768:
                predictor = -32768
            index += INDEX_TABLE[nibble & 7]
            if index < 0:
                index = 0
            elif index > 88:
                index = 88
            out.append(max(-128, min(127, predictor >> 8)))
    return out[:nsamples]


def resample_linear(samples, src_rate, dst_rate):
    """Linear-interpolation resample of signed 8-bit samples."""
    if src_rate == dst_rate or not samples:
        return list(samples)
    out_len = max(1, int(round(len(samples) * dst_rate / src_rate)))
    out = []
    step = src_rate / dst_rate
    last = len(samples) - 1
    for i in range(out_len):
        pos = i * step
        i0 = int(pos)
        if i0 >= last:
            out.append(samples[last])
            continue
        frac = pos - i0
        out.append(int(round(samples[i0] + (samples[i0 + 1] - samples[i0]) * frac)))
    return out


# --------------------------------------------------------------------------- WAD io


def read_wad(path):
    with open(path, "rb") as f:
        data = f.read()
    ident, numlumps, infotableofs = struct.unpack_from("<4sII", data, 0)
    if ident not in (b"IWAD", b"PWAD"):
        raise ValueError(f"{path}: not a WAD")
    lumps = []
    for i in range(numlumps):
        filepos, size, name = struct.unpack_from("<II8s", data, infotableofs + 16 * i)
        lumps.append((name.rstrip(b"\0").decode("ascii", "replace"), data[filepos:filepos + size]))
    return ident, lumps


def write_wad(path, ident, lumps):
    """Write a WAD. Lumps are 4-byte aligned, like the originals."""
    blob = bytearray(struct.pack("<4sII", ident, len(lumps), 0))
    entries = []
    for name, data in lumps:
        entries.append((len(blob), len(data), name))
        blob += data
        blob += b"\0" * ((-len(data)) % 4)
    infotableofs = len(blob)
    for filepos, size, name in entries:
        blob += struct.pack("<II8s", filepos, size, name.encode("ascii")[:8])
    struct.pack_into("<4sII", blob, 0, ident, len(lumps), infotableofs)
    with open(path, "wb") as f:
        f.write(blob)
    return len(blob)


# --------------------------------------------------------------------------- transforms


def black_patch():
    """A 320x200 all-black Doom picture: every column offset points at one shared 200-pixel
    column of palette index 0. About 1.5 KB, replacing a 38 KB screen lump."""
    col_ofs = 8 + 320 * 4
    blob = struct.pack("<hhhh", 320, 200, 0, 0)
    blob += struct.pack("<I", col_ofs) * 320
    blob += b"\x00" + bytes([200]) + b"\x00" + b"\x00" * 200 + b"\x00" + b"\xff"
    return blob


def is_map_marker(name):
    return name in MAP_MARKERS


def encode_sfx(lump_name, blob, adpcm):
    """Re-encode one GbaWadUtil DS* lump for the ESP32 mixer."""
    if len(blob) < 8:
        raise ValueError(f"{lump_name}: short SFX lump")
    fmt, rate, count = struct.unpack_from("<HHI", blob, 0)
    if fmt != SFX_GBAWADUTIL_PCM:
        raise ValueError(f"{lump_name}: unexpected SFX format {fmt}")
    samples = [b - 256 if b > 127 else b for b in blob[8:8 + count]]
    if rate != SFX_RATE:
        samples = resample_linear(samples, rate, SFX_RATE)
    if adpcm:
        predictor, step_index, nibbles = adpcm_encode(samples)
        header = struct.pack("<HHIhBB", SFX_DOOM4CYD_ADPCM, SFX_RATE, len(samples), predictor,
                             step_index, 0)
        return header + nibbles
    header = struct.pack("<HHI", SFX_DOOM4CYD_PCM8, SFX_RATE, len(samples))
    return header + bytes(s & 0xFF for s in samples)


def transform(lumps, drop_maps, adpcm, keep_music=False, raw_lumps=None):
    """Apply the doom4cyd cuts. Returns (new_lumps, report dict)."""
    unknown = set(drop_maps) - MAP_MARKERS
    if unknown:
        raise ValueError(f"unknown map(s) for --drop-maps: {', '.join(sorted(unknown))} "
                         f"(known: {', '.join(sorted(MAP_MARKERS))})")
    out = []
    report = {}
    present = {name for name, _ in lumps}
    raw = dict(raw_lumps or [])
    for name in RESTORE_LUMPS:
        if name not in present and name in raw:
            out.append((name, raw[name]))
            report["restored"] = report.get("restored", 0) - len(raw[name])
    in_dropped = False
    for name, data in lumps:
        if is_map_marker(name):
            in_dropped = name in drop_maps
            if in_dropped:
                report["dropped maps"] = report.get("dropped maps", 0) + len(data)
                continue
        elif name in MAP_CHILDREN:
            if in_dropped:
                report["dropped maps"] = report.get("dropped maps", 0) + len(data)
                continue
        else:
            # any other lump ends a dropped map group, so nothing unrelated is swallowed
            in_dropped = False

        if name.startswith("DEMO"):
            report["demos"] = report.get("demos", 0) + len(data)
            continue
        if PRUNE_RE.match(name) or name in PRUNE_NAMES:
            report["shareware prune"] = report.get("shareware prune", 0) + len(data)
            continue
        if name.startswith("D_") and not keep_music:
            report["music"] = report.get("music", 0) + len(data)
            out.append((name, b""))
            continue
        if name in STUB_LUMPS:
            stub = black_patch()
            report["stubbed screens"] = report.get("stubbed screens", 0) + len(data) - len(stub)
            out.append((name, stub))
            continue
        if name.startswith("DS"):
            enc = encode_sfx(name, data, adpcm)
            report["sfx"] = report.get("sfx", 0) + len(data) - len(enc)
            out.append((name, enc))
            continue
        out.append((name, data))
    report["dropped maps"] = -report.get("dropped maps", 0)
    return out, report


def report_sizes(lumps):
    groups = {}

    def add(k, n):
        groups[k] = groups.get(k, 0) + n

    cur_map = None
    for name, data in lumps:
        if name in MAP_MARKERS:
            cur_map = name
            add("maps", len(data))
            continue
        if cur_map and name in MAP_CHILDREN:
            add("maps", len(data))
            continue
        cur_map = None
        if name.startswith("DS"):
            add("sfx", len(data))
        elif name.startswith("D_"):
            add("music", len(data))
        elif name in ("GUSBANK",):
            add("instruments", len(data))
        elif name.startswith("D_") or name.startswith("DP"):
            add("music", len(data))
        else:
            add("other", len(data))
    return groups


def wad_total(lumps):
    return 12 + 16 * len(lumps) + sum((len(d) + 3) & ~3 for _, d in lumps)


# --------------------------------------------------------------------------- main


def run_gbawadutil(in_wad, out_wad, gbawadutil=None, docker_image=None):
    if gbawadutil:
        exe = os.path.abspath(gbawadutil)
        # run from its own directory: it resolves data/gbadoom.wad from its executable path
        subprocess.run([exe, "-in", in_wad, "-out", out_wad], check=True, cwd=os.path.dirname(exe))
        return
    if docker_image:
        script = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                              "gbawadutil", "run-docker.sh")
        env = dict(os.environ, GBAWADUTIL_IMAGE=docker_image)
        subprocess.run([script, "-in", in_wad, "-out", out_wad], check=True, env=env)
        return
    raise SystemExit("wadpack: pass --gbawadutil PATH or --docker-image NAME")


def pack(args):
    in_wad = args.in_wad
    data = open(in_wad, "rb").read()
    digest = hashlib.sha256(data).hexdigest()
    if not args.any_wad:
        if len(data) != EXPECTED_SIZE or digest != EXPECTED_SHA256:
            raise SystemExit(
                f"wadpack: {in_wad} is not the shareware DOOM1.WAD v1.9\n"
                f"  size   {len(data)} (want {EXPECTED_SIZE})\n"
                f"  sha256 {digest}\n"
                f"  (use --any-wad only for tests)")
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="wadpack-") as tmp:
        gba_wad = os.path.join(tmp, "doom1_gba.wad")
        run_gbawadutil(os.path.abspath(in_wad), gba_wad, args.gbawadutil, args.docker_image)
        ident, lumps = read_wad(gba_wad)

    drop_maps = set(filter(None, (args.drop_maps or "").split(",")))
    if drop_maps:
        # The engine's level routing is not patched: its exit table still points at the dropped
        # map (e.g. E1M3's secret exit to E1M9). Experimental flag only.
        print("wadpack: WARNING: --drop-maps is experimental; the engine's level exits are not "
              "rewired and may point at a missing map", file=sys.stderr)
    try:
        out, saves = transform(lumps, drop_maps, adpcm=not args.no_adpcm, keep_music=args.keep_music,
                               raw_lumps=read_wad(in_wad)[1])
    except ValueError as exc:
        raise SystemExit(f"wadpack: {exc}")
    total = write_wad(args.out, ident, out)

    groups = report_sizes(out)
    print(f"wadpack: {args.out}: {total:,} bytes "
          f"({total / args.max_bytes * 100:.1f}% of the {args.max_bytes:,} byte partition), "
          f"{len(out)} lumps")
    for k in sorted(groups, key=lambda k: -groups[k]):
        print(f"  {k:12s} {groups[k]:>9,}")
    print("  saved:       " + ", ".join(f"{k} {'+' if v < 0 else '-'}{abs(v):,}"
                                              for k, v in sorted(saves.items()) if v))
    if total > args.max_bytes:
        print(f"wadpack: OVER BUDGET by {total - args.max_bytes:,} bytes", file=sys.stderr)
        return 1
    print(f"  spare:       {args.max_bytes - total:,} bytes")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--in", dest="in_wad", default="vendor/DOOM1.WAD")
    ap.add_argument("--out", default="firmware/build/wad.bin")
    ap.add_argument("--gbawadutil", help="path to a native GbaWadUtil binary")
    ap.add_argument("--docker-image", help="Docker image to run GbaWadUtil from")
    ap.add_argument("--max-bytes", type=lambda v: int(v, 0), default=DEFAULT_MAX_BYTES)
    ap.add_argument("--drop-maps", default="", help="comma separated maps to remove, e.g. E1M9")
    ap.add_argument("--no-adpcm", action="store_true", help="keep SFX as 8-bit PCM at 11025 Hz")
    ap.add_argument("--keep-music", action="store_true", help="keep D_* music lumps")
    ap.add_argument("--any-wad", action="store_true", help="skip the shareware v1.9 hash check")
    args = ap.parse_args(argv)
    return pack(args)


if __name__ == "__main__":
    sys.exit(main())
