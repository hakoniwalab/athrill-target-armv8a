#!/usr/bin/env python3
"""Saves two Raspberry Pi Zero 2 W with Raspberry Pi OS while they use CAN, I2C and SPI, and goes on from the
snapshots in a new process: the next snapshot has to be the same as that of the run that was not interrupted, in every
byte of every file, and so has the console.

python3 test/raspberry_pi_os/snapshot.py build/athrill3 pi/card.img [--bus ../athrill-device/build/athrill_device_bus.so]

With the bus both are on one CAN bus: they send at once, and each waits for the other's frame. Without it one sends CAN
frames to itself, the other to nobody, so that its chip tries again and again. Each has an EEPROM at its
I2C 1, which it writes and reads, and sends frames with its Ethernet chip, whose cable is not plugged in.
The image is read only: each machine starts a copy with a shell as init.
SPDX-License-Identifier: MIT
"""
import argparse
import json
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "snapshot"))
from linux import BOARD, TEST, fit
from run import first_difference
import boot

DELAY = 100		# us
CYCLE = 40		# us, of the CAN bus
START = 20		# s of the guest: both begin then
MODULES = "mcp251x i2c-dev w5100-spi"
WORK = f"""import socket,struct,time,fcntl,os,threading,hashlib
n=NUMBER
peer=PEER
done=[0,0,0]
def can():
    s=socket.socket(socket.AF_CAN,socket.SOCK_RAW,socket.CAN_RAW)
    s.bind(('can0',))
    s.settimeout(10)
    i=0
    while True:
        s.send(struct.pack('=IB3x8s',0x100+n,8,struct.pack('<II',n,i)))
        i+=1
        done[0]=i
        if n and not peer:
            time.sleep(1e6)
        ident,size,data=struct.unpack('=IB3x8s',s.recv(16))
        other=1-n if peer else 0
        assert (ident,size,data)==(0x100+other,8,struct.pack('<II',other,i-1)),(ident,size,data)
def i2c():
    d=os.open('/dev/i2c-1',os.O_RDWR)
    fcntl.ioctl(d,0x703,0x50)
    def attempt(work,*what):
        while True:
            try:
                return work(d,*what)
            except OSError as e:
                assert e.errno in (5,121),e	# busy while it writes
    start=struct.pack('>H',0)
    attempt(os.write,start)
    memory=bytearray(attempt(os.read,1024))
    i=0
    while True:
        page=hashlib.sha256(struct.pack('<II',n,i)).digest()
        at=i%32*32
        memory[at:at+32]=page
        attempt(os.write,struct.pack('>H',at)+page)
        for _ in range(10):		# the most time, as the page takes 5 ms to write
            attempt(os.write,start)
            assert attempt(os.read,1024)==memory
        i+=1
        done[1]=i
def ethernet():
    s=socket.socket(socket.AF_PACKET,socket.SOCK_RAW)
    s.bind(('eth0',0x88b5))
    i=0
    while True:
        s.send(b'\\xff'*6+bytes([2,0,0,0,0,n])+b'\\x88\\xb5'+bytes([i%256])*1000)
        i+=1
        done[2]=i
        time.sleep(0.002)
time.sleep(max(0,{START}-time.monotonic()))
for work in (can,i2c,ethernet):
    threading.Thread(target=work,daemon=True).start()
while all(t.is_alive() for t in threading.enumerate()) and threading.active_count()==4:
    print('DONE',n,*done,flush=True)
    time.sleep(0.05)
print('STOPPED')
"""


def write_machine(work, image, number, bus):
    work.mkdir()
    card = work / "card.img"
    boot.card.copy_image(str(image), str(card), image.stat().st_size)
    with boot.card.BootPartition(card) as partition:
        program = boot.make_program(partition, can=True, serial_init="/bin/sh", seed=str(number))
    (work / "system.elf").write_bytes(fit(program, [("i2c_arm", "on")]))
    board = boot.Devicetree((TEST / BOARD.directory / "board.dtb").read_bytes())
    boot.add_can(board, "can1" if bus else None)
    eeprom = board.node("/i2c@3f804000").make_child("eeprom@50")
    eeprom.set_text("compatible", "microchip,24lc64")
    eeprom.set_cells("reg", 0x50)
    (work / "board.dtb").write_bytes(board.to_bytes())
    code = WORK.replace("NUMBER", str(number)).replace("PEER", str(bool(bus)))
    (work / "input").write_text(
        f"for m in {MODULES}; do modprobe $m; done; ip link set can0 up type can bitrate 500000 loopback {'off' if number or bus else 'on'}; ip link set eth0 up; "
        f"python3 -c {shlex.quote('exec(' + repr(code) + ')')}; exec sleep 600\n")
    (work / "device.txt").write_text(
        f"DEVICE_CPU_FREQ {boot.CPU_MHZ}\nDEBUG_FUNC_ENABLE_SKIP_CLOCK 1\nDEVICE_CONFIG_ARMV8A_JIT 1\n"
        "DEVICE_CONFIG_CONSOLE_STDIN 0\nDEVICE_CONFIG_ARMV8A_AARCH32_EL0 1\n"
        f"DEVICE_CONFIG_DEVICE_TREE {work / 'board.dtb'}\nDEVICE_CONFIG_SDCARD_IMAGE {card}\n"
        f"DEVICE_CONFIG_PL011_RX_FILE {work / 'input'}\nDEVICE_CONFIG_PL011_RX_PROMPT #%20\n")


VERSIONS = {"arm,pl011": 2, "pci1de4,1": 3}		# the others: 1


def in_use(snapshot, used):
    """What was in the middle of something, for each machine: a test that never meets it says nothing about it.
    used: for each type of a part, whether its file, of the version below, says so, or which part of it"""
    met = set()
    for number, machine in enumerate(json.loads((snapshot / "snapshot.json").read_text())["machines"][:2]):
        for part in machine["parts"]:
            if part["type"] not in used:
                continue
            version = VERSIONS.get(part["type"], 1)
            if part["version"] != version:
                raise SystemExit(f"this test reads version {version} of {part['type']}")
            what = used[part["type"]]((snapshot / part["file"]).read_bytes())
            if what:
                met.add(f"{number} {part['type']}" + (f" {what}" if isinstance(what, str) else ""))
    return met


def choose(snapshots, wanted, used):
    """The numbers of the snapshots to go on from: first one for each thing met, then those with the most in use"""
    met = [in_use(path, used) for path in snapshots]
    order = sorted(range(len(met)), key=lambda i: -len(met[i]))
    chosen, seen = [], set()
    for i in order:
        if met[i] - seen:
            chosen.append(i)
            seen |= met[i]
    chosen += [i for i in order if i not in chosen]
    return sorted(chosen[:wanted]), seen


class Machines:
    MODEL = boot.boards.ZERO2W
    WORK = "CAN, I2C, Ethernet"
    USED = {
        "brcm,bcm2835-spi": lambda data: data[1] & 0x80,		# CS: TA
        "brcm,bcm2835-i2c": lambda data: data[33 + data[29]],		# the bus, behind the bytes of the FIFO
        "microchip,mcp2515": lambda data: struct.unpack_from("<i", data, 134)[0] >= 0,		# the buffer that is sent
    }

    def __init__(self, options, directory):
        self.options, self.directory = options, directory
        self.works = [directory / str(n) for n in range(2)]
        self.write()

    def write(self):
        options, directory = self.options, self.directory
        for n, work in enumerate(self.works):
            write_machine(work, options.image, n, options.bus)
        self.delay, self.bus = DELAY, []
        if options.bus:
            (directory / "buses.json").write_text(json.dumps(
                {"buses": [{"name": "can1", "type": "can", "cycle_us": CYCLE, "delay_us": 0}]}))
            self.delay, self.bus = CYCLE, ["--device-bus", options.bus, "--bus-config", "buses.json"]

    def run(self, end, saves, name, restore=None):
        """Up to a time in us; the consoles"""
        command = [self.options.athrill, *self.bus, "--max-delay-usec", self.delay]
        if restore:
            command += ["--restore", restore]
        for time, path in saves:
            command += ["--save", f"{time}us:{path}"]
        for work in self.works:
            command += ["--machine", "-c4", "-m", TEST / self.MODEL.directory / "memory.txt", "-d", work / "device.txt", "--console-log", work / name,
                        "--log", work / "log", "-t", end * boot.CPU_MHZ, work / "system.elf"]
        result = subprocess.run([str(word) for word in command], cwd=self.directory, capture_output=True)
        if result.returncode:
            raise SystemExit(f"exit status {result.returncode}: {result.stderr.decode(errors='replace')[-2000:]}")
        self.messages = result.stderr.decode(errors="replace").splitlines()
        return [(work / name).read_bytes() for work in self.works]


def main(description=__doc__, make=Machines, start=START, instead=None):
    """make: the class, or one for each board, the first without --board. instead: called with the options in the place of the snapshots"""
    parser = argparse.ArgumentParser(description=description, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("athrill", "image"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    parser.add_argument("--first", type=int, default=(start + 1) * 1000, help="ms of the first save")
    parser.add_argument("--step", type=int, default=1400, help="us between two saves")
    parser.add_argument("--bus", type=lambda value: Path(value).resolve(), help="athrill_device_bus.so")
    parser.add_argument("--saves", type=int, default=60)
    parser.add_argument("--restores", type=int, default=8)
    parser.add_argument("--directory", type=Path, help="where the files are while it runs")
    if isinstance(make, dict):
        parser.add_argument("--board", choices=make, default=next(iter(make)), help="which Raspberry Pi (%(default)s)")
    options = parser.parse_args()
    if isinstance(make, dict):
        make = make[options.board]
    if instead:
        return instead(options)
    with tempfile.TemporaryDirectory(dir=options.directory) as directory:
        directory = Path(directory).resolve()
        machines = make(options, directory)
        times = [options.first * 1000 + i * options.step for i in range(options.saves + 1)]
        saves = [(time, directory / f"at-{time}") for time in times]
        whole = machines.run(times[-1] + machines.delay, saves, "whole")
        last = []
        for number, console in enumerate(whole):
            lines = console.decode(errors="replace").splitlines()
            done = [line.split() for line in lines if line.startswith("DONE ")]
            if not done or "STOPPED" in lines or "0" in done[-1][2:]:
                raise SystemExit(f"machine {number} does not work: {console.decode(errors='replace')[-1500:]}")
            last.append(" ".join(done[-1][2:]))
        print(f"{machines.WORK} at the end: {' and '.join(last)}", flush=True)
        chosen, met = choose([path for _, path in saves[:-1]], options.restores, machines.USED)
        print("In use at a save:", ", ".join(sorted(met)), flush=True)
        for i, (_, path) in enumerate(saves):
            if i not in chosen and i - 1 not in chosen:
                shutil.rmtree(path)
        failed = 0
        for i in chosen:
            (time, source), (following, expected) = saves[i:i + 2]
            output = directory / "restored"
            rest = machines.run(following + machines.delay, [(following, output)], "rest", source)
            difference = first_difference(expected, output)
            if not difference and any(part not in console for part, console in zip(rest, whole)):
                difference = "the console"
            if difference:
                failed += 1
                print(f"{time / 1000} ms: {difference}", flush=True)
            shutil.rmtree(output)
        print(f"{len(chosen)} restores of {options.saves} saves, {failed} differences")
        raise SystemExit(1 if failed else 0)


if __name__ == "__main__":
    main()
