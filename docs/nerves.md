# Nerves on the Raspberry Pi Zero 2 W, Pi 4 and Pi 5

Run the firmware from a new Nerves project on Athrill and use IEx from your terminal.
The launcher reads the kernel, device tree, overlays and root file system from a
whole SD card image. Each machine writes to a separate copy.

| MIX_TARGET | Athrill board | Default Nerves IEx | With `--nerves` |
| --- | --- | --- | --- |
| `rpi0_2` | `zero2w` | UART (`ttyAMA0`) | Serial terminal |
| `rpi4` | `pi4` | HDMI (`tty1`) | Serial terminal, or `tty1` with `--screen` |
| `rpi5` | `pi5` | HDMI (`tty1`) | Debug UART (`ttyAMA10`) in the serial terminal |

## What is Nerves

Nerves is an open-source framework for building embedded systems with
[Elixir](https://elixir-lang.org/). It packages your application, the
[Erlang](https://www.erlang.org/) runtime and a minimal Linux system into a
firmware image for your board. Once the board boots, you can use IEx, Elixir's
interactive shell, to call functions in your running application.

For more information, see [https://nerves-project.org/](https://nerves-project.org/).

## Make the images

See [Observations](#observations) for the versions used in our tests.

Use the [Nerves installation instructions](https://hexdocs.pm/nerves/installation.html)
and a host with an SSH public key for the default project. In the directory **beside**
this checkout, run the following commands. Leave the generated files as they are.
You only need the two `MIX_TARGET` commands for your board.

```sh
mix nerves.new hello_nerves
cd hello_nerves
MIX_TARGET=rpi0_2 mix deps.get
MIX_TARGET=rpi0_2 mix firmware.image rpi0_2.img
MIX_TARGET=rpi4 mix deps.get
MIX_TARGET=rpi4 mix firmware.image rpi4.img
MIX_TARGET=rpi5 mix deps.get
MIX_TARGET=rpi5 mix firmware.image rpi5.img
cd ../athrill-target-armv8a
```

`mix firmware.image` builds the firmware and writes a whole card. The smaller
`.fw` update bundle cannot be booted directly.

## Prepare Athrill

For the Zero 2 W and Pi 4, you can skip the build.
[Download the v0.1.1 executable](../README.md#download) and add
`--athrill /path/to/athrill3` to the launch and test commands below.
Keep using `boot.py` from this checkout with the downloaded executable.

For the Pi 5, build **this checkout** with the JIT enabled. The Pi 5 Nerves
image uses Cortex-A76 instructions added to Athrill after the `v0.2.0` tag.

The build needs Git, CMake 3.16 or newer, C and C++ compilers, Python 3.8 or
newer, `pkg-config` and libyaml (`brew install libyaml` on macOS,
`apt install libyaml-dev` on Debian or Ubuntu). Run these commands from
`athrill-target-armv8a`. They clone the four dependencies alongside it and
select the commits in [versions.txt](../versions.txt).

```bash
git clone https://github.com/toppers/athrill.git ../athrill
git clone https://github.com/hakoniwalab/athrill-arm-common.git ../athrill-arm-common
git clone https://github.com/hakoniwalab/athrill-device.git ../athrill-device
git clone https://github.com/zherczeg/sljit.git ../sljit
for repo in athrill athrill-arm-common athrill-device sljit; do
  git -C "../$repo" checkout "$(awk -v name="$repo" '$1 == name {print $2}' versions.txt)"
done
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DATHRILL_ENABLE_JIT=ON
cmake --build build -j4
```

## Start one machine at a time

Run the command for your board from the root of this checkout.

```sh
python3 tools/raspberry_pi_os/boot.py --nerves --board zero2w --size 1 --dir ../zero-card ../hello_nerves/rpi0_2.img
python3 tools/raspberry_pi_os/boot.py --nerves --board pi4 --size 1 --dir ../pi4-card ../hello_nerves/rpi4.img
python3 tools/raspberry_pi_os/boot.py --nerves --board pi5 --size 1 --dir ../pi5-card ../hello_nerves/rpi5.img
```

Wait for `iex(1)>`. The first boot can take several minutes. Try the following
expressions separately. The first two return `42` and `:world`. The next two
identify the firmware and the simulated board. On the Pi 5, expect
`"rpi5"` and `"Raspberry Pi 5"`. Finish with `poweroff`.

```elixir
6 * 7
HelloNerves.hello()
Nerves.Runtime.KV.get_active("nerves_fw_platform")
File.read!("/proc/device-tree/model") |> String.trim_trailing(<<0>>)
poweroff
```

For the Pi 4's standard display console, add `--screen 5901` and connect a VNC
viewer to `127.0.0.1:5901`. The viewer sends keys to the simulated USB keyboard.
In this mode the serial terminal shows boot messages and points to `tty1`.

The launcher reuses `card.img` in the directory passed to `--dir`, even if the
source image changed. Use a new directory to try a new image. `--fresh` replaces
the working copy and discards its contents.

## Check the serial console automatically

These optional checks run on Linux or macOS with Python 3.8+ and the standard
library. Each starts a temporary copy of an image built above, waits for IEx,
checks the answers and the running application, and powers off.

```sh
python3 test/raspberry_pi_os/nerves.py rpi0_2 ../hello_nerves/rpi0_2.img
python3 test/raspberry_pi_os/nerves.py rpi4 ../hello_nerves/rpi4.img
python3 test/raspberry_pi_os/nerves.py rpi5 ../hello_nerves/rpi5.img
```

## What the launcher does

- Follow the normal `boot_partition` from the first FAT partition's `autoboot.txt`.
  The slot's own `cmdline.txt` selects the root partition. Trial boots and rollback
  are outside the scope of this mode.
- Use the card's `miniuart-bt` overlay for PL011. The Zero 2 W selects it in
  `config.txt`. The launcher applies it on the Pi 4. For headless Pi 4 boots it
  appends `-- -c ttyAMA0` to the in-memory kernel command line. Linux passes
  `-c ttyAMA0` to `erlinit`. With `--screen`, the launcher leaves the default
  IEx terminal in place and selects USB host mode for the keyboard.
- On the Pi 5, use the BCM2712 debug UART (`serial10`). The launcher maps
  the kernel console to `ttyAMA10` and passes `-- -c ttyAMA10` in memory
  so that `erlinit` starts IEx there. The Pi 5 has no `--screen` support.
- Skip Raspberry Pi OS user provisioning, the extra W5500 overlay and the host
  router. This check does not exercise networking or SSH.

## Observations

All three boards reached IEx on Linux x86-64 with the JIT build, `nerves_bootstrap`
1.18.0, Nerves 1.15.2, Nerves systems 2.2.5, Elixir 1.20.4 and Erlang/OTP 29.1.2.
The Zero 2 W and Pi 4 were also tested with the v0.1.1 executable.

You can ignore the following messages when checking IEx over the serial console.

| Message | Board | What it means |
| --- | --- | --- |
| `not on this board` | All three | The launcher disables unsupported devices. The console UART is still available. |
| `Not found: ElfDwarfLine` | All three | The ELF file created by the launcher has no source line information. |
| `vc4-kms-v3d is left out` | All three | Athrill does not emulate the GPU. |
| `failed to set channelbase` and `Could not initialize vchiq platform` | Zero 2 W, Pi 4 | The kernel cannot communicate with the GPU. |
| `dtoverlay=ramoops has no effect` | Pi 4, Pi 5 | The card has no `ramoops.dtbo` overlay. |
| `dtparam=audio=on has no effect` | Pi 5 | The device tree has no `audio` parameter. |
| `GEM doesn't support hardware ptp` | Pi 5 | The Ethernet controller lacks hardware support for the Precision Time Protocol. |

On the first boot, Erlang printed two `ERROR REPORT` messages on all three
boards, one about `erlang-shell-log.siz` (`enoent`) and one saying
`Disabling shell history logging`. Nerves re-enabled shell history after
formatting the data partition. All three boards saved commands from the first
session.

To check this in IEx, run `Application.get_env(:kernel, :shell_history)`.
It returned `:enabled` on the first boot. To repeat the check, run `poweroff`
and boot again with the same `--dir` and no `--fresh`.

- **Pi 4 and Pi 5.** History stayed `:enabled`. Both the history messages and
  the initial `Can't find valid F2FS filesystem` warnings cleared.
- **Zero 2 W.** On subsequent boots, `EXT4-fs (mmcblk0p3)` and the history
  messages recurred. History was `:disabled`. The Up arrow could not recall
  previous commands, and IEx saved no new commands. Files written to `/root`
  still survived a reboot.

In the Zero 2 W image, `/etc/erlinit.config` tries to mount `/dev/mmcblk0p3`
at `/root`. Nerves later mounts `/dev/mmcblk0p7` there, as specified in the
firmware metadata. The launcher leaves both settings intact. In a separate
test on Athrill, changing only the `/root` entry in `erlinit.config` to
`/dev/mmcblk0p7` restored history across reboots.
