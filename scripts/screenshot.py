#!/usr/bin/env python3
"""Grab a frame from the CYD over the serial console and write it as PNG.

    ~/.local/pipx/venvs/esptool/bin/python scripts/screenshot.py [out.png] [--wait SECONDS]
                                                                  [--keys "w f ..."] [--no-reset]

How it works: the firmware's serial keyboard treats 'p' as "dump a screenshot". The firmware
prints the 256-entry palette LUT (as SPI-order RGB565) and the 240x160 8bpp screen buffer as
base64 lines. This script resets the board, optional sends keys (space-separated: w a s d q e f
m t, 'stop' waits), asks for the frame, decodes it and upscales it exactly like the panel shows
it (4/3 nearest, 320x213 inside a 320x240 canvas). The panel scan is reversed, and the
firmware's scaler already compensates, so the image the user sees is the frame buffer in normal
reading order: no mirror here. (The touch overlay is drawn by the display row hook and is not
part of this dump.)

Needs pyserial - use the interpreter from the esptool pipx venv (see shebang hint above).
"""
import base64
import argparse
import struct
import sys
import time
import zlib


def write_png(path, width, height, rgb):
    raw = bytearray()
    stride = width * 3
    for y in range(height):
        raw.append(0)
        raw += rgb[y * stride:(y + 1) * stride]

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    open(path, "wb").write(png)


def rgb565_to_rgb(v):
    r = (v >> 11) & 0x1F
    g = (v >> 5) & 0x3F
    b = v & 0x1F
    return (r * 255 // 31, g * 255 // 63, b * 255 // 31)


def render(frame, lut_hex, out_w=320, out_h=240, game_h=213, y0=13):
    lut = []
    for i in range(256):
        swapped = int(lut_hex[4 * i:4 * i + 4], 16)
        # the firmware stores the RGB565 word byte-swapped for the SPI panel
        v = ((swapped & 0xFF) << 8) | (swapped >> 8)
        lut.append(rgb565_to_rgb(v))
    rgb = bytearray(out_w * out_h * 3)
    for oy in range(game_h):
        sy = (oy * 160) // game_h
        for ox in range(out_w):
            sx = (ox * 240) // out_w
            r, g, b = lut[frame[sy * 240 + sx]]
            p = ((oy + y0) * out_w + ox) * 3
            rgb[p] = r
            rgb[p + 1] = g
            rgb[p + 2] = b
    return rgb


def main():
    import serial

    ap = argparse.ArgumentParser()
    ap.add_argument("out", nargs="?", default="screenshot.png")
    ap.add_argument("--port", default="/dev/cu.usbserial-2014310")
    ap.add_argument("--wait", type=float, default=2.5, help="seconds after reset before asking")
    ap.add_argument("--keys", default="",
                    help="keys to send before the screenshot (space separated): "
                         "use fire menu map wait, or a single character")
    ap.add_argument("--no-reset", action="store_true")
    ap.add_argument("--raw-frame", help="also write the raw 240x160 frame + lut json")
    args = ap.parse_args()

    s = serial.Serial(args.port, 115200, timeout=0.2)
    if not args.no_reset:
        s.dtr = False
        s.rts = True
        time.sleep(0.12)
        s.rts = False
        time.sleep(0.05)
    # both asserted: the CH340 only delivers RX bytes in this state
    s.dtr = True
    s.rts = True
    time.sleep(args.wait)

    keybytes = {"use": b" ", "fire": b"f", "menu": b"m", "map": b"t"}
    for key in args.keys.split():
        if key == "wait":
            time.sleep(1.0)
        else:
            s.write(keybytes.get(key, key.encode()))
            time.sleep(0.45)
    s.reset_input_buffer()
    s.write(b"p")

    lines = []
    deadline = time.time() + 25
    buf = b""
    while time.time() < deadline:
        buf += s.read(4096)
        if b"SHOTEND" in buf:
            break
    s.close()
    text = buf.decode("utf-8", "replace")
    lines = text.splitlines()
    try:
        shot_idx = lines.index("SHOT 240 160")
    except ValueError:
        sys.stderr.write("no SHOT header seen; last lines:\n" + "\n".join(lines[-15:]) + "\n")
        return 1
    lut_hex = None
    chunks = []
    for line in lines[shot_idx + 1:]:
        if line.startswith("LUT "):
            lut_hex = line[4:].strip()
        elif line.startswith("B64 "):
            chunks.append(base64.b64decode(line[4:].strip()))
        elif line.startswith("SHOTEND"):
            break
    frame = b"".join(chunks)
    if lut_hex is None or len(frame) != 240 * 160:
        sys.stderr.write(f"bad dump: lut={lut_hex is not None} frame={len(frame)}\n")
        return 1

    rgb = render(frame, lut_hex)
    write_png(args.out, 320, 240, rgb)
    if args.raw_frame:
        open(args.raw_frame, "wb").write(frame)
    print(f"wrote {args.out} (240x160 frame, {len(frame)} bytes, lut={lut_hex[:16]}...)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
