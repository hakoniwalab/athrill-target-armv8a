# Nerves on the Raspberry Pi Zero 2 W and Raspberry Pi 4

Run the firmware from a new Nerves project on Athrill and use IEx from your terminal.
The launcher reads the kernel, device tree, overlays and root file system from a
whole SD card image. Each machine writes to a separate copy.

| MIX_TARGET | Athrill board | Default Nerves IEx | With `--nerves` |
| --- | --- | --- | --- |
| `rpi0_2` | `zero2w` | UART (`ttyAMA0`) | Serial terminal |
| `rpi4` | `pi4` | HDMI (`tty1`) | Serial terminal, or `tty1` with `--screen` |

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

```sh
mix nerves.new hello_nerves
cd hello_nerves
MIX_TARGET=rpi0_2 mix deps.get
MIX_TARGET=rpi0_2 mix firmware.image rpi0_2.img
MIX_TARGET=rpi4 mix deps.get
MIX_TARGET=rpi4 mix firmware.image rpi4.img
cd ../athrill-target-armv8a
```

`mix firmware.image` builds the firmware and writes a whole card. The smaller
`.fw` update bundle cannot be booted directly.

## Start one machine at a time

[Build Athrill](../README.md#build-and-test) with the JIT, or add
`--athrill /path/to/athrill3` to the commands below to use a
[release executable](../README.md#download). Use the launcher from this checkout.

```sh
python3 tools/raspberry_pi_os/boot.py --nerves --board zero2w --size 1 --dir ../zero-card ../hello_nerves/rpi0_2.img
python3 tools/raspberry_pi_os/boot.py --nerves --board pi4 --size 1 --dir ../pi4-card ../hello_nerves/rpi4.img
```

Wait for `iex(1)>`. The first boot can take several minutes. Try the following
expressions separately. The first two return `42` and `:world`. The next two
identify the firmware and the simulated board. Finish with `poweroff`.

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
- Skip Raspberry Pi OS user provisioning, the extra W5500 overlay and the host
  router. This check does not exercise networking or SSH.

## Observations

Tested on Linux x86-64 with the JIT build and the v0.1.1 release executable,
`nerves_bootstrap` 1.18.0, Nerves 1.15.2, both Nerves systems at 2.2.5,
Elixir 1.20.4 and Erlang/OTP 29.1.2.

Both boards reported a VCHIQ initialization error and disabled shell history on
the first boot. IEx still accepted input. After powering off and starting the
same card again, both mounted `/dev/mmcblk0p7` read-write at `/root`.

- On the Pi 4, the initial F2FS and shell history warnings cleared.
- On the Zero 2 W, the ext4 and history warnings recurred. In this image
  `/etc/erlinit.config` tries `/dev/mmcblk0p3` for `/root`, while the firmware
  metadata selects `/dev/mmcblk0p7`. The launcher leaves both settings intact.
