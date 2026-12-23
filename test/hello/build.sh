#!/bin/sh
# Builds hello.elf with the toolchain image (docker/Dockerfile) and makes its
# expected output with QEMU's Cortex-A72, which runs the same file:
#   docker build -t athrill-armv8a-toolchain docker/
#   test/hello/build.sh
set -e
cd "$(dirname "$0")"
docker run --rm -v "$PWD:/work" -w /work athrill-armv8a-toolchain sh -c '
  set -e
  aarch64-linux-gnu-gcc -mcpu=cortex-a72 -mgeneral-regs-only -O2 -Wall -Wextra -Werror -ffreestanding -nostdlib \
    -fno-pic -static -Wl,--build-id=none -T link.ld -o hello.elf start.S hello.c
  # the program loops for ever after its end line: stop QEMU then, or after 20 s
  timeout 20 qemu-system-aarch64 -M virt -cpu cortex-a72 -nic none -kernel hello.elf -display none \
    -serial file:/tmp/qemu.out -monitor none &
  qemu=$!
  while kill -0 $qemu 2>/dev/null && ! tail -c 8 /tmp/qemu.out 2>/dev/null | grep -q "^end"; do sleep 0.2; done
  kill $qemu 2>/dev/null || true
  tr -d "\r" < /tmp/qemu.out > hello.expected
  grep -qx end hello.expected'
