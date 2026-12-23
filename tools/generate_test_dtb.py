#!/usr/bin/env python3
"""Generates the Devicetrees of the tests' boards:

    python3 tools/generate_test_dtb.py [--check]
        test/interrupt/board.dtb and test/uart/board.dtb
    python3 tools/generate_test_dtb.py --linux <size of rootfs.cpio> <output>
        the board of test/linux, which says where the root file system is;
        --linux-smp: the same with four cores

The boards below are the source: nodes as dictionaries, a property being a list
of cells or a tuple of strings. The addresses and interrupts are those of QEMU's
`virt` machine, where the same programs run. No dtc is needed.
"""
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GIC, CLOCK, GPIO, LIGHT_SENSORS, PWM, BODY = 1, 2, 3, 4, 5, 6	# the phandles
SPI, PPI, LEVEL_HIGH, LEVEL_LOW = 0, 1, 4, 0xF08

CPUS = {
    "#address-cells": [1],
    "#size-cells": [0],
    "cpu@0": {"device_type": ("cpu",), "compatible": ("arm,cortex-a72",), "reg": [0]},
}
RELEASE = 0x400000D8		# test/linux/boot.S: where the cores look for their start, as on the Raspberry Pi 4
FOUR_CPUS = {
    "#address-cells": [1],
    "#size-cells": [0],
    **{"cpu@%d" % i: {"device_type": ("cpu",), "compatible": ("arm,cortex-a72",), "reg": [i],
                      "enable-method": ("spin-table",), "cpu-release-addr": [0, RELEASE + 8 * i]} for i in range(4)},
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


UART_BAUD_CLOCK = {**UART_CLOCK, "clock-frequency": [48000000]}


def raspi4_board():
    """The parts of a Raspberry Pi 4 that are there so far, by their physical addresses (BCM2711)."""
    return {
        "#address-cells": [2],
        "#size-cells": [2],
        "compatible": ("raspberrypi,4-model-b", "brcm,bcm2711"),
        "athrill,structural": [],
        "interrupt-parent": [GIC],
        "cpus": CPUS,
        "interrupt-controller@ff841000": {
            **INTERRUPT_CONTROLLER,
            "reg": [0, 0xFF841000, 0, 0x1000, 0, 0xFF842000, 0, 0x2000],
        },
        "cprman@fe101000": {		# the clocks, as the firmware leaves them
            "compatible": ("athrill,register-block", "brcm,bcm2711-cprman"),
            "reg": [0, 0xFE101000, 0, 0xA0, 0, 0xFE1010A8, 0, 0x1F58],	# the PWM has its own clock
            "athrill,reset-values": CPRMAN_VALUES,
            "athrill,read-set": [0x114, 0x1F00],		# LOCK: the PLLs run
            "athrill,read-clear": [0x008, 0xFF000000, 0x0F0, 0xFF000000],	# the password
            "athrill,read-follow": [0x008, 0x008, 0x10, 3, 0x0F0, 0x0F0, 0x10, 3],	# BUSY is ENAB
        },
        "gpio@fe200000": {
            "compatible": ("brcm,bcm2711-gpio",),
            "reg": [0, 0xFE200000, 0, 0xF4],
            "gpio-controller": [],
            "#gpio-cells": [2],
            "phandle": [GPIO],
            # The PWM's outputs: ALT0 of the pins 12 and 13, and ALT5 of 18 and 19
            "athrill,alternate-gpios": [PWM, 0, 0, PWM, 1, 0, PWM, 0, 0, PWM, 1, 0],
            "athrill,alternate-pins": [12, 4, 13, 4, 18, 2, 19, 2],
        },
        "pwm@fe20c000": {
            "compatible": ("brcm,bcm2835-pwm",),
            "reg": [0, 0xFE20C000, 0, 0x28, 0, 0xFE1010A0, 0, 0x8],
            "athrill,clock-sources": [1, 54000000, 6, 750000000],	# the oscillator and PLLD_PER
            "gpio-controller": [],
            "#gpio-cells": [2],
            "phandle": [PWM],
        },
        # In the place of the Raspberry Pi 4's own Ethernet, which is not there
        "ethernet@fd580000": {
            "compatible": ("virtio,mmio",),
            "reg": [0, 0xFD580000, 0, 0x200],
            "interrupts": [SPI, 157, LEVEL_HIGH],
        },
        "spi@fe204000": {
            "compatible": ("brcm,bcm2835-spi",),
            "reg": [0, 0xFE204000, 0, 0x200],
            "interrupts": [SPI, 118, LEVEL_HIGH],
            "#address-cells": [1],
            "#size-cells": [0],
            "cs-gpios": [GPIO, 8, 1],
            "adc@0": {
                "compatible": ("microchip,mcp3204",),
                "reg": [0],
                "spi-max-frequency": [1000000],
                "athrill,vref-microvolt": [3300000],
                "value-source": [LIGHT_SENSORS],
            },
        },
        "i2c@fe804000": {		# the pulses to the Raspberry Pi Mouse's motors, left and right
            "compatible": ("brcm,bcm2835-i2c",),
            "reg": [0, 0xFE804000, 0, 0x1000],
            "interrupts": [SPI, 117, LEVEL_HIGH],
            "clock-frequency": [100000],
            "#address-cells": [1],
            "#size-cells": [0],
            "counter@10": {
                "compatible": ("athrill,raspimouse-pulse-counter",),
                "reg": [0x10],
                "pulse-gpios": [GPIO, 12, 0],
            },
            "counter@11": {
                "compatible": ("athrill,raspimouse-pulse-counter",),
                "reg": [0x11],
                "pulse-gpios": [GPIO, 13, 0],
            },
        },
        # The Raspberry Pi Mouse's distance sensors: left, left front, right front, right
        "light-sensors": {
            "compatible": ("athrill,raspimouse-light-sensors",),
            "led-gpios": [GPIO, 4, 0, GPIO, 17, 0, GPIO, 27, 0, GPIO, 22, 0],
            "athrill,ambient-microvolt": [100000, 110000, 120000, 130000],
            "athrill,reflection-microvolt": [400000, 800000, 1200000, 1600000],
            "phandle": [LIGHT_SENSORS],
        },
        "aux@fe215000": {		# which of the mini UART and the SPI 1 and 2 are on: none
            "compatible": ("athrill,register-block", "brcm,bcm2835-aux"),
            "reg": [0, 0xFE215000, 0, 0x8],
        },
        "clock": UART_BAUD_CLOCK,
        "serial@fe201000": {
            **PL011,
            "reg": [0, 0xFE201000, 0, 0x200],
            "interrupts": [SPI, 121, LEVEL_HIGH],
            "arm,primecell-periphid": [0x00341011],
        },
        "timer": TIMER,
    }


# PLLD is 54 MHz * (55 + 0x8E38E / 2^20) = 3000 MHz. Divided by 6 it is the
# VPU's clock of 500 MHz, and by 4 and then by 15.625 the UART's of 48 MHz.
CPRMAN_VALUES = [
    0x008, 0x00000056,	# VPUCTL: on, from PLLD_CORE
    0x00C, 0x00001000,	# VPUDIV: 1
    0x0F0, 0x00000216,	# UARTCTL: on, from PLLD_PER, with a fraction
    0x0F4, 0x0000FA00,	# UARTDIV: 15.625
    0x1140, 0x00021037,	# PLLD_CTRL: runs, 54 MHz / 1 * 55
    0x1240, 0x0008E38E,	# PLLD_FRAC
    0x1440, 6,		# PLLD_CORE
    0x1540, 4,		# PLLD_PER
]


def gpio_board():
    """GPIO and the UART of a Raspberry Pi 3, which QEMU has. The GIC is there because Athrill needs one."""
    return board("athrill,armv8a-test", {
        "clock": UART_CLOCK,
        "gpio@3f200000": {
            "compatible": ("brcm,bcm2835-gpio",),
            "reg": [0, 0x3F200000, 0, 0xB4],
            "gpio-controller": [],
            "#gpio-cells": [2],
        },
        "serial@3f201000": {**PL011, "reg": [0, 0x3F201000, 0, 0x1000]},
    })


def raspimouse_board():
    """The Raspberry Pi 4 in the mouse's body, which moves and sees in a world (a plugin of athrill-device)."""
    devices = raspi4_board()
    sensors = {**devices["light-sensors"], "athrill,ambient-microvolt": [0, 0, 0, 0], "value-source": [BODY]}
    del sensors["athrill,reflection-microvolt"]
    return {
        **devices,
        "light-sensors": sensors,
        "body": {
            "compatible": ("athrill,raspimouse-body",),
            "step-gpios": [GPIO, 12, 0, GPIO, 13, 0],	# left, right
            "dir-gpios": [GPIO, 16, 0, GPIO, 6, 0],
            "enable-gpios": [GPIO, 5, 0],
            "athrill,forward-levels": [0, 1],
            "athrill,steps-per-turn": [400],
            # Not a measured curve: from the whole range of the A/D converter at 1 cm down to 0 at 60 cm
            "athrill,reflection-distance-micrometer": [10000, 600000],
            "athrill,reflection-microvolt": [3300000, 0],
            "phandle": [BODY],
        },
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


def blob(root, reserve=None):
    """reserve: the start and the size of memory that the kernel leaves alone"""
    names = {}
    structure = node("", root, names) + struct.pack(">I", 9)
    strings = b"".join(name.encode() + b"\0" for name in names)
    reserved = (struct.pack(">QQ", *reserve) if reserve else b"") + b"\0" * 16
    at = 40 + len(reserved)
    total = at + len(structure) + len(strings)
    return struct.pack(">10I", 0xD00DFEED, total, at, at + len(structure), 40, 17, 16, 0,
                       len(strings), len(structure)) + reserved + structure + strings


def main():
    if sys.argv[1:2] == ["--linux"]:
        with open(sys.argv[3], "wb") as f:
            f.write(blob(linux_board(int(sys.argv[2]))))
        return
    if sys.argv[1:2] == ["--linux-smp"]:
        with open(sys.argv[3], "wb") as f:
            f.write(blob({**linux_board(int(sys.argv[2])), "cpus": FOUR_CPUS}, (0x40000000, 0x1000)))
        return
    for name, content in {**BOARDS, "gpio": gpio_board(), "raspi4": raspi4_board(), "raspimouse": raspimouse_board()}.items():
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
