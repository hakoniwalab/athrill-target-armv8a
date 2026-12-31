#!/usr/bin/env python3
"""tools/raspberry_pi_os without a card: images, Devicetrees and settings that are made here.

Expected values come from the formats' documents. What the tool does with the overlays of the
real Raspberry Pi OS was compared with its own dtmerge (docs/testing.md).

SPDX-License-Identifier: MIT
"""
import contextlib
import io
import lzma
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import types
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools", "raspberry_pi_os"))

import boot					# noqa: E402
import card					# noqa: E402
import first_user				# noqa: E402
from devicetree import Devicetree, DevicetreeError, Node	# noqa: E402
from settings import Settings			# noqa: E402

START = 64					# the partition's first sector


def long_entries(name, short, attributes, cluster, size):
    checksum = 0
    for byte in short:
        checksum = ((checksum >> 1) | (checksum << 7)) & 0xFF
        checksum = (checksum + byte) & 0xFF
    units = [ord(c) for c in name] + [0]
    units += [0xFFFF] * (-len(units) % 13)
    pieces = [units[i:i + 13] for i in range(0, len(units), 13)]
    entries = b""
    for i, piece in reversed(list(enumerate(pieces, 1))):
        data = struct.pack("<13H", *piece)
        entries += bytes((i | (0x40 if i == len(pieces) else 0),)) + data[:10] + bytes((15, 0, checksum)) + data[10:22] \
            + b"\0\0" + data[22:]
    return entries + short + struct.pack("<B8xHHHHI", attributes, cluster >> 16, 0, 0, cluster & 0xFFFF, size)


def make_image(path, wide, files, overlays=()):
    """A card with FAT32 (1 sector a cluster) or FAT16 (2); the clusters of a file are every second one."""
    per_cluster, clusters, reserved = (1, 66000, 32) if wide else (2, 5000, 4)
    fat_size = -(-(clusters + 2) * (4 if wide else 2) // 512)
    root_entries = 0 if wide else 64
    data = reserved + 2 * fat_size + root_entries * 32 // 512
    size = data + clusters * per_cluster
    fat, disk, following = [0] * (clusters + 2), {}, 3
    end = 0x0FFFFFFF if wide else 0xFFFF

    def store(content):
        nonlocal following
        places = []
        for at in range(0, len(content), per_cluster * 512):
            places.append(following)
            disk[following] = content[at:at + per_cluster * 512]
            following += 2
        for one, other in zip(places, places[1:] + [end]):
            fat[one] = other
        return places[0] if places else 0

    directory = b"".join(long_entries(name, f"F{i:07}BIN".encode(), 0x20, store(content), len(content))
                         for i, (name, content) in enumerate(overlays))
    root = b"BOOT       " + bytes((8,)) + bytes(20)
    root += b"\xe5" + bytes(31)
    root += b"OVERLAYS   " + struct.pack("<B8xHHHHI", 0x10, 0, 0, 0, store(directory.ljust(512, b"\0")), 0)
    for i, (name, content) in enumerate(files):
        root += long_entries(name, f"G{i:07}BIN".encode(), 0x20, store(content), len(content))
    head = struct.pack("<3s8sHBHBHHBHHHII", b"\xeb\0\x90", b"TEST", 512, per_cluster, reserved, 2, root_entries, 0, 0xF8,
                       0 if wide else fat_size, 63, 255, START, size)
    if wide:
        root_cluster = store(root.ljust((len(root) // 512 + 2) * 512, b"\0"))
        head += struct.pack("<IHHI", fat_size, 0, 0, root_cluster)
    image = bytearray((START + size) * 512)
    image[446:462] = struct.pack("<B3sB3sII", 0, b"", 0x0C if wide else 0x0E, b"", START, size)
    image[510:512] = b"\x55\xaa"
    partition = memoryview(image)[START * 512:]
    partition[:len(head)] = head
    partition[510:512] = b"\x55\xaa"
    table = struct.pack(f"<{len(fat)}{'I' if wide else 'H'}", *fat)
    for i in range(2):
        partition[(reserved + i * fat_size) * 512:][:len(table)] = table
    if not wide:
        partition[(reserved + 2 * fat_size) * 512:][:len(root)] = root
    for cluster, content in disk.items():
        partition[(data + (cluster - 2) * per_cluster) * 512:][:len(content)] = content
    partition.release()
    with open(path, "wb") as file:
        file.write(image)


def cells(*values):
    return struct.pack(f">{len(values)}I", *values)


def tree(name, properties=None, *children):
    node = Node(name)
    node.properties = dict(properties or {})
    node.children = list(children)
    return node


def blob(root):
    made = Devicetree.__new__(Devicetree)
    made.root, made.reserved, made.boot_cpu = root, [(0, 0x1000)], 0
    return made.to_bytes()


def base_blob():
    return blob(tree("", {"#address-cells": cells(1), "#size-cells": cells(1)},
        tree("aliases", {"serial0": b"/soc/serial@7e201000\0"}),
        tree("chosen", {"bootargs": b"from=dtb\0"}),
        tree("memory@0", {"reg": cells(0, 0)}),
        tree("soc", {"compatible": b"simple-bus\0", "#address-cells": cells(1), "#size-cells": cells(1),
                     "ranges": cells(0x7E000000, 0x3F000000, 0x1000000)},
            tree("serial@7e201000", {"reg": cells(0x7E201000, 0x200), "status": b"okay\0"}),
            tree("spi@7e204000", {"reg": cells(0x7E204000, 0x200), "status": b"disabled\0", "phandle": cells(5)}),
            tree("mmc@7e300000", {"reg": cells(0x7E300000, 0x100)}),
            tree("mmcnr@7e300000", {"reg": cells(0x7E300000, 0x100)}),
            tree("usb@7e980000", {"reg": cells(0x7E980000, 0x10000), "phandle": cells(6)}),
            tree("fb", {"status": b"okay\0"}),
            tree("gpio@7e200000", {"reg": cells(0x7E200000, 0xB4), "phandle": cells(7)})),
        tree("user", {"for": cells(7)}),
        tree("__symbols__", {"spi0": b"/soc/spi@7e204000\0", "gpio": b"/soc/gpio@7e200000\0", "uart": b"/soc/serial@7e201000\0",
                             "usb": b"/soc/usb@7e980000\0"}),
        tree("__overrides__", {"spi": cells(5) + b"status\0", "speed": cells(5) + b"spi-max-frequency:0\0"})))


def pi4_blob():
    """The nodes that a Raspberry Pi 4 has on buses of their own, whose addresses have two cells"""
    root = Devicetree(base_blob()).root
    root.properties["#address-cells"] = cells(2)
    soc = root.child("soc")
    soc.properties = {"compatible": b"simple-bus\0", "#address-cells": cells(1), "#size-cells": cells(1),
                      "ranges": cells(0x7E000000, 0, 0xFE000000, 0x1800000, 0x7C000000, 0, 0xFC000000, 0x2000000)}
    soc.children += [tree("avs-monitor@7d5d2000", {"reg": cells(0x7D5D2000, 0xF00)}), tree("i2c@7e205600", {"reg": cells(0x7E205600, 0x200)})]
    emmc2 = {"compatible": b"brcm,bcm2711-emmc2\0", "reg": cells(0, 0x7E340000, 0x100), "status": b"okay\0"}
    root.children += [
        tree("emmc2bus", {"compatible": b"simple-bus\0", "#address-cells": cells(2), "#size-cells": cells(1),
                          "ranges": cells(0, 0x7E000000, 0, 0xFE000000, 0x1800000)}, tree("mmc@7e340000", emmc2)),
        tree("scb", {"compatible": b"simple-bus\0", "#address-cells": cells(2), "#size-cells": cells(2),
                     "ranges": cells(0, 0x7C000000, 0, 0xFC000000, 0, 0x3800000, 6, 0, 6, 0, 0, 0x40000000)},
             tree("pcie@7d500000", {"reg": cells(0, 0x7D500000, 0, 0x9310)}),
             tree("ethernet@7d580000", {"reg": cells(0, 0x7D580000, 0, 0x10000), "status": b"okay\0"}),
             tree("dma@7e007b00", {"reg": cells(0, 0x7E007B00, 0, 0x400)}))]
    return blob(root)


def can_blob():
    return blob(tree("", {},
        tree("fragment@0", {"target": cells(0xffffffff)},
            tree("__overlay__", {}, tree("mcp2515@1", {"compatible": b"microchip,mcp2515\0", "reg": cells(1),
                 "phandle": cells(1), "interrupts": cells(25, 8), "clocks": cells(2)}))),
        tree("fragment@1", {"target-path": b"/\0"},
            tree("__overlay__", {}, tree("can1_osc", {"phandle": cells(2), "clock-frequency": cells(8000000)}))),
        tree("__fixups__", {"spi0": b"/fragment@0:target:0\0"}),
        tree("__local_fixups__", {},
            tree("fragment@0", {}, tree("__overlay__", {}, tree("mcp2515@1", {"clocks": cells(0)}))),
            tree("__overrides__", {"oscillator": cells(0), "interrupt": cells(0)})),
        tree("__overrides__", {"oscillator": cells(2) + b"clock-frequency:0\0",
                               "interrupt": cells(1) + b"interrupts:0\0"})))


def w5500_blob():
    """An Ethernet chip below spi0, and its pins below gpio"""
    return blob(tree("", {},
        tree("fragment@0", {"target": cells(0xFFFFFFFF)},
            tree("__overlay__", {"status": b"okay\0"},
                tree("eth1@0", {"compatible": b"wiznet,w5500\0", "reg": cells(0), "pinctrl-0": cells(1), "phandle": cells(2),
                                "interrupt-parent": cells(0xFFFFFFFF), "interrupts": cells(25, 8)}))),
        tree("fragment@1", {"target": cells(0xFFFFFFFF)},
            tree("__overlay__", {"phandle": cells(3)},
                tree("eth1_pins", {"brcm,pins": cells(25), "phandle": cells(1)}))),
        tree("fragment@2", {"target": cells(2)}, tree("__dormant__", {"extra": b""})),
        tree("__symbols__", {"eth1": b"/fragment@0/__overlay__/eth1@0\0"}),
        tree("__fixups__", {"spi0": b"/fragment@0:target:0\0",
                            "gpio": b"/fragment@1:target:0\0/fragment@0/__overlay__/eth1@0:interrupt-parent:0\0"}),
        tree("__local_fixups__", {},
            tree("fragment@0", {}, tree("__overlay__", {}, tree("eth1@0", {"pinctrl-0": cells(0)}))),
            tree("fragment@2", {"target": cells(0)}),
            tree("__overrides__", {"int_pin": cells(0, 17), "cs": cells(0), "name": cells(0), "other": cells(0, 13)})),
        tree("__overrides__", {
            "int_pin": cells(2) + b"interrupts:0\0" + cells(1) + b"brcm,pins:0\0",
            "cs": cells(2) + b"reg:0\0",
            "extra": cells(0) + b"+2\0",
            "off": cells(0) + b"-1\0",
            "name": cells(2) + b"label\0",
            "other": cells(2) + b"other:0=\0" + cells(1)})))


def dwc2_blob():
    return blob(tree("", {},
        tree("fragment@0", {"target": cells(0xFFFFFFFF)},
            tree("__overlay__", {"dr_mode": b"otg\0", "phandle": cells(1)})),
        tree("__fixups__", {"usb": b"/fragment@0:target:0\0"}),
        tree("__local_fixups__", {}, tree("__overrides__", {"dr_mode": cells(0)})),
        tree("__overrides__", {"dr_mode": cells(1) + b"dr_mode\0"})))


class DevicetreeTest(unittest.TestCase):
    def merged(self, *parameters):
        base = Devicetree(base_blob())
        base.apply(Devicetree(w5500_blob()), parameters)
        return Devicetree(base.to_bytes())

    def test_blob(self):
        first = Devicetree(base_blob())
        self.assertEqual(first.reserved, [(0, 0x1000)])
        self.assertEqual(first.to_bytes(), base_blob())
        self.assertEqual(first.node("serial0").cells("reg"), [0x7E201000, 0x200])
        for damaged in (b"", b"no Devicetree at all", base_blob()[:200]):
            self.assertRaises(DevicetreeError, Devicetree, damaged)

    def test_overlay(self):
        result = self.merged()
        chip = result.node("/soc/spi@7e204000/eth1@0")
        self.assertEqual(result.node("/soc/spi@7e204000").text("status"), "okay")
        self.assertEqual(chip.cells("interrupt-parent"), [7])		# gpio keeps its phandle
        self.assertEqual(result.node("/user").cells("for"), [result.node("/soc/gpio@7e200000").phandle])
        self.assertEqual(chip.cells("pinctrl-0"), [result.node("/soc/gpio@7e200000/eth1_pins").phandle])
        self.assertNotIn("extra", chip.properties)
        self.assertEqual(result.symbol("eth1"), "/soc/spi@7e204000/eth1@0")

    def test_parameters(self):
        result = self.merged(("int_pin", "24"), ("cs", "1"), ("extra", "true"), ("name", "a"), ("other", "on"))
        chip = result.node("/soc/spi@7e204000/eth1@1")			# the address in the name follows
        pins = result.node("/soc/gpio@7e200000/eth1_pins")
        self.assertEqual((chip.cells("reg"), chip.cells("interrupts"), pins.cells("brcm,pins")), ([1], [24, 8], [24]))
        self.assertIn("extra", chip.properties)
        self.assertEqual((chip.text("label"), chip.cells("other")), ("a", [pins.phandle]))
        self.assertIsNone(self.merged(("off", "on")).node("/soc/gpio@7e200000/eth1_pins"))
        self.assertRaises(DevicetreeError, self.merged, ("int_pin", "x"))
        self.assertRaises(DevicetreeError, self.merged, ("unknown", "1"))

    def test_rules(self):
        from devicetree import set_by_rule
        node = tree("x@1", {"a": cells(1, 2), "reg": cells(1), "on": b""})
        for rule, value in (("a:4", "0x10"), ("p:0", "up"), ("b;2", "258"), ("c.1", "7"), ("d#0", "-1"), ("on?", "off"), ("new?", "yes"),
                            ("not!", "off"), ("e[", "0a0b"), ("f:0=9", "on"), ("g:0{low=1,'high'=2,3}", "high"),
                            ("h:0{low=1,3}", "other"), ("status", "on"), ("vendor,x.y:0", "4"), ("reg:0", "26")):
            set_by_rule(node, rule, value)
        self.assertEqual(node.name, "x@1a")
        expected = {"a": cells(1, 16), "reg": cells(26), "p": cells(2), "b": b"\0\0\1\2", "c": b"\0\7", "d": b"\xff" * 8, "new": b"",
                    "not": b"", "e": b"\x0a\x0b", "f": cells(9), "g": cells(2), "h": cells(3), "status": b"okay\0",
                    "vendor,x.y": cells(4)}
        self.assertEqual(node.properties, expected)

    def test_missing_label(self):
        base = Devicetree(base_blob())
        del base.root.child("__symbols__").properties["spi0"]
        with self.assertRaisesRegex(DevicetreeError, "spi0"):
            base.apply(Devicetree(w5500_blob()))


class CardTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = os.path.join(directory.name, "card.img")
        self.long = bytes(range(256)) * 11 + b"end"

    def test_reading(self):
        for wide in (True, False):
            make_image(self.path, wide, [("config.txt", b"a=1\n"), ("Initramfs-with-a-long-name.gz", self.long), ("ssh", b"")],
                       [("disable-bt.dtbo", self.long)])
            with card.BootPartition(self.path) as partition:
                self.assertEqual(partition.wide, wide)
                self.assertEqual(partition.read("CONFIG.TXT"), b"a=1\n")
                self.assertEqual(partition.read("initramfs-with-a-long-name.gz"), self.long)
                self.assertEqual(partition.read("overlays/disable-bt.dtbo"), self.long)
                self.assertEqual(partition.read("ssh"), b"")
                self.assertFalse(partition.exists("overlays") or partition.exists("none/x") or partition.exists("boot"))
                self.assertRaises(card.CardError, partition.read, "nothing")

    def test_adding(self):
        for wide in (True, False):
            make_image(self.path, wide, [("config.txt", b"a=1\n")])
            with card.BootPartition(self.path, writable=True) as partition:
                partition.add_file("userconf.txt", self.long)
                partition.add_file("ssh", b"")
                self.assertRaises(card.CardError, partition.add_file, "SSH", b"")
            with card.BootPartition(self.path) as partition:
                self.assertEqual(partition.read("userconf.txt"), self.long)
                self.assertEqual((partition.read("ssh"), partition.read("config.txt")), (b"", b"a=1\n"))
                both = partition._read(partition.fat_at, 2 * partition.fat_size)
                self.assertEqual(both[:partition.fat_size], both[partition.fat_size:])

    def test_wrong_images(self):
        for content in (b"", bytes(1 << 20), bytes(510) + b"\x55\xaa" + bytes(4096)):
            with open(self.path, "wb") as file:
                file.write(content)
            self.assertRaises(card.CardError, card.BootPartition, self.path)

    def test_autoboot(self):
        # Put the bootstrap FAT *after* the kernel FAT on disk, but first in the MBR.
        for slot, trial in ((2, 3), (3, 2)):
            make_image(self.path, False, [("kernel8.img", b"kernel")])
            config = f"[all]\ntryboot_a_b=1\nboot_partition = {slot} # boot\n[tryboot]\nboot_partition={trial}\n"
            make_image(self.path + ".auto", False, [("autoboot.txt", config.encode())])
            with open(self.path + ".auto", "rb") as other, open(self.path, "r+b") as disk:
                other.seek(START * 512)
                offset = disk.seek(0, os.SEEK_END) // 512
                shutil.copyfileobj(other, disk)
                disk.seek(446)
                entry = disk.read(16)
                disk.seek(446 + 16 * (slot - 1))
                disk.write(entry)
                disk.seek(446 + 8)
                disk.write(struct.pack("<I", offset))
            with card.BootPartition(self.path) as default:
                self.assertTrue(default.exists("autoboot.txt"))
            with card.BootPartition(self.path, autoboot=True) as booted:
                self.assertEqual(booted.number, slot)
                self.assertEqual(booted.read("kernel8.img"), b"kernel")

    def test_bad_autoboot(self):
        for value in (b"0", b"-1", b"missing", b"5", b"2"):
            make_image(self.path, False, [("autoboot.txt", b"boot_partition=" + value)])
            with self.assertRaises(card.CardError):
                card.BootPartition(self.path, autoboot=True)

    def test_copy(self):
        content = bytes(card.CHUNK) + b"x" * 100 + bytes(2 * card.CHUNK)
        for name in ("a.img", "a.img.xz"):
            source, target = (os.path.join(os.path.dirname(self.path), n) for n in (name, "copy"))
            with (lzma.open if name.endswith("xz") else open)(source, "wb") as file:
                file.write(content)
            card.copy_image(source, target, len(content) + 512)
            with open(target, "rb") as file:
                self.assertEqual(file.read(), content + bytes(512))
            with open(target, "r+b") as file:			# the copy is another file
                file.write(b"changed")
            with (lzma.open if name.endswith("xz") else open)(source, "rb") as file:
                self.assertEqual(file.read(), content)


class Files:
    """A partition with these files"""

    def __init__(self, **files):
        self.files = {name.replace("_", "."): content for name, content in files.items()}

    def exists(self, name):
        return name in self.files

    def read_text(self, name):
        return self.files[name]


class SettingsTest(unittest.TestCase):
    def test_config(self):
        settings = Settings(Files(config_txt="""
            # a comment
            dtparam=audio=on,i2c_arm
            dtoverlay=gpio-fan,gpiopin=14,label="a,b"   # and one here
            dtparam=temp=60000
            dtoverlay=
            dtparam=spi=on
            [pi4]
            kernel=other.img
            [PI02]
            os_prefix=new/
            [cm4]
            dtoverlay=dwc2
            [all]
            include more.txt
            auto_initramfs=1
            """, more_txt="[none]\ndtoverlay=x\n[all]\ndtoverlay=y\n", **{"new/initramfs8": ""}))
        self.assertEqual((settings.kernel, settings.devicetree), ("new/kernel8.img", "new/bcm2710-rpi-zero-2-w.dtb"))
        self.assertEqual(settings.overlay_file("y"), "new/overlays/y.dtbo")
        self.assertEqual(settings.initramfs_file, "new/initramfs8")
        self.assertEqual([o.name for o in settings.overlays], ["gpio-fan", "y"])
        fan = settings.overlays[0]
        self.assertEqual(fan.parameters, [("gpiopin", "14"), ("label", "a,b")])
        self.assertEqual(settings.parameters, [(None, "audio", "on"), (None, "i2c_arm", "true"), (fan, "temp", "60000"),
                                               (None, "spi", "on")])

    def test_pi5_kernel(self):
        files = Files(config_txt="os_prefix=new/\nauto_initramfs=1")
        files.files.update({"new/kernel8.img": "", "new/initramfs8": "", "kernel_2712.img": ""})
        settings = Settings(files, board=boot.boards.PI5)
        self.assertEqual((settings.kernel, settings.initramfs_file), ("new/kernel8.img", "new/initramfs8"))
        files.files.update({"new/kernel_2712.img": "", "new/initramfs_2712": ""})
        self.assertEqual((settings.kernel, settings.initramfs_file), ("new/kernel_2712.img", "new/initramfs_2712"))
        self.assertEqual(Settings(files, board=boot.boards.PI4).kernel, "new/kernel8.img")
        files.files["config.txt"] += "\n[pi5]\nkernel=other.img"
        self.assertEqual(Settings(files, board=boot.boards.PI5).kernel, "new/other.img")

    def test_command_line(self):
        for text, expected in (("console=serial0,115200 root=x\nnot this", "console=ttyAMA0,115200 root=x"),
                               ("  # UART\r\n\r\n# root\nroot=/dev/mmcblk0p5 rootwait console=serial0,115200 quiet\n",
                                "root=/dev/mmcblk0p5 rootwait console=ttyAMA0,115200 quiet"),
                               ("console=tty1 quiet", "console=ttyAMA0,115200 console=tty1 quiet")):
            self.assertEqual(Settings(Files(cmdline_txt=text)).command_line, expected)


class PasswordTest(unittest.TestCase):
    def test_hash(self):
        # the first is one of the specification's; all are what the C library's crypt() gives
        for word, salt, expected in (
                ("Hello world!", "saltstring",
                 "svn8UoSVapNtMuq1ukKS4tPQd8iKwSMHWjl/O817G3uBnIFNjnQJuesI68u4OTLiBFdcbYEdFCoEOfaS35inz1"),
                ("x" * 100, "0123456789abcdef",
                 "hdKQR3U1ofzUBt70lpJrj9gRNuOHUPP5vMHbJtWeAVw9d3x7kUXPRZHmXi8rquaE8P8IDbMUrlAn6yB.w0e9w1")):
            self.assertEqual(first_user.sha512_crypt(word, salt), f"$6${salt}${expected}")

    def test_names(self):
        self.assertTrue(first_user.is_name("pi") and first_user.is_name("a-1"))
        self.assertFalse(any(first_user.is_name(name) for name in ("", "root", "Pi", "1a", "a b", "a:b", "x" * 40)))


def kernel(size=0x1000):
    return struct.pack("<IIQQQ", 0, 0, 0, size, 0).ljust(56, b"\0") + b"ARM\x64" + bytes(64)


class BootTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = directory.name
        self.image = os.path.join(self.directory, "my.img")

    def make_card(self, **changes):
        files = {"config.txt": b"dtoverlay=vc4-kms-v3d\ndtparam=speed=5\ndtoverlay=absent\ninitramfs i followkernel\n",
                 "cmdline.txt": b"console=serial0,115200 root=x\n", "kernel8.img": kernel(), "i": b"initramfs",
                 "bcm2710-rpi-zero-2-w.dtb": base_blob()}
        files.update(changes)
        make_image(self.image, True, [(name, data) for name, data in files.items() if data is not None],
                   [("vc4-kms-v3d.dtbo", blob(tree(""))), ("w5500.dtbo", w5500_blob()), ("disable-bt.dtbo", blob(tree(""))), ("dwc2.dtbo", dwc2_blob()),
                    ("mcp2515-can1.dtbo", can_blob())])

    def program(self, screen=False, can=False, bluetooth=False, wifi=False, seed=None, board=None,
                model=boot.boards.ZERO2W, nerves=False):
        with contextlib.redirect_stdout(io.StringIO()) as output, card.BootPartition(self.image) as partition:
            data = boot.make_program(partition, screen, can, bluetooth=bluetooth, wifi=wifi, seed=seed,
                                     board=board, model=model, nerves=nerves)
        entry, offset, count = struct.unpack("<QQ", data[24:40]) + struct.unpack("<H", data[56:58])
        segments = {}
        for i in range(count):
            at, address, size = struct.unpack("<8xQ8xQQ", data[offset + 56 * i:][:40])
            segments[address] = data[at:at + size]
        return entry, segments, output.getvalue()

    def test_program(self):
        self.make_card()
        entry, segments, output = self.program()
        self.assertEqual((entry, sorted(segments)), (0, [0, 0x100000, 0x200000, 0x8000000]))
        self.assertEqual((segments[0x200000], segments[0x8000000]), (kernel(), b"initramfs"))
        self.assertEqual(segments[0][0xD8:0xF8], bytes(32))			# where the other cores wait
        result = Devicetree(segments[0x100000])
        chosen = result.node("/chosen")
        self.assertEqual(chosen.text("bootargs"), "from=dtb console=ttyAMA0,115200 root=x")
        self.assertEqual(chosen.cells("linux,initrd-start") + chosen.cells("linux,initrd-end"), [0x8000000, 0x8000009])
        self.assertEqual(result.node("/memory@0").cells("reg"), [0, 448 << 20])
        self.assertEqual(result.node("/system").cells("linux,revision"), [0x902120])
        self.assertEqual(result.node("/soc/mmcnr@7e300000").text("status"), "disabled")	# Wi-Fi is opt-in
        self.assertEqual(result.node("/soc/serial@7e201000").text("status"), "okay")
        self.assertNotIn("status", result.node("/soc/gpio@7e200000").properties)
        self.assertEqual(result.node("/soc/spi@7e204000").cells("spi-max-frequency"), [5])
        self.assertEqual(len(result.node("/soc/spi@7e204000/eth1@0").properties["local-mac-address"]), 6)
        self.assertIn("vc4-kms-v3d is left out", output)
        self.assertIn("absent has no effect", output)
        self.assertNotEqual(chosen.properties["rng-seed"], Devicetree(self.program()[1][0x100000]).node("/chosen").properties["rng-seed"])

    def test_nerves_serial(self):
        make_image(self.image, False, [("kernel8.img", kernel()), ("bcm2710-rpi-zero-2-w.dtb", base_blob()),
                                      ("cmdline.txt", b"# notes\nroot=/dev/mmcblk0p5 console=serial0,115200\n")])
        with mock.patch.object(sys, "argv", ["boot.py", "--nerves", "--size", "0", "--dir", self.directory, self.image]):
            options = boot.parse()
        self.assertTrue(options.no_network)
        machine = boot.Machine(options)
        self.assertEqual(machine.ports(), (None, None))
        with contextlib.redirect_stdout(io.StringIO()) as output:
            machine.prepare()
            machine.write_files(*machine.ports())
        self.assertIn("IEx on ttyAMA0", output.getvalue())
        tree = Devicetree(self.program(nerves=True)[1][0x100000])
        self.assertEqual(tree.node("/chosen").text("bootargs"), "from=dtb root=/dev/mmcblk0p5 console=ttyAMA0,115200")
        with open(machine.path("device.txt")) as file:
            self.assertNotIn("TCP_PORT", file.read())
        with self.assertRaisesRegex(boot.BootError, "disable-bt"):
            self.program()  # The regular launcher still requests its overlays.

    def test_nerves_pi4(self):
        model = boot.boards.PI4
        files = [("kernel8.img", kernel()), (model.devicetree, pi4_blob()),
                 ("config.txt", b"dtoverlay=dwc2\n"),
                 ("cmdline.txt", b"# slot B\nconsole=tty1 console=serial0,115200 root=/dev/mmcblk0p6 quiet\n")]
        make_image(self.image, True, files, [("miniuart-bt.dtbo", blob(tree(""))), ("dwc2.dtbo", dwc2_blob())])
        expected = "from=dtb console=tty1 console=ttyAMA0,115200 root=/dev/mmcblk0p6 quiet"
        for screen in (False, True):
            with self.subTest(screen=screen):
                _, segments, output = self.program(model=model, screen=screen, nerves=True)
                system = Devicetree(segments[0x100000])
                self.assertEqual(system.node("/chosen").text("bootargs"), expected if screen else expected + " -- -c ttyAMA0")
                self.assertIn("IEx on tty1 (VNC)" if screen else "IEx on ttyAMA0", output)
                usb = system.node("/soc/usb@7e980000")
                if screen:
                    self.assertEqual(usb.text("dr_mode"), "host")
                else:
                    self.assertEqual(usb.text("status"), "disabled")

    def test_nerves_pi5(self):
        model = boot.boards.PI5
        debug = b"/soc@107c000000/serial@7d001000\0"
        rp1 = b"/axi/pcie@1000120000/rp1/serial@30000\0"
        root = tree("", {"#address-cells": cells(2), "#size-cells": cells(2)},
            tree("aliases", {"serial0": rp1, "serial10": debug}),
            tree("axi", {"#address-cells": cells(2)}, tree("pcie@1000120000", {},
                tree("rp1", {}, tree("serial@30000", {"status": b"disabled\0"})))),
            tree("soc@107c000000", {}, tree("serial@7d001000", {"status": b"okay\0"})))
        args = b"# slot A\nconsole=tty1 console=serial0,115200 root=/dev/mmcblk0p5 quiet\n"
        make_image(self.image, True, [("kernel8.img", kernel()), (model.devicetree, blob(root)), ("cmdline.txt", args)])
        _, segments, output = self.program(model=model, nerves=True)
        system = Devicetree(segments[0x100000])
        self.assertEqual(system.node("/chosen").text("bootargs"),
                         "console=tty1 console=ttyAMA10,115200 root=/dev/mmcblk0p5 quiet -- -c ttyAMA10")
        self.assertIn("IEx on ttyAMA10", output)
        self.assertEqual(system.node("serial0").text("status"), "disabled")
        root.child("aliases").properties["serial10"] = rp1
        make_image(self.image, True, [("kernel8.img", kernel()), (model.devicetree, blob(root))])
        with self.assertRaisesRegex(boot.BootError, "serial10.*ttyAMA10"):
            self.program(model=model, nerves=True)

    def test_nerves_no_pl011(self):
        dt = Devicetree(base_blob())
        dt.node("/aliases").set_text("serial0", "/soc/serial@7e215040")
        make_image(self.image, False, [("kernel8.img", kernel()), (boot.boards.ZERO2W.devicetree, dt.to_bytes())])
        with self.assertRaisesRegex(boot.BootError, "PL011"):
            self.program(nerves=True)

    def test_nerves_options(self):
        with mock.patch.object(sys, "argv", ["boot.py", "--nerves", "--board", "pi4", "--screen"]):
            options = boot.parse()
        self.assertEqual(options.screen, 5901)
        self.assertTrue(options.no_network)
        for args in (["--wifi"], ["--user", "me"], ["--screen"], ["--wifi-port", "4242"],
                     ["--bluetooth"], ["--can"], ["--cable-port", "4242"], ["--board", "pi5", "--screen"]):
            with mock.patch.object(sys, "argv", ["boot.py", "--nerves", *args]), \
                    contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
                boot.parse()
            self.assertEqual(error.exception.code, 2)

    def test_wifi_board(self):
        with open(boot.board_file(boot.boards.ZERO2W, "board.dtb"), "rb") as file:
            board = Devicetree(file.read())
        host = board.node("/mmcnr@3f300000")
        self.assertEqual(host.cells("reg"), [0, 0x3F300000, 0, 0x100])
        self.assertEqual(host.cells("interrupts"), [2, 30])
        self.assertEqual(host.cells("dmas")[-1], 11)
        self.assertEqual(board.node("/mmc@3f202000").cells("dmas")[-1], 13)
        self.assertEqual(host.cells("clocks"), board.node("/emmc-clock").cells("phandle"))
        self.assertNotIn("local-mac-address", host.child("card").properties)
        self.assertEqual(board.node("/emmc-clock").cells("clock-frequency"), [200000000])
        ethernet = board.node("/ethernet@3f500000")
        self.assertEqual(ethernet.cells("reg"), [0, 0x3F500000, 0, 0x200])
        self.assertEqual(ethernet.cells("interrupts"), [2, 31])

    def test_wifi(self):
        for args, enabled in (([], False), (["--wifi"], True)):
            with mock.patch.object(sys, "argv", ["boot.py", *args]):
                self.assertEqual(boot.parse().wifi, enabled)
        self.make_card()
        for wifi in (False, True):
            soc = Devicetree(self.program(wifi=wifi)[1][0x100000]).node("/soc")
            self.assertEqual(soc.child("mmc@7e300000").text("status"), "disabled")
            self.assertEqual(soc.child("mmcnr@7e300000").text("status"), "" if wifi else "disabled")
        self.make_card(**{"config.txt": b"dtoverlay=disable-wifi\n"})
        with self.assertRaisesRegex(boot.BootError, "disable-wifi"):
            self.program(wifi=True)

    def test_wifi_cables(self):
        self.make_card()
        shutil.copyfile(self.image, os.path.join(self.directory, "card.img"))
        for args, ethernet, wifi, network in (
            ([], 21000, None, 21000),
            (["--cable-port", "21001"], 21001, None, 21001),
            (["--wifi"], None, 21000, 21000),
            (["--wifi", "--wifi-port", "21002"], None, 21002, 21002),
            (["--wifi", "--cable-port", "21001"], 21001, 21000, 21000),
            (["--wifi", "--no-network"], None, None, None),
            (["--wifi", "--no-network", "--wifi-port", "21002"], None, 21002, None),
            (["--wifi", "--no-network", "--cable-port", "21001", "--wifi-port", "21002"], 21001, 21002, None),
            (["--can", "--no-network"], None, None, None),
        ):
            with self.subTest(args=args), mock.patch.object(sys, "argv", ["boot.py", *args]), \
                    mock.patch("boot.free_port", return_value=21000), mock.patch("subprocess.Popen") as process, \
                    contextlib.redirect_stdout(io.StringIO()):
                options = boot.parse()
                options.dir = self.directory
                machine = boot.Machine(options)
                self.assertEqual(machine.ports(), (ethernet, wifi))
                with mock.patch.object(machine, "run_once", return_value=boot.STATUS_OFF):
                    process.return_value.wait.side_effect = [subprocess.TimeoutExpired("network", 0.5), 0]
                    self.assertEqual(machine.run(), 0)
                with open(machine.path("device.txt")) as file:
                    ports = [line.strip() for line in file if "_TCP_PORT" in line]
                expected = []
                if ethernet:
                    expected.append(f"DEVICE_CONFIG_W5500_TCP_PORT {ethernet}")
                if wifi:
                    expected.append(f"DEVICE_CONFIG_WIFI_TCP_PORT {wifi}")
                self.assertEqual(ports, expected)
                with open(machine.path("system.elf"), "rb") as file:
                    program = file.read()
                offset, size = struct.unpack_from("<Q16xQ", program, 64 + 56 + 8)
                tree = Devicetree(program[offset:offset + size])
                chip = tree.node("/soc/spi@7e204000/eth1@0")
                self.assertEqual(chip.text("status") == "disabled", options.wifi and not ethernet)
                if network:
                    process.assert_called_once_with([sys.executable, options.network, f"127.0.0.1:{network}",
                                                     "--forward", "2222:22"], stdin=subprocess.DEVNULL)
                else:
                    process.assert_not_called()

    def test_wifi_port_errors(self):
        for args in (["--wifi-port", "10"], ["--wifi", "--wifi-port", "0"], ["--wifi", "--wifi-port", "65536"]):
            with mock.patch.object(sys, "argv", ["boot.py", *args]), contextlib.redirect_stderr(io.StringIO()):
                self.assertRaises(SystemExit, boot.parse)
        with mock.patch.object(sys, "argv", ["boot.py", "--wifi", "--wifi-port", "10", "--cable-port", "10"]):
            self.assertRaises(boot.BootError, boot.Machine(boot.parse()).ports)

    def test_wifi_address(self):
        tree = Devicetree(base_blob())
        tree.node("/soc/mmcnr@7e300000").make_child("wifi@1").set_cells("reg", 1)
        self.make_card(**{"bcm2710-rpi-zero-2-w.dtb": tree.to_bytes()})

        def addresses(seed, wifi=True):
            board = Devicetree(boot.board_blob(False))
            guest = Devicetree(self.program(seed=seed, board=board, wifi=wifi)[1][0x100000])
            radio = board.node("/mmcnr@3f300000/card").properties.get("local-mac-address")
            self.assertEqual(guest.node("/soc/mmcnr@7e300000/wifi@1").properties.get("local-mac-address"), radio)
            return radio, guest.node("/soc/spi@7e204000/eth1@0").properties["local-mac-address"]

        self.assertIsNone(addresses(7, wifi=False)[0])
        wifi, ethernet = addresses(7)
        self.assertEqual(wifi, boot.seed_address(7, "wifi"))
        self.assertNotEqual(wifi, ethernet)
        self.assertNotEqual(wifi, addresses(8)[0])
        unseeded = addresses(None)[0]
        self.assertEqual(unseeded, addresses(None)[0])
        self.assertEqual(unseeded[0], 2)
        other = os.path.join(self.directory, "other.img")
        os.rename(self.image, other)
        self.image = other
        self.assertNotEqual(unseeded, addresses(None)[0])
        self.assertEqual(addresses(7)[0], wifi)

    def test_bluetooth(self):
        tree = Devicetree(base_blob())
        soc = tree.node("/soc")
        mini = soc.make_child("serial@7e215040")
        mini.set_cells("reg", 0x7e215040, 0x40)
        soc.make_child("aux@7e215000").set_cells("reg", 0x7e215000, 8)
        tree.node("/soc/serial@7e201000").make_child("bluetooth").set_text("status", "okay")
        tree.node("/soc/gpio@7e200000").make_child("uart1_pins")
        aliases = tree.node("/aliases")
        aliases.set_text("serial1", aliases.text("serial0"))
        aliases.set_text("serial0", "/soc/serial@7e215040")
        self.make_card(**{"bcm2710-rpi-zero-2-w.dtb": tree.to_bytes(),
                          "cmdline.txt": b"console=ttyAMA0,115200 earlycon=pl011,0x3f201000 console=tty1"})
        _, segments, output = self.program(bluetooth=True)
        self.assertNotIn("disable-bt", output)
        self.assertEqual(segments[0x200000], kernel())
        self.assertEqual(segments[0][0xd8:], bytes(32))
        self.assertIn(struct.pack("<I", 0x3f215000), segments[0])
        self.assertNotIn(struct.pack("<I", 0x3f201000), segments[0])
        result = Devicetree(segments[0x100000])
        chosen = result.node("/chosen")
        self.assertEqual(chosen.text("stdout-path"), "serial0:115200n8")
        self.assertEqual(chosen.text("bootargs"), "from=dtb console=ttyS0,115200 earlycon=uart8250,mmio32,0x3f215040 console=tty1")
        self.assertEqual(result.node("serial0").text("status"), "")
        self.assertEqual(result.node("serial1/bluetooth").text("status"), "okay")
        address = result.node("serial1/bluetooth").properties["local-bd-address"]
        self.assertEqual(address[0], 2)
        self.assertEqual(address, Devicetree(self.program(bluetooth=True)[1][0x100000])
                         .node("serial1/bluetooth").properties["local-bd-address"])
        self.assertEqual(result.node("/soc/gpio@7e200000/uart1_pins").cells("brcm,pins"), [14, 15])
        board = Devicetree(boot.board_blob(True))
        self.assertEqual(board.node("/aux@3f215000").cells("interrupts"), [1, 29])
        self.assertEqual(board.node("/aux@3f215000").cells("clock-frequency"), [250000000])
        self.assertEqual(board.node("/serial@3f201000/bluetooth").cells("shutdown-gpios"), [3, 42, 0])
        self.assertEqual(board.node("/mailbox@3f00b880").cells("athrill,clock-rates")[13:16], [250000000] * 3)
        with card.BootPartition(self.image) as partition:
            boot.make_program(partition, seed=7, bluetooth=True, board=board, wifi=True)
        self.assertEqual(board.node("/serial@3f201000/bluetooth").properties["local-bd-address"], boot.seed_address(7, "bluetooth"))
        self.assertEqual(board.node("/mmcnr@3f300000/card").properties["local-mac-address"], boot.seed_address(7, "wifi"))
        self.assertNotEqual(boot.seed_address(7, "wifi"), boot.seed_address(7, "bluetooth"))
        explicit = bytes.fromhex("021122334455")
        tree.node("serial1/bluetooth").properties["local-bd-address"] = explicit
        self.make_card(**{"bcm2710-rpi-zero-2-w.dtb": tree.to_bytes()})
        with card.BootPartition(self.image) as partition:
            boot.make_program(partition, bluetooth=True, board=board)
        self.assertEqual(board.node("/serial@3f201000/bluetooth").properties["local-bd-address"], explicit)
        self.make_card(**{"config.txt": b"dtoverlay=disable-bt"})
        with self.assertRaisesRegex(boot.BootError, "conflicts"):
            self.program(bluetooth=True)

    def test_pi4(self):
        """Its own Devicetree, settings, memory and first code; what the board lacks is off on all buses."""
        self.make_card(**{"bcm2711-rpi-4-b.dtb": pi4_blob(),
                          "config.txt": b"[pi4]\ninitramfs i\n[pi02]\ninitramfs absent\n[all]\n"})
        _, segments, output = self.program(model=boot.boards.PI4)
        with open(os.path.join(boot.HERE, "start-pi4.bin"), "rb") as file:
            self.assertEqual(segments[0], file.read())
        self.assertEqual(segments[0][0xD8:0xF8], bytes(32))
        self.assertIn(struct.pack("<I", 0xFE201000), segments[0])		# the UART
        self.assertEqual(segments[0x8000000], b"initramfs")
        result = Devicetree(segments[0x100000])
        self.assertEqual(result.node("/system").cells("linux,revision"), [0xA03111])
        self.assertEqual(result.node("/memory@0").cells("reg"), [0, 0, 948 << 20])
        for path in ("/emmc2bus/mmc@7e340000", "/soc/serial@7e201000", "/soc/spi@7e204000", "/soc/avs-monitor@7d5d2000",
                     "/soc/gpio@7e200000"):
            self.assertIn(result.node(path).text("status"), ("", "okay"), path)
        for path in ("/scb/pcie@7d500000", "/scb/ethernet@7d580000", "/scb/dma@7e007b00", "/soc/mmcnr@7e300000", "/soc/i2c@7e205600"):
            self.assertEqual(result.node(path).text("status"), "disabled", path)
        self.assertIn("not on this board: dma, ethernet, i2c, pcie", output)
        self.make_card()
        with self.assertRaisesRegex(boot.BootError, "not for a Raspberry Pi 4"):
            self.program(model=boot.boards.PI4)

    def test_pi4_options(self):
        def parsed(*words):
            with mock.patch("sys.argv", ["boot.py", *words]), contextlib.redirect_stderr(io.StringIO()):
                return boot.parse()
        self.assertEqual(parsed().board, "zero2w")
        self.assertEqual(parsed("--board", "pi4", "--screen").screen, 5901)
        for option in ("--wifi", "--bluetooth", "--can"):
            self.assertRaises(SystemExit, parsed, "--board", "pi4", option)

    def test_pi5(self):
        bus = {"compatible": b"simple-bus\0", "#address-cells": cells(1), "#size-cells": cells(1)}
        root = tree("", {"#address-cells": cells(2), "#size-cells": cells(2)},
            tree("clocks", {}, tree("clk-uart", {"clock-frequency": cells(0)})),
            tree("soc@107c000000", dict(bus, ranges=cells(0, 0x10, 0, 0x80000000)),
                 tree("serial", {"reg": cells(0x7D001000, 0x200)}), tree("spi", {"reg": cells(0x7D004000, 0x200)})),
            tree("axi", dict(bus, ranges=cells(0x10, 0, 0x10, 0, 1, 0), **{"#address-cells": cells(2)}),
                 tree("mailbox", {"reg": cells(0x10, 0x7C013880, 0x40)}),
                 tree("pcie", {"reg": cells(0x10, 0x120000, 0x9310)})))
        self.make_card(**{"bcm2712-rpi-5-b.dtb": blob(root), "config.txt": b""})
        _, segments, output = self.program(model=boot.boards.PI5)
        result = Devicetree(segments[0x100000])
        self.assertEqual(result.node("/chosen").text("bootargs"), "console=ttyAMA10,115200 root=x")
        self.assertEqual(result.node("/clocks/clk-uart").cells("clock-frequency"), [44236800])
        self.assertIn("kernel kernel8.img\n", output)
        for path in ("/soc/serial", "/axi/mailbox", "/axi/pcie"):
            self.assertEqual(result.node(path).text("status"), "")
        self.assertEqual(result.node("/soc/spi").text("status"), "disabled")

    def test_pi5_rp1(self):
        bus = {"compatible": b"simple-bus\0", "#address-cells": cells(2), "#size-cells": cells(2)}
        pcie = "pcie@1000120000"
        guest = blob(tree("", bus,
            tree("rp1_firmware"),
            tree("axi", dict(bus, ranges=cells(0x10, 0, 0x10, 0, 1, 0)),
                 tree(pcie, {"reg": cells(0x10, 0x120000, 0, 0x9310), "#address-cells": cells(3)},
                      tree("rp1", bus,
                           tree("mailbox@40088000", {"reg": cells(0xC0, 0x40088000, 0, 0x1000)}),
                           tree("adc@400c8000", {"reg": cells(0xC0, 0x400C8000, 0, 0x1000)}))))))

        def statuses(board):
            result = Devicetree(guest)
            with mock.patch("boot.board_blob", return_value=board):
                boot.switch_off_missing(result, model=boot.boards.PI5)
            return [result.node(path).text("status") for path in
                    ("/axi/pcie", "/axi/pcie/rp1/mailbox", "/axi/pcie/rp1/adc", "/rp1_firmware")]

        disabled = "disabled"
        self.assertEqual(statuses(blob(tree("", bus))), [disabled, "", "", ""])
        board = Devicetree(boot.board_blob(False, boot.boards.PI5))
        self.assertEqual(statuses(board.to_bytes()), ["", disabled, disabled, disabled])
        self.assertNotIn(0x10000 << 32, [start for start, end in boot.board_addresses(board=board)])
        chip = board.node("/pcie/rp1@0")
        chip.make_child("mailbox").set_cells("reg", 0xC0, 0x40088000, 0, 0x1000)
        self.assertEqual(statuses(board.to_bytes()), ["", "", disabled, ""])

    def test_pi5_radio(self):
        """Each half of the radio is switched on by its option only, with one address in both trees."""
        bus = {"compatible": b"simple-bus\0", "#size-cells": cells(1)}
        wifi, bluetooth = "/axi/mmc@1100000", "/soc@107c000000/serial@7d50c000"
        root = tree("", {"#address-cells": cells(2), "#size-cells": cells(2)},
            tree("soc@107c000000", {**bus, "#address-cells": cells(1), "ranges": cells(0, 0x10, 0, 0x80000000)},
                 tree("serial@7d50c000", {"reg": cells(0x7D50C000, 0x20)}, tree("bluetooth", {"local-bd-address": bytes(6)}))),
            tree("axi", {**bus, "#address-cells": cells(2), "ranges": cells(0x10, 0, 0x10, 0, 0xFFFFFFFF)},
                 tree("mmc@1100000", {"reg": cells(0x10, 0x1100000, 0x260)}, tree("wifi@1", {"reg": cells(1)}))))
        self.make_card(**{"bcm2712-rpi-5-b.dtb": blob(root), "config.txt": b""})
        for options in ({}, {"wifi": True}, {"bluetooth": True}, {"wifi": True, "bluetooth": True}):
            board = Devicetree(boot.board_blob(False, boot.boards.PI5))
            _, segments, _ = self.program(seed=7, board=board, model=boot.boards.PI5, **options)
            result = Devicetree(segments[0x100000])
            self.assertIn("console=ttyAMA10,115200", result.node("/chosen").text("bootargs"))
            for path, chip, own, key, option in (
                    (wifi, "/wifi@1", "/mmc@1001100000/card", "local-mac-address", "wifi"),
                    (bluetooth, "/bluetooth", "/serial@107d50c000/bluetooth", "local-bd-address", "bluetooth")):
                on = option in options
                self.assertEqual(result.node(path).text("status"), "" if on else "disabled")
                address = boot.seed_address(7, option) if on else None
                self.assertEqual(board.node(own).properties.get(key), address)
                if on:
                    self.assertEqual(result.node(path + chip).properties[key], address)

    def test_pi5_network(self):
        with mock.patch("sys.argv", ["boot.py", "--board", "pi5", "--cable-port", "21001"]):
            options = boot.parse()
        machine = boot.Machine(options)
        self.assertEqual(machine.ports(), (21001, None))
        with mock.patch("subprocess.Popen") as process, contextlib.redirect_stdout(io.StringIO()):
            process.return_value.wait.side_effect = subprocess.TimeoutExpired("", 0.5)
            machine.start_network(*machine.ports())
        self.assertIn("127.0.0.1:21001", process.call_args.args[0])
        self.assertEqual(boot.boards.PI5.cable, "DEVICE_CONFIG_ETHERNET_TCP_PORT")

    def test_pi5_address(self):
        root = tree("", {"#address-cells": cells(2), "#size-cells": cells(2)},
                    tree("ethernet", {"compatible": b"raspberrypi,rp1-gem\0cdns,macb\0", "local-mac-address": bytes(6)}))
        for seed, address in ((None, boot.MAC), (7, boot.seed_address(7, "ethernet"))):
            result = Devicetree(blob(root))
            boot.complete(result, "", 0, seed, 0, boot.boards.PI5)
            self.assertEqual(result.node("/ethernet").properties["local-mac-address"], address)

    def test_seed(self):
        """The number alone makes the Ethernet address, and with the count of the starts the random numbers."""
        self.make_card()

        def seeds(seed, name, starts=1):
            options = types.SimpleNamespace(dir=os.path.join(self.directory, name), image=self.image, fresh=True, user=None, size=0,
                                            screen=None, can=False, seed=seed, bluetooth=False, wifi=False, usb_serial=None)
            machine = boot.Machine(options)
            with contextlib.redirect_stdout(io.StringIO()):
                machine.prepare()
                for _ in range(starts):
                    machine.write_files(None)
            with open(os.path.join(options.dir, "system.elf"), "rb") as file:
                data = file.read()
            result = Devicetree(data[data.index(b"\xd0\x0d\xfe\xed"):])
            chosen = result.node("/chosen").properties
            self.assertEqual((len(chosen["rng-seed"]), len(chosen["kaslr-seed"])), (64, 8))
            address = result.node("/soc/spi@7e204000/eth1@0").properties["local-mac-address"]
            return chosen["rng-seed"], chosen["kaslr-seed"], address

        first = seeds(7, "a")
        self.assertEqual(seeds(7, "a"), first)
        self.assertEqual(seeds(7, "x/b"), first)
        for other in (seeds(8, "a"), seeds(7, "a", 2), seeds(None, "a"), seeds(None, "a")):
            self.assertNotEqual(other[0], first[0])
            self.assertNotEqual(other[1], first[1])
        self.assertEqual(seeds(7, "a", 2), seeds(7, "a", 2))
        self.assertNotEqual(seeds(None, "a")[:2], seeds(None, "a")[:2])
        self.assertEqual(seeds(None, "a")[2], boot.MAC)
        self.assertEqual(seeds(7, "a", 2)[2], first[2])
        self.assertEqual((len(first[2]), first[2][0]), (6, 2))
        self.assertEqual(len({first[2], seeds(8, "a")[2], boot.MAC, boot.seed_address(7, "bluetooth")}), 4)

    def test_can(self):
        self.make_card()
        path = "/soc/spi@7e204000/mcp2515@1"
        self.assertIsNone(Devicetree(self.program()[1][0x100000]).node(path))
        guest = Devicetree(self.program(can=True)[1][0x100000])
        chip = guest.node(path)
        self.assertEqual(chip.cells("interrupts"), [24, 8])
        self.assertEqual(chip.cells("clocks"), [guest.node("/can1_osc").phandle])
        self.assertEqual(guest.node("/can1_osc").cells("clock-frequency"), [16000000])
        with open(boot.board_file(boot.boards.ZERO2W, "board.dtb"), "rb") as file:
            board = Devicetree(file.read())
        boot.add_can(board)
        spi = board.node("/spi@3f204000")
        gpio = board.node("/gpio@3f200000").phandle
        self.assertEqual(spi.cells("cs-gpios"), [gpio, 8, 1, gpio, 7, 1])
        self.assertEqual(spi.child("mcp2515@1").cells("int-gpios"), [gpio, 24, 1])
        self.assertEqual(spi.child("ethernet@0").cells("int-gpios"), [gpio, 25, 1])
        self.assertEqual(spi.child("mcp2515@1").cells("clocks"), [board.node("/can1_osc").phandle])
        self.assertEqual(board.node("/can1_osc").cells("clock-frequency"), [16000000])

    def test_usb_serial(self):
        """The adapter is on the second controller of the Raspberry Pi 5 alone, and only the board's Devicetree tells of it."""
        board = Devicetree(boot.board_blob(False, boot.boards.PI5))
        boot.add_usb_serial(board, "line")
        ports = "/pcie@1000120000/rp1@0/usb@c040"
        adapter = board.node(ports + "300000/serial@1")
        self.assertEqual((adapter.text("compatible"), adapter.cells("reg"), adapter.text("athrill,bus")),
                         ("athrill,usb-serial", [1], "line"))
        self.assertEqual(len(board.node(ports + "300000").children), 1)
        for name, there in ("pi5", True), ("pi4", False), ("zero2w", False):
            arguments = ["boot.py", "--board", name, "--usb-serial", "line", "card.img"]
            with mock.patch.object(sys, "argv", arguments), contextlib.redirect_stderr(io.StringIO()) as error:
                if there:
                    self.assertEqual(boot.parse().usb_serial, "line")
                else:
                    self.assertRaises(SystemExit, boot.parse)
                    self.assertIn("--usb-serial is not there", error.getvalue())

    def test_screen(self):
        self.make_card()
        for screen, usb, status in ((False, "", "disabled"), (True, "host", "okay")):
            result = Devicetree(self.program(screen)[1][0x100000])
            self.assertEqual(result.node("/soc/fb").text("status"), status)
            self.assertEqual(result.node("/soc/usb@7e980000").text("dr_mode"), usb)

    def test_other_systems(self):
        for changes, message in (({"kernel8.img": None}, "64-bit"), ({"kernel8.img": b"MZ" + bytes(100)}, "64-bit"),
                                 ({"config.txt": b"arm_64bit=0"}, "32-bit"), ({"bcm2710-rpi-zero-2-w.dtb": None}, "Zero 2 W"),
                                 ({"kernel8.img": kernel(1 << 30)}, "too large")):
            self.make_card(**changes)
            with self.assertRaisesRegex(boot.BootError, message):
                self.program()

    @unittest.skipIf(sys.platform == "win32", "the program in the place of Athrill is a script")
    def test_machine(self):
        """Restarts, then is switched off; the image stays as it was, and the copy goes on."""
        self.make_card()
        with open(self.image, "rb") as file:
            before = file.read()
        athrill = os.path.join(self.directory, "athrill3")
        with open(athrill, "w") as file:
            file.write("#!/bin/sh\necho x >> runs\nprintf used | dd of=card.img bs=1 seek=100 conv=notrunc 2>&-\n"
                       "test $(wc -l < runs) = 1 && exit 3\nexit ${STATUS:-0}\n")
        os.chmod(athrill, 0o700)
        options = types.SimpleNamespace(dir=os.path.join(self.directory, "pi"), image=self.image, fresh=False, user="me", size=0,
                                        can=False, cable_port=1, no_network=True, athrill=athrill, screen=None, seed=None, bluetooth=False,
                                        wifi=False, usb_serial=None)
        output = io.StringIO()
        with contextlib.redirect_stdout(output), mock.patch("getpass.getpass", return_value="secret"):
            self.assertEqual(boot.Machine(options).run(), 0)
            self.assertRaises(boot.BootError, boot.Machine(options).run)	# --user is for a new copy
            options.user, options.image = None, None
            self.assertEqual(boot.Machine(options).run(), 0)
            with mock.patch.dict(os.environ, STATUS="1"):
                self.assertEqual(boot.Machine(options).run(), 1)
        self.assertEqual(output.getvalue().count("starts again"), 1)
        with open(self.image, "rb") as file:
            self.assertEqual(file.read(), before)
        with card.BootPartition(os.path.join(options.dir, "card.img")) as partition:
            self.assertEqual(partition._read(0, 0), b"")
            self.assertTrue(partition.read("userconf.txt").startswith(b"me:$6$") and partition.exists("ssh"))
        with open(os.path.join(options.dir, "card.img"), "rb") as file:
            self.assertEqual(file.read(104)[100:], b"used")

    @unittest.skipUnless(os.environ.get("ATHRILL3"), "ATHRILL3 names no athrill3")
    def test_athrill(self):
        """The first code, the Devicetree's address and both ends of a system, on Athrill itself"""
        for board, stay_off, status in (("zero2w", 0x555, boot.STATUS_OFF), ("zero2w", 0, boot.STATUS_RESTART),
                                        ("pi4", 0x555, boot.STATUS_OFF), ("pi4", 0, boot.STATUS_RESTART)):
            self.make_card(**{"kernel8.img": self.small_kernel(stay_off, 0xFE if board == "pi4" else 0x3F),
                              "bcm2711-rpi-4-b.dtb": pi4_blob()})
            directory = os.path.join(self.directory, "pi")
            options = types.SimpleNamespace(dir=directory, image=self.image, fresh=True, user=None, size=0, screen=None, can=False,
                                            seed=None, bluetooth=False, wifi=False, usb_serial=None, board=board,
                                            athrill=os.environ["ATHRILL3"])
            machine = boot.Machine(options)
            with contextlib.redirect_stdout(io.StringIO()):
                machine.prepare()
                machine.write_files(None)
            with open(os.path.join(directory, "device.txt")) as file:	# no translation: not every athrill3 has it
                lines = [line for line in file if "JIT" not in line]
            with open(os.path.join(directory, "device.txt"), "w") as file:
                file.writelines(lines)
            result = subprocess.run([options.athrill, "-c4", "-m", "memory.txt", "-d", "device.txt", "-t", "100000000000",
                                     "system.elf"], cwd=directory, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=50)
            self.assertEqual(result.returncode, status, result.stdout.decode(errors="replace"))
            self.assertIn(b"\xd0\x0d", result.stdout)

    @staticmethod
    def small_kernel(stay_off, peripherals=0x3F):
        """Writes the first two bytes of the Devicetree at x0 to the UART and has the watchdog reset the board."""
        code = (0xD2A00406 | peripherals << 13,	# mov	x6, #0x3f200000, or 0xfe200000
                0x914004C6,			# add	x6, x6, #0x1000
                0xB9400001, 0xB90000C1,		# ldr	w1, [x0];  str	w1, [x6]
                0x53087C21, 0xB90000C1,		# lsr	w1, w1, #8;  str	w1, [x6]
                0xD2A00207 | peripherals << 13,	# mov	x7, #0x3f100000
                0x52AB4001,			# mov	w1, #0x5a000000
                0x11000022 | stay_off << 10, 0xB90020E2,	# add	w2, w1, #stay_off;  str	w2, [x7, #0x20]
                0x11000422, 0xB90024E2,		# add	w2, w1, #1;  str	w2, [x7, #0x24]
                0x11008022, 0xB9001CE2,		# add	w2, w1, #0x20;  str	w2, [x7, #0x1c]
                0x14000000)			# b	.
        head = struct.pack("<II", 0x14000010, 0) + kernel()[8:64]	# b	.+64
        return head + struct.pack(f"<{len(code)}I", *code)


if __name__ == "__main__":
    unittest.main()
