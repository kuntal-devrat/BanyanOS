#!/usr/bin/env python3
"""End to end test of vinelinkd in AF_UNIX mode against a fake phone that validates every message it receives."""

import hashlib
import mmap
import os
import signal
import socket
import struct
import subprocess
import sys
import threading
import time
import traceback

MAGIC = 0x4C56
T_HELLO, T_DISPLAY, T_FRAME, T_ACK, T_KEYREQ, T_FPS, T_PING, T_PONG, T_BYE, T_LOG = range(1, 11)
FEAT_LZ4, FEAT_DAMAGE = 1, 2
HDR = struct.Struct("<HBBII")
TILE = struct.Struct("<4HB3xI")
BPP = {0: 4, 1: 4, 2: 2, 3: 4}


class Fail(Exception):
    pass


def check(cond, what):
    if not cond:
        raise Fail(what)


def lz4_decode(src, out_len):
    out = bytearray()
    i, n = 0, len(src)
    while i < n:
        tok = src[i]
        i += 1
        lit = tok >> 4
        if lit == 15:
            while True:
                b = src[i]
                i += 1
                lit += b
                if b != 255:
                    break
        check(i + lit <= n, "lz4 literal run past the end")
        out += src[i:i + lit]
        i += lit
        if i >= n:
            break
        off = src[i] | (src[i + 1] << 8)
        i += 2
        check(0 < off <= len(out), "lz4 bad offset")
        ml = tok & 15
        if ml == 15:
            while True:
                b = src[i]
                i += 1
                ml += b
                if b != 255:
                    break
        ml += 4
        start = len(out) - off
        out += (bytes(out[start:]) * (ml // off + 1))[:ml]
        check(len(out) <= out_len, "lz4 output too long")
    return bytes(out)


class Fb:
    """Writes a vinefb file the way the HWC writer does, with the odd and even sequence protocol."""

    def __init__(self, path, w, h, fmt, cap):
        self.cap, self.w, self.h, self.fmt, self.pad, self.seq, self.count = cap, w, h, fmt, 0, 0, 0
        self.f = open(path, "w+b")
        self.f.truncate(4096 + cap)
        self.m = mmap.mmap(self.f.fileno(), 4096 + cap)
        self.px = bytearray(w * h * BPP[fmt])
        for i in range(len(self.px)):
            self.px[i] = (i * 7 + (i // 97)) & 0xFF
        self.publish()

    def head(self, seq):
        stride = self.w * BPP[self.fmt] + self.pad
        return struct.pack("<16I", 0x31424656, 1, self.w, self.h, stride, self.fmt, 4096, self.cap, seq, self.count, 0, 0, 0, 0, 0, 0)

    def resize(self, w, h, fmt):
        self.w, self.h, self.fmt = w, h, fmt
        self.px = bytearray((i * 5 + (i // 31)) & 0xFF for i in range(w * h * BPP[fmt]))

    def paint(self, x, y, w, h, v):
        bpp = BPP[self.fmt]
        for r in range(y, y + h):
            o = (r * self.w + x) * bpp
            self.px[o:o + w * bpp] = bytes([v]) * (w * bpp)

    def publish(self):
        base = self.seq & ~1
        self.m[0:64] = self.head(base + 1)
        bpp = BPP[self.fmt]
        row, stride = self.w * bpp, self.w * bpp + self.pad
        for y in range(self.h):
            self.m[4096 + y * stride:4096 + y * stride + stride] = bytes(self.px[y * row:(y + 1) * row]) + b"\xee" * self.pad
        self.count += 1
        self.seq = base + 2
        self.m[0:64] = self.head(self.seq)


class Phone:
    def __init__(self, prefix, port=5800, version=1, features=FEAT_LZ4 | FEAT_DAMAGE, max_dim=8192, hello=True):
        self.sock = None
        for _ in range(100):
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try:
                s.connect("%s.%d" % (prefix, port))
                self.sock = s
                break
            except OSError:
                s.close()
                time.sleep(0.05)
        check(self.sock is not None, "cannot connect to port %d" % port)
        self.buf = bytearray()
        self.rx_seq = self.tx_seq = 0
        self.my_features = features
        self.features = 0
        self.got_hello = self.closed = self.got_bye = False
        self.screen = None
        self.w = self.h = self.fmt = 0
        self.displays, self.frames, self.unacked, self.log, self.pongs = [], [], [], [], []
        self.last_id = self.max_unacked = 0
        if hello:
            self.send(T_HELLO, struct.pack("<4I", version, features, max_dim, max_dim))

    def send(self, typ, payload=b""):
        self.sock.sendall(HDR.pack(MAGIC, typ, 0, len(payload), self.tx_seq) + payload)
        self.tx_seq += 1

    def close(self):
        self.sock.close()

    def fill(self, deadline):
        left = deadline - time.monotonic()
        if left <= 0:
            return False
        self.sock.settimeout(left)
        try:
            data = self.sock.recv(1 << 16)
        except socket.timeout:
            return False
        except ConnectionResetError:
            data = b""
        if not data:
            self.closed = True
            return False
        self.buf += data
        return True

    def next_msg(self, timeout):
        deadline = time.monotonic() + timeout
        while True:
            if len(self.buf) >= 12:
                magic, typ, flags, length, seq = HDR.unpack_from(self.buf)
                check(magic == MAGIC and flags == 0 and length <= 16 << 20, "bad header from the guest")
                if len(self.buf) >= 12 + length:
                    payload = bytes(self.buf[12:12 + length])
                    del self.buf[:12 + length]
                    check(seq == self.rx_seq, "guest sequence %d, expected %d" % (seq, self.rx_seq))
                    self.rx_seq += 1
                    return typ, payload
            if self.closed or not self.fill(deadline):
                return None

    def handle(self, typ, p, ack):
        if typ == T_HELLO:
            check(not self.got_hello and self.rx_seq == 1 and len(p) == 16, "hello must come first and be 16 bytes")
            ver, feat, mw, mh = struct.unpack("<4I", p)
            check(ver == 1 and feat & ~3 == 0 and mw == 8192 and mh == 8192, "hello fields")
            self.features = feat & self.my_features
            self.got_hello = True
            return
        check(self.got_hello, "message before hello")
        if typ == T_DISPLAY:
            check(len(p) == 20, "display size")
            w, h, fmt, dpi, fps = struct.unpack("<5I", p)
            check(1 <= w <= 8192 and 1 <= h <= 8192 and fmt <= 3 and 72 <= dpi <= 1200 and 1 <= fps <= 240, "display fields")
            self.w, self.h, self.fmt = w, h, fmt
            self.screen = bytearray(w * h * BPP[fmt])
            self.displays.append((w, h, fmt, dpi, fps))
        elif typ == T_FRAME:
            self.on_frame(p, ack)
        elif typ == T_LOG:
            check(len(p) >= 2 and p[0] <= 3 and all(32 <= c < 127 for c in p[1:]), "log message")
            self.log.append(p[1:].decode("ascii"))
        elif typ == T_PONG:
            check(len(p) == 8, "pong size")
            self.pongs.append(p)
        elif typ == T_BYE:
            check(len(p) == 0, "bye payload")
            self.got_bye = True
        else:
            raise Fail("unexpected message type %d" % typ)

    def on_frame(self, p, ack):
        check(self.screen is not None, "frame before display")
        check(len(p) >= 12, "frame header")
        fid, count, flags = struct.unpack_from("<3I", p)
        check(flags & ~1 == 0 and fid == self.last_id + 1 and 0 < count <= 16384, "frame fields (id %d)" % fid)
        bpp, off, tiles = BPP[self.fmt], 12, []
        for _ in range(count):
            check(len(p) - off >= 16, "tile header cut off")
            x, y, w, h, codec, dl = TILE.unpack_from(p, off)
            off += 16
            check(w > 0 and h > 0 and x + w <= self.w and y + h <= self.h, "tile outside the screen")
            raw = w * h * bpp
            check(raw <= 1 << 20 and dl <= len(p) - off, "tile size")
            data = p[off:off + dl]
            off += dl
            if codec == 0:
                check(dl == raw, "raw tile length")
                pix = data
            else:
                check(codec == 1 and self.features & FEAT_LZ4 and 0 < dl <= raw + raw // 255 + 16, "lz4 not allowed here or bad length")
                pix = lz4_decode(data, raw)
                check(len(pix) == raw, "lz4 tile expands to the wrong size")
            for r in range(h):
                o = ((y + r) * self.w + x) * bpp
                self.screen[o:o + w * bpp] = pix[r * w * bpp:(r + 1) * w * bpp]
            tiles.append((x, y, w, h, codec))
        check(off == len(p), "extra bytes after the last tile")
        self.frames.append({"id": fid, "key": bool(flags & 1), "tiles": [t[:4] for t in tiles], "codecs": [t[4] for t in tiles]})
        self.last_id = fid
        self.unacked.append(fid)
        self.max_unacked = max(self.max_unacked, len(self.unacked))
        check(len(self.unacked) <= 2, "more than 2 unacknowledged frames")
        if ack:
            self.ack_all()

    def ack_all(self):
        for fid in self.unacked:
            self.send(T_ACK, struct.pack("<I", fid))
        self.unacked = []

    def pump(self, secs, ack=True, until=None):
        deadline = time.monotonic() + secs
        while True:
            if until and until():
                return True
            m = self.next_msg(max(0.0, deadline - time.monotonic()))
            if m is None:
                return bool(until and until()) if until else True
            self.handle(m[0], m[1], ack)

    def synced(self, fb):
        return self.screen is not None and (self.w, self.h, self.fmt) == (fb.w, fb.h, fb.fmt) and self.screen == fb.px

    def sync(self, fb, secs=5, ack=True):
        check(self.pump(secs, ack, lambda: self.synced(fb) or self.closed), "phone screen did not catch up with the guest")
        check(not self.closed, "the guest closed the link")


class Daemon:
    def __init__(self, binary, tmp, name, args):
        self.prefix = "%s/%s" % (tmp, name)
        self.err = self.prefix + ".err"
        self.proc = subprocess.Popen([binary, "--unix-prefix", self.prefix] + args, stdin=subprocess.DEVNULL, stderr=open(self.err, "w"))
        for _ in range(200):
            if os.path.exists(self.prefix + ".5800"):
                break
            time.sleep(0.02)

    def stop(self):
        self.proc.send_signal(signal.SIGTERM)
        try:
            rc = self.proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            raise Fail("the daemon did not stop on SIGTERM")
        text = open(self.err).read()
        for bad in ("AddressSanitizer", "runtime error", "LeakSanitizer"):
            check(bad not in text, "sanitizer report: " + text[:800])
        check(rc == 0, "daemon exit code %d" % rc)


class FakeAgent(threading.Thread):
    def __init__(self, path):
        super().__init__(daemon=True)
        self.srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.srv.bind(path)
        self.srv.listen(8)
        self.start()

    def run(self):
        while True:
            try:
                c, _ = self.srv.accept()
            except OSError:
                return
            threading.Thread(target=self.serve, args=(c,), daemon=True).start()

    def serve(self, c):
        data = b""
        try:
            first = c.recv(65536)
            data = first
            if first.startswith(b"BULK"):
                while True:
                    more = c.recv(65536)
                    if not more:
                        break
                    data += more
                c.sendall(hashlib.sha256(data).hexdigest().encode() + b"\n" + bytes(i % 251 for i in range(600000)))
            else:
                while first:
                    for line in first.split(b"\n")[:-1]:
                        c.sendall(b"ok " + line + b"\n")
                    first = c.recv(65536)
        except OSError:
            pass
        finally:
            c.close()


def read_all(sock, secs=15):
    sock.settimeout(secs)
    out = b""
    while True:
        d = sock.recv(65536)
        if not d:
            return out
        out += d


def unix(path):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    for _ in range(100):
        try:
            s.connect(path)
            return s
        except OSError:
            time.sleep(0.05)
    raise Fail("cannot connect to " + path)


def scenario_main(binary, tmp):
    fb = Fb(tmp + "/a.fb", 320, 200, 0, 320 * 200 * 4 + 200 * 16)
    cmdline = tmp + "/cmdline"
    open(cmdline, "w").write("console=ttyS0 androidboot.vine.display=1080x2400@440 androidboot.vine.zram=512\n")
    logcat = tmp + "/fakelogcat.sh"
    open(logcat, "w").write('#!/bin/sh\necho "args: $*"\nfor i in 1 2 3; do echo "01-01 00:00:00.000   100   100 I Test: line $i"; done\n')
    os.chmod(logcat, 0o755)
    d = Daemon(binary, tmp, "a", ["--source", "fb", "--fb", tmp + "/a.fb", "--fps", "60", "--cmdline", cmdline, "--agent-sock", tmp + "/agent.sock", "--logcat", logcat, "--screencap", "/nonexistent"])
    try:
        agent_early = unix(d.prefix + ".5801")
        agent_early.sendall(b"touch 1 2\n")
        ph = Phone(d.prefix)
        ph.sync(fb)
        check(ph.displays == [(320, 200, 0, 440, 60)] and ph.features == 3, "first display or features")
        check(ph.frames[0]["key"] and ph.frames[0]["tiles"] == [(0, 0, 320, 200)], "first frame must be a full keyframe")
        check("screen source: vinefb" in ph.log, "source log line")

        agent = FakeAgent(tmp + "/agent.sock")
        time.sleep(0.6)
        check(read_all_until(agent_early, b"ok touch 1 2\n"), "agent bridge did not retry until the agent appeared")
        agent_early.sendall(b"key 4\n")
        check(read_all_until(agent_early, b"ok key 4\n"), "agent bridge second line")
        agent_early.shutdown(socket.SHUT_WR)
        check(agent_early.recv(10) == b"", "agent bridge did not pass the half close")
        agent_early.close()
        scenario_agent_bulk(d)
        scenario_logcat(d)

        n = len(ph.frames)
        fb.paint(100, 70, 10, 10, 0x42)
        fb.publish()
        ph.sync(fb)
        check(len(ph.frames) == n + 1 and not ph.frames[-1]["key"] and ph.frames[-1]["tiles"] == [(64, 64, 64, 64)], "small change must send one tile")
        fb.paint(60, 60, 10, 10, 0x77)
        fb.publish()
        ph.sync(fb)
        check(ph.frames[-1]["tiles"] == [(0, 0, 128, 128)], "neighbouring cells must merge")
        n = len(ph.frames)
        ph.pump(0.7)
        check(len(ph.frames) == n, "the guest sent frames for an unchanged screen")

        for i in range(4):
            fb.paint(0, 0, 8, 8, 10 + i)
            fb.publish()
            ph.pump(0.25, ack=False)
        check(len(ph.frames) == n + 2 and len(ph.unacked) == 2, "pacing: exactly two frames expected before any ack")
        ph.pump(0.5, ack=False)
        check(len(ph.frames) == n + 2, "pacing: a third frame was sent without an ack")
        ph.send(T_ACK, struct.pack("<I", ph.unacked.pop(1)))
        check(ph.pump(2, ack=False, until=lambda: len(ph.frames) == n + 3), "pacing: no frame after an ack")
        ph.pump(0.4, ack=False)
        check(len(ph.frames) == n + 3 and len(ph.unacked) == 2, "pacing: window refilled too far")
        ph.ack_all()
        ph.sync(fb)
        check(ph.max_unacked == 2, "pacing max")

        n = len(ph.frames)
        ph.send(T_KEYREQ)
        check(ph.pump(3, until=lambda: len(ph.frames) > n), "no keyframe after a request")
        check(ph.frames[n]["key"] and ph.frames[n]["tiles"] == [(0, 0, 320, 200)], "requested keyframe must cover the screen")

        ph.send(T_FPS, struct.pack("<I", 0))
        ph.pump(0.3)
        n = len(ph.frames)
        fb.paint(200, 100, 5, 5, 0x11)
        fb.publish()
        ph.pump(0.8)
        check(len(ph.frames) == n, "frames while paused")
        ph.send(T_FPS, struct.pack("<I", 20))
        ph.sync(fb)
        ph.send(T_FPS, struct.pack("<I", 100000))
        fb.paint(210, 110, 5, 5, 0x12)
        fb.publish()
        ph.sync(fb)

        tok = os.urandom(8)
        ph.send(T_PING, tok)
        check(ph.pump(2, until=lambda: tok in ph.pongs), "no pong")
        ph.send(T_PING, b"abcd")
        ph.send(99, os.urandom(1000))
        ph.send(T_ACK, b"\x01")
        ph.send(T_ACK, struct.pack("<I", 0xDEADBEEF))
        tok = os.urandom(8)
        ph.send(T_PING, tok)
        check(ph.pump(2, until=lambda: tok in ph.pongs), "no pong after odd messages")

        fb.resize(200, 130, 2)
        fb.publish()
        ph.sync(fb)
        check(ph.displays[-1][:3] == (200, 130, 2) and ph.frames[-1]["key"], "geometry change needs display then keyframe")
        fb.resize(320, 200, 0)
        fb.pad = 16
        fb.publish()
        ph.sync(fb)
        check(ph.displays[-1][:3] == (320, 200, 0), "padded stride display")
        fb.paint(250, 150, 20, 20, 0x99)
        fb.publish()
        ph.sync(fb)

        ph2 = Phone(d.prefix)
        check(ph.pump(4, until=lambda: ph.closed or ph.got_bye), "the old phone was not told to go")
        ph2.sync(fb)
        check(ph2.frames[0]["key"], "new connection starts with a keyframe")
        ph2.send(T_BYE)
        check(ph2.pump(3, until=lambda: ph2.closed), "no close after bye")
        check(ph2.got_bye, "guest bye")
        ph2.close()

        ph3 = Phone(d.prefix, features=FEAT_DAMAGE)
        ph3.sync(fb)
        fb.paint(1, 1, 3, 3, 0x21)
        fb.publish()
        ph3.sync(fb)
        check(all(c == 0 for f in ph3.frames for c in f["codecs"]), "a phone without lz4 must get raw tiles")
        ph3.close()
        ph4 = Phone(d.prefix, features=FEAT_LZ4)
        ph4.sync(fb)
        fb.paint(2, 2, 3, 3, 0x22)
        fb.publish()
        ph4.sync(fb)
        check(ph4.frames[-1]["key"] and ph4.frames[-1]["tiles"] == [(0, 0, 320, 200)], "without damage support every frame is a full frame")
        ph4.close()

        small = Phone(d.prefix, max_dim=100)
        check(small.pump(3, until=lambda: small.closed), "small phone not closed")
        check(not small.displays and any("larger" in m for m in small.log), "oversize display must be refused with a log line")
        small.close()
        bad = Phone(d.prefix)
        bad.pump(1)
        bad.sock.sendall(b"\x00" * 12)
        check(bad.pump(3, until=lambda: bad.closed), "bad magic must close the link")
        bad.close()
        for kind in ("version", "nohello", "short"):
            p = Phone(d.prefix, version=2 if kind == "version" else 1, hello=kind == "version")
            if kind == "nohello":
                p.send(T_PING, b"12345678")
            if kind == "short":
                p.send(T_HELLO, b"1234")
            check(p.pump(3, until=lambda: p.closed), "handshake error must close the link: " + kind)
            p.close()
        last = Phone(d.prefix)
        last.sync(fb)
        last.close()
    finally:
        d.stop()


def read_all_until(sock, want, secs=5):
    got, deadline = b"", time.monotonic() + secs
    sock.settimeout(1)
    while want not in got and time.monotonic() < deadline:
        try:
            d = sock.recv(4096)
        except socket.timeout:
            continue
        if not d:
            break
        got += d
    return want in got


def scenario_agent_bulk(d):
    errors = []

    def one(i):
        try:
            payload = b"BULK" + os.urandom(1 << 20)
            s = unix(d.prefix + ".5801")
            s.sendall(payload)
            s.shutdown(socket.SHUT_WR)
            reply = read_all(s)
            s.close()
            want = hashlib.sha256(payload).hexdigest().encode() + b"\n" + bytes(k % 251 for k in range(600000))
            check(reply == want, "bulk bridge mismatch (%d bytes back)" % len(reply))
        except Exception as e:
            errors.append(e)

    threads = [threading.Thread(target=one, args=(i,)) for i in range(4)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    check(not errors, "agent bridge: %s" % (errors[0] if errors else ""))


def scenario_logcat(d):
    s = unix(d.prefix + ".5802")
    got, deadline = b"", time.monotonic() + 4
    s.settimeout(0.5)
    while time.monotonic() < deadline and got.count(b"args: -v threadtime\n") < 2:
        try:
            more = s.recv(4096)
        except socket.timeout:
            continue
        check(more != b"", "logcat stream ended")
        got += more
    s.close()
    check(got.count(b"args: -v threadtime\n") >= 2 and b"I Test: line 3\n" in got, "logcat must stream the lines and restart the command")


def scenario_screencap(binary, tmp):
    w, h = 130, 70
    px = bytes((i * 3 + (i // 50)) & 0xFF for i in range(w * h * 4))
    cap, script = tmp + "/cap.raw", tmp + "/fakecap.sh"

    def put(data, colour_word):
        raw = struct.pack("<3I", w, h, 1) + (b"\0\0\0\0" if colour_word else b"") + data
        open(cap + ".new", "wb").write(raw)
        os.replace(cap + ".new", cap)

    put(px, True)
    open(script, "w").write("#!/bin/sh\ncat '%s'\n" % cap)
    os.chmod(script, 0o755)
    d = Daemon(binary, tmp, "b", ["--source", "screencap", "--screencap", script, "--cap-interval", "50", "--fps", "30", "--no-agent", "--no-logcat", "--cmdline", "/nonexistent"])
    try:
        ph = Phone(d.prefix)
        check(ph.pump(6, until=lambda: ph.screen is not None and bytes(ph.screen) == px), "screencap keyframe")
        check(ph.displays[0] == (w, h, 0, 320, 30) and ph.frames[0]["key"], "screencap display or keyframe")
        check("screen source: screencap" in ph.log, "screencap log line")
        px2 = bytearray(px)
        px2[(65 * w + 100) * 4] ^= 0xFF
        put(bytes(px2), False)
        check(ph.pump(6, until=lambda: bytes(ph.screen) == bytes(px2)), "screencap damage")
        check(ph.frames[-1]["tiles"] == [(64, 64, 64, 6)], "screencap damage tile")
        ph.close()
    finally:
        d.stop()


def scenario_nosource(binary, tmp):
    d = Daemon(binary, tmp, "c", ["--source", "auto", "--fb", tmp + "/c.fb", "--screencap", "/nonexistent", "--no-agent", "--no-logcat", "--cmdline", "/nonexistent"])
    try:
        ph = Phone(d.prefix)
        ph.pump(1.2)
        check(ph.got_hello and not ph.displays and not ph.frames, "no source means no display")
        tok = os.urandom(8)
        ph.send(T_PING, tok)
        check(ph.pump(2, until=lambda: tok in ph.pongs), "pong without a source")
        fb = Fb(tmp + "/c.fb", 64, 64, 3, 64 * 64 * 4)
        ph.sync(fb, 5)
        check(ph.fmt == 3 and ph.displays[0][3] == 320, "late framebuffer file")
        ph.close()
    finally:
        d.stop()


def scenario_cli(binary):
    r = subprocess.run([binary, "--selftest"], capture_output=True, text=True)
    check(r.returncode == 0 and "0 failed" in r.stdout, "--selftest")
    r = subprocess.run([binary, "--bogus"], capture_output=True, text=True)
    check(r.returncode == 2 and "usage" in r.stderr, "unknown option must print usage and exit 2")
    r = subprocess.run([binary, "--source", "nope"], capture_output=True, text=True)
    check(r.returncode == 2, "bad source value")


def main():
    binary, tmp = os.path.abspath(sys.argv[1]), sys.argv[2]
    check(len(tmp) < 80, "temporary directory path is too long for unix sockets")
    failed = 0
    for name, fn, args in (("cli", scenario_cli, (binary,)), ("main", scenario_main, (binary, tmp)), ("screencap", scenario_screencap, (binary, tmp)), ("nosource", scenario_nosource, (binary, tmp))):
        t0 = time.monotonic()
        try:
            fn(*args)
            print("ok   %-10s %.1fs" % (name, time.monotonic() - t0))
        except Exception as e:
            failed += 1
            print("FAIL %-10s %s: %s" % (name, type(e).__name__, e))
            if not isinstance(e, Fail):
                traceback.print_exc()
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
