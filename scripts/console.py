#!/usr/bin/env python3
"""Reset the CYD into a normal boot and print its console.

    scripts/console.py [seconds] [port]

Uses pyserial (present in the esptool pipx venv:
~/.local/pipx/venvs/esptool/bin/python). Reset wiring on the CYD's CH340 (field guide):
IO0 (DTR) deasserted while EN (RTS) is pulsed, then both asserted to receive bytes.
"""
import sys
import time

import serial

PORT = sys.argv[2] if len(sys.argv) > 2 else "/dev/cu.usbserial-2014310"
SECONDS = float(sys.argv[1]) if len(sys.argv) > 1 else 6.0

s = serial.Serial(PORT, 115200, timeout=0.2)
s.dtr = False  # IO0 high -> normal boot
s.rts = True   # EN low: reset
time.sleep(0.12)
s.rts = False  # release reset
time.sleep(0.05)
s.dtr = True   # both asserted: bytes flow
s.rts = True
s.reset_input_buffer()

buf = b""
end = time.time() + SECONDS
while time.time() < end:
    buf += s.read(4096)
s.close()
sys.stdout.write(buf.decode("utf-8", "replace"))
