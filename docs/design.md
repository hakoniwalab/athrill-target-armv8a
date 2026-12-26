# Design

## How an instruction runs

1. `src/cpu/config/cpu_config.c` fetches the word at the pc. A page's
   instructions keep their executor after the first time, as long as the word
   in memory is the same.
2. `src/cpu/decoder/` (generated) names the instruction and gives its fields.
3. `src/cpu/exec/a64_gen.c` (generated from `tools/glue_table.py` and `tools/glue_table_fp.py`) turns the
   fields into the inputs of the instruction's pseudo-code. Every instruction
   of the decoder has an executor; the generator checks it.
   `src/cpu/exec/a64_exec.c` has the few executors written by hand.
4. The pseudo-code is athrill-arm-common's (`arm_common/a64_pseudo_*.h`). It
   reaches the registers and the memory through
   `src/cpu/exec/a64_target_profile.h`.

One instruction takes one clock.

## The JIT

A block is a run of instructions within one 4 KiB page. One is translated when
the pc has come to its first instruction 16 times
(`DEVICE_CONFIG_ARMV8A_JIT_THRESHOLD`).

- `src/cpu/jit/a64_jit_gen.c` comes from the same tables as the executors. For
  each instruction it says what a block does with it: host code of its own
  (integer arithmetic, conditions, branches, loads and stores of general
  registers, MRS of a few registers), a call of its executor (floating point,
  SIMD, exclusive accesses, other MRS), a call after which the run ends (SVC,
  ERET, MSR, TLBI and the like), or the block ends before it (HVC, SMC, BRK,
  WFI, WFE).
- `src/cpu/jit/a64_jit_emit.c` makes the host code, a function for each
  pseudo-code function with the same inputs, through the block builder of
  Athrill's core (`src/main/jit/athrill_jit.h`).
- `src/cpu/jit/a64_jit.c` finds, makes, links and runs the blocks. They belong
  to a page of the decode cache, so to the physical address, and there to a
  mapping: the virtual address and the exception level they were made for.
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
| EL3 | SMC is undefined unless EL2 traps it |
| AArch32 | `ID_AA64PFR0_EL1` is 0x111; a return to AArch32 is illegal; `HCR_EL2.RW` is always 1 |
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
regimes, 4 KiB and 64 KiB granules, 44 bits of physical address. Data accesses
and the pc go through the same TLB, also while translation is off:

- `src/cpu/exec/armv8a_memory.h`: the fast way. An aligned access finds its
  4 KiB page in the TLB and with it the host's memory.
- `src/cpu/exec/armv8a_memory.c`: everything else: the walk, permissions,
  alignment, accesses over the end of a page, devices.
- `src/cpu/exec/armv8a_tlb.c`: forgetting translations. The TLB has the
  current ASID's translations only, so a write of TTBR0_EL1 or TTBR1_EL1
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

The cores run in turn in one thread of the host, each many instructions at a
time (`src/main/athrill_core_scheduler.h` in Athrill's core). So several cores do
not make a simulation faster: they make one with several cores possible. What
the other cores do in the meantime is seen late:

- A write to the memory is seen by the others up to a round late: 1,024 clocks,
  or what `DEBUG_FUNC_MAX_BATCH_CLOCKS` says. 1 makes the cores take turns after
  every instruction.
- Accesses to devices and to the timers, and reads of the system counter,
  happen in the order of the clocks. A core that is ahead of another one stops
  before such an instruction (`ARMV8A_E_ORDER`) and does it when the others have
  come as far. An interrupt from another core is seen like a write.

Neither depends on the host, so two runs do exactly the same, with the JIT and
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

With `DEBUG_FUNC_PARALLEL_CORES 1` each core has a thread of the host
(`src/main/athrill_core_parallel.h` in Athrill's core). It is there to meet what
really happens at the same time, as on the real chip; two runs are not the same.
Without the line nothing changes, and `-DATHRILL_ENABLE_PARALLEL_CORES=OFF`
leaves the code out.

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
  ROS 2 nodes ran in it too, which is not a test of this repository.
- It is there to be like the real board, not to be fast: the cores wait for each
  other at each access to a device or the timer and at each TLBI. Under the
  load program of the test it takes about twice the time of the standard mode.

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
  interrupts and 16 priorities. `src/device/gic.c` puts it on the bus and
  drives the cores' IRQ lines after every change. Its registers are kept for
  each core, so an access carries the core's number
  (`src/device/mmio_region.h`).
- `arm_common/a64_pseudo_timer.h` has the registers of the physical, the
  virtual and the EL2 timer. `src/cpu/exec/armv8a_timer.c` derives the counter
  from Athrill's clock: 54 MHz, as on the Raspberry Pi 4, for a CPU of
  `DEVICE_CPU_FREQ` MHz. It tells the core's loop the clock of the next
  interrupt, so that one comes at its count and every run is the same.
- WFI halts the core until an interrupt is pending, masked or not.
  `DEBUG_FUNC_ENABLE_SKIP_CLOCK` lets the clock jump to the next one.
- `src/device/device_tree.c` builds the board: the addresses of the GIC and
  the timers' interrupts from the nodes `arm,gic-400` and `arm,armv8-timer`,
  the devices with athrill-device's models, their interrupts at the GIC.

The GIC is what Non-secure software sees after the Raspberry Pi 4's firmware
has put every interrupt into Group 1: the registers of Group 0 read as zero,
and all interrupts are IRQs. Left out are the GIC's part for virtual machines
(GICH and GICV) and the physical SError and FIQ, which nothing raises.

## Generated files

The decoder comes from Arm's open-source package
`AARCHMRS_OPENSOURCE_A_profile_FAT-2026-09` (BSD 3-clause), with the rules of
a Cortex-A72 (`rules_armv8a.py` in athrill-arm-common: Armv8.0-A, floating
point, SIMD and CRC32). The package is not kept here:

```bash
python3 ../athrill-arm-common/tools/generate_a64_decoder.py armv8a <Instructions.json> AARCHMRS_OPENSOURCE_A_profile_FAT-2026-09 src/cpu/decoder
python3 ../athrill-arm-common/tools/generate_a64_sysreg.py armv8a <Registers.json> AARCHMRS_OPENSOURCE_A_profile_FAT-2026-09 src/cpu/decoder
python3 tools/generate_glue.py
```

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
- A TnSZ outside 16 to 39 is a Translation fault at level 0; a granule of
  16 KiB, which a Cortex-A72 does not have, is taken as 4 KiB.
- A store-exclusive checks the alignment before the exclusive monitor.
- A store-exclusive succeeds only for the address and size of the last
  load-exclusive, and while the memory has what that one found.

## The console

Without a Devicetree, or without a device at 0x09000000 in it, there is the
UART of QEMU's `virt` machine reduced to output at that address, so that one
program file runs on both. A board with an `arm,pl011` node gets athrill-device's
PL011 there, with input and interrupts.
