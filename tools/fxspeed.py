#!/usr/bin/env python3
"""How fast does the badge draw its scene?  fxspeed.py /dev/hidrawN [SECONDS] [poke]
Asks once a second: pictures a second, and the time the slowest picture took.
poke: first does what a press of KEY2 does."""
import os, select, struct, sys, time
fd = os.open(sys.argv[1], os.O_RDWR)
end, last = time.monotonic() + float(sys.argv[2] if len(sys.argv) > 2 else 20), None
if "poke" in sys.argv:
    os.write(fd, b"\0" + (b"xupd" + bytes([0x8a])).ljust(64, b"\0"))
    time.sleep(.2)
while time.monotonic() < end:
    while select.select([fd], [], [], 0)[0]:
        os.read(fd, 64)
    os.write(fd, b"\0" + (b"xupd" + bytes([0x89])).ljust(64, b"\0"))
    if not select.select([fd], [], [], 1)[0]:
        sys.exit("no answer")
    a = os.read(fd, 64)
    t, n, slow, want, step = struct.unpack_from("<IHBBB", a, 8)
    if last is not None:
        print(f"step {step:3}  {n / ((t - last) * .000625):5.1f} pictures/s (wanted {1600 / max(want, 1):.1f})  slowest {slow * .625:.1f} ms", flush=True)
    last = t
    time.sleep(1)
