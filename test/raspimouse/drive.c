/*
 * Drives the Raspberry Pi Mouse and works out from its pulse counters where it
 * has got to, with nothing but the files of its driver:
 *   drive <left> <right> <ms>
 * The motors speed up to left and right steps a second in 200 ms, keep that for
 * <ms> and slow down in 200 ms. The result is the place at the end as seen from
 * the start: x is forward, y to the left.
 */
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define PERIOD_MS 10
#define RAMP 20				/* periods */
#define SLOWEST 100			/* steps a second */
#define STEP_MM (48.0 * M_PI / 400.0)	/* wheels of 48 mm, 400 steps a turn */
#define TREAD_MM 92.5

struct place {
	double x;
	double y;
	double angle;
	int left;
	int right;
};

static int read_number(const char *name)
{
	char text[32];
	int file = open(name, O_RDONLY);
	ssize_t size = read(file, text, sizeof(text) - 1U);

	if (size <= 0) {
		perror(name);
		exit(1);
	}
	close(file);
	text[size] = '\0';
	return atoi(text);
}

static void write_number(const char *name, int value)
{
	char text[32];
	int size = snprintf(text, sizeof(text), "%d\n", value);
	int file = open(name, O_WRONLY);

	if (write(file, text, (size_t)size) != size) {
		perror(name);
		exit(1);
	}
	close(file);
}

static void motors(int left, int right)
{
	write_number("/dev/rtmotor_raw_l0", left);
	write_number("/dev/rtmotor_raw_r0", right);
}

/* The way since the last call is taken as a straight one in the middle direction. */
static void follow(struct place *p)
{
	int left = read_number("/dev/rtcounter_l1");
	int right = read_number("/dev/rtcounter_r1");
	double way_left = (left - p->left) * STEP_MM;
	double way_right = (right - p->right) * STEP_MM;
	double turn = (way_right - way_left) / TREAD_MM;
	double way = (way_left + way_right) / 2.0;

	p->x += way * cos(p->angle + (turn / 2.0));
	p->y += way * sin(p->angle + (turn / 2.0));
	p->angle += turn;
	p->left = left;
	p->right = right;
}

/* part / RAMP of the rate, but not slower than SLOWEST */
static int ramped(int rate, int part)
{
	int value = (rate * part) / RAMP;

	if (abs(value) >= SLOWEST) {
		return value;
	}
	if (abs(rate) < SLOWEST) {
		return rate;
	}
	return (rate > 0) ? SLOWEST : -SLOWEST;
}

static void wait_period(struct timespec *next)
{
	next->tv_nsec += PERIOD_MS * 1000000L;
	if (next->tv_nsec >= 1000000000L) {
		next->tv_nsec -= 1000000000L;
		next->tv_sec++;
	}
	clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, next, NULL);
}

int main(int argc, char **argv)
{
	struct place p = { 0.0, 0.0, 0.0, 0, 0 };
	struct timespec next;
	int left;
	int right;
	int periods;
	int start_left;
	int start_right;
	int i;

	if (argc != 4) {
		fprintf(stderr, "usage: drive <left> <right> <ms>\n");
		return 1;
	}
	left = atoi(argv[1]);
	right = atoi(argv[2]);
	periods = (atoi(argv[3]) / PERIOD_MS) + (2 * RAMP);
	p.left = start_left = read_number("/dev/rtcounter_l1");
	p.right = start_right = read_number("/dev/rtcounter_r1");
	clock_gettime(CLOCK_MONOTONIC, &next);
	for (i = 0; i < periods; i++) {
		int part = (i < RAMP) ? (i + 1) : RAMP;

		if (part > (periods - i)) {
			part = periods - i;
		}
		motors(ramped(left, part), ramped(right, part));
		wait_period(&next);
		follow(&p);
	}
	motors(0, 0);
	follow(&p);
	printf("drive %d %d %s: pulses %d %d, x %.1f mm, y %.1f mm, %.2f deg\n", left, right, argv[3],
		p.left - start_left, p.right - start_right, p.x, p.y, p.angle * 180.0 / M_PI);
	return 0;
}
