"""Values that a snapshot must not bring in, as they would read outside of a table or never end: each is refused.

    broken.py <athrill3>
"""
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import types

from run import REGISTERS, Program

SGI = 4 + 16		# the first interrupt of core 0 in the GIC's part, behind the two interfaces' registers
EL = REGISTERS - 215 * 8 - 8 - 11
PMSELR = REGISTERS - 215 * 8 + 144 * 8		# A64_SYSREG_PMSELR_EL0
ISAR = REGISTERS - 215 * 8 + 80 * 8		# ID_AA64ISAR0_EL1 and ID_AA64ISAR1_EL1
MONITOR = REGISTERS + 16 + 7


def sgi(*, pending, line, edge, sources):
    return struct.pack("<8B", 1, pending, 0, line, edge, 0x80, 0, sources)


# Part, place, bytes, the reason or None: it is taken
CASES = (
    ("interrupts", SGI, sgi(pending=1, line=0, edge=1, sources=0), "a pending SGI without a sender"),
    ("interrupts", SGI, sgi(pending=0, line=1, edge=0, sources=0), "a pending SGI without a sender"),
    ("interrupts", SGI, sgi(pending=1, line=0, edge=1, sources=1), None),
    ("cpu", EL, b"\3", "el"),
    ("cpu", PMSELR, struct.pack("<Q", 31), None),
    ("cpu", PMSELR, struct.pack("<Q", 0x10000), "invalid event counter"),
    ("cpu", MONITOR, struct.pack("<BQIQ", 1, 0, 3, 2 ** 64 - 1), "invalid exclusive access"),
    ("cpu", MONITOR, struct.pack("<BQIQ", 1, 0, 32, 2 ** 64 - 1), "size"),
    ("cpu", MONITOR, struct.pack("<BQIQ", 1, 0, 8, 2 ** 64 - 8), "invalid exclusive access"),
)


def change(snapshot, kind, place, data):
    path = snapshot / "snapshot.json"
    text = path.read_text()
    part = next(part for part in json.loads(text)["machines"][0]["parts"] if part["kind"] == kind)
    file = snapshot / part["file"]
    content = bytearray(file.read_bytes())
    content[place:place + len(data)] = data
    file.write_bytes(content)
    if text.count(part["sha256"]) != 1:
        raise SystemExit("two parts are the same")
    path.write_text(text.replace(part["sha256"], hashlib.sha256(content).hexdigest()))


def test_isar(options, work):
    # Keep the test's GIC and timer, with a Cortex-A76 in place of the Cortex-A72.
    options.cores = 1
    program = Program(options, work)
    board = program.directory / "board.dtb"
    a76 = work / "a76.dtb"
    a76.write_bytes(board.read_bytes().replace(b"arm,cortex-a72", b"arm,cortex-a76"))
    settings = work / "device.txt"
    settings.write_text(settings.read_text().replace(str(board), str(a76)))
    original = work / "a76"
    program.run(101, [(100, original)], "a76.txt")
    for isar0, isar1, newer in (
        (0x210000, 0x100000, False),
        (0x010000, 0, False),
        (0x310000, 0x100000, True),
        (0x210000, 0x200000, True),
        (0x020000, 0, True),		# a higher CRC32 field in a smaller register value
        (0, 1 << 60, True),
    ):
        saved = work / "saved"
        restored = work / "restored"
        shutil.rmtree(saved, ignore_errors=True)
        shutil.rmtree(restored, ignore_errors=True)
        shutil.copytree(original, saved)
        values = struct.pack("<QQ", isar0, isar1)
        change(saved, "cpu", ISAR, values)
        try:
            program.run(201, [(200, restored)], "rest.txt", saved, timeout=20)
        except SystemExit as error:
            if newer and str(error).count("requires a newer Athrill") == 1:
                continue
            raise
        if newer:
            raise SystemExit(f"accepted newer ISAR values {values.hex()}")
        manifest = json.loads((restored / "snapshot.json").read_text())
        part = next(part for part in manifest["machines"][0]["parts"] if part["kind"] == "cpu")
        if (restored / part["file"]).read_bytes()[ISAR:ISAR + 16] != values:
            raise SystemExit(f"changed restored ISAR values {values.hex()}")


def main():
    options = types.SimpleNamespace(athrill3=Path(sys.argv[1]).resolve(), program="snapshot", image="guest", jit="off",
                                    cores=4, delay=1)
    failed = 0
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        program = Program(options, work)
        program.run(101, [(100, work / "whole")], "whole.txt")
        for kind, place, data, reason in CASES:
            shutil.rmtree(work / "broken", ignore_errors=True)
            shutil.copytree(work / "whole", work / "broken")
            change(work / "broken", kind, place, data)
            try:
                program.run(200, [], "rest.txt", work / "broken", timeout=20)
                result = None
            except subprocess.TimeoutExpired:
                result = "it does not end"
            except SystemExit as error:
                result = str(error)
            good = result is None if reason is None else reason in (result or "")
            failed += not good
            print(f"{'ok' if good else 'FAILED'}: {kind} at {place}, {data.hex()}: {result or 'taken'}")
        test_isar(options, work)
    raise SystemExit(1 if failed else 0)


if __name__ == "__main__":
    main()
