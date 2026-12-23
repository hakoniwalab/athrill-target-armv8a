#!/bin/sh
# Boots build/linux.elf on Athrill three times, with commands.txt typed into
# its shell, and checks that
#   - the three runs are the same to the last character, with the kernel's
#     times and the number of instructions
#   - the output differs from QEMU's (qemu.expected) in the lines of
#     differences.txt only (docs/testing.md says why)
#   test/linux/run_athrill.sh <athrill3>
set -e
athrill="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
dir="$(cd "$(dirname "$0")" && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

run() {
  mkdir "$work/$1"
  cd "$work/$1"
  cp "$dir/memory.txt" "$dir/device.txt" "$dir/commands.txt" "$dir/build/board.dtb" .
  # Athrill's result at the end of its time (-t) is 1.
  "$athrill" -c1 -m memory.txt -d device.txt -t 3000000000 "$dir/build/linux.elf" > all.txt 2> error.txt || true
  sed '1,/^DEBUG_FUNC_FT_LOG_SIZE/d' all.txt | tr -d '\r' > output.txt
}

for i in 1 2 3; do
  run $i &
done
wait
cd "$work"
for i in 2 3; do
  cmp 1/output.txt $i/output.txt || { echo "linux: run $i differs from run 1"; exit 1; }
done
sed -E -e 's/^\[ *[0-9]+\.[0-9]+\] //' -e 's/EXIT for timeout.*//' -e '/^ARMV8A: core/d' 1/output.txt > lines.txt
diff "$dir/qemu.expected" lines.txt | grep '^[<>]' > differences.txt || true
if ! diff "$dir/differences.txt" differences.txt; then
  echo "linux: other differences from QEMU than in differences.txt"
  tail -5 1/output.txt
  exit 1
fi
echo "linux: $(wc -l < lines.txt) lines as QEMU but for the $(wc -l < differences.txt) of differences.txt"
grep '^ARMV8A: core' 1/output.txt
