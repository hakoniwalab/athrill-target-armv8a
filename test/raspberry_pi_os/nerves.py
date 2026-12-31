#!/usr/bin/env python3
"""Boot an unmodified 'mix nerves.new hello_nerves' image and exercise its serial IEx.

python3 test/raspberry_pi_os/nerves.py rpi0_2 ../hello_nerves/rpi0_2.img
python3 test/raspberry_pi_os/nerves.py rpi4 ../hello_nerves/rpi4.img
python3 test/raspberry_pi_os/nerves.py rpi5 ../hello_nerves/rpi5.img

SPDX-License-Identifier: MIT
"""
import argparse
import errno
import os
from pathlib import Path
import pty
import re
import select
import signal
import subprocess
import sys
import tempfile
import time
import tty

BOOT = Path(__file__).resolve().parents[2] / "tools" / "raspberry_pi_os" / "boot.py"
TARGETS = {
    "rpi0_2": ("zero2w", "Raspberry Pi Zero 2 W"),
    "rpi4": ("pi4", "Raspberry Pi 4 Model B"),
    "rpi5": ("pi5", "Raspberry Pi 5"),
}
ANSI = re.compile(rb"\x1b(?:\[[0-?]*[ -/]*[@-~]|[78])")


def read_until(fd, marker, timeout):
    deadline = time.monotonic() + timeout
    data = bytearray()
    while marker not in data:
        left = deadline - time.monotonic()
        if left <= 0 or not select.select([fd], [], [], left)[0]:
            raise TimeoutError(f"waiting for {marker!r}: {data[-500:]!r}")
        try:
            block = os.read(fd, 4096)
        except OSError as error:
            if error.errno != errno.EIO:  # On Linux, the other end of the PTY closed.
                raise
            block = b""
        if not block:
            raise RuntimeError(f"console closed before {marker!r}: {data[-500:]!r}")
        data.extend(block)
    return ANSI.sub(b"", data).replace(b"\r", b"").decode(errors="replace")


def check(fd, target, model):
    start = time.monotonic()
    print(f"Waiting for IEx on {target}...", flush=True)
    print(read_until(fd, b"iex(1)> ", 600).rstrip(), flush=True)
    print(f"{target}: first prompt after {time.monotonic() - start:.1f} s")
    checks = [
        ("6 * 7", "42"),
        ("HelloNerves.hello()", ":world"),
        ("List.keymember?(Application.started_applications(), :hello_nerves, 0)", "true"),
        ('Nerves.Runtime.KV.get_active("nerves_fw_platform")', f'"{target}"'),
        ('File.read!("/proc/device-tree/model") |> String.trim_trailing(<<0>>)', f'"{model}"'),
    ]
    for index, (expression, expected) in enumerate(checks, 2):
        os.write(fd, expression.encode() + b"\r")
        output = read_until(fd, f"iex({index})> ".encode(), 60)
        if expected not in output.splitlines():
            raise RuntimeError(f"{expression}: expected {expected}, got {output!r}")
        print(f"{expression} => {expected}", flush=True)
    os.write(fd, b"poweroff\r")
    print(read_until(fd, b"[boot.py] the system is off", 120).rstrip())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=TARGETS)
    parser.add_argument("image")
    parser.add_argument("--athrill", help="path to the athrill3 executable")
    args = parser.parse_args()
    board, model = TARGETS[args.target]
    with tempfile.TemporaryDirectory() as work:
        command = [sys.executable, "-B", str(BOOT), "--nerves", "--board", board, "--dir", work, "--size", "1", args.image]
        if args.athrill:
            command.extend(["--athrill", args.athrill])
        # Athrill flushes a prompt without a newline only on a terminal.
        master, slave = pty.openpty()
        with os.fdopen(master, "rb+", buffering=0) as console, os.fdopen(slave, "rb+", buffering=0) as terminal:
            tty.setraw(terminal.fileno())
            with subprocess.Popen(command, stdin=terminal, stdout=terminal, start_new_session=True) as process:
                terminal.close()
                try:
                    check(console.fileno(), args.target, model)
                    if process.wait(timeout=15):
                        raise RuntimeError(f"boot.py exited with status {process.returncode}")
                finally:
                    if process.poll() is None:
                        os.killpg(process.pid, signal.SIGKILL)


if __name__ == "__main__":
    main()
