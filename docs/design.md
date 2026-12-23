# Design

## How an instruction runs

1. `src/cpu/config/cpu_config.c` fetches the word at the pc. A page's
   instructions keep their executor after the first time, as long as the word
   in memory is the same.
2. `src/cpu/decoder/` (generated) names the instruction and gives its fields.
3. `src/cpu/exec/a64_gen.c` (generated from `tools/glue_table.py`) turns the
   fields into the inputs of the instruction's pseudo-code.
   `src/cpu/exec/a64_exec.c` has the few executors written by hand.
4. The pseudo-code is athrill-arm-common's (`arm_common/a64_pseudo_*.h`). It
   reaches the registers and the memory through
   `src/cpu/exec/a64_target_profile.h`.

One instruction takes one clock.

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
- What is not there yet stops the run with its reason: the timer's registers,
  turning on the MMU, address translation instructions, a warm reset, and
  floating point.

What this processor does not have, though a Cortex-A72 does:

| Left out | Seen by a program as |
|---|---|
| EL3 | SMC is undefined unless EL2 traps it |
| AArch32 | `ID_AA64PFR0_EL1` is 0x111; a return to AArch32 is illegal; `HCR_EL2.RW` is always 1 |
| Big-endian data | `ID_AA64MMFR0_EL1.BigEnd` is 0 |
| Counted performance events | `PMCEID0_EL0` and `PMCEID1_EL0` are 0, the counters stand still |

The Cryptographic Extension is missing on the Raspberry Pi 4 too.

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
- WFI and WFE complete at once where they are not trapped, as long as there
  are no interrupts.
- A store-exclusive checks the alignment before the exclusive monitor.
- A store-exclusive succeeds only for the address and size of the last
  load-exclusive.

## The console

The only device is the UART of QEMU's `virt` machine reduced to output, at
0x09000000, so that one program file runs on both.
