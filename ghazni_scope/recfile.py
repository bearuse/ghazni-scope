"""Long recordings: the model keeps the last KEEP_S seconds, so a recording
longer than that is shown a window at a time. One pass over the file
(index) finds its length, the CPU use second by second (the page's
overview of the whole recording) and places to start reading from (just
after a frame's end, every few seconds); window(t0, t1) then reads only
that part into a Model whose times stay those of the whole file.

The recorders repeat their hello (names, clock) every second, so a window
read from the middle is decoded from its first hello on.
MIT License - see LICENSE."""
import collections

from .model import Model, KEEP_S
from .protocol import Splitter, parse, IDLE, NONE

CHECK_S = 5.0          # a place to start reading from every this many seconds
CHUNK = 1 << 20
LEAD_S = 3.0           # read from this much before a window (to meet a hello)


class _Probe:
    """Just enough of a stream to index it: the clock, the time of each
    event, and which task each CPU runs (for the CPU overview)."""

    def __init__(self):
        self.hz, self.t0, self.now, self.ncpus = 0, None, 0.0, 1
        self.run = {}                       # cpu -> (task, since)
        self.busy = collections.Counter()   # second -> CPU seconds not idle
        self.events = 0

    def frame(self, f):
        if f["kind"] == "hello":
            self.hz, self.ncpus = f["hz"], max(1, f["ncpus"])
        elif f["kind"] == "events" and self.hz:
            for tick, typ, cpu, a, b, arg in f["events"]:
                if self.t0 is None:
                    self.t0 = tick
                t = (tick - self.t0) / self.hz
                self.now = max(self.now, t)
                self.events += 1
                if typ == 1:                                # a switch: a ends, b starts
                    prev = self.run.get(cpu)
                    if prev and prev[0] not in (IDLE, NONE):
                        self._busy(prev[1], t)
                    self.run[cpu] = (b, t)

    def _busy(self, s, e):
        while s < e:
            sec = int(s)
            nxt = min(e, sec + 1.0)
            self.busy[sec] += nxt - s
            s = nxt


class RecordingFile:
    def __init__(self, path):
        self.path = path
        p, split = _Probe(), Splitter()
        self.checks = [(0.0, 0)]                # (time, byte offset just after a frame)
        next_check, off = CHECK_S, 0
        with open(path, "rb") as f:
            while True:
                d = f.read(CHUNK)
                if not d:
                    break
                pos = 0
                while pos < len(d):                 # frame by frame: an end (0x00) is a place to start
                    end = d.find(b"\0", pos)
                    stop = len(d) if end < 0 else end + 1
                    for kind, v in split.feed(d[pos:stop]):
                        if kind == "frame":
                            fr = parse(v)
                            if fr:
                                p.frame(fr)
                    if end >= 0 and p.now >= next_check:
                        self.checks.append((p.now, off + stop))
                        next_check = p.now + CHECK_S
                    pos = stop
                off += len(d)
        self.size, self.duration, self.events, self.hz, self.t0 = off, p.now, p.events, p.hz, p.t0
        n = int(p.now) + 1
        self.overview = [round(min(100.0, p.busy.get(s, 0.0) / p.ncpus * 100), 1) for s in range(n)]

    @property
    def long(self):
        return self.duration > KEEP_S

    def window(self, t0, t1, triggers=()):
        """A Model holding [t0, t1] (at most KEEP_S long) of the file, in the
        file's own time."""
        start = 0
        for t, off in self.checks:
            if t <= t0 - LEAD_S:
                start = off
        m, split = Model(), Splitter()
        m.fixed_t0 = self.t0
        for tr in triggers:
            m.add_trigger(tr)
        with open(self.path, "rb") as f:
            f.seek(start)
            done = False
            while not done:
                d = f.read(CHUNK)
                if not d:
                    break
                for kind, v in split.feed(d):
                    if kind == "text":
                        m.text(v)
                        continue
                    fr = parse(v)
                    if fr:
                        m.frame(fr)
                    if m.now > t1:
                        done = True
                        break
        m.connected = m.streaming = False
        return m

    def info(self, window=None):
        return {"long": self.long, "duration": self.duration, "events": self.events, "size": self.size,
                "overview": self.overview, "window": window, "keep": KEEP_S}
