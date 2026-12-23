#!/bin/sh
# Builds the instruction tests with the toolchain image (docker/Dockerfile)
# and makes their expected output with QEMU's Cortex-A72:
#   docker build -t athrill-armv8a-toolchain docker/
#   python3 tools/generate_insn_tests.py
#   test/insn/build.sh [case number]
# insn.elf runs on QEMU's `virt` machine and on Athrill. On an arm64 host the
# same cases also run as a Linux program on the host's own processor, a
# reference independent of QEMU, and must give the same output.
# (The core loads only an ELF with symbols, so it is not stripped.)
# With a case number: that case's inputs and results on QEMU and the
# processor (build/detail.*), and detail.elf for Athrill.
set -e
cd "$(dirname "$0")"
mkdir -p build
docker run --rm -v "$PWD:/work" -w /work -e CASE="$1" athrill-armv8a-toolchain sh -c '
  set -e
  flags="-mcpu=cortex-a72 -mgeneral-regs-only -O2 -Wall -Wextra -Werror -ffreestanding -nostdlib -fno-pic -static"
  flags="$flags -Wl,--build-id=none -Wl,-x -T link.ld runner.S harness.c cases.S"
  elf=insn.elf
  expected=insn.expected
  linux=build/insn.linux
  if [ -n "$CASE" ]; then
    flags="$flags -DDETAIL_CASE=$CASE"
    elf=build/detail.elf
    expected=build/detail.qemu
    linux=build/detail.linux
  fi
  aarch64-linux-gnu-gcc -o $elf $flags
  # the program loops for ever after its end line: stop QEMU then, or after 60 s
  timeout 60 qemu-system-aarch64 -M virt -cpu cortex-a72 -nic none -kernel $elf -display none \
    -serial file:/tmp/qemu.out -monitor none &
  qemu=$!
  while kill -0 $qemu 2>/dev/null && ! tail -c 8 /tmp/qemu.out 2>/dev/null | grep -q "^end"; do sleep 0.2; done
  kill $qemu 2>/dev/null || true
  tr -d "\r" < /tmp/qemu.out > $expected
  grep -qx end $expected || { echo "QEMU did not reach the end"; exit 1; }
  echo "QEMU: $(wc -l < $expected) lines"
  if [ "$(uname -m)" = aarch64 ]; then
    aarch64-linux-gnu-gcc -DLINUX -o $linux-program $flags
    $linux-program > $linux
    if diff $expected $linux > build/difference; then
      echo "the processor: the same"
    else
      echo "the processor differs from QEMU:"
      head -20 build/difference
      exit 1
    fi
  fi'
