/*
 * What the programs for the Raspberry Pi Mouse share: its wheels and pulse
 * counters by the files of its driver, and a period of 10 ms.
 */
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define PERIOD_MS 10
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

static void wait_period(struct timespec *next)
{
	next->tv_nsec += PERIOD_MS * 1000000L;
	if (next->tv_nsec >= 1000000000L) {
		next->tv_nsec -= 1000000000L;
		next->tv_sec++;
	}
	clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, next, NULL);
}
