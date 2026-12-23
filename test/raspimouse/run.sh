#!/bin/sh
# The Raspberry Pi Mouse in a world: Linux and the mouse's driver on Athrill
# turn the wheels of a model in the Hakoniwa Robot Runtime (MuJoCo).
#   test/raspimouse/run.sh motors|odometry|sensors|maze <athrill3> <athrill_raspimouse.so> <asset-manifest.json> [<sensor library> <its function>]
# Needs test/linux/build/linux-rtmouse.elf. Three runs have to give the same
# output and the same trace. check_motors.py compares it with the driver's
# commands, check_odometry.py with the place that drive.c works out from the
# pulse counters, and check_sensors.py the driver's distance sensors with the
# distances in the world. check_maze.py looks whether the mouse got through the
# maze without touching a wall.
# With ATHRILL_TEST_JIT=<n> it runs with the JIT, which translates code after n visits.
set -e
[ $# = 4 ] || [ $# = 6 ] || { echo "usage: $0 motors|odometry|sensors|maze <athrill3> <athrill_raspimouse.so> <asset-manifest.json> [<sensor library> <function>]"; exit 1; }
absolute() { echo "$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; }
case $1 in
  motors) CLOCKS=800000000 ;;
  odometry) CLOCKS=1800000000 ;;
  sensors) CLOCKS=1500000000 ;;
  maze) CLOCKS=14000000000 ;;
  *) echo "$0: no test $1"; exit 1 ;;
esac
TEST=$1
ATHRILL=$(absolute "$2")
PLUGIN=$(absolute "$3")
MANIFEST=$(absolute "$4")
SENSORS=${5:+$(absolute "$5")}
FUNCTION=$6
dir=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
start_run() {		# in the directory $1
  mkdir "$1"
  cd "$1"
  cp "$dir/../raspi4/memory.txt" "$dir/board.dtb" .
  cp "$dir/$TEST.txt" commands.txt
  {
    cat "$dir/../linux/device.txt"
    echo "DEVICE_CONFIG_DEVICE_PLUGIN_0 athrill%2Craspimouse-body=$PLUGIN"
    echo "DEVICE_CONFIG_RASPIMOUSE_MANIFEST $MANIFEST"
    echo "DEVICE_CONFIG_RASPIMOUSE_TRACE_FILE trace.csv"
    if [ -n "$SENSORS" ]; then
      echo "DEVICE_CONFIG_RASPIMOUSE_SENSOR_LIBRARY $SENSORS"
      echo "DEVICE_CONFIG_RASPIMOUSE_SENSOR_FUNCTION $FUNCTION"
    fi
    if [ -n "$ATHRILL_TEST_JIT" ]; then
      printf 'DEVICE_CONFIG_ARMV8A_JIT 1\nDEVICE_CONFIG_ARMV8A_JIT_THRESHOLD %s\n' "$ATHRILL_TEST_JIT"
    fi
  } > device.txt
  "$ATHRILL" -c1 -m memory.txt -d device.txt -t $CLOCKS "$dir/../linux/build/linux-rtmouse.elf" > all.txt 2> errors.txt &
}
for run in 1 2 3; do start_run "$work/$run"; done
wait	# each ends at the timeout
for run in 1 2 3; do
  cd "$work/$run"
  [ -z "$ATHRILL_TEST_JIT" ] || grep -q '^INFO: JIT: [1-9]' errors.txt || { echo "the JIT did not run"; exit 1; }
  grep -q "EXIT for timeout" all.txt || { cat all.txt errors.txt; exit 1; }
  tr -d '\r' < all.txt | sed -n '/^athrill# /,$p' > output.txt
done
for run in 2 3; do
  cmp "$work/1/output.txt" "$work/$run/output.txt"
  cmp "$work/1/trace.csv" "$work/$run/trace.csv"
done
python3 "$dir/check_$TEST.py" "$work/1/output.txt" "$work/1/trace.csv" "$MANIFEST"
[ -z "$KEEP" ] || cp "$work/1/output.txt" "$work/1/trace.csv" "$KEEP"
