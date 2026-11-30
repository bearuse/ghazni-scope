#!/usr/bin/env python3
"""End to end: build the demo (examples/common/demo.c for FreeRTOS,
examples/zephyr for Zephyr, examples/threadx-mps2 for ThreadX, examples/rtthread-mps2
for RT-Thread) for a target, run it, read its stream with
ghazni-scope --check and check what the Scope saw.

    tests/run_freertos.py posix     FreeRTOS on Linux (POSIX port)
    tests/run_freertos.py mps2      FreeRTOS on Cortex-M3 in QEMU (mps2-an385)
    tests/run_freertos.py mps2-rtt  the same, the stream read from an RTT buffer through
                                    QEMU's GDB server (as a debug probe would)
    tests/run_freertos.py mps2-snapshot  no stream: the last events read from RAM through QEMU's GDB
                                    server, while running and after a crash (flight recorder)
    tests/run_freertos.py esp32     ESP32 (two CPUs, ESP-IDF) in Espressif's QEMU: with ESP-IDF
                                    (export.sh) or Docker (image espressif/idf, IDF_IMAGE)
    tests/run_freertos.py esp32c3   ESP32-C3 (RISC-V, one CPU), the same way
    tests/run_freertos.py zephyr    Zephyr (examples/zephyr) as a Linux program (native_sim):
                                    needs ZEPHYR_BASE (a Zephyr tree) and its Python packages
    tests/run_freertos.py zephyr-m3 the same on Cortex-M3 in QEMU: also ZEPHYR_SDK_INSTALL_DIR
                                    (the ARM toolchain) and ZMODS (the cmsis module)
    tests/run_freertos.py zephyr-smp the same on two CPUs (qemu_x86_64, SMP): the SDK's x86_64
                                    toolchain and qemu-system-x86_64
    tests/run_freertos.py threadx   ThreadX (examples/threadx-mps2) on Cortex-M3 in QEMU: the
                                    stream, a snapshot of a running board, a flight recorder after a crash
    tests/run_freertos.py rtthread  RT-Thread (examples/rtthread-mps2) on Cortex-M3 in QEMU, the same
                                    (RT-Thread's kernel: tools/get-rtthread.sh)
    tests/run_freertos.py           all of them (skipped where the tools are missing)
"""
import json, os, shutil, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# the tool: this checkout's package, or (SCOPE_INSTALLED=1) the installed command
SCOPE = ["ghazni-scope"] if os.environ.get("SCOPE_INSTALLED") else [sys.executable, "-m", "ghazni_scope"]
TOOL_ENV = dict(os.environ) if os.environ.get("SCOPE_INSTALLED") else \
    dict(os.environ, PYTHONPATH=ROOT + os.pathsep + os.environ.get("PYTHONPATH", ""))
QEMU = os.environ.get("QEMU_ARM", "qemu-system-arm")
fails = 0


def check(name, ok, detail=""):
    global fails
    print(f"  [{'PASS' if ok else 'FAIL'}] {name}" + ("" if ok else f": {str(detail)[:1500]}"))
    fails += not ok


def scope(cmd, secs, source=None):
    """Run the target program under the host tool (or read it with `source`,
    other tool arguments); returns its summary."""
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "s.json")
        env = dict(TOOL_ENV, SCOPE_JSON=out)
        r = subprocess.run(SCOPE + (source or ["--exec", cmd]) + ["--check", str(secs), "--quiet"],
                           env=env, capture_output=True, text=True, timeout=secs + 90)
        print("   ", r.stdout.splitlines()[0] if r.stdout else r.stderr[-300:])
        if r.returncode != 0 or not os.path.exists(out):
            return None
        return json.load(open(out))


def verify(s, target):
    if not s:
        check(f"{target}: the stream started", False, "no summary")
        return
    names = {v["name"]: int(k) for k, v in s["tasks"].items()}
    c = s["counters"]
    check(f"{target}: stream from FreeRTOS, events and no loss",
          s["os"] == "FreeRTOS" and c["events"] > 2000 and c["lost"] == 0 and c["gaps"] == 0, (s["os"], c))
    check(f"{target}: all demo tasks named (idle task hidden as the CPU's idle)",
          {"producer", "consumer", "low", "mid", "high", "controller", "worker", "isr_handler", "tracer"} <= set(names)
          and not any(n.startswith("IDLE") for n in names), sorted(names))
    o = s["objects"]
    kinds = dict(zip(o["notifications"], o["ntfn_kinds"]))
    want = {"samples": "queue", "bus_lock": "mutex", "done": "semaphore", "isr_sem": "semaphore", "flags": "event group"}
    check(f"{target}: objects with names and kinds (the system's own may be there too)",
          all(kinds.get(k) == v for k, v in want.items()), kinds)
    obj = {n: i for i, n in enumerate(o["notifications"])}
    blk = s["blocked"] + [x[:6] for x in s["open_blocked"]]
    def blocked_on(task, name, state):
        return any(b[0] == names[task] and b[4] == 2 and b[5] == obj[name] and b[3] == state for b in blk)
    check(f"{target}: blocking reasons: consumer on the queue, high on the mutex, worker on the event group, "
          "isr_handler on its semaphore",
          blocked_on("consumer", "samples", 4) and blocked_on("high", "bus_lock", 4)
          and blocked_on("worker", "flags", 6) and blocked_on("isr_handler", "isr_sem", 4),
          [b for b in blk if b[4]][:12])
    check(f"{target}: delays seen as sleep", any(b[3] == 7 and b[0] == names["producer"] for b in blk), blk[:5])
    holds = [h for h in s["holds"] if h[0] == obj["bus_lock"]]
    check(f"{target}: mutex holders: low for ~30 ms, high briefly",
          any(h[1] == names["low"] and 0.02 < h[3] - h[2] < 0.06 for h in holds)
          and any(h[1] == names["high"] for h in holds), holds[:6])
    pr = [tuple(p[1:]) for p in s["prios"]]
    check(f"{target}: priority inheritance every cycle: low 1 -> 5 and back to 1",
          pr.count((names["low"], 5, 1)) >= 4 and pr.count((names["low"], 1, 5)) >= 4, pr[:6])
    q = [x[2] for x in s["semcount"] if x[1] == obj["samples"]]
    check(f"{target}: queue fill level rises and falls", q and max(q) >= 2 and min(q) == 0, q[:20])
    check(f"{target}: semaphore counts", any(x[1] == obj["done"] for x in s["semcount"])
          and any(x[1] == obj["isr_sem"] for x in s["semcount"]), s["semcount"][:6])
    isr = {x[0]: x for x in s["isr_stats"]}
    # spacing, not count against elapsed time: under an emulator on a busy
    # host the guest's clock runs on while its CPU waits, and late timer
    # interrupts merge (the count then lags the clock)
    starts = sorted(x[0] for x in s["isr"] if x[2] == 1)
    gaps = sorted(b - a for a, b in zip(starts, starts[1:]))
    med = gaps[len(gaps) // 2] if gaps else 0
    check(f"{target}: interrupt 'tick20' every 20 ms with its handler time",
          o["irqs"].get("1") == "tick20" and 1 in isr and isr[1][1] >= 50 and isr[1][3] > 0
          and 0.015 <= med <= 0.03, (o["irqs"], s["isr_stats"], round(med, 4)))
    comm = {(x[0], x[1], x[2]): x[3] for x in s["comm"]}
    check(f"{target}: communication flow: producer -> queue -> consumer, interrupt tick20 -> isr_sem -> isr_handler",
          comm.get((names["producer"], "ntfn", obj["samples"]), 0) > 100
          and comm.get((obj["samples"], "ntw", names["consumer"]), 0) > 10
          and comm.get((1, "isig", obj["isr_sem"]), 0) > 20
          and comm.get((obj["isr_sem"], "ntw", names["isr_handler"]), 0) > 20,
          ([comm.get(k, 0) for k in ((names["producer"], "ntfn", obj["samples"]), (obj["samples"], "ntw", names["consumer"]),
                                    (1, "isig", obj["isr_sem"]), (obj["isr_sem"], "ntw", names["isr_handler"]))],
          # on failure: who had the CPU, and how the consumer blocked (state: count)
          {r["name"]: (r["runs"], r["cpu_pct"], r["max_lat_ms"]) for r in s["table"]},
          __import__("collections").Counter((b[3], b[5]) for b in blk if b[0] == names["consumer"])))
    texts = [t[3] for t in s["texts"]]
    check(f"{target}: printf text, state machine, user values",
          any(t.startswith("sample ") and t.endswith(" processed") for t in texts)
          and any("waited" in t for t in texts)
          and {x[3] for x in s["states"]} >= {"IDLE", "MEASURE", "SEND"} and len(s["users"]) > 10,
          (texts[:3], s["states"][:3]))
    hp = s["heap_now"].get(str(names["consumer"]))
    check(f"{target}: heap: consumer's allocations seen, no warnings",
          hp and hp[1] > 0 and not s["heap_warn"], (hp, s["heap_warn"][:3]))
    tab = {r["name"]: r for r in s["table"]}
    check(f"{target}: statistics: CPU time and stack use per task",
          tab["low"]["cpu_ms"] > 0 and tab["consumer"]["stack"][0] > 0
          and tab["consumer"]["stack"][1] >= tab["consumer"]["stack"][0], {k: (v["cpu_ms"], v["stack"]) for k, v in tab.items()})
    check(f"{target}: wake-ups and run segments", len(s["segments"]) > 1000 and s["counters"]["switch_per_s"] > 100,
          (len(s["segments"]), c))
    # software timer, task notification, message buffer, stream buffer (0.7)
    want = {"tick100": "timer", "log_mb": "message buffer", "rx_sb": "stream buffer", "logger": "event"}
    check(f"{target}: timer, message and stream buffer, the notification of the task notified (named after it)",
          all(kinds.get(k) == v for k, v in want.items()), {k: kinds.get(k) for k in want})
    if all(kinds.get(k) == v for k, v in want.items()):
        tmr, mb, sb, ntf = obj["tick100"], obj["log_mb"], obj["rx_sb"], obj["logger"]
        ts = names["Tmr Svc"]
        cbs = [h[3] - h[2] for h in s["holds"] if h[0] == tmr]
        span = s["now"] - 0.3
        check(f"{target}: timer tick100 every 100 ms, its callback (in the timer task) ~1 ms",
              len(cbs) >= span / 0.1 * 0.6 and all(h[1] == ts for h in s["holds"] if h[0] == tmr)
              and 0.0003 < sorted(cbs)[len(cbs) // 2] < 0.004, (len(cbs), round(span, 2), [round(x, 4) for x in cbs[:6]]))
        n = len(cbs)
        flows = [(ts, "ntfn", tmr), (ts, "ntfn", ntf), (ntf, "ntw", names["logger"]),
                 (names["logger"], "ntfn", mb), (mb, "ntw", names["printer"]), (1, "isig", sb), (sb, "ntw", names["rx"])]
        got = [comm.get(k, 0) for k in flows]
        check(f"{target}: flows: timer task -> tick100 and -> logger's notification -> logger -> log_mb -> printer; "
              "tick20 -> rx_sb -> rx (every 2nd interrupt: 8 bytes)",
              all(g >= n - 2 for g in got[:5]) and got[5] > 20 and got[5] * 0.4 <= got[6] <= got[5] * 0.6
              and not any(k[1] == "ntw" and k[0] == tmr for k in comm), (n, got))
        check(f"{target}: blocking: rx on rx_sb, printer on log_mb (receiving), logger on its notification (waiting)",
              blocked_on("rx", "rx_sb", 4) and blocked_on("printer", "log_mb", 4) and blocked_on("logger", "logger", 6),
              [b for b in blk if b[0] in (names["rx"], names["printer"], names["logger"])][:6])
        fill = [x[2] for x in s["semcount"] if x[1] == sb]
        check(f"{target}: stream buffer fill: 4 and 8 bytes, emptied by rx", fill and 8 in fill and 0 in fill
              and 4 in fill, fill[:12])


def zephyr_verify(s, tag, irq, native=True):
    """the Zephyr demo (examples/zephyr): irq = the system clock's interrupt number"""
    if not s:
        check(f"{tag}: the stream started", False, "no summary")
        return
    names = {v["name"]: int(k) for k, v in s["tasks"].items()}
    c, o = s["counters"], s["objects"]
    check(f"{tag}: stream from Zephyr, events and no loss",
          s["os"] == "Zephyr" and c["events"] > 5000 and c["lost"] == 0 and c["gaps"] == 0, (s["os"], c))
    check(f"{tag}: threads named (idle and the boot's dummy thread not among them)",
          {"producer", "consumer", "low", "mid", "high", "controller", "isr_handler", "worker", "printer", "logger",
           "tracer", "main"} >= set(names)
          >= {"producer", "consumer", "low", "mid", "high", "controller", "isr_handler", "worker", "printer", "logger",
              "tracer"},
          sorted(names))
    check(f"{tag}: priorities carried as 127 - Zephyr's (higher = more urgent)",
          {k: s["tasks"][str(v)]["prio"] for k, v in names.items() if k in ("high", "low", "isr_handler")}
          == {"high": 122, "low": 118, "isr_handler": 123}, {k: s["tasks"][str(v)]["prio"] for k, v in names.items()})
    kinds = dict(zip(o["notifications"], o["ntfn_kinds"]))
    check(f"{tag}: k_msgq, k_mutex and k_sem with their names and kinds",
          {k: kinds.get(k) for k in ("samples", "bus_lock", "done", "isr_sem")}
          == {"samples": "queue", "bus_lock": "mutex", "done": "semaphore", "isr_sem": "semaphore"}, kinds)
    obj = {n: i for i, n in enumerate(o["notifications"])}
    blk = s["blocked"] + [x[:6] for x in s["open_blocked"]]
    on = lambda t, n, st: any(b[0] == names[t] and b[4] == 2 and b[5] == obj[n] and b[3] == st for b in blk)
    # native_sim: code takes no time, the consumer's ~3 ms sleeps lose to the bursts and the
    # producer blocks on the full queue; on a CPU it may keep up
    check(f"{tag}: blocking reasons: consumer on the queue, " + ("producer sending to it (full), " if native else "")
          + "high on the mutex, isr_handler on its semaphore; sleeps",
          on("consumer", "samples", 4) and (on("producer", "samples", 3) or not native) and on("high", "bus_lock", 4)
          and on("isr_handler", "isr_sem", 4) and any(b[3] == 7 and b[0] == names["controller"] for b in blk),
          [b for b in blk if b[4]][:8])
    holds = [h for h in s["holds"] if h[0] == obj["bus_lock"]]
    pr = [(p[1], p[2], p[3]) for p in s["prios"]]
    check(f"{tag}: low holds bus_lock ~30 ms and inherits high's priority every cycle (9 -> 5 -> 9)",
          any(h[1] == names["low"] and 0.025 < h[3] - h[2] < 0.06 for h in holds)
          and pr.count((names["low"], 122, 118)) >= 4 and pr.count((names["low"], 118, 122)) >= 4, (holds[:3], pr[:4]))
    q = [x[2] for x in s["semcount"] if x[1] == obj["samples"]]
    comm = {(x[0], x[1], x[2]): x[3] for x in s["comm"]}
    check(f"{tag}: queue fills and empties; flows producer -> samples -> consumer, "
          "sys_clock interrupt -> isr_sem -> isr_handler (k_timer every 20 ms)",
          q and max(q) == 8 and min(q) == 0 and comm.get((names["producer"], "ntfn", obj["samples"]), 0) > 1000
          and comm.get((obj["samples"], "ntw", names["consumer"]), 0) > 100
          and o["irqs"].get(str(irq)) == "sys_clock"
          and abs(comm.get((irq, "isig", obj["isr_sem"]), 0) - s["now"] / 0.02) <= s["now"] / 0.02 * 0.1
          and comm.get((obj["isr_sem"], "ntw", names["isr_handler"]), 0) >= s["now"] / 0.02 * 0.9,
          (q and (max(q), min(q)), o["irqs"], {k: v for k, v in comm.items() if v > 50}))
    # k_event and k_fifo
    ok = kinds.get("flags") == "event group" and kinds.get("jobs") == "queue"
    flows = [comm.get(k, 0) for k in ((names["controller"], "ntfn", obj.get("flags")), (obj.get("flags"), "ntw", names["worker"]),
                                      (names["worker"], "ntfn", obj.get("jobs")), (obj.get("jobs"), "ntw", names["printer"]))]
    check(f"{tag}: k_event flags (controller -> worker, waiting for bits) and k_fifo jobs (worker -> printer)",
          ok and on("worker", "flags", 6) and on("printer", "jobs", 4) and min(flows) >= s["now"] / 0.12 * 0.8
          and any(t.startswith("job ") for t in (x[3] for x in s["texts"])),
          (kinds.get("flags"), kinds.get("jobs"), flows, round(s["now"] / 0.12)))
    hp = s["heap_now"].get(str(names["consumer"]))
    sizes = {x[3] for x in s["heap_live"]} | {abs(x[2]) for x in s["heap"] if x[1] == names["consumer"]}
    hc = s["heap_now"].get(str(names["controller"]))
    check(f"{tag}: heap: consumer's k_malloc / k_free (64..256 bytes) and controller's own k_heap "
          "(k_heap_alloc / k_heap_free, 32..64 bytes), all freed, no warnings",
          hp is not None and hp[1] >= 64 and hc is not None and hc[0] == 0 and 32 <= hc[1] <= 64
          and not s["heap_warn"] and len(s["heap"]) > 100,
          (hp, hc, s["heap_warn"][:3], len(s["heap"]), sorted(sizes)[:8]))
    # k_mem_slab (a count of free blocks) and k_pipe (bytes in it)
    slab = [x[2] for x in s["semcount"] if x[1] == obj.get("job_slab")]
    pipe = [x[2] for x in s["semcount"] if x[1] == obj.get("log_pipe")]
    check(f"{tag}: k_mem_slab job_slab: worker takes a block (4 -> 3), printer frees it; "
          "k_pipe log_pipe: printer writes 4 bytes, logger waits for 8 and is woken by the second",
          kinds.get("job_slab") == "semaphore" and kinds.get("log_pipe") == "stream buffer"
          and set(slab) == {3, 4} and slab.count(3) >= s["now"] / 0.12 * 0.8
          and set(pipe) == {0, 4, 8} and on("logger", "log_pipe", 4)
          and comm.get((names["printer"], "ntfn", obj["log_pipe"]), 0) >= s["now"] / 0.12 * 0.8
          and comm.get((obj["log_pipe"], "ntw", names["logger"]), 0) >= s["now"] / 0.24 * 0.8,
          (kinds.get("job_slab"), kinds.get("log_pipe"), sorted(set(slab)), sorted(set(pipe)),
           comm.get((names["printer"], "ntfn", obj.get("log_pipe")), 0), comm.get((obj.get("log_pipe"), "ntw", names["logger"]), 0)))
    texts = [t[3] for t in s["texts"]]
    tab = {r["name"]: r for r in s["table"]}
    check(f"{tag}: text, state machine, user values; statistics: busy-wait CPU time and stack use",
          any(t.startswith("sample ") for t in texts) and any("waited" in t for t in texts)
          and {x[3] for x in s["states"]} >= {"IDLE", "MEASURE", "SEND"} and len(s["users"]) > 10
          and tab["low"]["cpu_ms"] > 100 and tab["consumer"]["stack"][0] > 0,
          (texts[:2], {k: (v["cpu_ms"], v["stack"]) for k, v in tab.items()}))


def threadx_verify(s, tag="threadx"):
    """the ThreadX demo (examples/threadx-mps2/main.c)"""
    if not s:
        check(f"{tag}: the stream started", False, "no summary")
        return
    names = {v["name"]: int(k) for k, v in s["tasks"].items()}
    c, o = s["counters"], s["objects"]
    check(f"{tag}: stream from ThreadX, events and no loss",
          s["os"] == "ThreadX" and c["events"] > 5000 and c["lost"] == 0 and c["gaps"] == 0, (s["os"], c))
    check(f"{tag}: threads named, ThreadX's own timer thread among them",
          {"producer", "consumer", "low", "mid", "high", "controller", "worker", "isr_handler", "logger", "printer",
           "tracer", "System Timer Th"} == set(names), sorted(names))
    prio = {v["name"]: v.get("prio") for v in s["tasks"].values()}
    check(f"{tag}: priorities carried as 127 - ThreadX's (higher = more urgent): high 5 -> 122, tracer 31 -> 96",
          prio.get("high") == 122 and prio.get("low") == 118 and prio.get("tracer") == 96, prio)
    kinds = dict(zip(o["notifications"], o["ntfn_kinds"]))
    want = {"samples": "queue", "log_q": "queue", "bus_lock": "mutex", "done": "semaphore", "isr_sem": "semaphore",
            "log_sem": "semaphore", "flags": "event group", "tick100": "timer", "blocks": "semaphore"}
    check(f"{tag}: objects found by the recorder, with ThreadX's names and their kinds", kinds == want, kinds)
    if kinds != want:
        return
    obj = {n: i for i, n in enumerate(o["notifications"])}
    blk = s["blocked"] + [x[:6] for x in s["open_blocked"]]
    def blocked_on(task, name, state):
        return any(b[0] == names[task] and b[4] == 2 and b[5] == obj[name] and b[3] == state for b in blk)
    check(f"{tag}: blocking reasons read from the thread: consumer on the queue (receiving), producer on it "
          "(sending, full), high on the mutex, worker on the event flags, isr_handler and logger on semaphores, "
          "printer on log_q",
          blocked_on("consumer", "samples", 4) and blocked_on("producer", "samples", 3)
          and blocked_on("high", "bus_lock", 4) and blocked_on("worker", "flags", 6)
          and blocked_on("isr_handler", "isr_sem", 4) and blocked_on("logger", "log_sem", 4)
          and blocked_on("printer", "log_q", 4),
          __import__("collections").Counter((b[0], b[3], b[5]) for b in blk if b[4] == 2))
    check(f"{tag}: tx_thread_sleep seen as sleep", any(b[3] == 7 and b[0] == names["producer"] for b in blk), blk[:5])
    holds = [h for h in s["holds"] if h[0] == obj["bus_lock"]]
    check(f"{tag}: mutex holders: low for ~30 ms, high briefly",
          any(h[1] == names["low"] and 0.02 < h[3] - h[2] < 0.06 for h in holds)
          and any(h[1] == names["high"] for h in holds), holds[:6])
    pr = [tuple(p[1:]) for p in s["prios"]]
    check(f"{tag}: priority inheritance (TX_INHERIT) every cycle: low 9 -> 5 and back (118 -> 122 -> 118)",
          pr.count((names["low"], 122, 118)) >= 4 and pr.count((names["low"], 118, 122)) >= 4, pr[:6])
    q = [x[2] for x in s["semcount"] if x[1] == obj["samples"]]
    check(f"{tag}: queue fill level rises to full (8) and falls to 0", q and max(q) == 8 and min(q) == 0, sorted(set(q)))
    check(f"{tag}: semaphore counts", any(x[1] == obj["done"] and x[2] == 1 for x in s["semcount"])
          and any(x[1] == obj["isr_sem"] for x in s["semcount"]), s["semcount"][:6])
    comm = {(x[0], x[1], x[2]): x[3] for x in s["comm"]}
    flows = [(names["producer"], "ntfn", obj["samples"]), (obj["samples"], "ntw", names["consumer"]),
             (24, "isig", obj["isr_sem"]), (obj["isr_sem"], "ntw", names["isr_handler"]),
             (names["System Timer Th"], "ntfn", obj["log_sem"]), (obj["log_sem"], "ntw", names["logger"]),
             (names["logger"], "ntfn", obj["log_q"]), (obj["log_q"], "ntw", names["printer"]),
             (names["controller"], "ntfn", obj["flags"]), (obj["flags"], "ntw", names["worker"]),
             (obj["bus_lock"], "ntw", names["high"]), (15, "irqw", names["System Timer Th"])]
    got = [comm.get(k, 0) for k in flows]
    span = s["now"]
    check(f"{tag}: who wakes whom: producer -> samples -> consumer, timer0 -> isr_sem -> isr_handler, "
          "the timer thread -> log_sem -> logger -> log_q -> printer, controller -> flags -> worker, "
          "bus_lock -> high, SysTick -> the timer thread",
          got[0] > 100 and got[1] > 10 and got[2] >= span / 0.02 * 0.6 and got[3] >= got[2] * 0.9
          and all(g >= span / 0.1 * 0.6 for g in got[4:8]) and got[8] > 5 and got[9] > 5 and got[10] >= 4
          and got[11] > 100
          and not any(k[1] == "ntw" and k[2] == names["low"] for k in comm),     # inheritance is no wake-up
          list(zip(flows, got)))
    cbs = [h for h in s["holds"] if h[0] == obj["tick100"]]
    check(f"{tag}: application timer tick100: an expiry every 100 ms, its callback in ThreadX's timer thread",
          len(cbs) >= span / 0.1 * 0.6 and all(h[1] == names["System Timer Th"] for h in cbs)
          and comm.get((names["System Timer Th"], "ntfn", obj["tick100"]), 0) >= len(cbs) - 1,
          (len(cbs), cbs[:3]))
    free = [x[2] for x in s["semcount"] if x[1] == obj["blocks"]]
    check(f"{tag}: block pool 'blocks' as a count of free blocks: logger takes one (4 -> 3), printer gives it back",
          free and set(free) == {3, 4} and free.count(3) >= span / 0.1 * 0.6, sorted(set(free)))
    isr = {x[0]: x for x in s["isr_stats"]}
    st = sorted(x[3] for x in s["isr"] if x[2] == 15)
    p99 = st[len(st) * 99 // 100] if st else 1      # (the first few ms: interrupts held off at start-up)
    starts = sorted(x[0] for x in s["isr"] if x[2] == 24)
    gaps = sorted(b - a for a, b in zip(starts, starts[1:]))
    med = gaps[len(gaps) // 2] if gaps else 0
    check(f"{tag}: interrupts by exception number: SysTick (15) at 1 kHz taking microseconds, timer0 (24) every 20 ms, with handler times",
          o["irqs"].get("15") == "SysTick" and o["irqs"].get("24") == "timer0" and 24 in isr and isr[24][3] > 0
          and 15 in isr and isr[15][1] >= span * 1000 * 0.6 and p99 < 0.0002 and 0.015 <= med <= 0.03,
          (o["irqs"], s["isr_stats"], round(med, 4), p99))
    texts = [t[3] for t in s["texts"]]
    check(f"{tag}: printf text, state machine, user values",
          any(t.startswith("sample ") and t.endswith(" processed") for t in texts)
          and any("waited" in t for t in texts) and any(t.startswith("log #") for t in texts)
          and {x[3] for x in s["states"]} >= {"IDLE", "MEASURE", "SEND"} and len(s["users"]) > 10,
          (texts[:3], s["states"][:3]))
    hp = s["heap_now"].get(str(names["consumer"]))
    allocs = [h for h in s["heap"] if h[1] == names["consumer"] and h[2] == 0] if "heap" in s else None
    check(f"{tag}: byte pool: consumer's tx_byte_allocate / tx_byte_release seen, no warnings",
          hp and hp[1] > 0 and hp[0] <= 256 and not s["heap_warn"], (hp, s["heap_warn"][:3]))
    tab = {r["name"]: r for r in s["table"]}
    check(f"{tag}: statistics: CPU time and stack use per thread (ThreadX's stack fill), the tracer under 10 %",
          tab["low"]["cpu_ms"] > 0 and tab["mid"]["cpu_ms"] > tab["low"]["cpu_ms"]
          and 0 < tab["consumer"]["stack"][0] < tab["consumer"]["stack"][1] == 1024
          and tab["tracer"]["cpu_ms"] < 0.10 * s["now"] * 1000,
          {k: (v["cpu_ms"], v["stack"]) for k, v in tab.items()})
    check(f"{tag}: switches and run segments, the CPU idle in between",
          len(s["segments"]) > 2000 and c["switch_per_s"] > 300
          and any(x[1] == "switch" and x[4] == 255 for x in s["events"]), (len(s["segments"]), c))


def rtthread_verify(s, tag="rtthread"):
    """the RT-Thread demo (examples/rtthread-mps2/main.c)"""
    if not s:
        check(f"{tag}: the stream started", False, "no summary")
        return
    names = {v["name"]: int(k) for k, v in s["tasks"].items()}
    c, o = s["counters"], s["objects"]
    span = s["now"]
    check(f"{tag}: stream from RT-Thread, events and no loss",
          s["os"] == "RT-Thread" and c["events"] > 5000 and c["lost"] == 0 and c["gaps"] == 0, (s["os"], c))
    check(f"{tag}: threads named (RT-Thread's main and timer threads among them, idle as the CPU's idle)",
          {"producer", "consumer", "low", "mid", "high", "controller", "worker", "isr_handler", "logger", "printer",
           "tracer", "main", "timer"} == set(names), sorted(names))
    prio = {v["name"]: v.get("prio") for v in s["tasks"].values()}
    check(f"{tag}: priorities carried as 127 - RT-Thread's: high 5 -> 122, low 9 -> 118, tracer 30 -> 97",
          prio.get("high") == 122 and prio.get("low") == 118 and prio.get("tracer") == 97, prio)
    kinds = dict(zip(o["notifications"], o["ntfn_kinds"]))
    want = {"samples": "queue", "log_mb": "queue", "bus_lock": "mutex", "done": "semaphore", "isr_sem": "semaphore",
            "log_sem": "semaphore", "flags": "event group", "tick100": "timer", "blocks": "semaphore"}
    check(f"{tag}: objects with RT-Thread's names and their kinds (the threads' own timers left out)",
          all(kinds.get(k) == v for k, v in want.items())
          and not any(n in kinds for n in ("producer", "low", "high")), kinds)
    if not all(kinds.get(k) == v for k, v in want.items()):
        return
    obj = {n: i for i, n in enumerate(o["notifications"])}
    blk = s["blocked"] + [x[:6] for x in s["open_blocked"]]
    def blocked_on(task, name, state):
        return any(b[0] == names[task] and b[4] == 2 and b[5] == obj[name] and b[3] == state for b in blk)
    check(f"{tag}: blocking reasons (the last object tried): consumer on the queue, producer sending to it "
          "(full), high on the mutex, worker on the event, isr_handler and logger on semaphores, printer on the mailbox",
          blocked_on("consumer", "samples", 4) and blocked_on("producer", "samples", 3) and blocked_on("high", "bus_lock", 4)
          and blocked_on("worker", "flags", 6) and blocked_on("isr_handler", "isr_sem", 4)
          and blocked_on("logger", "log_sem", 4) and blocked_on("printer", "log_mb", 4),
          __import__("collections").Counter((b[0], b[3], b[5]) for b in blk if b[4] == 2))
    check(f"{tag}: rt_thread_mdelay / delay_until seen as sleep (no object)",
          any(b[3] == 7 and b[4] == 0 and b[0] == names["producer"] for b in blk), blk[:5])
    holds = [h for h in s["holds"] if h[0] == obj["bus_lock"]]
    pr = [tuple(p[1:]) for p in s["prios"]]
    check(f"{tag}: low holds bus_lock ~30 ms and inherits high's priority every cycle (9 -> 5 -> 9)",
          any(h[1] == names["low"] and 0.02 < h[3] - h[2] < 0.06 for h in holds)
          and pr.count((names["low"], 122, 118)) >= 4 and pr.count((names["low"], 118, 122)) >= 4, (holds[:4], pr[:4]))
    q = [x[2] for x in s["semcount"] if x[1] == obj["samples"]]
    check(f"{tag}: queue fills to its 8 messages and empties", q and max(q) == 8 and min(q) == 0, sorted(set(q)))
    comm = {(x[0], x[1], x[2]): x[3] for x in s["comm"]}
    flows = [(names["producer"], "ntfn", obj["samples"]), (obj["samples"], "ntw", names["consumer"]),
             (24, "isig", obj["isr_sem"]), (obj["isr_sem"], "ntw", names["isr_handler"]),
             (names["timer"], "ntfn", obj["log_sem"]), (obj["log_sem"], "ntw", names["logger"]),
             (names["logger"], "ntfn", obj["log_mb"]), (obj["log_mb"], "ntw", names["printer"]),
             (names["controller"], "ntfn", obj["flags"]), (obj["flags"], "ntw", names["worker"]),
             (15, "irqw", names["producer"])]
    got = [comm.get(k, 0) for k in flows]
    check(f"{tag}: who wakes whom: producer -> samples -> consumer, timer0 -> isr_sem -> isr_handler, the timer "
          "thread -> log_sem -> logger -> log_mb -> printer, controller -> flags -> worker, SysTick ends a sleep",
          got[0] > 100 and got[1] > 10 and got[2] >= span / 0.02 * 0.6 and got[3] >= got[2] * 0.9
          and all(g >= span / 0.1 * 0.6 for g in got[4:8]) and got[8] > 5 and got[9] > 5 and got[10] > 100,
          list(zip(flows, got)))
    cbs = [h for h in s["holds"] if h[0] == obj["tick100"]]
    free = [x[2] for x in s["semcount"] if x[1] == obj["blocks"]]
    check(f"{tag}: soft timer tick100 every 100 ms in the timer thread; memory pool 'blocks' as free blocks (4 -> 3 -> 4)",
          len(cbs) >= span / 0.1 * 0.6 and all(h[1] == names["timer"] for h in cbs)
          and free and set(free) == {3, 4}, (len(cbs), sorted(set(free))))
    isr = {x[0]: x for x in s["isr_stats"]}
    st = sorted(x[3] for x in s["isr"] if x[2] == 15)
    p99 = st[len(st) * 99 // 100] if st else 1
    check(f"{tag}: interrupts by exception number: SysTick (15) at 1 kHz, timer0 (24) every 20 ms",
          o["irqs"].get("15") == "SysTick" and o["irqs"].get("24") == "timer0" and 24 in isr
          and 15 in isr and isr[15][1] >= span * 1000 * 0.6 and p99 < 0.0005, (o["irqs"], s["isr_stats"], p99))
    texts = [t[3] for t in s["texts"]]
    check(f"{tag}: printf text, state machine, user values",
          any(t.startswith("sample ") for t in texts) and any("waited" in t for t in texts)
          and any(t.startswith("log #") for t in texts)
          and {x[3] for x in s["states"]} >= {"IDLE", "MEASURE", "SEND"} and len(s["users"]) > 10, texts[:3])
    hp = s["heap_now"].get(str(names["consumer"]))
    check(f"{tag}: heap (rt_malloc / rt_free): consumer's blocks, no warnings",
          hp and 64 <= hp[1] <= 256 and not s["heap_warn"], (hp, s["heap_warn"][:3]))
    tab = {r["name"]: r for r in s["table"]}
    check(f"{tag}: statistics: CPU time and stack use per thread (RT-Thread's '#' fill), the tracer under 10 %",
          tab["mid"]["cpu_ms"] > tab["low"]["cpu_ms"] > 0 and 0 < tab["consumer"]["stack"][0] < tab["consumer"]["stack"][1] == 1024
          and tab["tracer"]["cpu_ms"] < 0.10 * span * 1000, {k: (v["cpu_ms"], v["stack"]) for k, v in tab.items()})


def live_stream(cmd, secs):
    """The browser's view of the stream: the full snapshot plus the live deltas
    -> (events, run segments) as the page would hold them, and a full snapshot after."""
    import socket, urllib.request
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    tool = subprocess.Popen(SCOPE + ["--exec", cmd, "--port", str(port), "--quiet"], env=TOOL_ENV,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    events, segs = [], []
    try:
        end = time.time() + secs + 10
        while time.time() < end:
            try:
                r = urllib.request.urlopen(f"http://127.0.0.1:{port}/stream", timeout=5)
                break
            except OSError:
                time.sleep(0.3)
        t_end = time.time() + secs
        data = b""
        for line in r:
            if line.startswith(b"data: "):
                d = json.loads(line[6:])
                events += [tuple(e) for e in d.get("events", [])]
                segs += [tuple(x) for x in d.get("segments", [])]
            if time.time() > t_end:
                break
        r.close()
        snap = json.load(urllib.request.urlopen(f"http://127.0.0.1:{port}/snapshot", timeout=10))
        snap["_page"] = urllib.request.urlopen(f"http://127.0.0.1:{port}/", timeout=10).read().decode()
    finally:
        tool.kill()
        tool.wait()
    return events, segs, snap


def make(d, *args):
    r = subprocess.run(["make", "-s", "-C", os.path.join(ROOT, "examples", d), *args], capture_output=True, text=True)
    if r.returncode:
        print(r.stdout[-2000:], r.stderr[-2000:])
    return r.returncode == 0


targets = sys.argv[1:] or ["posix", "mps2", "mps2-rtt", "mps2-snapshot", "esp32", "esp32c3", "zephyr", "zephyr-m3",
                           "zephyr-smp", "threadx", "rtthread"]
if "posix" in targets:
    print("=== FreeRTOS on Linux (POSIX port) ===")
    if make("freertos-posix"):
        exe = os.path.join(ROOT, "examples", "freertos-posix", "build", "demo")
        verify(scope(f"env SCOPE_RUN_S=8 {exe}", 3), "posix")
        # CI use: --fail-on (exit 3, JUnit XML), then the same conditions over the recording
        with tempfile.TemporaryDirectory() as tmp:
            rec, junit = os.path.join(tmp, "rec.bin"), os.path.join(tmp, "j.xml")
            conds = ["--fail-on", "resp consumer >1us", "--fail-on", "isr * >10s", "--fail-on", "lost"]
            r = subprocess.run(SCOPE + ["--exec", f"env SCOPE_RUN_S=8 {exe}", "--check", "3", "--quiet",
                                        "--record", rec, "--junit", junit] + conds,
                               env=TOOL_ENV, capture_output=True, text=True, timeout=120)
            import xml.etree.ElementTree as ET
            suite = ET.parse(junit).getroot() if os.path.exists(junit) else None
            cases = {c.get("name"): c.find("failure") is not None for c in suite} if suite is not None else {}
            check("posix: --fail-on: exit 3, the failed condition in the output and the JUnit report, the others pass",
                  r.returncode == 3 and "FAIL: resp consumer >1us" in r.stdout
                  and cases == {"resp consumer >1us": True, "isr * >10s": False, "lost": False}
                  and suite.get("failures") == "1", (r.returncode, r.stdout[-400:], cases))
            r2 = subprocess.run(SCOPE + ["--replay", rec, "--check", "0", "--quiet", "--fail-on", "isr * >10s",
                                         "--fail-on", "lost"], env=TOOL_ENV, capture_output=True, text=True, timeout=60)
            r3 = subprocess.run(SCOPE + ["--replay", rec, "--check", "0", "--quiet", "--fail-on", "resp consumer >1us"],
                                env=TOOL_ENV, capture_output=True, text=True, timeout=60)
            r4 = subprocess.run(SCOPE + ["--replay", rec, "--check", "0", "--fail-on", "resp consumer 5ms"],
                                env=TOOL_ENV, capture_output=True, text=True, timeout=60)
            check("posix: --fail-on over a recording: 0 when nothing happens, 3 when it does, 2 for a bad condition",
                  (r2.returncode, r3.returncode, r4.returncode) == (0, 3, 2), (r2.returncode, r3.returncode, r4.returncode))
        ev, sg, snap = live_stream(exe, 4)
        import collections
        t1 = max(e[0] for e in ev) - 0.05            # what both have for sure
        live = collections.Counter(e for e in ev if e[0] <= t1)
        model = collections.Counter(tuple(e) for e in snap["events"] if e[0] <= t1)
        segs = collections.Counter(x for x in sg if x[3] <= t1)
        smodel = collections.Counter(tuple(x) for x in snap["segments"] if x[3] <= t1)
        check("posix: the web page is served (packaged with the tool)",
              "<title>Ghazni Scope</title>" in snap["_page"] and 'id="cTrace"' in snap["_page"], snap["_page"][:200])
        check("posix: live view (snapshot + deltas) holds exactly what the tool has: no item twice, none missing",
              len(ev) > 2000 and live == model and segs == smodel,
              (len(ev), sum((live - model).values()), sum((model - live).values()),
               sum((segs - smodel).values()), sum((smodel - segs).values())))
    else:
        check("posix: build", False)
if "mps2" in targets:
    print("=== FreeRTOS on Cortex-M3 (QEMU mps2-an385) ===")
    if not shutil.which(QEMU) or not shutil.which("clang") or not shutil.which("ld.lld"):
        print("  [SKIP] needs qemu-system-arm, clang and ld.lld")
        if sys.argv[1:]:
            fails += 1
    elif make("freertos-mps2"):
        elf = os.path.join(ROOT, "examples", "freertos-mps2", "build", "demo.elf")
        verify(scope(f"{QEMU} -M mps2-an385 -display none -monitor none -serial stdio -kernel {elf}", 4), "mps2")
    else:
        check("mps2: build", False)
if "mps2-rtt" in targets:
    print("=== FreeRTOS on Cortex-M3, the stream through RTT (QEMU's GDB server as the probe) ===")
    if not shutil.which(QEMU) or not shutil.which("clang") or not shutil.which("ld.lld"):
        print("  [SKIP] needs qemu-system-arm, clang and ld.lld")
        if sys.argv[1:]:
            fails += 1
    elif make("freertos-mps2", "rtt"):
        import socket
        so = socket.socket(); so.bind(("127.0.0.1", 0)); gport = so.getsockname()[1]; so.close()
        elf = os.path.join(ROOT, "examples", "freertos-mps2", "build-rtt", "demo.elf")
        q = subprocess.Popen([QEMU, "-M", "mps2-an385", "-display", "none", "-monitor", "none", "-serial", "null",
                              "-gdb", f"tcp:127.0.0.1:{gport}", "-kernel", elf],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            verify(scope(None, 4, ["--rtt-gdb", f"127.0.0.1:{gport}", "--elf", elf]), "mps2-rtt")
        finally:
            q.kill()
            q.wait()
    else:
        check("mps2-rtt: build", False)
if "mps2-snapshot" in targets:
    print("=== FreeRTOS on Cortex-M3: snapshots through QEMU's GDB server (post-mortem) ===")
    if not shutil.which(QEMU) or not shutil.which("clang") or not shutil.which("ld.lld"):
        print("  [SKIP] needs qemu-system-arm, clang and ld.lld")
        if sys.argv[1:]:
            fails += 1
    elif make("freertos-mps2") and make("freertos-mps2", "snapshot"):
        import socket

        def snapshot_of(elf, after_s, again_s=None):
            so = socket.socket(); so.bind(("127.0.0.1", 0)); gport = so.getsockname()[1]; so.close()
            q = subprocess.Popen([QEMU, "-M", "mps2-an385", "-display", "none", "-monitor", "none", "-serial", "null",
                                  "-gdb", f"tcp:127.0.0.1:{gport}", "-kernel", elf],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                time.sleep(after_s)
                out = [scope(None, 0, ["--snapshot-gdb", f"127.0.0.1:{gport}", "--elf", elf])]
                if again_s:                 # it ran on: its clock moved (the module itself, for the time)
                    time.sleep(again_s)
                    sys.path.insert(0, ROOT)
                    from ghazni_scope.snapshot import from_gdb
                    out.append(from_gdb(f"127.0.0.1:{gport}", elf)[1])
                    time.sleep(again_s)
                    out.append(from_gdb(f"127.0.0.1:{gport}", elf)[1])
                return out
            finally:
                q.kill()
                q.wait()
        mps2 = os.path.join(ROOT, "examples", "freertos-mps2")
        a, b1, b2 = snapshot_of(os.path.join(mps2, "build", "demo.elf"), 2.0, 1.0)
        ok = a and b1 and b2
        names = {v["name"] for v in a["tasks"].values()} if a else set()
        kinds = dict(zip(a["objects"]["notifications"], a["objects"]["ntfn_kinds"])) if a else {}
        check("mps2-snapshot: a running target (the stream on): the ring's last 2048 events, task and object "
              "names and kinds, and it runs on after (a later snapshot is later)",
              ok and a["counters"]["events"] == 2048 and {"producer", "consumer", "tracer", "rx"} <= names
              and kinds.get("samples") == "queue" and kinds.get("tick100") == "timer"
              and len(a["segments"]) > 100 and b2["last_s"] > b1["last_s"] + 0.5,
              (a and a["counters"], b1, b2, sorted(names)))
        # the page's Snapshot button: the tool (serving, no stream) asked over HTTP
        import socket, urllib.request
        so = socket.socket(); so.bind(("127.0.0.1", 0)); gport = so.getsockname()[1]; so.close()
        so = socket.socket(); so.bind(("127.0.0.1", 0)); wport = so.getsockname()[1]; so.close()
        elf = os.path.join(mps2, "build", "demo.elf")
        q = subprocess.Popen([QEMU, "-M", "mps2-an385", "-display", "none", "-monitor", "none", "-serial", "null",
                              "-gdb", f"tcp:127.0.0.1:{gport}", "-kernel", elf], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        tool = subprocess.Popen(SCOPE + ["--exec", "sleep 30", "--port", str(wport), "--quiet"], env=TOOL_ENV,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            time.sleep(2.0)
            req = urllib.request.Request(f"http://127.0.0.1:{wport}/snapshot-gdb", method="POST",
                                         data=json.dumps({"gdb": f"127.0.0.1:{gport}", "elf": elf}).encode())
            r = json.load(urllib.request.urlopen(req, timeout=30))
            v = json.load(urllib.request.urlopen(f"http://127.0.0.1:{wport}/snapshot", timeout=10))
            src = json.load(urllib.request.urlopen(f"http://127.0.0.1:{wport}/source", timeout=10))
        except OSError as e:
            r, v, src = {"error": str(e)}, {}, {}
        finally:
            for p in (q, tool):
                p.kill()
                p.wait()
        check("mps2-snapshot: the page's Snapshot button (POST /snapshot-gdb): the board's last events in the views",
              r.get("ok") and r.get("events") == 2048 and v.get("os") == "FreeRTOS"
              and "consumer" in {t["name"] for t in v.get("tasks", {}).values()} and src.get("source", "").startswith("file:snapshot"),
              (r, src, v.get("os")))
        c, = snapshot_of(os.path.join(mps2, "build-snap", "demo.elf"), 3.0)
        if c:
            cnames = {int(k): v["name"] for k, v in c["tasks"].items()}
            sw = [e for e in c["events"] if e[1] == "switch"]
            texts = [t[3] for t in c["texts"]]
        check("mps2-snapshot: flight recorder (no tracer, no stream) after a crash at 1.5 s: the events up to it, "
              "the last switch into crasher, its last words last, nothing after",
              c and "tracer" not in cnames.values() and c["counters"]["events"] > 4000
              and 1.45 < c["now"] < 1.6 and cnames.get(sw[-1][4]) == "crasher"
              and texts and texts[-1] == "about to crash" and c["events"][-1][1] == "print"
              and c["events"][0][0] < 0.05,
              c and (c["counters"], c["now"], texts[-2:], [(e[0], cnames.get(e[4])) for e in sw[-2:]]))
    else:
        check("mps2-snapshot: build", False)
for chip in ("esp32", "esp32c3"):
    if chip not in targets:
        continue
    print("=== FreeRTOS on ESP32 (ESP-IDF, two CPUs, Espressif's QEMU) ===" if chip == "esp32" else
          "=== FreeRTOS on ESP32-C3 (ESP-IDF, RISC-V, one CPU, Espressif's QEMU) ===")
    image = os.environ.get("IDF_IMAGE", "espressif/idf:v5.3.2")
    native = shutil.which("idf.py")
    docker = not native and shutil.which("docker") and subprocess.run(
        ["docker", "image", "inspect", image], capture_output=True).returncode == 0
    ex = os.path.join(ROOT, "examples", "esp-idf")
    if not native and not docker:
        print(f"  [SKIP] needs ESP-IDF (. export.sh) or Docker with {image}")
        if sys.argv[1:]:
            fails += 1
    elif make("esp-idf", f"IDF_IMAGE={image}", f"CHIP={chip}"):
        cmd = f"{os.path.join(ex, 'qemu.sh')} {chip}" if native else \
            f"docker run --rm -i --entrypoint bash -v {ROOT}:/project -w /project/examples/esp-idf {image} qemu.sh {chip}"
        s = scope(cmd, 8)
        verify(s, chip)
        if s:
            cpus = {x[0] for x in s["segments"]}
            names = {v["name"]: int(k) for k, v in s["tasks"].items()}
            if chip == "esp32":
                on1 = {x[1] for x in s["segments"] if x[0] == 1}
                check("esp32: both CPUs run tasks; low, mid and high (pinned) only on CPU 1",
                      cpus == {0, 1} and {names["low"], names["mid"], names["high"]} <= on1
                      and not any(x[0] == 0 and x[1] in (names["low"], names["mid"], names["high"]) for x in s["segments"]),
                      (cpus, sorted(on1)))
            else:
                check("esp32c3: one CPU (the hello says so), every demo task runs on it",
                      s.get("ncpus") == 1 and cpus == {0}
                      and {"low", "mid", "high", "producer", "consumer", "worker"} <= set(names), (s.get("ncpus"), cpus))
        if docker:
            subprocess.run("docker ps -q --filter ancestor=" + image + " | xargs -r docker kill",
                           shell=True, capture_output=True)
    else:
        check(f"{chip}: build", False)
for tag in ("zephyr", "zephyr-m3"):
    if tag not in targets:
        continue
    m3 = tag == "zephyr-m3"
    print("=== Zephyr on Cortex-M3 (QEMU lm3s6965evb) ===" if m3 else
          "=== Zephyr (native_sim: Zephyr as a Linux program, simulated time) ===")
    need = os.environ.get("ZEPHYR_BASE") and shutil.which("cmake") and shutil.which("ninja") and (
        not m3 or (os.environ.get("ZEPHYR_SDK_INSTALL_DIR") and shutil.which(QEMU)))
    if not need:
        print("  [SKIP] needs ZEPHYR_BASE (a Zephyr tree, its Python packages), cmake and ninja"
              + ("; ZEPHYR_SDK_INSTALL_DIR (the ARM toolchain), qemu-system-arm, ZMODS (cmsis)" if m3 else ""))
        if sys.argv[1:]:
            fails += 1
    elif make("zephyr", *(["BOARD=qemu_cortex_m3", "ZMODS=" + os.environ.get("ZMODS", "")] if m3 else [])):
        zx = os.path.join(ROOT, "examples", "zephyr")
        if m3:
            s = scope(f"{QEMU} -cpu cortex-m3 -machine lm3s6965evb -display none -monitor none "
                      f"-serial stdio -kernel {zx}/build-qemu_cortex_m3/zephyr/zephyr.elf", 6)
        else:
            s = scope(f"{zx}/build-native_sim_native_64/zephyr/zephyr.exe --stop_at=12", 6)
        zephyr_verify(s, tag, 15 if m3 else 0, not m3)
        if m3:                          # a snapshot through QEMU's GDB server (--snapshot-gdb)
            import socket
            so = socket.socket(); so.bind(("127.0.0.1", 0)); gport = so.getsockname()[1]; so.close()
            elf = f"{zx}/build-qemu_cortex_m3/zephyr/zephyr.elf"
            q = subprocess.Popen(QEMU.split() + ["-cpu", "cortex-m3", "-machine", "lm3s6965evb", "-display", "none",
                                  "-monitor", "none", "-serial", "null", "-gdb", f"tcp:127.0.0.1:{gport}", "-kernel", elf],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                time.sleep(2.5)
                z = scope(None, 0, ["--snapshot-gdb", f"127.0.0.1:{gport}", "--elf", elf])
            finally:
                q.kill()
                q.wait()
            zn = {v["name"] for v in z["tasks"].values()} if z else set()
            zk = dict(zip(z["objects"]["notifications"], z["objects"]["ntfn_kinds"])) if z else {}
            check("zephyr-m3: snapshot through QEMU's GDB server: the ring's 2048 events, thread names, objects",
                  z and z["os"] == "Zephyr" and z["counters"]["events"] == 2048 and {"producer", "consumer", "tracer"} <= zn
                  and zk.get("samples") == "queue" and zk.get("bus_lock") == "mutex" and len(z["segments"]) > 100,
                  z and (z["os"], z["counters"], sorted(zn), zk))
        if s and m3:                    # real time on a CPU: the code's own time shows
            tab = {r["name"]: r for r in s["table"]}
            check("zephyr-m3: the threads' own CPU time (not zero as in native_sim), the tracer under 10 %",
                  tab["consumer"]["cpu_ms"] > 0 and tab["consumer"]["max_run_ms"] > 0 and tab["tracer"]["cpu_ms"] > 0
                  and tab["tracer"]["cpu_ms"] < 0.10 * s["now"] * 1000,     # ~5 %: uart_poll_out, byte by byte
                  {k: (v["cpu_ms"], v["max_run_ms"]) for k, v in tab.items()})
    else:
        check(f"{tag}: build", False)
if "zephyr-smp" in targets:
    print("=== Zephyr on two CPUs (QEMU qemu_x86_64, SMP) ===")
    qx = os.environ.get("QEMU_X86", "qemu-system-x86_64")
    if not (os.environ.get("ZEPHYR_BASE") and os.environ.get("ZEPHYR_SDK_INSTALL_DIR") and shutil.which(qx)
            and shutil.which("cmake") and shutil.which("ninja")):
        print("  [SKIP] needs ZEPHYR_BASE, ZEPHYR_SDK_INSTALL_DIR (the x86_64 toolchain), cmake, ninja, qemu-system-x86_64")
        if sys.argv[1:]:
            fails += 1
    elif make("zephyr", "BOARD=qemu_x86_64", "build-qemu_x86_64/zephyr/zephyr-qemu-main.elf"):
        z = os.path.join(ROOT, "examples", "zephyr", "build-qemu_x86_64", "zephyr")
        s = scope(f"{qx} -m 32 -cpu qemu64,+x2apic,mmx,mmxext,sse,sse2 -machine q35 -no-reboot -nographic "
                  f"-monitor none -serial stdio -smp cpus=2 -kernel {z}/zephyr-qemu-locore.elf "
                  f"-device loader,file={z}/zephyr-qemu-main.elf", 6)
        zephyr_verify(s, "zephyr-smp", 0, native=False)
        if s:
            names = {int(k): v["name"] for k, v in s["tasks"].items()}
            on = {c: {names.get(x[1]) for x in s["segments"] if x[0] == c} - {None} for c in (0, 1)}
            demo = {"producer", "consumer", "low", "mid", "high", "worker", "printer"}
            check("zephyr-smp: two CPUs announced, the demo's threads run on both, nothing lost or damaged",
                  s["ncpus"] == 2 and len(on[0] & demo) >= 4 and len(on[1] & demo) >= 4
                  and s["counters"]["lost"] == 0 and s["counters"].get("damaged", 0) == 0,
                  (s["ncpus"], {c: sorted(v) for c, v in on.items()}, s["counters"]))
    else:
        check("zephyr-smp: build", False)
if "threadx" in targets:
    print("=== ThreadX on Cortex-M3 (QEMU mps2-an385) ===")
    if not shutil.which(QEMU) or not shutil.which("clang") or not shutil.which("ld.lld"):
        print("  [SKIP] needs qemu-system-arm, clang and ld.lld")
        if sys.argv[1:]:
            fails += 1
    elif not os.path.exists(os.path.join(ROOT, "third_party", "threadx", "common", "inc", "tx_api.h")):
        print("  [SKIP] needs ThreadX: git submodule update --init third_party/threadx")
        if sys.argv[1:]:
            fails += 1
    elif make("threadx-mps2") and make("threadx-mps2", "snapshot"):
        import socket
        txd = os.path.join(ROOT, "examples", "threadx-mps2")
        elf = os.path.join(txd, "build", "demo.elf")
        threadx_verify(scope(f"{QEMU} -M mps2-an385 -display none -monitor none -serial stdio -kernel {elf}", 5))

        def tx_snapshot(elf, after_s):
            so = socket.socket(); so.bind(("127.0.0.1", 0)); gport = so.getsockname()[1]; so.close()
            q = subprocess.Popen([QEMU, "-M", "mps2-an385", "-display", "none", "-monitor", "none", "-serial", "null",
                                  "-gdb", f"tcp:127.0.0.1:{gport}", "-kernel", elf],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                time.sleep(after_s)
                return scope(None, 0, ["--snapshot-gdb", f"127.0.0.1:{gport}", "--elf", elf])
            finally:
                q.kill()
                q.wait()
        a = tx_snapshot(elf, 2.0)
        an = {v["name"] for v in a["tasks"].values()} if a else set()
        ak = dict(zip(a["objects"]["notifications"], a["objects"]["ntfn_kinds"])) if a else {}
        check("threadx: snapshot of the running board through QEMU's GDB server: the ring's last 2048 events, "
              "thread and object names",
              a and a["os"] == "ThreadX" and a["counters"]["events"] == 2048 and {"producer", "consumer", "tracer"} <= an
              and ak.get("samples") == "queue" and ak.get("bus_lock") == "mutex" and len(a["segments"]) > 100,
              a and (a["os"], a["counters"], sorted(an), ak))
        c = tx_snapshot(os.path.join(txd, "build-snap", "demo.elf"), 3.0)
        if c:
            cnames = {int(k): v["name"] for k, v in c["tasks"].items()}
            sw = [e for e in c["events"] if e[1] == "switch"]
            texts = [t[3] for t in c["texts"]]
        # 8192 events: the last ~1.2 s (the timer thread runs at every tick a sleep ends)
        check("threadx: flight recorder (no tracer, no stream) after a crash at 1.5 s: the ring full of the "
              "events before it, the last switch into crasher, its last words last",
              c and "tracer" not in cnames.values() and c["counters"]["events"] == 8192
              and c["now"] > 0.8 and cnames.get(sw[-1][4]) == "crasher"
              and texts and texts[-1] == "about to crash" and c["events"][-1][1] == "print",
              c and (c["counters"], c["now"], texts[-2:], [(e[0], cnames.get(e[4])) for e in sw[-2:]],
                     c["events"][-3:]))
    else:
        check("threadx: build", False)
if "rtthread" in targets:
    print("=== RT-Thread on Cortex-M3 (QEMU mps2-an385) ===")
    if not shutil.which(QEMU) or not shutil.which("clang") or not shutil.which("ld.lld"):
        print("  [SKIP] needs qemu-system-arm, clang and ld.lld")
        if sys.argv[1:]:
            fails += 1
    elif not os.path.exists(os.path.join(ROOT, "third_party", "rt-thread", "include", "rtthread.h")):
        print("  [SKIP] needs RT-Thread's kernel: tools/get-rtthread.sh")
        if sys.argv[1:]:
            fails += 1
    elif make("rtthread-mps2") and make("rtthread-mps2", "snapshot"):
        import socket
        rd = os.path.join(ROOT, "examples", "rtthread-mps2")
        elf = os.path.join(rd, "build", "demo.elf")
        rtthread_verify(scope(f"{QEMU} -M mps2-an385 -display none -monitor none -serial stdio -kernel {elf}", 5))

        def rt_snapshot(elf, after_s):
            so = socket.socket(); so.bind(("127.0.0.1", 0)); gport = so.getsockname()[1]; so.close()
            q = subprocess.Popen([QEMU, "-M", "mps2-an385", "-display", "none", "-monitor", "none", "-serial", "null",
                                  "-gdb", f"tcp:127.0.0.1:{gport}", "-kernel", elf],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                time.sleep(after_s)
                return scope(None, 0, ["--snapshot-gdb", f"127.0.0.1:{gport}", "--elf", elf])
            finally:
                q.kill()
                q.wait()
        a = rt_snapshot(elf, 2.0)
        an = {v["name"] for v in a["tasks"].values()} if a else set()
        check("rtthread: snapshot of the running board through QEMU's GDB server: the ring's 2048 events, names",
              a and a["os"] == "RT-Thread" and a["counters"]["events"] == 2048 and {"producer", "consumer", "tracer"} <= an,
              a and (a["os"], a["counters"], sorted(an)))
        c = rt_snapshot(os.path.join(rd, "build-snap", "demo.elf"), 3.0)
        if c:
            cnames = {int(k): v["name"] for k, v in c["tasks"].items()}
            sw = [e for e in c["events"] if e[1] == "switch"]
            texts = [t[3] for t in c["texts"]]
        check("rtthread: flight recorder (no tracer, no stream) after the board stops at 1.5 s: the ring full, "
              "the last switch into crasher, its last words last",
              c and "tracer" not in cnames.values() and c["counters"]["events"] == 8192
              and cnames.get(sw[-1][4]) == "crasher" and texts and texts[-1] == "about to crash"
              and c["events"][-1][1] == "print",
              c and (c["counters"], texts[-2:], [(e[0], cnames.get(e[4])) for e in sw[-2:]], c["events"][-3:]))
    else:
        check("rtthread: build", False)
print("ALL PASS" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
