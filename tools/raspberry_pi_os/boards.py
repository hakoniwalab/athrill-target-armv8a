"""The Raspberry Pis that boot.py starts: what differs between them.

Copyright 2026 Hakoniwa Laboratory
SPDX-License-Identifier: MIT
"""
from collections import namedtuple

Board = namedtuple("Board", (
    "title",
    "directory",		# in test/: board.dtb and memory.txt
    "devicetree",		# the file on the card
    "kernels",			# in the firmware's order
    "sections",			# of config.txt, the ones that are for it
    "revision",			# as the board's mailbox tells
    "memory",			# what the ARM has
    "start",			# the first code (start.S)
    "missing",			# nodes for what is not there although its address is
    "options",			# of boot.py, the ones that it has
    "console",			# the UART for console=serial0
    "added",			# overlays beside what config.txt asks for
    "clocks",			# (node, Hz) as set by the firmware
    "cable",			# the setting for the port of its Ethernet's cable
    "wifi",			# the slot of the Wi-Fi chip: in the card's Devicetree and in ours
    "bluetooth",		# the UART of the Bluetooth chip, the same
))

ADDED = (("disable-bt", ()), ("w5500", ()))		# the UART for the console; the Ethernet chip

ZERO2W = Board(
    title="Raspberry Pi Zero 2 W",
    directory="raspizero2w",
    devicetree="bcm2710-rpi-zero-2-w.dtb",
    kernels=("kernel8.img",),
    sections=("all", "pi0", "pi0w", "pi02", "board-type=0x12"),
    revision=0x00902120,			# 1.0
    memory=448 << 20,				# of 512 MB
    start="start.bin",
    missing=(),
    options=("screen", "can", "wifi", "bluetooth"),
    console="ttyAMA0",
    added=ADDED,
    clocks=(),
    cable="DEVICE_CONFIG_W5500_TCP_PORT",
    wifi=("/soc/mmcnr@7e300000", "/mmcnr@3f300000"),
    bluetooth=("/soc/serial@7e201000", "/serial@3f201000"),
)
PI4 = Board(
    title="Raspberry Pi 4",
    directory="raspi4_system",
    devicetree="bcm2711-rpi-4-b.dtb",
    kernels=("kernel8.img",),
    sections=("all", "pi4", "board-type=0x11"),
    revision=0x00A03111,			# B, 1.1
    memory=948 << 20,				# of 1 GB
    start="start-pi4.bin",
    missing=("dma@7e007b00",),			# the channels for 40-bit addresses
    options=("screen",),
    console="ttyAMA0",
    added=ADDED,
    clocks=(),
    cable="DEVICE_CONFIG_W5500_TCP_PORT",
    wifi=("/soc/mmcnr@7e300000", None),
    bluetooth=("/soc/serial@7e201000", None),
)
PI5 = Board(
    title="Raspberry Pi 5",
    directory="raspi5",
    devicetree="bcm2712-rpi-5-b.dtb",
    kernels=("kernel_2712.img", "kernel8.img"),
    sections=("all", "pi5", "board-type=0x17"),
    revision=0x00C04170,			# 4 GB, 1.0
    memory=0x3F800000,				# 1 GiB less 8 MiB
    start="start-pi5.bin",
    missing=("interrupt-controller@7d517000",),
    options=("wifi", "bluetooth", "usb_serial"),
    console="ttyAMA10",
    added=(),
    clocks=(("/clocks/clk-uart", 44236800),),
    cable="DEVICE_CONFIG_ETHERNET_TCP_PORT",
    wifi=("/axi/mmc@1100000", "/mmc@1001100000"),
    bluetooth=("/soc@107c000000/serial@7d50c000", "/serial@107d50c000"),
)
BOARDS = {"zero2w": ZERO2W, "pi4": PI4, "pi5": PI5}
