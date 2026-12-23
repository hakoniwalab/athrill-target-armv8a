#!/bin/sh
# The part of build.sh that runs in the toolchain image.
set -e
CROSS=aarch64-linux-gnu-
JOBS=$(nproc)
# The same files at each build, and nobody's name in them
export KBUILD_BUILD_TIMESTAMP="2026-01-01 00:00:00 UTC" KBUILD_BUILD_USER=athrill KBUILD_BUILD_HOST=athrill
export SOURCE_DATE_EPOCH=1767225600

[ -d /b/linux ] || { mkdir -p /b/new && tar -xf /sources/linux.tar -C /b/new && mv /b/new/linux /b/linux; }
[ -d /b/busybox ] || { mkdir -p /b/new && python3 -I -c '
import sys, tarfile
tarfile.open(sys.argv[1]).extractall(sys.argv[2], filter="data")' /sources/busybox-1.36.1.tar.bz2 /b/new \
  && mv /b/new/busybox-1.36.1 /b/busybox; }

# BusyBox compresses its help texts with bzip2, which the image has only as a Python module.
mkdir -p /tmp/bin
cat > /tmp/bin/bzip2 <<'END'
#!/usr/bin/python3 -I
import bz2
import sys
sys.stdout.buffer.write(bz2.compress(sys.stdin.buffer.read()))
END
chmod +x /tmp/bin/bzip2
PATH=/tmp/bin:$PATH

# BusyBox: all its commands in one program without shared libraries. tc does
# not compile with the headers of a new Linux.
build_busybox() {
  make -C /b/busybox ARCH=arm64 CROSS_COMPILE=$CROSS HOSTCC=${CROSS}gcc defconfig >/dev/null
  sed -i -e "s/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/" -e "s/^CONFIG_TC=y/# CONFIG_TC is not set/" /b/busybox/.config
  make -C /b/busybox ARCH=arm64 CROSS_COMPILE=$CROSS HOSTCC=${CROSS}gcc -j"$JOBS" busybox
}

build_linux() {
  make="make -C /b/linux O=/b/o ARCH=arm64 CROSS_COMPILE=$CROSS HOSTCC=${CROSS}gcc"
  $make KCONFIG_ALLCONFIG=/test/linux.config allnoconfig >/dev/null
  # Every line of linux.config has to be in the result.
  grep -E "^CONFIG_|^# CONFIG_.* is not set" /test/linux.config | while read -r line; do
    grep -qxF "$line" /b/o/.config || { echo "linux.config: not accepted: $line"; exit 1; }
  done
  $make -j"$JOBS" Image
}

build_busybox > /b/busybox.log 2>&1 || { tail -30 /b/busybox.log; exit 1; }
build_linux > /b/linux.log 2>&1 || { tail -30 /b/linux.log; exit 1; }
cp /b/busybox/busybox /b/o/arch/arm64/boot/Image /out/
cp /b/o/vmlinux /out/
cp /b/o/.config /out/linux.full.config
(cd /test && /b/o/usr/gen_init_cpio -t "$SOURCE_DATE_EPOCH" root.list) > /out/rootfs.cpio
python3 -I /tools/generate_test_dtb.py --linux "$(stat -c %s /out/rootfs.cpio)" /out/board.dtb
(cd /out && ${CROSS}gcc -nostdlib -static -Wl,--build-id=none -T /test/boot.ld -o linux.elf /test/boot.S)
grep -h "warning:" /b/busybox.log /b/linux.log | sort | uniq -c || true
