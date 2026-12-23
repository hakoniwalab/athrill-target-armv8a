#!/bin/sh
# Runs a test program on Athrill and compares its output with the expected
# output, which QEMU made (test/<program>/build.sh). With ATHRILL_TEST_JIT=<n>
# it runs with the JIT, which translates code after n visits:
#   test/run.sh <athrill3> <hello|insn|fpsimd|exception|fptrap|mmu|interrupt|tasks|uart|gpio|smp|parallel|order>
# With ATHRILL_TEST_PARALLEL=<n> each core has a thread of its own, and the test runs n times.
athrill="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
program="$2"
dir="$(cd "$(dirname "$0")" && pwd)/$program"
# The programs loop for ever at their end: how long each one needs, with a margin.
case "$program" in
  fpsimd|exception|fptrap|mmu|interrupt) clocks=700000000 ;;
  parallel) clocks=20000000 ;;
  order) clocks=60000000 ;;
  *) clocks=100000000 ;;
esac
cores=1
case "$program" in smp|parallel|order) cores=4 ;; esac
# Athrill writes its log where it starts, and the configuration of a
# test with interrupts names the board's Devicetree from there: a directory of its own.
work="$(mktemp -d)" || exit 1
trap 'rm -rf "$work"' EXIT
cd "$work" || exit 1
devices=
if [ -f "$dir/device.txt" ]; then
  board="$dir/board.dtb"
  [ -f "$board" ] || board="$dir/../interrupt/board.dtb"
  cp "$dir/device.txt" "$board" .
  [ ! -f "$dir/lines.txt" ] || cp "$dir/lines.txt" .
  devices="-d device.txt"
fi
times=1
if [ -n "$ATHRILL_TEST_PARALLEL" ]; then
  printf 'DEBUG_FUNC_PARALLEL_CORES 1\n' >> device.txt
  devices="-d device.txt"
  times="$ATHRILL_TEST_PARALLEL"
fi
if [ -n "$ATHRILL_TEST_JIT" ]; then
  printf 'DEVICE_CONFIG_ARMV8A_JIT 1\nDEVICE_CONFIG_ARMV8A_JIT_THRESHOLD %s\n' "$ATHRILL_TEST_JIT" >> device.txt
  devices="-d device.txt"
fi
# The program's output starts after the core's last start-up line. The core
# tells of accesses to addresses without memory; the exception and the MMU test make them.
# Lines that start with "# " depend on the time, which is real time on QEMU.
run() {
  "$athrill" -c$cores -m "$dir/memory.txt" $devices -t $clocks "$dir/$program.elf" 2> error.txt \
  | sed '1,/^DEBUG_FUNC_FT_LOG_SIZE/d' \
  | grep -v '^# \|^search_region\|^mpu_[gp][eu]t_\|^ERROR:can not load data' | sed '/^end$/q' | diff "$dir/$program.expected" -
}
passed=0
while [ $passed -lt "$times" ] && run; do passed=$((passed + 1)); done
if [ $passed = "$times" ]; then
  echo "$program: $(wc -l < "$dir/$program.expected") lines as QEMU"
  if [ -n "$ATHRILL_TEST_JIT" ] && ! grep '^INFO: JIT: [1-9]' error.txt; then
    echo "$program: the JIT did not run"
    exit 1
  fi
  if [ -n "$ATHRILL_TEST_PARALLEL" ]; then
    grep -q '^INFO: 4 cores in threads' error.txt || { echo "$program: the cores did not have threads"; exit 1; }
    echo "$program: $times runs with a thread for each core"
  fi
else
  cat error.txt
  echo "$program: differs from QEMU"
  exit 1
fi
