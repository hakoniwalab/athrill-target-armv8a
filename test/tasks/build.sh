#!/bin/sh
# Builds the operating system with two tasks with the toolchain image
# (docker/Dockerfile) and makes its expected output with QEMU's Cortex-A72,
# which runs the same file:
#   docker build -t athrill-armv8a-toolchain docker/
#   test/tasks/build.sh
# Lines that start with "# " depend on the time and are left out.
set -e
cd "$(dirname "$0")"
docker run --rm -v "$(dirname "$PWD"):/work" -w /work/tasks athrill-armv8a-toolchain sh -c '
  set -e
  o=$(mktemp -d)
  compile() {
    aarch64-linux-gnu-gcc -mcpu=cortex-a72 -mstrict-align -O2 -Wall -Wextra -Werror \
      -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -fno-pic -static -nostdlib -Wl,--build-id=none -Wl,-x "$@"
  }
  for p in a b; do
    # program_b uses up its stack on purpose
    compile -Wno-infinite-recursion -O3 -fno-math-errno -T user.ld -o $o/$p.elf user.S program_$p.c
    aarch64-linux-gnu-objcopy -O binary -j .text $o/$p.elf $o/${p}_code.bin
    aarch64-linux-gnu-objcopy -O binary -j .data $o/$p.elf $o/${p}_data.bin
  done
  compile -mgeneral-regs-only -Wa,-I$o -T link.ld -o tasks.elf ../interrupt/firmware.S entry.S programs.S kernel.c
  # the program loops for ever after its end line: stop QEMU then, or after 60 s
  timeout 60 qemu-system-aarch64 -M virt,secure=on,virtualization=on -cpu cortex-a72 -nic none -kernel tasks.elf \
    -display none -serial file:/tmp/qemu.out -monitor none &
  qemu=$!
  while kill -0 $qemu 2>/dev/null && ! tail -c 8 /tmp/qemu.out 2>/dev/null | grep -q "^end"; do sleep 0.2; done
  kill $qemu 2>/dev/null || true
  tr -d "\r" < /tmp/qemu.out > /tmp/all
  grep "^# " /tmp/all || true
  grep -v "^# " /tmp/all > tasks.expected
  grep -qx end tasks.expected || { echo "QEMU did not reach the end"; tail -3 tasks.expected; exit 1; }
  echo "QEMU: $(wc -l < tasks.expected) lines"'
