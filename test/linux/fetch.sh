#!/bin/sh
# Downloads the sources of Linux (Raspberry Pi's, about 280 MB) and BusyBox
# (2.5 MB) to a directory outside this repository; both are GPL.
#   test/linux/fetch.sh <directory>
set -e
LINUX=73f9ff1d14b6117a23b9e089aa1481598ac8eb66	# rpi-6.12.y: 6.12.123
BUSYBOX=busybox-1.36.1.tar.bz2
BUSYBOX_SHA256=b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314

[ $# = 1 ] || { echo "usage: $0 <directory>"; exit 1; }
mkdir -p "$1"
cd "$1"
if ! git -C linux.git cat-file -e "$LINUX" 2>/dev/null; then
  git init -q --bare linux.git
  git -C linux.git fetch --depth 1 https://github.com/raspberrypi/linux.git "$LINUX"
fi
git -C linux.git archive --format=tar --prefix=linux/ -o "$PWD/linux.tar" "$LINUX"
[ -f "$BUSYBOX" ] || curl -fL -o "$BUSYBOX" "https://busybox.net/downloads/$BUSYBOX"
echo "$BUSYBOX_SHA256  $BUSYBOX" | shasum -a 256 -c
