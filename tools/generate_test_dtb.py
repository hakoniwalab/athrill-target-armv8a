#!/usr/bin/env python3
"""Generates test/interrupt/board.dtb: the interrupt test's board as a Devicetree.

    python3 tools/generate_test_dtb.py [--check]

BOARD below is the source: nodes as dictionaries, a property being a list of
cells or a tuple of strings. The addresses of the GIC and the timers' interrupts
are those of QEMU's `virt` machine, where the same program runs. No dtc is needed.
"""
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUTPUT = os.path.join(ROOT, "test", "interrupt", "board.dtb")
GIC = 1			# the phandle
SPI, PPI, LEVEL_HIGH, LEVEL_LOW = 0, 1, 4, 0xF08

BOARD = {
    "#address-cells": [2],
    "#size-cells": [2],
    "compatible": ("athrill,armv8a-test",),
    "interrupt-parent": [GIC],
    "cpus": {
        "#address-cells": [1],
        "#size-cells": [0],
        "cpu@0": {"device_type": ("cpu",), "compatible": ("arm,cortex-a72",), "reg": [0]},
    },
    "interrupt-controller@8000000": {
        "compatible": ("arm,gic-400",),
        "#interrupt-cells": [3],
        "interrupt-controller": [],
        "reg": [0, 0x08000000, 0, 0x1000, 0, 0x08010000, 0, 0x2000],
        "phandle": [GIC],
    },
    "serial@a100000": {		# a model of athrill-device; QEMU has nothing there
        "compatible": ("openhwgroup,shakti-uart-v1",),
        "reg": [0, 0x0A100000, 0, 0x1000],
        "interrupts": [SPI, 48, LEVEL_HIGH],
    },
    "timer": {		# secure physical, non-secure physical, virtual, hypervisor
        "compatible": ("arm,armv8-timer",),
        "interrupts": [PPI, 13, LEVEL_LOW, PPI, 14, LEVEL_LOW, PPI, 11, LEVEL_LOW, PPI, 10, LEVEL_LOW],
    },
}


def padded(data):
    return data + b"\0" * (-len(data) % 4)


def node(name, content, names):
    out = struct.pack(">I", 1) + padded(name.encode() + b"\0")
    for key, value in content.items():
        if isinstance(value, dict):
            continue
        if isinstance(value, tuple):
            data = b"".join(text.encode() + b"\0" for text in value)
        else:
            data = struct.pack(">%dI" % len(value), *value)
        if key not in names:
            names[key] = sum(len(n) + 1 for n in names)
        out += struct.pack(">III", 3, len(data), names[key]) + padded(data)
    for key, value in content.items():
        if isinstance(value, dict):
            out += node(key, value, names)
    return out + struct.pack(">I", 2)


def blob(root):
    names = {}
    structure = node("", root, names) + struct.pack(">I", 9)
    strings = b"".join(name.encode() + b"\0" for name in names)
    reserved = b"\0" * 16
    at = 40 + len(reserved)
    total = at + len(structure) + len(strings)
    return struct.pack(">10I", 0xD00DFEED, total, at, at + len(structure), 40, 17, 16, 0,
                       len(strings), len(structure)) + reserved + structure + strings


def main():
    data = blob(BOARD)
    if "--check" in sys.argv[1:]:
        if open(OUTPUT, "rb").read() != data:
            sys.exit("%s is not what the generator makes" % OUTPUT)
        return
    with open(OUTPUT, "wb") as f:
        f.write(data)


if __name__ == "__main__":
    main()
