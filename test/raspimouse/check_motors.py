"""Compares the trace of the mouse's world with the commands to its driver (motors.txt):

    python3 check_motors.py <Athrill's output> <trace.csv>

Each command is one movement in the trace. The motors make the steps that the
pulse counters count, at the commanded rate, 400 steps a turn. One of them may
go the old way when a motor turns around: the driver connects the clock to its
pin first, which is an edge if the PWM is high just then, and sets the direction
after that.
How closely the wheels follow is the world's model: here it is only checked that
they turn the right way and by most of the angle.
"""
import csv
import math
import re
import sys

STEP = 2 * math.pi / 400
# steps a second of the left and right motor, the time in ms, are the motors on
MOVES = [(400, 400, 1000, True), (-400, -400, 500, True), (500, 400, 500, True), (200, -200, 1000, True), (400, 400, 500, False)]
LATEST_MS = 36  # Linux ends the driver's sleep up to so much later


def check(condition, text):
    if not condition:
        sys.exit("raspimouse: " + text)


def movements(rows):
    """First and last row of each part in which a motor turns; pauses are 200 ms."""
    parts = []
    for i, row in enumerate(rows):
        if row[1] or row[2]:
            if parts and i - parts[-1][1] < 100:
                parts[-1][1] = i
            else:
                parts.append([i, i])
    return parts


def main():
    counts = [int(line) for line in open(sys.argv[1]) if re.fullmatch(r"-?\d+\n", line)]
    with open(sys.argv[2]) as f:
        rows = [[float(value) for value in row] for row in list(csv.reader(f))[1:]]
    check(len(counts) == 2 * len(MOVES), "%d counts" % len(counts))
    check(all(row[0] == 1000 * (i + 1) for i, row in enumerate(rows)), "the world's steps are not 1 ms each")
    parts = movements(rows)
    on = [move for move in MOVES if move[3]]
    check(len(parts) == len(on), "%d movements instead of %d" % (len(parts), len(on)))

    before = [0, 0]
    direction = [1, 1]
    for number, (left, right, ms, power) in enumerate(MOVES):
        counted = [counts[2 * number + i] - before[i] for i in (0, 1)]
        before = counts[2 * number:2 * number + 2]
        for i, rate in enumerate((left, right)):
            low, high = abs(rate) * ms / 1000, abs(rate) * (ms + LATEST_MS) / 1000 + 1
            check(low <= counted[i] * math.copysign(1, rate) <= high, "move %d: %d pulses" % (number + 1, counted[i]))
        if not power:
            continue
        first, last = parts[on.index((left, right, ms, power))]
        start, end = rows[first - 1], rows[min(last + 100, len(rows) - 1)]
        for i, rate in enumerate((left, right)):
            speeds = [row[1 + i] for row in rows[first:last + 1]]
            steps = sum(speeds) * 1e-3 / STEP
            turned_around = rate * direction[i] < 0
            direction[i] = rate
            lost = abs(counted[i]) - steps * math.copysign(1, rate)
            check(abs(lost) < 1e-6 or (turned_around and abs(lost - 2) < 1e-6),
                  "move %d: %.3f steps of the motor, %d pulses" % (number + 1, steps, counted[i]))
            middle = speeds[20:-20]
            check(max(abs(speed - rate * STEP) for speed in middle) < 1e-4 * abs(rate * STEP),
                  "move %d: the motor's speed is not even" % (number + 1))
            turned = (end[3 + i] - start[3 + i]) / STEP
            check(0.8 * abs(steps) < turned * math.copysign(1, rate) < 1.1 * abs(steps), "move %d: %.1f steps of the wheel" % (number + 1, turned))
        x, y, yaw = (end[i] - start[i] for i in (5, 6, 7))
        print("%5d %5d steps/s for %4d ms: pulses %5d %5d, wheels %7.1f %7.1f steps, %+.4f m %+.4f m %+.3f rad"
              % (left, right, ms, *counted, (end[3] - start[3]) / STEP, (end[4] - start[4]) / STEP, x, y, yaw))
    still = rows[parts[-1][1] + 300:]
    check(all(row[1] == row[2] == 0 for row in still) and max(abs(row[3] - still[0][3]) for row in still) < 0.01, "a wheel turns without power")
    print("raspimouse: ok")


main()
