#!/usr/bin/env python3
"""Several machines in one process: python3 test/machines.py <athrill3> [--jit]

Each test program runs in a machine of its own, twice, all at the same time
(athrill3 --machine ... --machine ...). Every console has to be what the
program writes alone: what QEMU wrote (test/<program>/<program>.expected).
With --jit every second machine has the JIT.
"""
import pathlib
import subprocess
import sys
import tempfile

TEST = pathlib.Path(__file__).resolve().parent
# program: cores, clocks (test/run.sh)
PROGRAMS = {
    "hello": (1, 100_000_000), "insn": (1, 100_000_000), "fpsimd": (1, 700_000_000),
    "exception": (1, 700_000_000), "mmu": (1, 700_000_000), "interrupt": (1, 700_000_000),
    "tasks": (1, 100_000_000), "uart": (1, 100_000_000), "gpio": (1, 100_000_000), "smp": (4, 100_000_000),
}


def configuration(program, work, jit):
    """The program's device.txt, with the files it names from any directory."""
    source = TEST / program
    lines = []
    if (source / "device.txt").exists():
        for line in (source / "device.txt").read_text().splitlines():
            words = line.split()
            if len(words) == 2 and words[1] in ("board.dtb", "lines.txt"):
                file = source / words[1]
                line = f"{words[0]} {file if file.exists() else TEST / 'interrupt' / words[1]}"
            lines.append(line)
    if jit:
        lines += ["DEVICE_CONFIG_ARMV8A_JIT 1", "DEVICE_CONFIG_ARMV8A_JIT_THRESHOLD 0"]
    path = work / "device.txt"
    path.write_text("".join(line + "\n" for line in lines))
    return path


def expected(text):
    """Without the lines that depend on the time, up to the program's end (test/run.sh)"""
    lines = []
    for line in text.splitlines():
        if not line.startswith("# "):
            lines.append(line)
        if line == "end":
            break
    return lines


def main():
    athrill = pathlib.Path(sys.argv[1]).resolve()
    jit = "--jit" in sys.argv[2:]
    with tempfile.TemporaryDirectory() as directory:
        machines = []
        command = [str(athrill)]
        for turn in range(2):
            for program, (cores, clocks) in PROGRAMS.items():
                work = pathlib.Path(directory) / f"{program}-{turn}"
                work.mkdir()
                with_jit = jit and len(machines) % 2 == 1
                command += ["--machine", f"-c{cores}", "-m", str(TEST / program / "memory.txt"),
                            "-d", str(configuration(program, work, with_jit)), "-t", str(clocks),
                            "--console-log", str(work / "console"), "--log", str(work / "log"),
                            str(TEST / program / f"{program}.elf")]
                machines.append((program, work, with_jit))
        result = subprocess.run(command, cwd=directory, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                                text=True, errors="replace", timeout=110)
        failures = 0
        if result.returncode != 0:
            print(result.stderr[-2000:])
            print(f"exit status {result.returncode}")
            failures += 1
        for number, (program, work, with_jit) in enumerate(machines):
            console = work / "console"
            lines = expected(console.read_text(errors="replace")) if console.exists() else []
            if lines != expected((TEST / program / f"{program}.expected").read_text()):
                print(f"machine {number}: {program}: differs from QEMU")
                failures += 1
            if with_jit != ("INFO: JIT: " in (work / "log").read_text(errors="replace")):
                print(f"machine {number}: {program}: {'the JIT did not run' if with_jit else 'it ran with the JIT'}")
                failures += 1
    print(f"{len(machines)} machines in one process, {failures} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
