#!/usr/bin/env python3
"""Linux's network on Athrill's network card, or on QEMU's:

    network.py athrill <athrill3>
    network.py qemu                  (in the toolchain image: docs/testing.md)

This program is the machine at the other end of the cable, 192.168.77.1: it answers
ARP and pings, and pings Linux itself. It checks that

- all of Linux's 100 pings with 1400 bytes come back to it (commands-network.txt);
- Linux answers all of 200 pings with 1 to 1472 bytes that are sent without a pause
  between them, with the same bytes and in the same order;
- Linux counts no error and no lost packet.

With ATHRILL_TEST_PARALLEL=<runs> Linux has four cores in threads of their own
(DEBUG_FUNC_PARALLEL_CORES 1), and it is done that often.

Both cards have the same cable: each frame in TCP behind its size in 4 bytes.
"""
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
OUR_MAC = bytes.fromhex("020000000002")
OUR_IP = bytes([192, 168, 77, 1])
LINUX_IP = bytes([192, 168, 77, 2])
PINGS = 200
LIMIT = 40			# seconds
PARALLEL_RUNS = int(os.environ.get("ATHRILL_TEST_PARALLEL", "0"))


def checksum(data):
    data += b"\0" * (len(data) % 2)
    total = sum(struct.unpack(">%dH" % (len(data) // 2), data))
    while total > 0xFFFF:
        total = (total & 0xFFFF) + (total >> 16)
    return 0xFFFF - total


def ping_data(number):
    size = 1 + (number * 1471) // (PINGS - 1)
    return bytes((number + i) & 0xFF for i in range(size))


class Peer:
    def __init__(self, connection):
        self.connection = connection
        self.stream = connection.makefile("rb")
        self.linux_mac = None
        self.linux_pings = 0
        self.answers = []

    def send(self, kind, payload):
        frame = self.linux_mac + OUR_MAC + struct.pack(">H", kind) + payload
        frame += b"\0" * (60 - len(frame))
        self.connection.sendall(struct.pack(">I", len(frame)) + frame)

    def send_icmp(self, kind, rest):
        icmp = struct.pack(">BBH", kind, 0, checksum(struct.pack(">BBH", kind, 0, 0) + rest)) + rest
        head = struct.pack(">BBHHHBBH4s4s", 0x45, 0, 20 + len(icmp), 0, 0, 64, 1, 0, OUR_IP, LINUX_IP)
        head = head[:10] + struct.pack(">H", checksum(head)) + head[12:]
        self.send(0x0800, head + icmp)

    def take(self, frame):
        kind = struct.unpack(">H", frame[12:14])[0]
        data = frame[14:]
        if kind == 0x0806 and data[6:8] == b"\0\1" and data[24:28] == OUR_IP:
            self.linux_mac = data[8:14]
            self.send(0x0806, data[:6] + b"\0\2" + OUR_MAC + OUR_IP + data[8:18])
        if kind != 0x0800 or data[9] != 1 or data[16:20] != OUR_IP:
            return
        icmp = data[(data[0] & 15) * 4:struct.unpack(">H", data[2:4])[0]]
        if checksum(icmp) != 0:
            sys.exit("network: a wrong checksum from Linux")
        if icmp[0] == 8:
            self.linux_pings += 1
            self.send_icmp(0, icmp[4:])
            # After the last of Linux's own 100: its ping program gets a copy of every
            # ICMP packet, and the many at once would push answers out of its buffer.
            if icmp[6:8] == b"\0\x63":
                for number in range(PINGS):
                    self.send_icmp(8, struct.pack(">HH", 0x4154, number) + ping_data(number))
        elif icmp[0] == 0:
            self.answers.append((struct.unpack(">H", icmp[6:8])[0], icmp[8:]))

    def run(self):
        try:
            while True:
                size = self.stream.read(4)
                if len(size) < 4:
                    return
                self.take(self.stream.read(struct.unpack(">I", size)[0]))
        except OSError:
            return


def connect(port, machine):
    while machine.poll() is None:
        try:
            return socket.create_connection(("127.0.0.1", port))
        except OSError:
            time.sleep(0.02)
    sys.exit("network: the machine ended before it was connected")


def free_port():
    with socket.create_server(("127.0.0.1", 0)) as s:
        return s.getsockname()[1]


def start_athrill(athrill, port, work):
    for source, name in (("../raspi4/board.dtb", "board.dtb"), ("../raspi4/memory.txt", "memory.txt"),
                         ("commands-network.txt", "commands.txt"), ("device.txt", "device.txt")):
        shutil.copy(os.path.join(HERE, source), os.path.join(work, name))
    with open(os.path.join(work, "device.txt"), "a") as f:
        f.write("DEBUG_FUNC_REAL_TIME 1\nDEVICE_CONFIG_ETHERNET_TCP_PORT %d\n" % port)
        if os.environ.get("ATHRILL_TEST_JIT"):
            f.write("DEVICE_CONFIG_ARMV8A_JIT 1\nDEVICE_CONFIG_ARMV8A_JIT_THRESHOLD %s\n" % os.environ["ATHRILL_TEST_JIT"])
        if PARALLEL_RUNS:
            f.write("DEBUG_FUNC_PARALLEL_CORES 1\n")
    return [athrill, "-c4" if PARALLEL_RUNS else "-c1", "-m", "memory.txt", "-d", "device.txt", "-t", "800000000",
            os.path.join(HERE, "build/linux-raspi4-smp.elf" if PARALLEL_RUNS else "build/linux-raspi4.elf")]


def start_qemu(port, work):
    return [sys.executable, os.path.join(HERE, "console.py"), "athrill# ", os.path.join(HERE, "commands-network.txt"),
            os.path.join(work, "all.txt"), str(LIMIT), "qemu-system-aarch64", "-M", "virt,gic-version=2,virtualization=on",
            "-global", "virtio-mmio.force-legacy=false", "-cpu", "cortex-a72", "-smp", "1", "-m", "256M",
            "-netdev", "socket,id=n,listen=127.0.0.1:%d" % port, "-device", "virtio-net-device,netdev=n,mac=02:00:00:00:00:01",
            "-display", "none", "-monitor", "none", "-serial", "stdio", "-kernel", os.path.join(HERE, "build/Image"),
            "-initrd", os.path.join(HERE, "build/rootfs.cpio"), "-append", "console=ttyAMA0 rdinit=/init"]


def check(peer, text):
    text = text.replace("\r", "")
    failures = []
    if "100 packets transmitted, 100 packets received, 0% packet loss" not in text:
        failures.append("Linux did not get all answers to its 100 pings")
    for way in ("RX", "TX"):
        if not re.search(r"^%s errors:0 dropped:0 overruns:0$" % way, text, re.M):
            failures.append("Linux counts errors or lost packets (%s)" % way)
    if peer.answers != [(i, ping_data(i)) for i in range(PINGS)]:
        numbers = [number for number, _ in peer.answers]
        failures.append("%d of %d answers from Linux, or not the same; missing: %s"
                        % (len(numbers), PINGS, [i for i in range(PINGS) if i not in numbers]))
    if failures:
        sys.exit("network: " + "; ".join(failures) + "\n" + text[-1500:])
    print("network: %d pings from Linux and %d to it answered" % (peer.linux_pings, len(peer.answers)))


def run():
    with tempfile.TemporaryDirectory() as work:
        port = free_port()
        if sys.argv[1] == "athrill":
            command = start_athrill(os.path.abspath(sys.argv[2]), port, work)
        else:
            command = start_qemu(port, work)
        out = os.path.join(work, "all.txt" if sys.argv[1] == "athrill" else "console.txt")
        with open(out, "wb") as output, open(os.path.join(work, "error.txt"), "wb") as errors:
            machine = subprocess.Popen(command, cwd=work, stdout=output, stderr=errors)
            stop = threading.Timer(LIMIT, machine.kill)
            stop.start()
            peer = Peer(connect(port, machine))
            peer.run()
            machine.wait()
            stop.cancel()
        with open(os.path.join(work, "all.txt"), encoding="utf-8", errors="replace") as f:
            check(peer, f.read())
        with open(os.path.join(work, "error.txt"), encoding="utf-8", errors="replace") as f:
            if PARALLEL_RUNS and sys.argv[1] == "athrill" and "INFO: 4 cores in threads" not in f.read():
                sys.exit("network: the cores had no threads of their own")


for _ in range(PARALLEL_RUNS or 1):
    run()
