#!/usr/bin/env python3
"""Badge to badge: give a badge its name, and see which other badges it hears.

  peers.py /dev/hidrawN                  state, and the badges heard
  peers.py /dev/hidrawN --watch SECONDS  the same, every 2 seconds
  peers.py /dev/hidrawN --name NAME      store the name (1 to 16 plain letters); it is sent out by radio from then on
  peers.py /dev/hidrawN --no-name        forget the name; the radio stays off
  peers.py /dev/hidrawN --wall 1/3       this badge is number 1 (the top one) of 3 that show one picture together
  peers.py /dev/hidrawN --no-wall        a badge on its own again
  peers.py /dev/hidrawN --crash          the record of the last crash, if there was one

Needs a firmware built with RADIO=1 tools/build-fw.sh.
"""
import argparse, os, select, struct, sys, time


def ask(fd, op, body=b""):
    for _ in range(4):
        while select.select([fd], [], [], 0)[0]:
            os.read(fd, 64)
        os.write(fd, b"\0" + (b"xpee" + bytes([op | 0x80]) + body).ljust(64, b"\0"))
        end = time.monotonic() + 0.5
        while (left := end - time.monotonic()) > 0:
            if select.select([fd], [], [], left)[0]:
                a = os.read(fd, 64)
                if a[:4] == b"xpee" and a[4] == op:
                    return a
    sys.exit("no answer: is this a badge with the radio firmware?")


def text(b):
    return b.split(b"\0")[0].decode("ascii", "replace")


def show(fd):
    a = ask(fd, 1)
    heard, scans = struct.unpack_from("<HH", a, 8)
    print(f"name {text(a[12:28])!r}  sending {'yes' if a[6] & 1 else 'no'}  listening {'now' if a[6] & 2 else 'resting'}"
          f"{'  RADIO OFF AFTER A CRASH (--crash shows it)' if a[6] & 4 else ''}  packets heard {heard}  scans {scans}  last error 0x{a[7]:02x}")
    w = ask(fd, 5)
    if w[7] > 1:
        err, got, scene, now, age = struct.unpack_from("<hHHII", w, 10)
        state = "sets the time" if w[6] == 1 else f"in step, last correction {err} ms, {age / 1000:.0f} s ago" if w[9] \
            else "NOT IN STEP YET"
        print(f"  wall: badge {w[6]} of {w[7]}, pitch {w[8]}, scene {scene:04x}, time {now}, packets {got}: {state}")
        return
    for i in range(8):
        p = ask(fd, 2, bytes([i]))
        if p[6]:
            rssi, age = struct.unpack_from("<bI", p, 7)
            print(f"  {text(p[20:36])!r}  {rssi} dBm  {age / 1000:.1f} s ago  {'greeted' if p[12] else 'not greeted'}")


def crash(fd):
    w = struct.unpack("<64I", b"".join(ask(fd, 3, bytes([i]))[8:56] for i in range(6))[:256])
    if w[0] != 0x48535243:
        print("no crash on record")
        return
    print("cause %x  at %08x  value %08x  sp %08x  ra %08x" % w[1:6])
    print("stack: " + " ".join(f"{v:08x}" for v in w[6:]))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("device")
    ap.add_argument("--watch", type=float, default=0)
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--name")
    g.add_argument("--wall", metavar="PLACE/COUNT")
    g.add_argument("--no-wall", action="store_true")
    ap.add_argument("--pitch", type=int, default=15, help="LED rows from one badge of the wall to the next (11 to 40)")
    g.add_argument("--crash", action="store_true")
    g.add_argument("--no-name", action="store_true")
    a = ap.parse_args()
    if a.name is not None and not (1 <= len(a.name) <= 16 and all(" " <= c <= "~" for c in a.name) and a.name.strip()):
        sys.exit("a name has 1 to 16 plain letters (ASCII)")
    fd = os.open(a.device, os.O_RDWR)
    if a.wall or a.no_wall:
        place, count = (int(x) for x in a.wall.split("/")) if a.wall else (0, 0)
        if a.wall and not (2 <= count <= 6 and 1 <= place <= count and 11 <= a.pitch <= 40):
            sys.exit("give PLACE/COUNT like 1/3 (2 to 6 badges, 1 is the top one) and a pitch from 11 to 40")
        st = ask(fd, 4, bytes([place, count, a.pitch if a.wall else 0]))[5]
        if st:
            sys.exit(f"the badge refused: status {st}")
        time.sleep(1)
    if a.crash:
        crash(fd)
        return
    if a.name is not None or a.no_name:
        b = (a.name or "").encode()
        st = ask(fd, 0, bytes([len(b)]) + b)[5]
        if st:
            sys.exit(f"the badge refused the name: status {st}")
        time.sleep(1)
    end = time.monotonic() + a.watch
    show(fd)
    while time.monotonic() < end:
        time.sleep(2)
        show(fd)


main()
