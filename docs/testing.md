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
- undefined operands, which need exceptions (stage 2) to be observed; until
  then athrill-arm-common's unit tests cover them

## The decoder

athrill-arm-common's `tools/crosscheck_a64_decoder.py` compares the decoder
with GNU objdump and llvm-objdump (Cortex-A72).

## The pseudo-code

athrill-arm-common's `test/test_a64.c` checks each function against values
worked out by hand, with 100 % line and branch coverage
(`tools/coverage.sh`).
