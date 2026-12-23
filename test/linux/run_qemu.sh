#!/bin/sh
# Boots build/Image on QEMU's Cortex-A72, one core that starts at EL2 as on
# the Raspberry Pi 4, and types commands.txt into its shell:
#   test/linux/run_qemu.sh
# initramfs_async=0 keeps the kernel's lines in the same order in every run.
# The output is build/qemu.txt, and without the kernel's times qemu.expected.
set -e
cd "$(dirname "$0")"
docker run --rm -v "$PWD:/test:ro" -v "$PWD/build:/out" athrill-armv8a-toolchain \
  python3 /test/console.py /test/commands.txt /out/qemu.txt 90 \
  qemu-system-aarch64 -M virt,gic-version=2,virtualization=on -cpu cortex-a72 -smp 1 -m 256M -nic none \
  -display none -monitor none -serial stdio -kernel /out/Image -initrd /out/rootfs.cpio \
  -append "console=ttyAMA0 earlycon=pl011,0x09000000 rdinit=/init initramfs_async=0"
tr -d '\r' < build/qemu.txt | sed -E 's/^\[ *[0-9]+\.[0-9]+\] //' > qemu.expected
echo "QEMU: $(wc -l < qemu.expected) lines"
