#!/bin/sh
# Builds the GPIO test with the toolchain image (docker/Dockerfile) and makes
# its expected output with QEMU's `raspi3b` machine, which runs the same file:
#   docker build -t athrill-armv8a-toolchain docker/
#   test/gpio/build.sh
set -e
cd "$(dirname "$0")"
docker run --rm -v "$(dirname "$PWD"):/work" -w /work/gpio athrill-armv8a-toolchain sh -c '
  set -e
  aarch64-linux-gnu-gcc -mcpu=cortex-a53 -mgeneral-regs-only -mstrict-align -O2 -Wall -Wextra -Werror \
    -ffreestanding -nostdlib -fno-pic -static -Wl,--build-id=none -Wl,-x -T link.ld -o gpio.elf start.S gpio.c
  timeout 10 qemu-system-aarch64 -M raspi3b -kernel gpio.elf -display none -serial stdio -monitor none \
    > /tmp/qemu.out || true
  tr -d "\r" < /tmp/qemu.out > gpio.expected
  echo "QEMU: $(wc -l < gpio.expected) lines"'
