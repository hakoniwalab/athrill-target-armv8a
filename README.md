# athrill-target-armv8a

An Armv8-A (AArch64) target for the [Athrill](https://github.com/toppers/athrill)
CPU emulator. The goal is to run the Linux of a Raspberry Pi 4 (Cortex-A72),
and on it the unmodified software of the
[Raspberry Pi Mouse](https://github.com/rt-net/raspimouse_description), as a
Hakoniwa simulation.

## Status

Stage 2 of 6: exceptions, system registers and virtual memory work; interrupts are next.

| Stage | What | State |
|---|---|---|
| 1 | Integer instructions (Armv8.0-A and CRC32), bare-metal programs, a console | done |
| 2 | Exceptions, system registers and virtual memory (done), interrupts, timer | in progress |
| 3 | Linux on one core | not started |
| 4 | The Raspberry Pi 4's devices for the mouse's driver | not started |
| 5 | Hakoniwa and MuJoCo | not started |
| 6 | ROS 2 | not started |

Not there yet: floating point and SIMD, interrupts and the
timer (using one stops the run and says where), more than one core.

## Build and test

`athrill` (the core) and
[athrill-arm-common](https://github.com/hakoniwalab/athrill-arm-common) (the
meaning of the instructions) are expected next to this checkout.

```bash
cmake -S . -B build
cmake --build build -j4
(cd build && ctest --output-on-failure)
```

Run the first program:

```bash
./build/athrill3 -c1 -m test/hello/memory.txt -t 3000000 test/hello/hello.elf
```

## Documents

- [docs/design.md](docs/design.md): how an instruction runs, and the sources
- [docs/testing.md](docs/testing.md): how the instructions, exceptions and address translation are checked

## Licence

MIT (see `LICENSE`). `src/cpu/decoder` is generated from Arm's
machine-readable architecture data and carries Arm's BSD 3-clause notice.
