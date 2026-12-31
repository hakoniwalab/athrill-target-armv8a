# Athrill Armv8-A: a Raspberry Pi on your computer

[![ctest](https://github.com/hakoniwalab/athrill-target-armv8a/actions/workflows/ctest.yml/badge.svg)](https://github.com/hakoniwalab/athrill-target-armv8a/actions/workflows/ctest.yml)

**The Raspberry Pi OS of your SD card starts on an emulated Raspberry Pi Zero 2 W, with its own kernel, drivers and
settings.** Log in on the serial console or with ssh. The card is only read. With `--board pi4` or `--board pi5` it
starts on a Raspberry Pi 4 or 5.

On macOS or Linux, run `python3 tools/raspberry_pi_os/boot.py my-card.img` after building, or with a
[downloaded](#download) `athrill3`. A whole `.img.xz` works too.
Use `--user me` for a new system. The guest writes to `raspberry-pi/card.img`. With ssh enabled, use `127.0.0.1:2222`.
Use `--screen` for VNC at `127.0.0.1:5901`, `--wifi` for the open 2.4 GHz `athrill` network, `--bluetooth` or `--can`.

This is the Armv8-A (Cortex-A53, Cortex-A72 and Cortex-A76) target of [Athrill](https://github.com/toppers/athrill), a lightweight
emulator with an exact virtual clock. With cores taking turns, the same virtual-time inputs give the same run.

## Where to start

| You want to | Go to |
| --- | --- |
| **Start the Raspberry Pi OS of an SD card** | [Raspberry Pi OS from your SD card](docs/raspberry-pi-os.md) (macOS, Linux) |
| **Start IEx on a Nerves SD card image** | [Nerves on the Zero 2 W, Pi 4 and Pi 5](docs/nerves.md) (macOS, Linux) |
| Try it without building | [Download](#download) |
| Build `athrill3` and run a first program | [Build and test](#build-and-test) |
| Save a running machine and go on from there | [Snapshots](docs/snapshot.md) |
| Know how it works, and how it is checked | [docs/design.md](docs/design.md), [docs/testing.md](docs/testing.md) |

## What runs

| Board | What is there |
| --- | --- |
| Raspberry Pi Zero 2 W | Raspberry Pi OS Lite (64-bit) from the image of an SD card: four cores, SD card, serial console, GPIO, SPI, I2C, PWM, Ethernet (a W5500 on SPI), Wi-Fi to an open access point, Bluetooth LE between machines, CAN (an MCP2515 on SPI), a screen with keyboard and mouse for a VNC viewer. 32-bit programs (`armhf`) run on the 64-bit system |
| Raspberry Pi 4 | Raspberry Pi OS Lite (64-bit) from the image of an SD card ([how](docs/raspberry-pi-os.md#raspberry-pi-4)): four cores, SD card, serial console, GPIO, SPI, I2C, PWM and Ethernet by a W5500 on SPI, not the board's own. Also Raspberry Pi's Linux 6.12.123 with BusyBox, built for the tests, with up to four cores and virtio Ethernet. The [Raspberry Pi Mouse driver](docs/testing.md#the-raspberry-pi-mouses-driver) uses GPIO, SPI, I2C and PWM with its board number set to 4 |
| Raspberry Pi 5 | Raspberry Pi OS Lite (64-bit) with its default kernel of 16 KiB pages, from the image of an SD card ([how](docs/raspberry-pi-os.md#raspberry-pi-5)): four cores, SD card, serial console, and behind PCIe the RP1 with its GPIO, UART 0, I2C 1, SPI 0, PWM 0, DMA, Ethernet and USB with a keyboard and mouse; Wi-Fi to an open access point, Bluetooth LE |
| QEMU's `virt` | the same Linux, for comparison with QEMU |
| None, or one of your own from a Devicetree | bare-metal programs and a two-task OS, with A64, A32 and T32 code |

`virt`, Pi 4 and Pi 5 use a GIC. The Zero 2 W uses BCM2837 interrupts and 448 MiB of RAM. It also boots the small Linux
image with virtio Ethernet. Raspberry Pi OS uses the W5500 by default. See [Linux](docs/testing.md#linux-testlinux).

Not there: the GPU, the camera, sound, WPA and 5 GHz Wi-Fi, Classic Bluetooth, and a 32-bit Raspberry Pi OS. The whole
list for the Zero 2 W is in [What is there](docs/raspberry-pi-os.md#what-is-there).

A64 includes floating point and SIMD. With `DEVICE_CONFIG_ARMV8A_AARCH32_EL0 1`, a 64-bit kernel can run
32-bit ARM and Thumb programs with VFP and Advanced SIMD. The card launcher sets this option and requests the JIT.

Up to four cores run (`-c 4`). By default they take turns on one host thread. On macOS and Linux, a single-machine
build can run each core in its own thread with `DEBUG_FUNC_PARALLEL_CORES 1`. This experimental mode tests concurrency.
Runs can differ in timing and order ([design](docs/design.md#cores-in-threads-of-their-own-experimental)).

### Raspberry Pi 5

```bash
python3 tools/raspberry_pi_os/boot.py --board pi5 --dir raspberry-pi-5 --user me my-download.img.xz
```

- **Start:** the unchanged system comes to its login prompt on the serial console, runs commands and powers off.
- **GPIO:** `gpioset`, `gpioget` and `gpiomon` work with the pins of the RP1.
- **Ethernet and ssh:** the board's own Ethernet gets its address by DHCP. `ssh -p 2222 me@127.0.0.1` leads to the system.
- **USB:** `lsusb` shows both controllers, and a keyboard with a mouse at the first one.
- **Wi-Fi and Bluetooth LE:** `--wifi` and `--bluetooth` switch them on. The system's own driver joins the open network `athrill`.
  Networks with a password are not supported on any board: remove the password setting in the guest.

The display is not there yet. The release `v0.1.1` does not have this
board: [build](#build-and-test) `athrill3`. See
[Raspberry Pi 5](docs/raspberry-pi-os.md#raspberry-pi-5).

## Download

[The release](https://github.com/hakoniwalab/athrill-target-armv8a/releases) has `athrill3` for macOS 14 or later on
Apple silicon (`macos-arm64`), Linux x86_64 with glibc 2.39 or later (`linux-x86_64`, Ubuntu 24.04) and Windows 10 or 11
(`windows-x64`), with the JIT and tick skip built in. The ready-made programs are those of `v0.1.1`; `v0.2.0` is source
only: [build](#build-and-test) it. In an empty directory (on Windows, in Git Bash):

```bash
NAME=athrill3-armv8a-v0.1.1-macos-arm64		# or -linux-x86_64, -windows-x64
URL=https://github.com/hakoniwalab/athrill-target-armv8a/releases/download/v0.1.1
curl -LO "$URL/$NAME.tar.gz"
curl -LO "$URL/SHA256SUMS"
grep "$NAME" SHA256SUMS | shasum -a 256 -c	# Linux and Windows: sha256sum -c
tar xzf "$NAME.tar.gz"
cd "$NAME"
./athrill3 -c1 -m hello/memory.txt -t 3000000 hello/hello.elf
```

`-t` is a limit in clocks: the run ends there with exit status 1. `BUILD-INFO.txt` has the commits and options of the build.

For a Raspberry Pi OS card (macOS, Linux), check out this repository at `v0.1.1`, with
[athrill-device](https://github.com/hakoniwalab/athrill-device) at the commit of [versions.txt](versions.txt) next to it
for the network, and give the launcher the program:
`python3 tools/raspberry_pi_os/boot.py my-card.img --athrill <the unpacked folder>/athrill3`.

## Build and test

Check out `athrill` (the core), [athrill-arm-common](https://github.com/hakoniwalab/athrill-arm-common)
(instructions and interrupts) and [athrill-device](https://github.com/hakoniwalab/athrill-device)
(the board from a Devicetree) next to this checkout. Use the commits in [versions.txt](versions.txt).

Use C and C++ compilers, CMake 3.16 or newer and threads. CMake finds libyaml through `pkg-config` (`yaml-0.1`).
Install libyaml with `brew install libyaml` or `apt install libyaml-dev`, or set `ATHRILL_DEVICE_YAML_SOURCE_DIR`
to its sources. The tests need Python 3 and a POSIX shell.

```bash
cmake -S . -B build
cmake --build build -j4
(cd build && ctest --output-on-failure)
```

`tools/hako.py` drives CMake from Python. It uses `cmake --fresh` and enables the JIT by default. `build` builds
only `athrill3`, `smoke` checks the hello program, `test` builds and runs the CTest suite, and `install` installs
`athrill3-armv8a`. It takes [sljit](https://github.com/zherczeg/sljit) and
[libyaml](https://github.com/yaml/libyaml) from checkouts next to this one. On Windows it builds with
[Zig](https://ziglang.org) and Ninja; Visual Studio is not needed.

```bash
python3 tools/hako.py doctor
python3 tools/hako.py build
python3 tools/hako.py smoke
python3 tools/hako.py test
python3 tools/hako.py --install-dir ../install install
```

Run the first program:

```bash
./build/athrill3 -c1 -m test/hello/memory.txt -t 3000000 test/hello/hello.elf
```

`-t` is a limit in clocks: the run ends there with exit status 1, here and in the examples below.

A board comes from a Devicetree, which the device configuration names
(`DEVICE_CONFIG_DEVICE_TREE <file>.dtb`, the path from the directory Athrill
starts in). Without one there is no interrupt controller. An example is
`test/interrupt`:

```bash
(cd test/interrupt && ../../build/athrill3 -c1 -m memory.txt -d device.txt -t 700000000 interrupt.elf)
```

## Several machines in one process

With `-DATHRILL_ENABLE_MULTI_INSTANCE=ON`, `athrill3 --machine <options> --machine <options>` runs several of these
computers side by side, each in a thread of its own. The cores of one machine then take turns: threads for the cores
(`DEBUG_FUNC_PARALLEL_CORES`) are for a build without it. With `-DATHRILL_BUILD_CPU_MODULE=ON` too, the build has
`athrill-cpu-armv8a.so`. With `--machine --cpu athrill-cpu-armv8a.so`, the `athrill3` of another target, such as an
STM32, runs these computers beside its own machines
([docs/multi-instance.md](https://github.com/toppers/athrill/blob/master/docs/multi-instance.md) in the core).

Build CPU modules on macOS or Linux from the same core checkout. Use `--console-port` with `athrill-console`
for individual consoles, or `--device-bus <module> --bus-config <json>` for shared buses.
`athrill3 --test FILE --record run.txt --junit result.xml` runs console tests in virtual time.
On macOS and Linux, named tests can fork from one boot.

## The JIT

`-DATHRILL_ENABLE_JIT=ON` builds a JIT that translates A64, A32 and T32 blocks into host code.
It needs [sljit](https://github.com/zherczeg/sljit) at
the commit of [versions.txt](versions.txt) next to this checkout, or at `ATHRILL_SLJIT_DIR`. It is off
until the device configuration says

```text
DEVICE_CONFIG_ARMV8A_JIT 1
```

With cores taking turns and the same virtual-time inputs, the JIT and interpreter should give the same results,
clocks and output. Device tick skipping is built in by default. Enable it for a run with

```text
DEVICE_CONFIG_DEVICE_TICK_SKIP 1
```

the devices that support it are asked again only when their next event is due.

## Documents

- [docs/raspberry-pi-os.md](docs/raspberry-pi-os.md): start Raspberry Pi OS from your SD card on the Zero 2 W, the Raspberry Pi 4 or 5
- [docs/snapshot.md](docs/snapshot.md): save a running machine and go on from there, and what cannot be saved yet
- [docs/design.md](docs/design.md): how an instruction runs, and the sources
- [docs/testing.md](docs/testing.md): how to run the tests, from single instructions to Linux on several cores

## Licence

MIT (see `LICENSE`). `src/cpu/decoder` is generated from Arm's
machine-readable architecture data and carries Arm's BSD 3-clause notice.
