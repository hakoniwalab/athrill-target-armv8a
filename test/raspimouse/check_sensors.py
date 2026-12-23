"""Compares /dev/rtlightsensor0 with the distances in the mouse's world:

    python3 check_sensors.py <Athrill's output> <trace.csv>

While the mouse stands still each value has to be the one that the A/D converter
makes of the distance, by the table of the board's Devicetree: 3.3 V at 1 cm and
nearer, 0 V at 60 cm and farther, a straight line between them, in 4096 steps.
The mouse drives towards a wall, so the two front sensors have to go up, and then
turns around, so each sensor has to see walls near and far.
"""
import csv
import math
import re
import sys

NAMES = ("right front", "right", "left", "left front")	# as the driver writes them
COLUMNS = (10, 11, 8, 9)
LOOKS = 8
REST = 400	# ms in which the body still rocks after a stop; the look is 500 ms after it
APPROACH = 4	# looks, the first before the mouse moves


def check(condition, text):
    if not condition:
        sys.exit("raspimouse: " + text)


def code(distance):
    part = min(max((distance - 0.01) / 0.59, 0), 1)
    microvolts = math.floor(3300000 * (1 - part) + 0.5)
    return min(microvolts * 4096 // 3300000, 4095)


def main():
    looks = [[int(value) for value in line.split()[1:]] for line in open(sys.argv[1]) if line.startswith("sensors: ")]
    with open(sys.argv[2]) as f:
        rows = [[float(value) for value in row] for row in list(csv.reader(f))[1:]]
    ends = []
    for i, row in enumerate(rows):
        if row[1] or row[2]:
            if ends and i - ends[-1][1] < 200:
                ends[-1][1] = i
            else:
                ends.append([i, i])
    check(len(looks) == LOOKS and all(len(look) == 4 for look in looks), "%d looks at the sensors" % len(looks))
    check(len(ends) == LOOKS - 1, "%d movements" % len(ends))

    starts = [0] + [last for _, last in ends]
    stops = [first for first, _ in ends] + [len(rows)]
    for look, start, stop in zip(looks, starts, stops):
        still = rows[start + REST:stop]
        print("  ".join("%s %4d (%s)" % (name, value, "%5.1f cm" % (100 * still[0][column]) if still[0][column] < 1 else "nothing")
                        for name, value, column in zip(NAMES, look, COLUMNS)))
        for name, value, column in zip(NAMES, look, COLUMNS):
            expected = {code(row[column]) for row in still}
            check(max(expected) - min(expected) <= 2, "the mouse does not stand still")
            check(value in expected, "%s: %d instead of %s" % (name, value, sorted(expected)))
    for i in (0, 3):
        values = [look[i] for look in looks[:APPROACH]]
        check(all(b > a + 100 for a, b in zip(values, values[1:])), "%s: does not go up towards the wall: %s" % (NAMES[i], values))
    for i, name in enumerate(NAMES):
        values = [look[i] for look in looks]
        check(max(values) - min(values) > 1000, "%s: sees always the same: %s" % (name, values))
    print("raspimouse: ok")


main()
