#!/bin/sh
# Builds Linux and its root file system with the toolchain image
# (docker/Dockerfile), from the sources that fetch.sh has downloaded:
#   docker build -t athrill-armv8a-toolchain docker/
#   test/linux/fetch.sh <directory>
#   test/linux/build.sh <directory>
# The result is test/linux/build/linux.elf, the kernel with its root file system
# and Devicetree. The work files stay
# in the Docker volume athrill-armv8a-linux: the sources need a file system
# that tells upper case from lower case, which a Mac's does not.
set -e
[ $# = 1 ] || { echo "usage: $0 <directory of fetch.sh>"; exit 1; }
SOURCES=$(cd "$1" && pwd)
cd "$(dirname "$0")"
mkdir -p build
docker run --rm -v "$PWD:/test:ro" -v "$PWD/../../tools:/tools:ro" -v "$PWD/build:/out" -v "$SOURCES:/sources:ro" -v athrill-armv8a-linux:/b \
  -w /b athrill-armv8a-toolchain sh /test/build_in_image.sh
ls -l build
