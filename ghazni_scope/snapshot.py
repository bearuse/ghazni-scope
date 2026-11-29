"""A snapshot of the recorder's RAM through a GDB server: the last events
(the ring keeps what it sent until it wraps), the task, object and
interrupt names, turned into an ordinary stream (the frames the target
would have sent), so everything that reads a recording reads it.

The recorder describes itself in `scope_snap` (targets/freertos): where
the ring, the tables and their counts are and how they are laid out.
MIT License - see LICENSE."""
import struct

from .protocol import SOF, EOF

MAGIC = b"GZSNAP\x00\x01"


def cobs_encode(data):
    out, block = bytearray(), bytearray()
    for b in data:
        if b == 0:
            out += bytes([len(block) + 1]) + block
            block.clear()
        else:
            block.append(b)
            if len(block) == 254:
                out += b"\xff" + block
                block.clear()
    out += bytes([len(block) + 1]) + block
    return bytes(out)


def wire(frame):
    return bytes([SOF]) + cobs_encode(frame) + bytes([EOF])


class Desc:
    """struct scope_snap_desc (scope_freertos.c)"""

    def __init__(self, raw):
        if raw[:8] != MAGIC:
            raise ValueError(f"no Ghazni Scope snapshot block here (found {raw[:8]!r})")
        self.ver, self.ptr, self.ncores, self.os = raw[8:12]
        self.ring_n, = struct.unpack_from("<I", raw, 12)
        self.hz, = struct.unpack_from("<Q", raw, 16)
        (self.task_size, self.task_name, self.task_prio, self.task_base, self.obj_size,
         self.obj_name, self.obj_kind, self.irq_size, self.irq_name, self.flags, self.r1) = struct.unpack_from("<11H", raw, 24)
        # flags: 1 flight recorder; 2 one ring for all CPUs (Zephyr), r1 = the CPUs
        self.rings = 1 if self.flags & 2 else self.ncores
        self.cpus = (self.r1 or 1) if self.flags & 2 else self.ncores
        f = "<10" + ("I" if self.ptr == 4 else "Q")
        (self.ring, self.head, self.tail, self.lost, self.tasks, self.ntasks, self.objs, self.nobjs,
         self.irqs, self.nirqs) = struct.unpack_from(f, raw, 48)

    @staticmethod
    def size(ptr):
        return 48 + 10 * ptr


def read_desc(read, addr):
    head = read(addr, 16)
    if head[:8] != MAGIC:
        raise ValueError(f"no Ghazni Scope snapshot block at 0x{addr:x} (found {head[:8]!r}); "
                         "is the ELF the one running?")
    d = Desc(read(addr, Desc.size(head[9])))
    if not d.hz:
        raise ValueError("the recorder has not started yet (scope_init not called)")
    return d


def take(read, addr):
    """read(addr, n) -> bytes (the target's memory); addr = scope_snap.
    Returns (stream bytes, summary dict)."""
    d = read_desc(read, addr)
    s16 = lambda raw: raw.split(b"\0")[0].decode(errors="replace")
    ntasks, nobjs, nirqs = read(d.ntasks, 1)[0], read(d.nobjs, 1)[0], read(d.nirqs, 1)[0]
    tasks = []
    if ntasks:
        raw = read(d.tasks, ntasks * d.task_size)
        for i in range(ntasks):
            o = i * d.task_size
            tasks.append((i, raw[o + d.task_base], s16(raw[o + d.task_name:o + d.task_name + 16])))
    objs = []
    if nobjs:
        raw = read(d.objs, nobjs * d.obj_size)
        objs = [(s16(raw[i * d.obj_size + d.obj_name:i * d.obj_size + d.obj_name + 16]),
                 raw[i * d.obj_size + d.obj_kind]) for i in range(nobjs)]
    irqs = []
    if nirqs:
        raw = read(d.irqs, nirqs * d.irq_size)
        irqs = [(struct.unpack_from("<H", raw, i * d.irq_size)[0],
                 s16(raw[i * d.irq_size + d.irq_name:i * d.irq_size + d.irq_name + 14])) for i in range(nirqs)]
    heads = struct.unpack("<%dI" % d.rings, read(d.head, 4 * d.rings))
    lost = sum(struct.unpack("<%dI" % d.rings, read(d.lost, 4 * d.rings)))
    # each ring (one per CPU, or one for all): the last min(head, N) events,
    # oldest first; merged by time
    evs = []
    for c in range(d.rings):
        n = min(heads[c], d.ring_n)
        if not n:
            continue
        raw = read(d.ring + c * d.ring_n * 16, d.ring_n * 16)
        for k in range(heads[c] - n, heads[c]):
            evs.append(struct.unpack_from("<QBBBBI", raw, (k % d.ring_n) * 16))
    evs.sort(key=lambda e: e[0])
    # an event cut in two by the halt (being written): only whole ones
    evs = [e for e in evs if e[1] and e[2] < d.cpus]

    out = bytearray()
    h = bytearray(b"H" + bytes([3, d.cpus, len(tasks), 0, d.os, 0, 0]) + struct.pack("<Q", d.hz))
    for tid, prio, name in tasks:
        h += bytes([tid, prio, 0, 0]) + name.encode()[:16].ljust(16, b"\0")
    out += wire(bytes(h))
    o = bytearray(b"O" + bytes([0, len(objs), len(irqs)]))
    for name, _ in objs:
        o += name.encode()[:16].ljust(16, b"\0")
    for num, name in irqs:
        o += struct.pack("<H", num) + name.encode()[:14].ljust(14, b"\0")
    o += bytes(k for _, k in objs)
    out += wire(bytes(o))
    for i in range(0, len(evs), 2000):              # 'E': events as the ring holds them
        part = evs[i:i + 2000]
        f = bytearray(b"E" + struct.pack("<QHxI", i, len(part), 0))
        for e in part:
            f += struct.pack("<QBBBBI", *e)
        out += wire(bytes(f))
    out += wire(b"X")
    span = (evs[-1][0] - evs[0][0]) / d.hz if evs else 0.0
    return bytes(out), {"events": len(evs), "span_s": span, "last_s": evs[-1][0] / d.hz if evs else 0.0, "tasks": len(tasks), "objects": len(objs),
                        "cpus": d.cpus, "lost_before": lost, "flight_recorder": bool(d.flags & 1)}


def from_gdb(hostport, elf=None, addr=None):
    """Connect (the target stops), read, detach (it runs on)."""
    from .rtt import Gdb, elf_symbol
    if addr is None:
        if not elf:
            raise ValueError("--snapshot-gdb needs --elf (the target's ELF, for scope_snap) or --snapshot-addr")
        addr = elf_symbol(elf, "scope_snap")
    g = Gdb(hostport)
    try:
        return take(g.read, addr)
    finally:
        g.close()
