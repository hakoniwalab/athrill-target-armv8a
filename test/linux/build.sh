#!/bin/sh
# Builds Linux and its root file system with the toolchain image
# (docker/Dockerfile), from the sources that fetch.sh has downloaded:
#   docker build -t athrill-armv8a-toolchain docker/
#   test/linux/fetch.sh <directory>
#   test/linux/build.sh <directory> [<directory of the Raspberry Pi Mouse's driver>]
# The result is test/linux/build/linux.elf, the kernel with its root file system
# and Devicetree, and linux-smp.elf, the same for four cores, and linux-stress.elf, with
# stress.c as /root/stress too; with the driver's sources (src/drivers of
# https://github.com/rt-net/RaspberryPiMouse) also linux-rtmouse.elf, which has
# the driver as /root/rtmouse.ko, and drive.c and maze.c of test/raspimouse as
# /root/drive and /root/maze. The work files stay in the Docker volume athrill-armv8a-linux: the sources need a file system that tells upper case
# from lower case, which a Mac's does not.
set -e
[ $# = 1 ] || [ $# = 2 ] || { echo "usage: $0 <directory of fetch.sh> [<directory of rtmouse>]"; exit 1; }
SOURCES=$(cd "$1" && pwd)
DRIVER=${2:+$(cd "$2" && pwd)}
cd "$(dirname "$0")"
mkdir -p build
docker run --rm -v "$PWD:/test:ro" -v "$PWD/../../tools:/tools:ro" -v "$PWD/../raspimouse:/raspimouse:ro" -v "$PWD/../interrupt:/interrupt:ro" -v "$PWD/build:/out" -v "$SOURCES:/sources:ro" -v athrill-armv8a-linux:/b \
  ${DRIVER:+-v "$DRIVER:/rtmouse:ro"} -w /b athrill-armv8a-toolchain sh /test/build_in_image.sh
ls -l build
