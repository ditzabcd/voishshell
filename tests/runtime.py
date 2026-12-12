#!/usr/bin/env python3
"""Isolated PTY, adversarial-input and Linux resource checks (standard library)."""
import argparse
import errno
import json
import os
from pathlib import Path
import pty
import random
import re
import select
import signal
import statistics
import subprocess
import tempfile
import termios
import time


class Terminal:
    def __init__(self, shell, root):
        self.pid, self.fd = pty.fork()
        if not self.pid:
            os.chdir(root)
            os.execve(shell, [shell], {"HOME": str(root), "PATH": "/usr/bin:/bin",
                                      "TERM": "xterm", "LC_ALL": "C", "USER": "test"})
        self.original = termios.tcgetattr(self.fd)
        self.data = b""
        try:
            self.expect(b"\x1b[?2004h")
        except BaseException:
            self.close()
            raise

    def send(self, data):
        self.data = b""
        os.write(self.fd, data)

    def expect(self, needle, timeout=5):
        end = time.monotonic() + timeout
        while needle not in self.data:
            remaining = end - time.monotonic()
            assert remaining > 0, f"PTY timeout waiting for {needle!r}: {self.data[-1000:]!r}"
            ready, _, _ = select.select([self.fd], [], [], remaining)
            if ready:
                chunk = os.read(self.fd, 65536)
                assert chunk, "PTY closed early"
                self.data += chunk
        result = self.data
        self.data = self.data[self.data.index(needle) + len(needle):]
        return result

    def close(self):
        # Interactive jobs have separate process groups; clean descendants too.
        pending = [self.pid]
        descendants = []
        try:
            os.kill(self.pid, signal.SIGSTOP)
        except ProcessLookupError:
            pass
        while pending:
            parent = pending.pop()
            try:
                children = [int(pid) for pid in Path(f"/proc/{parent}/task/{parent}/children").read_text().split()]
            except FileNotFoundError:
                continue
            descendants.extend(children)
            pending.extend(children)
        for pid in reversed(descendants):
            try:
                os.kill(pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        try:
            os.kill(self.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        try:
            os.waitpid(self.pid, 0)
        except ChildProcessError:
            pass
        os.close(self.fd)


def pty_checks(shell, root):
    t = Terminal(shell, root)
    checks = []
    try:
        t.send(b"echo first\necho second\n")
        t.expect(b"\x1b[?2004lsecond\r\n")
        checks.append("typeahead")
        t.send(b"echo 'unfinished\n")
        t.expect(b"\x1b[?2004l")
        t.expect(b"\x1b[?2004h\r\x1b[J> ")
        t.send(b"\x03")
        t.expect(b"\x1b[?2004h")
        t.send(b"echo $?\n")
        t.expect(b"\x1b[?2004l130\r\n")
        checks.append("multiline-interrupt")
        t.send(b"sh -c 'echo running; exec sleep 20'\n")
        t.expect(b"\x1b[?2004lrunning\r\n")
        t.send(b"\x03")
        t.expect(b"\x1b[?2004h")
        t.send(b"echo $?\n")
        t.expect(b"\x1b[?2004l130\r\n")
        checks.append("foreground-interrupt")
        t.send(b"sh -c 'echo running; exec sleep 20'\n")
        t.expect(b"\x1b[?2004lrunning\r\n")
        t.send(b"\x1a")
        t.expect(b"Stopped")
        t.expect(b"\x1b[?2004h")
        t.send(b"bg\n")
        t.expect(b"\x1b[?2004h")
        t.send(b"fg\n")
        # fg itself does not enable raw mode; wait for its job announcement.
        t.expect(b"exec sleep 20\r\n")
        t.send(b"\x03")
        t.expect(b"\x1b[?2004h")
        checks.append("stop-bg-fg")
        (root / "space file").write_text("completed\n")
        t.send(b"cat spa\t\n")
        t.expect(b"completed\r\n")
        checks.append("completion-escaping")
        t.send(b"\x1b[200~echo paste-one\necho paste-two\x1b[201~\n")
        t.expect(b"\r\npaste-two\r\n")
        checks.append("bracketed-paste")
        t.send(b"exit\n")
        t.expect(b"\x1b[?2004l")
        _, status = os.waitpid(t.pid, 0)
        assert os.waitstatus_to_exitcode(status) == 0
        restored = termios.tcgetattr(t.fd)
        mask = termios.ICANON | termios.ECHO | termios.ISIG
        assert restored[3] & mask == t.original[3] & mask, "terminal flags not restored"
        checks.append("terminal-restoration")
        assert (root / ".voish_history").stat().st_mode & 0o777 == 0o600
        checks.append("private-history")
    finally:
        t.close()
    for kind in ("symlink", "fifo"):
        home = root / kind
        home.mkdir()
        target = home / ".voish_history"
        if kind == "symlink":
            (home / "untouched").write_text("private\n")
            target.symlink_to("untouched")
        else:
            os.mkfifo(target)
        t = Terminal(shell, home)
        try:
            t.send(b"echo safe\n")
            t.expect(b"\x1b[?2004lsafe\r\n")
            if kind == "symlink":
                assert (home / "untouched").read_text() == "private\n"
            checks.append("history-rejects-" + kind)
        finally:
            t.close()
    return checks


def adversarial(shell, root):
    scripts = [
        "{" * 200, "{ " * 200 + ":; " + "}; " * 200,
        "echo $((" + "(" * 300 + "1" + ")" * 300 + "))",
        "echo " + "${x:-" * 160 + "a" + "}" * 160,
        "x=x; echo $((x))", "echo $((2**9223372036854775807))",
        "x='" + "(" * 50 + "x" + ")" * 50 + "'; echo $((x))",
        "echo $((1<<-1)) $((-9223372036854775807-1))",
        "echo $(printf '%070000d' 0)",
        "f() { f; }; f", "f() { unset -f f; echo safe; }; f",
        "x=" + "a" * 15000 + "; echo ${x##a*}; echo ${x/a/z}",
        "echo {1..9223372036854775807}",
    ]
    rng = random.Random(741)
    tokens = ["if", "then", "fi", "do", "done", "{", "}", "(", ")", "|", "&&", ";", ">", "'", "${", "echo", "[[", "]]", ":"]
    for _ in range(150):
        scripts.append(" ".join(rng.choices(tokens, k=rng.randrange(1, 35))))
    env = {"HOME": str(root), "PATH": "/usr/bin:/bin", "LC_ALL": "C"}
    for script in scripts:
        p = subprocess.Popen([shell, "-c", script], cwd=root, env=env, start_new_session=True,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, stdin=subprocess.DEVNULL)
        try:
            _, err = p.communicate(timeout=4)
            assert p.returncode >= 0, f"crash {p.returncode}: {script[:100]} {err[:300]!r}"
            assert b"runtime error:" not in err and b"ERROR: AddressSanitizer" not in err, err[:1000]
        finally:
            try:
                os.killpg(p.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            p.wait(timeout=2)
    return len(scripts)


def resources(shell, root):
    env = {"HOME": str(root), "PATH": "/usr/bin:/bin", "LC_ALL": "C"}
    timings = []
    for _ in range(60):
        begin = time.perf_counter_ns()
        subprocess.run([shell, "-c", ":"], env=env, check=True, stdout=subprocess.DEVNULL)
        timings.append((time.perf_counter_ns() - begin) / 1e6)
    t = Terminal(shell, root)
    try:
        status = Path(f"/proc/{t.pid}/status").read_text()
        rss = int(re.search(r"VmRSS:\s+(\d+)", status)[1])
        children = Path(f"/proc/{t.pid}/task/{t.pid}/children").read_text().split()
        ticks = Path(f"/proc/{t.pid}/stat").read_text().split()
        before = int(ticks[13]) + int(ticks[14])
        # Timed idle observation, not background-task polling.
        select.select([], [], [], 0.25)
        ticks = Path(f"/proc/{t.pid}/stat").read_text().split()
        idle_ticks = int(ticks[13]) + int(ticks[14]) - before
        fds = {p.name: os.readlink(p) for p in Path(f"/proc/{t.pid}/fd").iterdir()}
        assert not children and idle_ticks == 0, (children, idle_ticks)
        assert not any("socket:" in target for target in fds.values()), fds
    finally:
        t.close()
    deps = subprocess.check_output(["ldd", shell], text=True)
    return dict(startup_median_ms=round(statistics.median(timings), 3),
                startup_p95_ms=round(sorted(timings)[56], 3), samples=60,
                idle_rss_kib=rss, idle_children=len(children), idle_cpu_ticks_250ms=idle_ticks,
                idle_fds=fds, binary_bytes=Path(shell).stat().st_size, dependencies=deps)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--voish", default=str(Path(__file__).resolve().parents[1] / "voish"))
    ap.add_argument("--adversarial-only", action="store_true")
    ap.add_argument("--json")
    args = ap.parse_args()
    shell = str(Path(args.voish).resolve())
    with tempfile.TemporaryDirectory(prefix="voish-runtime-", dir="/tmp/opencode" if Path("/tmp/opencode").is_dir() else None) as td:
        root = Path(td)
        report = {"adversarial_cases": adversarial(shell, root)}
        if not args.adversarial_only:
            report["pty_checks"] = pty_checks(shell, root)
            report["resources"] = resources(shell, root)
    text = json.dumps(report, indent=2)
    print(text)
    if args.json:
        Path(args.json).write_text(text + "\n")


if __name__ == "__main__":
    main()
