/*
 * Drives the Raspberry Pi Mouse and works out from its pulse counters where it
 * has got to, with nothing but the files of its driver:
 *   drive <left> <right> <ms>
 * The motors speed up to left and right steps a second in 200 ms, keep that for
 * <ms> and slow down in 200 ms. The result is the place at the end as seen from
 * the start: x is forward, y to the left.
 */
#include "mouse.h"

#define RAMP 20				/* periods */
#define SLOWEST 100			/* steps a second */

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
