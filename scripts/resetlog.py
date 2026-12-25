#!/usr/bin/env python3
"""Reset the CYD and capture its console from the first boot byte.

CH340 on the CYD (field guide):
  - reading logs needs BOTH DTR and RTS asserted (the other three combinations deliver 0 bytes)
  - reset is a pulse of RTS with DTR deasserted (RTS = EN, DTR = IO0)
  - opening the port without care drops DTR/RTS, which can boot the ROM download mode

    scripts/resetlog.py [seconds] [port]
"""
import fcntl
import os
import select
import struct
import sys
import termios
import time

PORT = sys.argv[2] if len(sys.argv) > 2 else "/dev/cu.usbserial-2014310"
SECONDS = float(sys.argv[1]) if len(sys.argv) > 1 else 6.0

TIOCMSET = 0x8004746D
DTR = 0x002
RTS = 0x004

fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
attrs = termios.tcgetattr(fd)
attrs[0] = 0
attrs[1] = 0
attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
attrs[3] = 0
attrs[4] = termios.B115200
attrs[5] = termios.B115200
termios.tcsetattr(fd, termios.TCSANOW, attrs)


def set_lines(mask):
    fcntl.ioctl(fd, TIOCMSET, struct.pack("i", mask))


# Pulse EN (RTS) low with IO0 (DTR) high -> normal boot, not download mode.
set_lines(DTR)
time.sleep(0.15)
set_lines(DTR | RTS)
# drain anything queued during the pulse
try:
    while os.read(fd, 4096):
        pass
except BlockingIOError:
    pass

buf = b""
end = time.time() + SECONDS
while time.time() < end:
    r, _, _ = select.select([fd], [], [], 0.2)
    if r:
        try:
            buf += os.read(fd, 4096)
        except BlockingIOError:
            pass
os.close(fd)
sys.stdout.write(buf.decode("utf-8", "replace"))
