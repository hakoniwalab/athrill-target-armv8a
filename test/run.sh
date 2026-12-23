#!/bin/sh
# Runs a test program on Athrill and compares its output with the expected
# output, which QEMU made (test/<program>/build.sh):
#   test/run.sh <athrill3> <hello|insn>
athrill="$1"
program="$2"
dir="$(cd "$(dirname "$0")" && pwd)/$program"
# The program's output starts after the core's last start-up line.
if "$athrill" -c1 -m "$dir/memory.txt" -t 100000000 "$dir/$program.elf" \
  | sed '1,/^DEBUG_FUNC_FT_LOG_SIZE/d' | sed '/^end$/q' | diff "$dir/$program.expected" -; then
  echo "$program: $(wc -l < "$dir/$program.expected") lines as QEMU"
else
  echo "$program: differs from QEMU"
  exit 1
fi
