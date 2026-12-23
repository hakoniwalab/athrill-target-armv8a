#!/bin/sh
# Boots Linux on Athrill three times, with commands.txt typed into its shell:
#   test/linux/run_athrill.sh <athrill3> [virt|raspi4]
# virt (build/linux.elf) is the board that QEMU has too, raspi4
# (build/linux-raspi4.elf) the Raspberry Pi 4. It checks that
#   - the three runs are the same to the last character, with the kernel's
#     times and the number of instructions
#   - the output differs from QEMU's (qemu.expected) in the lines of
#     differences.txt or differences-raspi4.txt only (docs/testing.md says
#     why); for the Raspberry Pi 4 from the shell's first prompt on
set -e
athrill="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
dir="$(cd "$(dirname "$0")" && pwd)"
board="${2:-virt}"
case "$board" in
  virt) elf=linux.elf; devicetree="$dir/build/board.dtb"; memory="$dir/memory.txt"; known=differences.txt; from=1 ;;
  raspi4) elf=linux-raspi4.elf; devicetree="$dir/../raspi4/board.dtb"; memory="$dir/../raspi4/memory.txt"
    known=differences-raspi4.txt; from='/^athrill# /' ;;
  *) echo "usage: $0 <athrill3> [virt|raspi4]"; exit 1 ;;
esac
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

run() {
  mkdir "$work/$1"
  cd "$work/$1"
  cp "$dir/device.txt" "$dir/commands.txt" .
  cp "$memory" memory.txt
  cp "$devicetree" board.dtb
  # Athrill's result at the end of its time (-t) is 1.
  "$athrill" -c1 -m memory.txt -d device.txt -t 3000000000 "$dir/build/$elf" > all.txt 2> error.txt || true
  sed '1,/^DEBUG_FUNC_FT_LOG_SIZE/d' all.txt | tr -d '\r' > output.txt
}

for i in 1 2 3; do
  run $i &
done
wait
cd "$work"
for i in 2 3; do
  cmp 1/output.txt $i/output.txt || { echo "linux ($board): run $i differs from run 1"; exit 1; }
done
sed -E -e 's/^\[ *[0-9]+\.[0-9]+\] //' -e 's/EXIT for timeout.*//' -e '/^ARMV8A: core/d' 1/output.txt | sed -n "$from,\$p" > lines.txt
sed -n "$from,\$p" "$dir/qemu.expected" > expected.txt
diff expected.txt lines.txt | grep '^[<>]' > differences.txt || true
if ! diff "$dir/$known" differences.txt; then
  echo "linux ($board): other differences from QEMU than in $known"
  tail -5 1/output.txt
  exit 1
fi
echo "linux ($board): $(wc -l < lines.txt) lines as QEMU but for the $(wc -l < differences.txt) of $known"
grep '^ARMV8A: core' 1/output.txt
