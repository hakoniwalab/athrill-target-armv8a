# Your Raspberry Pi 5 on your computer

The 64-bit Raspberry Pi OS of an SD card starts on an emulated Raspberry Pi 5, with its own kernel. Nothing has to be
built. You need a Mac with Apple silicon (macOS 14 or later) or Linux x86_64 (Ubuntu 24.04 or later, WSL2 too), and
Python 3.8 or later.

## 1. Get Athrill

In an empty folder:

```bash
NAME=athrill3-armv8a-v0.3.0-macos-arm64		# Linux, WSL2: athrill3-armv8a-v0.3.0-linux-x86_64
curl -LO "https://github.com/hakoniwalab/athrill-target-armv8a/releases/download/v0.3.0/$NAME.tar.gz"
tar xzf "$NAME.tar.gz"
cd "$NAME"
```

## 2. Get a system

**A new one.** Download Raspberry Pi OS Lite (64-bit) from
<https://www.raspberrypi.com/software/operating-systems/>. Leave it as the `.img.xz` it is.
This is also the way if your Raspberry Pi starts from an SSD.

**Or your own SD card.** Shut the Raspberry Pi down, put the card into a reader at your computer, and read it into a file
`my-card.img` as [described here](raspberry-pi-os.md#your-own-card). Mind what stands behind `of=`. The file gets as large as
the card, and Athrill works on a copy of it, so have twice that space. Your card is not changed.

**Keep that file to yourself.** It has everything of your card: passwords, Wi-Fi settings and keys.

## 3. Start

A new system needs a user. Choose a name; you are asked for a password:

```bash
python3 tools/raspberry_pi_os/boot.py --board pi5 --user me my-download.img.xz
```

Your own card has its users already:

```bash
python3 tools/raspberry_pi_os/boot.py --board pi5 my-card.img
```

The terminal is the serial console of the Raspberry Pi. The first start of a new system takes several minutes. Log in when
it asks. From another terminal, `ssh -p 2222 me@127.0.0.1` works too, if ssh is on in the system.

Try `cat /proc/device-tree/model`, `lscpu`, `lsusb` or `pinctrl`.

End it with `sudo poweroff`. To go on where you were, start it again without an image:

```bash
python3 tools/raspberry_pi_os/boot.py --board pi5
```

## What to expect

- There is no display: also a system with a desktop shows only the text console.
- The network is the cable. Wi-Fi networks with a password do not work.
- The GPU, the camera, sound, and what is connected to your real board are not there. An SSD is not there either.
- It is slower than the real board, and its timing is not that of the real board.

New systems were tested. A card that has been used for a long time is an experiment: it can hold settings nobody has tried
here. If it does not start, [an issue](https://github.com/hakoniwalab/athrill-target-armv8a/issues) with the last lines of the
console helps. Look through them first, and take out names, addresses and serial numbers.

More: [Raspberry Pi OS from your SD card](raspberry-pi-os.md).
