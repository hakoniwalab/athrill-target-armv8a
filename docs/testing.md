# Testing

## The JIT (`test/jit`)

With `ATHRILL_ENABLE_JIT` every test of `athrill3` is there twice: `<name>`
and `<name>-jit`, which has to give the same output with the JIT
(`ATHRILL_TEST_JIT` in the scripts). The small programs translate everything at
its first visit.

`jit-diff` compares the JIT with the interpreter directly: 200,000 random
programs of 64 instructions, with branches, exceptions, device accesses and
address translation at EL2, EL1 and EL0, from random registers. Registers,
flags, memory, clock and exceptions have to be the same. It fails too when one
of the 220 instructions with a translation of their own did not run.

Directed programs in it change what the blocks were made for while these lead
to each other: the code itself, the translation of a page (TLBI by address and
by ASID, global pages), the address space (two ASIDs in turn) and the exception
level. They run with batches of 1 to 40 clocks and
in one batch.

Each program also runs as on one of several cores: with a limit after which an
instruction that needs the order of the clocks has to wait. The result has to be
the same.

```bash
build/armv8a-jit-diff-test <programs> <seed>
```

## The instructions (`test/insn`)

`tools/generate_insn_tests.py` makes 20 words with random operands for each
of 294 instructions: 5,880 words. Each runs with 16 sets of register values,
94,080 executions in all. A line of the output is a hash of everything a word
did: x0 to x16, the flags, SP where it is used, and the memory around a load
or store.

The same words run on three implementations:

| Where | How |
|---|---|
| QEMU, Cortex-A72 | `insn.elf`; its output is `insn.expected` |
| An Arm processor | the same cases as a Linux program (`build.sh` on an arm64 host) |
| Athrill | `insn.elf`, by CTest |

```bash
docker build -t athrill-armv8a-toolchain docker/
python3 tools/generate_insn_tests.py
test/insn/build.sh
test/run.sh build/athrill3 insn
```

To look at a difference, `test/insn/build.sh <case number>` prints that
case's inputs and results on QEMU and the processor (`test/insn/build/`), and
makes `detail.elf` for Athrill.

Not in this test:

- WFI, which needs an interrupt to end: `test/interrupt`
- the hints that later architectures gave a meaning
- operands the architecture leaves unpredictable
- undefined operands: athrill-arm-common's unit tests cover them
- floating point and SIMD: the next test
- the instructions that take an exception or act on the system: `test/exception`

## Floating point and SIMD (`test/fpsimd`, `test/fptrap`)

`tools/generate_fpsimd_tests.py` makes 34,508 words for the 738 floating-point
and SIMD instructions: for each one all combinations of the fields that select
what it does, or 64 of them where there are more, with random registers. Each
word runs with 16 register contents: special values (zeros, infinities, NaNs,
denormals, the ends of the range), values around the limits of the integers
and of the other formats, and random ones, under random rounding modes and
FPCR bits. A line of the output is a hash of everything an instruction did:
v0 to v31, x0 to x16, SP, the flags, FPSR and the memory. As above, QEMU, an
Arm processor and Athrill have to give the same output.

```bash
python3 tools/generate_fpsimd_tests.py
test/fpsimd/build.sh
test/run.sh build/athrill3 fpsimd
```

`test/fpsimd/build.sh <instruction>` prints a line for each of its words, and
with a word's number after it the inputs and results (`test/fpsimd/build/`).

`test/fptrap` compares with QEMU alone:

| Part | What |
|---|---|
| Traps | 16 instructions at each level with every setting of CPACR_EL1.FPEN, CPTR_EL2.TFP and HCR_EL2.TGE |
| Aborts | loads and stores without memory behind the address: the syndrome, the address, no write-back |
| Undefined words | the words of `test/fpsimd`, the same with one bit changed, and 100,000 random ones: undefined or not |

The cryptographic instructions are not in it: QEMU's Cortex-A72 has them, the
Raspberry Pi 4's does not, and here they are undefined.

## Exceptions and system registers (`test/exception`)

`exception.elf` runs short pieces of code at EL0, EL1 and EL2 and prints how
each ends: completed, or the level and vector of the exception with ESR, ELR,
SPSR and FAR. QEMU's output is `exception.expected`, and Athrill has to print
the same 5,202 lines (CTest).

| Part | What |
|---|---|
| Instructions | SVC, HVC, SMC, BRK, HLT, undefined words, PSTATE changes, from each level and stack pointer, with HCR_EL2.TGE, TSC, HCD and MDCR_EL2.TDE |
| Faults | unaligned data, SP and pc; no memory behind an address |
| ERET | all the modes with changing flags and masks, legal and illegal, from each level |
| Values | what each register holds after six written patterns; the identification registers |
| Every encoding | all 49,152 encodings of MRS, MSR, SYS and SYSL at each level, read and written |
| Traps | every register at EL0 and EL1 again, with each trap or enable bit of HCR_EL2, MDCR_EL2, CPTR_EL2, CPACR_EL1, SCTLR_EL1, PMUSERENR_EL0, CNTKCTL_EL1, CNTHCTL_EL2 and MDSCR_EL1 |

```bash
python3 tools/generate_exception_tests.py
test/exception/build.sh
test/run.sh build/athrill3 exception
```

Not compared, and why:

- Values that differ on purpose (docs/design.md) or between QEMU and the
  Raspberry Pi 4: `tools/generate_exception_tests.py` lists each with its
  reason, and the L2 cache's size.
- Registers only one of the two has: `DBGPRCR_EL1`, `DBGAUTHSTATUS_EL1` and
  `DBGDTR_EL0` (missing in QEMU), `CNTPS_*_EL1` (EL3's timer, missing here).
- Accesses the architecture leaves open: PMXEVCNTR_EL0 without a selected
  counter, a write of the read-only CBAR_EL1 with HCR_EL2.TIDCP.
- The values of the timers' registers: `test/interrupt` has them.
- A return to AArch32, and WFI where nothing traps it.

What QEMU 8.2 leaves out or does otherwise is checked by the program itself
against the architecture manual (`test_beyond_qemu()`): SMC without EL3, the
alignment of SP, a store-exclusive to an unaligned address, the syndrome of a
trapped MSR (immediate), MDCR_EL2.TPMCR, and MDCR_EL2.TPM where
PMUSERENR_EL0 allows the access.

## Address translation (`test/mmu`)

`mmu.elf` runs at EL2 with its own translation on, builds tables for a window
of addresses, and accesses it from EL0, EL1 and EL2. Athrill has to print the
same 5,368 lines as QEMU (CTest).

| Part | What |
|---|---|
| Permissions | every AP, UXN, PXN, APTable, UXNTable, PXNTable and WXN, the table's limits at two levels: 1,024 cases with 20 accesses or AT instructions each |
| Walk | both granules, 11 sizes of the address range, each level: good, invalid, no access flag, output too large, table without memory |
| Ranges | every TnSZ with TBI and EPD at 19 addresses; every IPS |
| Random | 20,000 addresses in random tables with random registers, each with six AT instructions |
| Accesses | over the end of a page with either page wrong; the order of the faults; tagged addresses in FAR and in branches |
| Maintenance | every TLBI, blocks, changed code, ASIDs and global pages; the changes that need no TLBI |
| Others | translation off, memory attributes in PAR_EL1, DC ZVA |

```bash
test/mmu/build.sh
test/run.sh build/athrill3 mmu
```

Not compared: `PAR_EL1.NS` (UNKNOWN), and what QEMU 8.2 does not do. The
program checks the latter itself (`test_beyond_qemu()`): the alignment Device
memory needs, the faults of cache maintenance by address, and that
HCR_EL2.TGE turns EL0's translation off. That an Inner Shareable TLBI reaches
other cores is in `test/smp`.

## Interrupts and timers (`test/interrupt`)

`interrupt.elf` runs as Non-secure software at EL2 with a GIC and the timers.
On QEMU it starts at EL3 (`secure=on`) and first does what the Raspberry Pi 4's
firmware does. Athrill has to print the same 10,576 lines (CTest).

| Part | What |
|---|---|
| Registers | enable, pending, active, priority, trigger and target bits, SGIs, the priority mask and the binary point |
| Random | 6,000 random operations on 32 interrupts (enable, pend, priority, mask, acknowledge, end, deactivate, ...), and after each the presented interrupt, the running priority and ISR_EL1 |
| Routing | physical and virtual interrupts at each level and stack pointer, with each route of HCR_EL2 and all 16 masks: 3,584 cases |
| Instructions | unmasking in the middle of code, WFI with a masked interrupt, ISR_EL1 |
| Nesting | handlers interrupted by handlers, with each binary point |
| Timers | the registers; an interrupt to waiting code at each level; 60 interrupts of three periodic timers and their order |

```bash
python3 tools/generate_test_dtb.py
test/interrupt/build.sh
test/run.sh build/athrill3 interrupt
```

QEMU's timers run in real time, so the order and the number of their
interrupts are compared and no times. What QEMU 8.2 has otherwise than a
GIC-400 is checked by the program itself (`test_beyond_qemu()`): 16
priorities instead of 128, the fixed trigger of the PPIs, a zero byte written
to GICD_SPENDSGIR, that a timer's interrupt comes at its count, and the interrupt
of a device of the Devicetree, a serial port model of athrill-device.

SGIs to other cores are in `test/smp`.

## Several cores (`test/smp`)

`smp.elf` runs on four cores at EL2 with the MMU on. Athrill has to print the
same lines as QEMU, where the four run at the same time (CTest):

| Part | What |
|---|---|
| Identity | MPIDR_EL1, the GIC's number of each core |
| Exclusives | 20,000 additions of each core to one word and to a pair; a store of another core makes a store-exclusive fail |
| A lock | tickets, with WFE and SEV; nobody else is between lock and unlock |
| Interrupts | SGIs to one core, to all others and to itself, for cores in WFI; each core's own timer |
| Translation | a core changes a page all have used: TLBI VAE2IS and ALLE2IS |
| Code | a core changes a function all have run often |
| Order | what a core reads from the system counter is not before what another one read; messages from each core to the next |

```bash
test/smp/build.sh
test/run.sh build/athrill3 smp
```

The order in which cores are chosen has a unit test in Athrill's core
(`test/core_scheduler`).

Not tested: a write of a device into code that another core has run.

## Several machines (`test/machines.py`)

In a build with `ATHRILL_ENABLE_MULTI_INSTANCE`, ten of the test programs run twice each, as twenty machines of one
process at the same time. Every console has to be what QEMU wrote for the program alone. A second run gives every
other machine the JIT, and looks that only those used it.

`test/machines_end.py` is about the end of one machine. With a device that machines share (`test/machines_end`), the
others have to run on when it is over. When its board is wrong, it has to end by itself with its reason, not the process.

## Cores in threads of their own (`test/parallel`)

`parallel.elf` lets four cores add to the same numbers 20000 times each, with
load- and store-exclusives of 8 to 128 bits. An addition that got lost changes a
sum. It runs in turn (CTest `parallel`), and 20 times with a thread for each core
(`parallel-threads`), as no two of these runs are the same:

```bash
test/parallel/build.sh
ATHRILL_TEST_PARALLEL=20 test/run.sh build/athrill3 parallel
```

`order.elf` counts what one core may not see of the others:

| Part | What |
|---|---|
| Order | 19 small programs ("litmus tests": MP, SB, LB, 2+2W, S, WRC, IRIW) with DMB, DSB, ISB, an exception, LDAR and STLR, exclusives, dependencies |
| A lock | with nothing but LDAXR, STXR and STLR |
| Translation | core 0 gives an address another page while the others read and write there; after the TLBI nobody reaches the old one |
| Code | core 0 changes a branch the others run; who knows of the change does not run the old one |

The expected counts are the architecture's, all 0. QEMU 8.2 does not reach that
for STLR and LDAR (SB) and for the code. Lines with `# ` have the same programs
without barriers. They have to find something now and then, or the cores did not
meet. CTest: `order`, `order-threads`, and `order-threads-jit-visits`, where the
JIT makes blocks beside the writes of the other cores.

```bash
test/order/build.sh
ATHRILL_TEST_PARALLEL=8 test/run.sh build/athrill3 order
```

No host at hand shows a difference without the barriers of ISB, of exceptions and
after a store-exclusive; the architecture asks for them.

The threads themselves have a unit test in Athrill's core (`test/core_parallel`).
To look for data races, build with `-DCMAKE_C_FLAGS=-fsanitize=thread` (and the
same for C++ and the linker, `-DATHRILL_ENABLE_LTO=OFF`). Reports in
`armv8a_host_read`, `armv8a_host_write`, `fetch` and `a64_parallel.c` are the
program's own shared memory. One in `search_region` is a hint of which each value
leads to a right region.

## A small operating system (`test/tasks`)

`tasks.elf` uses all of the above together, laid out as Linux is: the kernel
runs at EL1 in the upper half of the addresses, two programs at EL0 in the
lower half, at the same addresses with their own memory and ASID. The timer's
interrupt changes the task about 1,240 times.

| Part | What |
|---|---|
| Both programs | calculations with integers and floating-point numbers (one in double precision, one with vectors); then, until 1,200 changes of the task, a check that all registers (v0 to v31, FPCR and FPSR too), the flags, TPIDR_EL0 and a page at the same address keep their values, and that the calculation gives the same again |
| Forbidden | program B starts ten times more: it reads the kernel, an unmapped address or a device, writes its code, runs its data, uses up its stack, reads a register of the kernel, masks the interrupts, jumps to an odd address, and gives the kernel wrong arguments. The kernel stops only that program. |
| Waiting | both programs sleep, and the kernel waits in WFI |

```bash
test/tasks/build.sh
test/run.sh build/athrill3 tasks
```

The 36 lines have to be the same as QEMU's: each program's results and how each
run ended. When the tasks change is up to the time, which is real time on QEMU;
the line that starts with "# " (the number of ticks and a hash of every change)
is not compared. On Athrill it is the same in every run.

What Athrill does not show: a kernel that gives both tasks the same ASID runs
here, but not on QEMU. Athrill's TLB forgets the task's translations at each
write of TTBR0_EL1, whatever the ASID.

## The UART (`test/uart`)

`uart.elf` checks athrill-device's PL011 against QEMU's: the registers after
reset and which bits they keep, the identification, the transmit interrupt and
its way to the GIC, and four lines that are typed in, received by polling and
by interrupts. `lines.txt` is typed at the program's prompts, on QEMU by
`test/linux/console.py`, on Athrill by the model itself
(`DEVICE_CONFIG_PL011_RX_FILE`).

```bash
test/uart/build.sh
test/run.sh build/athrill3 uart
```

QEMU receives without a time and without overruns: the trigger levels, the
receive timeout and the overrun are in athrill-device's `tests/test_pl011_uart.c`.

## GPIO (`test/gpio`)

`gpio.elf` sets the functions of the pins that the Raspberry Pi Mouse uses and
switches its outputs, at the addresses of a Raspberry Pi 3, because the
toolchain image's QEMU has that one (`raspi3b`). The controller is the same in
the Raspberry Pi 4 but for its last pins and the pull resistors.

```bash
test/gpio/build.sh
test/run.sh build/athrill3 gpio
```

The levels of inputs and the Raspberry Pi 4's registers are in athrill-device's
`tests/test_bcm2835_gpio.c`. The model has no events (interrupts) and the pull
resistors have no effect: the mouse's driver does not use the former, and an
input that nothing drives is low.

## Linux (`test/linux`)

Raspberry Pi's Linux 6.12.123, small (`linux.config` has what it has beyond
`allnoconfig`), with BusyBox 1.36.1 as its root file system in memory:

```bash
docker build -t athrill-armv8a-toolchain docker/
test/linux/fetch.sh ../linux-src
test/linux/build.sh ../linux-src
cmake -S . -B build && cmake --build build -j4
test/linux/run_athrill.sh build/athrill3 virt
test/linux/run_athrill.sh build/athrill3 raspi4
```

`fetch.sh` downloads about 280 MB. Linux and BusyBox are GPL: their sources and
the built files (`test/linux/build/`) are not part of this repository, and
CTest has the tests `linux-virt`, `linux-raspi4` and the ones with `-smp` only where they are.

`build.sh` puts the kernel, the root file system and the Devicetree
(`tools/generate_test_dtb.py`) into one file, `linux.elf`, which QEMU's `virt`
machine and Athrill run unchanged. The 14 lines of `commands.txt` are typed
into its shell: files, pipes, signals, sleeping processes, a calculation with
floating-point numbers, sums of files. `run_athrill.sh` boots it three times and
checks that

- the three outputs are the same to the last character, with the kernel's times
  (microseconds) and the number of instructions, which
  `DEVICE_CONFIG_ARMV8A_INSTRUCTIONS 1` prints at the end;
- without the times, the output is QEMU's (`qemu.expected`, by
  `test/linux/run_qemu.sh`) but for the lines of `differences.txt`:

| Lines | Why |
|---|---|
| `arch_timer`, `clocksource`, `sched_clock`, `Calibrating delay loop`, `BogoMIPS` | the timer runs at 54 MHz, as on the Raspberry Pi 4; QEMU's at 62.5 MHz |
| `32-bit EL0 Support` | AArch32 is left out (docs/design.md) |
| `Features` without `aes pmull sha1 sha2` | the Raspberry Pi 4 does not have the cryptographic instructions; QEMU's Cortex-A72 does |

### Four cores

`linux-smp.elf` and `linux-raspi4-smp.elf` have the same kernel and root file
system, and a Devicetree with four cores:

```bash
test/linux/run_athrill.sh build/athrill3 virt-smp
test/linux/run_athrill.sh build/athrill3 raspi4-smp
```

`boot.S` does what the Raspberry Pi 4's firmware does with the other cores: they
wait in the memory's first page until Linux writes the address where they start
(`spin-table`). `commands-smp.txt` follows after `commands.txt`: a program on
each core, sums on all four at the same time, a chain of pipes, and that each
core has had interrupts from the others and from its timer. The output is
compared with that of QEMU's four cores (`qemu-smp.expected`, by
`test/linux/run_qemu.sh smp`), and the three runs have to be the same in every
character, with the number of instructions of each core. The differences from
QEMU are those above, the processor's once for each core.

### Four cores in threads of their own

`linux-stress.elf` and `linux-raspi4-stress.elf` have the load program `stress.c`
too. `run_parallel.sh` boots them once in the standard mode and then again and
again with a thread for each core. No two of these runs are the same, but the
shell has to print the same 111 lines each time:

```bash
ATHRILL_TEST_JIT=16 test/linux/run_parallel.sh build/athrill3 raspi4 10
```

`stress.c` uses threads of the C library, and its right numbers do not depend on
the order (`stress.expected`; Linux on a real Arm processor prints the same):

| Part | What |
|---|---|
| locks | a mutex, a spin lock and an atomic counter, eight threads |
| queue | threads that sleep and wake each other through condition variables |
| mappings | an address gets another page while the other cores read and write there |
| processes | `fork()` in four threads; parent and child write to the same addresses |
| code | a function is written anew while the other cores call it |
| moves | floating point that goes from core to core, with signals |

CTest: `linux-virt-threads` and `linux-raspi4-threads`, with `-jit` too, and
`linux-network-threads`, the network's test below with four cores.

### The Raspberry Pi 4's board

`linux-raspi4.elf` has the same kernel and root file system with the Devicetree
that Linux has for the Raspberry Pi 4 Model B. `raspi4.dts` adds what the
firmware adds on the board (256 MB of memory, the kernel's arguments, the root
file system's place, the PL011 as the console) and differs in these things:

- one core (`nr_cpus=1`), but for the test with four;
- the clock driver reads the registers instead of asking the firmware, which
  runs on a processor that Athrill does not have. The red LED is off for the
  same reason.

Athrill's own board is `test/raspi4/board.dtb` (`tools/generate_test_dtb.py`):
the GIC, the timer, the PL011, GPIO, SPI 0, I2C 1 and PWM 0 at the Raspberry Pi 4's
addresses, the Raspberry Pi Mouse's A/D converter, distance sensors and pulse
counters, and as registers without a function the clocks (CPRMAN) and AUX. The clocks have
the values that give the UART 48 MHz and the VPU 500 MHz. Devices that Linux
has no driver for in this configuration are not there.

The QEMU of the toolchain image has no Raspberry Pi 4, so the kernel's messages
are not compared for this board. From the shell's first prompt on, the output
is compared with that of QEMU's `virt`: only the model's name, the size of the
memory, and the two lines of the processor explained above differ
(`differences-raspi4.txt`).

The board's own Ethernet is not there. In its place is a virtio network card, for
which Linux has a driver, too. `linux-network` tests it: `network.py` is the machine
at the other end of the cable and answers Linux's 100 pings of 1400 bytes, and Linux
answers its 200 pings of 1 to 1472 bytes, sent without a pause. Linux counts no error
and no lost packet. The same program does the same with QEMU's virtio network card:

```bash
python3 test/linux/network.py athrill build/athrill3
docker run --rm -v "$PWD/test:/test:ro" athrill-armv8a-toolchain python3 /test/linux/network.py qemu
```

On a busy host QEMU's card sends so late that Linux discards some of its own answers
(`OutErrors` of `Icmp` in `/proc/net/snmp`); run that one alone. Athrill's card sends
at once.

athrill-device's `docs/configuration.md` says how to connect a container to the card.

`commands-raspi4.txt` follows on this board: Linux's own drivers have set the
functions of the UART's pins and of the green LED's, the LED is switched with
`/sys/class/leds`, and an LED of the Raspberry Pi Mouse with the registers that
the mouse's driver uses. The expected values (`raspi4.expected`) are worked out
by hand.

The distance sensors are read with Linux's own drivers of SPI and of the
MCP3204, at the 100 kHz of the mouse's driver, where the SPI driver works with
interrupts. A sensor is an infrared LED on a GPIO and an input of the converter,
whose voltage is higher while the LED is on. The voltages are fixed in the
board's Devicetree: 0.1 V with the left LED off is 0.1 / 3.3 * 4096 = 124, and
0.5 V with it on 620. QEMU 8.2 has nothing behind SPI's addresses, so the SPI
model is not compared with it; its tests, and those of the converter's bits, are
athrill-device's `tests/test_bcm2835_spi.c` and `tests/test_raspimouse_sensors.c`.

The pulse counters are found on the I2C bus (`i2cdetect`), read and written with
Linux's own I2C driver as the mouse's driver does it. They count the pulses on
the clock lines of the motor drivers, GPIO 12 and 13. First
the commands make these pulses with GPIO: three for the left wheel and one for
the right one. QEMU 8.2 has nothing behind
the addresses of I2C either; the model's own tests are in athrill-device's
`tests/test_bcm2835_i2c.c`.

Then the PWM makes the pulses, with the registers written as the mouse's driver
writes them: a clock of 54 MHz / 2, and 27 MHz / 400 = 67500 and 27 MHz / 200 =
135000 clocks for a step of the left and of the right motor. After a second the
PWM is switched off. The commands themselves take time too, so the counts are
divided by a tenth of what one second gives: 10 is from 400 to 439 steps on the
left and from 200 to 219 on the right. QEMU has no PWM of the Raspberry Pi. The
exact times of the edges are in athrill-device's `tests/test_bcm2835_pwm.c`.

### The Raspberry Pi Mouse's driver

RT Corporation's kernel module `rtmouse` runs on this board. It is GPL and not
part of this repository; `build.sh` takes the directory with its sources
(`src/drivers` of <https://github.com/rt-net/RaspberryPiMouse>, tested at commit
2671fd0) as a second argument:

```bash
test/linux/build.sh ../linux-src ../RaspberryPiMouse/src/drivers
test/linux/run_athrill.sh build/athrill3 rtmouse
```

The sources are used as they are but for `RASPBERRYPI`, the board's number,
which users of the driver set too: 4 for the Raspberry Pi 4. The driver needs a
driver for every device on the SPI bus, so the kernel has `spidev`, as Raspberry
Pi OS has. CTest has the test `linux-rtmouse` where the driver has been built.

`commands-rtmouse.txt` uses the driver's files in `/dev` only, and `devmem` to
look at the pins. The expected values (`rtmouse.expected`) are worked out by hand:

- `rtlightsensor0` gives the voltages with the LED on less those with it off, in
  the order right front, right, left, left front: 1638 - 148 = 1490 is the first.
- `400 -400 1000 > rtmotor0` turns the motors for 1000 ms with 400 steps a
  second. The driver sleeps in between, and Linux rounds such a sleep up by at
  most 32 ms and a tick of 4 ms: 400 to 416 steps. `rtcounter_l1` and
  `rtcounter_r1` have a sign, so the right one goes down; the counts at 200 steps
  a second follow in the same way.
- the LEDs, the motors' enable signal and the buzzer change their pins; the
  buzzer at 1000 Hz sets 27 MHz / 1000 = 27000 = 0x6978.
- the module is removed again with all its files.

The three switches read 0, which is pressed: nothing drives their pins, and the
GPIO model has no pull-up resistors.

### The Raspberry Pi Mouse in a world (`test/raspimouse`)

Here the pulses to the motors turn the wheels of a mouse in a physics simulation
(MuJoCo), which the [Hakoniwa Robot Runtime](https://github.com/hakoniwalab/hakoniwa-robot-runtime)
runs in Athrill's process. The board is the Raspberry Pi 4's with one more
device, the mouse's body, a plugin of athrill-device (`docs/raspimouse.md` there
says how to build it and what the model's manifest needs):

```bash
test/raspimouse/run.sh motors build/athrill3 athrill_raspimouse.so asset-manifest.json
test/raspimouse/run.sh odometry build/athrill3 athrill_raspimouse.so asset-manifest.json
test/raspimouse/run.sh sensors build/athrill3 athrill_raspimouse.so asset-manifest.json
test/raspimouse/run.sh maze build/athrill3 athrill_raspimouse.so asset-manifest.json
```

The model has to have the mouse's four distance sensors. If their implementation
is in a library of its own, give it and the name of the function that registers it
as two more arguments. CTest has the tests
`raspimouse-motors`, `raspimouse-odometry`, `raspimouse-sensors` and `raspimouse-maze` when `ATHRILL_RASPIMOUSE_PLUGIN`,
`ATHRILL_RASPIMOUSE_MANIFEST` and, for sensors, `ATHRILL_RASPIMOUSE_SENSORS`
(`<library>;<function>`) are given to CMake. Three runs have to give the same
output and the same trace of the world, with all digits.

`motors` tests the way from the driver to the wheels' motors. The mouse drives
forward and back, in a curve and turns on the spot, by `/dev/rtmotor0`; then the
motors have no power. The motors have to make exactly the steps that the pulse
counters count, at an even speed, and none without power. How closely the wheels
follow the motors is up to the model.

`odometry` tests the model too. `drive.c`, a program on Linux, drives by
`/dev/rtmotor_raw_l0` and `/dev/rtmotor_raw_r0` and works out from
`/dev/rtcounter_l1` and `/dev/rtcounter_r1` where the mouse is: with wheels of
48 mm, 92.5 mm apart, and 400 pulses a turn, as RT Corporation's
[ROS 2 driver](https://github.com/rt-net/raspimouse2) has them. The place and the
direction may be 3 % off those in the world. The program speeds up and slows down
in 200 ms. When the motors start and stop at once, the mouse skids by 1 to 3 mm,
which is up to 5 % of a movement of half a second. Two things in a model matter
most: its motors have to hold the angle as stepper motors do, not only the speed,
and the body's underside has to slide easily (RT Corporation's model has friction
0.1 there and 2 at the wheels).

`sensors` tests the way from the walls to `/dev/rtlightsensor0`. The mouse, in a
corridor of a maze, goes towards the wall ahead in three steps, turns on the spot
in four, and reads the sensors after each. The body rocks a little after a stop,
so it waits half a second first. Each value has to be the one that the A/D
converter makes of the distance in the world. That distance is what the Robot
Runtime's range sensor gives, so the test does not check the sensor itself, and
the voltage for a distance is not that of a real mouse (athrill-device,
`docs/raspimouse.md`).

`maze` puts it all together. `maze.c`, a program on Linux, drives from the start
of a maze of 16 by 16 cells to the goal in its middle, by the left-hand rule and
with nothing but the files of the mouse's driver. The world must have such a maze:
cells of 18 cm, the start at x = y = 0 with the way open in the direction of x,
and the goal 7 cells ahead and 7 to the right. The mouse has to go through the
cells that the program says, to end within 2 cm of the middle of the goal, and
never to touch a wall. In the maze used so far these are 92 moves in 132 s of
simulated time, and the mouse is never nearer to a wall than 6.6 mm; when it turns
in the very middle of a cell, 9 mm are left. A model whose wheels do not follow
the motors' steps closely enough does not get to the goal.

## The decoder

athrill-arm-common's `tools/crosscheck_a64_decoder.py` compares the decoder
with GNU objdump and llvm-objdump (Cortex-A72).

## The pseudo-code

athrill-arm-common's `test/test_a64*.c` and `test/test_gicv2.c` check each function against values
worked out by hand, with 100 % line and branch coverage of the integer and
system instructions and nearly that of floating point and SIMD
(`tools/coverage.sh`). `test_a64_fp.c` also compares the host's arithmetic
with the pseudo-code on 600,000 random operations.
