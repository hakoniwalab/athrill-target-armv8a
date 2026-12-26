# athrill-target-armv8a

An Armv8-A (AArch64) target for the [Athrill](https://github.com/toppers/athrill)
CPU emulator. The goal is to run the Linux of a Raspberry Pi 4 (Cortex-A72),
and on it the unmodified software of the
[Raspberry Pi Mouse](https://github.com/rt-net/raspimouse_description), as a
Hakoniwa simulation.

## Status

Stages 1 to 4 of 6 are done: Raspberry Pi's Linux 6.12 boots to a shell on the
board of a Raspberry Pi 4, and the mouse's own driver runs on it unmodified. In
stage 5 the mouse finds its way through a maze in a physics simulation.

| Stage | What | State |
|---|---|---|
| 1 | Integer instructions (Armv8.0-A and CRC32), bare-metal programs, a console | done |
| 2 | Exceptions, system registers, virtual memory, interrupts and timers, a small operating system with two tasks | done |
| 3 | Linux | boots to a shell on the Raspberry Pi 4's board |
| 4 | The Raspberry Pi 4's devices for the mouse's driver | GPIO, SPI with the distance sensors, I2C with the pulse counters, PWM for the motors: the mouse's own driver runs unmodified |
| 5 | Hakoniwa and MuJoCo | the motors turn the wheels of a mouse in a physics simulation, its distance sensors see the walls there, and a program on Linux finds the way through a maze |
| 6 | ROS 2 | Linux has a network with other machines, such as a container with ROS 2 |

Up to four cores run (`-c 4`), with Linux too. They take turns in one thread of
the host: programs that need more than one core keep their times, but a
simulation does not get faster by them.

## Build and test

Expected next to this checkout: `athrill` (the core),
[athrill-arm-common](https://github.com/hakoniwalab/athrill-arm-common) (the
meaning of the instructions, the interrupt controller) and
[athrill-device](https://github.com/hakoniwalab/athrill-device) (the board from
a Devicetree), which needs libyaml (`brew install libyaml`,
`apt install libyaml-dev`).

```bash
cmake -S . -B build
cmake --build build -j4
(cd build && ctest --output-on-failure)
```

Run the first program:

```bash
./build/athrill3 -c1 -m test/hello/memory.txt -t 3000000 test/hello/hello.elf
```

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

## The JIT

`-DATHRILL_ENABLE_JIT=ON` builds a JIT in, which turns blocks of instructions
into the host's code. It needs [sljit](https://github.com/zherczeg/sljit) at
the commit 23d64b7 next to this checkout, or at `ATHRILL_SLJIT_DIR`. It is off
until the device configuration says

```text
DEVICE_CONFIG_ARMV8A_JIT 1
```

Results, clocks and output are the same with it and without. With

```text
DEVICE_CONFIG_DEVICE_TICK_SKIP 1
```

the devices that support it are asked again only when their next event is due.

## Documents

- [docs/design.md](docs/design.md): how an instruction runs, and the sources
- [docs/testing.md](docs/testing.md): how the instructions, floating point and SIMD, exceptions, address translation, interrupts, several cores, the UART, GPIO, a small operating system and Linux are checked

## Licence

MIT (see `LICENSE`). `src/cpu/decoder` is generated from Arm's
machine-readable architecture data and carries Arm's BSD 3-clause notice.
