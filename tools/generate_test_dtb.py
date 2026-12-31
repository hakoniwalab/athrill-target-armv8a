#!/usr/bin/env python3
"""Generates the Devicetrees of the tests' boards:

    python3 tools/generate_test_dtb.py [--check]
        the test boards, including test/psci/board.dtb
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
GIC, CLOCK, GPIO, LIGHT_SENSORS, PWM, BODY, LOCAL_INTERRUPTS, DMA, USB, RP1, RP1_GPIO, RP1_DMA, RP1_PWM, RADIO_GPIO = range(1, 15)	# the phandles
EMMC_CLOCK = 10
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
    "psci": board("athrill,armv8a-test", {
        "clock": UART_CLOCK, "pl011@9000000": PL011,
        "psci": {"compatible": ("arm,psci-1.0", "arm,psci-0.2"), "method": ("smc",)},
    }),
    "snapshot": board("athrill,armv8a-test", {}),		# the cores alone, with the GIC and the timers
    "snapshot_bus": board("athrill,armv8a-test", {		# the console's UART on a bus between machines
        "clock": UART_CLOCK, "pl011@9000000": {**PL011, "athrill,bus": ("line",)}}),
    "snapshot_bus_ethernet": board("athrill,armv8a-test", {
        "ethernet@a000000": {
            "compatible": ("virtio,mmio",), "reg": [0, 0x0A000000, 0, 0x200], "interrupts": [SPI, 16, LEVEL_HIGH],
            "athrill,bus": ("line",)}}),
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


def raspi4_system_board():
    """The Raspberry Pi 4 for an unmodified Raspberry Pi OS: with the firmware, the SD card and its Ethernet chip on the SPI."""
    devices = raspi4_board()
    for name in ("ethernet@fd580000", "light-sensors"):		# of the tests with a kernel of their own
        del devices[name]
    devices["cprman@fe101000"] = {
        **devices["cprman@fe101000"],
        "athrill,reset-values": [*CPRMAN_VALUES, 0x1D0, 0x00000216, 0x1D4, 0x00007800],	# EMMC2: PLLD_PER / 7.5 = 100 MHz
        "athrill,read-clear": [0x008, 0xFF000000, 0x0F0, 0xFF000000, 0x1D0, 0xFF000000],
        "athrill,read-follow": [],
        "athrill,read-copy": [cell for at in (0x008, 0x0F0, 0x1D0) for cell in (at, at, 4, 1, 7)],	# BUSY is ENAB
    }
    devices["gpio@fe200000"] = {**devices["gpio@fe200000"], "interrupts": [SPI, 113, LEVEL_HIGH, SPI, 114, LEVEL_HIGH]}
    devices["spi@fe204000"] = {
        "compatible": ("brcm,bcm2835-spi",),
        "reg": [0, 0xFE204000, 0, 0x200],
        "interrupts": [SPI, 118, LEVEL_HIGH],
        "dmas": [DMA, 6, DMA, 7],
        "dma-names": ("tx", "rx"),
        "#address-cells": [1],
        "#size-cells": [0],
        "cs-gpios": [GPIO, 8, 1],
        "ethernet@0": {		# as dtoverlay=w5500 of Raspberry Pi OS has it
            "compatible": ("wiznet,w5500",),
            "reg": [0],
            "spi-max-frequency": [30000000],
            "int-gpios": [GPIO, 25, 1],
        },
    }
    for address, size in ((0xFE205000, 0x200), (0xFE804000, 0x1000)):
        devices["i2c@%x" % address] = {
            "compatible": ("brcm,bcm2835-i2c",),
            "reg": [0, address, 0, size],
            "interrupts": [SPI, 117, LEVEL_HIGH],
            "clock-frequency": [100000],
            "#address-cells": [1],
            "#size-cells": [0],
        }
    return {
        **devices,
        "mailbox@fe00b880": {
            "compatible": ("brcm,bcm2835-mbox",),
            "reg": [0, 0xFE00B880, 0, 0x40],
            "interrupts": [SPI, 33, LEVEL_HIGH],
            "athrill,board-revision": [0x00A03111],		# 4 B, revision 1.1, 1 GB
            "athrill,arm-memory": [0, 0x3B400000],
            "athrill,framebuffer-memory": [0x3E000000, 0x01000000],	# in the GPU's part
            "athrill,screen-input": [USB],
            "athrill,dma-channels": [0x07F5],
            "athrill,clock-rates": BCM2711_FIRMWARE_CLOCKS,
        },
        "virtual-interrupts@ff844000": {	# the GIC's part for virtual machines, which KVM looks at while it starts
            "compatible": ("athrill,register-block",),
            "reg": [0, 0xFF844000, 0, 0x2000, 0, 0xFF846000, 0, 0x2000],
            "athrill,reset-values": [0x4, 0x90000003],		# as a GIC-400 has it: four list registers
        },
        "arm-control@fe00b000": {		# the start of the mailbox's page: nothing is known to be there
            "compatible": ("athrill,register-block",),
            "reg": [0, 0xFE00B000, 0, 0x840],
        },
        "doorbells@fe00b840": {		# to the GPU, which does not answer
            "compatible": ("athrill,register-block", "brcm,bcm2711-vchiq"),
            "reg": [0, 0xFE00B840, 0, 0x3C],
        },
        "power@fe100000": {		# power domains, the watchdog and the restart
            "compatible": ("brcm,bcm2835-pm",),
            "reg": [0, 0xFE100000, 0, 0x114],
        },
        # Of the power domains to the rest; the second is the one of the 3D and video parts
        **{"bridges@%x" % address: {
            "compatible": ("athrill,register-block",),
            "reg": [0, address, 0, 0x24],
            "athrill,reset-values": [0x20, 0x62726467],		# "brdg"
            "athrill,read-follow": [cell for at in range(0x8, 0x20, 4) for cell in (at, at, 1, 1)],	# ACK is REQ
        } for address in (0xFE00A000, 0xFEC11000)},
        "random@fe104000": {		# the same numbers in each run
            "compatible": ("athrill,register-block", "brcm,bcm2711-rng200"),
            "reg": [0, 0xFE104000, 0, 0x28],
            "athrill,read-set": [0x0C, 0x00080000, 0x24, 4],	# enough bits were made; four words are there
            "athrill,read-random": [0x20],
        },
        "avs-monitor@fd5d2000": {
            "compatible": ("athrill,register-block", "brcm,bcm2711-avs-monitor"),
            "reg": [0, 0xFD5D2000, 0, 0xF00],
            "athrill,reset-values": [0x200, 0x10400 | 750],	# valid; 410.040 - 0.487 * 750 = 45 degrees
        },
        "dma-controller@fe007000": {	# the channels 11 to 14 are of another kind, which is not there
            "compatible": ("brcm,bcm2835-dma",),
            "reg": [0, 0xFE007000, 0, 0x1000],
            "interrupts": [cell for line in [*range(80, 88), 87, 88, 88] for cell in (SPI, line, LEVEL_HIGH)],
            "#dma-cells": [1],
            "phandle": [DMA],
        },
        "mmc@fe340000": {
            "compatible": ("brcm,bcm2711-emmc2",),
            "reg": [0, 0xFE340000, 0, 0x100],
            "interrupts": [SPI, 126, LEVEL_HIGH],
            "card": {"compatible": ("zephyr,sdmmc-disk",)},
        },
        "usb@fe980000": {		# the one of the USB-C socket, with a keyboard and a pointer
            "compatible": ("brcm,bcm2835-usb",),
            "reg": [0, 0xFE980000, 0, 0x10000],
            "interrupts": [SPI, 73, LEVEL_HIGH],
            "athrill,usb-input": [],
            "phandle": [USB],
        },
    }


# id, rate, lowest and highest rate: the values without settings in config.txt
BCM2711_FIRMWARE_CLOCKS = [
    1, 250000000, 250000000, 250000000,		# EMMC
    2, 48000000, 0, 1000000000,			# UART
    3, 1500000000, 600000000, 1500000000,	# ARM
    4, 500000000, 200000000, 500000000,		# core
    5, 500000000, 250000000, 500000000,		# V3D
    6, 500000000, 250000000, 500000000,		# H264
    7, 500000000, 250000000, 500000000,		# ISP
    8, 400000000, 400000000, 400000000,		# SDRAM
    9, 0, 0, 2400000000,			# pixel
    10, 0, 0, 500000000,			# PWM
    11, 500000000, 250000000, 500000000,	# HEVC
    12, 100000000, 100000000, 100000000,	# EMMC2
    13, 120000000, 120000000, 600000000,	# M2MC
    14, 75000000, 75000000, 600000000,		# pixel bus
]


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


RP1_USB = {
    "compatible": ("snps,dwc3",),
    "athrill,usb2-ports": [2],
    "athrill,usb3-ports": [1],
}
# The RP1's clocks from a crystal of 50 MHz, at the rates that its Devicetree asks for: the system 200 MHz from
# PLL_SYS (1 GHz, divided by 5 and 1; by 8 for the Ethernet's 125 MHz), PLL_AUDIO 1536 MHz. The registers are those of
# OpenBSD's rpiclock.c; those of the DMA and the UARTs, which it does not have, were found by trying: Linux shows other
# rates. Assumed: that the UARTs' clock is the crystal's, and bit 31 of the second dividers. No document has it; Linux
# warns when it is not set.
RP1_CLOCK_VALUES = [
    0x14, 0x802, 0x18, 1, 0x24, 0x800, 0x28, 1,			# the system's clocks
    0x44, 0x801, 0x48, 1, 0x54, 0x841, 0x58, 1,			# the DMA's of 100 MHz, the UARTs' of 50 MHz
    0x64, 0x801, 0x68, 1, 0x134, 0x801, 0x138, 1,		# the Ethernet's
    0x154, 0x801, 0x158, 50, 0x164, 0x801, 0x168, 1,	# the SD hosts'
    0x74, 0x41, 0x78, 1, 0x84, 0x41, 0x88, 1,			# PWM: off
    0x8000, 1, 0x8004, 4, 0x8008, 20, 0x8010, 0x51000, 0x8014, 0x80000800,
    0xC000, 1, 0xC008, 30, 0xC00C, 0xB851EC, 0xC010, 0x55000, 0xC014, 0x80000A00,
    0x10010, 0x77000,		# PLL_VIDEO: off, with the largest divisors
]


def raspi5_board():
    """The Raspberry Pi 5 (BCM2712), with physical addresses and interrupts from its Devicetree.
    The GPU's mailbox is from edk2-platforms and the UART clock from a Raspberry Pi 5 FreeBSD boot log.
    """
    high = 0x10		# upper cell of the peripherals' addresses, starting at 0x10_7C000000
    return {
        "#address-cells": [2],
        "#size-cells": [2],
        "compatible": ("raspberrypi,5-model-b", "brcm,bcm2712"),
        "interrupt-parent": [GIC],
        "cpus": {		# the core number is in Aff1 of MPIDR
            "#address-cells": [1],
            "#size-cells": [0],
            **{"cpu@%x" % (i << 8): {"device_type": ("cpu",), "compatible": ("arm,cortex-a76",),
                                     "reg": [i << 8], "enable-method": ("psci",)} for i in range(4)},
        },
        "psci": {"compatible": ("arm,psci-1.0", "arm,psci-0.2"), "method": ("smc",)},
        "interrupt-controller@107fff9000": {
            **INTERRUPT_CONTROLLER,
            "reg": [high, 0x7FFF9000, 0, 0x1000, high, 0x7FFFA000, 0, 0x2000],
        },
        "interrupt-controller@1000130000": {
            "compatible": ("brcm,bcm2712-mip",),
            "reg": [high, 0x00130000, 0, 0xC0],
            "msi-ranges": [GIC, SPI, 128, 1, 64],
        },
        "pcie@1000120000": {
            "compatible": ("brcm,bcm2712-pcie",),
            "reg": [high, 0x00120000, 0, 0x9310, 0x1F, 0, 0, 0x01000000],	# the first 16 MiB for the RP1
            "num-lanes": [4],
            "device_type": ("pci",),
            "#address-cells": [3],
            "#size-cells": [2],
            "ranges": [0x02000000, 0, 0, 0x1F, 0, 0, 0xFFFFFFFC],
            "rp1@0": {
                "compatible": ("pci1de4,1",),
                "reg": [0x10000, 0, 0, 0, 0],
                "#address-cells": [2],
                "#size-cells": [2],
                "interrupt-controller": [],
                "#interrupt-cells": [2],
                "interrupt-parent": [RP1],		# of what is in the RP1, by the chip's own addresses
                "phandle": [RP1],
                "clocks@c040018000": {
                    "compatible": ("athrill,register-block",),
                    "reg": [0xC0, 0x40018000, 0, 0x10038],
                    "athrill,reset-values": RP1_CLOCK_VALUES,
                    "athrill,read-set": [0x20, 4, 0x30, 1,		# the sources in use: PLL_SYS and the crystal
                                         0x8000, 1 << 31, 0xC000, 1 << 31, 0x10000, 1 << 31],	# LOCK
                },
                "gpio@c0400d0000": {
                    "compatible": ("raspberrypi,rp1-gpio",),
                    "reg": [0xC0, 0x400D0000, 0, 0xC000, 0xC0, 0x400E0000, 0, 0xC000, 0xC0, 0x400F0000, 0, 0xC000],
                    "interrupts": [0, 4, 1, 4, 2, 4],		# one level for each bank
                    "gpio-controller": [],
                    "#gpio-cells": [2],
                    "phandle": [RP1_GPIO],
                    # The outputs of PWM 0: function 0 of the pins 12 to 15, and 3 of 18 and 19
                    "athrill,alternate-gpios": [cell for line in (0, 1, 2, 3, 2, 3) for cell in (RP1_PWM, line, 0)],
                    "athrill,alternate-pins": [12, 0, 13, 0, 14, 0, 15, 0, 18, 3, 19, 3],
                },
                "serial@c040030000": {		# UART 0, on the pins 14 and 15
                    "compatible": ("arm,pl011",),
                    "reg": [0xC0, 0x40030000, 0, 0x1000],
                    "interrupts": [25, 4],
                    "clock-frequency": [50000000],
                    "arm,primecell-periphid": [0x00341011],
                    "athrill,private-uart": [],		# not the console
                },
                "spi@c040050000": {		# SPI 0, on the pins 7 to 11
                    "compatible": ("snps,dw-apb-ssi",),
                    "reg": [0xC0, 0x40050000, 0, 0x130],
                    "interrupts": [19, 4],
                    "cs-gpios": [RP1_GPIO, 8, 1, RP1_GPIO, 7, 1],
                    "dmas": [RP1_DMA, 13, RP1_DMA, 12],
                    "dma-names": ("tx", "rx"),
                    "#address-cells": [1],
                    "#size-cells": [0],
                },
                "pwm@c040098000": {		# PWM 0, with the clock that the card's Devicetree sets
                    "compatible": ("raspberrypi,rp1-pwm",),
                    "reg": [0xC0, 0x40098000, 0, 0x100],
                    "clock-frequency": [50000000],
                    "#gpio-cells": [2],
                    "phandle": [RP1_PWM],
                },
                "i2c@c040074000": {		# I2C 1, on the pins 2 and 3
                    "compatible": ("snps,designware-i2c",),
                    "reg": [0xC0, 0x40074000, 0, 0x1000],
                    "interrupts": [8, 4],
                    "clock-frequency": [100000],
                    "#address-cells": [1],
                    "#size-cells": [0],
                },
                "dma@c040188000": {
                    "compatible": ("snps,axi-dma-1.01a",),
                    "reg": [0xC0, 0x40188000, 0, 0x1000],
                    "interrupts": [40, 4],
                    "#dma-cells": [1],
                    "dma-channels": [8],
                    "phandle": [RP1_DMA],
                },
                "ethernet@c040100000": {		# its PHY answers at the address 1
                    "compatible": ("raspberrypi,rp1-gem", "cdns,macb"),
                    "reg": [0xC0, 0x40100000, 0, 0x4000],
                    "interrupts": [6, 4],
                },
                "usb@c040200000": {		# two USB 2 ports and one USB 3 port each. A keyboard and pointer is in the first
                    **RP1_USB,
                    "reg": [0xC0, 0x40200000, 0, 0x100000],
                    "interrupts": [31, 1],
                    "athrill,usb-input": [],
                },
                "usb@c040300000": {
                    **RP1_USB,
                    "reg": [0xC0, 0x40300000, 0, 0x100000],
                    "interrupts": [36, 1],
                },
            },
        },
        "reset-controller@1000119500": {
            "compatible": ("brcm,bcm7216-pcie-sata-rescal",),
            "reg": [high, 0x00119500, 0, 0x10],
        },
        "reset-controller@1001504318": {
            "compatible": ("brcm,brcmstb-reset",),
            "reg": [high, 0x01504318, 0, 0x30],
        },
        "timer": TIMER,
        "clock": {**UART_CLOCK, "clock-frequency": [44236800]},
        "serial@107d001000": {		# the PL011 on the connector between the HDMI sockets
            **PL011,
            "reg": [high, 0x7D001000, 0, 0x200],
            "interrupts": [SPI, 121, LEVEL_HIGH],
            "arm,primecell-periphid": [0x00341011],
        },
        "power@107d200000": {		# power domains, the watchdog and the restart
            "compatible": ("brcm,bcm2835-pm",),
            "reg": [high, 0x7D200000, 0, 0x114],
        },
        "mailbox@107c013880": {
            "compatible": ("brcm,bcm2835-mbox",),
            "reg": [high, 0x7C013880, 0, 0x40],
            "interrupts": [SPI, 33, LEVEL_HIGH],
            "athrill,board-revision": [0x00C04170],
            "athrill,arm-memory": [0, 0x3F800000],		# the firmware takes the last 8 MiB of 1 GiB
            "athrill,clock-rates": BCM2711_FIRMWARE_CLOCKS,
        },
        "random@107d208000": {
            "compatible": ("athrill,register-block",),
            "reg": [high, 0x7D208000, 0, 0x28],
            "athrill,read-set": [0x0C, 0x00080000, 0x24, 4],	# the generator is ready and the FIFO has four words
            "athrill,read-random": [0x20],
        },
        "avs-monitor@107d542000": {		# a valid temperature reading
            "compatible": ("athrill,register-block",),
            "reg": [high, 0x7D542000, 0, 0xF00],
            "athrill,reset-values": [0x200, 0x10400 | 750],
        },
        "virtual-interrupts@107fffc000": {		# the GIC's part for virtual machines
            "compatible": ("athrill,register-block",),
            "reg": [high, 0x7FFFC000, 0, 0x2000, high, 0x7FFFE000, 0, 0x2000],
            "athrill,reset-values": [0x4, 0x90000003],		# four list registers
        },
        "arm-control@107c013000": {		# the start of the mailbox's page: nothing is known to be there
            "compatible": ("athrill,register-block",),
            "reg": [high, 0x7C013000, 0, 0x840],
        },
        "doorbells@107c013840": {		# to the GPU, which does not answer
            "compatible": ("athrill,register-block",),
            "reg": [high, 0x7C013840, 0, 0x3C],
        },
        **{"pinctrl@10%x" % address: {		# the pins' functions and pulls: kept, without an effect
            "compatible": ("athrill,register-block",),
            "reg": [high, address, 0, size],
        } for address, size in ((0x7D504100, 0x30), (0x7D510700, 0x20))},
        # Nothing is known to be there. Athrill looks at the start of a page first, and reports it if it is empty.
        **{"page-start@10%08x" % address: {
            "compatible": ("athrill,register-block",),
            "reg": [high, address, 0, 4],
        } for address in (0x00119000, 0x01504000, 0x7D504000, 0x7D510000, 0x7D517000)},
        "gpio@107d517c00": {		# the card slot's power, and its detection: nobody drives it, and 0 is a card
            "compatible": ("brcm,brcmstb-gpio",),
            "reg": [high, 0x7D517C00, 0, 0x40],
            "gpio-controller": [],
            "#gpio-cells": [2],
            "brcm,gpio-bank-widths": [17, 6],
            "phandle": [GPIO],
        },
        "mmc@1000fff000": {
            "compatible": ("brcm,bcm2712-sdhci",),
            "reg": [high, 0x00FFF000, 0, 0x260, high, 0x00FFF400, 0, 0x200],
            "interrupts": [SPI, 273, LEVEL_HIGH],
            "card": {"compatible": ("zephyr,sdmmc-disk",)},
        },
        "interrupt-controller@107d508400": {		# of the next GPIO, whose pins nobody changes: it has no events
            "compatible": ("athrill,register-block",),
            "reg": [high, 0x7D508400, 0, 0x10],
        },
        "gpio@107d508500": {		# the radio's power on the pins 28 (Wi-Fi) and 29 (Bluetooth)
            "compatible": ("brcm,brcmstb-gpio",),
            "reg": [high, 0x7D508500, 0, 0x40],
            "gpio-controller": [],
            "#gpio-cells": [2],
            "brcm,gpio-bank-widths": [32, 4],
            "phandle": [RADIO_GPIO],
        },
        "mmc@1001100000": {
            "compatible": ("brcm,bcm2712-sdhci",),
            "reg": [high, 0x01100000, 0, 0x260, high, 0x01100400, 0, 0x200],
            "interrupts": [SPI, 274, LEVEL_HIGH],
            "card": {"compatible": ("athrill,sdio-card",), "athrill,chip": [43455]},
        },
        "serial@107d50c000": {
            "compatible": ("brcm,bcm7271-uart",),
            "reg": [high, 0x7D50C000, 0, 0x20],
            "interrupts": [SPI, 276, LEVEL_HIGH],
            "clock-frequency": [96000000],
            "bluetooth": {
                "compatible": ("brcm,bcm43438-bt",),
                "athrill,chip": [43455],
                "shutdown-gpios": [RADIO_GPIO, 29, 0],
            },
        },
    }


def raspizero2w_board():
    """The parts of a Raspberry Pi Zero 2 W that are there so far, by their physical addresses (BCM2837)."""
    return {
        "#address-cells": [2],
        "#size-cells": [2],
        "compatible": ("raspberrypi,model-zero-2-w", "brcm,bcm2837"),
        "athrill,structural": [],
        "interrupt-parent": [GIC],		# of the devices: <bank number>
        "cpus": {
            "#address-cells": [1],
            "#size-cells": [0],
            "cpu@0": {"device_type": ("cpu",), "compatible": ("arm,cortex-a53",), "reg": [0]},
        },
        "interrupt-controller@40000000": {
            "compatible": ("brcm,bcm2836-l1-intc",),
            "#interrupt-cells": [2],
            "interrupt-controller": [],
            "reg": [0, 0x40000000, 0, 0x100],
            "phandle": [LOCAL_INTERRUPTS],
        },
        "arm-control@3f00b000": {		# the start of the interrupt controller's page: nothing is known to be there
            "compatible": ("athrill,register-block",),
            "reg": [0, 0x3F00B000, 0, 0x200],
        },
        **bcm2837_firmware(),
        **bcm2837_sd_card(),
        "interrupt-controller@3f00b200": {
            "compatible": ("brcm,bcm2836-armctrl-ic",),
            "#interrupt-cells": [2],
            "interrupt-controller": [],
            "reg": [0, 0x3F00B200, 0, 0x200],
            "phandle": [GIC],
        },
        "cprman@3f101000": {		# the clocks, as the firmware leaves them
            "compatible": ("athrill,register-block", "brcm,bcm2835-cprman"),
            "reg": [0, 0x3F101000, 0, 0xA0, 0, 0x3F1010A8, 0, 0x1F58],	# the PWM has its own clock
            "athrill,reset-values": BCM2837_CPRMAN_VALUES,
            "athrill,read-set": [0x114, 0x1F00],		# LOCK: the PLLs run
            "athrill,read-clear": [0x008, 0xFF000000, 0x0F0, 0xFF000000],	# the password
            "athrill,read-follow": [0x008, 0x008, 0x10, 3, 0x0F0, 0x0F0, 0x10, 3],	# BUSY is ENAB
        },
        "gpio@3f200000": {
            "compatible": ("brcm,bcm2835-gpio",),
            "reg": [0, 0x3F200000, 0, 0xB4],
            "interrupts": [2, 17, 2, 18],
            "gpio-controller": [],
            "#gpio-cells": [2],
            "phandle": [GPIO],
            "athrill,alternate-gpios": [PWM, 0, 0, PWM, 1, 0, PWM, 0, 0, PWM, 1, 0],
            "athrill,alternate-pins": [12, 4, 13, 4, 18, 2, 19, 2],
        },
        "pwm@3f20c000": {
            "compatible": ("brcm,bcm2835-pwm",),
            "reg": [0, 0x3F20C000, 0, 0x28, 0, 0x3F1010A0, 0, 0x8],
            "athrill,clock-sources": [1, 19200000, 6, 500000000],	# the oscillator and PLLD_PER
            "gpio-controller": [],
            "#gpio-cells": [2],
            "phandle": [PWM],
        },
        "spi@3f204000": {
            "compatible": ("brcm,bcm2835-spi",),
            "reg": [0, 0x3F204000, 0, 0x200],
            "interrupts": [2, 22],
            "dmas": [DMA, 6, DMA, 7],
            "dma-names": ("tx", "rx"),
            "#address-cells": [1],
            "#size-cells": [0],
            "cs-gpios": [GPIO, 8, 1],
            "ethernet@0": {		# as dtoverlay=w5500 of Raspberry Pi OS has it
                "compatible": ("wiznet,w5500",),
                "reg": [0],
                "spi-max-frequency": [30000000],
                "int-gpios": [GPIO, 25, 1],
            },
        },
        # Linux switches all three on: 0 of the camera's connector, 1 of the pins 2 and 3, 2 of HDMI
        **{"i2c@%x" % address: {
            "compatible": ("brcm,bcm2835-i2c",),
            "reg": [0, address, 0, 0x1000],
            "interrupts": [2, 21],
            "clock-frequency": [100000],
            "#address-cells": [1],
            "#size-cells": [0],
        } for address in (0x3F205000, 0x3F804000, 0x3F805000)},
        "aux@3f215000": {		# which of the mini UART and the SPI 1 and 2 are on: none
            "compatible": ("athrill,register-block", "brcm,bcm2835-aux"),
            "reg": [0, 0x3F215000, 0, 0x8],
        },
        "emmc-clock": {**UART_CLOCK, "phandle": [EMMC_CLOCK], "clock-frequency": [200000000]},
        "mmcnr@3f300000": {
            "compatible": ("brcm,bcm2835-sdhci",),
            "reg": [0, 0x3F300000, 0, 0x100],
            "interrupts": [2, 30],
            "clocks": [EMMC_CLOCK],
            "dmas": [DMA, 11],
            "card": {"compatible": ("athrill,sdio-card",)},
            "dma-names": ("rx-tx",),
        },
        "ethernet@3f500000": {
            "compatible": ("virtio,mmio",),
            "reg": [0, 0x3F500000, 0, 0x200],
            "interrupts": [2, 31],
        },
        "clock": UART_BAUD_CLOCK,
        "serial@3f201000": {
            **PL011,
            "reg": [0, 0x3F201000, 0, 0x200],
            "interrupts": [2, 25],
            "arm,primecell-periphid": [0x00241011],
        },
        "timer": {
            "compatible": ("arm,armv7-timer",),
            "interrupt-parent": [LOCAL_INTERRUPTS],
            "interrupts": [0, LEVEL_HIGH, 1, LEVEL_HIGH, 3, LEVEL_HIGH, 2, LEVEL_HIGH],
            "clock-frequency": [19200000],
        },
    }


def bcm2837_firmware():
    """The firmware, and what only has to be there when a kernel for all Raspberry Pis starts."""
    return {
        "mailbox@3f00b880": {
            "compatible": ("brcm,bcm2835-mbox",),
            "reg": [0, 0x3F00B880, 0, 0x40],
            "interrupts": [0, 1],
            "athrill,board-revision": [0x00902120],		# Zero 2 W, revision 1.0, 512 MB
            "athrill,arm-memory": [0, 0x1C000000],
            "athrill,framebuffer-memory": [0x1C000000, 0x01000000],	# in the GPU's part
            "athrill,screen-input": [USB],
            "athrill,dma-channels": [0x7F35],
            "athrill,clock-rates": BCM2837_FIRMWARE_CLOCKS,
        },
        "doorbells@3f00b840": {		# to the GPU, which does not answer
            "compatible": ("athrill,register-block", "brcm,bcm2836-vchiq"),
            "reg": [0, 0x3F00B840, 0, 0x40],
        },
        "power@3f100000": {		# power domains, the watchdog and the restart
            "compatible": ("brcm,bcm2835-pm",),
            "reg": [0, 0x3F100000, 0, 0x114],
        },
        "bridges@3f00a000": {		# of the power domains to the rest: they stop and start when asked
            "compatible": ("athrill,register-block",),
            "reg": [0, 0x3F00A000, 0, 0x24],
            "athrill,reset-values": [0x20, 0x62726467],		# "brdg"
            "athrill,read-follow": [cell for at in range(0x8, 0x20, 4) for cell in (at, at, 1, 1)],	# ACK is REQ
        },
        "random@3f104000": {		# the same numbers in each run
            "compatible": ("athrill,register-block", "brcm,bcm2835-rng"),
            "reg": [0, 0x3F104000, 0, 0x10],
            "athrill,read-set": [0x4, 0x01000000],		# a number is there
            "athrill,read-random": [0x8],
        },
        "thermal@3f212000": {
            "compatible": ("athrill,register-block", "brcm,bcm2837-thermal"),
            "reg": [0, 0x3F212000, 0, 0x8],
            "athrill,reset-values": [0x4, 0x400 | 682],	# valid; 412 - 0.538 * 682 = 45 degrees
        },
        "usb@3f980000": {		# with a keyboard and a pointer
            "compatible": ("brcm,bcm2835-usb",),
            "reg": [0, 0x3F980000, 0, 0x10000],
            "interrupts": [1, 9],
            "athrill,usb-input": [],
            "phandle": [USB],
        },
    }


def bcm2837_sd_card():
    """The slot for the SD card, its controller, and the DMA controller."""
    return {
        "dma-controller@3f007000": {
            "compatible": ("brcm,bcm2835-dma",),
            "reg": [0, 0x3F007000, 0, 0x1000],
            "interrupts": [cell for line in [*range(16, 27), 27, 27, 27, 27] for cell in (1, line)],
            "#dma-cells": [1],
            "phandle": [DMA],
        },
        "mmc@3f202000": {
            "compatible": ("brcm,bcm2835-sdhost",),
            "reg": [0, 0x3F202000, 0, 0x100],
            "interrupts": [2, 24],
            "dmas": [DMA, 13],
            "dma-names": ("rx-tx",),
            "card": {"compatible": ("zephyr,sdmmc-disk",)},
        },
    }


def bluetooth_board():
    board = raspizero2w_board()
    board["aux@3f215000"] = {
        "compatible": ("brcm,bcm2835-aux",),
        "reg": [0, 0x3F215000, 0, 0x80],
        "interrupts": [1, 29],
        "clock-frequency": [250000000],
    }
    rates = BCM2837_FIRMWARE_CLOCKS.copy()
    rates[13:16] = [250000000] * 3
    board["mailbox@3f00b880"]["athrill,clock-rates"] = rates
    clocks = BCM2837_CPRMAN_VALUES.copy()
    clocks[clocks.index(0x1440) + 1] = 8		# PLLD_CORE: 2000 MHz / 8
    board["cprman@3f101000"]["athrill,reset-values"] = clocks
    board["serial@3f201000"]["athrill,private-uart"] = []
    board["serial@3f201000"]["bluetooth"] = {
        "compatible": ("brcm,bcm43438-bt",),
        "shutdown-gpios": [GPIO, 42, 0],
    }
    return board


# id, rate, lowest and highest rate: the values without settings in config.txt
BCM2837_FIRMWARE_CLOCKS = [
    1, 200000000, 200000000, 200000000,		# EMMC
    2, 48000000, 0, 1000000000,			# UART
    3, 1000000000, 600000000, 1000000000,	# ARM
    4, 400000000, 250000000, 400000000,		# core
    5, 300000000, 250000000, 300000000,		# V3D
    6, 300000000, 250000000, 300000000,		# H264
    7, 300000000, 250000000, 300000000,		# ISP
    8, 450000000, 400000000, 450000000,		# SDRAM
    9, 0, 0, 2400000000,			# pixel
    10, 0, 0, 500000000,			# PWM
]


# PLLD is 19.2 MHz * (104 + 0x2AAAB / 2^20) = 2000 MHz. Divided by 5 it is the
# VPU's clock of 400 MHz, and by 4 and then by 10.4167 the UART's of 48 MHz.
BCM2837_CPRMAN_VALUES = [
    0x008, 0x00000056,	# VPUCTL: on, from PLLD_CORE
    0x00C, 0x00001000,	# VPUDIV: 1
    0x0E0, 0x00000011,	# TSENSCTL: on, from the oscillator
    0x0E4, 0x0000A000,	# TSENSDIV: 10
    0x0F0, 0x00000216,	# UARTCTL: on, from PLLD_PER, with a fraction
    0x0F4, 0x0000A6AB,	# UARTDIV: 10.4167
    0x1140, 0x00021068,	# PLLD_CTRL: runs, 19.2 MHz / 1 * 104
    0x1240, 0x0002AAAB,	# PLLD_FRAC
    0x1440, 5,		# PLLD_CORE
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
    for name, content in {**BOARDS, "gpio": gpio_board(), "raspi4": raspi4_board(),
                          "raspi4_system": raspi4_system_board(),
                          "raspi5": raspi5_board(),
                          "raspizero2w": raspizero2w_board(), "raspimouse": raspimouse_board()}.items():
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
