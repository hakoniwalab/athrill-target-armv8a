# Raspberry Pi OS from your SD card

`tools/raspberry_pi_os/boot.py` starts the Raspberry Pi OS of an SD card on Athrill's
Raspberry Pi Zero 2 W: with the kernel, the Devicetree and the settings that are on the
card. The card is not changed. You give the tool an image of it, and the system works on a
copy of the image. Choose `--board pi4` for a [Raspberry Pi 4](#raspberry-pi-4) or
`--board pi5` for a [Raspberry Pi 5](#raspberry-pi-5).

These instructions are for macOS and Linux. For a Nerves image see [Nerves](nerves.md).

## 1. Build

You need git, CMake 3.16 or newer, C and C++ compilers, Python 3.8 or newer,
`pkg-config` and libyaml (`brew install libyaml`, `apt install libyaml-dev`).
In an empty directory:

```bash
git clone https://github.com/toppers/athrill.git
git clone https://github.com/hakoniwalab/athrill-arm-common.git
git clone https://github.com/hakoniwalab/athrill-device.git
git clone https://github.com/hakoniwalab/athrill-target-armv8a.git
git clone https://github.com/zherczeg/sljit.git
cd athrill-target-armv8a
for repo in athrill athrill-arm-common athrill-device sljit; do
  git -C "../$repo" checkout "$(awk -v name="$repo" '$1 == name {print $2}' versions.txt)"
done
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON
cmake --build build -j4
```

The next commands are for this directory, `athrill-target-armv8a`.

## 2. The image of a card

Use a whole disk image of 64-bit Raspberry Pi OS with an MBR and a FAT16 or FAT32 boot
partition. The launcher needs a 64-bit kernel and a Zero 2 W Devicetree. By default it
looks for `kernel8.img` and `bcm2710-rpi-zero-2-w.dtb` on the boot partition.
On a running Raspberry Pi, `uname -m` says `aarch64` for the 64-bit system.

### Your own card

Shut the Raspberry Pi down, put the card into the computer's reader and find its name:

```bash
diskutil list external		# macOS
lsblk				# Linux
```

It is the one with the size of the card, such as `/dev/disk4` or `/dev/sdb`. Read it into a
file. `if=` is what is read and `of=` is what is written: **with the card behind `of=`,
everything on it would be lost.** The file gets as large as the card.

```bash
# macOS, for /dev/disk4; the r makes it faster
diskutil unmountDisk /dev/disk4
sudo dd if=/dev/rdisk4 of=my-card.img bs=4m

# Linux, for /dev/sdb
sudo umount /dev/sdb?
sudo dd if=/dev/sdb of=my-card.img bs=4M status=progress
sudo chown $USER my-card.img
```

The image has what the card has, passwords and keys too. Keep it as you keep the card.

### A new system

Download a 64-bit image from <https://www.raspberrypi.com/software/operating-systems/>, such
as Raspberry Pi OS Lite. It can stay an `.img.xz`. As nobody has a login on it yet, add
`--user` and a name in the next step; the tool asks for a password and turns ssh on.

## 3. Start

```bash
python3 tools/raspberry_pi_os/boot.py my-card.img
```

For a new system, use the name of the file you downloaded:

```bash
python3 tools/raspberry_pi_os/boot.py my-download.img.xz --user me
```

The terminal is the serial console. Wait for the login prompt after the kernel messages.
Boot time depends on the image and host. A new system may restart to grow its file system.
The launcher starts four cores, enables AArch32 at EL0 and requests the JIT.

From another terminal:

```bash
ssh -p 2222 me@127.0.0.1
scp -P 2222 my-program me@127.0.0.1:
```

ssh says `Connection reset` or `Connection closed` until the system is up. With your own
card, ssh has to be on there (`sudo raspi-config`, or `sudo systemctl enable --now ssh` on the
serial console).

The host router forwards port 2222 to the guest's SSH port. Internet access depends on
the host's network and the guest's settings.

### With a screen

```bash
python3 tools/raspberry_pi_os/boot.py my-card.img --screen
```

gives the machine a display of 1280 x 720, a USB keyboard and a USB mouse. Connect a VNC viewer
to `127.0.0.1:5901`; there is no password, and only programs on this computer reach the port.
`--screen 5902` takes another port. The keyboard sends what a US keyboard sends. Raspberry Pi OS
expects a British one until you change it (`sudo raspi-config`, "Localisation Options").

The card needs `dwc2.dtbo` for USB in host mode. Drawing takes time.

### The same run again

```bash
python3 tools/raspberry_pi_os/boot.py my-card.img --fresh --no-network --seed 7
```

For repeatable runs, use the same image, seed, boot sequence and virtual-time inputs.
The seed and boot number determine the kernel's initial random seeds. The seed determines
the Ethernet and Wi-Fi addresses and the default Bluetooth address. An explicit nonzero
Bluetooth address in the card's Devicetree takes precedence. Give each machine a different seed.

`--no-network` skips the host router. For an isolated run, leave cable clients and the VNC
viewer disconnected and send no keys. The launcher starts one machine. To share virtual
time, use a multi-instance build and the [CAN](testing.md#can-on-the-zero-2-w) or
[Bluetooth](testing.md#bluetooth-on-the-zero-2-w-and-the-raspberry-pi-5) examples.

**Never make keys or passwords in a machine started with `--seed`.** Anyone who knows
the number can make them again.

## 4. End

```bash
sudo poweroff		# on the machine
```

ends Athrill too, and `sudo reboot` starts the system again. Ctrl+C does not go to the
machine: it ends Athrill at once, as if the power was cut.

What you did stays in the copy, `raspberry-pi/card.img`. Go on with it, without an image:

```bash
python3 tools/raspberry_pi_os/boot.py
```

An existing copy takes precedence even if you name another image. Use `--fresh IMAGE`
to replace it and lose the changes on it. `--user` works only when creating a copy.
The copy grows to at least 8 GiB by default. Set `--size` in GiB to change the minimum.
Use `--dir` for another system and `--ssh-port` for another port than 2222.
`--help` shows the rest.

## Wi-Fi

On the host, start a new system with Wi-Fi. For an existing copy, omit the image and `--user`.

```bash
python3 tools/raspberry_pi_os/boot.py --wifi --user me my-download.img.xz
```

At the guest console, set your Wi-Fi country once (here Japan). This switches Wi-Fi on.

```bash
sudo raspi-config nonint do_wifi_country JP
```

A few seconds later the access point `athrill` is in the list. Then join it.

```bash
nmcli dev wifi list
```

```bash
sudo nmcli dev wifi connect athrill
```

NetworkManager saves the connection. Once the guest has joined and ssh is enabled,
connect from the host:

```bash
ssh -p 2222 me@127.0.0.1
```

Checked with the Raspberry Pi OS releases trixie (Linux 6.18.65) and bookworm (Linux 6.12.119).
The stock driver sees one open 2.4 GHz access point. The model supports station mode
only, with no WPA or 5 GHz: a network with a password cannot be used, so remove that setting in the guest. Signal and speed are fixed because there is no radio.

With `--wifi`, the network program serves Wi-Fi and forwards SSH. Use `--wifi-port` to
choose its cable port. Ethernet is disconnected unless you give `--cable-port` for a
separate program such as `ethernet_tap.py`. With `--wifi --no-network` the access point
is still there. Add `--wifi-port 7700` to connect your own program to `127.0.0.1:7700`.
Use different ports for Wi-Fi and Ethernet. The card's Devicetree needs its Wi-Fi slot enabled:
`mmcnr@7e300000`, on the Raspberry Pi 5 `mmc@1100000`. Remove `dtoverlay=disable-wifi` before using `--wifi`.

## Raspberry Pi 4

```bash
python3 tools/raspberry_pi_os/boot.py --board pi4 --dir raspberry-pi-4 --user me my-download.img.xz
```

The same image starts on a Raspberry Pi 4 Model B with 1 GB, with the card's
`bcm2711-rpi-4-b.dtb` and the sections `[all]`, `[pi4]` and `[board-type=0x11]` of `config.txt`.
Name the board at every start, and give each board a directory of its own. ssh, `--screen`, `--seed`,
`--no-network`, `poweroff` and `reboot` work as on the Zero 2 W. With `--screen` the keyboard and the mouse are on
the USB-C socket, which `dtoverlay=dwc2,dr_mode=host` makes a host.

| | |
| --- | --- |
| There | four Cortex-A72 cores taking turns, 948 MiB of guest RAM, a simulated CPU frequency of 300 MHz, the SD card on its own controller (EMMC2), the serial console, GPIO, SPI 0, I2C 0 and 1, PWM 0, the watchdog, Ethernet by a W5500 on SPI 0, `vcgencmd`, 32-bit programs, a display and USB keyboard and mouse with `--screen` |
| Not there | the board's own Ethernet (GENET), PCIe with the USB sockets behind it, Wi-Fi, Bluetooth, CAN, the GPU, the DMA channels 11 to 14, virtual machines in the guest (KVM says that it is there, but it has no second translation stage) |

`--wifi`, `--bluetooth` and `--can` are not for this board.

## Raspberry Pi 5

```bash
python3 tools/raspberry_pi_os/boot.py --board pi5 --dir raspberry-pi-5 my-download.img.xz
```

The launcher reads the sections `[all]`, `[pi5]` and `[board-type=0x17]` of `config.txt`.
It uses the kernel named by `kernel=` when set. Otherwise it looks for `kernel_2712.img`
first and falls back to `kernel8.img`. With `auto_initramfs=1` it looks for the matching
`initramfs_2712` or `initramfs8`.

The default Devicetree is `bcm2712-rpi-5-b.dtb`. Linux starts all four Cortex-A76
cores, which support 16 KiB pages, and sees 1016 MiB of RAM. The serial console
is `ttyAMA10` on the board's debug connector between the HDMI sockets.

The Pi 5's Cortex-A76 implements the Armv8.1 LSE atomics and the Armv8.3
loads LDAPR, LDAPRB and LDAPRH. For these instructions the ID registers
report Atomic = 2 in `ID_AA64ISAR0_EL1` and LRCPC = 1 in `ID_AA64ISAR1_EL1`.
The other new instructions of Armv8.1, Armv8.2 and Armv8.3 are undefined
and absent from the ID registers.

The system starts from the card to the login prompt, runs commands and powers off.

| | |
|---|---|
| There | four Cortex-A76 cores taking turns, a simulated CPU frequency of 300 MHz, the SD card on its own controller, the serial console, the watchdog, `vcgencmd`, the PCIe root, and an RP1 with its clocks, GPIO (`gpioset`, `gpioget`, `gpiomon`), UART 0 (`/dev/ttyAMA0`, pins 14 and 15), I2C 1 (pins 2 and 3), SPI 0 (pins 7 to 11), PWM 0 (pins 12 to 15, 18 and 19), its DMA controller and Ethernet: the network and `ssh` as on the other boards. Both USB controllers with the ports of the real board. A keyboard with a mouse is plugged into the first one. It is what a display sends its keys to, so it stays silent until the board has one. As on a real one, `config.txt` switches the UART, I2C and SPI on: `dtparam=uart0=on`, `dtparam=i2c_arm=on`, `dtparam=spi=on`. `dtoverlay=pwm-2chan` gives the PWM to the pins 18 and 19. Nothing is connected to them. [Wi-Fi](#wi-fi) with `--wifi` and Bluetooth LE with `--bluetooth` |
| Not there | WPA and 5 GHz Wi-Fi and Classic Bluetooth. The display. Other USB devices. The other UARTs, I2C and SPI buses of the 40-pin connector, also in the RP1. The power button. The EEPROM of the boot loader: `rpi-eeprom-update.service` fails |

Its radio chip is a CYW43455. Linux gives it the firmware from the card. Bluetooth has a UART of its own, so the serial
console stays as it is. Without `--bluetooth` or `--wifi` that half is switched off. Remove `disable-bt-pi5` and
`disable-wifi-pi5` from the card's settings to use them.

`--screen` and `--can` are not for this board.

## What is there

| | |
| --- | --- |
| There | four cores taking turns on one host thread, 448 MiB of guest RAM, a simulated CPU frequency of 300 MHz, the SD card, the serial console, GPIO, SPI 0, the three I2C controllers, PWM 0, the watchdog, Ethernet, `vcgencmd` (fixed temperature, clocks and voltages), 32-bit programs (`armhf`), a display and USB keyboard and mouse with `--screen`, Bluetooth LE with `--bluetooth`, Wi-Fi with `--wifi` and CAN with `--can` |
| Not there | WPA and 5 GHz Wi-Fi, Classic Bluetooth, other USB devices, the camera, sound, the GPU and what draws with it, and the 32-bit system |

A Zero 2 W has no Ethernet. Here it has a W5500 on SPI 0 with chip select 0 (GPIO 8)
and interrupt GPIO 25. Raspberry Pi OS has the driver for it.

`--can` needs `mcp2515-can1.dtbo` and sets `oscillator=16000000,interrupt=24`. The chip is on SPI0
CE1 (GPIO 7). With `--can --no-network` the Ethernet cable is disconnected unless you give `--cable-port`.
In the guest, use `sudo ip link set can0 up type can bitrate 500000`. Alone the controller has
no peer to acknowledge frames. For two machines see
[the CAN tests](testing.md#can-on-the-zero-2-w).

`--bluetooth` switches the board's Bluetooth on. As on the real board, it has the large UART then, and the serial
console is `ttyS0` on the small one. Remove `disable-bt`, `miniuart-bt`, `pi3-disable-bt` and
`pi3-miniuart-bt` from the card's settings. Bluetooth LE supports advertising, scanning and
one connection at a time. For two machines on a shared radio bus see
[the Bluetooth tests](testing.md#bluetooth-on-the-zero-2-w-and-the-raspberry-pi-5). What the model can do is in `docs/bluetooth.md` of
athrill-device.

The I2C buses have no sensors attached.

The launcher reads a subset of `config.txt`, including `dtparam`, `dtoverlay` and up to eight
levels of `include`. It reads the sections `[all]`, `[pi0]`, `[pi0w]`, `[pi02]` and
`[board-type=0x12]`. It skips `vc4-` overlays and turns off devices the board lacks.
The card must supply `w5500.dtbo` and, without `--bluetooth`, `disable-bt.dtbo`.

The source image stays untouched. With `--user` the launcher adds `userconf.txt` and, if
needed, `ssh` to the boot partition of the new copy. The guest can write to the copy.

These messages of the kernel come from what is missing, and are no fault:

| Message | Why |
| --- | --- |
| `bcm2835_vchiq 3f00b840.mailbox: failed to set channelbase` | no GPU |
| `mmc0: host does not support reading read-only switch` | nor does the real board |

## If it does not work

| What you see | What it is |
| --- | --- |
| `ERROR: ... 32-bit ...` | the card has the 32-bit system |
| `ERROR: the network does not start` | another program, or another machine of this tool, has the port 2222: `--ssh-port 2223` |
| `Athrill ended with the status 1` | the lines before it say why; all are in `raspberry-pi/athrill.log` |
| no `login:` for minutes | the last kernel messages say what it waits for, often a mount in `/etc/fstab` that is not there |

See [testing.md](testing.md) for the launcher checks and the tests with a card image.
