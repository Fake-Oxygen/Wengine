#!/usr/bin/env python3
"""REPL PTY smoke: editing, history draft, ambiguous completion, queued input.

Runs `PhysicsSimApp` (REPL) on a real PTY — raw-mode editing only engages
on a TTY, so pipes cannot prove this — and asserts executed results:
  - arrows + Delete fix a wrong numeric argument (`ohm 19V` -> `R = 4`)
  - two commands in one write both run (no typeahead flush between reads)
  - Up/Up/Down/Down restores the in-progress draft (`R = 6`, not history)
  - ambiguous `s`/`si` Tab lists candidates; disambiguated `sim` runs
  - `exit` quits 0 and the isolated history file keeps every line in order

Headless/CI use: `python3 tests/cli/repl_pty_smoke.py --bin ./build/PhysicsSimApp`.
Isolated history via a temp XDG_CACHE_HOME, so CI never touches the user file.
"""

import argparse
import fcntl
import os
import pty
import select
import struct
import sys
import tempfile
import termios
import time

READ_CHUNK = 65536


def read_available(fd, timeout=3.0, settle=0.4):
    out = b""
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if r:
            try:
                chunk = os.read(fd, READ_CHUNK)
            except OSError:
                break
            if not chunk:
                break
            out += chunk
            end = time.time() + settle
        elif out:
            break
    return out


def wait_for(fd, needle: bytes, timeout=8.0):
    seen = b""
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if r:
            try:
                chunk = os.read(fd, READ_CHUNK)
            except OSError:
                break
            if not chunk:
                break
            seen += chunk
            if needle in seen:
                seen += read_available(fd, timeout=0.6)
                return seen
    return seen


def wait_exit(pid, fd, timeout=10.0):
    end = time.time() + timeout
    while time.time() < end:
        done, status = os.waitpid(pid, os.WNOHANG)
        if done:
            return os.waitstatus_to_exitcode(status)
        r, _, _ = select.select([fd], [], [], 0.2)
        if r:
            try:
                os.read(fd, READ_CHUNK)
            except OSError:
                pass
    return None


def fail(msg, seen):
    sys.stderr.write(f"FAIL: {msg}\n--- bytes seen ---\n{seen!r}\n")
    return 1


def run(binpath, tmp):
    env = dict(os.environ, XDG_CACHE_HOME=tmp, TERM="xterm")

    pid, fd = pty.fork()
    if pid == 0:
        try:
            fcntl.ioctl(1, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 100, 0, 0))
        except OSError:
            pass
        os.execve(binpath, [binpath], env)
        os._exit(127)

    def send(data: bytes):
        os.write(fd, data)

    def drain():
        read_available(fd, timeout=1.0, settle=0.25)

    try:
        seen = wait_for(fd, b"> ")
        if b"> " not in seen:
            return fail("no REPL prompt on boot", seen)

        # Arrow/Delete edit: `ohm 19V 3A` -> cursor onto '9', delete, insert '2'.
        send(b"ohm 19V 3A")
        drain()
        send(b"\x1b[D" * 5)
        drain()
        send(b"\x1b[3~")
        drain()
        send(b"2")
        drain()
        send(b"\x1b[C\x1b[C")
        drain()
        send(b"\n")
        seen = wait_for(fd, b"R = 4")
        if b"R = 4" not in seen:
            return fail("arrow/delete edit did not execute ohm 12V 3A (want R = 4)", seen)
        drain()

        # Queued typeahead: both lines in one write must survive the mode
        # restore/re-enter between reads (TCSANOW, never TCSAFLUSH).
        send(b"ohm 10V 2A\nohm 9V 3A\n")
        seen = wait_for(fd, b"R = 5")
        if b"R = 3" not in seen:
            seen += wait_for(fd, b"R = 3")
        if b"R = 5" not in seen or b"R = 3" not in seen or seen.find(b"R = 5") > seen.find(b"R = 3"):
            return fail("queued commands did not both run in order (want R = 5 then R = 3)", seen)
        drain()

        # Draft restore: type a draft, browse history, come back to it.
        send(b"ohm 30V 5A")
        drain()
        send(b"\x1b[A\x1b[A")
        drain()
        send(b"\x1bOB\x1bOB")
        drain()
        send(b"\n")
        seen = wait_for(fd, b"R = 6")
        if b"R = 6" not in seen:
            return fail("draft was not restored after history up/down (want R = 6)", seen)
        drain()

        # Ambiguous completion: `s` and `si` list candidates without
        # corrupting the buffer; `sim` + Tab completes with a space.
        send(b"s\t")
        seen = wait_for(fd, b"sig")
        if b"s0" not in seen or b"sim" not in seen or b"sig" not in seen:
            return fail("ambiguous 's' Tab did not list s0/sig/sim", seen)
        send(b"i")
        drain()
        send(b"\t")
        seen = wait_for(fd, b"sim")
        if b"sig" not in seen or b"sim" not in seen:
            return fail("ambiguous 'si' Tab did not list sig/sim", seen)
        send(b"m")
        drain()
        send(b"\t")
        drain()
        send(b"run --steps 3 --particles 1\n")
        seen = wait_for(fd, b"steps: 3")
        if b"steps: 3" not in seen:
            return fail("disambiguated `sim run` did not execute (want steps: 3)", seen)
        if b"particles: 1" not in seen:
            seen += wait_for(fd, b"particles: 1", timeout=3.0)
        if b"particles: 1" not in seen:
            return fail("`sim run` output missing particles line", seen)
        drain()

        send(b"exit\n")
        status = wait_exit(pid, fd, timeout=10.0)
        if status is None:
            return fail("REPL did not exit within bound after `exit`", b"")
        pid = -1
        if status != 0:
            return fail(f"exit status was {status}", b"")

        hist_path = os.path.join(tmp, "wengine", "history")
        if not os.path.exists(hist_path):
            return fail(f"history file missing: {hist_path}", b"")
        with open(hist_path, encoding="utf-8", errors="replace") as f:
            body = f.read()
        pos = -1
        for line in ("ohm 12V 3A", "ohm 10V 2A", "ohm 9V 3A", "ohm 30V 5A",
                     "sim run --steps 3 --particles 1"):
            idx = body.find(line, pos + 1) if pos >= 0 else body.find(line)
            if idx < 0:
                return fail(f"history file missing/out-of-order line {line!r}", body.encode())
            pos = idx
    finally:
        if pid != -1:
            try:
                os.kill(pid, 9)
            except OSError:
                pass
            try:
                os.waitpid(pid, 0)
            except OSError:
                pass
        try:
            os.close(fd)
        except OSError:
            pass

    print("repl_pty_smoke: OK")
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    args = ap.parse_args()

    with tempfile.TemporaryDirectory(prefix="wengine-repl-pty-") as tmp:
        return run(args.bin, tmp)


if __name__ == "__main__":
    sys.exit(main())
