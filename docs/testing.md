# Testing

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

- WFI, which would never end on a bare-metal QEMU
- the hints that later architectures gave a meaning
- operands the architecture leaves unpredictable
- undefined operands: athrill-arm-common's unit tests cover them
- the instructions that take an exception or act on the system: the next test

## Exceptions and system registers (`test/exception`)

`exception.elf` runs short pieces of code at EL0, EL1 and EL2 and prints how
each ends: completed, or the level and vector of the exception with ESR, ELR,
SPSR and FAR. QEMU's output is `exception.expected`, and Athrill has to print
the same 5,058 lines (CTest).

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
- The timer's registers and AT where they are allowed: not supported yet.
- A return to AArch32, and WFI where nothing traps it.

What QEMU 8.2 leaves out or does otherwise is checked by the program itself
against the architecture manual (`test_beyond_qemu()`): SMC without EL3, the
alignment of SP, a store-exclusive to an unaligned address, the syndrome of a
trapped MSR (immediate), MDCR_EL2.TPMCR, and MDCR_EL2.TPM where
PMUSERENR_EL0 allows the access.

## The decoder

athrill-arm-common's `tools/crosscheck_a64_decoder.py` compares the decoder
with GNU objdump and llvm-objdump (Cortex-A72).

## The pseudo-code

athrill-arm-common's `test/test_a64.c` and `test/test_a64_system.c` check each function against values
worked out by hand, with 100 % line and branch coverage
(`tools/coverage.sh`).
