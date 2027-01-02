#!/usr/bin/env python3
"""Starts Raspberry Pi OS (64-bit) or Nerves (--nerves) from an SD card image on Athrill's Raspberry Pi
Zero 2 W, 4 (--board pi4) or 5 (--board pi5).

    boot.py <card.img or card.img.xz>	the first time: makes a copy, which the machine works on
    boot.py				goes on with the copy

The card's own kernel, Devicetree, overlays, config.txt and cmdline.txt are used, as the
Raspberry Pi's firmware does it. The image itself is only read. docs/raspberry-pi-os.md.

Copyright 2026 Hakoniwa Laboratory
SPDX-License-Identifier: MIT
"""
import argparse
import getpass
import gzip
import hashlib
import os
import shutil
import socket
import struct
import subprocess
import sys

import boards
import card
import first_user
from devicetree import Devicetree, DevicetreeError
from settings import Settings

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROGRAM = "athrill3.exe" if sys.platform == "win32" else "athrill3"
if os.path.isfile(os.path.join(ROOT, PROGRAM)):	# an unpacked release, with all in one folder
    PROGRAM, NETWORK = os.path.join(ROOT, PROGRAM), os.path.join(ROOT, "tools", "ethernet_user.py")
else:
    PROGRAM = os.path.join(ROOT, "build", PROGRAM)
    NETWORK = os.path.join(os.path.dirname(ROOT), "athrill-device", "tools", "ethernet_user.py")

GIB = 1 << 30
CPU_MHZ = 300
SERIAL = 0
MAC = bytes.fromhex("020000000002")
DEVICETREE_AT, KERNEL_AT, INITRAMFS_AT = 0x100000, 0x200000, 0x8000000	# start.S
STATUS_OFF, STATUS_RESTART, STATUS_CUT = 0, 3, None	# None: by Ctrl+C
SCREEN_ADDED = (("dwc2", (("dr_mode", "host"),)),)	# Linux's own USB driver: Raspberry Pi's needs the FIQ
SCREEN_PARTS = ("fb", "usb")			# drawing and asking the keyboard take time
RNG_SEED, KASLR_SEED = 64, 8		# bytes
GRAPHICS = "vc4-"				# Linux's driver ends in an error where the parts for the display are missing


class BootError(Exception):
    pass


def say(text):
    print(f"[boot.py] {text}", flush=True)


# What the firmware gives to the kernel

def load_kernel(partition, settings):
    if not settings.is_64_bit:
        raise BootError("config.txt asks for a 32-bit system (arm_64bit=0); only 64-bit ones run")
    if not partition.exists(settings.kernel):
        raise BootError(f"there is no {settings.kernel}: a 64-bit kernel is required")
    data = partition.read(settings.kernel)
    if data[:2] == b"\x1f\x8b":
        data = gzip.decompress(data)
    if data[56:60] != b"ARM\x64":
        raise BootError(f"{settings.kernel} is not a 64-bit kernel")
    if KERNEL_AT + max(len(data), struct.unpack("<Q", data[16:24])[0]) > INITRAMFS_AT:
        raise BootError(f"{settings.kernel} is too large")
    return data


def apply_overlays(tree, partition, settings, added):
    for overlay, name, value in settings.parameters:
        if overlay is None:
            set_base_parameter(tree, name, value)
        else:
            overlay.parameters.append((name, value))
    names = [overlay.name for overlay in settings.overlays]
    for overlay in settings.overlays:
        apply_overlay(tree, partition, settings, overlay.name, overlay.parameters)
    for name, parameters in added:
        if name not in names and not apply_overlay(tree, partition, settings, name, parameters):
            raise BootError(f"without the overlay {name} there is no way to use this system here")


def set_base_parameter(tree, name, value):
    try:
        tree.set_parameter(name, value)
    except DevicetreeError as error:
        say(f"dtparam={name}={value} has no effect: {error}")


def apply_overlay(tree, partition, settings, name, parameters):
    """What the overlay does not know among the parameters is for the base, also if the overlay is not used."""
    file = settings.overlay_file(name)
    before = tree.to_bytes()
    applied, own = False, []
    try:
        if partition.exists(file):
            overlay = Devicetree(partition.read(file))
            own = [parameter for parameter in parameters if overlay.has_parameter(parameter[0])]
            if name.startswith(GRAPHICS):
                say(f"dtoverlay={name} is left out: the board has no GPU")
            else:
                tree.apply(overlay, own)
                applied = True
        else:
            say(f"dtoverlay={name} has no effect: there is no {file}")
    except DevicetreeError as error:
        say(f"dtoverlay={name} has no effect: {error}")
        tree.__init__(before)
    for parameter in parameters:
        if parameter not in own:
            set_base_parameter(tree, *parameter)
    return applied


def board_file(model, name):
    return os.path.join(ROOT, "test", model.directory, name)


def board_blob(bluetooth, model=boards.ZERO2W):
    if bluetooth and model is boards.ZERO2W:
        sys.path.insert(0, os.path.dirname(HERE))
        try:
            import generate_test_dtb
            return generate_test_dtb.blob(generate_test_dtb.bluetooth_board())
        finally:
            sys.path.pop(0)
    with open(board_file(model, "board.dtb"), "rb") as file:
        return file.read()


def board_addresses(bluetooth=False, model=boards.ZERO2W, board=None):
    """What the board has, from its Devicetree: (first address, last address)"""
    if board is None:
        board = Devicetree(board_blob(bluetooth, model))
    places = []
    for _, bus in board.root.walk():
        if bus.cells("#address-cells") != [2]:
            continue
        for node in bus.children:
            cells = node.cells("reg")
            if len(cells) >= 4 and b"virtio,mmio" not in node.properties.get("compatible", b""):
                address = number(cells[:2])
                places.append((address, address + number(cells[2:4]) - 1))
    return places


def bus_ranges(bus, root):
    """What a bus of the Devicetree has where: (its own address, the processor's, the size)"""
    own, parent = bus.cells("#address-cells")[0], root.cells("#address-cells")[0]
    entry = own + parent + bus.cells("#size-cells")[0]
    cells = bus.cells("ranges")
    for at in range(0, len(cells) - entry + 1, entry):
        yield (number(cells[at:at + own]), number(cells[at + own:at + own + parent]),
               number(cells[at + own + parent:at + entry]))


def number(cells):
    value = 0
    for cell in cells:
        value = value << 32 | cell
    return value


def enabled(node):
    return node is not None and node.text("status") in ("", "ok", "okay")


def switch_off_rp1(tree, rp1, chip, missing):
    """Both trees use the chip's own addresses here, before any PCIe translation."""
    if not enabled(rp1):
        return
    addresses = [node.cells("reg")[:2] for node in chip.children if enabled(node)] if enabled(chip) else []
    for node in rp1.children:
        if enabled(node) and node.cells("reg")[:2] not in addresses:
            node.set_text("status", "disabled")
            missing.append(node.name.split("@")[0])
    mailbox = rp1.child("mailbox")
    firmware = tree.root.child("rp1_firmware")
    if mailbox and not enabled(mailbox) and enabled(firmware):
        firmware.set_text("status", "disabled")
        missing.append(firmware.name)


def switch_off_missing(tree, bluetooth=False, model=boards.ZERO2W):
    """A driver must not look for what the board does not have: there is nothing at its address."""
    board = Devicetree(board_blob(bluetooth, model))
    places = board_addresses(board=board)
    missing = []
    for bus in tree.root.children:
        if b"simple-bus" not in bus.properties.get("compatible", b"") or not bus.cells("ranges"):
            continue
        ranges = list(bus_ranges(bus, tree.root))
        for node in bus.children:
            cells = node.cells("reg")
            if not cells or not enabled(node):
                continue
            address = number(cells[:bus.cells("#address-cells")[0]])
            for start, processor, size in ranges:
                if start <= address < start + size:
                    address += processor - start
                    break
            if node.name in model.missing or not any(first <= address <= last for first, last in places):
                node.set_text("status", "disabled")
                missing.append(node.name.split("@")[0])
            elif node.name == "pcie@1000120000":
                pcie = board.root.child(node.name)
                switch_off_rp1(tree, node.child("rp1"), pcie.child("rp1@0") if pcie else None, missing)
    return missing


def random_bytes(seed, start):
    """What the kernel's random numbers begin with. With a seed (--seed) they belong to it and the number of the start"""
    size = RNG_SEED + KASLR_SEED
    if seed is None:
        return os.urandom(size)
    return hashlib.shake_256(f"{seed} random {start}".encode()).digest(size)


def seed_address(seed, chip):
    """The address of a network chip for a seed: six bytes, locally administered. No folder and no path is in it"""
    return b"\x02" + hashlib.shake_256(f"{seed} {chip}".encode()).digest(5)


def complete(tree, command_line, initramfs_size, seed, start, model=boards.ZERO2W):
    """What the firmware knows about the computer"""
    random = random_bytes(seed, start)
    root = tree.root
    chosen = root.make_child("chosen")
    chosen.set_text("bootargs", " ".join(filter(None, (chosen.text("bootargs"), command_line))))
    chosen.properties["rng-seed"] = random[:RNG_SEED]		# the board's random numbers are always the same
    chosen.properties["kaslr-seed"] = random[RNG_SEED:]
    if initramfs_size:
        chosen.set_cells("linux,initrd-start", INITRAMFS_AT)
        chosen.set_cells("linux,initrd-end", INITRAMFS_AT + initramfs_size)
    memory = root.child("memory") or root.make_child("memory@0")
    memory.set_text("device_type", "memory")
    address_cells, size_cells = (root.cells(f"#{name}-cells")[0] for name in ("address", "size"))
    memory.set_cells("reg", *[0] * address_cells, *[0] * (size_cells - 1), model.memory)
    system = root.make_child("system")
    system.set_cells("linux,revision", model.revision)
    system.set_cells("linux,serial", 0, SERIAL)
    root.set_text("serial-number", f"{SERIAL:016x}")
    for path, hz in model.clocks:
        clock = tree.node(path)
        if clock is not None:
            clock.set_cells("clock-frequency", hz)
    for _, node in root.walk():
        if any(chip in node.properties.get("compatible", b"") for chip in (b"wiznet,w5500", b"raspberrypi,rp1-gem")):
            node.properties["local-mac-address"] = MAC if seed is None else seed_address(seed, "ethernet")


def bluetooth_address(tree, partition, board, seed, model):
    path, own = model.bluetooth
    chip = tree.node(path + "/bluetooth")
    if not chip or any(node.text("status") not in ("", "ok", "okay") for node in (chip, tree.node(path))):
        raise BootError(f"--bluetooth requires {path}/bluetooth enabled")
    address = chip.properties.get("local-bd-address", bytes(6))
    if len(address) != 6:
        raise BootError("local-bd-address must have six bytes")
    if not any(address):
        if seed is None:
            identity = os.fsencode(os.path.realpath(partition.file.name))
            address = b"\x02" + hashlib.sha256(identity).digest()[:5]
        else:
            address = seed_address(seed, "bluetooth")
    chip.properties["local-bd-address"] = address
    chip.properties.pop("fallback-bd-address", None)
    if board:
        board.node(own + "/bluetooth").properties["local-bd-address"] = address


def bluetooth_console(tree, partition, board, seed):
    aliases = tree.node("/aliases")
    mini = "/soc/serial@7e215040"
    pl011 = "/soc/serial@7e201000"
    if aliases.text("serial0") != mini or aliases.text("serial1") != pl011:
        raise BootError("--bluetooth requires serial0 on the mini UART and serial1 on PL011")
    for path in (mini, pl011, pl011 + "/bluetooth"):
        if not tree.node(path) or tree.node(path).text("status") not in ("", "ok", "okay"):
            raise BootError(f"--bluetooth requires {path} enabled")
    bluetooth_address(tree, partition, board, seed, boards.ZERO2W)
    pins = tree.node("/soc/gpio@7e200000/uart1_pins")
    if not pins or not tree.node("/soc/aux@7e215000"):
        raise BootError("--bluetooth requires the mini UART pins and AUX clock")
    pins.set_cells("brcm,pins", 14, 15)
    pins.set_cells("brcm,function", 2)
    pins.set_cells("brcm,pull", 0, 2)
    chosen = tree.node("/chosen")
    if not chosen:
        chosen = tree.root.make_child("chosen")
    chosen.set_text("stdout-path", "serial0:115200n8")
    chosen.set_text("bootargs", " ".join(word for word in chosen.text("bootargs").split()
                                         if not word.startswith(("console=", "earlycon", "earlyprintk"))))


def configure_wifi(tree, settings, wifi, model):
    """Only the non-removable slot shares the on-board radio's wiring."""
    path = model.wifi[0]
    bus = tree.node(path.rsplit("/", 1)[0])
    host = tree.node(path)
    address = int(path.rsplit("@", 1)[1], 16)
    cell = bus.cells("#address-cells")[0] - 1 if bus else 0
    if wifi:
        if any(overlay.name.startswith("disable-wifi") for overlay in settings.overlays):
            raise BootError("--wifi conflicts with dtoverlay=disable-wifi in the card configuration")
        if not host or host.cells("reg")[cell:cell + 1] != [address] or host.text("status") not in ("", "ok", "okay"):
            raise BootError(f"--wifi needs an enabled {path} in the card's Devicetree")
    for node in bus.children if bus else ():
        if node.cells("reg")[cell:cell + 1] == [address] and (not wifi or node is not host):
            node.set_text("status", "disabled")


def wifi_address(tree, partition, board, seed, model):
    path, own = model.wifi
    if seed is None:
        identity = os.fsencode(os.path.realpath(partition.file.name))
        address = b"\x02" + hashlib.sha256(identity + b" wifi").digest()[:5]
    else:
        address = seed_address(seed, "wifi")
    chip = tree.node(path + "/wifi@1")
    if chip:
        chip.properties["local-mac-address"] = address
    if board:
        board.node(own + "/card").properties["local-mac-address"] = address


CAN_OVERLAY = ("mcp2515-can1", (("oscillator", "16000000"), ("interrupt", "24")))


def add_can(board, bus=None):
    """The physical wiring, corresponding to the overlay in the guest's tree."""
    spi = board.node("/spi@3f204000")
    gpio = board.node("/gpio@3f200000")
    spi.set_cells("cs-gpios", *spi.cells("cs-gpios"), gpio.phandle, 7, 1)
    clock = board.root.make_child("can1_osc")
    clock.set_text("compatible", "fixed-clock")
    clock.set_cells("#clock-cells", 0)
    clock.set_cells("phandle", board.highest_phandle() + 1)
    clock.set_cells("clock-frequency", int(CAN_OVERLAY[1][0][1]))
    chip = spi.make_child("mcp2515@1")
    chip.set_text("compatible", "microchip,mcp2515")
    chip.set_cells("reg", 1)
    chip.set_cells("spi-max-frequency", 10000000)
    chip.set_cells("clocks", clock.phandle)
    chip.set_cells("int-gpios", gpio.phandle, int(CAN_OVERLAY[1][1][1]), 1)
    if bus:
        chip.set_text("athrill,bus", bus)


def add_usb_serial(board, bus):
    """A USB serial adapter (/dev/ttyACM0) at the second USB controller of the Raspberry Pi 5"""
    host = board.node("/pcie@1000120000/rp1@0/usb@c040300000")
    host.set_cells("#address-cells", 1)
    host.set_cells("#size-cells", 0)
    adapter = host.make_child("serial@1")
    adapter.set_text("compatible", "athrill,usb-serial")
    adapter.set_cells("reg", 1)
    adapter.set_text("athrill,bus", bus)


def nerves_overlays(settings, screen):
    """Use the overlays shipped on the Nerves card, which omits disable-bt and w5500."""
    # rpi0_2 already selects miniuart-bt. On rpi4 use it to free PL011 for the console.
    added = (("miniuart-bt", ()),) if settings.board == boards.PI4 else ()
    if screen:
        # rpi4 already loads dwc2. Select host mode on that overlay for the keyboard.
        for overlay in settings.overlays:
            if overlay.name == "dwc2":
                overlay.parameters.append(("dr_mode", "host"))
        added += SCREEN_ADDED
    return added


def make_program(partition, screen=False, can=False, serial_init=None, seed=None, start=1,
                 bluetooth=False, board=None, wifi=False, ethernet=True, model=boards.ZERO2W, nerves=False):
    """One ELF file with everything that is in the memory when the kernel starts"""
    on_console = bluetooth and model is boards.ZERO2W		# there Bluetooth takes the console's UART
    settings = Settings(partition, on_console, model)
    kernel = load_kernel(partition, settings)
    initramfs = partition.read(settings.initramfs_file) if settings.initramfs_file else b""
    if INITRAMFS_AT + len(initramfs) > model.memory:
        raise BootError("the initramfs is too large")
    if not partition.exists(settings.devicetree):
        raise BootError(f"there is no {settings.devicetree}: this system is not for a {model.title}")
    tree = Devicetree(partition.read(settings.devicetree))
    if bluetooth and any(o.name in ("disable-bt", "disable-bt-pi5", "miniuart-bt", "pi3-disable-bt", "pi3-miniuart-bt")
                         for o in settings.overlays):
        raise BootError("--bluetooth conflicts with the Bluetooth overlay in config.txt")
    if nerves:
        added = nerves_overlays(settings, screen)
    else:
        added = (model.added[1:] if on_console else model.added) + (SCREEN_ADDED if screen else ())
    if can:
        added += (CAN_OVERLAY,)
    apply_overlays(tree, partition, settings, added)
    if nerves:
        # On Pi 5, serial0 is on RP1. The debug connector uses the BCM2712's UART10.
        if model is boards.PI5:
            alias, path = "serial10", "/soc@107c000000/serial@7d001000"
        else:
            alias, path = "serial0", "/soc/serial@7e201000"
        uart = tree.node(path)
        if not enabled(uart) or tree.node(alias) is not uart:
            raise BootError(f"--nerves needs {alias} routed to the PL011 UART ({model.console})")
    configure_wifi(tree, settings, wifi, model)
    if wifi:
        wifi_address(tree, partition, board, seed, model)
        if not ethernet:
            for _, node in tree.root.walk():
                if b"wiznet,w5500" in node.properties.get("compatible", b""):
                    node.set_text("status", "disabled")
    if on_console:
        bluetooth_console(tree, partition, board, seed)
    elif bluetooth:
        bluetooth_address(tree, partition, board, seed, model)
    elif model is boards.PI5 and tree.node(model.bluetooth[0]):
        tree.node(model.bluetooth[0]).set_text("status", "disabled")
    missing = switch_off_missing(tree, on_console, model)
    if not screen:
        for name in SCREEN_PARTS:
            for node in tree.node("/soc").children:
                if node.name.split("@")[0] == name:
                    node.set_text("status", "disabled")
    command_line = settings.command_line
    if nerves and model in (boards.PI4, boards.PI5) and not screen:
        # Linux passes arguments after -- to erlinit. Both rpi4 and rpi5 default to tty1.
        if "--" not in command_line.split():
            command_line += " --"
        command_line += f" -c {model.console}"
    if serial_init:
        # The test shell needs /dev/console on the UART.
        args = [word for word in command_line.split() if not word.startswith("console=")]
        console = "ttyS0" if on_console else model.console
        command_line = " ".join([*args, f"console={console},115200", f"init={serial_init}"])
    complete(tree, command_line, len(initramfs), seed, start, model)
    blob = tree.to_bytes()
    if DEVICETREE_AT + len(blob) > KERNEL_AT:
        raise BootError("the Devicetree is too large")
    with open(os.path.join(HERE, "start-bt.bin" if on_console else model.start), "rb") as file:
        start = file.read()
    if nerves:
        terminal = "tty1 (VNC)" if model == boards.PI4 and screen else model.console
        say(f"Nerves on {model.title}: boot partition {partition.number}, kernel {settings.kernel}, IEx on {terminal}")
    else:
        overlays = f", with {' and '.join(name for name, _ in added)} beside what config.txt has" if added else ""
        say(f"kernel {settings.kernel}{overlays}")
    say(f"not on this board: {', '.join(sorted(set(missing)))}")
    return elf([(0, start), (DEVICETREE_AT, blob), (KERNEL_AT, kernel), (INITRAMFS_AT, initramfs)])


def elf(segments):
    segments = [segment for segment in segments if segment[1]]
    at = 0x1000
    heads, body = b"", b""
    for address, data in segments:
        body = body.ljust(at - 0x1000, b"\0")
        heads += struct.pack("<IIQQQQQQ", 1, 7, at, address, address, len(data), len(data), 0x1000)
        body += data
        at = (at + len(data) + 0xFFF) & ~0xFFF
    # Athrill needs a symbol table: with one symbol, start
    names = b"\0start\0.symtab\0.strtab\0"
    symbols = bytes(24) + struct.pack("<IBBHQQ", 1, 0x12, 0, 0xFFF1, segments[0][0], 0)
    body = body.ljust(at - 0x1000, b"\0") + symbols + names
    sections = bytes(64)
    sections += struct.pack("<IIQQQQIIQQ", names.index(b".symtab"), 2, 0, 0, at, len(symbols), 2, 1, 8, 24)
    sections += struct.pack("<IIQQQQIIQQ", names.index(b".strtab"), 3, 0, 0, at + len(symbols), len(names), 0, 0, 1, 0)
    head = struct.pack("<16sHHIQQQIHHHHHH", b"\x7fELF\2\1\1", 2, 183, 1, segments[0][0], 64, 0x1000 + len(body), 0, 64, 56,
                       len(segments), 64, 3, 2)
    return (head + heads).ljust(0x1000, b"\0") + body + sections


# The machine

class Machine:
    def __init__(self, options):
        self.options = options
        self.directory = os.path.abspath(options.dir)
        self.model = boards.BOARDS[getattr(options, "board", "zero2w")]
        self.nerves = getattr(options, "nerves", False)
        self.network = None
        self.starts = 0

    def path(self, name):
        return os.path.join(self.directory, name)

    def prepare(self):
        """The copy of the card"""
        copy, options = self.path("card.img"), self.options
        if os.path.exists(copy) and not options.fresh:
            if options.user:
                raise BootError(f"--user is for a new copy; {copy} is already there (--fresh makes a new one)")
            if options.image:
                say(f"goes on with {copy}; --fresh makes a new copy of {options.image}")
            return
        if not options.image:
            raise BootError(f"there is no {copy} yet: name the image of a card" if not options.fresh
                            else "--fresh needs the image of a card")
        if not os.path.isfile(options.image):
            raise BootError(f"there is no file {options.image}")
        if options.user and not first_user.is_name(options.user):
            raise BootError("a user's name begins with a small letter and has only small letters, digits and -")
        password = ask_password(options.user) if options.user else None
        os.makedirs(self.directory, exist_ok=True)
        say(f"copies {options.image} to {copy}")
        new = copy + ".new"
        card.copy_image(options.image, new, options.size * GIB)
        with card.BootPartition(new, writable=True) as partition:
            if options.user:
                partition.add_file("userconf.txt", first_user.userconf(options.user, password))
                if not partition.exists("ssh"):
                    partition.add_file("ssh", b"")
        os.replace(new, copy)

    def write_files(self, cable_port, wifi_port=None):
        self.starts += 1
        board = Devicetree(board_blob(self.options.bluetooth, self.model))
        with card.BootPartition(self.path("card.img"), autoboot=self.nerves) as partition:
            program = make_program(partition, self.options.screen is not None, self.options.can, seed=self.options.seed,
                                   start=self.starts, bluetooth=self.options.bluetooth, board=board,
                                   wifi=self.options.wifi, ethernet=not self.options.wifi or cable_port is not None,
                                   model=self.model, nerves=self.nerves)
        with open(self.path("system.elf"), "wb") as file:
            file.write(program)
        shutil.copyfile(board_file(self.model, "memory.txt"), self.path("memory.txt"))
        if self.options.can:
            add_can(board)
        if self.options.usb_serial:
            add_usb_serial(board, self.options.usb_serial)
        with open(self.path("board.dtb"), "wb") as file:
            file.write(board.to_bytes())
        lines = [f"DEVICE_CPU_FREQ {CPU_MHZ}", "DEBUG_FUNC_ENABLE_SKIP_CLOCK 1", "DEBUG_FUNC_REAL_TIME 1",
                 "DEVICE_CONFIG_ARMV8A_JIT 1", "DEVICE_CONFIG_DEVICE_TICK_SKIP 1", "DEVICE_CONFIG_ARMV8A_AARCH32_EL0 1",
                 "DEVICE_CONFIG_DEVICE_TREE board.dtb", "DEVICE_CONFIG_SDCARD_IMAGE card.img"]
        if cable_port is not None:
            lines.append(f"{self.model.cable} {cable_port}")
        if wifi_port is not None:
            lines.append(f"DEVICE_CONFIG_WIFI_TCP_PORT {wifi_port}")
        if self.options.screen is not None:
            lines.append(f"DEVICE_CONFIG_SCREEN_VNC_PORT {self.options.screen}")
        with open(self.path("device.txt"), "w") as file:
            file.write("\n".join(lines) + "\n")

    def ports(self):
        options = self.options
        if self.nerves:
            return None, None
        cable = options.cable_port
        wifi = None
        if options.wifi:
            wifi = options.wifi_port
            if wifi is None and not options.no_network:
                wifi = free_port()
                while wifi == cable:
                    wifi = free_port()
            if wifi is not None and wifi == cable:
                raise BootError("--wifi-port and --cable-port need different ports")
        elif not cable and not (options.can and options.no_network):
            cable = free_port()
        return cable, wifi

    def start_network(self, cable_port, wifi_port):
        options = self.options
        if cable_port is not None and (options.wifi or options.no_network):
            say(f"the cable of the Ethernet chip is 127.0.0.1:{cable_port}")
        if options.no_network:
            if wifi_port is not None:
                say(f"the cable of the Wi-Fi chip is 127.0.0.1:{wifi_port}")
            return
        cable_port = wifi_port if options.wifi else cable_port
        command = [sys.executable, options.network, f"127.0.0.1:{cable_port}", "--forward", f"{options.ssh_port}:22"]
        self.network = subprocess.Popen(command, stdin=subprocess.DEVNULL)
        try:
            self.network.wait(0.5)
        except subprocess.TimeoutExpired:
            say(f"when the system is up: ssh -p {options.ssh_port} <user>@127.0.0.1")
            return
        raise BootError(f"the network does not start; is the port {options.ssh_port} in use? --ssh-port has another one")

    def run(self):
        """Starts it, and again when it restarts. The exit status"""
        self.prepare()
        ports = self.ports()
        self.write_files(*ports)
        self.start_network(*ports)
        try:
            shutdown = "poweroff in IEx" if self.nerves else "sudo poweroff"
            say(f"Ctrl+C is as if the power was cut; {shutdown} ends the system as it should")
            while True:
                status = self.run_once()
                if status == STATUS_OFF:
                    say("the system is off")
                    return 0
                if status == STATUS_CUT:
                    say("the power is cut")
                    return 0
                if status != STATUS_RESTART:
                    with open(self.path("athrill.log"), errors="replace") as log:
                        print("".join(log.readlines()[-3:]), end="")
                    say(f"Athrill ended with the status {status}; all its messages are in {self.path('athrill.log')}")
                    return 1
                say("the system starts again")
                self.write_files(*ports)
        finally:
            if self.network is not None:
                self.network.terminate()
                self.network.wait()

    def run_once(self):
        command = [os.path.abspath(self.options.athrill), "-c4", "-m", "memory.txt", "-d", "device.txt",
                   "-t", "100000000000000", "system.elf"]
        with open(self.path("athrill.log"), "w") as log:
            process = subprocess.Popen(command, cwd=self.directory, stderr=log)
            interrupted = False
            while True:
                try:
                    status = process.wait()
                    return STATUS_CUT if interrupted else status
                except KeyboardInterrupt:
                    interrupted = True			# Athrill has got it, too


def ask_password(user):
    password = getpass.getpass(f"A password for {user} on the machine: ")
    if not password or getpass.getpass("Again: ") != password:
        raise BootError("the passwords are empty or not the same")
    return password


def free_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def parse():
    parser = argparse.ArgumentParser(description="Starts Raspberry Pi OS (64-bit) or Nerves from an SD card image on "
                                     "Athrill's Raspberry Pi. The image itself is only read.")
    parser.add_argument("image", nargs="?", help="the image of the whole card, or an .img.xz; without it the copy goes on")
    parser.add_argument("--board", choices=boards.BOARDS, default="zero2w", help="the Raspberry Pi: Zero 2 W, 4 or 5 (%(default)s)")
    parser.add_argument("--nerves", action="store_true",
                        help="boot Nerves without networking, with IEx on serial (or the screen on Pi 4)")
    parser.add_argument("--dir", default="raspberry-pi", help="where the copy and the other files are (%(default)s)")
    parser.add_argument("--fresh", action="store_true", help="makes a new copy; what was done on the old one is lost")
    parser.add_argument("--user", help="for an image without a user: its name; the password is asked, and ssh is on")
    parser.add_argument("--size", type=int, default=8, metavar="GB", help="a smaller card gets as large as this (%(default)s)")
    parser.add_argument("--athrill", default=PROGRAM, help="the program (%(default)s)")
    parser.add_argument("--ssh-port", type=int, default=2222, help="the port of 127.0.0.1 that leads to ssh (%(default)s)")
    parser.add_argument("--screen", type=int, nargs="?", const=5901, metavar="PORT",
                        help="a display for a VNC viewer at this port of 127.0.0.1 (%(const)s), with keyboard and mouse")
    parser.add_argument("--wifi", action="store_true", help="use Wi-Fi for networking and ssh, with Ethernet disconnected unless --cable-port is given")
    parser.add_argument("--can", action="store_true", help="MCP2515 on SPI0 CE1, 16 MHz, interrupt on GPIO 24")
    parser.add_argument("--seed", type=int, metavar="NUMBER", help="makes the random numbers and the addresses from "
                        "this number, to repeat a run; another one for each machine; never for a machine that makes keys")
    parser.add_argument("--no-network", action="store_true", help="skip the network program, with --wifi use --wifi-port for a cable of your own")
    parser.add_argument("--bluetooth", action="store_true", help="on-board Bluetooth on PL011, console on ttyS0")
    parser.add_argument("--usb-serial", metavar="BUS", help="a USB serial adapter, /dev/ttyACM0, whose other end is on this bus between machines")
    parser.add_argument("--cable-port", type=int, help="Ethernet cable port, with --wifi for a separate program")
    parser.add_argument("--wifi-port", type=int, help="Wi-Fi cable port with --wifi (a free one for the network program)")
    parser.add_argument("--network", default=NETWORK, help="ethernet_user.py of athrill-device (%(default)s)")
    options = parser.parse_args()
    if options.nerves:
        if options.screen is not None and options.board != "pi4":
            parser.error("with --nerves, --screen is for the Pi 4 (rpi4)")
        if (options.user is not None or options.wifi or options.bluetooth or options.can
                or options.cable_port is not None):
            parser.error("--nerves does not support user provisioning, networking, Bluetooth or CAN")
        options.no_network = True
    model = boards.BOARDS[options.board]
    for name in boards.ZERO2W.options + boards.PI5.options:
        if name not in model.options and getattr(options, name) not in (None, False):
            parser.error(f"--{name.replace('_', '-')} is not there for the {model.title}")
    if options.wifi_port is not None:
        if not options.wifi:
            parser.error("--wifi-port needs --wifi")
        if not 1 <= options.wifi_port <= 65535:
            parser.error("--wifi-port must be between 1 and 65535")
    return options


def main():
    options = parse()
    try:
        for file in [options.athrill] + ([] if options.no_network else [options.network]):
            if not os.path.isfile(file):
                raise BootError(f"there is no {file}")
        return Machine(options).run()
    except (BootError, card.CardError, DevicetreeError, OSError) as error:
        say(f"ERROR: {error}")
        return 1
    except KeyboardInterrupt:
        return 1


if __name__ == "__main__":
    sys.exit(main())
