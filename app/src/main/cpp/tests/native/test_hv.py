#!/usr/bin/env python3
"""Drives vine_helper (built with VINE_TEST_VSOCK_AS_UNIX) through the hv_* commands against a fake crosvm script."""
import os
import queue
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

helper_bin, fake_crosvm = sys.argv[1], sys.argv[2]
failures = 0
checks = 0
FRAMES, AGENT = 5800, 5801


def check(cond, msg):
    global failures, checks
    checks += 1
    if not cond:
        failures += 1
        print("  FAIL", msg)


def esc(s):
    return s.replace("\\", "\\\\").replace("\n", "\\n").replace("\r", "\\r").replace("\t", "\\t")


def unesc(s):
    out, i = [], 0
    while i < len(s):
        if s[i] == "\\" and i + 1 < len(s):
            out.append({"n": "\n", "r": "\r", "t": "\t"}.get(s[i + 1], s[i + 1]))
            i += 2
        else:
            out.append(s[i])
            i += 1
    return "".join(out)


class Helper:
    def __init__(self, base, extra=()):
        self.p = subprocess.Popen([helper_bin, "--base", base, "--uid", "0", *extra], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, text=True, bufsize=1)
        self.replies = {}
        self.events = queue.Queue()
        self.n = 0
        self.cv = threading.Condition()
        threading.Thread(target=self._reader, daemon=True).start()

    def _reader(self):
        for line in self.p.stdout:
            f = line.rstrip("\n").split("\t")
            if f[0] == "*":
                self.events.put([f[1]] + [unesc(x) for x in f[2:]])
            else:
                with self.cv:
                    self.replies[f[0]] = (f[1] == "ok", unesc(f[2]) if len(f) > 2 else "")
                    self.cv.notify_all()

    def call(self, cmd, *args, timeout=30):
        self.n += 1
        rid = str(self.n)
        self.p.stdin.write("\t".join([rid, cmd] + [esc(a) for a in args]) + "\n")
        self.p.stdin.flush()
        end = time.time() + timeout
        with self.cv:
            while rid not in self.replies:
                if time.time() > end:
                    return False, "TIMEOUT"
                self.cv.wait(0.2)
            return self.replies.pop(rid)

    def wait_event(self, name, match=None, timeout=20):
        end = time.time() + timeout
        stash = []
        found = None
        while time.time() < end and found is None:
            try:
                ev = self.events.get(timeout=0.2)
            except queue.Empty:
                continue
            if ev[0] == name and (match is None or match(ev)):
                found = ev
            else:
                stash.append(ev)
        for s in stash:
            self.events.put(s)
        return found

    def start(self, inst, run_dir, argv, log=None):
        log = log or os.path.join(run_dir, "crosvm.log")
        return self.call("hv_start", inst, run_dir, log, str(len(argv)), *argv)


def status(h, inst):
    ok, text = h.call("hv_status", inst)
    return dict(l.split("=", 1) for l in text.splitlines() if "=" in l) if ok else {}


def alive(pid):
    try:
        os.kill(pid, 0)
    except OSError:
        return False
    try:
        with open("/proc/%d/stat" % pid) as f:
            return f.read().rsplit(")", 1)[1].split()[0] != "Z"
    except OSError:
        return False


def wait_for(cond, timeout=10):
    end = time.time() + timeout
    while time.time() < end:
        if cond():
            return True
        time.sleep(0.05)
    return cond()


def bind_unix(path):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    if os.path.exists(path):
        os.unlink(path)
    s.bind(path)
    s.listen(4)
    return s


def recv_exact(c, n, timeout=10):
    c.settimeout(timeout)
    buf = b""
    while len(buf) < n:
        d = c.recv(n - len(buf))
        if not d:
            break
        buf += d
    return buf


def main():
    root = tempfile.mkdtemp(prefix="vinehv.")
    base = os.path.join(root, "instances")
    os.makedirs(base)
    fake = os.path.join(base, "crosvm")
    shutil.copy(fake_crosvm, fake)
    os.chmod(fake, 0o755)
    run = os.path.join(base, "vm1")
    os.makedirs(run)
    sock = os.path.join(run, "control.sock")
    args = lambda mode="sleep": [fake, "run", "--socket", sock, "--fake", mode]

    plain = Helper(base)
    check(plain.wait_event("ready") is not None, "plain helper ready")
    ok, text = plain.call("hello")
    check(ok and "hv=1" in text, "hello advertises hv: %r" % text)
    ok, text = plain.call("probe")
    for key in ("hv_kvm=", "hv_gzvm=", "hv_gunyah=", "crosvm=", "page_size="):
        check(key in text, "probe has %s: %r" % (key, text))
    check(any(f"hv_kvm={v}" in text for v in ("usable", "denied", "missing")), "probe kvm value: %r" % text)
    ok, text = plain.start("vm1", run, args())
    check(not ok and "may not be started" in text, "the debug crosvm needs --hv-debug: %r" % text)
    ok, text = plain.start("vm1", run, ["/apex/com.android.virt/bin/crosvm", "run"])
    check(not ok and "cannot run" in text, "the apex crosvm path passes the allowlist and then fails to exec here: %r" % text)
    ok, text = plain.start("vm1", run, ["/bin/sh", "run"])
    check(not ok and "may not be started" in text, "other programs are refused: %r" % text)
    plain.call("quit")
    plain.p.wait(timeout=10)

    h = Helper(base, ["--hv-debug"])
    check(h.wait_event("ready") is not None, "hv helper ready")

    outside = os.path.join(root, "outside")
    os.makedirs(outside)
    os.symlink(outside, os.path.join(base, "escape"))
    bad = [
        ("bad id", ("bad id!", run, os.path.join(run, "l.log"), args()), "invalid instance"),
        ("run dir outside", ("vm1", "/etc", "/etc/l.log", args()), "run folder"),
        ("run dir is the base", ("vm1", base, os.path.join(base, "l.log"), args()), "run folder"),
        ("run dir symlink escape", ("vm1", os.path.join(base, "escape"), os.path.join(base, "escape", "l.log"), args()), "run folder"),
        ("run dir missing", ("vm1", os.path.join(base, "nope"), os.path.join(base, "nope", "l.log"), args()), "run folder"),
        ("log outside", ("vm1", run, "/tmp/vinehv-evil.log", args()), "log file"),
        ("log dotdot", ("vm1", run, run + "/../x.log", args()), "log file"),
        ("not run", ("vm1", run, os.path.join(run, "l.log"), [fake, "stop", sock]), "run subcommand"),
        ("plugin", ("vm1", run, os.path.join(run, "l.log"), args() + ["--plugin", "/x"]), "not allowed"),
        ("shared dir", ("vm1", run, os.path.join(run, "l.log"), args() + ["--shared-dir=/data:tag"]), "not allowed"),
        ("disk outside", ("vm1", run, os.path.join(run, "l.log"), args() + ["--disk", "/etc/passwd"]), "outside the allowed"),
        ("disk option outside", ("vm1", run, os.path.join(run, "l.log"), args() + ["--block", "path=/etc/passwd,ro=true"]), "outside the allowed"),
        ("socket outside", ("vm1", run, os.path.join(run, "l.log"), [fake, "run", "--socket", os.path.join(base, "other.sock")]), "control socket"),
        ("socket missing value", ("vm1", run, os.path.join(run, "l.log"), [fake, "run", "--socket"]), "control socket"),
        ("too few args", ("vm1", run, os.path.join(run, "l.log"), [fake]), None),
    ]
    for name, (inst, rd, log, argv), want in bad:
        ok, text = h.start(inst, rd, argv, log) if name != "too few args" else h.call("hv_start", inst, rd, log, "1", *argv)
        check(not ok and (want is None or want in text), "%s must be refused: %r" % (name, text))
    ok, text = h.call("hv_start", "vm1", run, os.path.join(run, "l.log"), "5", fake, "run")
    check(not ok and "usage" in text, "argc mismatch: %r" % text)
    check(not os.path.exists("/tmp/vinehv-evil.log"), "a refused start must not create the log")
    ok, text = h.start("vm1", run, [os.path.join(base, "missing-crosvm"), "run"])
    check(not ok and "cannot run" in text, "exec failure is reported: %r" % text)
    ok, text = h.start("vm1", run, args() + ["--params", "--plugin root=/etc console=hvc0"])
    check(ok and text.isdigit(), "kernel parameters after --params are not option checked: %r" % text)
    h.call("hv_kill", "vm1")
    h.wait_event("state", lambda e: e[1] == "vm1" and e[2] in ("stopped", "error"))

    st = status(h, "ghost")
    check(st.get("state") == "stopped" and st.get("pid") == "-1" and st.get("log_bytes") == "0", "status of an unknown instance: %r" % st)
    for cmd in (("hv_stop", "ghost", "1", sock), ("hv_kill", "ghost")):
        ok, text = h.call(*cmd)
        check(ok, "%s on an unknown instance is harmless: %r" % (cmd[0], text))
    ok, text = h.call("hv_ctl", "ghost", "suspend", sock)
    check(not ok and "not running" in text, "ctl on an unknown instance: %r" % text)
    ok, text = h.call("hv_proxy", "ghost", "frames", "3", str(FRAMES), os.path.join(run, "f.sock"), "0")
    check(not ok and "not running" in text, "proxy on an unknown instance: %r" % text)

    # normal run, control socket, proxies, graceful stop
    ok, pid = h.start("vm1", run, args())
    check(ok and pid.isdigit(), "hv_start: %r" % pid)
    pid = int(pid) if pid.isdigit() else -1
    check(h.wait_event("state", lambda e: e[1] == "vm1" and e[2] == "booting") is not None, "booting event")
    check(wait_for(lambda: os.path.exists(os.path.join(run, "cwd.txt"))), "fake crosvm ran")
    with open(os.path.join(run, "cwd.txt")) as f:
        check(os.path.realpath(f.read().strip()) == os.path.realpath(run), "working directory is the run folder")
    check(wait_for(lambda: "fake crosvm up" in open(os.path.join(run, "crosvm.log")).read()), "stdout goes to the log")
    st = status(h, "vm1")
    check(st.get("state") == "booting" and st.get("pid") == str(pid) and int(st.get("log_bytes", "0")) > 0, "status while running: %r" % st)
    ok, text = h.start("vm1", run, args())
    check(not ok and "already running" in text, "double start: %r" % text)

    ok, text = h.call("hv_ctl", "vm1", "suspend", sock)
    check(not ok and "does not exist" in text, "ctl before the control socket exists: %r" % text)
    ctl = bind_unix(sock)
    ok, text = h.call("hv_ctl", "vm1", "suspend", sock)
    check(ok, "suspend: %r" % text)
    ok, text = h.call("hv_ctl", "vm1", "resume", sock)
    check(ok, "resume: %r" % text)
    with open(os.path.join(run, "ctl.log")) as f:
        check(f.read().split() == ["suspend", "resume"], "crosvm received suspend then resume")
    ok, text = h.call("hv_ctl", "vm1", "pause", sock)
    check(not ok and "usage" in text, "unknown ctl verb: %r" % text)
    ok, text = h.call("hv_ctl", "vm1", "suspend", os.path.join(base, "elsewhere.sock"))
    check(not ok and "inside the run folder" in text, "ctl socket outside: %r" % text)
    open(os.path.join(run, "fail_ctl"), "w").close()
    ok, text = h.call("hv_ctl", "vm1", "suspend", sock)
    check(not ok and "no such device" in text, "crosvm failure text is passed on: %r" % text)
    os.unlink(os.path.join(run, "fail_ctl"))

    guest = {p: bind_unix(os.path.join(run, "vsock-3-%d.sock" % p)) for p in (FRAMES, AGENT)}
    fsock = os.path.join(run, "frames.sock")
    ok, text = h.call("hv_proxy", "vm1", "frames", "3", str(FRAMES), fsock, "0")
    check(ok, "hv_proxy frames: %r" % text)
    check(os.path.exists(fsock) and (os.stat(fsock).st_mode & 0o777) == 0o660, "proxy socket mode is 0660")
    c = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    c.connect(fsock)
    guest[FRAMES].settimeout(10)
    g, _ = guest[FRAMES].accept()
    payload = os.urandom(1 << 20)
    threading.Thread(target=lambda: c.sendall(payload), daemon=True).start()
    check(recv_exact(g, len(payload)) == payload, "1 MiB client to guest arrives intact")
    back = os.urandom(300000)
    threading.Thread(target=lambda: g.sendall(back), daemon=True).start()
    check(recv_exact(c, len(back)) == back, "guest to client arrives intact")
    g.close()
    c.settimeout(10)
    check(c.recv(10) == b"", "the client sees EOF when the guest closes")
    c.close()
    c2 = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    c2.connect(fsock)
    g2, _ = guest[FRAMES].accept()
    c2.sendall(b"hello")
    check(recv_exact(g2, 5) == b"hello", "a second connection works")
    c2.shutdown(socket.SHUT_WR)
    g2.settimeout(10)
    check(g2.recv(10) == b"", "half close reaches the guest")
    g2.sendall(b"late")
    check(recv_exact(c2, 4) == b"late", "data still flows back after a half close")
    c2.close()
    g2.close()

    guest[AGENT].close()
    os.unlink(os.path.join(run, "vsock-3-%d.sock" % AGENT))
    asock = os.path.join(run, "agent.sock")
    ok, text = h.call("hv_proxy", "vm1", "agent", "3", str(AGENT), asock, "0")
    check(ok, "hv_proxy agent: %r" % text)
    c3 = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    c3.connect(asock)
    c3.settimeout(10)
    check(c3.recv(10) == b"", "a refused guest connection ends the client quickly")
    c3.close()

    for name, a in (("unknown name", ("vm1", "video", "3", "5800", fsock, "0")), ("port mismatch", ("vm1", "frames", "3", "5801", fsock, "0")),
                    ("cid too low", ("vm1", "frames", "2", str(FRAMES), fsock, "0")), ("foreign uid", ("vm1", "frames", "3", str(FRAMES), fsock, "1000")),
                    ("path outside", ("vm1", "frames", "3", str(FRAMES), os.path.join(base, "f.sock"), "0")),
                    ("path dotdot", ("vm1", "frames", "3", str(FRAMES), run + "/../f.sock", "0")),
                    ("not numbers", ("vm1", "frames", "x", str(FRAMES), fsock, "0"))):
        ok, text = h.call("hv_proxy", *a)
        check(not ok, "proxy %s must be refused: %r" % (name, text))
    check(os.path.exists(fsock), "a refused proxy request leaves the running one alone")
    ok, text = h.call("hv_proxy", "vm1", "frames", "3", str(FRAMES), fsock, "0")
    check(ok, "re-creating a proxy replaces it: %r" % text)

    t0 = time.time()
    ok, text = h.call("hv_stop", "vm1", "10", sock, timeout=20)
    check(ok and time.time() - t0 < 8, "hv_stop replies once the guest is gone: %r in %.1fs" % (text, time.time() - t0))
    ev = h.wait_event("state", lambda e: e[1] == "vm1" and e[2] in ("stopped", "error"))
    check(ev is not None and ev[2] == "stopped", "graceful stop ends as stopped: %r" % ev)
    check(os.path.exists(os.path.join(run, "stop.flag")), "crosvm stop was invoked on the control socket")
    st = status(h, "vm1")
    check(st.get("state") == "stopped" and st.get("pid") == "-1" and st.get("exit_code") == "0", "status after stop: %r" % st)
    check(wait_for(lambda: not os.path.exists(fsock) and not os.path.exists(asock)), "proxy sockets are removed when the guest ends")
    check(not alive(pid), "the process is gone")
    ctl.close()
    for s in guest.values():
        s.close()

    # exit codes
    for mode, state, want in (("exit0", "stopped", None), ("reset", "stopped", None), ("exit3", "error", ["exit code 3", "boom: disk image missing"])):
        ok, text = h.start("vm2", run, [fake, "run", "--fake", mode])
        check(ok, "start %s: %r" % (mode, text))
        ev = h.wait_event("state", lambda e: e[1] == "vm2" and e[2] in ("stopped", "error"))
        check(ev is not None and ev[2] == state and all(w in ev[3] for w in (want or [])), "%s ends as %s: %r" % (mode, state, ev))
        if mode == "exit3":
            check(status(h, "vm2").get("exit_code") == "3", "exit code is kept")

    # a guest that ignores the polite stop is killed after the grace period
    ok, text = h.start("vm3", run, args("ignore"))
    check(ok, "start ignore: %r" % text)
    pid3 = int(text) if ok else -1
    t0 = time.time()
    ok, text = h.call("hv_stop", "vm3", "1", sock, timeout=20)
    took = time.time() - t0
    check(ok and 0.8 <= took < 8 and not alive(pid3), "stop escalates to SIGKILL after the grace: %r in %.1fs" % (text, took))
    ev = h.wait_event("state", lambda e: e[1] == "vm3" and e[2] in ("stopped", "error"))
    check(ev is not None and ev[2] == "stopped", "a requested stop is not an error: %r" % ev)
    check(status(h, "vm3").get("exit_code") == "137", "killed exit code: %r" % status(h, "vm3"))

    # hv_kill takes the whole process group down
    ok, text = h.start("vm4", run, args("children"))
    check(ok, "start children: %r" % text)
    pid4 = int(text) if ok else -1
    check(wait_for(lambda: os.path.exists(os.path.join(run, "child.pid"))), "child started")
    time.sleep(0.2)
    child = int(open(os.path.join(run, "child.pid")).read().strip())
    check(alive(child), "child is running")
    ok, text = h.call("hv_kill", "vm4")
    check(ok, "hv_kill: %r" % text)
    ev = h.wait_event("state", lambda e: e[1] == "vm4" and e[2] in ("stopped", "error"))
    check(ev is not None, "kill is reported: %r" % ev)
    check(wait_for(lambda: not alive(pid4) and not alive(child)), "the child process died with its group")
    ok, text = h.call("hv_stop", "vm4", "1", sock)
    check(ok, "stop after the exit is harmless: %r" % text)

    # restart under the same id works, and ending the helper ends the guest
    ok, text = h.start("vm4", run, args())
    check(ok, "restart after exit: %r" % text)
    pid5 = int(text) if ok else -1
    h.call("quit")
    h.p.wait(timeout=10)
    check(wait_for(lambda: not alive(pid5)), "a running guest does not outlive the helper")

    shutil.rmtree(root, ignore_errors=True)
    print("\n%d checks, %d failed" % (checks, failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
