/*
 * What four cores do to each other under Linux, at the same time and as fast as
 * they can: locks, waiting, changed mappings, processes, changed code, and
 * calculations that move from core to core. Whatever the order, the right
 * numbers are always the same ones, so the output is too.
 *   stress [rounds]
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#define THREADS 8
#define CORES 4
#define PAGE 4096

typedef void *(*ThreadBody)(void *argument);

static int rounds = 1;
static pthread_t threads[THREADS];

static void must(int condition, const char *what)
{
	if (!condition) {
		perror(what);
		exit(1);
	}
}

static void run_on(int core)
{
	cpu_set_t set;

	CPU_ZERO(&set);
	CPU_SET(core, &set);
	must(sched_setaffinity(0, sizeof(set), &set) == 0, "sched_setaffinity");
}

static void start_threads(ThreadBody body, int count)
{
	int i;

	for (i = 0; i < count; i++) {
		must(pthread_create(&threads[i], NULL, body, (void *)(intptr_t)i) == 0, "pthread_create");
	}
}

static long join_threads(int count)
{
	void *result;
	long sum = 0;
	int i;

	for (i = 0; i < count; i++) {
		must(pthread_join(threads[i], &result) == 0, "pthread_join");
		sum += (long)(intptr_t)result;
	}
	return sum;
}

/* 1: a mutex, a spin lock and an atomic counter. The locked numbers are plain memory. */
#define LOCK_TIMES 5000
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_spinlock_t spin;
static long mutex_count;
static long spin_count[8];
static atomic_long atomic_count;

static void *lock_body(void *argument)
{
	int i;
	int k;

	(void)argument;
	for (i = 0; i < (LOCK_TIMES * rounds); i++) {
		pthread_mutex_lock(&mutex);
		mutex_count++;
		pthread_mutex_unlock(&mutex);
		pthread_spin_lock(&spin);
		for (k = 0; k < 8; k++) {
			spin_count[k]++;
		}
		pthread_spin_unlock(&spin);
		atomic_fetch_add_explicit(&atomic_count, 1, memory_order_relaxed);
	}
	return NULL;
}

static void test_locks(void)
{
	long expected = (long)THREADS * LOCK_TIMES * rounds;
	long lost = 0;
	int k;

	pthread_spin_init(&spin, PTHREAD_PROCESS_PRIVATE);
	start_threads(lock_body, THREADS);
	join_threads(THREADS);
	for (k = 0; k < 8; k++) {
		lost += labs(expected - spin_count[k]);
	}
	printf("locks: %ld lost with the mutex, %ld with the spin lock, %ld with the atomic counter\n",
		expected - mutex_count, lost, expected - atomic_load(&atomic_count));
}

/* 2: a queue with condition variables: threads sleep and wake each other all the time. */
#define QUEUE_SIZE 4
#define ITEMS 2000
static pthread_cond_t not_empty = PTHREAD_COND_INITIALIZER;
static pthread_cond_t not_full = PTHREAD_COND_INITIALIZER;
static long queue[QUEUE_SIZE];
static int queue_first;
static int queue_count;

static void *queue_body(void *argument)
{
	int writer = (intptr_t)argument < (THREADS / 2);
	long sum = 0;
	int i;

	for (i = 1; i <= (ITEMS * rounds); i++) {
		pthread_mutex_lock(&mutex);
		while (queue_count == (writer ? QUEUE_SIZE : 0)) {
			pthread_cond_wait(writer ? &not_full : &not_empty, &mutex);
		}
		if (writer) {
			queue[(queue_first + queue_count) % QUEUE_SIZE] = i;
			queue_count++;
			pthread_cond_signal(&not_empty);
		}
		else {
			sum += queue[queue_first];
			queue_first = (queue_first + 1) % QUEUE_SIZE;
			queue_count--;
			pthread_cond_signal(&not_full);
		}
		pthread_mutex_unlock(&mutex);
	}
	return (void *)(intptr_t)sum;
}

static void test_queue(void)
{
	long n = (long)ITEMS * rounds;

	start_threads(queue_body, THREADS);
	printf("queue: the sum is %ld too much\n", join_threads(THREADS) - ((THREADS / 2) * (n * (n + 1) / 2)));
}

/*
 * 3: an address gets another page again and again while the other cores read
 * and write there. Page n holds n. Who knows that page n is there may see no
 * older one.
 */
#define PAGES 64
#define REMAPS 1500
static volatile long *window;
static atomic_long mapped;
static atomic_int stop;

static void *window_body(void *argument)
{
	long wrong = 0;
	long known;

	run_on(1 + ((int)(intptr_t)argument % (CORES - 1)));
	while (!atomic_load_explicit(&stop, memory_order_relaxed)) {
		known = atomic_load_explicit(&mapped, memory_order_acquire);
		if (window[0] < known) {
			wrong++;
		}
		window[1 + (intptr_t)argument] = known;
	}
	return (void *)(intptr_t)wrong;
}

static void test_mappings(void)
{
	int file = memfd_create("pages", 0);
	long *page;
	long i;

	must((file >= 0) && (ftruncate(file, PAGES * PAGE) == 0), "memfd_create");
	page = mmap(NULL, PAGES * PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
	window = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
	must((page != MAP_FAILED) && (window != MAP_FAILED), "mmap");
	atomic_store(&stop, 0);
	run_on(0);
	start_threads(window_body, CORES - 1);
	for (i = 1; i < (REMAPS * rounds); i++) {
		page[(i % PAGES) * (PAGE / sizeof(long))] = i;
		must(mmap((void *)window, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, file, (i % PAGES) * PAGE) == window,
			"mmap again");
		atomic_store_explicit(&mapped, i, memory_order_release);
	}
	atomic_store(&stop, 1);
	printf("mappings: %ld reads of an old page\n", join_threads(CORES - 1));
	close(file);
}

/* 4: processes. Parent and child write to the same addresses, which have to be other pages then. */
#define FORKS 40
#define SHARED_PAGES 16

static void *fork_body(void *argument)
{
	long *data = malloc(SHARED_PAGES * PAGE);
	long wrong = 0;
	int status;
	int i;
	int k;
	pid_t child;

	must(data != NULL, "malloc");
	for (i = 0; i < (FORKS * rounds); i++) {
		for (k = 0; k < SHARED_PAGES; k++) {
			data[k * (PAGE / sizeof(long))] = i;
		}
		child = fork();
		must(child >= 0, "fork");
		for (k = 0; k < SHARED_PAGES; k++) {
			wrong += (data[k * (PAGE / sizeof(long))] != i);
			data[k * (PAGE / sizeof(long))] = (child == 0) ? -1 : (i + 1);
		}
		sched_yield();
		for (k = 0; k < SHARED_PAGES; k++) {
			wrong += (data[k * (PAGE / sizeof(long))] != ((child == 0) ? -1 : (i + 1)));
		}
		if (child == 0) {
			_exit((wrong != 0) ? 1 : ((i + (int)(intptr_t)argument) % 100) + 2);
		}
		must(waitpid(child, &status, 0) == child, "waitpid");
		wrong += !WIFEXITED(status) || (WEXITSTATUS(status) != (((i + (int)(intptr_t)argument) % 100) + 2));
	}
	free(data);
	return (void *)(intptr_t)wrong;
}

static void test_processes(void)
{
	start_threads(fork_body, CORES);
	printf("processes: %ld wrong numbers\n", join_threads(CORES));
}

/* 5: a function is written anew again and again while the others call it: it returns its number. */
#define PATCHES 3000
static uint32_t *function;
static atomic_long written;

static void *call_body(void *argument)
{
	long wrong = 0;
	long known;

	run_on(1 + ((int)(intptr_t)argument % (CORES - 1)));
	while (!atomic_load_explicit(&stop, memory_order_relaxed)) {
		known = atomic_load_explicit(&written, memory_order_acquire);
		__asm__ volatile("isb");
		if (((long (*)(void))(uintptr_t)function)() < known) {
			wrong++;
		}
	}
	return (void *)(intptr_t)wrong;
}

static void write_function(long number)
{
	function[0] = 0xD2800000U | ((uint32_t)number << 5);	/* MOVZ X0, number */
	__builtin___clear_cache((char *)function, (char *)&function[1]);
}

static void test_code(void)
{
	long i;

	function = mmap(NULL, PAGE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	must(function != MAP_FAILED, "mmap");
	function[1] = 0xD65F03C0U;	/* RET */
	__builtin___clear_cache((char *)function, (char *)&function[2]);
	write_function(0);
	atomic_store(&stop, 0);
	run_on(0);
	start_threads(call_body, CORES - 1);
	for (i = 1; i < (PATCHES * rounds) && (i < 65536); i++) {
		write_function(i);
		atomic_store_explicit(&written, i, memory_order_release);
	}
	atomic_store(&stop, 1);
	printf("code: %ld calls of an old function\n", join_threads(CORES - 1));
}

/* 6: floating point with all registers in use, moved from core to core and interrupted by signals */
#define MOVES 200
static atomic_long alarms;

static void on_alarm(int number)
{
	volatile double other = number;

	other = other * 3.0 + 1.0;
	atomic_fetch_add(&alarms, 1);
}

static double calculate(void)
{
	double x[24];
	double sum = 0.0;
	int i;
	int k;

	for (k = 0; k < 24; k++) {
		x[k] = k + 1;
	}
	for (i = 0; i < 1500; i++) {
		for (k = 0; k < 24; k++) {
			x[k] = (x[k] * 0.75) + (1.0 / (i + k + 1));
		}
	}
	for (k = 0; k < 24; k++) {
		sum += x[k];
	}
	return sum;
}

static void *move_body(void *argument)
{
	double first = calculate();
	double again;
	long wrong = 0;
	int i;

	for (i = 0; (i < (MOVES * rounds)) || (atomic_load(&alarms) < 10); i++) {
		run_on((i + (int)(intptr_t)argument) % CORES);
		again = calculate();
		wrong += memcmp(&first, &again, sizeof(first)) != 0;
	}
	return (void *)(intptr_t)wrong;
}

static void test_moves(void)
{
	struct itimerval timer = { { 0, 2000 }, { 0, 2000 } };
	struct sigaction action = { .sa_handler = on_alarm, .sa_flags = SA_RESTART };
	long wrong;

	sigaction(SIGALRM, &action, NULL);
	setitimer(ITIMER_REAL, &timer, NULL);
	start_threads(move_body, THREADS);
	wrong = join_threads(THREADS);
	memset(&timer, 0, sizeof(timer));
	setitimer(ITIMER_REAL, &timer, NULL);
	printf("moves: %ld other results, with signals\n", wrong);
}

int main(int argc, char **argv)
{
	cpu_set_t all;

	if (argc > 1) {
		rounds = atoi(argv[1]);
	}
	must(sched_getaffinity(0, sizeof(all), &all) == 0, "sched_getaffinity");
	printf("cores: %d\n", CPU_COUNT(&all));
	test_locks();
	test_queue();
	test_mappings();
	must(sched_setaffinity(0, sizeof(all), &all) == 0, "sched_setaffinity");
	test_processes();
	test_code();
	must(sched_setaffinity(0, sizeof(all), &all) == 0, "sched_setaffinity");
	test_moves();
	return 0;
}
