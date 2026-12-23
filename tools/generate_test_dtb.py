#!/usr/bin/env python3
"""Generates the Devicetrees of the tests' boards:

    python3 tools/generate_test_dtb.py [--check]
        test/interrupt/board.dtb and test/uart/board.dtb
    python3 tools/generate_test_dtb.py --linux <size of rootfs.cpio> <output>
        the board of test/linux, which says where the root file system is

The boards below are the source: nodes as dictionaries, a property being a list
of cells or a tuple of strings. The addresses and interrupts are those of QEMU's
`virt` machine, where the same programs run. No dtc is needed.
"""
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GIC, CLOCK = 1, 2	# the phandles
SPI, PPI, LEVEL_HIGH, LEVEL_LOW = 0, 1, 4, 0xF08

CPUS = {
    "#address-cells": [1],
    "#size-cells": [0],
    "cpu@0": {"device_type": ("cpu",), "compatible": ("arm,cortex-a72",), "reg": [0]},
}
INTERRUPT_CONTROLLER = {
    "compatible": ("arm,gic-400",),
    "#interrupt-cells": [3],
    "interrupt-controller": [],
    "reg": [0, 0x08000000, 0, 0x1000, 0, 0x08010000, 0, 0x2000],
    "phandle": [GIC],
}
TIMER = {		# secure physical, non-secure physical, virtual, hypervisor
    "compatible": ("arm,armv8-timer",),
    "interrupts": [PPI, 13, LEVEL_LOW, PPI, 14, LEVEL_LOW, PPI, 11, LEVEL_LOW, PPI, 10, LEVEL_LOW],
}
UART_CLOCK = {
    "compatible": ("fixed-clock",),
    "#clock-cells": [0],
    "clock-frequency": [24000000],
    "phandle": [CLOCK],
}
PL011 = {
    "compatible": ("arm,pl011", "arm,primecell"),
    "reg": [0, 0x09000000, 0, 0x1000],
    "interrupts": [SPI, 1, LEVEL_HIGH],
    "clocks": [CLOCK, CLOCK],
    "clock-names": ("uartclk", "apb_pclk"),
    "arm,primecell-periphid": [0x00141011],		# QEMU's revision; the Raspberry Pi 4 has 0x00341011
}


def board(compatible, devices):
    return {
        "#address-cells": [2],
        "#size-cells": [2],
        "compatible": (compatible,),
        "interrupt-parent": [GIC],
        "cpus": CPUS,
        "interrupt-controller@8000000": INTERRUPT_CONTROLLER,
        **devices,
        "timer": TIMER,
    }


BOARDS = {
    "interrupt": board("athrill,armv8a-test", {
        "serial@a100000": {		# a model of athrill-device; QEMU has nothing there
            "compatible": ("openhwgroup,shakti-uart-v1",),
            "reg": [0, 0x0A100000, 0, 0x1000],
            "interrupts": [SPI, 48, LEVEL_HIGH],
        },
    }),
    "uart": board("athrill,armv8a-test", {"clock": UART_CLOCK, "pl011@9000000": PL011}),
}


def linux_board(rootfs_size):
    start = 0x48000000
    return board("linux,dummy-virt", {
        "model": ("Athrill, as QEMU's virt",),
        "memory@40000000": {"device_type": ("memory",), "reg": [0, 0x40000000, 0, 0x10000000]},
        "chosen": {
            "bootargs": ("console=ttyAMA0 earlycon=pl011,0x09000000 rdinit=/init initramfs_async=0",),
            "stdout-path": ("/pl011@9000000",),
            "linux,initrd-start": [0, start],
            "linux,initrd-end": [0, start + rootfs_size],
        },
        "clock": UART_CLOCK,
        "pl011@9000000": PL011,
    })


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
    if sys.argv[1:2] == ["--linux"]:
        with open(sys.argv[3], "wb") as f:
            f.write(blob(linux_board(int(sys.argv[2]))))
        return
    for name, content in BOARDS.items():
        path = os.path.join(ROOT, "test", name, "board.dtb")
        data = blob(content)
        if "--check" in sys.argv[1:]:
            if open(path, "rb").read() != data:
                sys.exit("%s is not what the generator makes" % path)
            continue
        with open(path, "wb") as f:
            f.write(data)


if __name__ == "__main__":
    main()
