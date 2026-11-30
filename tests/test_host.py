#!/usr/bin/env python3
"""Host side unit tests: the frame decoder (protocol.py) and the model
(model.py) on hand-made frames, no target needed."""
import os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
fails = 0


def check(name, ok, detail=""):
    global fails
    print(f"  [{'PASS' if ok else 'FAIL'}] {name}" + ("" if ok else f": {detail}"))
    fails += not ok


print("=== scope decoder: lost and repeated hello ===")
# the package from this checkout, or (SCOPE_INSTALLED=1) the installed one
if not os.environ.get("SCOPE_INSTALLED"):
    sys.path.insert(0, ROOT)
import ghazni_scope                                        # noqa: E402
from ghazni_scope.model import Model                       # noqa: E402
print(f"    ghazni_scope {ghazni_scope.__version__} from {os.path.dirname(ghazni_scope.__file__)}")
TASKS = [{"id": 0, "prio": 1, "name": "a"}, {"id": 1, "prio": 2, "name": "b"}]
HELLO = {"kind": "hello", "version": 1, "ncpus": 1, "hz": 1000000, "tasks": TASKS}
def ev(first):
    return {"kind": "events", "first": first, "lost": 0,
            "events": [(1000 + first, 2, 0, 0, 0, 0), (1001 + first, 2, 0, 1, 0, 0)]}
m = Model()
m.frame(ev(0))                                  # the hello was lost
m.frame(dict(HELLO, repeat=True))               # the repeat starts the stream
m.frame(ev(2))
m.frame(dict(HELLO, repeat=True))               # repeat while streaming: nothing reset
m.frame(ev(4))
check("decoder: a repeated hello recovers a lost one and keeps the history",
      m.streaming and m.events_total == 4 and m.hz == 1000000, (m.streaming, m.events_total))
m.frame(dict(HELLO, repeat=False))              # a new stream starts from scratch
check("decoder: a new stream's hello resets", m.events_total == 0, m.events_total)

# v2 frames: 16 event types ('D'), object names ('O'); instances and the
# communication flow the model derives from them
from ghazni_scope.protocol import parse                    # noqa: E402
import struct                                              # noqa: E402
def zz(v):
    return (v << 1) ^ (v >> 63)
def vi(v):
    out = bytearray()
    while True:
        out.append((v & 0x7F) | (0x80 if v > 0x7F else 0))
        v >>= 7
        if not v:
            return bytes(out)
evs = [(1, 0, 254, 1, 0), (8, 1, 0, 2, 1 | 7 << 8), (11, 1, 2, 0, 0), (1, 0, 1, 3, 4),
       (12, 0, 0, 1, 0x4), (2, 0, 1, 0, 0), (13, 1, 1, 9, 42)]       # type, cpu, a, b, arg
raw = bytearray(b"D" + struct.pack("<QH", 0, len(evs)) + b"\0" + struct.pack("<I", 0) + struct.pack("<Q", 100))
for typ, cpu, a, b, arg in evs:
    raw += vi(zz(10)) + bytes([typ | cpu << 4, a])
    if typ in (1, 5, 8, 9, 10, 11, 12, 13):
        raw += bytes([b])
    if typ in (1, 3, 6, 8, 9, 10, 11, 12, 13):
        raw += vi(arg)
f = parse(bytes(raw))
check("decoder: v2 event frame (16 types, a, b, arg)",
      f and [e[1:] for e in f["events"]] == [(t, c, a, b, g) for t, c, a, b, g in evs], f)
o = parse(b"O\x02\x01\0" + b"serial".ljust(16, b"\0") + b"pong".ljust(16, b"\0") + b"uart".ljust(16, b"\0"))
check("decoder: object names", o == {"kind": "objects", "endpoints": ["serial", "pong"], "notifications": ["uart"], "irqs": {}, "ntfn_kinds": []}, o)
# v3: types above 15 escaped (low nibble 0, then the type), interrupt names in 'O', 32-byte task stats
raw3 = bytearray(b"D" + struct.pack("<QH", 0, 3) + b"\0" + struct.pack("<I", 0) + struct.pack("<Q", 100))
raw3 += vi(zz(0)) + bytes([3 | 1 << 4, 5]) + vi(33)                       # IRQ 33 on CPU 1, during task 5
raw3 += vi(zz(7)) + bytes([0 | 1 << 4, 16, 5]) + vi(33)                   # IRQ_END
raw3 += vi(zz(3)) + bytes([0 | 0 << 4, 17, 4, 12]) + vi(3)                # task 4: priority 3 -> 12
f3 = parse(bytes(raw3))
check("decoder v3: escaped event types (IRQ_END, PRIO)",
      f3 and [e[1:] for e in f3["events"]] == [(3, 1, 5, 0, 33), (16, 1, 5, 0, 33), (17, 0, 4, 12, 3)], f3)
o3 = parse(b"O\x01\x00\x02" + b"pong".ljust(16, b"\0") + struct.pack("<H", 33) + b"uart_rx".ljust(14, b"\0")
           + struct.pack("<H", 30) + b"timer".ljust(14, b"\0"))
check("decoder v3: interrupt names", o3 and o3["irqs"] == {33: "uart_rx", 30: "timer"}, o3)
st3 = parse(b"S" + struct.pack("<Q", 5000) + bytes([1, 32, 0]) + struct.pack("<I", 0)
            + struct.pack("<BBBBIQIIQ", 7, 1, 10, 10, 0, 900, 100, 8192, 250))
check("decoder v3: stats with kernel time", st3 and st3["tasks"][0]["kern_us"] == 250 and st3["tasks"][0]["cpu_us"] == 900, st3)
mv3 = Model()
mv3.frame(HELLO)
mv3.frame(f3)
sv3 = mv3.snapshot()
check("model v3: interrupt handler time from IRQ to IRQ_END, a priority boost",
      len(sv3["isr"]) == 1 and sv3["isr_stats"][0][:2] == [33, 1] and sv3["isr_stats"][0][3] > 0
      and sv3["prios"] and sv3["prios"][0][1:] == (4, 12, 3), (sv3["isr"], sv3["isr_stats"], sv3["prios"]))
m = Model()
m.frame(HELLO)
m.frame(o)
m.frame(f)
snap = m.snapshot()
# text pieces (TEV_USTR), a state, a heap alloc/free pair
m2 = Model()
m2.frame(HELLO)
txt = b"hello, scope! this text is longer than one piece\0"
pieces = [txt[i:i + 4].ljust(4, b"\0") for i in range(0, len(txt), 4)]
ev2 = [(1000 + k, 14, 0, 1, 3 | (0x80 if k == 0 else 0), int.from_bytes(pc, "little")) for k, pc in enumerate(pieces)]
ev2 += [(2000, 14, 0, 1, 2 | 0x40 | 0x80, int.from_bytes(b"RUN\0", "little")),
        (3000, 15, 0, 1, 0, 64), (3001, 15, 0, 1, 0x80, 0x40001000),
        (3002, 15, 0, 1, 0, 32), (3003, 15, 0, 1, 0x80, 0x40002000),
        (4000, 15, 0, 1, 1, 64), (4001, 15, 0, 1, 0x81, 0x40001000)]
m2.frame({"kind": "events", "first": 0, "lost": 0, "events": ev2})
sn = m2.snapshot()
check("model: text pieces joined, a state, heap use and the block still allocated",
      sn["texts"] and sn["texts"][0][3] == "hello, scope! this text is longer than one piece"
      and sn["states"] and sn["states"][0][2:] == (2, "RUN")
      and sn["heap_now"].get("1") == [32, 96] and sn["heap_live"] == [[1, 0x40002000, sn["heap_live"][0][2], 32]],
      (sn["texts"], sn["states"], sn["heap_now"], sn["heap_live"]))
# heap corner cases: a free by another task, an address allocated twice, a free of an unknown block
m3 = Model()
m3.frame(HELLO)
ev3 = [(100, 15, 0, 1, 0, 64), (101, 15, 0, 1, 0x80, 0x5000),      # task 1 allocates
       (200, 15, 0, 2, 1, 64), (201, 15, 0, 2, 0x81, 0x5000),      # task 2 frees it (producer/consumer)
       (300, 15, 0, 1, 0, 32), (301, 15, 0, 1, 0x80, 0x6000),
       (400, 15, 0, 1, 0, 48), (401, 15, 0, 1, 0x80, 0x6000),      # 0x6000 again, never freed
       (500, 15, 0, 1, 1, 16), (501, 15, 0, 1, 0x81, 0x7000)]      # never allocated in the trace
m3.frame({"kind": "events", "first": 0, "lost": 0, "events": ev3})
sn3 = m3.snapshot()
check("model: heap counted against the allocating task, double allocation and unknown free flagged",
      sn3["heap_now"].get("1", [0])[0] == 48 and sn3["heap_now"].get("2", [0])[0] == 0
      and [x[3] for x in sn3["heap_live"]] == [48] and [w[1] for w in sn3["heap_warn"]] == ["double", "unknown"],
      (sn3["heap_now"], sn3["heap_live"], sn3["heap_warn"]))
check("model: call, served, signal -> waiter, user event, one finished instance",
      [0, "ep", 1, 1] in snap["comm"] and [1, "srv", 2, 1] in snap["comm"] and [1, "ntw", 1, 1] in snap["comm"]
      and snap["users"] and snap["users"][0][1:] == (1, 9, 42) and len(snap["instances"]) == 1, snap["comm"])

# 0.20: blocking reasons, mutex holders, semaphore counts, who serves whom
mb = Model()
mb.frame(HELLO)
mb.frame({"kind": "objects", "endpoints": ["pong"], "notifications": ["lock", "sem"], "irqs": {},
          "ntfn_kinds": ["mutex", "semaphore"]})
# switch arg: state 6 (wait) | kind 2 (notification) << 8 | object 0 << 16
evb = [(90, 1, 0, 254, 2, 0),                     # task 2 runs
       (100, 18, 0, 1, 0, 0),                     # task 1 takes mutex 0
       (110, 1, 0, 2, 1, 6 | 2 << 8 | 0 << 16),   # task 2 blocks on it, task 1 runs
       (150, 12, 0, 1, 0, 0),                     # task 1 unlocks
       (151, 18, 0, 2, 0, 0),                     # handed to task 2
       (152, 2, 0, 2, 0, 0),                      # task 2 woken
       (160, 12, 0, 1, 1, 3),                     # task 1 gives the semaphore: count 3
       (170, 8, 0, 2, 1, 0 | 5 << 8),             # task 2 CALLs endpoint 0, delivered to task 1
       (180, 11, 0, 1, 2, 0)]                     # task 1 replies
mb.frame({"kind": "events", "first": 0, "lost": 0, "events": evb})
sb = mb.snapshot()
check("model 0.20: blocked on a mutex (and why), who held it, semaphore count, who served whom",
      [tuple(x[3:]) for x in sb["blocked"]] == [(6, 2, 0)]
      and [tuple(x[:2]) for x in sb["holds"]] == [(0, 1)] and [x[:2] for x in sb["open_holds"]] == [[0, 2]]
      and [tuple(x[1:]) for x in sb["semcount"]] == [(1, 3)] and [tuple(x[:3]) for x in sb["serves"]] == [(0, 1, 2)],
      (sb["blocked"], sb["holds"], sb["open_holds"], sb["semcount"], sb["serves"]))

# triggers: parsing, and hits from the model's own evaluation
from ghazni_scope.model import parse_trigger               # noqa: E402
bad = []
for t in ("resp pong 5ms", "resp pong >5", "nosuch x", "state 1"):
    try:
        parse_trigger(t)
        bad.append(t)
    except ValueError:
        pass
check("triggers: malformed conditions are refused with a reason", not bad, bad)
mt = Model()
mt.frame(HELLO)
for spec in ("isr * >5us", "user 9 >40", "state 2 RUN", "resp * >1ms"):
    mt.add_trigger(spec)
mt.add_trigger("user 9 >40")                               # the same again: one trigger
mt.frame(f3)                                               # IRQ 33 for 7 ticks (7 us at 1 MHz)
mt.frame(f)                                                # user event ch 9 = 42
mt.frame(m2_events := {"kind": "events", "first": 100, "lost": 0, "events": ev2})
ts = {x["text"]: x["hits"] for x in mt.snapshot()["triggers"]}
check("triggers: IRQ handler time, user value, state entered; no hit below the limit; duplicates merged",
      ts == {"isr * >5us": 1, "user 9 >40": 1, "state 2 RUN": 1, "resp * >1ms": 0}, ts)

from ghazni_scope import cli as _gs                         # noqa: E402
check("UDP stream: datagrams only from the target (others on the network dropped)",
      _gs.from_target("192.168.1.50", "192.168.1.50") and not _gs.from_target("192.168.1.50", "192.168.1.66")
      and _gs.from_target("127.0.0.1", "127.0.0.1"))


# ---- the C encoder (include/scope_encode.h) against the decoder: every
# event type, 32-bit arguments, a backward timestamp, COBS blocks
print("=== C encoder -> Python decoder ===")
import subprocess, tempfile                                # noqa: E402
from ghazni_scope.protocol import Splitter                 # noqa: E402
with tempfile.TemporaryDirectory() as tmp:
    exe = os.path.join(tmp, "encode_test")
    cc = os.environ.get("CC", "cc")
    subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", os.path.join(ROOT, "include"),
                    os.path.join(ROOT, "tests", "encode_test.c"), "-o", exe], check=True)
    out = subprocess.run([exe], capture_output=True, check=True).stdout
items = Splitter().feed(out)
frames = [parse(x) for k, x in items if k == "frame"]
texts = [x for k, x in items if k == "text"]
want = [tuple(int(v) for v in line.split()) for line in texts[1:]]
got = frames[0]["events"] if frames and frames[0] else []
check("C encoder: one frame, sequence and lost count", len(frames) == 1 and frames[0]["first"] == 42
      and frames[0]["lost"] == 7 and len(got) == 300, frames and frames[0] and (frames[0]["first"], frames[0]["lost"], len(got)))
check("C encoder: all 300 events decode to what was encoded (types 1..18)", [tuple(e) for e in got] == want,
      next(((g, w) for g, w in zip(got, want) if tuple(g) != w), None))
check("C encoder: console text between frames kept", texts[:1] == ["text between frames"], texts[:1])

# ---- FreeRTOS: the OS byte of the hello, queue and event group objects
print("=== FreeRTOS frames ===")
hf = parse(b"H" + bytes([3, 1, 1, 0, 1, 0, 0]) + struct.pack("<Q", 25000000)
           + bytes([0, 2, 0, 0]) + b"producer".ljust(16, b"\0"))
check("hello: OS byte 1 = FreeRTOS, task names", hf and hf["os"] == "FreeRTOS" and hf["tasks"][0]["name"] == "producer"
      and hf["hz"] == 25000000, hf)
of = parse(b"O\x00\x02\x00" + b"samples".ljust(16, b"\0") + b"flags".ljust(16, b"\0") + bytes([3, 4]))
check("objects: queue and event group kinds", of and of["ntfn_kinds"] == ["queue", "event group"]
      and of["notifications"] == ["samples", "flags"], of)
mf = Model()
mf.frame(dict(HELLO, os="FreeRTOS"))
mf.frame(of)
mf.frame({"kind": "events", "first": 0, "lost": 0, "events": [
    (100, 12, 0, 0, 0, 1),                   # task a sends to the queue: 1 message waiting
    (110, 12, 0, 0, 0, 2),
    (120, 18, 0, 1, 0, 1),                   # task b receives: 1 left
    (130, 1, 0, 1, 0, 4 | 2 << 8 | 0 << 16), # b blocks receiving on object 0 (the queue)
    (140, 12, 0, 0, 1, 0x3),                 # a sets bits 0x3 in the event group
]})
sf = mf.snapshot()
check("model: FreeRTOS stream, queue fill level counted (send +, receive -)",
      sf["os"] == "FreeRTOS" and [tuple(x[1:]) for x in sf["semcount"]] == [(0, 1), (0, 2), (0, 1)],
      (sf["os"], sf["semcount"]))
check("model: event group bits are not counted as a fill level",
      all(x[1] != 1 for x in sf["semcount"]), sf["semcount"])

# ---- live deltas: exactly what arrived since the last one
print("=== live view deltas ===")
from ghazni_scope.model import Model as _M, Log as _Log   # noqa: E402
lg = _Log(maxlen=5)
for i in range(3):
    lg.append(i)
m0 = lg.added
for i in range(3, 10):
    lg.append(i)
check("live deltas: a list counts what was appended; what came since a count, as much as is kept",
      lg.new_since(m0) == [5, 6, 7, 8, 9] and lg.new_since(lg.added) == [] and lg.new_since(8) == [8, 9],
      (lg.new_since(m0), lg.new_since(8)))
dm = _M()
full = dm.snapshot()
dm.events.append((0.10, "wake", 0, 1, 0, 0))
dm.events.append((0.20, "wake", 0, 2, 0, 0))
d1 = dm.snapshot(after=full["_added"])
dm.now = 0.3
dm.events.append((0.15, "irq", 1, 0, 0, 5))      # the other CPU, late: older than what was sent
dm.events.append((0.30, "wake", 0, 3, 0, 0))
d2 = dm.snapshot(after=d1["_added"])
d3 = dm.snapshot(after=d2["_added"])
check("live deltas: each event sent once, a late one (another CPU, older than the last sent) too",
      [e[0] for e in d1["events"]] == [0.10, 0.20] and [e[0] for e in d2["events"]] == [0.15, 0.30]
      and d3["events"] == [], (d1["events"], d2["events"], d3["events"]))

# ---- RTT through a GDB server: a fake server holding the target's memory;
# the buffer wraps (write offset behind the read offset)
print("=== RTT reader (GDB remote protocol) ===")
import socket, threading                                    # noqa: E402
from ghazni_scope.rtt import Gdb, RttReader                # noqa: E402
mem = bytearray(0x1000)
CB, NAME, DATA, SIZE = 0x100, 0x200, 0x400, 16
mem[CB:CB + 11] = b"SEGGER RTT\0"
struct.pack_into("<ii", mem, CB + 16, 1, 0)
struct.pack_into("<IIIIII", mem, CB + 24, NAME, DATA, SIZE, 3, 12, 0)     # wr 3, rd 12: wrapped
mem[NAME:NAME + 6] = b"Scope\0"
mem[DATA + 12:DATA + 16] = b"ABCD"
mem[DATA:DATA + 3] = b"EFG"
log = []
def fake_gdb(srv):
    c, _ = srv.accept()
    buf = b""
    def reply(body):
        c.sendall(b"$" + body + b"#" + b"%02x" % (sum(body) & 0xFF))
    while True:
        d = c.recv(4096)
        if not d:
            return
        buf += d
        while buf:
            if buf[:1] in (b"+", b"-"):
                buf = buf[1:]
                continue
            if buf[:1] == b"\x03":
                buf = buf[1:]
                log.append("halt")
                reply(b"T05")
                continue
            if b"#" not in buf or len(buf) < buf.index(b"#") + 3:
                break
            end = buf.index(b"#")
            body, buf = buf[1:end], buf[end + 3:]
            c.sendall(b"+")
            if body == b"?":
                reply(b"T05")
            elif body == b"c":
                log.append("go")
            elif body.startswith(b"m"):
                addr, n = (int(x, 16) for x in body[1:].split(b","))
                reply(bytes(mem[addr:addr + n]).hex().encode())
            elif body.startswith(b"M"):
                spec, data = body[1:].split(b":")
                addr, n = (int(x, 16) for x in spec.split(b","))
                mem[addr:addr + n] = bytes.fromhex(data.decode())
                reply(b"OK")
            elif body == b"D":
                reply(b"OK")
                return
srv = socket.socket(); srv.bind(("127.0.0.1", 0)); srv.listen(1)
threading.Thread(target=fake_gdb, args=(srv,), daemon=True).start()
g = Gdb(f"127.0.0.1:{srv.getsockname()[1]}")
r = RttReader(g, CB)
got = r.poll()
rd, = struct.unpack_from("<I", mem, CB + 24 + 16)
again = r.poll()
g.close()
check("RTT: finds the 'Scope' up-buffer, reads across the wrap, moves the read offset on",
      r.name == "Scope" and got == b"ABCDEFG" and rd == 3 and again == b"", (r.name, got, rd, again))
check("RTT: the CPU is stopped only around the reads and runs again after", log[-1] in ("go", "halt") and log.count("go") >= 2, log)

# ---- heap events from two CPUs at once: each operation is two events (size,
# then address); both CPUs' idle tasks (and code before the scheduler) share
# one task id, so the halves interleave and must be paired per CPU
print("=== heap: two CPUs, the same task id ===")
mh = Model()
mh.frame(dict(HELLO, ncpus=2))
IDLE_ = 0xFF
mh.frame({"kind": "events", "first": 0, "lost": 0, "events": [
    (100, 15, 0, IDLE_, 0, 64),        (101, 15, 1, IDLE_, 0, 32),          # CPU 0 and 1: sizes
    (102, 15, 0, IDLE_, 0x80, 0x1000), (103, 15, 1, IDLE_, 0x80, 0x2000),   # then the addresses
    (200, 15, 1, IDLE_, 1, 0),         (201, 15, 1, IDLE_, 0x81, 0x1000),   # CPU 1 frees CPU 0's block
]})
sh = mh.snapshot()
check("heap: halves paired per CPU (no lost allocation, no unknown free)",
      not sh["heap_warn"] and [x[1] for x in sh["heap_live"]] == [0x2000] and [x[3] for x in sh["heap_live"]] == [32],
      (sh["heap_warn"], sh["heap_live"]))

# ---- snapshot (--snapshot-gdb): the recorder's RAM, laid out as scope_snap
# says, back to a stream; two CPUs, 64-bit pointers, one ring wrapped
print("=== snapshot: RAM -> stream ===")
from ghazni_scope.snapshot import take, MAGIC          # noqa: E402
from ghazni_scope.protocol import Splitter, parse      # noqa: E402
RING_N, BASE = 8, 0x1000
lay = {"ring": 0x1000, "head": 0x1200, "tail": 0x1210, "lost": 0x1220, "tasks": 0x1300, "ntasks": 0x13F0,
       "objs": 0x1400, "nobjs": 0x14F0, "irqs": 0x1500, "nirqs": 0x15F0}
TASK, OBJ, IRQ = 40, 20, 16             # record sizes; name at 0 (task: prio 16, base 17; object: kind 16)
desc = bytearray(MAGIC + bytes([1, 8, 2, 1]) + struct.pack("<IQ", RING_N, 1000000)
                 + struct.pack("<10H", TASK, 0, 16, 17, OBJ, 0, 16, IRQ, 2, 1) + b"\0" * 4)
desc += struct.pack("<10Q", *(lay[k] for k in ("ring", "head", "tail", "lost", "tasks", "ntasks", "objs",
                                               "nobjs", "irqs", "nirqs")))
mem = bytearray(0x2000)
mem[0x1F00:0x1F00 + len(desc)] = desc
def evb(t, typ, a, b=0, arg=0, cpu=0):
    return struct.pack("<QBBBBI", t, typ, cpu, a, b, arg)
# CPU 0: 11 events written into a ring of 8 (the oldest three overwritten); CPU 1: 3
for k in range(11):
    o = lay["ring"] + (k % RING_N) * 16
    mem[o:o + 16] = evb(1000 + 10 * k, 1, k % 2, (k + 1) % 2, 4)
for k in range(3):
    o = lay["ring"] + RING_N * 16 + k * 16
    mem[o:o + 16] = evb(1005 + 10 * k, 2, 1, cpu=1)
struct.pack_into("<2I", mem, lay["head"], 11, 3)
for i, (n, prio) in enumerate((("alpha", 3), ("beta", 2))):
    o = lay["tasks"] + i * TASK
    mem[o:o + 16] = n.encode().ljust(16, b"\0"); mem[o + 17] = prio
mem[lay["ntasks"]] = 2
mem[lay["objs"]:lay["objs"] + 16] = b"tick100".ljust(16, b"\0"); mem[lay["objs"] + 16] = 5
mem[lay["nobjs"]] = 1
mem[lay["irqs"]:lay["irqs"] + 2] = struct.pack("<H", 7); mem[lay["irqs"] + 2:lay["irqs"] + 16] = b"uart".ljust(14, b"\0")
mem[lay["nirqs"]] = 1
data, info = take(lambda a, n: bytes(mem[a:a + n]), 0x1F00)
frames = [parse(x[1]) for x in Splitter().feed(data) if x[0] == "frame"]
evs = [e for f in frames if f["kind"] == "events" for e in f["events"]]
check("snapshot: hello (2 CPUs, FreeRTOS, names), objects (timer), interrupts, then the events, stopped",
      [f["kind"] for f in frames] == ["hello", "objects", "events", "stopped"] and frames[0]["ncpus"] == 2
      and frames[0]["os"] == "FreeRTOS" and [t["name"] for t in frames[0]["tasks"]] == ["alpha", "beta"]
      and frames[0]["tasks"][0]["prio"] == 3 and frames[1]["ntfn_kinds"] == ["timer"] and frames[1]["irqs"] == {7: "uart"},
      frames[:2])
check("snapshot: the wrapped ring's last 8 (oldest first) and the other CPU's 3, merged by time",
      len(evs) == 11 and [e[0] for e in evs] == sorted(e[0] for e in evs) and evs[0][0] == 1005
      and min(e[0] for e in evs if e[2] == 0) == 1030 and info["events"] == 11 and info["flight_recorder"],
      (evs[:4], info))

# ---- --compare: two hand-made recordings, task "work" runs 1 ms then 3 ms
# every 10 ms; matched by name, rates per second, --max-regress exit codes
print("=== compare: two recordings ===")
import subprocess, tempfile, json as _json              # noqa: E402
from ghazni_scope.snapshot import wire                  # noqa: E402
def recording(path, run_ms, extra_task=False):
    names = ["work", "other"] + (["new"] if extra_task else [])
    h = bytearray(b"H" + bytes([3, 1, len(names), 0, 1, 0, 0]) + struct.pack("<Q", 1000000))
    for i, n in enumerate(names):
        h += bytes([i, 2, 0, 0]) + n.encode().ljust(16, b"\0")
    evs = []
    for k in range(100):                    # 1 s: work runs, sleeps (7); other runs 0.5 ms
        t = 10000 * k
        evs += [(t, 1, 0, 0xFF, 0, 2), (t + run_ms * 1000, 1, 0, 0, 1, 7), (t + run_ms * 1000 + 500, 1, 0, 1, 0xFF, 7)]
        if extra_task:                      # "new" runs too, only in this recording
            evs += [(t + run_ms * 1000 + 600, 1, 0, 0xFF, 2, 2), (t + run_ms * 1000 + 700, 1, 0, 2, 0xFF, 7)]
    f = bytearray(b"E" + struct.pack("<QHxI", 0, len(evs), 0))
    for e in evs:
        f += struct.pack("<QBBBBI", e[0], e[1], e[2], e[3], e[4], e[5])
    with open(path, "wb") as fh:
        fh.write(wire(bytes(h)) + wire(b"O" + bytes([0, 0, 0])) + wire(bytes(f)))
with tempfile.TemporaryDirectory() as tmp:
    r1, r3, r4 = (os.path.join(tmp, n) for n in ("one.gzscope", "three.gzscope", "plus.gzscope"))
    recording(r1, 1); recording(r3, 3); recording(r4, 1, extra_task=True)
    from ghazni_scope.compare import load, metrics, compare as cmp
    ma, mb = metrics(load(r1)), metrics(load(r3))
    rows, bad = cmp(ma, mb, 20)
    w = mb["tasks"]["work"]
    check("compare: per task from the run segments: CPU %, runs per second, execution time",
          abs(ma["tasks"]["work"]["cpu_pct"] - 10) < 0.5 and abs(w["cpu_pct"] - 30) < 1.5
          and abs(w["exec_max_ms"] - 3) < 0.01 and 90 <= w["runs_per_s"] <= 101, (ma["tasks"]["work"], w))
    check("compare: 1 ms -> 3 ms is worse by more than 20 % (execution, CPU); the other task is not",
          any(b.startswith("task work: exec_max_ms") for b in bad) and any("work: cpu_pct" in b for b in bad)
          and not any("other" in b for b in bad), bad)
    tool = [sys.executable, "-m", "ghazni_scope"]
    env = dict(os.environ, PYTHONPATH=ROOT) if not os.environ.get("SCOPE_INSTALLED") else dict(os.environ)
    run = lambda *x: subprocess.run(tool + list(x), capture_output=True, text=True, env=env, timeout=60)
    js = os.path.join(tmp, "c.json")
    p_same, p_worse = run("--compare", r1, r1, "--max-regress", "20%"), run("--compare", r1, r3, "--max-regress", "20", "--json", js)
    p_bad, p_new = run("--compare", r1, os.path.join(tmp, "none")), run("--compare", r1, r4, "--max-regress", "20")
    jd = _json.load(open(js)) if os.path.exists(js) else {}
    check("compare: exit 0 alike, 3 worse (with --json), 2 unreadable; a task only in one side is listed",
          (p_same.returncode, p_worse.returncode, p_bad.returncode, p_new.returncode) == (0, 3, 2, 0)
          and "<< worse" in p_worse.stdout and len(jd.get("worse", [])) >= 2 and "only in after" in p_new.stdout,
          (p_same.returncode, p_worse.returncode, p_bad.returncode, p_new.returncode, p_bad.stderr[-200:], p_new.stdout[-300:]))

# ---- release notes (tools/release_notes.py): one version's CHANGELOG section
print("=== release notes ===")
sys.path.insert(0, os.path.join(ROOT, "tools"))
from release_notes import notes                       # noqa: E402
CL = "# changes\n\n## 0.2.0\n\n- b\n- c\n\n## 0.1.0\n\n- a\n"
check("release notes: a version's section only, nothing of the next; none for a version not there",
      notes("0.2.0", CL) == "- b\n- c\n" and notes("0.1.0", CL) == "- a\n" and notes("0.3.0", CL) is None,
      (notes("0.2.0", CL), notes("0.1.0", CL), notes("0.3.0", CL)))
cur = __import__("ghazni_scope").__version__
check("release notes: this version has its section in CHANGELOG.md (a release needs it)",
      bool(notes(cur, open(os.path.join(ROOT, "CHANGELOG.md"), encoding="utf-8").read())), cur)

# ---- long recordings (recfile.py): a 10-minute file, indexed, and a window
# of it read from the middle in the file's own time
print("=== long recording: index and windows ===")
from ghazni_scope.recfile import RecordingFile        # noqa: E402
sys.path.insert(0, os.path.join(ROOT, "tests"))
from make_long_recording import make as long_recording  # noqa: E402
with tempfile.TemporaryDirectory() as tmp:
    lp = os.path.join(tmp, "long.gzscope")
    long_recording(lp)
    rf = RecordingFile(lp)
    ov = rf.overview
    check("long recording: indexed: 10 minutes, CPU per second (10 %, 40 % from 300 s), a place to start every few s",
          rf.long and 599 < rf.duration < 600.1 and len(ov) == 600 and abs(ov[100] - 10) < 0.5 and abs(ov[350] - 40) < 0.5
          and len(rf.checks) > 50, (rf.duration, ov[100], ov[350], len(rf.checks)))
    w = rf.window(300.0, 400.0)
    ws = w.snapshot()
    segs = [x for x in ws["segments"] if x[1] in (0, 1)]
    check("long recording: a window from the middle keeps the file's time, names, and only about that part",
          segs and 296 <= min(x[2] for x in segs) <= 300 and 399.9 <= max(x[3] for x in segs) <= 401
          and {v["name"] for v in ws["tasks"].values()} == {"a", "b"}
          and any(x[1] == 1 for x in segs) and len(segs) < 3500,
          (segs and (min(x[2] for x in segs), max(x[3] for x in segs)), len(segs)))

    # through the tool: --replay of the long file, then /recinfo, /recwindow, /load
    import socket, urllib.request, time as _t
    so = socket.socket(); so.bind(("127.0.0.1", 0)); wport = so.getsockname()[1]; so.close()
    tool = subprocess.Popen([sys.executable, "-m", "ghazni_scope", "--replay", lp, "--port", str(wport), "--quiet"], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    get = lambda path, data=None: _json.loads(urllib.request.urlopen(urllib.request.Request(
        f"http://127.0.0.1:{wport}{path}", data=data, method="POST" if data is not None else "GET"), timeout=30).read())
    try:
        for _ in range(100):
            try:
                info = get("/recinfo")
                if info.get("long"):
                    break
            except OSError:
                pass
            _t.sleep(0.1)
        # the live stream, compressed (what a browser asks for): decoded, the first message whole
        import zlib as _zlib
        rs = urllib.request.urlopen(urllib.request.Request(f"http://127.0.0.1:{wport}/stream",
                                                           headers={"Accept-Encoding": "gzip"}), timeout=30)
        zd, got = _zlib.decompressobj(31), b""
        while b"\n\n" not in got:
            got += zd.decompress(rs.read1(65536))
        rs.close()
        gz = (rs.headers.get("Content-Encoding"), got.split(b"\n", 1)[0],
              "tasks" in _json.loads(got.split(b"\n\n", 1)[0].split(b"data: ", 1)[1]))
        w = get("/recwindow?t=200", b"")
        _t.sleep(0.3)
        sn = get("/snapshot")
        segs = [x for x in sn["segments"] if x[1] in (0, 1)]
        up = get("/load", open(lp, "rb").read())
        info2 = get("/recinfo")
        back = get("/live", b"")
        info3 = get("/recinfo")
    finally:
        tool.kill(); tool.wait()
    check("long recording through the tool: /recinfo (whole length, overview, last window), /recwindow loads 142.5..257.5 s",
          info.get("long") and len(info["overview"]) == 600 and abs(info["window"][0] - 485) < 1
          and w.get("ok") and abs(w["window"][0] - 142.5) < 0.01 and segs and 138 <= min(x[2] for x in segs) <= 143
          and 257 <= max(x[3] for x in segs) <= 259, (info.get("window"), w, segs and (min(x[2] for x in segs), max(x[3] for x in segs))))
    check("live stream compressed (gzip) when the browser accepts it: the first message decodes whole",
          gz == ("gzip", b"event: full", True), gz)
    check("long recording through the tool: opened in the page (/load, to disk), long; back to --replay's own file after",
          up.get("ok") and up.get("long") and info2.get("long") and back.get("ok") and info3.get("long"), (up, info2.get("long"), info3.get("long")))

# ---- a damaged frame (a serial line has no checksum): an event of a CPU the
# stream never announced: the frame is dropped and counted, nothing drawn from it
print("=== damaged frames ===")
dm2 = _M()
dm2.frame({"kind": "hello", "hz": 1000, "ncpus": 2, "repeat": False, "os": "FreeRTOS",
           "tasks": [{"id": 0, "name": "a", "prio": 1}]})
dm2.frame({"kind": "events", "first": 0, "lost": 0, "events": [(1, 1, 0, 0xFE, 0, 2), (2, 1, 1, 0xFE, 0, 2)]})
dm2.frame({"kind": "events", "first": 2, "lost": 0, "events": [(3, 1, 6, 0, 0xFE, 2), (4, 1, 0, 0, 0xFE, 2)]})   # CPU 6
dm2.frame({"kind": "events", "first": 4, "lost": 0, "events": [(5, 1, 1, 0xFE, 0, 2)]})
sd = dm2.snapshot()
check("damaged frame: an event of a CPU not announced -> the frame dropped and counted, no gap after it",
      sd["counters"]["damaged"] == 1 and sd["counters"]["gaps"] == 0 and sd["counters"]["events"] == 3
      and all(x[0] in (0, 1) for x in sd["segments"] + sd["open"]), (sd["counters"], sd["open"]))

# ---- other devices: --bind with a token (127.0.0.2 stands in for a LAN address)
print("=== web view for other devices ===")
import socket as _so, urllib.request as _ur, urllib.error as _ue, time as _tm    # noqa: E402
_s = _so.socket(); _s.bind(("127.0.0.1", 0)); _port = _s.getsockname()[1]; _s.close()
_env = dict(os.environ, PYTHONPATH=ROOT) if not os.environ.get("SCOPE_INSTALLED") else dict(os.environ)
_tool = subprocess.Popen([sys.executable, "-m", "ghazni_scope", "--exec", "sleep 30", "--bind", "127.0.0.2",
                          "--port", str(_port), "--token", "k3y", "--quiet"], env=_env,
                         stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)


class _NoRedirect(_ur.HTTPRedirectHandler):
    def redirect_request(self, *a, **k):
        return None


def _get(path, cookie=None):
    req = _ur.Request(f"http://127.0.0.2:{_port}{path}", headers={"Cookie": cookie} if cookie else {})
    try:
        r = _ur.build_opener(_NoRedirect).open(req, timeout=10)
        return r.status, r.headers, r.read()
    except _ue.HTTPError as e:
        return e.code, e.headers, e.read()


try:
    for _ in range(100):
        try:
            _so.create_connection(("127.0.0.2", _port), timeout=1).close()
            break
        except OSError:
            _tm.sleep(0.1)
    no = _get("/"), _get("/snapshot"), _get("/?token=wrong")
    yes = _get("/?token=k3y")
    cookie = (yes[1].get("Set-Cookie") or "").split(";")[0]
    page, snap, bad = _get("/", cookie), _get("/snapshot", cookie), _get("/snapshot", "gzscope=nope")
finally:
    _tool.kill()
    _out = _tool.communicate()[1]
check("other devices: nothing without the token (page, data, a wrong token: 403)",
      [x[0] for x in no] == [403, 403, 403] and bad[0] == 403, [x[0] for x in no] + [bad[0]])
check("other devices: the token in the address once -> a cookie, sent to the plain address; then all works",
      yes[0] == 303 and yes[1].get("Location") == "/" and cookie == "gzscope=k3y"
      and page[0] == 200 and b"Ghazni Scope" in page[2] and snap[0] == 200 and b'"tasks"' in snap[2],
      (yes[0], yes[1].get("Location"), cookie, page[0], snap[0]))
check("other devices: the tool prints the address with its token",
      f"http://127.0.0.2:{_port}/?token=k3y" in _out, _out[-300:])

sys.exit(1 if fails else 0)
