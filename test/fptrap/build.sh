#!/bin/sh
# Builds the test of the floating-point exceptions with the toolchain image (docker/Dockerfile) and
# makes its expected output with QEMU's Cortex-A72, which runs the same file:
#   docker build -t athrill-armv8a-toolchain docker/
#   python3 tools/generate_fpsimd_tests.py
#   test/fptrap/build.sh
# QEMU starts it at EL2 (virtualization=on), as the Raspberry Pi 4 starts a
# kernel. A processor of the host cannot check it: a program there has EL0 only.
set -e
cd "$(dirname "$0")"
docker run --rm -v "$(dirname "$PWD"):/work" -w /work/fptrap athrill-armv8a-toolchain sh -c '
  set -e
  aarch64-linux-gnu-gcc -mcpu=cortex-a72 -mgeneral-regs-only -mstrict-align -O2 -Wall -Wextra -Wno-missing-field-initializers -Werror \
    -ffreestanding -nostdlib -fno-pic -static -Wl,--build-id=none -Wl,-x -T link.ld -o fptrap.elf ../exception/probe.S fptrap.c ../fpsimd/cases.S
  # the program loops for ever after its end line: stop QEMU then, or after 100 s
  timeout 100 qemu-system-aarch64 -M virt,virtualization=on -cpu cortex-a72 -nic none -kernel fptrap.elf \
    -display none -serial file:/tmp/qemu.out -monitor none &
  qemu=$!
  while kill -0 $qemu 2>/dev/null && ! tail -c 8 /tmp/qemu.out 2>/dev/null | grep -q "^end"; do sleep 0.2; done
  kill $qemu 2>/dev/null || true
  tr -d "\r" < /tmp/qemu.out > fptrap.expected
  grep -qx end fptrap.expected || { echo "QEMU did not reach the end"; exit 1; }
  echo "QEMU: $(wc -l < fptrap.expected) lines"'
