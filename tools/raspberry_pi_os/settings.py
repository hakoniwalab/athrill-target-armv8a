"""What the firmware of a Raspberry Pi reads from the boot partition: config.txt and cmdline.txt.

As Raspberry Pi's documentation describes config.txt; only what starts a 64-bit system.

Copyright 2026 Hakoniwa Laboratory
SPDX-License-Identifier: MIT
"""
import re

import boards

INCLUDE_DEPTH = 8


class Overlay:
    def __init__(self, name, parameters=()):
        self.name = name
        self.parameters = list(parameters)


class Settings:
    def __init__(self, partition, bluetooth=False, board=boards.ZERO2W):
        self.board = board
        self.partition = partition
        self.bluetooth = bluetooth
        self.values = {}
        self.initramfs = None
        self.overlays = []
        self.parameters = []			# in their order: (the overlay before them or None, name, value)
        self._current = None
        if partition.exists("config.txt"):
            self._read("config.txt", 0)
        if bluetooth:
            self.values.update(enable_uart="1", core_freq="250", core_freq_min="250")

    def _read(self, name, depth):
        applies = True
        for line in self.partition.read_text(name).splitlines():
            line = line.split("#")[0].strip()
            section = re.fullmatch(r"\[(.*)\]", line)
            if section:
                applies = section[1].strip().lower() in self.board.sections
            elif line and applies:
                self._take(line, depth)

    def _take(self, line, depth):
        words = line.split()
        if words[0] == "include" and len(words) == 2 and depth < INCLUDE_DEPTH:
            if self.partition.exists(words[1]):
                self._read(words[1], depth + 1)
            return
        if words[0] == "initramfs" and len(words) >= 2:
            self.initramfs = words[1]
            return
        name, equals, value = (part.strip() for part in line.partition("="))
        if not equals:
            return
        name = name.lower()
        if name in ("dtoverlay", "device_tree_overlay"):
            self._current = None
            overlay, *parameters = split_parameters(value)
            if overlay[0]:
                self._current = Overlay(overlay[0], parameters)
                self.overlays.append(self._current)
        elif name in ("dtparam", "device_tree_param"):
            self.parameters += [(self._current, *parameter) for parameter in split_parameters(value)]
        else:
            self.values[name] = value

    def _file(self, name):
        return self.values.get("os_prefix", "") + name

    @property
    def is_64_bit(self):
        return self.values.get("arm_64bit", "1") != "0"

    @property
    def kernel(self):
        if "kernel" in self.values:
            return self._file(self.values["kernel"])
        for name in self.board.kernels[:-1]:
            if self.partition.exists(self._file(name)):
                return self._file(name)
        return self._file(self.board.kernels[-1])

    @property
    def devicetree(self):
        return self._file(self.values.get("device_tree") or self.board.devicetree)

    def overlay_file(self, name):
        return f"{self._file(self.values.get('overlay_prefix', 'overlays/'))}{name}.dtbo"

    @property
    def initramfs_file(self):
        if self.initramfs:
            return self._file(self.initramfs)
        if self.values.get("auto_initramfs") == "1":
            name = re.sub(r"kernel(.*)\.img$", r"initramfs\1", self.kernel)
            if name != self.kernel and self.partition.exists(name):
                return name
        return None

    @property
    def command_line(self):
        name = self._file(self.values.get("cmdline", "cmdline.txt"))
        text = self.partition.read_text(name) if self.partition.exists(name) else ""
        # Some cards document the options in comment lines above the command line.
        words = next((line.split() for line in text.splitlines()
                      if line.strip() and not line.lstrip().startswith("#")), [])
        if self.bluetooth:
            words = [word for word in words if not word.startswith(("console=serial", "console=ttyAMA",
                                                                     "console=ttyS", "earlycon", "earlyprintk"))]
            return " ".join(["console=ttyS0,115200", "earlycon=uart8250,mmio32,0x3f215040", *words])
        console = self.board.console
        words = [word.replace("console=serial0", f"console={console}") for word in words]
        if not any(word.startswith(f"console={console}") for word in words):
            words.insert(0, f"console={console},115200")
        return " ".join(words)


def split_parameters(text):
    """name=value,name,... as [(name, value)]; a value in quotes may have commas."""
    items = re.findall(r"""(?:"[^"]*"|[^,"])+""", text)
    result = []
    for item in items or [""]:
        name, equals, value = item.partition("=")
        result.append((name.strip(), value.strip().strip('"') if equals else "true"))
    return result
