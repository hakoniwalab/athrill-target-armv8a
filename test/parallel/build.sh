#!/bin/sh
# Builds the test of cores that run at the same time with the toolchain image (docker/Dockerfile) and
# makes its expected output with QEMU's Cortex-A72, which runs the same file:
#   docker build -t athrill-armv8a-toolchain docker/
#   test/parallel/build.sh
# QEMU starts it at EL3 (secure=on) so that the program, like the Raspberry
# Pi 4's firmware, can leave the GIC to Non-secure software. The timer runs in
# real time there: the order of its interrupts is compared, no time.
set -e
cd "$(dirname "$0")"
docker run --rm -v "$(dirname "$PWD"):/work" -w /work/parallel athrill-armv8a-toolchain sh -c '
  set -e
  aarch64-linux-gnu-gcc -mcpu=cortex-a72 -mgeneral-regs-only -mstrict-align -O2 -Wall -Wextra -Wno-missing-field-initializers -Werror \
    -ffreestanding -nostdlib -fno-pic -static -Wl,--build-id=none -Wl,-x -Wl,--no-warn-rwx-segments -T ../smp/link.ld -o parallel.elf ../interrupt/firmware.S ../smp/start.S parallel.c
  # the program loops for ever after its end line: stop QEMU then, or after 60 s
  timeout 60 qemu-system-aarch64 -M virt,secure=on,virtualization=on -cpu cortex-a72 -smp 4 -nic none -kernel parallel.elf \
    -display none -serial file:/tmp/qemu.out -monitor none &
  qemu=$!
  while kill -0 $qemu 2>/dev/null && ! tail -c 8 /tmp/qemu.out 2>/dev/null | grep -q "^end"; do sleep 0.2; done
  kill $qemu 2>/dev/null || true
  tr -d "\r" < /tmp/qemu.out > parallel.expected
  grep -qx end parallel.expected || { echo "QEMU did not reach the end"; tail -3 parallel.expected; exit 1; }
  echo "QEMU: $(wc -l < parallel.expected) lines"'
