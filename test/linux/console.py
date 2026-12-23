#!/usr/bin/env python3
"""Runs a machine whose console is its standard input and output, and types
the lines of a file, each when the prompt is there:

    console.py <prompt> <lines> <output> <limit in seconds> [--end <line>] <program> [argument ...]

The output is everything the machine wrote. The machine is stopped at the
prompt after the last line, or with --end after that line. The result is 1 if a prompt did not come in time or the kernel
panicked.
"""
import os
import select
import subprocess
import sys
import time


def main():
    prompt = sys.argv[1].encode()
    lines = open(sys.argv[2], "rb").read().splitlines()
    limit = time.monotonic() + float(sys.argv[4])
    arguments = sys.argv[5:]
    end = None
    if arguments[0] == "--end":
        end = b"\n" + arguments[1].encode() + b"\n"
        arguments = arguments[2:]
    machine = subprocess.Popen(arguments, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
    seen = b""
    start = 0
    failure = None
    with open(sys.argv[3], "wb") as output:
        while True:
            if end and seen.replace(b"\r", b"").endswith(end):
                break
            # The shell echoes a line behind the prompt, so only a prompt at the end is waiting.
            if seen[start:].endswith(b"\n" + prompt):
                if not lines:
                    failure = "a prompt too many" if end else None
                    break
                start = len(seen)
                machine.stdin.write(lines.pop(0) + b"\n")
            if b"end Kernel panic" in seen[start:]:
                failure = "the kernel panicked"
                break
            ready, _, _ = select.select([machine.stdout], [], [], max(0.0, limit - time.monotonic()))
            data = os.read(machine.stdout.fileno(), 65536) if ready else b""
            if not data:
                failure = "the machine ended" if ready else "no prompt in time"
                break
            seen += data
            output.write(data)
    machine.kill()
    machine.wait()
    if failure:
        sys.exit("%s, %d lines left; the end of the output:\n%s"
                 % (failure, len(lines), seen[-2000:].decode("utf-8", "replace")))


if __name__ == "__main__":
    main()
