#!/bin/sh
# The Raspberry Pi Mouse in a world: Linux and the mouse's driver on Athrill
# turn the wheels of a model in the Hakoniwa Robot Runtime (MuJoCo).
#   test/raspimouse/run.sh <athrill3> <athrill_raspimouse.so> <asset-manifest.json> [<sensor library> <its function>]
# Needs test/linux/build/linux-rtmouse.elf. Three runs have to give the same
# output and the same trace, which check.py compares with the driver's commands.
set -e
[ $# = 3 ] || [ $# = 5 ] || { echo "usage: $0 <athrill3> <athrill_raspimouse.so> <asset-manifest.json> [<sensor library> <function>]"; exit 1; }
absolute() { echo "$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; }
ATHRILL=$(absolute "$1")
PLUGIN=$(absolute "$2")
MANIFEST=$(absolute "$3")
SENSORS=${4:+$(absolute "$4")}
dir=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
for run in 1 2 3; do
  mkdir "$work/$run"
  cd "$work/$run"
  cp "$dir/../raspi4/memory.txt" "$dir/board.dtb" "$dir/commands.txt" .
  {
    cat "$dir/../linux/device.txt"
    echo "DEVICE_CONFIG_DEVICE_PLUGIN_0 athrill%2Craspimouse-body=$PLUGIN"
    echo "DEVICE_CONFIG_RASPIMOUSE_MANIFEST $MANIFEST"
    echo "DEVICE_CONFIG_RASPIMOUSE_TRACE_FILE trace.csv"
    if [ -n "$SENSORS" ]; then
      echo "DEVICE_CONFIG_RASPIMOUSE_SENSOR_LIBRARY $SENSORS"
      echo "DEVICE_CONFIG_RASPIMOUSE_SENSOR_FUNCTION $5"
    fi
  } > device.txt
  "$ATHRILL" -c1 -m memory.txt -d device.txt -t 800000000 "$dir/../linux/build/linux-rtmouse.elf" > all.txt 2> errors.txt || true	# it ends at the timeout
  grep -q "EXIT for timeout" all.txt || { cat all.txt errors.txt; exit 1; }
  tr -d '\r' < all.txt | sed -n '/^athrill# /,$p' > output.txt
done
for run in 2 3; do
  cmp "$work/1/output.txt" "$work/$run/output.txt"
  cmp "$work/1/trace.csv" "$work/$run/trace.csv"
done
python3 "$dir/check.py" "$work/1/output.txt" "$work/1/trace.csv"
[ -z "$KEEP" ] || cp "$work/1/output.txt" "$work/1/trace.csv" "$KEEP"
