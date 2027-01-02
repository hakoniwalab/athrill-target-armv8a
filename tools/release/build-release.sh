#!/bin/sh
# Builds a release tarball of athrill3 from the commits of versions.txt:
#   tools/release/build-release.sh <workspace>
# <workspace> holds athrill-target-armv8a (this checkout, at the release tag),
# and next to it athrill, athrill-arm-common, athrill-device, sljit and libyaml. The
# script checks each one out at its versions.txt commit (cloning it if it is
# missing), builds athrill3 with the JIT and tick skip, runs CTest, and writes
# <workspace>/dist/athrill3-armv8a-<release>-<platform>.tar.gz with BUILD-INFO.txt,
# a first program (hello/), the launcher of Raspberry Pi OS (tools/) and the licences. macOS arm64 (macOS 14 or later), Linux x86_64,
# or Windows x64 (run from Git Bash).
# Needs: cmake, git, Python 3, and a C/C++ compiler. Windows: Zig and Ninja on
# PATH instead of the compiler.
set -eu
[ $# -eq 1 ] || { sed -n 2,13p "$0" >&2; exit 2; }
W=$(cd "$1" && pwd)
T=$W/athrill-target-armv8a
[ -f "$T/versions.txt" ] || { echo "no $T/versions.txt" >&2; exit 1; }
v() { awk -v k="$1" '$1 == k { print $2 }' "$T/versions.txt"; }
REL=$(v athrill-target-armv8a)
# athrill3 without options prints the version of target_cpu.h
grep -q "ATHRILL_TARGET_VERSION \"${REL#v}\"" "$T/src/cpu/target_cpu.h" || {
	echo "src/cpu/target_cpu.h does not have the version of versions.txt, $REL" >&2; exit 1; }

case "$(uname -s)-$(uname -m)" in
Darwin-arm64) PLATFORM=macos-arm64; DESC="macOS on Apple silicon (arm64), macOS 14 or later"
	EXTRA="-DCMAKE_OSX_DEPLOYMENT_TARGET=14.0" ;;
Linux-x86_64) PLATFORM=linux-x86_64; DESC="Linux x86_64, glibc $(ldd --version | head -1 | awk '{print $NF}') or later"
	EXTRA="" ;;
MINGW64*-x86_64|MSYS*-x86_64) PLATFORM=windows-x64; DESC="Windows x64 (Windows 10 or 11), no runtime to install"
	ZIG_LIB=$(zig env | sed -n 's/.*lib_dir[" ]*[:=] *"\(.*\)".*/\1/p' | sed 's/\\\\/\//g')
	ZIG_LIB=$(cygpath -ma "$ZIG_LIB")	# zig can answer with a path relative to where it runs
	[ -d "$ZIG_LIB" ] || { echo "zig not found, or its library directory" >&2; exit 1; }
	EXTRA="-G Ninja -DCMAKE_TOOLCHAIN_FILE=../athrill-device/cmake/zig-windows.cmake -DATHRILL_ENABLE_LTO=OFF" ;;
*) echo "unsupported host $(uname -s)-$(uname -m)" >&2; exit 1 ;;
esac
PYTHON=python3	# on Windows python3 can be the shop's stand-in, which does nothing
"$PYTHON" -c "" 2> /dev/null || PYTHON=python
"$PYTHON" -c "" || { echo "Python 3 not found" >&2; exit 1; }
EXE=
[ "$PLATFORM" = windows-x64 ] && EXE=.exe || true

checkout() {	# <dir> <url> <commit>
	[ -d "$W/$1" ] || git clone -q "$2" "$W/$1"
	git -C "$W/$1" fetch -q origin
	git -C "$W/$1" checkout -q --detach "$3"
}
checkout athrill https://github.com/toppers/athrill.git "$(v athrill)"
checkout athrill-arm-common https://github.com/hakoniwalab/athrill-arm-common.git "$(v athrill-arm-common)"
checkout athrill-device https://github.com/hakoniwalab/athrill-device.git "$(v athrill-device)"
checkout sljit https://github.com/zherczeg/sljit.git "$(v sljit)"
checkout libyaml https://github.com/yaml/libyaml.git "$(v libyaml)"

B=$T/build-release-$PLATFORM
rm -rf "$B"
cd "$T"	# relative paths, so that BUILD-INFO.txt does not show this machine's
OPTIONS="-DCMAKE_BUILD_TYPE=Release -DATHRILL_DEVICE_YAML_SOURCE_DIR=../libyaml -DATHRILL_ENABLE_JIT=ON -DATHRILL_DEVICE_ENABLE_TICK_SKIP=ON -DATHRILL_DEVICE_BINDINGS_DIR:STRING=bindings${EXTRA:+ $EXTRA}"
# The program must not hold this machine's paths: neither those of the sources ...
HOST_W=$W
[ "$PLATFORM" = windows-x64 ] && HOST_W=$(cygpath -m "$W") || true
export CFLAGS="-ffile-prefix-map=$HOST_W/=" CXXFLAGS="-ffile-prefix-map=$HOST_W/="
# ... nor that of the bindings, which the tests get from here
export ATHRILL_DEVICE_BINDINGS_DIR="$HOST_W/athrill-device/spec/bindings"
# shellcheck disable=SC2086
cmake -S . -B "$B" $OPTIONS
# without a number make starts everything at once, and the memory can run out
cmake --build "$B" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-$("$PYTHON" -c "import os; print(os.cpu_count())")}"
# The release needs every test: ctest's exit status decides (a "99% tests passed" line is a failure).
if ! (cd "$B" && ctest --output-on-failure > ctest.log 2>&1); then
	grep -A20 'tests failed' "$B/ctest.log" >&2 || tail -40 "$B/ctest.log" >&2
	echo "ctest failed: no tarball ($B/ctest.log)" >&2
	exit 1
fi
TESTS=$(grep 'tests passed' "$B/ctest.log")

if grep -aqF "$HOST_W" "$B/athrill3$EXE"; then
	echo "$B/athrill3$EXE holds the path $HOST_W" >&2
	exit 1
fi

NAME=athrill3-armv8a-$REL-$PLATFORM
P=$W/dist/$NAME
rm -rf "$P" "$P.tar.gz"
mkdir -p "$P"
cp "$B/athrill3$EXE" "$P/"
mkdir "$P/hello"
cp "$T/test/hello/hello.elf" "$T/test/hello/memory.txt" "$P/hello/"
cp "$T/LICENSE" "$P/LICENSE"
# the launcher of Raspberry Pi OS, at the paths of this repository
mkdir -p "$P/tools/raspberry_pi_os"
cp "$T"/tools/raspberry_pi_os/*.py "$T"/tools/raspberry_pi_os/start* "$P/tools/raspberry_pi_os/"
cp "$T/tools/generate_test_dtb.py" "$W/athrill-device/tools/ethernet_user.py" "$P/tools/"
for board in $(sed -n 's/^ *directory="\(.*\)",.*/\1/p' "$T/tools/raspberry_pi_os/boards.py"); do
	mkdir -p "$P/test/$board"
	cp "$T/test/$board/board.dtb" "$T/test/$board/memory.txt" "$P/test/$board/"
done
# A missing notice stops the release here.
set -- "libyaml=$W/libyaml/License"
if [ "$PLATFORM" = windows-x64 ]; then	# what Zig links into a program
	set -- "$@" "zig=$ZIG_LIB/../LICENSE" "mingw-w64=$ZIG_LIB/libc/mingw/COPYING" \
		"mingw-w64-notices=$ZIG_LIB/libc/mingw" \
		"libcxx=$ZIG_LIB/libcxx/LICENSE.TXT" "libcxxabi=$ZIG_LIB/libcxxabi/LICENSE.TXT" "libunwind=$ZIG_LIB/libunwind/LICENSE.TXT"
fi
"$PYTHON" "$T/tools/release/notices.py" "$W" "$P" 'LICENSE.{}' "$@"
rev() { git -C "$W/$1" rev-parse HEAD; }
{
	echo "athrill3 (Armv8-A) for $DESC"
	echo "athrill-target-armv8a  $(rev athrill-target-armv8a) $REL"
	echo "athrill (core)        $(rev athrill)"
	echo "athrill-arm-common    $(rev athrill-arm-common)"
	echo "athrill-device        $(rev athrill-device) (the devices)"
	echo "sljit                 $(rev sljit) (the JIT)"
	echo "libyaml               $(rev libyaml) (linked statically)"
	if [ "$PLATFORM" = windows-x64 ]; then
		echo "compiler              Zig $(zig version) (x86_64-windows-gnu); the C runtime is that of Windows (UCRT)"
	else
		echo "compiler              $(cc --version | head -1)"
	fi
	echo "build                 cmake -S . -B build $OPTIONS"
	echo "tests                 ctest: $TESTS"
	echo "JIT and tick skip     built in, off unless the run's device configuration has DEVICE_CONFIG_ARMV8A_JIT 1 and DEVICE_CONFIG_DEVICE_TICK_SKIP 1"
	echo "first program         ./athrill3$EXE -c1 -m hello/memory.txt -t 3000000 hello/hello.elf"
} > "$P/BUILD-INFO.txt"
# without the name of this machine's user
(cd "$W/dist" && "$PYTHON" - "$NAME" << 'EOF'
import sys, tarfile
def plain(item):
    item.uid = item.gid = 0
    item.uname = item.gname = ""
    return item
with tarfile.open(sys.argv[1] + ".tar.gz", "w:gz") as tar:
    tar.add(sys.argv[1], filter=plain)
EOF
)
cat "$P/BUILD-INFO.txt"
echo "$W/dist/$NAME.tar.gz"
