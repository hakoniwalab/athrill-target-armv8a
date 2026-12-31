#!/usr/bin/env python3
"""Two Raspberry Pi OS cards in one athrill3 find each other by Bluetooth LE and exchange values. No login needed.

python3 test/raspberry_pi_os/bluetooth.py build/athrill3 ../athrill-device/build/athrill_device_bus.so pi/card.img
With --board pi5 they are two Raspberry Pi 5 instead of two Raspberry Pi Zero 2 W.
The image is only read. Each machine starts its own copy with a script instead of systemd.
SPDX-License-Identifier: MIT
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "raspberry_pi_os"))
import boot

SECONDS = 100
SERVICE = "12345678-1234-5678-1234-56789abcde00"
VALUE = "12345678-1234-5678-1234-56789abcde01"
OFFERED = bytes(range(0x30, 0x30 + 60))
WRITTEN = b"WORLD" + bytes(range(1, 32))
# One of each for every connection after the first: the other side writes it, and this side offers the next one then.
REPEATED = [f"ROUND {n} ".encode() + bytes(range(16 * n, 16 * n + 28)) for n in (1, 2, 3)]
OFFERED_NEXT = [f"OFFER {n} ".encode() + bytes(range(16 * n + 100, 16 * n + 128)) for n in (1, 2, 3)]

# The kernel gives what is after -- to init.
INIT = '/bin/sh -- -c "mount -t devtmpfs d /dev; mount -t vfat -o ro /dev/mmcblk0p1 /mnt; . /mnt/bt.sh"'

# With more than one channel for ATT, the default of BlueZ 5.66, the offering Linux 6.12 mixes up two of them:
# answers arrive on the wrong one, and the other side closes it before it has the services.
ONE_CHANNEL = "sed -i '/^.GATT/a Channels = 1' /etc/bluetooth/main.conf"
START = """export PATH=/usr/sbin:/usr/bin:/sbin:/bin TERM=dumb HOME=/root
mount -t proc p /proc; mount -t sysfs s /sys; mount -t tmpfs r /run; mount -t tmpfs t /tmp
mount -o remount,rw /
modprobe hci_uart
mkdir -p /run/dbus; dbus-uuidgen --ensure; dbus-daemon --system --fork
[settings]
/usr/libexec/bluetooth/bluetoothd -n > /tmp/bluetoothd 2>&1 &
for i in $(seq 100); do [ -e /sys/class/bluetooth/hci0 ] && break; sleep 0.1; done
sleep 2
for f in /sys/class/rfkill/*/soft; do echo 0 > $f; done
sleep 1
until_shown() { for i in $(seq $2); do [ $(grep -a -o "$1" /tmp/out | wc -l) -ge $3 ] && return; sleep 0.5; done; echo "not shown: $1"; }
"""


def text(data):
    return " ".join(f"0x{byte:02x}" for byte in data)


def talk(*steps):
    """bluetoothctl with these lines. A number is a time to wait; ("text",) waits until bluetoothctl shows the text,
    for 30 seconds or for the number after it, once or as often as the third one says."""
    lines = ["rm -f /tmp/in; mkfifo /tmp/in; bluetoothctl < /tmp/in > /tmp/out 2>&1 &", "exec 3> /tmp/in"]
    for step in steps:
        if isinstance(step, tuple):
            shown, seconds, times = step + (30, 1)[len(step) - 1:]
            lines.append(f"until_shown '{shown}' {2 * seconds} {times}")
        elif isinstance(step, str):
            lines.append(f"echo '{step}' >&3; sleep 0.5")
        else:
            lines.append(f"sleep {step}")
    return "\n".join([*lines, "echo quit >&3; exec 3>&-; wait $!; cat /tmp/out", ""])


def dump(data):
    """The first line in which bluetoothctl shows the bytes"""
    return "  " + data[:16].hex(" ")


def again(number, value):
    """One more connection, in a new bluetoothctl: read, write another value, disconnect"""
    return f"echo REPEAT-{number}\n" + talk(
        "connect '$A'", ("ServicesResolved: yes",), "menu gatt", f"select-attribute {VALUE}",
        "read", ("  [0-9a-f][0-9a-f] [0-9a-f][0-9a-f] ",), f'write "{text(value)}"', 1, "back",
        "disconnect '$A'", ("Connected: no",))


# bluetoothctl of BlueZ 5.66 cannot select a value of its own, so there is no notification with it, and the next connection
# reads what was written last. The one of BlueZ 5.82 answers with nothing after a value was written to it, until it gets a
# value from this side.
GUESTS = (
    talk("menu gatt", f"register-service {SERVICE}", "yes", f"register-characteristic {VALUE} read,write,notify", text(OFFERED),
         "register-application", ("Application registered",), "back", "advertise.name athrill-one", "advertise on",
         ("otify sock acquired",), "menu gatt",
         f"select-attribute local {VALUE}",
         f'write "{text(OFFERED[::-1])}"',
         *(step for value, offer in zip(REPEATED, OFFERED_NEXT) for step in ((dump(value), 60), f'write "{text(offer)}"')),
         ("Connected: no", 30, 1 + len(REPEATED))),
    talk("scan on", ("athrill-one",), "scan off") +
    "A=$(bluetoothctl devices | grep athrill-one | cut -d' ' -f2)\n" +
    talk("connect '$A'", ("ServicesResolved: yes",), "menu gatt", f"select-attribute {VALUE}", "read", 1,
         f'write "{text(WRITTEN)}"', 1, "notify on", ("  3b 3a 39", 8), "notify off", 1, "back",
         "disconnect '$A'", ("Connected: no",)) +
    "".join(again(n, value) for n, value in enumerate(REPEATED, 1)) + "echo REPEAT-END\n")


def machine(work, image, number, as_is, model):
    work.mkdir()
    card = work / "card.img"
    boot.card.copy_image(str(image), str(card), 0)
    with boot.card.BootPartition(card, writable=True) as partition:
        script = START.replace("[settings]", ":" if as_is else ONE_CHANNEL) + GUESTS[number]
        partition.add_file("bt.sh", (script + "echo BT-END; exec sleep 1000\n").encode())
    board = boot.Devicetree(boot.board_blob(True, model))
    with boot.card.BootPartition(card) as partition:
        program = boot.make_program(partition, serial_init=INIT, seed=number + 1, bluetooth=True, board=board,
                                    model=model)
    board.node(model.bluetooth[1] + "/bluetooth").set_text("athrill,bus", "air")
    (work / "system.elf").write_bytes(program)
    (work / "board.dtb").write_bytes(board.to_bytes())
    (work / "device.txt").write_text(
        f"DEVICE_CPU_FREQ {boot.CPU_MHZ}\nDEBUG_FUNC_ENABLE_SKIP_CLOCK 1\nDEVICE_CONFIG_ARMV8A_JIT 1\n"
        f"DEVICE_CONFIG_CONSOLE_STDIN 0\nDEVICE_CONFIG_DEVICE_TREE {work / 'board.dtb'}\nDEVICE_CONFIG_SDCARD_IMAGE {card}\n")
    return ["--machine", "-c4", "-m", boot.board_file(model, "memory.txt"), "-d", str(work / "device.txt"),
            "--console-log", str(work / "console"), "--log", str(work / "log"),
            "-t", str(SECONDS * boot.CPU_MHZ * 1000000), str(work / "system.elf")]


def values(console):
    """The bytes that bluetoothctl shows: lines of up to 16 with their characters"""
    found = re.findall(r"^  ((?:[0-9a-f]{2} ){1,16}) ", console, re.M)
    return bytes.fromhex("".join(found))


def repeated(plain, can_offer):
    """Whether each connection after the first read the value of its own turn, and the other side got what each one wrote"""
    parts = re.split(r"REPEAT-\w+", plain[1])[1:-1]
    expected = [OFFERED[::-1], *OFFERED_NEXT] if can_offer else [WRITTEN, *REPEATED]
    for part, value in zip(parts, expected):
        shown = values(part)
        if not shown or shown != value * (len(shown) // len(value)):
            return False
        if "Connection successful" not in part or not re.search(r"Device .* Connected: no", part):
            return False
    places = [values(plain[0]).find(value) for value in REPEATED]
    return (len(parts) == len(REPEATED) and places[0] >= 0 and places == sorted(places) and
            len(re.findall(r"Device .* Connected: no", plain[0])) == 1 + len(REPEATED))


def run(args, directory):
    config = directory / "buses.json"
    config.write_text(json.dumps({"buses": [{"name": "air", "type": "radio"}]}))
    command = [str(args.athrill), "--device-bus", str(args.bus), "--bus-config", str(config), "--max-delay-usec", "1000"]
    works = [directory / str(n) for n in range(2)]
    for n, work in enumerate(works):
        command += machine(work, args.image, n, args.as_is, boot.boards.BOARDS[args.board])
    result = subprocess.run(command, cwd=directory, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                            text=True, errors="replace", timeout=900)
    record = [(work / "console").read_bytes() for work in works]
    plain = [re.sub(r"\x1b\[[0-9;?]*[a-zA-Z]|[\x01\x02]", "", console.decode(errors="replace")).replace("\r", "\n")
             for console in record]
    first = plain[1].split("REPEAT-")[0]
    counts = [line for line in result.stderr.splitlines() if "device bus: bus air," in line]
    can_notify = "Too many arguments" not in plain[0]
    if not can_notify:
        boot.say("bluetoothctl of this image cannot send a notification: not checked")
    checks = {
        "exit status": result.returncode == 0,
        "connected": "Connection successful" in first,
        "read": OFFERED in values(first),
        "notified": not can_notify or OFFERED[::-1] in values(first),
        "written": WRITTEN in values(plain[0]),
        "disconnected": all(re.search(r"Device .* Connected: no", console) for console in (plain[0], first)),
        "connected, read, written and disconnected three times more": repeated(plain, can_notify),
        "to the end": all("BT-END" in console for console in plain),
        "both on the air": len(counts) == 2,
    }
    failed = [name for name, passed in checks.items() if not passed]
    if failed:
        raise RuntimeError("\n".join([*(console[-5000:] for console in plain), result.stderr[-2000:], f"not {failed}"]))
    return record, counts


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("athrill", "bus", "image"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    parser.add_argument("--runs", type=int, default=2, help="how often (%(default)s)")
    parser.add_argument("--board", choices=[name for name, model in boot.boards.BOARDS.items() if "bluetooth" in model.options],
                        default="zero2w", help="which Raspberry Pi (%(default)s)")
    parser.add_argument("--as-is", action="store_true", help="leave BlueZ's settings as they are on the card")
    args = parser.parse_args()
    first = None
    for number in range(args.runs):
        with tempfile.TemporaryDirectory() as directory:
            record = run(args, Path(directory).resolve())
        first = first or record
        if record != first:
            raise RuntimeError(f"run {number + 1} is not the same as the first")
        print(f"Run {number + 1}: passed", flush=True)
    print(*first[1], sep="\n")
    print("Record", hashlib.sha256(b"".join(first[0]) + "\n".join(first[1]).encode()).hexdigest()[:16])


if __name__ == "__main__":
    main()
