/*
 * Drives the Raspberry Pi Mouse through a maze of 18 cm cells by the left-hand
 * rule, with nothing but the files of its driver:
 *   maze <ahead> <right>
 * The goal is a cell, counted from the start: so many ahead of it and so many to
 * its right. The mouse starts in the middle of a cell with only the way ahead
 * open.
 *
 * On the way to the next cell the mouse keeps to the middle by the walls at its
 * sides, or straight on by its pulse counters where there are none. Short of the
 * middle of the cell it looks which walls the cell has. It drives on without a
 * stop if the way is straight ahead, and turns on the spot if not. A wall ahead
 * tells where the middle is, and how far the mouse is from facing it. The end of a
 * wall at a side tells it as well; the pulse counters alone are off by more than
 * a centimetre after some cells, as the wheels slip.
 *
 * The values of the sensors are those of the test's board. Another mouse needs
 * its own.
 */
#include "mouse.h"

#define CELL_MM 180.0
#define SPEED 500.0			/* steps a second */
#define TURN_SPEED 300.0
#define SLOWEST 100.0
#define ACCELERATION 2000.0		/* steps a second in a second */
#define MOVES_MAX 500

/* The sensors: 0 at 600 mm, 4096 at 10 mm, a straight line between them */
#define VALUE_PER_MM (4096.0 / 590.0)
#define SIDE_MIDDLE 3617		/* a side wall, from the middle of the cell */
#define SIDE_WALL 3420			/* more: there is a wall at this side */
#define FRONT_WALL 3200			/* more: there is a wall ahead, when the mouse looks for it */
#define FRONT_MIDDLE 3860		/* a wall ahead, from the middle of the cell */
#define FRONT_SENSORS_MM 90.0		/* between the two */

#define LOOK_MM 137.0			/* where the mouse looks for the walls of the next cell */
#define WALL_END_MM 2.0			/* where the mouse sees the end of a side wall, from the middle of a cell */
#define WALL_END_RANGE_MM 60.0		/* what it takes for that */
#define STEER 0.5			/* steps a second for each unit of the sensors */
#define STRAIGHTEN 400.0		/* steps a second for each rad */
#define STEER_LIMIT 0.2			/* of the speed */
#define FORGET 0.98			/* walls at the sides correct the angle, too */

struct look {
	int right_front;
	int right;
	int left;
	int left_front;
};

struct mouse {
	struct place place;		/* from the middle of the last cell, ahead is x */
	struct timespec next;
	double speed;			/* steps a second */
	int left_wall;			/* seen the last time */
	int right_wall;
	int ahead;			/* the cell */
	int right;
	int direction;			/* quarter turns to the right since the start */
};

static struct look look(void)
{
	struct look l = { 0, 0, 0, 0 };
	FILE *file = fopen("/dev/rtlightsensor0", "r");

	if ((file == NULL) || (fscanf(file, "%d %d %d %d", &l.right_front, &l.right, &l.left, &l.left_front) != 4)) {
		perror("/dev/rtlightsensor0");
		exit(1);
	}
	fclose(file);
	return l;
}

static double limited(double value, double limit)
{
	return fmax(-limit, fmin(limit, value));
}

/* The highest speed from which the mouse can still stop in that many steps */
static double speed_to_stop(double steps, double highest)
{
	return fmax(SLOWEST, fmin(highest, sqrt(2.0 * ACCELERATION * fmax(steps, 0.0))));
}

static void go(struct mouse *m, double speed, double turn)
{
	m->speed = fmin(speed, m->speed + (ACCELERATION * PERIOD_MS / 1000.0));
	motors((int)lround(m->speed - turn), (int)lround(m->speed + turn));
	wait_period(&m->next);
	follow(&m->place);
}

/* The driver sets a count to 0 when it passes 32767, so each stretch starts from 0. */
static void clear_counters(struct mouse *m)
{
	write_number("/dev/rtcounter_l1", 0);
	write_number("/dev/rtcounter_r1", 0);
	m->place.left = 0;
	m->place.right = 0;
}

static void stop(struct mouse *m)
{
	motors(0, 0);
	m->speed = 0.0;
	usleep(100000);			/* until the sensors have a new value and the body is quiet */
	follow(&m->place);
	clear_counters(m);
	clock_gettime(CLOCK_MONOTONIC, &m->next);
}

/* Steps a second by which the wheels differ from the middle speed, to the left */
static double steering(struct mouse *m, const struct look *l, int use_walls)
{
	int left = SIDE_MIDDLE;
	int right = SIDE_MIDDLE;

	if (use_walls && (l->left > SIDE_WALL)) {
		left = l->left;
	}
	if (use_walls && (l->right > SIDE_WALL)) {
		right = l->right;
	}
	if ((left == SIDE_MIDDLE) && (right == SIDE_MIDDLE)) {
		return limited(-STRAIGHTEN * m->place.angle, STEER_LIMIT * m->speed);
	}
	m->place.angle *= FORGET;
	return limited(STEER * (right - left), STEER_LIMIT * m->speed);
}

/* Corrects the way when a wall at a side ends. */
static void watch_walls(struct mouse *m, const struct look *l)
{
	int left_wall = l->left > SIDE_WALL;
	int right_wall = l->right > SIDE_WALL;

	if ((m->left_wall && !left_wall) || (m->right_wall && !right_wall)) {
		double end = WALL_END_MM + ((m->place.x > (CELL_MM / 2.0)) ? CELL_MM : 0.0);

		if (fabs(m->place.x - end) < WALL_END_RANGE_MM) {
			m->place.x = end;
		}
	}
	m->left_wall = left_wall;
	m->right_wall = right_wall;
}

/* To the middle of the next cell. The result is the turn to make there: -1 left, 0, 1 right, 2 back. */
static int next_cell(struct mouse *m, int goal)
{
	struct look l = look();
	int turn = 0;
	int wall_ahead = 0;
	int looked = 0;

	while (m->place.x < CELL_MM) {
		double rest = CELL_MM - m->place.x;

		if (!looked && (m->place.x >= LOOK_MM)) {
			looked = 1;
			wall_ahead = (l.left_front + l.right_front) > (2 * FRONT_WALL);
			if (l.left <= SIDE_WALL) {
				turn = -1;
			} else if (!wall_ahead) {
				turn = 0;
			} else {
				turn = (l.right <= SIDE_WALL) ? 1 : 2;
			}
			goal = goal || (turn != 0);
		}
		if (wall_ahead) {
			rest = (FRONT_MIDDLE - ((l.left_front + l.right_front) / 2)) / VALUE_PER_MM;
			if (rest <= 0.0) {
				break;
			}
		}
		go(m, (looked && goal) ? speed_to_stop(rest / STEP_MM, SPEED) : SPEED, steering(m, &l, !wall_ahead));
		l = look();
		if (!wall_ahead) {
			watch_walls(m, &l);
		}
	}
	m->place.x -= CELL_MM;
	if (looked && goal) {
		stop(m);
	}
	if (wall_ahead) {
		l = look();
		m->place.angle = atan((l.right_front - l.left_front) / VALUE_PER_MM / FRONT_SENSORS_MM);
		m->place.x = 0.0;
	}
	return turn;
}

/* On the spot, quarter turns to the right */
static void turn_right(struct mouse *m, int quarters)
{
	double target = -quarters * M_PI / 2.0;
	double sign = (target > m->place.angle) ? 1.0 : -1.0;
	double rate = 0.0;

	for (;;) {
		double rest = sign * (target - m->place.angle);
		double steps = rest * TREAD_MM / 2.0 / STEP_MM;

		if (steps < 0.5) {
			break;
		}
		rate = fmin(speed_to_stop(steps, TURN_SPEED), rate + (ACCELERATION * PERIOD_MS / 1000.0));
		motors((int)lround(-sign * rate), (int)lround(sign * rate));
		wait_period(&m->next);
		follow(&m->place);
	}
	stop(m);
	m->place.x = 0.0;
	m->place.angle -= target;
	m->left_wall = 0;
	m->right_wall = 0;
	m->direction = (m->direction + quarters + 4) % 4;
}

int main(int argc, char **argv)
{
	static const int ahead[] = { 1, 0, -1, 0 };
	static const int right[] = { 0, 1, 0, -1 };
	struct mouse m = { 0 };
	int goal_ahead;
	int goal_right;
	int moves;

	if (argc != 3) {
		fprintf(stderr, "usage: maze <ahead> <right>\n");
		return 1;
	}
	goal_ahead = atoi(argv[1]);
	goal_right = atoi(argv[2]);
	clear_counters(&m);
	clock_gettime(CLOCK_MONOTONIC, &m.next);
	for (moves = 1; moves <= MOVES_MAX; moves++) {
		int turn;
		int at_goal;

		m.ahead += ahead[m.direction];
		m.right += right[m.direction];
		at_goal = (m.ahead == goal_ahead) && (m.right == goal_right);
		turn = next_cell(&m, at_goal);
		printf("cell %d %d\n", m.ahead, m.right);
		if (at_goal) {
			printf("maze: at the goal after %d moves\n", moves);
			return 0;
		}
		if (turn != 0) {
			turn_right(&m, turn);
		}
	}
	motors(0, 0);
	printf("maze: no goal after %d moves\n", MOVES_MAX);
	return 1;
}
