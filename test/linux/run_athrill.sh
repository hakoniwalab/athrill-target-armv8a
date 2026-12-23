#!/bin/sh
# Boots Linux on Athrill three times, with commands.txt typed into its shell:
#   test/linux/run_athrill.sh <athrill3> [virt|raspi4|rtmouse|virt-smp|raspi4-smp]
# virt (build/linux.elf) is the board that QEMU has too, raspi4
# (build/linux-raspi4.elf) the Raspberry Pi 4, and rtmouse
# (build/linux-rtmouse.elf) the same with the Raspberry Pi Mouse's own driver.
# The boards with -smp have four cores, get the lines of commands-smp.txt too and are
# compared with QEMU's four cores (qemu-smp.expected).
# It checks that
#   - the three runs are the same to the last character, with the kernel's
#     times and the number of instructions
#   - the output differs from QEMU's (qemu.expected) in the lines of
#     differences.txt or differences-raspi4.txt only (docs/testing.md says
#     why); for the Raspberry Pi 4 from the shell's first prompt on
#   - the lines of commands-raspi4.txt, which use GPIO, SPI, I2C and PWM, give raspi4.expected,
#     which is worked out by hand; for rtmouse, that the lines of
#     commands-rtmouse.txt, and no others, give rtmouse.expected
# With ATHRILL_TEST_JIT=<n> it runs with the JIT, which translates code after n visits.
set -e
athrill="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
dir="$(cd "$(dirname "$0")" && pwd)"
board="${2:-virt}"
cores=1 qemu=qemu.expected
case "$board" in *-smp) cores=4 qemu=qemu-smp.expected ;; esac
case "$board" in
  virt) elf=linux.elf; devicetree="$dir/build/board.dtb"; memory="$dir/memory.txt"; known=differences.txt; from=1; more= ;;
  raspi4) elf=linux-raspi4.elf; devicetree="$dir/../raspi4/board.dtb"; memory="$dir/../raspi4/memory.txt"
    known=differences-raspi4.txt; from='/^athrill# /'
    more="$dir/commands-raspi4.txt" ;;
  rtmouse) elf=linux-rtmouse.elf; devicetree="$dir/../raspi4/board.dtb"; memory="$dir/../raspi4/memory.txt"
    known=/dev/null; from='/^athrill# /'; more= ;;
  virt-smp) elf=linux-smp.elf; devicetree="$dir/build/board.dtb"; memory="$dir/memory.txt"; known=differences-smp.txt; from=1
    more="$dir/commands-smp.txt" ;;
  raspi4-smp) elf=linux-raspi4-smp.elf; devicetree="$dir/../raspi4/board.dtb"; memory="$dir/../raspi4/memory.txt"
    known=differences-raspi4-smp.txt; from='/^athrill# /'
    more="$dir/commands-smp.txt" ;;
  *) echo "usage: $0 <athrill3> [virt|raspi4|rtmouse|virt-smp|raspi4-smp]"; exit 1 ;;
esac
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

run() {
  mkdir "$work/$1"
  cd "$work/$1"
  cp "$dir/device.txt" .
  [ -z "$ATHRILL_TEST_JIT" ] || printf 'DEVICE_CONFIG_ARMV8A_JIT 1\nDEVICE_CONFIG_ARMV8A_JIT_THRESHOLD %s\n' "$ATHRILL_TEST_JIT" >> device.txt
  if [ "$board" = rtmouse ]; then
    cp "$dir/commands-rtmouse.txt" commands.txt
  else
    cat "$dir/commands.txt" ${more:+"$more"} > commands.txt
  fi
  cp "$memory" memory.txt
  cp "$devicetree" board.dtb
  # Athrill's result at the end of its time (-t) is 1.
  "$athrill" -c$cores -m memory.txt -d device.txt -t 3000000000 "$dir/build/$elf" > all.txt 2> error.txt || true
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
sed -n "$from,\$p" "$dir/$qemu" > expected.txt
if [ "$board" = raspi4 ]; then
  sed '$d' expected.txt > common.txt
  cat common.txt "$dir/raspi4.expected" > expected.txt
fi
if [ "$board" = rtmouse ]; then
  cp "$dir/rtmouse.expected" expected.txt
fi
diff expected.txt lines.txt | grep '^[<>]' > differences.txt || true
if ! (cd "$dir" && diff "$known" "$work/differences.txt"); then
  echo "linux ($board): other differences from the expected output than in $known"
  tail -5 1/output.txt
  exit 1
fi
echo "linux ($board): $(wc -l < lines.txt) lines as expected but for the $(wc -l < differences.txt) of $known"
grep '^ARMV8A: core' 1/output.txt
if [ -n "$ATHRILL_TEST_JIT" ] && ! grep '^INFO: JIT: [1-9]' 1/error.txt; then
  echo "linux ($board): the JIT did not run"
  exit 1
fi
