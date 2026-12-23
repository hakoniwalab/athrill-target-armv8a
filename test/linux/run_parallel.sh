#!/bin/sh
# Boots Linux on four cores, each in a thread of its own (DEBUG_FUNC_PARALLEL_CORES 1), again and again:
#   test/linux/run_parallel.sh <athrill3> [virt|raspi4] [<runs>] [<at the same time>]
# No two of these runs are the same, but what the shell prints is: each run has
# to print what the standard mode prints, from the shell's first prompt on. The
# commands are commands.txt, commands-smp.txt and commands-stress.txt, whose
# program (stress.c) has to print stress.expected.
# With ATHRILL_TEST_JIT=<n> it runs with the JIT, which translates code after n visits.
set -e
athrill="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
dir="$(cd "$(dirname "$0")" && pwd)"
board="${2:-virt}" runs="${3:-3}" together="${4:-1}"
case "$board" in
  virt) elf=linux-stress.elf; devicetree="$dir/build/board.dtb"; memory="$dir/memory.txt" ;;
  raspi4) elf=linux-raspi4-stress.elf; devicetree="$dir/../raspi4/board.dtb"; memory="$dir/../raspi4/memory.txt" ;;
  *) echo "usage: $0 <athrill3> [virt|raspi4] [<runs>] [<at the same time>]"; exit 1 ;;
esac
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
# Which cores have had an interrupt from another one so early is not always the same: asked after the load only.
cat "$dir/commands.txt" "$dir/commands-smp.txt" | grep -v /proc/interrupts > "$work/commands.txt"
cat "$dir/commands-stress.txt" >> "$work/commands.txt"

# run <name> <parallel>
run() {
  mkdir "$work/$1"
  cd "$work/$1"
  cp "$dir/device.txt" "$work/commands.txt" .
  printf 'DEBUG_FUNC_PARALLEL_CORES %s\n' "$2" >> device.txt
  [ -z "$ATHRILL_TEST_JIT" ] || printf 'DEVICE_CONFIG_ARMV8A_JIT 1\nDEVICE_CONFIG_ARMV8A_JIT_THRESHOLD %s\n' "$ATHRILL_TEST_JIT" >> device.txt
  cp "$memory" memory.txt
  cp "$devicetree" board.dtb
  # Athrill's result at the end of its time (-t) is 1.
  "$athrill" -c4 -m memory.txt -d device.txt -t 30000000000 "$dir/build/$elf" > all.txt 2> error.txt || true
  tr -d '\r' < all.txt | sed -n '/^athrill# /,$p' | sed -e 's/EXIT for timeout.*//' -e '/^ARMV8A: core/d' > output.txt
}

run standard 0
sed -n '/^cores: /,/^moves: /p' output.txt | diff "$dir/stress.expected" - \
  || { echo "linux ($board): the load program's result in the standard mode"; exit 1; }
i=1
while [ $i -le "$runs" ]; do
  n=0
  while [ $n -lt "$together" ] && [ $i -le "$runs" ]; do
    run $i 1 &
    i=$((i + 1))
    n=$((n + 1))
  done
  wait
done
failed=0
i=1
while [ $i -le "$runs" ]; do
  if ! grep -q '^INFO: 4 cores in threads' "$work/$i/error.txt"; then
    echo "linux ($board): run $i was not parallel"
    failed=$((failed + 1))
  elif ! diff "$work/standard/output.txt" "$work/$i/output.txt"; then
    echo "linux ($board): run $i of $runs differs from the standard mode"
    failed=$((failed + 1))
  fi
  i=$((i + 1))
done
echo "linux ($board): $((runs - failed)) of $runs parallel runs have the $(wc -l < "$work/standard/output.txt") lines of the standard mode"
[ $failed = 0 ]
