#!/usr/bin/env python3
"""As snapshot.py, for Bluetooth, Wi-Fi, USB and the screen: saves two Raspberry Pi Zero 2 W with Raspberry Pi OS while they
use them, and goes on from the snapshots. Everything has to be the same as without the interruption.

python3 test/raspberry_pi_os/snapshot_wireless.py build/athrill3 pi/card.img --bus ../athrill-device/build/athrill_device_bus.so

The machines connect by Bluetooth LE, exchange packets, disconnect and scan, again and again. Each sends frames over Wi-Fi to
the access point of its chip and scans, asks its USB keyboard who it is, and draws on the screen, which nobody looks at.
With --board pi5 they are two Raspberry Pi 5, whose USB and screen are not there.
The image is only read: each machine starts a copy with a script instead of systemd.
SPDX-License-Identifier: MIT
"""
import json
import struct

import snapshot
from bluetooth import INIT
import boot

START = 20		# s of the guest: the work begins then
CYCLE = 1000		# us, of the air
SCRIPT = """export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root
mount -t proc p /proc; mount -t sysfs s /sys
modprobe brcmfmac; modprobe hci_uart
for i in $(seq 200); do [ -e /sys/class/bluetooth/hci0 ] && [ -e /sys/class/net/wlan0 ] && break; sleep 0.1; done
sleep 3
for f in /sys/class/rfkill/*/soft; do echo 0 > $f; done
ip link set wlan0 up; iw dev wlan0 connect athrill
python3 /mnt/work.py; exec sleep 1000
"""
WORK = """import ctypes,fcntl,glob,os,socket,struct,subprocess,threading,time
n=NUMBER
peer=bytes.fromhex('PEER')
done=[0]*len('WORKS'.split(','))

class Radio:
    # The whole controller for this program, HCI_CHANNEL_USER
    def __init__(self):
        self.s=socket.socket(31,socket.SOCK_RAW,1)
        address=struct.pack('=HHH',31,0,1)
        assert ctypes.CDLL(None,use_errno=True).bind(self.s.fileno(),address,6)==0,ctypes.get_errno()
        self.s.settimeout(20)
        self.command(0x0c03)
        self.command(0x0c01,b'\\xff'*7+b'\\x3f')
        self.command(0x2001,b'\\xff'+bytes(7))
        self.reports=0
    def get(self,*kinds):
        # an event as (code or 0x3e00 and the number of an LE event, parameters), or data
        while True:
            p=self.s.recv(1024)
            if p[0]==2:
                found=2,p[5:]
            elif p[1]==0x3e:
                found=0x3e00|p[3],p[4:]
            else:
                found=p[1]<<8,p[3:]
            if found[0]==0x3e02:
                self.reports+=1
            if found[0] in kinds:
                return found
    def command(self,code,data=b'',status=False):
        self.s.send(struct.pack('<BHB',1,code,len(data))+data)
        while True:
            kind,p=self.get(0x0e00,0x0f00)
            if struct.unpack_from('<H',p,2 if kind==0x0f00 else 1)[0]==code:
                assert p[0 if kind==0x0f00 else 3]==0,(hex(code),p)
                return
    def say(self,data):
        self.s.send(struct.pack('<BHH',2,0x40,len(data))+data)

def packet(who,i):
    return struct.pack('<HHII',23,0x40,who,i)+bytes(15)
def bluetooth():
    radio=Radio()
    radio.command(0x2006,struct.pack('<HHBBB6sBB',0x20,0x20,0,0,0,bytes(6),7,0))
    radio.command(0x2008,b'\\x03\\x02\\x01\\x06'+bytes(28))
    i=0
    while True:
        if n==0:
            radio.command(0x200a,b'\\1')
        else:
            radio.command(0x200b,struct.pack('<BHHBB',1,0x10,0x10,0,0))
            radio.command(0x200c,b'\\1\\0')
            radio.get(0x3e02)
            radio.command(0x200c,b'\\0\\0')
            radio.command(0x200d,struct.pack('<HHBB6sBHHHHHH',0x10,0x10,0,0,peer,0,6,6,0,100,0,0))
        kind,p=radio.get(0x3e01)
        assert p[0]==0,p
        for _ in range(20):
            if n:
                for k in range(3):
                    radio.say(packet(n,i+k))
            for k in range(3):
                kind,p=radio.get(2,0x0500)
                assert kind==2 and p==packet(1-n,i+k),(kind,p,i+k)
            if not n:
                for k in range(3):
                    radio.say(packet(n,i+k))
            i+=3
            done[0]=i
        if n:
            radio.command(0x0406,b'\\x40\\0\\x13')
        radio.get(0x0500)
def wifi():
    s=socket.socket(socket.AF_PACKET,socket.SOCK_RAW)
    s.bind(('wlan0',0x88b5))
    i=0
    while True:
        s.send(b'\\xff'*6+bytes([2,0,0,0,0,n])+b'\\x88\\xb5'+bytes([i%256])*1000)
        i+=1
        done[1]=i
        time.sleep(0.002)
def scan():
    while True:
        assert b'athrill' in subprocess.run(['iw','dev','wlan0','scan'],capture_output=True).stdout
        time.sleep(0.1)
def usb():
    class Request(ctypes.Structure):
        _fields_=[('type',ctypes.c_uint8),('request',ctypes.c_uint8),('value',ctypes.c_uint16),('index',ctypes.c_uint16),
                  ('length',ctypes.c_uint16),('timeout',ctypes.c_uint32),('data',ctypes.c_void_p)]
    d=os.open(sorted(glob.glob('/dev/bus/usb/001/*'))[-1],os.O_RDWR)
    data=ctypes.create_string_buffer(255)
    first=None
    while True:
        for value in (0x100,0x200):
            size=fcntl.ioctl(d,0xc0185500,Request(0x80,6,value,0,255,1000,ctypes.addressof(data)))
            assert size>=18,size
        first=first or data.raw
        assert data.raw==first
        done[2]+=1
def screen():
    d=os.open('/dev/fb0',os.O_WRONLY)
    while True:
        os.pwrite(d,struct.pack('<I',done[3])*2048,done[3]%64*8192)
        done[3]+=1
        time.sleep(0.003)
time.sleep(max(0,START-time.monotonic()))
works=(WORKS,scan)
for work in works:
    threading.Thread(target=work,daemon=True).start()
while threading.active_count()==1+len(works):
    print('DONE',n,*done,flush=True)
    time.sleep(0.05)
print('STOPPED',flush=True)
"""


def is_connected(data):
    """Whether the Bluetooth chip has a connection: what comes before that in its file depends on other values"""
    at = 33
    def number(size):
        nonlocal at
        at += size
        return int.from_bytes(data[at - size:at], "little")
    used = number(4)
    if used:
        at += 4 + min(used, 259)
    at += number(4)		# bytes for the host
    if number(1):
        at += 16		# a patch
    at += 248 + 8 + 3 + 2 + 2 + 2 + 1 + 4 + 4 + 1 + 6 + 8		# settings
    at += 5		# advertising
    for _ in range(2):
        at += number(1)
    if number(1):
        at += 12
    at += 6		# scan
    if number(1):
        at += 8
        if number(1):
            at += 8 * min(number(4), 32)
    at += 5		# looking for a peer
    if number(1):
        at += 26
    return number(1)


class Wireless(snapshot.Machines):
    WORK = "Bluetooth, Wi-Fi, USB, screen"
    WORKS = "bluetooth,wifi,usb,screen"
    USED = {
        "brcm,bcm43438-bt": is_connected,
        "brcm,bcm2835-sdhci": lambda data: any(data[67:71]),		# length of the transfer
        "athrill,sdio-card": lambda data: any(data[9:13]),		# the same
        "brcm,bcm2835-usb": lambda data: any(data[-3:]),		# a request to the keyboard without its end
    }

    def write(self):
        if not self.options.bus:
            raise SystemExit("--bus is needed: Bluetooth is between the machines")
        for number, work in enumerate(self.works):
            self.write_machine(number, work)
        (self.directory / "buses.json").write_text(json.dumps(
            {"buses": [{"name": "air", "type": "radio", "cycle_us": CYCLE}]}))
        self.delay, self.bus = CYCLE, ["--device-bus", self.options.bus, "--bus-config", "buses.json"]

    def write_machine(self, number, work):
        work.mkdir()
        card = work / "card.img"
        boot.card.copy_image(str(self.options.image), str(card), self.options.image.stat().st_size)
        peer = boot.seed_address(2 - number, "bluetooth")[::-1]		# HCI has it in this order
        code = WORK.replace("NUMBER", str(number)).replace("PEER", peer.hex()).replace("START", str(START)).replace("WORKS", self.WORKS)
        with boot.card.BootPartition(card, writable=True) as partition:
            partition.add_file("bt.sh", SCRIPT.encode())
            partition.add_file("work.py", code.encode())
        board = boot.Devicetree(boot.board_blob(True, self.MODEL))
        with boot.card.BootPartition(card) as partition:
            program = boot.make_program(partition, screen="screen" in self.MODEL.options, serial_init=INIT, seed=number + 1, bluetooth=True, board=board,
                                        wifi=True, ethernet=False, model=self.MODEL)
        board.node(self.MODEL.bluetooth[1] + "/bluetooth").set_text("athrill,bus", "air")
        (work / "system.elf").write_bytes(program)
        (work / "board.dtb").write_bytes(board.to_bytes())
        (work / "device.txt").write_text(
            f"DEVICE_CPU_FREQ {boot.CPU_MHZ}\nDEBUG_FUNC_ENABLE_SKIP_CLOCK 1\nDEVICE_CONFIG_ARMV8A_JIT 1\n"
            f"DEVICE_CONFIG_CONSOLE_STDIN 0\nDEVICE_CONFIG_DEVICE_TREE {work / 'board.dtb'}\nDEVICE_CONFIG_SDCARD_IMAGE {card}\n")


class Pi5(Wireless):
    MODEL = boot.boards.PI5
    WORK = "Bluetooth, Wi-Fi"
    WORKS = "bluetooth,wifi"
    USED = {
        **{name: Wireless.USED[name] for name in ("brcm,bcm43438-bt", "athrill,sdio-card")},
        "brcm,bcm2712-sdhci": lambda data: any(a & b for a, b in zip(data[40:44], data[48:52])),		# an interrupt
        "brcm,bcm7271-uart": lambda data: data[33] or any(data[47:55]),		# an interrupt, characters in the FIFOs
    }


if __name__ == "__main__":
    snapshot.main(__doc__, {"zero2w": Wireless, "pi5": Pi5}, START)
