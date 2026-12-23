#!/bin/sh
# Runs a test program on Athrill and compares its output with the expected
# output, which QEMU made (test/<program>/build.sh):
#   test/run.sh <athrill3> <hello|insn|exception|mmu>
athrill="$1"
program="$2"
dir="$(cd "$(dirname "$0")" && pwd)/$program"
# The programs loop for ever at their end: how long each one needs, with a margin.
case "$program" in
  exception|mmu) clocks=700000000 ;;
  *) clocks=100000000 ;;
esac
# The program's output starts after the core's last start-up line. The core
# tells of accesses to addresses without memory; the exception and the MMU test make them.
if "$athrill" -c1 -m "$dir/memory.txt" -t $clocks "$dir/$program.elf" \
  | sed '1,/^DEBUG_FUNC_FT_LOG_SIZE/d' \
  | grep -v '^search_region\|^mpu_[gp][eu]t_\|^ERROR:can not load data' | sed '/^end$/q' | diff "$dir/$program.expected" -; then
  echo "$program: $(wc -l < "$dir/$program.expected") lines as QEMU"
else
  echo "$program: differs from QEMU"
  exit 1
fi
