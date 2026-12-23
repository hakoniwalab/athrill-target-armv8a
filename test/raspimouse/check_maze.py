"""Checks that the mouse got through the maze:

    python3 check_maze.py <Athrill's output> <trace.csv> <asset-manifest.json>

In the world it has to go through the cells that maze.c says, and to end in the
middle of the goal. It must not touch a wall: the shape of the mouse, the box of
its body and its two wheels, is compared with the boxes that stand in the model's
world every 5 ms.
"""
import csv
import json
import math
import os
import re
import sys
import xml.etree.ElementTree

GOAL = (7, 7)
CELL = 0.18
NEAR = 0.15	# farther walls are not looked at
BODY = ((-0.0535, 0.0635), (-0.04, 0.04))	# ahead and to the left, from RT Corporation's model
WHEELS = ((-0.024, 0.024), (-0.0505, 0.0505))


def check(condition, text):
    if not condition:
        sys.exit("raspimouse: " + text)


def read_walls(manifest):
    model = os.path.join(os.path.dirname(manifest), json.load(open(manifest))["model"])
    walls = []
    for geom in xml.etree.ElementTree.parse(model).find("worldbody").findall("geom"):
        if geom.get("type") == "box":
            x, y, z = map(float, geom.get("pos").split())
            dx, dy, dz = map(float, geom.get("size").split())
            if z + dz > 0.005:		# not the floor
                walls.append(((x - dx, x + dx), (y - dy, y + dy)))
    return walls


def corners(shape, x=0.0, y=0.0, yaw=0.0):
    (x0, x1), (y0, y1) = shape
    return [(x + math.cos(yaw) * a - math.sin(yaw) * b, y + math.sin(yaw) * a + math.cos(yaw) * b)
            for a, b in ((x0, y0), (x1, y0), (x1, y1), (x0, y1))]


def from_side(a, b, point):
    dx, dy = b[0] - a[0], b[1] - a[1]
    part = ((point[0] - a[0]) * dx + (point[1] - a[1]) * dy) / (dx * dx + dy * dy)
    part = min(max(part, 0.0), 1.0)
    return math.hypot(a[0] + part * dx - point[0], a[1] + part * dy - point[1])


def gap(p, q):
    """The distance of two rectangles, 0 when they overlap"""
    for shape in (p, q):
        for i in range(2):
            axis = (shape[i + 1][0] - shape[i][0], shape[i + 1][1] - shape[i][1])
            on_p, on_q = ([a * axis[0] + b * axis[1] for a, b in s] for s in (p, q))
            if max(on_p) < min(on_q) or max(on_q) < min(on_p):
                return min(from_side(s[k], s[(k + 1) % 4], point)
                           for s, t in ((p, q), (q, p)) for k in range(4) for point in t)
    return 0.0


def main():
    output = open(sys.argv[1]).read()
    told = [(int(a), int(b)) for a, b in re.findall(r"^cell (-?\d+) (-?\d+)$", output, re.M)]
    check("maze: at the goal after %d moves\n" % len(told) in output, "the mouse is not at the goal")
    walls = read_walls(sys.argv[3])
    check(len(walls) > 100, "the world has no maze")
    cells = [(0, 0)]
    least = (1.0, 0.0)
    with open(sys.argv[2]) as f:
        rows = [[float(value) for value in row] for row in list(csv.reader(f))[1:]]
    for row in rows[::5]:
        x, y, yaw = row[5:8]
        cell = (round(x / CELL), round(-y / CELL))
        if cell != cells[-1]:
            cells.append(cell)
        shapes = [corners(shape, x, y, yaw) for shape in (BODY, WHEELS)]
        for wall in walls:
            if wall[0][0] - NEAR < x < wall[0][1] + NEAR and wall[1][0] - NEAR < y < wall[1][1] + NEAR:
                least = min([least] + [(gap(shape, corners(wall)), row[0] / 1e6) for shape in shapes])
    check(cells[1:] == told, "the mouse went through other cells than it says")
    check(cells[-1] == GOAL, "the mouse ends in the cell %d %d" % cells[-1])
    x, y = rows[-1][5:7]
    off = math.hypot(x - GOAL[0] * CELL, y + GOAL[1] * CELL)
    check(off < 0.02, "the mouse ends %.1f mm from the middle of the goal" % (1000 * off))
    print("%d moves, never nearer to a wall than %.1f mm (at %.1f s), at the end %.1f mm from the middle" %
          (len(told), 1000 * least[0], least[1], 1000 * off))
    check(least[0] > 0, "the mouse touched a wall")
    print("raspimouse: ok")


main()
