/* Counts primes, then goes on until the other program is over. */
#include "user.h"

static uint8_t composite[4000];

static uint64_t primes(void)
{
	uint64_t hash = 0xCBF29CE484222325U;
	uint32_t i;
	uint32_t j;

	for (i = 0U; i < sizeof(composite); i++) {
		composite[i] = 0U;
	}
	for (i = 2U; i < sizeof(composite); i++) {
		if (composite[i] == 0U) {
			hash = mix(hash, i);
			for (j = i * i; j < sizeof(composite); j += i) {
				composite[j] = 1U;
			}
		}
	}
	return hash;
}

/* The areas of the unit circle and others by strips, in double precision */
static uint64_t calculate(void)
{
	uint64_t hash = 0xCBF29CE484222325U;
	uint32_t r;
	uint32_t i;

	for (r = 1U; r <= 4U; r++) {
		double radius = (double)r / 3.0;
		double area = 0.0;

		for (i = 0U; i < 100U; i++) {
			double x = (((double)i + 0.5) * radius) / 100.0;

			area += __builtin_sqrt((radius * radius) - (x * x)) * (radius / 25.0);
		}
		hash = mix(hash, ((union { double value; uint64_t bits; }){ area }).bits);
	}
	return hash;
}

uint64_t main(void)
{
	uint64_t first = primes();
	uint64_t errors;
	uint64_t wrong = 0U;

	write_result("A: primes ", first);
	write_result("A: areas ", calculate());
	errors = check_until(1200U, 0x1111111111111111U);
	write_result("A: mixed up ", errors);
	while (call(SYS_OTHER_DONE, 0U, 0U) == 0U) {	/* the other one gets stopped meanwhile */
		wrong += (primes() != first) ? 1U : 0U;
		wrong += check_registers(first, 500U);
		call(SYS_SLEEP, 2U, 0U);
	}
	write_result("A: wrong while B was stopped ", wrong);
	write_result("A: primes ", primes());
	return 0xAU;
}
