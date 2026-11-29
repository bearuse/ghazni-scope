"""Two recordings side by side (ghazni-scope --compare BEFORE AFTER): per
task, interrupt and object, what changed; --max-regress PCT for CI.

Tasks, interrupts and objects are matched by name. Counts become rates
(per second), since two recordings are rarely the same length; times are
the worst and the average seen. CPU % is from the run segments, so a
snapshot (no statistics frames) compares too. MIT License - see LICENSE."""
import collections

from .model import Model
from .protocol import Splitter, parse, IDLE, NONE

# what --max-regress watches: a larger value is worse
WATCH = ("resp_max_ms", "exec_max_ms", "lat_max_ms", "cpu_pct")
# below these, a change is noise, not a regression (absolute)
FLOOR = {"resp_max_ms": 0.05, "exec_max_ms": 0.05, "lat_max_ms": 0.05, "cpu_pct": 0.5,
         "isr_max_us": 2.0}


def load(path):
    m, sp = Model(), Splitter()
    with open(path, "rb") as f:
        while True:
            d = f.read(65536)
            if not d:
                break
            for kind, x in sp.feed(d):
                if kind == "frame":
                    fr = parse(x)
                    if fr:
                        m.frame(fr)
    return m


def metrics(m):
    s = m.snapshot()
    dur = max(s["now"], 1e-9)
    run = collections.Counter()
    for cpu, task, a, b in list(s["segments"]) + list(s["open"]):
        run[task] += b - a
    tasks = {}
    for r in s["table"]:
        if not r["runs"] or r["id"] in (IDLE, NONE):
            continue
        inst = r["instances"] or {}
        tasks[r["name"]] = {
            "runs_per_s": r["runs"] / dur,
            "cpu_pct": run[r["id"]] / (dur * s["ncpus"]) * 100,
            "exec_avg_ms": inst.get("exec_avg", 0.0), "exec_max_ms": inst.get("exec_max", 0.0),
            "resp_avg_ms": inst.get("resp_avg", 0.0), "resp_max_ms": inst.get("resp_max", 0.0),
            "lat_avg_ms": r["avg_lat_ms"], "lat_max_ms": r["max_lat_ms"],
            "heap_peak": (s["heap_now"].get(str(r["id"])) or [0, 0])[1],
        }
    irq_names = s["objects"].get("irqs", {})
    isrs = {}
    for num, n, tot, mx in s["isr_stats"]:
        name = irq_names.get(str(num)) or f"IRQ {num}"
        isrs[name] = {"per_s": n / dur, "isr_avg_us": tot / n * 1e6 if n else 0.0, "isr_max_us": mx * 1e6}
    names = s["objects"].get("notifications", [])
    objs = collections.defaultdict(lambda: {"signals_per_s": 0.0, "takes_per_s": 0.0})
    with m.lock:                            # a live model keeps changing: a copy under its lock
        evs = list(m.events)
    for e in evs:
        if e[1] in ("signal", "take") and e[4] < len(names):
            objs[names[e[4]]]["signals_per_s" if e[1] == "signal" else "takes_per_s"] += 1 / dur
    c = s["counters"]
    return {"duration_s": dur, "events": c["events"], "lost": c["lost"], "cpus": s["ncpus"],
            "os": s["os"], "tasks": tasks, "isrs": isrs, "objects": dict(objs)}


def _pct(a, b):
    if a == b:
        return 0.0
    return (b - a) / a * 100 if a else float("inf")


def compare(a, b, max_regress=None):
    """-> rows [(section, name, metric, before, after, change %, regressed)], regressions"""
    rows, bad = [], []
    for sec, key, mets in (("task", "tasks", ("cpu_pct", "runs_per_s", "exec_avg_ms", "exec_max_ms",
                                              "resp_avg_ms", "resp_max_ms", "lat_avg_ms", "lat_max_ms", "heap_peak")),
                           ("isr", "isrs", ("per_s", "isr_avg_us", "isr_max_us")),
                           ("object", "objects", ("signals_per_s", "takes_per_s"))):
        for name in sorted(set(a[key]) | set(b[key])):
            x, y = a[key].get(name), b[key].get(name)
            if x is None or y is None:
                rows.append((sec, name, "only in " + ("after" if x is None else "before"), None, None, None, False))
                continue
            for met in mets:
                va, vb = x[met], y[met]
                ch = _pct(va, vb)
                watched = met in WATCH or met == "isr_max_us"
                reg = (max_regress is not None and watched and vb - va > FLOOR.get(met, 0)
                       and ch > max_regress)
                rows.append((sec, name, met, va, vb, ch, reg))
                if reg:
                    bad.append(f"{sec} {name}: {met} {va:.3f} -> {vb:.3f} (+{ch:.0f} %)")
    return rows, bad


LABEL = {"cpu_pct": "CPU %", "runs_per_s": "runs/s", "exec_avg_ms": "exec avg ms", "exec_max_ms": "exec max ms",
         "resp_avg_ms": "resp avg ms", "resp_max_ms": "resp max ms", "lat_avg_ms": "wake lat avg ms",
         "lat_max_ms": "wake lat max ms", "heap_peak": "heap peak B", "per_s": "per s",
         "isr_avg_us": "handler avg us", "isr_max_us": "handler max us", "signals_per_s": "sent/given per s",
         "takes_per_s": "received/taken per s"}


def report(a, b, rows, names=("before", "after"), changed_only=False):
    out = [f"{'':34}{names[0][:14]:>14} {names[1][:14]:>14}  change",
           f"{'recording':34}{a['duration_s']:13.3f}s {b['duration_s']:13.3f}s",
           f"{'events (lost)':34}{a['events']:>8} ({a['lost']:>3}) {b['events']:>8} ({b['lost']:>3})"]
    last = None
    for sec, name, met, va, vb, ch, reg in rows:
        if va is None:
            out.append(f"{sec} {name}: {met}")
            continue
        if changed_only and abs(ch) < 5:
            continue
        if (sec, name) != last:
            out.append(f"{sec} {name}")
            last = (sec, name)
        chs = "" if ch == 0 else ("new" if ch == float("inf") else f"{ch:+.0f} %")
        out.append(f"  {LABEL.get(met, met):32}{va:14.3f} {vb:14.3f}  {chs}{'  << worse' if reg else ''}")
    return "\n".join(out)
