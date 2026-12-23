"""Compares where the mouse is in its world with what drive.c works out from the pulse counters:

    python3 check_odometry.py <Athrill's output> <trace.csv>

For each movement of odometry.txt the distance between the two places may be 3 %
of the way that the wheels have made (3 mm when the mouse turns on the spot), and
the difference of the directions 3 % of the angle (1 degree when it drives straight on).
"""
import csv
import math
import re
import sys

LINE = re.compile(r"drive (\S+) (\S+) (\d+): pulses (\S+) (\S+), x (\S+) mm, y (\S+) mm, (\S+) deg")
MOVES = 9
LIMIT = 0.03
STEP_MM = 48 * math.pi / 400


def main():
    counted = [[float(value) for value in match.groups()] for match in map(LINE.match, open(sys.argv[1])) if match]
    with open(sys.argv[2]) as f:
        rows = [[float(value) for value in row] for row in list(csv.reader(f))[1:]]
    parts = []
    for i, row in enumerate(rows):
        if row[1] or row[2]:
            if parts and i - parts[-1][1] < 200:
                parts[-1][1] = i
            else:
                parts.append([i, i])
    if len(counted) != MOVES or len(parts) != MOVES:
        sys.exit("raspimouse: %d movements by the counters, %d in the world, %d expected" % (len(counted), len(parts), MOVES))

    wrong = 0
    for (left, right, ms, pulses_left, pulses_right, x, y, angle), (first, last) in zip(counted, parts):
        start, end = rows[first - 1], rows[last + 200]
        dx, dy, yaw = ((end[i] - start[i]) * scale for i, scale in ((5, 1000), (6, 1000), (7, 180 / math.pi)))
        ahead = dx * math.cos(start[7]) + dy * math.sin(start[7])
        aside = dy * math.cos(start[7]) - dx * math.sin(start[7])
        way = abs(pulses_left + pulses_right) / 2 * STEP_MM
        off = math.hypot(ahead - x, aside - y)
        turned = yaw - angle
        good = off <= (LIMIT * way if left * right > 0 else 3) and abs(turned) <= (LIMIT * abs(angle) if left != right else 1)
        wrong += not good
        print("%5d %5d for %4d ms: counters %7.1f %6.1f mm %7.2f deg, world %7.1f %6.1f mm %7.2f deg, off by %4.1f mm%s %5.2f deg%s%s"
              % (left, right, ms, x, y, angle, ahead, aside, yaw, off, " (%.1f %%)" % (100 * off / way) if left * right > 0 else "",
                 turned, " (%.1f %%)" % (100 * abs(turned / angle)) if left != right else "", "" if good else "  WRONG"))
    if wrong:
        sys.exit("raspimouse: %d movements are off by too much" % wrong)
    print("raspimouse: ok")


main()
