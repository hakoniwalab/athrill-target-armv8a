#!/bin/sh
# Builds the PL011 test with the toolchain image (docker/Dockerfile) and makes
# its expected output with QEMU's `virt` machine, which runs the same file and
# gets lines.txt typed in at its prompts:
#   docker build -t athrill-armv8a-toolchain docker/
#   test/uart/build.sh
set -e
cd "$(dirname "$0")"
docker run --rm -v "$(dirname "$PWD"):/work" -w /work/uart athrill-armv8a-toolchain sh -c '
  set -e
  aarch64-linux-gnu-gcc -mcpu=cortex-a72 -mgeneral-regs-only -mstrict-align -O2 -Wall -Wextra -Werror \
    -ffreestanding -nostdlib -fno-pic -static -Wl,--build-id=none -Wl,-x -T ../interrupt/link.ld -o uart.elf \
    ../interrupt/firmware.S start.S uart.c
  python3 ../linux/console.py "> " lines.txt /tmp/qemu.out 30 --end "end" \
    qemu-system-aarch64 -M virt,gic-version=2,secure=on,virtualization=on -cpu cortex-a72 -nic none -kernel uart.elf \
    -display none -serial stdio -monitor none
  tr -d "\r" < /tmp/qemu.out > uart.expected
  echo "QEMU: $(wc -l < uart.expected) lines"'
