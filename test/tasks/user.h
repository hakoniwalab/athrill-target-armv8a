/* For the programs, which run at EL0 */
#ifndef USER_H
#define USER_H

#include <stdint.h>
#include "kernel.h"

static uint64_t call(uint64_t number, uint64_t a, uint64_t b)
{
	register uint64_t x0 __asm__("x0") = a;
	register uint64_t x1 __asm__("x1") = b;
	register uint64_t x8 __asm__("x8") = number;

	__asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x8) : "memory");
	return x0;
}

static void write_text(const char *text)
{
	uint64_t length = 0U;

	while (text[length] != '\0') {
		length++;
	}
	call(SYS_WRITE, (uint64_t)text, length);
}

static void write_result(const char *what, uint64_t value)
{
	char digits[18];
	uint32_t i;

	for (i = 0U; i < 16U; i++) {
		digits[i] = "0123456789abcdef"[(value >> (60U - (4U * i))) & 15U];
	}
	digits[16] = '\n';
	write_text(what);
	call(SYS_WRITE, (uint64_t)digits, 17U);
}

static uint64_t mix(uint64_t hash, uint64_t value)
{
	return (hash ^ value) * 0x100000001B3U;
}

/*
 * user.S: fills x1 to x30, TPIDR_EL0, v0 to v31, FPCR and FPSR with values
 * from the seed, lets time pass, and returns 0 when they are still the same.
 */
uint64_t check_registers(uint64_t seed, uint64_t loops);

/* The page is at the same address in both programs (user.ld). */
static uint64_t page[512] __attribute__((section(".page"), aligned(4096)));

static uint64_t check_page(uint64_t seed)
{
	uint64_t errors = 0U;
	uint32_t i;

	for (i = 0U; i < 512U; i++) {
		page[i] = seed ^ i;
	}
	for (i = 0U; i < 512U; i++) {
		if (((volatile uint64_t *)page)[i] != (seed ^ i)) {
			errors++;
		}
	}
	return errors;
}

/* Each program's calculation with floating-point numbers: a hash of the results */
static uint64_t calculate(void);

/* Until the kernel has changed the task that often: nothing gets mixed up */
static uint64_t check_until(uint64_t switches, uint64_t seed)
{
	uint64_t errors = 0U;
	uint64_t first = calculate();

	while (call(SYS_SWITCHES, 0U, 0U) < switches) {
		errors += check_registers(seed, 5000U);	/* most of the time: here a change of the task shows */
		errors += check_page(seed);
		errors += (calculate() != first) ? 1U : 0U;
		seed = mix(seed, 1U);
	}
	return errors;
}

#endif
