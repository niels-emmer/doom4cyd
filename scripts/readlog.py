#!/usr/bin/env python3
"""Read the CYD console log (115200 baud) for N seconds.

CH340 notes (field guide): on this board's CH340 the RX path only delivers bytes while BOTH DTR
and RTS are asserted, and opening the port resets the board (the first ~2.5 s of boot output is
therefore normal).

    scripts/readlog.py [seconds] [port]
"""
import fcntl
import os
import select
import struct
import sys
import termios
import time

PORT = "/dev/cu.usbserial-2014310"
if len(sys.argv) > 2:
    PORT = sys.argv[2]
SECONDS = float(sys.argv[1]) if len(sys.argv) > 1 else 2.0

TIOCMSET = 0x8004746D
DTR_RTS = 0x006  # TIOCM_DTR | TIOCM_RTS

fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
attrs = termios.tcgetattr(fd)
attrs[0] = 0
attrs[1] = 0
attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
attrs[3] = 0
attrs[4] = termios.B115200
attrs[5] = termios.B115200
termios.tcsetattr(fd, termios.TCSANOW, attrs)
fcntl.ioctl(fd, TIOCMSET, struct.pack("i", DTR_RTS))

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
