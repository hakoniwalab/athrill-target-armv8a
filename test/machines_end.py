#!/usr/bin/env python3
"""The end of one of several machines: python3 test/machines_end.py <athrill3> <lockstep_device.so>

- A machine ends before another with which it shares a device: the other runs on.
- A machine whose board is wrong: athrill3 tells which one and ends by itself. So no exit() in a machine,
  which would end a whole program that runs machines.
"""
import pathlib
import subprocess
import sys
import tempfile

TEST = pathlib.Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(TEST.parent / "tools"))
import generate_test_dtb as dtb  # noqa: E402

CLOCKS = 1_000_000


class Machines:
    def __init__(self, athrill, directory):
        self.athrill = athrill
        self.directory = directory
        self.files = 0

    def file(self, content):
        self.files += 1
        path = self.directory / f"file-{self.files}"
        path.write_bytes(content if isinstance(content, bytes) else content.encode())
        return path

    def machine(self, configuration, clocks=CLOCKS):
        hello = TEST / "hello"
        return ["--machine", "-c1", "-m", str(hello / "memory.txt"), "-d", str(self.file(configuration)),
                "-t", str(clocks), "--console-log", str(self.file("")), "--log", str(self.file("")),
                str(hello / "hello.elf")]

    def run(self, *machines):
        words = [word for machine in machines for word in machine]
        return subprocess.run([self.athrill, *words], cwd=self.directory, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True, errors="replace", timeout=30)


def board(**changes):
    """The board of test/uart without the UART, with other nodes; a node that is None is left out."""
    content = {**dtb.BOARDS["interrupt"], **{name.replace("_", "-"): node for name, node in changes.items()}}
    return dtb.blob({name: node for name, node in content.items() if node is not None})


def main():
    athrill, device = (pathlib.Path(path).resolve() for path in sys.argv[1:3])
    failures = 0

    def check(name, passed, result):
        nonlocal failures
        print(f"{'PASS' if passed else 'FAIL'} {name}")
        if not passed:
            print(f"  status {result.returncode}: {result.stdout[-600:]!r}")
            failures += 1

    with tempfile.TemporaryDirectory() as directory:
        machines = Machines(athrill, pathlib.Path(directory))

        def tree(content):
            return f"DEVICE_CONFIG_DEVICE_TREE {machines.file(content)}\n"

        shared = tree(board(world={"compatible": ("test,lockstep",)}))
        shared += f"DEVICE_CONFIG_DEVICE_PLUGIN_0 test%2Clockstep={device}\n"
        for first, second in ((1, 3), (3, 1)):
            result = machines.run(machines.machine(shared, first * CLOCKS), machines.machine(shared, second * CLOCKS))
            check(f"{first} and {second} million clocks with a shared device", result.returncode == 0, result)

        good = board()
        controller = next(name for name in dtb.BOARDS["interrupt"] if name.startswith("interrupt-controller"))
        small = {**dtb.INTERRUPT_CONTROLLER, "reg": [0, 0x08000000, 0, 0x100, 0, 0x08010000, 0, 0x2000]}
        spi = {**dtb.TIMER, "interrupts": [dtb.SPI, *dtb.TIMER["interrupts"][1:3]] * 4}
        wrong = {
            "no such board file": ("DEVICE_CONFIG_DEVICE_TREE nothing.dtb\n", "could not be built"),
            "a board without a timer": (tree(board(timer=None)), "arm,armv8-timer"),
            "a GIC with too few registers": (tree(dtb.blob({**dtb.BOARDS["interrupt"], controller: small})), "GIC"),
            "a timer without PPIs": (tree(board(timer=spi)), "PPI"),
        }
        for name, (configuration, reason) in wrong.items():
            result = machines.run(machines.machine(tree(good)), machines.machine(configuration))
            check(name, result.returncode == 1 and reason in result.stdout
                  and "machine group 1: initialization failed" in result.stdout, result)
    print(f"{failures} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
