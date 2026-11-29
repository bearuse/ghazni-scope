#!/usr/bin/env python3
"""A long recording for the tests (10 minutes by default): tasks a and b,
a hello and the object names every second; a runs 10 ms every 100 ms, b 30 ms
more from 300 to 400 s.   tests/make_long_recording.py out.gzscope [seconds]"""
import os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from ghazni_scope.snapshot import wire      # noqa: E402


def make(path, secs=600):
    hello = bytearray(b"H" + bytes([3, 1, 2, 1, 1, 0, 0]) + struct.pack("<Q", 1000000))
    for i, n in enumerate(("a", "b")):
        hello += bytes([i, 2, 0, 0]) + n.encode().ljust(16, b"\0")
    out, seq = bytearray(), 0
    for sec in range(secs):
        out += wire(bytes(hello)) + wire(b"O" + bytes([0, 1, 0]) + b"q".ljust(16, b"\0") + bytes([3]))
        evs = []
        for k in range(10):
            t = sec * 1000000 + k * 100000
            evs += [(t, 1, 0, 0xFF, 0, 2), (t + 10000, 1, 0, 0, 0xFF, 7)]
            if 300 <= sec < 400:
                evs += [(t + 20000, 1, 0, 0xFF, 1, 2), (t + 50000, 1, 0, 1, 0xFF, 7)]
        f = bytearray(b"E" + struct.pack("<QHxI", seq, len(evs), 0))
        for e in evs:
            f += struct.pack("<QBBBBI", *e)
        out += wire(bytes(f))
        seq += len(evs)
    with open(path, "wb") as fh:
        fh.write(out)


if __name__ == "__main__":
    make(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 600)
