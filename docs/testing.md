# Testing

## What CTest runs

From the root of the checkout, `ctest --test-dir build -N` lists the tests
for that build. The bare-metal ELFs, expected output and board files are in
the checkout. The suite needs Python 3 and a POSIX shell.

- Generated files: `generate_glue-up-to-date`, `generate_insn_tests-up-to-date`,
  `generate_fpsimd_tests-up-to-date`, `generate_exception_tests-up-to-date`
  and `generate_test_dtb-up-to-date`. Setting `ATHRILL_INSTRUCTIONS_JSON`
  adds `generate_aarch32-up-to-date`.
- Programs: `hello`, `insn`, `fpsimd`, `exception`, `fptrap`, `mmu`,
  `interrupt`, `tasks`, `uart`, `gpio`, `smp`, `psci`, `parallel`
  and `order`.
- AArch32: `aarch32-exceptions` and the programs `aarch32`, `aarch32-insn`,
  `aarch32-system`, `aarch32-tasks32`, `aarch32-vfp` and `aarch32-neon`.
  The runner uses the ELFs, `.expected` files, `memory.txt` and `device.txt`
  in `test/aarch32/` and the board in `test/interrupt/board.dtb`.
- The interrupt controllers and card launcher: `bcm2837-interrupts` and
  `raspberry-pi-os`.
- With parallel cores: `parallel-threads` and `order-threads`. With the JIT
  too, `order-threads-jit-visits` uses a threshold of 2.
- With multi-instance in place of parallel cores: `machines`, `machines-end`
  and `test-file-echo`. On POSIX this adds `console-input` and, with a CPU
  module, `console-input-module`. With the JIT it also adds `machines-jit`.

For optional images see [Linux](#linux-testlinux). To remake the QEMU
references, first build the toolchain image. For example, for AArch32:

```bash
docker build -t athrill-armv8a-toolchain docker/
test/aarch32/build.sh
```

## The JIT (`test/jit`)

With `ATHRILL_ENABLE_JIT`, each test registered by `add_athrill_test` also
has a `-jit` variant. The scripts use `ATHRILL_TEST_JIT` for the threshold:
0 for the small programs and their threaded variants, 16 for the Linux tests.
The launcher, console, test-file and unit tests have separate registrations.

`jit-diff` compares the JIT with the interpreter directly. By default it
makes 200,000 random A64 programs of 64 words, with branches, exceptions,
device accesses and address translation at EL2, EL1 and EL0, from random
registers. Registers, flags, memory, clock and exceptions have to be the same.

Then 100,000 mixed programs run at EL0. Each has half its code area in A32
and half in T32, with branches between them, IT blocks, wide instructions
over a page's end, checked alignment and big-endian data.

The test checks that all 217 A64, 209 A32 and 265 T32 entries with their own
translators run. Its A64 coverage count also includes five entries that call
the executor and end the block, giving 222 in all.

Directed programs in it change what the blocks were made for while these lead
to each other: the code itself, the translation of a page (TLBI by address and
by ASID, global pages), the address space (two ASIDs in turn) and the exception
level. A32 and T32 loops do so with new code, another translation, and one address
that is A32 and T32 in turn. They run with batches of 1 to 40 clocks and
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

## Cortex-A76 instructions (`test/a76`)

- `a76-instructions` compares the interpreter and JIT with a model of LSE
  and LDAPR. It checks the registers, memory and exceptions, including
  undefined instructions on the Cortex-A53 and Cortex-A72.
- `a76-native` compares the same model with the instructions on an Arm host.
- `a76-threads` runs four cores on shared RAM with parallel cores enabled.
  It checks the values returned by the atomics, the final sums with
  exclusive stores, the two halves of each CASP result and the order of
  a message and its flag.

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
test/mmu/build.sh mmu16
test/run.sh build/athrill3 mmu mmu16
```

`mmu16.elf` has only the walks, also with 16 KiB pages. It is compared with QEMU's Cortex-A76,
and `run.sh` gives it the board of the Raspberry Pi 5 for the processor.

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

## Starting and stopping cores (`test/psci`)

`psci.elf` starts on one core. It starts, stops and asks for the others by [PSCI](psci.md), sends an SGI to a core
that is off, waits with CPU_SUSPEND and switches the machine off. QEMU's own PSCI gives `psci.expected`:

```bash
test/psci/build.sh
test/run.sh build/athrill3 psci
```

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

### Keyboard input

The PL011 takes keys from the terminal unless `DEVICE_CONFIG_CONSOLE_STDIN` is 0.
In the debugger, send a byte with `serial 0 a` while the CPU is stopped.
On POSIX, use `--console stdio` for one machine or `--console-port` before the first
`--machine` and connect with `athrill-console --port <port> --machine-id <n>`.

Use a multi-instance POSIX build for the two-machine TCP test. The checkout
includes `test/console_input/echo.elf`. If it is missing, `console-input`
skips with status 77 and CMake disables `test-file-echo` at configure time.
`test/console_input/build.sh` rebuilds the ELF with the AArch64 GNU tools.
Run CMake again after restoring it.
With `ATHRILL_BUILD_CPU_MODULE=ON` a second test runs machine 1 with `--cpu`.

```bash
ctest --test-dir build -R console-input --output-on-failure
```

For the console tests in virtual time, run CMake again after building the
images. It enables the echo test and adds each Linux test whose ELF is present.

```bash
ctest --test-dir build -R '^test-file-' --output-on-failure
```

- `test-file-echo` sends a line to the bare-metal program in `test/console_input`.
- `test-file-login` uses `linux-login.elf` and `board-login.dtb` from `test/linux/build.sh`.
  It logs in with the test account and checks the shell's arithmetic.
- `test-file-two` runs `linux.elf` with `board.dtb` on two machines. It checks
  each shell's own reply and the full reply to a 200-character command on each console.

CTest compares the records byte for byte across ten runs of login and three
of each other test. The records and JUnit reports are in the build directory.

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
`tests/test_bcm2835_gpio.c`. With interrupt lines in the Devicetree, the model
detects enabled input edges and levels, latches them in GPEDS and raises IRQs.
It generates no output events. Pull resistors have no effect on input levels.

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
test/linux/run_athrill.sh build/athrill3 raspi5
```

Linux and BusyBox are GPL. Their sources and the built files are separate
from the checkout. Run CMake again after making the images. It checks for
the files below at configure time. Generated files are in `test/linux/build/`.
The scripts also use the checked-in board, memory, command and reference files.

For the first four rows CMake needs `linux-raspi4.elf` as well as the files
listed. The Pi 4 and network tests use `test/raspi4/board.dtb`. The Zero 2 W
and user32 tests use `test/raspizero2w/board.dtb`.

| CTest names | Other checks at configure time |
|---|---|
| `linux-virt`, `linux-raspi4`, `linux-network` | None |
| `linux-raspizero2w`, `linux-raspizero2w-smp` | `linux-raspizero2w-smp.elf` |
| `linux-virt-smp`, `linux-raspi4-smp` | `linux-raspi4-smp.elf` |
| `linux-virt-threads`, `linux-raspi4-threads`, `linux-network-threads` | Parallel cores and `linux-raspi4-stress.elf` |
| `linux-raspi5`, `linux-raspi5-smp` | Each its own file, without `linux-raspi4.elf` |
| `linux-raspi5-threads` | Parallel cores and `linux-raspi5-stress.elf`, without `linux-raspi4.elf` |
| `linux-user32`, `linux-user32-threads` | `linux-user32.elf`. The second needs parallel cores. |
| `test-file-login` | Multi-instance and `linux-login.elf` |
| `test-file-two` | Multi-instance and `linux.elf` |

To run the tests, also supply these files:

- `linux-virt`, `linux-virt-smp` and `linux-virt-threads` all need `board.dtb`.
  Their images are `linux.elf`, `linux-smp.elf` and `linux-stress.elf`, respectively.
- `linux-raspizero2w` needs `linux-raspizero2w.elf`.
- `linux-network-threads` needs `linux-raspi4-smp.elf`.
- `test-file-login` needs `board-login.dtb` and `test-file-two` needs `board.dtb`.

JIT builds add a `-jit` variant to each `linux-` test in the table. The
`test-file-` tests have no separate JIT variants.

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
| `32-bit EL0 Support` | AArch32 is off by default (docs/design.md) |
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
again with a thread for each core. Each threaded run must match the standard
run's shell output after filtering the kernel's `hrtimer: interrupt took <n> ns`
notice.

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

The `linux-network-threads` test below also uses four cores.

### 32-bit programs

`linux-user32.elf` is Linux for the Raspberry Pi Zero 2 W with `CONFIG_COMPAT`, after
`build.sh`:

```bash
docker build -t athrill-armv8a-toolchain32 docker/aarch32
test/linux/build_user32.sh
test/linux/run_user32.sh build/athrill3
test/linux/run_user32.sh build/athrill3 threads
```

`user32.cc` is in it twice, in A32 without and in T32 with shared libraries, both with hard
float and Neon. The numbers do not depend on the order, and `build_user32.sh` takes them from
QEMU's Raspberry Pi 3A+ (`user32.expected`):

| Part | What |
|---|---|
| atomics | 8, 16, 32 and 64 bits and a mutex, eight threads |
| pairs | `LDRD` and `STRD`: never one word of one thread and one of another |
| thread's own data, queue | the thread register; threads that sleep and wake each other |
| calculations | VFP, Neon and long division in eight threads, with signals whose handler uses the same registers |
| page faults | lists of registers, doubles, Neon structures and unaligned words over the edge of a page that is not there yet |
| errors | the signals for an undefined instruction, alignment, a missing page and a missing function |
| new code | functions in A32 and T32 at the same address, by turns |
| processes | `fork()`, pipes, `exec()` |
| library | C++ exceptions, a deep stack, a file above 4 GB, printed numbers |
| kernel functions | the page of helpers at 0xFFFF0000 and the clock without a system call |

`run_user32.sh` enables AArch32 at EL0 and compares the shell output with
`user32.expected`.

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
and no lost packet, and its own count of the answers has to be right: the ping program
waits only milliseconds for the last one. The same program does the same with QEMU's virtio network card:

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

### The Raspberry Pi 5's board

`linux-raspi5.elf` has the same kernel and root file system, with Linux's Devicetree of the
Raspberry Pi 5 and `raspi5.dts` for what the firmware adds. The console is `ttyAMA10`, the PL011
on the connector between the HDMI sockets. Core 0 starts alone, and Linux starts the others with
[PSCI](psci.md): there is no `spin-table`.

Athrill's own board is `test/raspi5/board.dtb`: four Cortex-A76, the GIC with 320 interrupts, the
timer, the PL011, the power management, the GPU's mailbox, random numbers and the temperature.
PCIe and the RP1 behind it, with the USB, Ethernet and most of the pins, are not there.
`raspi5.dts` switches off the parts whose missing suppliers Linux would report during the commands.

As for the Raspberry Pi 4, the output is compared with QEMU's from the first prompt on. The lines of
the processor, the model's name and the size of the memory differ (`differences-raspi5.txt`,
`differences-raspi5-smp.txt`).

### The Raspberry Pi Zero 2 W's board

`linux-raspizero2w.elf` and `linux-raspizero2w-smp.elf` have the same kernel and root file
system with Linux's Devicetree of the Raspberry Pi Zero 2 W, and `raspizero2w.dts` for what
the firmware adds. The console is the PL011, as with `dtoverlay=disable-bt`.
Athrill's board is `test/raspizero2w/board.dtb`: the BCM2837's interrupt controllers, the
timer at 19.2 MHz, the PL011, GPIO, SPI 0, the three I2C controllers and PWM 0, the DMA
controller, the SD card, the firmware's mailbox, the SDIO Wi-Fi controller at `0x3f300000`
and a virtio network card at `0x3f500000`. A W5500 Ethernet chip is on SPI 0 as `dtoverlay=w5500` has it
(chip select GPIO 8, interrupt GPIO 25). The USB controller has a keyboard and a pointer, and the
mailbox a display, both for a VNC viewer. The GPU is absent.

The Wi-Fi chip is the `card` child of `mmcnr@3f300000`. The test board omits
`local-mac-address`, so the model uses `02:00:00:00:00:03`. The Raspberry Pi OS launcher
sets the address when started with `--wifi`. The device tests `brcm-boot`, `sdpcm` and
`bcdc` exercise download validation, packet framing and control responses with synthetic
inputs. The launcher tests cover the seeded and path-based addresses and Bluetooth together.

`brcm-scan` checks the SSID, channel filters, event mask and virtual scan deadlines.
`brcm-join` checks open association, failed joins, disconnect, rejoin and the link
queries. `brcm-data` checks split CMD53 transfers in both directions for every Ethernet
length from 14 to 1518 bytes, frame abort and recovery, BDC headers, address filters,
credits across sequence wrap and room for a control reply. The launcher tests check the
ports and `device.txt` with and without `--wifi`. For the device tests, use the separate
[athrill-device build](#can-on-the-zero-2-w) below.

```bash
ctest --test-dir ../athrill-device/build -R '^(brcm-|sdpcm|bcdc|sdio-)'
ctest --test-dir build -R raspberry-pi-os
```

The separate `wifi-cable` test needs loopback TCP. It checks two chips, queued frames,
a returning peer and ordered delivery of every byte when a reader pauses and resumes.

```bash
ctest --test-dir ../athrill-device/build -R '^wifi-cable$' --output-on-failure
```

Start a fresh Raspberry Pi OS Lite 64-bit card as in the [Wi-Fi instructions](raspberry-pi-os.md#wi-fi)
with `--no-network` added. Set the country as shown there. Before joining, add a static
profile so the guest can connect without DHCP.

```bash
sudo nmcli con add type wifi ifname wlan0 con-name lab ssid athrill \
  ipv4.method manual ipv4.addresses 10.0.2.15/24 ipv6.method disabled connection.autoconnect no
```

Join as shown in the Wi-Fi instructions, then check the link and send packets without
waiting for ARP.

```bash
iw dev wlan0 link
sudo ip neigh add 10.0.2.2 lladdr 02:00:00:00:00:02 dev wlan0
ip -s link show wlan0
for n in 480 1000 1472; do ping -I wlan0 -c 1 -W 1 -s "$n" 10.0.2.2; done
ip -s link show wlan0
sudo nmcli dev disconnect wlan0
sleep 2
iw dev wlan0 link
cat /sys/class/net/wlan0/carrier
dmesg | grep -Ei 'brcm|wlan|timed out|timeout'
sudo poweroff
```

Expect no replies. The TX packet count should rise with zero errors and no SDIO
failure in `dmesg`. After disconnect, `iw` should report `Not connected`.
The `carrier` file still reads 1 there. This was not compared with a real board.

The `raspberry-pi-os` CTest checks the [card launcher](raspberry-pi-os.md) with
synthetic images, Devicetrees, overlays and settings. A small kernel reads
the first two bytes at the Devicetree address, sends them to the UART and
switches the board off or restarts it.
The manual CAN and Bluetooth tests below boot Raspberry Pi OS from a supplied
card image.

QEMU's Raspberry Pi 3A+ has the same chip and as much memory, and boots the same files:

```bash
test/linux/run_qemu.sh raspizero2w && test/linux/run_qemu.sh raspizero2w-smp
test/linux/run_athrill.sh build/athrill3 raspizero2w
test/linux/run_athrill.sh build/athrill3 raspizero2w-smp
```

The output is compared from the kernel's first line on. What differs
(`differences-raspizero2w.txt`, `-smp`) is the timer's frequency, 32-bit programs, the
cryptographic instructions, which the BCM2837 does not have, the network card, which
QEMU does not have, and with four cores the free memory.

`bcm2837-interrupts` (`test/bcm2837`) tests the interrupt controllers alone: every line of the
devices, the timers and the mailboxes of the four cores, from Broadcom's documents.

### The Raspberry Pi 4 of the card launcher

`boot.py --board pi4` uses `test/raspi4_system/board.dtb`, not the board of the Linux tests above. It has the
SD card on `brcm,bcm2711-emmc2`, the mailbox, the DMA controller, the power domains, the random numbers, the thermal
sensor, the W5500 on SPI 0, and the USB controller of the USB-C socket. The memory is 948 MiB, and the firmware's
mailbox tells of revision `a03111`. athrill-device's test of the SD card controller is `bcm2711-emmc2`.

The GIC's registers for virtual machines keep what is written, so that KVM starts. No virtual machine runs.

The `raspberry-pi-os` CTest checks the card launcher. A start of the real system needs an image:

```bash
python3 tools/raspberry_pi_os/boot.py --board pi4 --fresh --no-network --seed 7 --user me --dir pi4-test my-download.img.xz
```

### The Raspberry Pi 5 of the card launcher

`boot.py --board pi5` uses `test/raspi5/board.dtb`. The `raspberry-pi-os` test checks the
addresses on both buses, the UART clock of 44236800 Hz, the `ttyAMA10` console and the
absence of added overlays. A start of the real system needs an image:

```bash
python3 tools/raspberry_pi_os/boot.py --board pi5 --fresh --seed 7 --user me --dir pi5-test my-download.img.xz
```

Log in, compare `md5sum` of a new file with the one after `sync`, look at `systemctl --failed`, use `ssh -p 2222 me@127.0.0.1`, and end with `sudo poweroff`.

Two things about the board's clocks are assumed. The first is bit 31 of the RP1's registers PLL_SYS_SEC and PLL_AUDIO_SEC, which is 1. No document at hand has
this bit. Of all bits without a known meaning in PLL_SYS_SEC, it is the one without which Linux warns (`clk-rp1.c`) when it starts
the Ethernet's clock. PLL_AUDIO_SEC has it as the same kind of register. The second is the clock of the
UARTs on the connector: the crystal's 50 MHz, while Raspberry Pi's document says that 48 MHz is typical. The registers of this
clock and of the DMA's were found by changing them and looking at the rates that Linux shows, not read on a real board.

The identities of the radio are those that Linux 6.18.65 read on a Raspberry Pi 5 Model B Rev 1.0. Assumed are the size of the Wi-Fi
chip's RAM (800 KiB) and the revisions of its cores, Bluetooth's HCI version (7), and the depth (32) and the levels (1, 8, 16, 30) of the
FIFO of its UART. Linux takes them. After its firmware is loaded, the real Bluetooth chip gives another name and build; the virtual one does not. The addresses to which Bluetooth's firmware is written are those of the file on the card.

`lsusb -t` shows four root hubs, `480M` with two ports and `5000M` with one for each controller, and at the first one a device
of `12M` with two interfaces of `usbhid`. `/proc/interrupts` has `xhci-hcd:usb1` at line 31 of the RP1 and `xhci-hcd:usb3` at
line 36, both `Edge`. Speeds, ports, lines and kinds of interrupt are those that a Raspberry Pi 5 Model B Rev 1.0 shows with Linux 6.18.65.

### The Raspberry Pi Mouse's driver

The kernel module `rtmouse` runs on this board. It is GPL and not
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
Pi OS has. CMake registers `linux-rtmouse` and its JIT variant in a JIT build
when `test/linux/build/linux-rtmouse.elf` exists at configure time.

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

### CAN on the Zero 2 W

Build the target with `-DATHRILL_ENABLE_MULTI_INSTANCE=ON -DATHRILL_ENABLE_PARALLEL_CORES=OFF`.
For the device tests and `athrill_device_bus.so`, build athrill-device separately:

```sh
cmake -S ../athrill-device -B ../athrill-device/build -DBUILD_TESTING=ON -DATHRILL_DEVICE_BUILD_BUS=ON
cmake --build ../athrill-device/build -j4
```

The bare-metal test uses Clang and llvm-objcopy to build two small programs. The two
machines transmit together and check the other machine's ID and payload over SPI. The test compares
the consoles and the bus counts twice at each of 40 µs and 1 ms.

```sh
python3 test/raspberry_pi_os/can_machines.py build/athrill3 ../athrill-device/build/athrill_device_bus.so
python3 test/raspberry_pi_os/can.py build/athrill3 ../athrill-device/build/athrill_device_bus.so my-card.img
```

For `can.py`, supply a whole, uncompressed 64-bit Raspberry Pi OS image with Python 3,
iproute2 and the MCP2515 driver. Each machine boots its own copy. The script compares
the CAN records from two runs and checks an unacknowledged transmission on a single
machine. Use `--alone` to run only that last check.

### Bluetooth on the Zero 2 W and the Raspberry Pi 5

Use the same build and bus. Here the image can also be an `.img.xz` file.

```sh
python3 test/raspberry_pi_os/bluetooth.py build/athrill3 ../athrill-device/build/athrill_device_bus.so my-card.img
```

Each machine boots a copy of 64-bit Raspberry Pi OS with BlueZ. The server advertises a
GATT value on the shared radio bus. The client finds it with `bluetoothctl`, connects,
reads 60 bytes, writes 36 and disconnects. With local notifications it also checks a
60-byte notification. With `--board pi5` the machines are two Raspberry Pi 5.

On each of three reconnects, the client checks the preceding value and writes another.
With local notifications the server supplies the new value. With BlueZ 5.66 the client
reads its preceding write and the test skips the notification check.

The test sets `Channels = 1` in BlueZ's `main.conf` on its copies. `--as-is` keeps the
card's settings. The script compares both consoles and the bus counts across two runs
by default. Use `--runs` to change the number of runs.

### A USB serial adapter on the Raspberry Pi 5

Use the same build and bus, and an image of 64-bit Raspberry Pi OS with Python 3.

```sh
python3 test/raspberry_pi_os/usb_serial.py build/athrill3 my-card.img --bus ../athrill-device/build/athrill_device_bus.so --transfer
python3 test/raspberry_pi_os/usb_serial.py build/athrill3 my-card.img --bus ../athrill-device/build/athrill_device_bus.so
```

`/dev/ttyACM0` of one machine is connected to `/dev/ttyAMA0` of the other. The first command sends 64 KiB both ways at once
at 115200 bit/s and compares them. Then it gives the second machine another speed: nothing may arrive, and both have to
say why. The second one saves both machines in the middle of this and goes on from the snapshots.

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
`ATHRILL_RASPIMOUSE_MANIFEST` and `test/linux/build/linux-rtmouse.elf` are
present at configure time. With the JIT each has a `-jit` variant with threshold 16.
The optional `ATHRILL_RASPIMOUSE_SENSORS` (`<library>;<function>`) applies to all four.
Three runs have to give the same output and the same trace of the world, with all digits.

`motors` tests the way from the driver to the wheels' motors. The mouse drives
forward and back, in a curve and turns on the spot, by `/dev/rtmotor0`; then the
motors have no power. The motors have to make exactly the steps that the pulse
counters count, at an even speed, and none without power. How closely the wheels
follow the motors is up to the model.

`odometry` tests the model too. `drive.c`, a program on Linux, drives by
`/dev/rtmotor_raw_l0` and `/dev/rtmotor_raw_r0` and works out from
`/dev/rtcounter_l1` and `/dev/rtcounter_r1` where the mouse is: with wheels of
48 mm, 92.5 mm apart, and 400 pulses a turn, as the
[ROS 2 driver](https://github.com/rt-net/raspimouse2) has them. The place and the
direction may be 3 % off those in the world. The program speeds up and slows down
in 200 ms. Two things in a model matter
most: its motors have to hold the angle as stepper motors do, not only the speed,
and the body's underside has to slide easily (the model has friction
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
never to touch a wall. A model whose wheels do not follow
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

## Speed of A32, T32 and A64

`test/linux/speed/speed.c` does work of one kind at a time: integers, branches, memory, calls, scalar floating point and
vectors. Build it for each instruction set and run it on the simulated Linux:

```sh
arm-linux-gnueabihf-gcc -O2 -mfpu=neon-vfpv4 -static -marm -o speed-a32 test/linux/speed/speed.c
arm-linux-gnueabihf-gcc -O2 -mfpu=neon-vfpv4 -static -mthumb -o speed-t32 test/linux/speed/speed.c
aarch64-linux-gnu-gcc -O2 -static -o speed-a64 test/linux/speed/speed.c
```

`speed-t32 calls 60` writes `begin calls`, does the work 60 times and writes `end calls`
with elapsed guest time in nanoseconds from `CLOCK_MONOTONIC` and a result checksum.
`speed-a64 run gzip /bin/gzip -kf file` reports the child's wait status in the last field.
The guest time includes waits. Compare host elapsed time between `begin` and `end` for performance.

### Saving and restoring

`test/snapshot/run.py` goes on from many snapshots of one machine, and `test/snapshot_bus/run.py` from those of two
machines that talk over a serial or an Ethernet bus, also with something on the line. The next snapshot has to be the same in
every byte. `test/snapshot/broken.py` checks that values are refused that would read outside of a table or never end. CTest
runs all three in a multi-instance build, as the jobs `machines` of the CI do. `test/snapshot/build.sh` and
`test/snapshot_bus/build.sh` rebuild their guests.

`test/raspberry_pi_os/snapshot.py` does the same with two Raspberry Pi OS machines, which need a card image. With `--bus`
they talk over a CAN bus. `snapshot_wireless.py` beside it uses Bluetooth between them, Wi-Fi, USB and the screen,
and with `--board pi5` Bluetooth and Wi-Fi of two Raspberry Pi 5.
`snapshot_ethernet.py` is for two Raspberry Pi 5, which ping each other and send data through `ssh` in both directions,
and `snapshot_pins.py` for two whose UARTs 0 (`/dev/ttyAMA0`, on the pins 14 and 15) are connected and that each have an EEPROM on I2C 1 and an MCP3204 on SPI 0, and use a PWM.
`test/raspberry_pi_os/restore.py` takes one machine through its start and the login prompt, with `--board pi4` or `--board pi5` a Raspberry Pi 4 or 5.
`test/raspberry_pi_os/screen.py` saves it while the keys of a viewer arrive over USB and are drawn on the display.

With the Linux images of `test/linux/build.sh`, `test/snapshot/linux.py` does it for a small Linux (`--board pi4` or `--board pi5`
for the Raspberry Pi 4 or 5), and `test/snapshot/linux_bus.py` for two Raspberry Pi 4 that ping each other over an Ethernet bus.
