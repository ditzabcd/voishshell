#!/usr/bin/env python3
"""PTY screen regressions; no terminal-emulator package or runtime dependency."""
import codecs
import errno
import fcntl
import os
from pathlib import Path
import pty
import random
import re
import select
import signal
import struct
import tempfile
import termios
import time
import unicodedata


class Screen:
    """Small VT screen oracle for CR/LF, delayed wrap, erase and cursor controls."""
    def __init__(self, columns=80, rows=24):
        self.columns, self.rows = columns, rows
        self.cells = [[" "] * columns for _ in range(rows)]
        self.x = self.y = 0
        self.pending = False
        self.scrolled = 0
        self.sequence = ""
        self.decoder = codecs.getincrementaldecoder("utf-8")("replace")

    def newline(self):
        self.pending = False
        self.y += 1
        if self.y == self.rows:
            self.cells.pop(0)
            self.cells.append([" "] * self.columns)
            self.y -= 1
            self.scrolled += 1

    def feed(self, data):
        for c in self.decoder.decode(data):
            if self.sequence:
                self.sequence += c
                if self.sequence == "\x1b[":
                    continue
                if self.sequence.startswith("\x1b["):
                    if "@" <= c <= "~":
                        self.control(self.sequence[2:-1], c)
                        self.sequence = ""
                elif len(self.sequence) == 2:
                    self.sequence = ""
                continue
            if c == "\x1b":
                self.sequence = c
            elif c == "\r":
                self.x = 0
                self.pending = False
            elif c == "\n":
                self.newline()
            elif c == "\b":
                self.x = max(0, self.x - 1)
                self.pending = False
            elif c == "\t":
                self.x = min(self.columns - 1, (self.x // 8 + 1) * 8)
                self.pending = False
            elif c >= " " and c != "\x7f":
                width = 0 if unicodedata.combining(c) else (
                    2 if unicodedata.east_asian_width(c) in ("W", "F") else 1)
                if not width:
                    self.cells[self.y][max(0, self.x - 1)] += c
                    continue
                if self.pending or self.x + width > self.columns:
                    self.x = 0
                    self.newline()
                self.cells[self.y][self.x] = c
                if width == 2:
                    self.cells[self.y][self.x + 1] = ""
                self.x += width
                if self.x == self.columns:
                    self.x -= 1
                    self.pending = True

    def control(self, parameters, final):
        if parameters.startswith("?") or final == "m":
            return
        args = [int(p or 0) for p in parameters.split(";")]
        n = args[0] or 1
        self.pending = False
        if final == "A": self.y = max(0, self.y - n)
        elif final == "B": self.y = min(self.rows - 1, self.y + n)
        elif final == "C": self.x = min(self.columns - 1, self.x + n)
        elif final == "D": self.x = max(0, self.x - n)
        elif final == "G": self.x = min(self.columns - 1, n - 1)
        elif final in ("H", "f"):
            self.y = min(self.rows - 1, n - 1)
            self.x = min(self.columns - 1, (args[1] if len(args) > 1 else 1) - 1)
        elif final == "K":
            start = 0 if args[0] in (1, 2) else self.x
            end = self.columns if args[0] in (0, 2) else self.x + 1
            self.cells[self.y][start:end] = [" "] * (end - start)
        elif final == "J":
            if args[0] == 2:
                self.cells = [[" "] * self.columns for _ in range(self.rows)]
            elif args[0] == 0:
                self.cells[self.y][self.x:] = [" "] * (self.columns - self.x)
                for y in range(self.y + 1, self.rows):
                    self.cells[y] = [" "] * self.columns

    def text(self):
        return "\n".join("".join(row).rstrip() for row in self.cells).rstrip()


class Editor:
    def __init__(self, shell, root, columns=80, rows=24):
        self.screen = Screen(columns, rows)
        self.pid, self.fd = pty.fork()
        if not self.pid:
            fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack("HHHH", rows, columns, 0, 0))
            os.chdir(root)
            os.execve(shell, [shell], {"HOME": str(root), "PATH": "/usr/bin:/bin",
                                      "TERM": "xterm", "LC_ALL": "C.UTF-8", "USER": "test"})
        os.set_blocking(self.fd, False)
        self.exchange(b"", startup=True)
        self.prompt = self.screen.text()
        assert self.prompt.endswith(("$", "#")), self.prompt
        self.prompt += " "

    def exchange(self, payload, startup=False, wait_for=None):
        output = bytearray()
        offset = 0
        deadline = time.monotonic() + 8
        quiet = time.monotonic() + (2 if startup else .04)
        while time.monotonic() < deadline:
            timeout = min(.04, max(0, quiet - time.monotonic()))
            if wait_for is not None and wait_for not in output:
                timeout = .04
            readable, writable, _ = select.select([self.fd], [self.fd] if offset < len(payload) else [], [], timeout)
            if writable:
                offset += os.write(self.fd, payload[offset:offset + 1024])
                quiet = time.monotonic() + .04
            if readable:
                try:
                    chunk = os.read(self.fd, 65536)
                except OSError as e:
                    if e.errno == errno.EIO: break
                    raise
                if not chunk: break
                output.extend(chunk)
                self.screen.feed(chunk)
                quiet = time.monotonic() + .04
            if (offset == len(payload) and time.monotonic() >= quiet and
                    (wait_for is None or wait_for in output)):
                break
        assert offset == len(payload), "input was not consumed"
        assert time.monotonic() < deadline, "editor hung"
        if wait_for is not None:
            assert wait_for in output, f"missing {wait_for!r}: {output[-1000:]!r}"
        return bytes(output)

    def paste(self, text):
        return self.exchange(b"\x1b[200~" + text.encode() + b"\x1b[201~")

    def assert_buffer(self, text):
        expected = Screen(self.screen.columns, self.screen.rows)
        # Explicit CRLF keeps the oracle independent of the PTY's ONLCR setting.
        expanded = ""
        column = 0
        for c in self.prompt + text:
            if c == "\n": expanded += "\r\n"; column = 0
            elif c == "\t":
                count = 8 - column % 8
                expanded += " " * count; column += count
            else:
                expanded += c
                column += 0 if unicodedata.combining(c) else (2 if unicodedata.east_asian_width(c) in ("W", "F") else 1)
                if column > self.screen.columns: column %= self.screen.columns
        expected.feed(expanded.encode())
        assert self.screen.text() == expected.text(), (self.screen.text(), expected.text())

    def close(self):
        try: os.kill(self.pid, signal.SIGKILL)
        except ProcessLookupError: pass
        os.waitpid(self.pid, 0)
        os.close(self.fd)


def checks(shell, root):
    results = []
    def editor(name, columns=80, rows=24):
        home = root / name
        home.mkdir()
        return Editor(shell, home, columns, rows)

    e = editor("multiline")
    text = "printf 'ONE\\n'\nprintf 'TWO\\n'\nprintf 'THREE\\n'"
    try:
        e.paste(text)
        e.assert_buffer(text)
        snapshot = e.screen.text()
        start = (e.screen.y, e.screen.x)
        for _ in range(4):
            # Includes boundaries and many repeats beyond the beginning/end.
            e.exchange(b"\x1b[D" * (len(text) + 40))
            assert e.screen.text() == snapshot
            e.exchange(b"\x1b[C" * (len(text) + 40))
            assert e.screen.text() == snapshot
            assert (e.screen.y, e.screen.x) == start
        # Key-repeat must emit cursor controls, not copies of the pasted text.
        output = e.exchange(b"\x1b[D" * 20 + b"\x1b[C" * 20)
        assert b"printf" not in output, output
        for key in (b"\x1b[D", b"\x1b[D", b"\x1b[C", b"\x1b[C"):
            e.exchange(key)
            assert e.screen.text() == snapshot
        e.exchange(b"\x1b[H")
        assert (e.screen.y, e.screen.x) == (0, len(e.prompt))
        e.exchange(b"\x1b[F")
        assert (e.screen.y, e.screen.x) == start
        # Sustained repeat through the live input loop, not one synthesized jump.
        begin = time.monotonic()
        count = 0
        while time.monotonic() - begin < 2:
            e.exchange(b"\x1b[D" * 40 + b"\x1b[C" * 40)
            assert e.screen.text() == snapshot
            assert (e.screen.y, e.screen.x) == start
            count += 80
        assert count >= 500, count
        output = e.exchange(b"\n")
        assert b"\x1b[?2004lONE\r\nTWO\r\nTHREE\r\n" in output, output
        results.append("multiline-repeat-screen-and-execution")
    finally: e.close()

    e = editor("wide-margin", columns=32)
    text = "x" * (31 - len(e.prompt)) + "界Z"
    try:
        e.paste(text)
        e.assert_buffer(text)
        e.exchange(b"\x1b[D\x1b[D")
        assert (e.screen.y, e.screen.x) == (1, 0)
        e.exchange(b"\x1b[C")
        assert (e.screen.y, e.screen.x) == (1, 2)
        e.exchange(b"\x1b[3~")
        e.assert_buffer(text[:-1])
        e.exchange(b"\x7f")
        e.assert_buffer(text[:-2])
        results.append("wide-character-wrap-cursor-edit")
    finally: e.close()

    e = editor("editing", columns=32)
    text = "printf '%s\\n' 'abcdefghijklmno\npqrstuvwxyz'"
    try:
        e.paste(text)
        e.assert_buffer(text)
        e.exchange(b"\x1b[H" + b"\x1b[C" * 7 + b"\x1b[3~")
        text = text[:7] + text[8:]
        e.assert_buffer(text)
        e.exchange(b"X\x7f")
        e.assert_buffer(text)
        e.exchange(b"\x1b[F\x7f")
        text = text[:-1]
        e.assert_buffer(text)
        e.exchange(b"'\x01\x0b")  # End -> insert -> Home -> kill to end.
        e.assert_buffer("")
        results.append("wrapped-delete-backspace-home-end-kill")
        e.paste("echo history-one\necho history-two")
        e.exchange(b"\n")
        e.exchange(b"\x1b[A")
        assert "echo history-two" in e.screen.text()
        e.exchange(b"\x1b[B")
        assert not e.screen.text().endswith("history-two")
        results.append("multiline-history")
    finally: e.close()

    e = editor("unicode", columns=40)
    text = "echo 'café 世界 e\u0301'\necho '\tXYZ'"
    try:
        e.paste(text)
        e.assert_buffer(text)
        snapshot = e.screen.text()
        e.exchange(b"\x1b[H" + b"\x1bOC" * len(text) + b"\x1bOD" * len(text))
        assert e.screen.text() == snapshot
        assert (e.screen.y, e.screen.x) == (0, len(e.prompt))
        e.exchange(b"\x1b[F")
        e.exchange(b"\x1b[1;2D\x1b[1;2C\x1b[99~")
        assert e.screen.text() == snapshot
        results.append("utf8-tabs-ss3-modified-escape")
    finally: e.close()

    e = editor("viewport", columns=28, rows=6)
    text = "\n".join("echo row%02d" % i for i in range(30))
    try:
        e.paste(text)
        for _ in range(3):
            e.exchange(b"\x1b[H")
            assert "row00" in e.screen.text() and "row29" not in e.screen.text()
            e.exchange(b"\x1b[F")
            assert "row29" in e.screen.text() and "row00" not in e.screen.text()
        e.exchange(b"\x15")
        assert "row29" not in e.screen.text()
        results.append("paste-larger-than-screen")
    finally: e.close()

    e = editor("capacity")
    try:
        # Truncated comment is harmless. The over-capacity newline must not run.
        output = e.paste("#" + "x" * 66000 + "\necho SHOULD_NOT_EXECUTE\n")
        assert b"\x1b[?2004l" not in output
        marker = b"\x1b[?2004lCAPACITY_OK\r\n"
        output = e.exchange(b"\x01\x0bprintf 'CAPACITY_OK\\n'\n", wait_for=marker)
        assert marker in output, output[-1000:]
        assert b"SHOULD_NOT_EXECUTE\r\n" not in output
        results.append("paste-capacity-framing")
    finally: e.close()

    e = editor("crlf")
    try:
        e.paste("echo one\r\necho two\r\necho three")
        e.assert_buffer("echo one\necho two\necho three")
        e.exchange(b"\x1b[H" + b"\x1b[C" * len("echo one\n") + b"\x7f")
        e.assert_buffer("echo oneecho two\necho three")
        e.exchange(b"\x01\x0b")
        e.paste("echo split\necho marker")
        e.assert_buffer("echo split\necho marker")
        results.append("crlf-normalization-newline-backspace")
    finally: e.close()

    # Exact right edge and narrow windows exercise delayed-wrap corner cases.
    for columns in (20, 32, 80):
        e = editor("margin" + str(columns), columns=columns)
        try:
            text = "x" * (columns - len(e.prompt))
            e.paste(text)
            e.assert_buffer(text)
            assert (e.screen.y, e.screen.x) == (1, 0)
            e.exchange(b"\x1b[D")
            assert (e.screen.y, e.screen.x) == (0, columns - 1)
            e.exchange(b"\x1b[C")
            assert (e.screen.y, e.screen.x) == (1, 0)
            e.exchange(b"\x7f")
            e.assert_buffer(text[:-1])
            results.append("right-margin-" + str(columns))
        finally: e.close()

    e = editor("random-edits", columns=32)
    text = "echo alpha\necho beta\necho gamma"
    cursor = len(text)
    rng = random.Random(5821)
    try:
        e.paste(text)
        for _ in range(100):
            operation = rng.choice(("left", "right", "home", "end", "backspace", "delete", "insert"))
            if operation == "left": key = b"\x1b[D"; cursor = max(0, cursor - 1)
            elif operation == "right": key = b"\x1b[C"; cursor = min(len(text), cursor + 1)
            elif operation == "home": key = b"\x1b[H"; cursor = 0
            elif operation == "end": key = b"\x1b[F"; cursor = len(text)
            elif operation == "backspace":
                key = b"\x7f"
                if cursor: text = text[:cursor - 1] + text[cursor:]; cursor -= 1
            elif operation == "delete": key = b"\x1b[3~"; text = text[:cursor] + text[cursor + 1:]
            else:
                key = rng.choice((b"Q", b" ", b"7"))
                text = text[:cursor] + key.decode() + text[cursor:]; cursor += 1
            e.exchange(key)
            e.assert_buffer(text)
        results.append("100-mixed-edits-screen-invariant")
    finally: e.close()

    e = editor("completion")
    try:
        for name in ("candidate-one", "candidate-two"):
            (root / "completion" / name).write_text("")
        e.paste("echo first\ncat candidate-")
        e.exchange(b"\t")
        assert "candidate-one" in e.screen.text() and "candidate-two" in e.screen.text()
        snapshot = e.screen.text()
        e.exchange(b"\x1b[D" * 8 + b"\x1b[C" * 8)
        assert e.screen.text() == snapshot
        results.append("completion-list-origin-and-repeat")
    finally: e.close()
    return results


if __name__ == "__main__":
    import argparse
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--voish", default=str(Path(__file__).resolve().parents[1] / "voish"))
    args = ap.parse_args()
    base = "/tmp/opencode" if Path("/tmp/opencode").is_dir() else None
    with tempfile.TemporaryDirectory(prefix="voish-screen-", dir=base) as td:
        for result in checks(str(Path(args.voish).resolve()), Path(td)):
            print("PASS", result)
