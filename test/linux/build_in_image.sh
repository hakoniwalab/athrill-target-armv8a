#!/bin/sh
# The part of build.sh that runs in the toolchain image.
set -e
CROSS=aarch64-linux-gnu-
JOBS=$(nproc)
# The same files at each build, and nobody's name in them
export KBUILD_BUILD_TIMESTAMP="2026-01-01 00:00:00 UTC" KBUILD_BUILD_USER=athrill KBUILD_BUILD_HOST=athrill
export KBUILD_BUILD_VERSION=1 SOURCE_DATE_EPOCH=1767225600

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

# The Raspberry Pi 4's Devicetree is Linux's own, with raspi4.dts for what the firmware adds.
# raspi4_devicetree <root file system> <output> [-DONE_CORE]
raspi4_devicetree() {
  make -C /b/linux O=/b/o ARCH=arm64 CROSS_COMPILE=$CROSS HOSTCC=${CROSS}gcc scripts_dtc >/dev/null
  size=$(stat -c %s "$1")
  ${CROSS}gcc -E -nostdinc -undef -D__DTS__ -x assembler-with-cpp -I /b/linux/scripts/dtc/include-prefixes \
    $3 -DROOTFS_START=0x8000000 -DROOTFS_END="$(printf "0x%x" $((0x8000000 + size)))" \
    /test/raspi4.dts > /tmp/raspi4.dts
  /b/o/scripts/dtc/dtc -q -I dts -O dtb -o "$2" /tmp/raspi4.dts
}

# one_file <output> <Devicetree> <root file system> <start of the memory> <address of the UART>
one_file() {
  (cd /out && ${CROSS}gcc -nostdlib -static -Wl,--build-id=none -Wl,--defsym=RAM=$4 -DDEVICETREE="\"$2\"" -DROOTFS="\"$3\"" -DUART=$5 \
    -Wl,--no-warn-rwx-segments -T /test/boot.ld -o "$1" /interrupt/firmware.S /test/boot.S)
}

python3 -I /tools/generate_test_dtb.py --linux-smp "$(stat -c %s /out/rootfs.cpio)" /out/board-smp.dtb
raspi4_devicetree /out/rootfs.cpio /out/raspi4-linux.dtb -DONE_CORE
raspi4_devicetree /out/rootfs.cpio /out/raspi4-smp-linux.dtb
one_file linux.elf board.dtb rootfs.cpio 0x40000000 0x09000000
one_file linux-raspi4.elf raspi4-linux.dtb rootfs.cpio 0 0xfe201000
one_file linux-smp.elf board-smp.dtb rootfs.cpio 0x40000000 0x09000000
one_file linux-raspi4-smp.elf raspi4-smp-linux.dtb rootfs.cpio 0 0xfe201000

# The same two with stress.c as /root/stress
${CROSS}gcc -O2 -Wall -Wextra -Werror -static -pthread -Wl,--build-id=none -o /b/stress /test/stress.c
${CROSS}strip /b/stress
{ cat /test/root.list; echo "file /root/stress /b/stress 0755 0 0"; } > /tmp/root.list
/b/o/usr/gen_init_cpio -t "$SOURCE_DATE_EPOCH" /tmp/root.list > /out/rootfs-stress.cpio
python3 -I /tools/generate_test_dtb.py --linux-smp "$(stat -c %s /out/rootfs-stress.cpio)" /out/board-stress.dtb
raspi4_devicetree /out/rootfs-stress.cpio /out/raspi4-stress-linux.dtb
one_file linux-stress.elf board-stress.dtb rootfs-stress.cpio 0x40000000 0x09000000
one_file linux-raspi4-stress.elf raspi4-stress-linux.dtb rootfs-stress.cpio 0 0xfe201000

# The Raspberry Pi Mouse's driver as a module, and the same root file system
# with it. Of its sources only the board's number changes, which its users set
# too: 4 is the Raspberry Pi 4.
build_rtmouse() {
  make="make -C /b/linux O=/b/o ARCH=arm64 CROSS_COMPILE=$CROSS HOSTCC=${CROSS}gcc"
  $make -j"$JOBS" modules
  rm -rf /b/rtmouse
  mkdir /b/rtmouse
  cp /rtmouse/*.c /rtmouse/*.h /b/rtmouse/
  cp /rtmouse/Makefile.header_from_source /b/rtmouse/Makefile
  sed -i "s/^#define RASPBERRYPI 2$/#define RASPBERRYPI 4/" /b/rtmouse/rtmouse.h
  grep -qx "#define RASPBERRYPI 4" /b/rtmouse/rtmouse.h || { echo "rtmouse.h: where is RASPBERRYPI?"; exit 1; }
  $make M=/b/rtmouse modules
  for program in drive maze; do
    ${CROSS}gcc -O2 -Wall -Wextra -Werror -static -Wl,--build-id=none -o /b/rtmouse/$program /raspimouse/$program.c -lm
    ${CROSS}strip /b/rtmouse/$program
  done
}

if [ -d /rtmouse ]; then
  build_rtmouse > /b/rtmouse.log 2>&1 || { tail -30 /b/rtmouse.log; exit 1; }
  { cat /test/root.list; echo "file /root/rtmouse.ko /b/rtmouse/rtmouse.ko 0644 0 0"
    echo "file /root/drive /b/rtmouse/drive 0755 0 0"
    echo "file /root/maze /b/rtmouse/maze 0755 0 0"; } > /tmp/root.list
  /b/o/usr/gen_init_cpio -t "$SOURCE_DATE_EPOCH" /tmp/root.list > /out/rootfs-rtmouse.cpio
  raspi4_devicetree /out/rootfs-rtmouse.cpio /out/rtmouse-linux.dtb -DONE_CORE
  one_file linux-rtmouse.elf rtmouse-linux.dtb rootfs-rtmouse.cpio 0 0xfe201000
fi
grep -h "warning:" /b/busybox.log /b/linux.log | sort | uniq -c || true
