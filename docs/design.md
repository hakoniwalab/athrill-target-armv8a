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

## Generated files

The decoder comes from Arm's open-source package
`AARCHMRS_OPENSOURCE_A_profile_FAT-2026-09` (BSD 3-clause), with the rules of
a Cortex-A72 (`rules_armv8a.py` in athrill-arm-common: Armv8.0-A, floating
point, SIMD and CRC32). The package is not kept here:

```bash
python3 ../athrill-arm-common/tools/generate_a64_decoder.py armv8a <Instructions.json> AARCHMRS_OPENSOURCE_A_profile_FAT-2026-09 src/cpu/decoder
python3 tools/generate_glue.py
```

## Choices the architecture leaves open

- A CONSTRAINED UNPREDICTABLE combination of registers (for example a load
  with write-back into its own base) runs through the pseudo-code as written.
- Unaligned loads and stores work; the exclusive and ordered ones need
  alignment, and an access with SP as its base needs SP aligned to 16.
- WFI and WFE complete at once, as long as there are no interrupts.
- A store-exclusive succeeds only for the address and size of the last
  load-exclusive.

## The console

The only device is the UART of QEMU's `virt` machine reduced to output, at
0x09000000, so that one program file runs on both.
