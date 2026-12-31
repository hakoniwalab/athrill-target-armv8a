"""The image of a Raspberry Pi's SD card: its partitions and the files in its boot partition (FAT).

FAT16 and FAT32 with long names as Microsoft's "FAT32 File System Specification" has them.

Copyright 2026 Hakoniwa Laboratory
SPDX-License-Identifier: MIT
"""
import lzma
import os

import struct
import subprocess
import sys

SECTOR = 512
CHUNK = 4 << 20
FAT_TYPES = (0x04, 0x06, 0x0B, 0x0C, 0x0E)


class CardError(Exception):
    pass


def copy_image(source, target, size):
    """
    Makes the copy that the machine writes to; it has at least `size` bytes. What is
    zero takes no place on the disk where the file system can do that.
    """
    part = target + ".part"
    if source.endswith(".xz"):
        with lzma.open(source) as data:
            copy_with_holes(data, part)
    elif not clone(source, part):
        with open(source, "rb") as data:
            copy_with_holes(data, part)
    os.chmod(part, 0o600)
    if os.path.getsize(part) < size:
        os.truncate(part, size)
    os.replace(part, target)


def clone(source, target):
    """Without copying the bytes, where the file system can do that"""
    command = {"darwin": ["cp", "-c"], "linux": ["cp", "--reflink=always"]}.get(sys.platform)
    if command is None:
        return False
    done = subprocess.run(command + ["--", source, target], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return done.returncode == 0


def copy_with_holes(data, target):
    with open(target, "wb") as file:
        while chunk := data.read(CHUNK):
            if chunk.count(0) == len(chunk):
                file.seek(len(chunk), os.SEEK_CUR)
            else:
                file.write(chunk)
        file.truncate(file.tell())


def normal_partition(text):
    """Read the ordinary boot choice, never the [tryboot] trial slot."""
    active = True
    selected = None
    for line in text.splitlines():
        line = line.partition("#")[0].strip().lower()
        if line.startswith("["):
            active = line == "[all]"
        elif active:
            key, sep, value = line.partition("=")
            if sep and key.strip() == "boot_partition":
                selected = value.strip()
    if selected is None:
        return None
    if selected not in ("1", "2", "3", "4"):
        raise CardError(f"bad boot_partition in autoboot.txt: {selected!r}")
    return int(selected)


class BootPartition:
    """The first FAT partition, optionally following the normal slot in autoboot.txt."""

    def __init__(self, path, writable=False, autoboot=False):
        self.file = open(path, "r+b" if writable else "rb")
        try:
            self._read_layout()
            if autoboot and self.exists("autoboot.txt"):
                number = normal_partition(self.read_text("autoboot.txt"))
                if number is not None and number != self.number:
                    self._read_layout(number)
        except Exception:
            self.file.close()
            raise

    def _read_layout(self, number=None):
        self.start = self._find_partition(number)
        head = self._read(0, SECTOR)
        (self.sector, per_cluster, reserved, self.fats, root_entries, small, _, fat_size,
         _, _, _, large) = struct.unpack("<HBHBHHBHHHII", head[11:36])
        fat32_size, _, _, root = struct.unpack("<IHHI", head[36:48])
        if head[510:512] != b"\x55\xaa" or self.sector != SECTOR or not per_cluster or not self.fats:
            raise CardError("its boot partition is not a FAT file system")
        self.fat_size = (fat_size or fat32_size) * SECTOR
        self.cluster_size = per_cluster * SECTOR
        self.fat_at = reserved * SECTOR
        self.root_at = self.fat_at + self.fats * self.fat_size
        self.root_size = root_entries * 32
        self.data_at = self.root_at + self.root_size
        self.clusters = ((small or large) * SECTOR - self.data_at) // self.cluster_size
        self.wide = self.clusters >= 65525
        if self.clusters < 4085:
            raise CardError("its boot partition is a FAT12 file system")
        self.root = root if self.wide else 0
        self.fat = bytearray(self._read(self.fat_at, self.fat_size))

    def close(self):
        self.file.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def _find_partition(self, number=None):
        self.start = 0
        table = self._read(0, SECTOR)
        if table[510:512] == b"\x55\xaa":
            for index, at in enumerate(range(446, 510, 16), 1):
                if number is not None and number != index:
                    continue
                kind, (first, _) = table[at + 4], struct.unpack("<II", table[at + 8:at + 16])
                if kind in FAT_TYPES and first:
                    self.number = index
                    return first * SECTOR
        if number is not None:
            raise CardError(f"autoboot.txt selects partition {number}, which is not a primary FAT partition")
        raise CardError("it is not the image of a whole Raspberry Pi card: there is no boot partition")

    def _read(self, at, size):
        self.file.seek(self.start + at)
        data = self.file.read(size)
        if len(data) != size:
            raise CardError("the image is not complete")
        return data

    def _write(self, at, data):
        self.file.seek(self.start + at)
        self.file.write(data)

    # clusters

    def _next(self, cluster):
        if self.wide:
            return struct.unpack_from("<I", self.fat, 4 * cluster)[0] & 0x0FFFFFFF
        return struct.unpack_from("<H", self.fat, 2 * cluster)[0]

    def _set_next(self, cluster, value):
        if self.wide:
            kept = struct.unpack_from("<I", self.fat, 4 * cluster)[0] & 0xF0000000
            struct.pack_into("<I", self.fat, 4 * cluster, kept | value)
        else:
            struct.pack_into("<H", self.fat, 2 * cluster, value & 0xFFFF)

    def _chain(self, cluster):
        """The places of a file's clusters in the partition"""
        seen = set()
        while 2 <= cluster < self.clusters + 2:
            if cluster in seen:
                raise CardError("its boot partition is damaged")
            seen.add(cluster)
            yield self.data_at + (cluster - 2) * self.cluster_size
            cluster = self._next(cluster)

    def _directory(self, cluster):
        """The pieces of a directory: (place, bytes)"""
        if cluster == 0:
            return [(self.root_at, self._read(self.root_at, self.root_size))]
        return [(at, self._read(at, self.cluster_size)) for at in self._chain(cluster)]

    def _entries(self, cluster):
        """name in small letters -> (attributes, first cluster, size)"""
        entries, long_name = {}, {}
        for _, piece in self._directory(cluster):
            for at in range(0, len(piece), 32):
                entry = piece[at:at + 32]
                if entry[0] == 0:
                    return entries
                if entry[0] == 0xE5:
                    long_name = {}
                elif entry[11] == 0x0F:
                    long_name[entry[0] & 0x1F] = entry[1:11] + entry[14:26] + entry[28:32]
                elif entry[11] & 0x08:
                    long_name = {}
                else:
                    name = b"".join(long_name[i] for i in sorted(long_name)).decode("utf-16-le", "replace").split("\0")[0]
                    if not name:
                        base, extension = (part.decode("latin-1").rstrip() for part in (entry[:8], entry[8:11]))
                        name = base + ("." + extension if extension else "")
                    high, low, size = struct.unpack("<HxxxxHI", entry[20:32])
                    entries[name.lower()] = (entry[11], (high << 16 if self.wide else 0) | low, size)
                    long_name = {}
        return entries

    def _find(self, path):
        parts = [part for part in path.lower().split("/") if part]
        cluster = self.root
        for part in parts[:-1]:
            found = self._entries(cluster).get(part)
            if found is None or not found[0] & 0x10:
                return None
            cluster = found[1]
        found = self._entries(cluster).get(parts[-1])
        return None if found is None or found[0] & 0x10 else found

    def exists(self, path):
        return self._find(path) is not None

    def read(self, path):
        found = self._find(path)
        if found is None:
            raise CardError(f"its boot partition has no {path}")
        data = b"".join(self._read(at, self.cluster_size) for at in self._chain(found[1])) if found[2] else b""
        if len(data) < found[2]:
            raise CardError("its boot partition is damaged")
        return data[:found[2]]

    def read_text(self, path):
        return self.read(path).decode("utf-8", "replace")

    def add_file(self, name, data):
        """A new file in the root directory; its name has at most 8 and 3 characters, or gets a long one."""
        if self.exists(name):
            raise CardError(f"its boot partition already has {name}")
        needed = -(-len(data) // self.cluster_size)
        free = [c for c in range(2, self.clusters + 2) if self._next(c) == 0][:needed]
        if len(free) < needed:
            raise CardError("its boot partition is full")
        for i, cluster in enumerate(free):
            self._set_next(cluster, free[i + 1] if i + 1 < needed else 0x0FFFFFFF)
            piece = data[i * self.cluster_size:(i + 1) * self.cluster_size]
            self._write(self.data_at + (cluster - 2) * self.cluster_size, piece.ljust(self.cluster_size, b"\0"))
        self._add_entries(self._new_entries(name, free[0] if free else 0, len(data)))
        for i in range(self.fats):
            self._write(self.fat_at + i * self.fat_size, self.fat)
        self.file.flush()

    def _new_entries(self, name, cluster, size):
        base, _, extension = name.upper().partition(".")
        short = base[:8].ljust(8) + extension[:3].ljust(3)
        if len(base) > 8:
            short = base[:6] + "~1" + extension[:3].ljust(3)
        taken = [piece[at:at + 11] for _, piece in self._directory(self.root) for at in range(0, len(piece), 32)]
        if short.encode() in taken:
            raise CardError(f"{name} does not fit into its boot partition")
        total = 0
        for byte in short.encode():
            total = (((total & 1) << 7) + (total >> 1) + byte) & 0xFF
        text = (name + "\0").encode("utf-16-le") if len(name) % 13 else name.encode("utf-16-le")
        pieces = [text[i:i + 26].ljust(26, b"\xff") for i in range(0, len(text), 26)]
        entries = b""
        for number in range(len(pieces), 0, -1):
            piece = pieces[number - 1]
            order = number | (0x40 if number == len(pieces) else 0)
            entries += bytes((order,)) + piece[:10] + b"\x0f\0" + bytes((total,)) + piece[10:22] + b"\0\0" + piece[22:]
        day = (2026 - 1980) << 9 | 1 << 5 | 1
        return entries + short.encode() + struct.pack("<BBBHHHHHHHI", 0x20, 0, 0, 0, day, day, cluster >> 16, 0, day,
                                                      cluster & 0xFFFF, size)

    def _add_entries(self, entries):
        for place, piece in self._directory(self.root):
            run = 0
            for at in range(0, len(piece), 32):
                run = run + 32 if piece[at] in (0, 0xE5) else 0
                if run == len(entries):
                    self._write(place + at + 32 - run, entries)
                    return
        raise CardError("the root directory of its boot partition is full")
