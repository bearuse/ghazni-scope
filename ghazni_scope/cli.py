"""Ghazni Scope: live task profiling in the browser (like Percepio
Tracealyzer's live view), for Ghazni and FreeRTOS.

The target streams kernel events and task statistics (docs/PROTOCOL.md):
Ghazni's tracer task over its console UART or UDP, the FreeRTOS recorder
(targets/freertos) over whatever its port writes to. This tool reads that stream,
keeps the console usable, and serves a live view at http://localhost:8800.

  # FreeRTOS (targets/freertos): a UART, or a program writing the stream to stdout
  ghazni-scope --serial /dev/ttyUSB0 --baud 921600
  ghazni-scope --exec examples/freertos-posix/build/demo
  ghazni-scope --exec "qemu-system-arm -M mps2-an385 -display none -monitor none -serial stdio -kernel demo.elf"

  # Ghazni (from the Ghazni tree, 'make scope' does the first)
  ghazni-scope --qemu build/qemu-virt/ghazni.elf     # starts QEMU, serial on a local TCP port
  ghazni-scope --tcp localhost:4444                  # a QEMU started with 'make run-tcp'
  ghazni-scope --serial /dev/ttyUSB0 --baud 1500000  # ROCK 5B (pip install pyserial)
  ghazni-scope --net 192.168.77.2:23                 # remote shell + UDP stream (AMP, docs/NET.md)
  ghazni-scope --qemu build/qemu-virt/ghazni.elf --net

  --record raw.bin   keep the raw stream;  --replay raw.bin   view it later
  --perfetto out.json  write the trace on exit (https://ui.perfetto.dev)
  --check SECONDS    no browser: collect, print a summary, exit (tests)

Without installing: python3 -m ghazni_scope ... from the repository root.
With Ghazni, the tool types 'trace stream on' (with --net: 'trace stream
udp <this host as the target sees it> <port>') into the shell when it sees
the prompt, and 'trace stream off' when it exits. The FreeRTOS recorder
streams from the start.
"""
import argparse, collections, hmac, json, os, shlex, signal, socket, subprocess, sys, threading, time, urllib.parse, zlib, secrets
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from . import __version__
from .protocol import Splitter, parse
from .model import Model, KEEP_S
# a window of a long recording: a little under what the model keeps (reading stops a
# frame past the window's end, and the model then trims to its last KEEP_S)
WINDOW_S = KEEP_S - 5

HERE = os.path.dirname(os.path.abspath(__file__))


class Link:
    """Byte stream to the target: TCP, serial, or a replay file."""

    def __init__(self, a):
        self.a, self.sock, self.ser, self.replay, self.udp, self.proc = a, None, None, None, None, None
        self.rtt = None
        if a.net:                       # remote shell + UDP stream
            host, port = a.net.rsplit(":", 1) if ":" in a.net else (a.net, "23")
            self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self.udp.bind((a.udp_bind, a.udp_port))
            self.udp.settimeout(0.2)
            a.tcp = f"{host}:{port}"
        if a.tcp:
            host, port = a.tcp.rsplit(":", 1)
            for _ in range(100):
                try:
                    self.sock = socket.create_connection((host, int(port)), timeout=2)
                    break
                except OSError:
                    time.sleep(0.1)
            if not self.sock:
                sys.exit(f"cannot connect to {a.tcp}")
            self.sock.settimeout(0.2)
            if self.udp:                # where the target should send the stream
                me = self.sock.getsockname()[0]
                self.reply_to = a.reply_to or ("10.0.2.2" if me.startswith("127.") else me)
        elif a.serial:
            try:
                import serial
            except ImportError:
                sys.exit("--serial needs pyserial: pip install pyserial")
            self.ser = serial.Serial(a.serial, a.baud, timeout=0.2)
        elif a.replay:
            self.replay = open(a.replay, "rb")
        elif a.exec:                    # a program whose output is the stream (FreeRTOS on Linux,
            self.proc = subprocess.Popen(shlex.split(a.exec), stdin=subprocess.PIPE,   # QEMU with
                                         stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)  # -serial stdio)
            os.set_blocking(self.proc.stdout.fileno(), False)
        elif a.rtt_gdb:                 # an RTT buffer read through a GDB server (debug probe, QEMU)
            from .rtt import Gdb, RttReader, elf_symbol
            if a.rtt_addr:
                addr = int(a.rtt_addr, 0)
            elif a.elf:
                addr = elf_symbol(a.elf, "_SEGGER_RTT")
            else:
                sys.exit("--rtt-gdb needs --elf (the target's ELF, for _SEGGER_RTT) or --rtt-addr")
            try:
                self.rtt = RttReader(Gdb(a.rtt_gdb), addr, a.rtt_channel)
            except (OSError, ValueError) as e:
                sys.exit(f"ghazni scope: RTT: {e}")
            self.rtt_next = time.time()
        else:
            sys.exit("give --tcp, --serial, --net, --exec, --rtt-gdb or --replay")

    def read(self):
        if self.sock:
            try:
                d = self.sock.recv(65536)
                if d == b"":
                    if self.udp and not getattr(self, "got", False):
                        self.reconnect()        # target network not up yet
                        return b""
                    raise EOFError
                self.got = True
                return d
            except socket.timeout:
                return b""
        if self.ser:
            return self.ser.read(self.ser.in_waiting or 1)
        if self.rtt:
            wait = self.rtt_next - time.time()
            if wait > 0:
                time.sleep(wait)
            self.rtt_next = time.time() + self.a.rtt_poll / 1000
            try:
                return self.rtt.poll()
            except (OSError, EOFError) as e:
                print(f"ghazni scope: RTT: {e}", file=sys.stderr)
                raise EOFError
        if self.proc:
            try:
                d = os.read(self.proc.stdout.fileno(), 65536)
            except BlockingIOError:
                time.sleep(0.02)
                return b""
            if not d:
                raise EOFError
            return d
        d = self.replay.read(4096)
        if not d:
            raise EOFError
        return d

    def reconnect(self):
        """--net: the forwarded port answered before the target listened (QEMU
        user networking accepts at once); try again for up to 60 s"""
        self.sock.close()
        host, port = self.a.tcp.rsplit(":", 1)
        end = time.time() + 60
        while time.time() < end:
            time.sleep(0.5)
            try:
                self.sock = socket.create_connection((host, int(port)), timeout=2)
                self.sock.settimeout(0.2)
                return
            except OSError:
                pass
        raise EOFError

    def write(self, data):
        if self.sock:
            self.sock.sendall(data)
        elif self.ser:
            self.ser.write(data)
        elif self.proc and self.proc.poll() is None:
            try:
                self.proc.stdin.write(data)
                self.proc.stdin.flush()
            except OSError:
                pass

    def close(self):
        if self.rtt:
            self.rtt.g.close()          # detach: the target runs on
        if self.proc and self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()


class Capture:
    """The raw stream as received (console text and frames, UDP datagrams
    too), for 'save recording' in the browser and --record. The same format
    --replay reads. Kept in a temporary file on disk (not in memory); stops
    growing at MAX (and says so)."""
    MAX = 8 << 30

    def __init__(self, path=None):
        import tempfile
        self.full, self.lock, self.size = False, threading.Lock(), 0
        self.file = open(path, "wb") if path else None
        self.spool = tempfile.TemporaryFile(prefix="ghazni-scope-")

    def add(self, d):
        with self.lock:
            if self.file:
                self.file.write(d)
            if self.size + len(d) <= self.MAX:
                self.spool.write(d)
                self.size += len(d)
            else:
                self.full = True

    def chunks(self, n=1 << 20):
        """What was captured so far, piece by piece (for a download)."""
        with self.lock:
            self.spool.flush()
            size = self.size
        sent = 0
        while sent < size:
            with self.lock:
                self.spool.seek(sent)
                d = self.spool.read(min(n, size - sent))
                self.spool.seek(0, 2)
            if not d:
                break
            sent += len(d)
            yield d

    def bytes(self):
        return b"".join(self.chunks())

    def close(self):
        with self.lock:
            if self.file:
                self.file.close()
                self.file = None


def load_recording(data, triggers=()):
    """A saved stream -> a Model with everything in it (the browser's 'open')."""
    m, split = Model(), Splitter()
    for t in triggers:
        m.add_trigger(t)
    for kind, v in split.feed(data):
        if kind == "text":
            m.text(v)
        else:
            f = parse(v)
            if f:
                m.frame(f)
    m.connected = m.streaming = False
    return m


def from_target(peer, src):
    """a stream datagram is taken only from the target's address (the remote
    shell's peer); QEMU user networking: both are loopback addresses"""
    return not peer or src == peer or (peer.startswith("127.") and src.startswith("127."))


def udp_reader(link, model, args, state):
    """frames arriving as UDP datagrams (--net): whole frames per datagram"""
    split = Splitter()
    while not state["stop"]:
        try:
            d, src = link.udp.recvfrom(2048)
        except socket.timeout:
            continue
        except OSError:
            break
        try:                            # only the target we talk to (not anyone on the network)
            peer = link.sock.getpeername()[0]
        except OSError:
            peer = None
        if not from_target(peer, src[0]):
            model.udp_rejected = getattr(model, "udp_rejected", 0) + 1
            continue
        model.udp_bytes = getattr(model, "udp_bytes", 0) + len(d)
        if state.get("capture"):
            state["capture"].add(d)
        for kind, v in split.feed(d):
            if kind == "frame":
                f = parse(v)
                if f:
                    model.frame(f)


def stream_on(link):
    return (f"trace stream udp {link.reply_to} {link.a.udp_port}\r" if link.udp
            else "trace stream on\r").encode()


def reader(link, model, args, state):
    split = Splitter()
    if link.udp:
        threading.Thread(target=udp_reader, args=(link, model, args, state), daemon=True).start()
    rec = state.get("capture")
    model.connected = True
    try:
        while not state["stop"]:
            try:
                d = link.read()
            except EOFError:
                break
            if not d:
                continue
            if rec:
                rec.add(d)
            for kind, v in split.feed(d):
                if kind == "text":
                    model.text(v)
                    if not args.quiet:
                        print(v, flush=True)
                    if "ghazni>" in v or "[shell] ready" in v:
                        state["prompt"] = True
                else:
                    f = parse(v)
                    if f:
                        model.frame(f)
            # the prompt itself has no newline: look at the partial text
            if b"ghazni> " in bytes(split.text[-16:]):
                state["prompt"] = True
            if state["prompt"] and not state["started"] and not args.replay:
                time.sleep(0.2)
                link.write(stream_on(link))
                state["started"] = True
    finally:
        model.connected = False
        state["eof"] = True


# Live deltas overlap the previous one by 1 ms (an item can arrive a little
# out of order, e.g. from another CPU), so the browser would get the items of
# that 1 ms twice. Each delta drops what the previous message already carried.
def lan_addresses(bind):
    """the addresses other devices reach this computer at (for the printed link)"""
    if bind not in ("0.0.0.0", "::", ""):
        return [bind]
    out = []
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("192.0.2.1", 9))     # no packet is sent: only picks the outgoing interface
        out.append(s.getsockname()[0])
        s.close()
    except OSError:
        pass
    return out or [socket.gethostname()]


class _GzipStream:
    """A gzip stream written message by message: each flush ends a deflate block,
    so the browser can decode what came so far."""

    def __init__(self, raw):
        self.raw, self.z = raw, zlib.compressobj(1, zlib.DEFLATED, 31)

    def write(self, b):
        self.raw.write(self.z.compress(b))

    def flush(self):
        self.raw.write(self.z.flush(zlib.Z_SYNC_FLUSH))
        self.raw.flush()


class Handler(BaseHTTPRequestHandler):
    model = link = live = capture = None
    gen = 0                             # changes when the view switches between live and a file
    source = "live"
    cmp = {}                            # the Compare view: side -> {"name", "metrics", "model"}
    rec = rec_window = None             # a long recording shown a window at a time (recfile.py)
    replay_rec = replay_window = None   # --replay's file, when it is long
    _rec_tmp = None                     # an opened (uploaded) file: removed when another replaces it

    @classmethod
    def set_rec(cls, rec, window):
        old = cls._rec_tmp
        if old and (rec is None or rec.path != old):
            try:
                os.unlink(old)
            except OSError:
                pass
            cls._rec_tmp = None
        if rec is not None and rec is not cls.replay_rec:
            cls._rec_tmp = rec.path
        cls.rec, cls.rec_window = rec, window

    def log_message(self, *a):
        pass

    token = None                        # --bind other than this computer: the page's key

    def _allowed(self):
        """Without a token (this computer only) everything is allowed. With one, a
        browser shows it once in the address (?token=…), gets it as a cookie and is
        sent to the plain address; every other request must carry the cookie."""
        if not Handler.token:
            return True
        url = urllib.parse.urlsplit(self.path)
        given = urllib.parse.parse_qs(url.query).get("token", [""])[0]
        if given and hmac.compare_digest(given, Handler.token):
            self.send_response(303)
            self.send_header("Location", url.path or "/")
            self.send_header("Set-Cookie", f"gzscope={Handler.token}; Path=/; HttpOnly; SameSite=Strict")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return False
        for part in self.headers.get("Cookie", "").split(";"):
            k, _, v = part.strip().partition("=")
            if k == "gzscope" and hmac.compare_digest(v, Handler.token):
                return True
        self._send(403, "text/plain; charset=utf-8",
                   "Ghazni Scope: open the address with ?token=... that the tool printed\n".encode())
        return False

    def _send(self, code, ctype, body):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if not self._allowed():
            return
        if self.path in ("/", "/index.html"):
            with open(os.path.join(HERE, "web", "index.html"), "rb") as f:
                self._send(200, "text/html; charset=utf-8", f.read())
        elif self.path == "/snapshot":
            self._send(200, "application/json", json.dumps(self.model.snapshot()).encode())
        elif self.path.startswith("/compare"):      # the Compare view's table
            from .compare import compare
            q = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
            try:
                lim = float(q.get("max", [""])[0].rstrip("% ")) if q.get("max", [""])[0].strip() else None
            except ValueError:
                lim = None
            a, b = Handler.cmp.get("before"), Handler.cmp.get("after")
            out = {"before": a and {"name": a["name"], "duration": a["metrics"]["duration_s"], "events": a["metrics"]["events"]},
                   "after": b and {"name": b["name"], "duration": b["metrics"]["duration_s"], "events": b["metrics"]["events"]},
                   "rows": [], "worse": []}
            if a and b:
                rows, out["worse"] = compare(a["metrics"], b["metrics"], lim)
                finite = lambda v: None if v is None or v != v or v in (float("inf"), float("-inf")) else v
                out["rows"] = [[r[0], r[1], r[2], finite(r[3]), finite(r[4]), finite(r[5]), r[6]] for r in rows]
            self._send(200, "application/json", json.dumps(out).encode())
        elif self.path == "/perfetto.json":
            body = json.dumps(self.model.perfetto()).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Disposition", "attachment; filename=ghazni-trace.json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif self.path == "/recording":
            cap = Handler.capture
            size = cap.size if cap else 0
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Disposition", "attachment; filename=ghazni-scope.gzscope")
            self.send_header("Content-Length", str(size))
            self.end_headers()
            sent = 0
            for d in (cap.chunks() if cap else ()):
                d = d[:size - sent]                 # what was there when the download began
                self.wfile.write(d)
                sent += len(d)
                if sent >= size:
                    break
        elif self.path == "/recinfo":               # a long recording: its overview, the window shown
            rec = Handler.rec
            out = rec.info(Handler.rec_window) if rec else {"long": False}
            self._send(200, "application/json", json.dumps(out).encode())
        elif self.path == "/source":
            full = bool(Handler.capture and Handler.capture.full)
            self._send(200, "application/json", json.dumps({"source": Handler.source, "capture_full": full}).encode())
        elif self.path == "/stream":
            # server-sent events: a full snapshot, then deltas every 200 ms
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-store")
            out = self.wfile
            if "gzip" in self.headers.get("Accept-Encoding", ""):
                # about a quarter of the bytes (the events are repetitive JSON): what a
                # browser on another computer needs over Wi-Fi. Level 1, flushed after
                # each message so it arrives at once (~2 ms a delta)
                self.send_header("Content-Encoding", "gzip")
                out = _GzipStream(self.wfile)
            self.end_headers()
            self.wfile, raw = out, self.wfile
            try:
                def full():
                    snap = self.model.snapshot()
                    snap["source"] = Handler.source
                    added = snap.pop("_added")
                    self.wfile.write(b"event: full\ndata: " + json.dumps(snap).encode() + b"\n\n")
                    self.wfile.flush()
                    return added, snap["console_n"], self.model.version, Handler.gen
                added, console_n, ver, gen = full()
                while True:
                    time.sleep(0.2)
                    if Handler.gen != gen:      # switched to a file or back: start over
                        added, console_n, ver, gen = full()
                        continue
                    if self.model.version == ver:
                        self.wfile.write(b": idle\n\n")
                        self.wfile.flush()
                        continue
                    ver = self.model.version
                    d = self.model.snapshot(after=added)   # exactly what came since the last one
                    added = d.pop("_added")
                    d["console"], console_n = self.model.console_after(console_n)
                    self.wfile.write(b"event: delta\ndata: " + json.dumps(d).encode() + b"\n\n")
                    self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError):
                pass
            finally:
                self.wfile = raw
        else:
            self._send(404, "text/plain", b"not found")

    def do_POST(self):
        if not self._allowed():
            return
        if self.path == "/cmd":
            n = int(self.headers.get("Content-Length", 0))
            cmd = self.rfile.read(n).decode(errors="replace").strip()
            if self.link and cmd:
                self.link.write(cmd.encode() + b"\r")
            self._send(200, "text/plain", b"ok")
        elif self.path == "/load":                  # view a saved recording instead of the target
            import tempfile
            from .recfile import RecordingFile
            n = int(self.headers.get("Content-Length", 0))
            name = urllib.parse.unquote(self.headers.get("X-File-Name", "recording"))
            tmp = tempfile.NamedTemporaryFile(prefix="ghazni-scope-open-", suffix=".gzscope", delete=False)
            left = n                                # to disk piece by piece: any size
            while left > 0:
                d = self.rfile.read(min(left, 1 << 20))
                if not d:
                    break
                tmp.write(d)
                left -= len(d)
            tmp.close()
            rec = RecordingFile(tmp.name)
            # the live view's trigger conditions are checked over the file as well
            t1 = rec.duration
            m = rec.window(max(0.0, t1 - WINDOW_S), t1 + 1, [t["text"] for t in Handler.live.triggers])
            if not m.tasks:
                os.unlink(tmp.name)
                self._send(400, "application/json", json.dumps({"ok": False, "error": "not a Scope recording (no hello frame)"}).encode())
                return
            Handler.set_rec(rec if rec.long else None, [max(0.0, t1 - WINDOW_S), t1])
            if not rec.long:                        # all of it is in the model: the file is not needed
                os.unlink(tmp.name)
            Handler.model, Handler.source, Handler.gen = m, "file:" + name, Handler.gen + 1
            self._send(200, "application/json", json.dumps({"ok": True, "events": rec.events, "seconds": round(t1, 3),
                                                            "long": rec.long}).encode())
        elif self.path.startswith("/recwindow"):    # another part of a long recording
            rec = Handler.rec
            q = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
            try:
                t = float(q.get("t", [""])[0])
            except ValueError:
                t = None
            if not rec or t is None:
                self._send(400, "application/json", b'{"ok": false, "error": "no long recording open"}')
                return
            t0 = min(max(0.0, t - WINDOW_S / 2), max(0.0, rec.duration - WINDOW_S))
            m = rec.window(t0, t0 + WINDOW_S, [x["text"] for x in Handler.live.triggers])
            Handler.rec_window = [t0, min(rec.duration, t0 + WINDOW_S)]
            Handler.model, Handler.gen = m, Handler.gen + 1
            self._send(200, "application/json", json.dumps({"ok": True, "window": Handler.rec_window}).encode())
        elif self.path.startswith("/compare"):      # the Compare view: set a side, show one, clear
            from .compare import metrics
            q = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
            side = q.get("side", [""])[0]
            n = int(self.headers.get("Content-Length", 0))
            body = self.rfile.read(n) if n else b""
            act = urllib.parse.urlparse(self.path).path
            if act == "/compare/clear":
                Handler.cmp = {}
            elif side not in ("before", "after"):
                self._send(400, "application/json", b'{"ok": false, "error": "side: before or after"}')
                return
            elif act == "/compare/show":                # look at that side in every view
                c = Handler.cmp.get(side)
                if not c:
                    self._send(400, "application/json", b'{"ok": false, "error": "nothing there"}')
                    return
                live = c["model"] is Handler.live
                Handler.model, Handler.source = c["model"], "live" if live else "file:" + c["name"]
                Handler.gen += 1
            elif q.get("current"):                      # what the page shows now (live or a file)
                m = self.model
                Handler.cmp[side] = {"name": "live" if m is Handler.live else Handler.source.split(":", 1)[-1],
                                     "metrics": metrics(m), "model": m}
            else:                                       # a recording file
                name = urllib.parse.unquote(self.headers.get("X-File-Name", "recording"))
                m = load_recording(body)
                if not m.tasks:
                    self._send(400, "application/json", json.dumps({"ok": False, "error": "not a Scope recording (no hello frame)"}).encode())
                    return
                Handler.cmp[side] = {"name": name, "metrics": metrics(m), "model": m}
            self._send(200, "application/json", b'{"ok": true}')
        elif self.path == "/snapshot-gdb":          # a board's last events through a GDB server
            from .snapshot import from_gdb
            n = int(self.headers.get("Content-Length", 0))
            try:
                req = json.loads(self.rfile.read(n) or b"{}")
                data, info = from_gdb(req.get("gdb", ""), req.get("elf") or None,
                                      int(req["addr"], 0) if req.get("addr") else None)
            except (OSError, EOFError, ValueError, KeyError) as e:
                self._send(400, "application/json", json.dumps({"ok": False, "error": str(e)}).encode())
                return
            m = load_recording(data, [t["text"] for t in Handler.live.triggers])
            Handler.model, Handler.source, Handler.gen = m, "file:snapshot " + req.get("gdb", ""), Handler.gen + 1
            self._send(200, "application/json", json.dumps({"ok": True, **info}).encode())
        elif self.path == "/live":
            Handler.set_rec(Handler.replay_rec, Handler.replay_window)    # --replay's own file, if any
            Handler.model, Handler.source, Handler.gen = Handler.live, "live", Handler.gen + 1
            self._send(200, "application/json", b'{"ok": true}')
        elif self.path in ("/trigger", "/trigger/del"):
            n = int(self.headers.get("Content-Length", 0))
            body = self.rfile.read(n).decode(errors="replace").strip()
            try:
                if self.path == "/trigger":
                    tr = self.model.add_trigger(body)
                    self._send(200, "application/json", json.dumps({"ok": True, "id": tr["id"]}).encode())
                else:
                    self.model.del_trigger(int(body))
                    self._send(200, "application/json", b'{"ok": true}')
            except ValueError as e:
                self._send(400, "application/json", json.dumps({"ok": False, "error": str(e)}).encode())
        else:
            self._send(404, "text/plain", b"not found")


def summary(model):
    s = model.snapshot()
    c = s["counters"]
    print(f"scope: {c['events']} events, {c['lost']} lost, {c['frames']} frames, "
          f"{len(s['segments'])} run segments, {s['ncpus']} CPU(s), {len(s['tasks'])} tasks"
          + (f", {c['damaged']} damaged frames dropped" if c.get("damaged") else ""))
    for row in s["table"]:
        if row["runs"]:
            print(f"  {row['name']:<11} runs {row['runs']:6}  cpu {row['cpu_pct']:5.1f} %  "
                  f"max slice {row['max_run_ms']:8.3f} ms  max wake latency {row['max_lat_ms']:8.3f} ms  "
                  f"throttles {row['throttles']}")
    return s


def compare_main(a):
    """--compare BEFORE AFTER: 0 alike or better, 3 worse than --max-regress, 2 unreadable."""
    from .compare import load, metrics, compare, report
    try:
        ma, mb = (metrics(load(p)) for p in a.compare)
        lim = float(a.max_regress.rstrip("% ")) if a.max_regress else None
    except (OSError, ValueError) as e:
        print(f"ghazni scope: compare: {e}", file=sys.stderr)
        return 2
    for p, m in zip(a.compare, (ma, mb)):
        if not m["tasks"]:
            print(f"ghazni scope: compare: {p}: no task ran (not a recording?)", file=sys.stderr)
            return 2
    rows, bad = compare(ma, mb, lim)
    print(report(ma, mb, rows, [os.path.basename(p) for p in a.compare], a.changed))
    if lim is not None:
        print(f"worse by more than {lim:g} %: " + ("none" if not bad else str(len(bad))))
        for b in bad:
            print("  " + b)
    if a.json:
        with open(a.json, "w") as f:
            json.dump({"before": ma, "after": mb, "max_regress": lim, "worse": bad,
                       "rows": [dict(zip(("section", "name", "metric", "before", "after", "change_pct", "worse"), r))
                                for r in rows]}, f, indent=1)
    return 3 if bad else 0


def fail_on_results(conds, s, streamed):
    """--fail-on: one result per condition, from the --check summary."""
    by_text = {t["text"]: t for t in s.get("triggers", [])}
    out = []
    for c in conds:
        c = " ".join(c.split())
        if not streamed:
            out.append({"condition": c, "passed": False, "detail": "no stream"})
        elif c == "lost":
            n, gaps, bad = s["counters"]["lost"], s["counters"]["gaps"], s["counters"].get("damaged", 0)
            out.append({"condition": c, "passed": not n and not gaps and not bad,
                        "detail": f"{n} events lost, {gaps} gaps, {bad} damaged frames" if n or gaps or bad
                        else "nothing lost"})
        else:
            tr = by_text.get(c)
            n = tr["hits"] if tr else 0
            first = tr.get("first") if tr else None
            detail = f"{n} hits" + (f", first at {first[0]:.6f} s: {first[1]}" if first else "")
            out.append({"condition": c, "passed": n == 0, "detail": detail})
    return out


def write_junit(path, results, s):
    """JUnit XML: one test case per --fail-on condition (CI systems show these)."""
    from xml.sax.saxutils import escape, quoteattr
    fails = sum(not r["passed"] for r in results)
    secs = s.get("now", 0)
    lines = ['<?xml version="1.0" encoding="UTF-8"?>',
             f'<testsuite name="ghazni-scope" tests="{len(results)}" failures="{fails}" time="{secs:.3f}">']
    for r in results:
        lines.append(f'  <testcase classname="ghazni-scope" name={quoteattr(r["condition"])}>')
        if not r["passed"]:
            lines.append(f'    <failure message={quoteattr(r["detail"])}>{escape(r["detail"])}</failure>')
        lines.append("  </testcase>")
    lines.append("</testsuite>")
    with open(path, "w") as f:
        f.write("\n".join(lines) + "\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog="\n".join(__doc__.split("\n")[2:]))
    ap.add_argument("--version", action="version", version=f"ghazni-scope {__version__}")
    ap.add_argument("--qemu", metavar="ELF", help="start QEMU with this kernel and connect to it")
    ap.add_argument("--smp", type=int, default=2, help="CPUs for --qemu")
    ap.add_argument("--tcp")
    ap.add_argument("--net", nargs="?", const="", metavar="HOST[:PORT]",
                    help="remote shell (TCP, default port 23) for commands, stream as UDP; "
                         "with --qemu: give the guest a NIC")
    ap.add_argument("--udp-bind", default="0.0.0.0",
                    help="address to receive the UDP stream on (default: all); datagrams from other "
                         "hosts than the target are dropped either way")
    ap.add_argument("--udp-port", type=int, default=9900, help="UDP port to receive the stream on")
    ap.add_argument("--reply-to", help="this host's address as the target sees it "
                                       "(default: from the TCP connection; 10.0.2.2 for QEMU)")
    ap.add_argument("--serial")
    ap.add_argument("--baud", type=int, default=1500000)
    ap.add_argument("--replay")
    ap.add_argument("--rtt-gdb", metavar="HOST:PORT",
                    help="read the stream from an RTT buffer through a GDB server (OpenOCD :3333, "
                         "J-Link GDB Server :2331, pyOCD, QEMU -gdb); docs/RTT.md")
    ap.add_argument("--compare", nargs=2, metavar=("BEFORE", "AFTER"),
                    help="two recordings side by side (per task, interrupt and object; matched by name), "
                         "no web view; --max-regress PCT exits with 3 if a task's worst response, execution "
                         "or wake-up time, its CPU %% or an interrupt's handler time got worse by more")
    ap.add_argument("--max-regress", metavar="PCT", help="with --compare: e.g. 20 or 20%%")
    ap.add_argument("--changed", action="store_true", help="with --compare: only what changed by 5 %% or more")
    ap.add_argument("--snapshot-gdb", metavar="HOST:PORT",
                    help="no stream: stop the target through a GDB server, read the recorder's last events "
                         "(and names) from its RAM, let it run on, and show them (a crash, a board without "
                         "UART); with --elf. --record FILE keeps it")
    ap.add_argument("--snapshot-addr", help="scope_snap's address, without --elf")
    ap.add_argument("--elf", help="the target's ELF: where the RTT control block (_SEGGER_RTT) or the "
                                  "snapshot block (scope_snap) is")
    ap.add_argument("--rtt-addr", help="the RTT control block's address, without --elf (e.g. 0x20000008)")
    ap.add_argument("--rtt-channel", default="Scope", help="RTT up-buffer: its name or number (default Scope)")
    ap.add_argument("--rtt-poll", type=float, default=10, metavar="MS", help="how often to read the buffer (ms)")
    ap.add_argument("--exec", metavar="CMD", help="run CMD and read the stream from its output "
                    "(FreeRTOS on Linux, or QEMU with -serial stdio)")
    ap.add_argument("--record")
    ap.add_argument("--perfetto")
    ap.add_argument("--port", type=int, default=8800, help="web view port")
    ap.add_argument("--bind", default="127.0.0.1", metavar="ADDR",
                    help="where the web view listens: 127.0.0.1 (this computer, the default), "
                         "0.0.0.0 (also other devices: a phone, another PC; needs the token it prints)")
    ap.add_argument("--token", help="the key other devices need (--bind other than 127.0.0.1); "
                    "default: a new random one each run")
    ap.add_argument("--check", type=float, help="collect this many seconds, print a summary, exit")
    ap.add_argument("--send", action="append", default=[],
                    help="shell command to type once streaming (with --check), may repeat")
    ap.add_argument("--quiet", action="store_true", help="do not echo the console")
    ap.add_argument("--trigger", action="append", default=[],
                    help="condition to watch, may repeat: 'resp pong >5ms', 'isr timer >500us', "
                         "'user 7 >1000', 'state 1 BRAKE', 'fault' (hits: web view, --check summary)")
    ap.add_argument("--fail-on", action="append", default=[], metavar="COND",
                    help="with --check: exit with 3 if this happens (a trigger condition, or 'lost' for "
                         "lost events), may repeat. For CI: 'resp high >5ms', 'isr * >50us', 'heap', 'lost'")
    ap.add_argument("--json", metavar="FILE", help="with --check: write the summary as JSON")
    ap.add_argument("--junit", metavar="FILE", help="with --check: write the --fail-on results as JUnit XML")
    a = ap.parse_args()
    if a.compare:
        return compare_main(a)
    if a.max_regress or a.changed:
        ap.error("--max-regress and --changed go with --compare BEFORE AFTER")
    if a.snapshot_gdb:                  # read once, then it is a recording like any other
        from .snapshot import from_gdb
        try:
            data, info = from_gdb(a.snapshot_gdb, a.elf, int(a.snapshot_addr, 0) if a.snapshot_addr else None)
        except (OSError, EOFError, ValueError) as e:
            sys.exit(f"ghazni scope: snapshot: {e}")
        path, keep = a.record, bool(a.record)
        if not path:
            import tempfile
            fd, path = tempfile.mkstemp(prefix="scope-snapshot-", suffix=".gzscope")
            os.close(fd)
        with open(path, "wb") as f:
            f.write(data)
        a.replay, a.record = path, None
        print(f"snapshot: {info['events']} events over the last {info['span_s']:.3f} s (up to {info['last_s']:.3f} s "
              f"on the target's clock), {info['tasks']} tasks, "
              f"{info['objects']} objects, {info['cpus']} CPU(s)"
              + (" (flight recorder)" if info["flight_recorder"] else "")
              + (f"; saved as {path}" if keep else ""),
              file=sys.stderr)
    if (a.fail_on or a.json or a.junit) and a.check is None:
        ap.error("--fail-on, --json and --junit go with --check SECONDS (with --replay: --check 0)")

    # a plain kill (SIGTERM) must also stop a QEMU we started
    signal.signal(signal.SIGTERM, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
    qemu = None
    if a.qemu:
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
        s.close()
        if a.net is not None:           # NIC on user networking, the remote shell forwarded
            nic = ["-netdev", f"user,id=n0,hostfwd=tcp:127.0.0.1:{port}-:23",
                   "-device", "virtio-net-device,netdev=n0"]
            serial = ["-serial", "null"]
            a.net = f"127.0.0.1:{port}"
        else:
            nic = ["-nic", "none"]
            serial = ["-serial", f"tcp:127.0.0.1:{port},server=on,wait=on"]
            a.tcp = f"127.0.0.1:{port}"
        qemu = subprocess.Popen([os.environ.get("QEMU", "qemu-system-aarch64"), "-machine", "virt,gic-version=3",
                                 "-cpu", "cortex-a76", "-m", "256M", "-smp", str(a.smp), "-display", "none",
                                 "-monitor", "none"] + nic + serial + ["-kernel", a.qemu],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    model = Model()
    try:
        return run(a, model, qemu)
    except KeyboardInterrupt:
        return 0
    finally:
        if qemu:
            qemu.kill()
            qemu.wait()


def run(a, model, qemu):
    for t in a.trigger + [c for c in a.fail_on if c.strip() != "lost"]:
        try:
            model.add_trigger(t)
        except ValueError as e:
            print(f"ghazni scope: bad condition '{t}': {e}", file=sys.stderr)
            return 2
    link = Link(a)
    state = {"stop": False, "prompt": False, "started": False, "eof": False,
             "capture": None if a.replay else Capture(a.record)}
    th = threading.Thread(target=reader, args=(link, model, a, state), daemon=True)
    th.start()

    if a.check is not None:
        end = time.time() + 60
        while not model.streaming and time.time() < end and not state["eof"]:
            time.sleep(0.1)
        for cmd in a.send:
            time.sleep(0.5)
            link.write(cmd.encode() + b"\r")
        if not a.replay:
            time.sleep(a.check)
        else:
            th.join()
        ok = model.streaming or bool(a.replay)
        s = summary(model)
        for tr in s.get("triggers", []):
            print(f"  trigger '{tr['text']}': {tr['hits']} hits")
        if a.perfetto:
            json.dump(model.perfetto(), open(a.perfetto, "w"))
        with open(a.json or os.environ.get("SCOPE_JSON", os.devnull), "w") as f:
            json.dump(s, f)
        results = fail_on_results(a.fail_on, s, ok)
        failed = [r for r in results if not r["passed"]]
        for r in results:
            print(f"  {'FAIL' if not r['passed'] else 'pass'}: {r['condition']}: {r['detail']}")
        if a.junit:
            write_junit(a.junit, results, s)
        if not a.replay:
            link.write(b"trace stream off\r")
            time.sleep(0.3)
        state["stop"] = True
        link.close()
        if state["capture"]:
            state["capture"].close()
        if not ok:
            return 1
        return 3 if failed else 0

    Handler.model, Handler.link, Handler.live, Handler.capture = model, link, model, state["capture"]
    if a.replay and a.check is None:    # a long recording: shown a window at a time (recfile.py);
        def index(path):                # indexed alongside (a big file takes a while)
            from .recfile import RecordingFile
            rec = RecordingFile(path)
            if rec.long:
                Handler.replay_rec, Handler.replay_window = rec, [rec.duration - WINDOW_S, rec.duration]
                if Handler.model is Handler.live:
                    Handler.set_rec(rec, Handler.replay_window)
        threading.Thread(target=index, args=(a.replay,), daemon=True).start()
    local = a.bind in ("127.0.0.1", "localhost", "::1")
    if not local:
        Handler.token = a.token or secrets.token_urlsafe(16)
    srv = ThreadingHTTPServer((a.bind, a.port), Handler)
    if local:
        print(f"ghazni scope: open http://localhost:{a.port}", file=sys.stderr, flush=True)
    else:
        for host in lan_addresses(a.bind):
            print(f"ghazni scope: open http://{host}:{a.port}/?token={Handler.token}", file=sys.stderr, flush=True)
        print("ghazni scope: anyone with this address sees the target and can type to it; "
              "share it like a password", file=sys.stderr, flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        if not a.replay:
            try:
                link.write(b"trace stream off\r")
            except OSError:
                pass
        if a.perfetto:
            json.dump(model.perfetto(), open(a.perfetto, "w"))
            print(f"wrote {a.perfetto}", file=sys.stderr)
        state["stop"] = True
        link.close()
        if state["capture"]:
            state["capture"].close()
    return 0

