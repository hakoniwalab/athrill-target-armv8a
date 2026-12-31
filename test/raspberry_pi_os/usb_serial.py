#!/usr/bin/env python3
"""Two Raspberry Pi 5 with Raspberry Pi OS: a USB serial adapter at the first (/dev/ttyACM0), whose other end is the
UART 0 of the second (/dev/ttyAMA0). Both send without a pause and compare what they receive, both ways at once.

python3 test/raspberry_pi_os/usb_serial.py build/athrill3 pi/card.img --bus ../athrill-device/build/athrill_device_bus.so [--transfer]

With --transfer: at 115200 bit/s, 64 KiB arrive in each direction, all of them right. When the second machine has
another speed, nothing arrives, and Athrill says why.
Without it, as snapshot.py: saves both in the middle, and goes on from the snapshots. Everything has to be the same as
without the interruption.
The image is only read: each machine starts a copy with a script instead of systemd.
SPDX-License-Identifier: MIT
"""
import json
from pathlib import Path
import sys
import tempfile

import snapshot
from bluetooth import INIT
from linux import fit
import boot

START = 19		# s of the guest: both begin then
CYCLE = 50		# us, of the bus
SIZE = 65536
BAUD = 115200
UART = "/pcie@1000120000/rp1@0/serial@c040030000"
SCRIPT = """export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root
mount -t proc p /proc; mount -t sysfs s /sys
[ NUMBER = 0 ] && modprobe cdc_acm
for i in $(seq 100); do [ -e DEVICE ] && break; sleep 0.1; done
ls -l DEVICE; stty -F DEVICE SPEED raw -echo
python3 /mnt/work.py; exec sleep 1000
"""
WORK = """import hashlib,os,threading,time
done=[0,0]
line=os.open('DEVICE',os.O_RDWR|os.O_NOCTTY)		# before the other machine sends
def block(machine,n):
    return hashlib.sha512(b'%d %d'%(machine,n)).digest()
def send():
    n=0
    while True:
        data=block(NUMBER,n)
        while data:
            data=data[os.write(line,data):]
        n+=1
        done[0]=64*n
def receive():
    n=0
    while True:
        data=b''
        while len(data)<64:
            data+=os.read(line,64-len(data))
        assert data==block(1-NUMBER,n),(n,data)
        n+=1
        done[1]=64*n
time.sleep(max(0,BEGIN-time.monotonic()))
for work in (receive,send):
    threading.Thread(target=work,daemon=True).start()
while threading.active_count()==3:
    print('DONE',NUMBER,*done,flush=True)
    time.sleep(0.05)
print('STOPPED',flush=True)
"""


class Serial(snapshot.Machines):
    MODEL = boot.boards.PI5
    SPEED = BAUD		# of the second machine
    WORK = "bytes sent and received"
    USED = {
        "athrill,usb-serial": lambda data: any(data[23:27]),		# characters that the host has not fetched
        "arm,pl011": lambda data: any(data[45:49]),		# characters that the driver has not read
    }

    def write(self):
        if not self.options.bus:
            raise SystemExit("--bus is needed: the serial line is between the machines")
        for number, work in enumerate(self.works):
            self.write_machine(number, work)
        (self.directory / "buses.json").write_text(json.dumps(
            {"buses": [{"name": "line", "type": "serial", "cycle_us": CYCLE, "delay_us": CYCLE}]}))
        self.delay, self.bus = CYCLE, ["--device-bus", self.options.bus, "--bus-config", "buses.json"]

    def write_machine(self, number, work):
        work.mkdir()
        card = work / "card.img"
        boot.card.copy_image(str(self.options.image), str(card), self.options.image.stat().st_size)
        values = {"NUMBER": number, "BEGIN": START, "DEVICE": ("/dev/ttyACM0", "/dev/ttyAMA0")[number],
                  "SPEED": (BAUD, self.SPEED)[number]}
        with boot.card.BootPartition(card, writable=True) as partition:
            for name, text in {"bt.sh": SCRIPT, "work.py": WORK}.items():
                for word, value in values.items():
                    text = text.replace(word, str(value))
                partition.add_file(name, text.encode())
        board = boot.Devicetree(boot.board_blob(False, self.MODEL))
        if number == 0:
            boot.add_usb_serial(board, "line")
        else:
            board.node(UART).set_text("athrill,bus", "line")
        with boot.card.BootPartition(card) as partition:
            program = boot.make_program(partition, serial_init=INIT, seed=number + 1, board=board, model=self.MODEL)
        (work / "system.elf").write_bytes(fit(program, [("uart0", "on")] if number else [], self.MODEL))
        (work / "board.dtb").write_bytes(board.to_bytes())
        (work / "device.txt").write_text(
            f"DEVICE_CPU_FREQ {boot.CPU_MHZ}\nDEBUG_FUNC_ENABLE_SKIP_CLOCK 1\nDEVICE_CONFIG_ARMV8A_JIT 1\n"
            f"DEVICE_CONFIG_CONSOLE_STDIN 0\nDEVICE_CONFIG_DEVICE_TREE {work / 'board.dtb'}\nDEVICE_CONFIG_SDCARD_IMAGE {card}\n")


class OtherSpeed(Serial):
    SPEED = BAUD // 2


def transfer(options):
    """64 KiB each way, and nothing at two speeds"""
    for make, seconds in (Serial, 7), (OtherSpeed, 2):
        with tempfile.TemporaryDirectory(dir=options.directory) as directory:
            machines = make(options, Path(directory).resolve())
            consoles = machines.run((START + seconds) * 1000000, [], "whole")
        received = []
        for number, console in enumerate(consoles):
            lines = console.decode(errors="replace").splitlines()
            done = [line.split() for line in lines if line.startswith("DONE ")]
            if not done or any(line.startswith("STOPPED") for line in lines):
                raise SystemExit(f"machine {number} does not work: {console.decode(errors='replace')[-1500:]}")
            received.append(int(done[-1][3]))
        told = [line for line in machines.messages if "characters are lost" in line]
        print(f"{BAUD} and {machines.SPEED} bit/s: {received[1]} bytes to the UART, {received[0]} from it, all right", *told, sep="\n")
        if make is Serial and (min(received) < SIZE or told) or make is OtherSpeed and (any(received) or len(told) != 2):
            raise SystemExit("FAILED")


if __name__ == "__main__":
    if "--transfer" in sys.argv:
        sys.argv.remove("--transfer")
        snapshot.main(__doc__, Serial, START, transfer)
    else:
        snapshot.main(__doc__, Serial, START)
