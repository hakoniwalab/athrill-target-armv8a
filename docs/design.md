# Design

## How an A64 instruction runs

1. `src/cpu/config/cpu_config.c` fetches the word at the pc. A page's
   instructions keep their executor after the first time, as long as the word
   in memory is the same.
2. `src/cpu/decoder/` (generated) names the instruction and gives its fields.
3. `src/cpu/exec/a64_gen.c` (generated from `tools/glue_table.py`, `tools/glue_table_fp.py` and
   `tools/glue_table_a76.py`) turns the
   fields into the inputs of the instruction's pseudo-code. Every instruction
   of the decoder has an executor; the generator checks it.
   `src/cpu/exec/a64_exec.c` has the few executors written by hand.
4. The pseudo-code is athrill-arm-common's (`arm_common/a64_pseudo_*.h`). It
   reaches the registers and the memory through
   `src/cpu/exec/a64_target_profile.h`.

A32 and T32 use their own decoders and generated executors. They share a cache
with one entry every 2 bytes, made when the first such instruction runs on the
page (`src/cpu/exec/aarch32_exec.c`).

One instruction takes one clock.

The Cortex-A53, Cortex-A72 and Cortex-A76 share the A64 decoder. The executors
check the core's features before running an instruction. Only the Cortex-A76
has LSE and LDAPR. The JIT calls the executors for both.

`arm_common/a64_pseudo_atomic.h` calls `A64MemAtomic()` in `src/cpu/exec/armv8a_memory.c`
for LSE. When cores take turns, it checks both permissions and updates memory
in one instruction. With parallel cores it uses the host compare and swap
operations in `armv8a_atomic.h`, shared with the exclusive stores in `a64_parallel.c`.

## The JIT

A block is a run of instructions within one 4 KiB page. By default the first
16 visits to its first instruction use the interpreter. The 17th visit can
translate the block. `DEVICE_CONFIG_ARMV8A_JIT_THRESHOLD 0` allows translation
on the first visit. Values above 60000 are ignored.

- `src/cpu/jit/a64_jit_gen.c` comes from the same tables as the executors. For
  each instruction it says what a block does with it: host code of its own
  (integer arithmetic, conditions, branches, loads and stores of general
  registers, MRS of a few registers), a call of its executor (floating point,
  SIMD, exclusive accesses, other MRS), a call after which the run ends (SVC,
  ERET, MSR, TLBI and the like), or the block ends before it (HVC, SMC, BRK,
  WFI, WFE).
- `arm_jit_gen.c` and `thumb_jit_gen.c` say the same for A32 and T32, from
  `athrill-arm-common/tools/aarch32_glue.py` (`athrill-arm-common/tools/aarch32_jit.py`); `aarch32_jit_emit.c` makes
  their host code. Integer instructions, branches, IT, loads and stores have
  it; floating point, Advanced SIMD, exclusive accesses and rarer ones are
  calls of the executor. A condition is a jump over the instruction. Within an
  IT block the conditions are known when the block is translated: it is only
  for this place in the IT block.
- `src/cpu/jit/a64_jit_emit.c` makes the host code, a function for each
  pseudo-code function with the same inputs, through the block builder of
  Athrill's core (`src/main/jit/athrill_jit.h`).
- `src/cpu/jit/a64_jit.c` finds, makes, links and runs the blocks. They belong
  to a page of the decode cache, so to the physical address, and there to a
  mapping: the virtual address, the exception level and the instruction set they
  were made for.
- A load or store looks into the TLB as `armv8a_memory.h` does and goes
  straight to the host's memory. Where that is not possible (no entry, a
  device, an address that is not aligned) the block calls the executor.

A run goes from block to block without coming back to C:

- An exit to a known address is a link, set when the next block is there. A
  branch to a register looks into a table of addresses. There is one set of
  links and one table for each exception level.
- `jit_map` says which mapping belongs to a virtual page now. Every block
  begins with a check that this is still its own mapping, so a link may be out
  of date. A link within one mapping goes round this check.
- `jit_map` forgets when the TLB is told to. When TTBR0_EL1 or TTBR1_EL1
  changes, the part of EL0 is kept with the old values, for up to 32 address
  spaces, until a TLBI for its ASID or for all of them.

How it stays the same as the interpreter:

- A block runs only when all its instructions fit into the clocks that are
  left, so timers and devices come at the same clock.
- An exception or a device access ends the run after its instruction, and
  the clock is set before an executor is called.
- A write to a page with blocks takes the slow way. When it changes an
  instruction of a block, the run ends after the write, and the page's blocks
  are thrown away, those of every core. A device's write to the memory does the same.
- An interrupt can only become possible at the end of a run: a device access,
  MSR, ERET and exceptions end one. The interpreter takes it.
- An Illegal Execution state, a branch to itself and the idle function are the
  interpreter's too.

## Exceptions and system registers

The processor has EL0, EL1 and EL2 and starts at EL2, as the Raspberry Pi 4's
firmware starts a kernel. An executor that takes an exception has set the new
pc and state already (`arm_common/a64_pseudo_exception.h`) and returns
`A64_E_EXCEPTION`; the loop counts the instruction and goes on there.

- `src/cpu/decoder/a64_sysreg.c` (generated) lists the 215 registers and 50
  system instructions with their access rules: at which level an access is
  allowed, undefined, or trapped to EL1 or EL2.
- `src/cpu/exec/armv8a_system.c` has the values after reset and what an
  allowed access does.
- An access to an address without memory is a synchronous External abort. If
  the exception's handler has no memory either, the run stops and says so.
- What is not there yet stops the run with its reason: stage 2 of the translation and a warm reset.

What this processor does not have, though a Cortex-A72 does:

| Left out | Seen by a program as |
|---|---|
| EL3 | SMC is undefined unless EL2 traps it or the board provides [PSCI firmware](psci.md). |
| AArch32 | at EL0 only, with `DEVICE_CONFIG_ARMV8A_AARCH32_EL0 1` (`ID_AA64PFR0_EL1` is 0x112); by default a return to AArch32 is illegal (0x111); `HCR_EL2.RW` is always 1 |
| Big-endian data | `ID_AA64MMFR0_EL1.BigEnd` is 0 |
| Counted performance events | `PMCEID0_EL0` and `PMCEID1_EL0` are 0, the counters stand still |

The Cryptographic Extension is missing on the Raspberry Pi 4 too.

## Floating point and SIMD

The arithmetic is the architecture's pseudo-code in integers
(`arm_common/arm_fp.h`, `a64_fp.h`), so that results and FPSR are exact on any
host. Where the host's own arithmetic is known to give the same result and
flags, it is used instead (`arm_common/arm_fp_host.h`).

An instruction with an UNDEFINED combination of operands is undefined also
when CPACR_EL1 or CPTR_EL2 disable floating point; every other one is trapped
then, before it does anything.

## Address translation

`arm_common/a64_pseudo_mmu.h` walks the tables: stage 1 of the EL1&0 and EL2
regimes, 4 KiB and 64 KiB granules, and also 16 KiB on the Cortex-A76.
The Cortex-A72 has 44 bits of physical address, the Cortex-A53 and Cortex-A76
40 bits. Data accesses and the pc go through the same TLB, also while translation is off:

- `src/cpu/exec/armv8a_memory.h`: the fast way. An aligned access finds its
  4 KiB page in the TLB and with it the host's memory.
- `src/cpu/exec/armv8a_memory.c`: everything else: the walk, permissions,
  alignment, accesses over the end of a page, devices.
- `src/cpu/exec/armv8a_tlb.c`: forgetting translations. Each 4 KiB entry remembers
  the size of the mapping, so a TLBI by address reaches every part of the page
  or block. The TLB has the current ASID's translations only, so a write
  of TTBR0_EL1 or TTBR1_EL1
  removes the ones that are not global, also when the ASID stays the same: a
  kernel that forgets a TLBI there is not found out; TLBI and changes of TCR, MAIR, SCTLR
  and HCR remove at least what the architecture asks for.
- The decode cache is indexed by the physical address, so changing the tables,
  the ASID or the level cannot mix up instructions.

## Several cores

`-c 2` to `-c 4` give the machine that many cores. They all start at the
program's entry; `MPIDR_EL1.Aff0` tells them apart. The registers, the TLB, the
decode cache, the JIT's blocks and the exclusive monitor belong to a core, the
memory and the devices to all.

By default the cores take turns on one host thread
(`src/main/athrill_core_scheduler.h` in Athrill's core). Each runs for up to
1,024 clocks per round. `DEBUG_FUNC_MAX_BATCH_CLOCKS` sets the limit from 1
to 8192 clocks. Zero or a value above 8192 selects 8192.

- A write to memory is seen by the others up to a round late. A limit of 1
  makes the cores take turns after every instruction.
- Accesses to devices and to the timers, and reads of the system counter,
  happen in the order of the clocks. A core that is ahead of another one stops
  before such an instruction (`ARMV8A_E_ORDER`) and does it when the others have
  come as far. An interrupt from another core is seen like a write.

With the same virtual-time inputs, the order is repeatable with the JIT and
without.

- Linux starts the cores as on the Raspberry Pi 4 (`spin-table`): the program file
  has the part of the firmware that lets them wait (`test/linux/boot.S`). There
  is no PSCI, and a core cannot be switched off.
- An Inner Shareable TLBI is applied to every core at once.
- A store-exclusive looks whether the memory still has what the load-exclusive
  found, instead of every store looking for monitors. A value that was changed
  and changed back in between is not noticed; QEMU does the same.
- SEV reaches every core. A WFE without an event ends the core's turn, and it
  goes on when others have run.

### Cores in threads of their own (experimental)

On macOS and Linux, a single-machine build includes this mode by default.
`DEBUG_FUNC_PARALLEL_CORES 1` gives each core a host thread
(`src/main/athrill_core_parallel.h` in Athrill's core). It needs at least two
cores, a batch above one clock and a run without the interactive debugger.
Timing and the order of operations can vary between runs.
`-DATHRILL_ENABLE_PARALLEL_CORES=OFF` leaves the code out.

- Only computing and accesses to memory run at the same time. Before anything
  that others could notice in Athrill's own data the core stops
  (`armv8a_is_parallel()`), and does it when all the others stand still: an
  access to a device or the timer, a TLBI, a new page of the decode cache, a new
  block of the JIT, a write to a page that has blocks.
- The load- and store-exclusives are other ones (`src/cpu/exec/a64_parallel.c`):
  the store is a compare-and-swap of the host. The executors are chosen when an
  instruction is decoded, so the usual ones have no additional check.
- The order in which a core sees the writes of another one is that of the host
  where the architecture has no rule, so it is not always the program's. The
  barriers, LDAR, STLR, the exclusives, ISB and exceptions bring the host's
  barrier, in the executors and in the JIT's code.
- Small programs, locks, changed translations and changed code are tested
  (`test/order`), and Linux with a load on its four cores
  (`test/linux/run_parallel.sh`), and its network (`test/linux/network.py`).
  The Ethernet test checks pings in both directions. For container networking
  see `docs/configuration.md` in athrill-device.
- The cores wait for each other at each access to a device or the timer and
  at each TLBI.

## Several machines

What belongs to a machine is in its `CpuType`: the cores, and in `target_state` (`src/device/device_state.h`) the
GIC, the registers on the bus, the board's devices and what the JIT counts. In a build for several machines
`virtual_cpu` is the machine of the running thread, which is looked up. That is slow at each instruction, so the loop
that runs instructions gets the machine as an argument.

## Interrupts and timers

- `arm_common/a64_pseudo_interrupt.h` says which interrupt is taken and where
  to: HCR_EL2.<AMO,IMO,FMO,TGE>, PSTATE.DAIF, and the virtual interrupts of
  HCR_EL2. The loop asks before an instruction, and only when a line or a
  virtual interrupt is set: programs without interrupts lose no speed.
- `arm_common/arm_gicv2.h` is the interrupt controller, a GIC-400 with 256
  interrupts and 16 priorities visible to non-secure software.
  `src/device/gic.c` puts it on the bus and
  drives the cores' IRQ lines after every change. Its registers are kept for
  each core, so an access carries the core's number
  (`src/device/mmio_region.h`).
- `arm_common/a64_pseudo_timer.h` has the registers of the physical, the
  virtual and the EL2 timer. `src/cpu/exec/armv8a_timer.c` derives the counter
  from Athrill's clock: 54 MHz, as on the Raspberry Pi 4, or the `clock-frequency`
  of the timer's node (19.2 MHz on the Raspberry Pi Zero 2 W), for a CPU of
  `DEVICE_CPU_FREQ` MHz. It tells the core's loop the clock of the next
  interrupt, so that one comes at its count and every run is the same.
- WFI halts the core until an interrupt is pending, masked or not.
  `DEBUG_FUNC_ENABLE_SKIP_CLOCK` lets the clock jump to the next one.
- `src/device/device_tree.c` builds the board with athrill-device's models.
  For a GIC board, use `arm,gic-400` or `arm,cortex-a15-gic` with `reg` for
  the distributor and CPU interface. The `arm,armv8-timer` node gives the
  timer interrupts as PPIs.

The GIC is what Non-secure software sees after the Raspberry Pi 4's firmware
has put every interrupt into Group 1: the registers of Group 0 read as zero,
and all interrupts are IRQs. Left out are the GIC's part for virtual machines
(GICH and GICV) and the physical SError and FIQ, which nothing raises.

The BCM2837 of the Raspberry Pi Zero 2 W and 3 has no GIC. It needs both
`brcm,bcm2836-l1-intc` and `brcm,bcm2836-armctrl-ic`, each with `reg`.
`src/device/bcm2837_interrupts.c` models the cores' controller, with fixed
timer interrupts and the mailboxes for interrupts between cores, and the
devices' controller with its three banks. The Zero 2 W test board gives the
19.2 MHz counter frequency in `arm,armv7-timer`. A device's
`interrupts` are then `<bank number>`. Left out are the FIQs, the local timer and the
performance counters' interrupts. `src/device/interrupt_controller.c` hands an
interrupt to the one that the board has.

With `arm,cortex-a53` as the processor's node the cores have the Cortex-A53's
identification registers. The instructions are the same as the Cortex-A72's here.

The `virt` and Raspberry Pi 4 test boards use a GIC. The Pi 4 models a Cortex-A72,
GPIO, SPI, I2C, PWM and virtio Ethernet. The Zero 2 W models a Cortex-A53,
448 MiB of RAM, SD, GPIO, SPI, three I2C controllers, PWM and a watchdog.
Its small Linux image uses virtio Ethernet. Raspberry Pi OS uses a W5500 on
SPI0 by default. See [the Linux tests](testing.md#linux-testlinux).

## 32-bit programs

With `DEVICE_CONFIG_ARMV8A_AARCH32_EL0 1` in the device configuration, EL0 has AArch32: a
64-bit Linux then runs programs of 32 bits (`armhf`), in A32 and T32, with VFP and
Advanced SIMD. The higher levels stay 64-bit, so a 32-bit kernel, as in the 32-bit
Raspberry Pi OS, does not run. The JIT translates 32-bit code, too. The cryptographic instructions are
left out as in A64. `ID_AA64MMFR0_EL1` does not tell of big-endian data at EL0, so Linux
does not allow SETEND.
[The instructions' tests](../test/aarch32/README.md),
[the tests on Linux](testing.md#32-bit-programs).

## Generated files

The decoder comes from Arm's open-source package
`AARCHMRS_OPENSOURCE_A_profile_FAT-2026-09` (BSD 3-clause), with the rules of
`rules_armv8a.py` in athrill-arm-common. These cover Armv8.0-A, floating
point, SIMD and CRC32, plus LSE and LRCPC for the Cortex-A76. The package is
not kept here:

```bash
python3 ../athrill-arm-common/tools/generate_a64_decoder.py armv8a <Instructions.json> AARCHMRS_OPENSOURCE_A_profile_FAT-2026-09 src/cpu/decoder
python3 ../athrill-arm-common/tools/generate_a64_sysreg.py armv8a <Registers.json> AARCHMRS_OPENSOURCE_A_profile_FAT-2026-09 src/cpu/decoder
python3 tools/generate_glue.py
```

For the A32 and T32 decoders, executors, JIT tables and tests, set
`ATHRILL_INSTRUCTIONS_JSON` to the path of the same `Instructions.json`:

```bash
python3 -B tools/generate_aarch32.py --common ../athrill-arm-common "$ATHRILL_INSTRUCTIONS_JSON"
```

Add `--check` to verify the files. Pass `-DATHRILL_INSTRUCTIONS_JSON=path/to/Instructions.json`
to CMake to add `generate_aarch32-up-to-date` to CTest.

## Choices the architecture leaves open

- A CONSTRAINED UNPREDICTABLE combination of registers (for example a load
  with write-back into its own base) runs through the pseudo-code as written.
- Unaligned loads and stores work; the exclusive and ordered ones need
  alignment. SCTLR_ELx.A makes all of them need it, SCTLR_ELx.SA and SA0 an
  aligned SP as the base of an access.
- WFE completes at once where it is not trapped, with several cores after others have run.
- Of several pending interrupts the processor takes physical ones before
  virtual ones, then FIQ, IRQ and SError in this order.
- CNTx_CTL.ISTATUS reads as 0 while a timer is disabled.
- GICC_HPPIR leaves out interrupts that GICC_PMR masks, as QEMU does.
- With translation off, unaligned data accesses and DC ZVA work, though the
  memory counts as Device memory; with it on, Device memory needs alignment.
- A TnSZ outside 16 to 39 is a Translation fault at level 0. On the Cortex-A53
  and Cortex-A72 the 16 KiB encodings (TG0 = 2, TG1 = 1) select 4 KiB.
- A store-exclusive checks the alignment before the exclusive monitor.
- A store-exclusive succeeds only for the address and size of the last
  load-exclusive, and while the memory has what that one found.

## The console

Without a Devicetree, or without a device at 0x09000000 in it, there is the
UART of QEMU's `virt` machine reduced to output at that address, so that one
program file runs on both. A board with an `arm,pl011` node gets athrill-device's
PL011 there, with input and interrupts.
